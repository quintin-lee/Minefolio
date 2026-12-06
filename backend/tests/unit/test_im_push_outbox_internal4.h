#pragma once

static void
test_scheduler_controller_channel_test_paths(csilk_db_pool_t* pool)
{
    signal(SIGPIPE, SIG_IGN);
    api_scheduler_channel_test(NULL);

    /* 1. Un-run warmup regression guard: freeing un-run app before live servers must NOT
     * cause subsequent csilk_app_new() address reuse to skip CSILK_HOOK_SERVER_STOP. */
    csilk_app_t* warmup_app = csilk_app_new(NULL);
    assert(warmup_app != NULL);
    register_scheduler_routes(warmup_app);
    csilk_app_free(warmup_app);

    int64_t       u = seed_user_and_active_instance(pool, "http_ctrl_u1", "bot_http1", "wx_http1");
    csilk_json_t* inst = mf_im_bot_instance_get_by_user(pool, u, "wechat", "ilink");
    assert(inst != NULL);
    int64_t inst_id = db_get_int(inst, "id");
    csilk_json_free(inst);

    channel_save_dto_t dto;
    memset(&dto, 0, sizeof(dto));
    snprintf(dto.channel_type, sizeof(dto.channel_type), "wechat_ilink");
    snprintf(dto.channel_name, sizeof(dto.channel_name), "MultiWorker HTTP Test iLink");
    assert(scheduler_usecase_save_channel(pool, u, &dto) == 0);

    char uid_s[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)u);
    csilk_json_t* urows = csilk_db_query_param_json(
        pool, "SELECT token_version FROM users WHERE id=?", (const char*[]){uid_s, NULL});
    assert(urows && csilk_json_array_size(urows) == 1);
    int tv = (int)db_get_int(csilk_json_array_get(urows, 0), "token_version");
    csilk_json_free(urows);

    char* jwt = jwt_generate_token(NULL, u, tv);
    assert(jwt != NULL);

    char post_req[2048];
    int  post_len = snprintf(post_req,
                             sizeof(post_req),
                             "POST /api/scheduler/channel/test HTTP/1.1\r\n"
                             "Host: localhost\r\n"
                             "Authorization: Bearer %s\r\n"
                             "Content-Type: application/json\r\n"
                             "Content-Length: 2\r\n"
                             "Connection: keep-alive\r\n\r\n{}",
                             jwt);
    assert(post_len > 0 && (size_t)post_len < sizeof(post_req));

    char get_req[2048];
    int  get_len = snprintf(get_req,
                            sizeof(get_req),
                            "GET /api/scheduler/channel HTTP/1.1\r\n"
                            "Host: localhost\r\n"
                            "Authorization: Bearer %s\r\n"
                            "Connection: close\r\n\r\n",
                            jwt);
    assert(get_len > 0 && (size_t)get_len < sizeof(get_req));

    /* 2. Start live multi-worker (worker_threads = 2) server #1 */
    http_test_server_t srv1;
    start_test_http_app(&srv1);

    /* 2a. Async completion + HTTP/1.1 keep-alive connection reuse */
    setenv("MINEFOLIO_ILINK_TEST_TIMEOUT_MS", "5000", 1);
    int ka_fd = connect_loopback(srv1.port);
    assert(ka_fd >= 0);

    test_worker_ctx_t ka_ack = {.pool = pool, .inst_id = inst_id, .ack_result = "sent"};
    pthread_t         ka_ack_tid;
    assert(pthread_create(&ka_ack_tid, NULL, mock_ilink_test_ack_worker, &ka_ack) == 0);
    assert(send_all_http(ka_fd, post_req, (size_t)post_len) == 0);

    char    resp1[4096] = {0};
    ssize_t r1 = read_http_response(ka_fd, resp1, sizeof(resp1), 5000);
    pthread_join(ka_ack_tid, NULL);
    assert(r1 > 0);
    assert(strstr(resp1, "HTTP/1.1 200") != NULL);
    assert(strstr(resp1, "\"code\":0") != NULL);
    assert(strstr(resp1, "测试消息已成功发送至您的微信！") != NULL);

    /* Reuse SAME keep-alive socket for GET /api/scheduler/channel */
    assert(send_all_http(ka_fd, get_req, (size_t)get_len) == 0);
    char    resp2[4096] = {0};
    ssize_t r2 = read_http_response(ka_fd, resp2, sizeof(resp2), 3000);
    close(ka_fd);
    assert(r2 > 0);
    assert(strstr(resp2, "HTTP/1.1 200") != NULL);
    assert(strstr(resp2, "\"code\":0") != NULL);
    assert(strstr(resp2, "wechat_ilink") != NULL);

    /* 2b. 429 saturation + mid-flight multi-worker csilk_server_stop */
    setenv("MINEFOLIO_ILINK_TEST_TIMEOUT_MS", "15000", 1);

    csilk_json_t* max_q = csilk_db_query_param_json(
        pool,
        "SELECT COALESCE(MAX(id), 0) AS mid FROM im_push_outbox WHERE mf_user_id=? AND kind='test'",
        (const char*[]){uid_s, NULL});
    assert(max_q && csilk_json_array_size(max_q) == 1);
    int64_t max_id_before = db_get_int(csilk_json_array_get(max_q, 0), "mid");
    csilk_json_free(max_q);

    char max_id_s[32];
    snprintf(max_id_s, sizeof(max_id_s), "%lld", (long long)max_id_before);

    enum { STRESS_CONNS = 22 };
    int    fds[STRESS_CONNS];
    char   rx_bufs[STRESS_CONNS][2048];
    size_t rx_lens[STRESS_CONNS];
    bool   rx_done[STRESS_CONNS];
    bool   is_429[STRESS_CONNS];

    for (int i = 0; i < STRESS_CONNS; ++i) {
        fds[i] = connect_loopback(srv1.port);
        assert(fds[i] >= 0);
        rx_bufs[i][0] = '\0';
        rx_lens[i] = 0;
        rx_done[i] = false;
        is_429[i] = false;
    }
    for (int i = 0; i < STRESS_CONNS; ++i) {
        assert(send_all_http(fds[i], post_req, (size_t)post_len) == 0);
    }

    int             overflow_429 = 0;
    int             queued_rows = 0;
    struct timespec poll_t0;
    clock_gettime(CLOCK_MONOTONIC, &poll_t0);
    while (overflow_429 < (STRESS_CONNS - 16) || queued_rows < 1) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        assert(mono_elapsed_ms(poll_t0, now) < 5000);

        struct pollfd pfds[STRESS_CONNS];
        int           pidx[STRESS_CONNS];
        int           nfds = 0;
        for (int i = 0; i < STRESS_CONNS; ++i) {
            if (!rx_done[i]) {
                pfds[nfds].fd = fds[i];
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                pidx[nfds] = i;
                nfds++;
            }
        }
        if (nfds > 0 && poll(pfds, (nfds_t)nfds, 25) > 0) {
            for (int k = 0; k < nfds; ++k) {
                if ((pfds[k].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
                    continue;
                }
                int     idx = pidx[k];
                ssize_t n = recv(fds[idx],
                                 rx_bufs[idx] + rx_lens[idx],
                                 sizeof(rx_bufs[idx]) - 1 - rx_lens[idx],
                                 0);
                if (n <= 0) {
                    if (n < 0 && errno == EINTR) {
                        continue;
                    }
                    rx_done[idx] = true;
                    continue;
                }
                rx_lens[idx] += (size_t)n;
                rx_bufs[idx][rx_lens[idx]] = '\0';
                if (is_http_response_complete(rx_bufs[idx], rx_lens[idx])) {
                    rx_done[idx] = true;
                    if (strstr(rx_bufs[idx], "\"code\":429") != NULL) {
                        assert(strstr(rx_bufs[idx], "HTTP/1.1 200") != NULL);
                        assert(strstr(rx_bufs[idx], "当前通道测试请求过多，请稍后再试") != NULL);
                        is_429[idx] = true;
                        overflow_429++;
                    }
                }
            }
        }

        csilk_json_t* qcnt =
            csilk_db_query_param_json(pool,
                                      "SELECT COUNT(*) AS cnt FROM im_push_outbox "
                                      "WHERE mf_user_id=? AND kind='test' AND id>?",
                                      (const char*[]){uid_s, max_id_s, NULL});
        if (qcnt && csilk_json_array_size(qcnt) == 1) {
            queued_rows = (int)db_get_int(csilk_json_array_get(qcnt, 0), "cnt");
        }
        if (qcnt) {
            csilk_json_free(qcnt);
        }
    }
    assert(overflow_429 >= (STRESS_CONNS - 16));
    assert(queued_rows >= 1);

    /* Stop multi-worker server mid-flight while 16 async requests remain in flight */
    stop_test_http_app(&srv1);

    /* Verify every client socket closes or finishes cleanly without hang/false-200 */
    for (int i = 0; i < STRESS_CONNS; ++i) {
        if (!rx_done[i]) {
            struct pollfd pfd = {.fd = fds[i], .events = POLLIN, .revents = 0};
            int           pr = poll(&pfd, 1, 500);
            assert(pr > 0);
            while (rx_lens[i] < sizeof(rx_bufs[i]) - 1) {
                ssize_t n =
                    recv(fds[i], rx_bufs[i] + rx_lens[i], sizeof(rx_bufs[i]) - 1 - rx_lens[i], 0);
                if (n <= 0) {
                    break;
                }
                rx_lens[i] += (size_t)n;
                rx_bufs[i][rx_lens[i]] = '\0';
            }
            assert(strstr(rx_bufs[i], "测试消息已成功发送至您的微信！") == NULL);
        }
        close(fds[i]);
    }

    /* Verify every stress test push row in outbox was cancelled & expired cleanly */
    csilk_json_t* stress_rows =
        csilk_db_query_param_json(pool,
                                  "SELECT id, status, last_error FROM im_push_outbox "
                                  "WHERE mf_user_id=? AND kind='test' AND id>? ORDER BY id ASC",
                                  (const char*[]){uid_s, max_id_s, NULL});
    assert(stress_rows != NULL);
    size_t stress_n = csilk_json_array_size(stress_rows);
    assert(stress_n >= 1);
    for (size_t i = 0; i < stress_n; ++i) {
        csilk_json_t* r = csilk_json_array_get(stress_rows, i);
        assert(strcmp(csilk_json_get_string(r, "status"), "expired") == 0);
        assert(strcmp(csilk_json_get_string(r, "last_error"), "测试请求已取消") == 0);
    }
    csilk_json_free(stress_rows);

    /* 3. Repeated start/stop cycle: 2nd server verifies shutting_down reset & pool re-init */
    http_test_server_t srv2;
    start_test_http_app(&srv2);

    setenv("MINEFOLIO_ILINK_TEST_TIMEOUT_MS", "5000", 1);
    int fd2 = connect_loopback(srv2.port);
    assert(fd2 >= 0);

    test_worker_ctx_t ack2 = {.pool = pool, .inst_id = inst_id, .ack_result = "sent"};
    pthread_t         ack2_tid;
    assert(pthread_create(&ack2_tid, NULL, mock_ilink_test_ack_worker, &ack2) == 0);
    assert(send_all_http(fd2, post_req, (size_t)post_len) == 0);

    char    resp3[4096] = {0};
    ssize_t r3 = read_http_response(fd2, resp3, sizeof(resp3), 5000);
    pthread_join(ack2_tid, NULL);
    close(fd2);
    assert(r3 > 0);
    assert(strstr(resp3, "HTTP/1.1 200") != NULL);
    assert(strstr(resp3, "\"code\":0") != NULL);
    assert(strstr(resp3, "测试消息已成功发送至您的微信！") != NULL);

    stop_test_http_app(&srv2);

    free(jwt);
    unsetenv("MINEFOLIO_ILINK_TEST_TIMEOUT_MS");
    printf("  [OK] test_scheduler_controller_channel_test_paths\n");
}
