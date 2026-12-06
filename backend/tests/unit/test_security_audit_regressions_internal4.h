#pragma once

static void
test_db_dsn_redaction(void)
{
    printf("[10] Database DSN password redaction...\n");
    char out[256];

    db_redact_dsn("postgres://mf_user:s3cr3t@db.internal:5432/minefolio?sslmode=disable",
                  out,
                  sizeof(out));
    assert(strstr(out, "s3cr3t") == NULL);
    assert(strcmp(out, "postgres://mf_user:***@db.internal:5432/minefolio?sslmode=disable") == 0);

    db_redact_dsn("host=localhost port=5432 user=postgres password=my_top_secret dbname=mf",
                  out,
                  sizeof(out));
    assert(strstr(out, "my_top_secret") == NULL);
    assert(strcmp(out, "host=localhost port=5432 user=postgres password=*** dbname=mf") == 0);

    db_redact_dsn("host=localhost user=pg password='p@ss \\'with\\' spaces' dbname=mf",
                  out,
                  sizeof(out));
    assert(strstr(out, "spaces") == NULL);
    assert(strcmp(out, "host=localhost user=pg password=*** dbname=mf") == 0);

    db_redact_dsn("./data/minefolio.db", out, sizeof(out));
    assert(strcmp(out, "./data/minefolio.db") == 0);
}

static void
test_rate_limit_uses_peer_ip_when_proxy_untrusted(void)
{
    printf("[11] Rate limit uses real peer IP instead of untrusted-fwd bucket...\n");
    signal(SIGPIPE, SIG_IGN);
    config_secret_set_test_override("TRUST_PROXY", "0");
    unsetenv("MINEFOLIO_TRUST_PROXY");

    csrf_test_srv_t srv = {0};
    atomic_init(&srv.exited, 0);
    srv.port = csrf_pick_loopback_port();
    srv.app = csilk_app_new(NULL);
    assert(srv.app != NULL);

    csilk_config_t* cfg = csilk_app_config(srv.app);
    assert(cfg != NULL);
    csilk_server_config_t scfg = cfg->server;
    scfg.worker_threads = 1;
    scfg.idle_timeout_ms = 10000;
    csilk_app_set_server_config(srv.app, scfg);
    free(cfg);

    csilk_app_get(srv.app, "/healthz", csrf_test_ok_handler);
    csilk_app_use_group(srv.app, "/api", rate_limit_auth_middleware);
    csilk_app_post(srv.app, "/api/auth/login", csrf_test_ok_handler);

    srv.srv = csilk_app_server(srv.app);
    assert(srv.srv != NULL);
    assert(pthread_create(&srv.thread, NULL, csrf_test_srv_runner, &srv) == 0);

    bool ready = false;
    for (int i = 0; i < 200; i++) {
        if (atomic_load_explicit(&srv.exited, memory_order_acquire) != 0) {
            break;
        }
        int fd = csrf_connect_loopback(srv.port);
        if (fd >= 0) {
            const char* req = "GET /healthz HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
            char        resp[512] = {0};
            if (csrf_send_all(fd, req, strlen(req)) == 0 &&
                csrf_read_http_response(fd, resp, sizeof(resp), 500) > 0 &&
                strstr(resp, "HTTP/1.1 200") != NULL) {
                close(fd);
                ready = true;
                break;
            }
            close(fd);
        }
        struct timespec ts = {0, 15000000L};
        nanosleep(&ts, NULL);
    }
    assert(ready);

    char resp[2048];
    /* First 5 requests with distinct spoofed XFF + next 5 without XFF must share loopback peer bucket */
    for (int i = 0; i < 10; i++) {
        char req[512];
        if (i < 5) {
            snprintf(req,
                     sizeof(req),
                     "POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\n"
                     "X-Forwarded-For: 203.0.113.%d\r\nContent-Length: 2\r\n"
                     "Connection: close\r\n\r\n{}",
                     i + 1);
        } else {
            snprintf(req,
                     sizeof(req),
                     "POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\n"
                     "Content-Length: 2\r\nConnection: close\r\n\r\n{}");
        }
        csrf_send_http(srv.port, req, resp, sizeof(resp));
        assert(strstr(resp, "HTTP/1.1 200") != NULL);
    }

    /* 11th request even with a new spoofed XFF must hit 429 on the same peer IP */
    const char* req11 =
        "POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\n"
        "X-Forwarded-For: 198.51.100.99\r\nContent-Length: 2\r\n"
        "Connection: close\r\n\r\n{}";
    csrf_send_http(srv.port, req11, resp, sizeof(resp));
    assert(strstr(resp, "HTTP/1.1 429") != NULL);

    /* When TRUST_PROXY=1, rightmost XFF hop is authoritative; spoofed leftmost IPs share the proxy-appended bucket */
    config_secret_set_test_override("TRUST_PROXY", "1");
    for (int i = 0; i < 10; i++) {
        char req[512];
        snprintf(req,
                 sizeof(req),
                 "POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\n"
                 "X-Forwarded-For: 203.0.114.%d, 198.51.100.77\r\nContent-Length: 2\r\n"
                 "Connection: close\r\n\r\n{}",
                 i + 1);
        csrf_send_http(srv.port, req, resp, sizeof(resp));
        assert(strstr(resp, "HTTP/1.1 200") != NULL);
    }
    const char* req_proxy11 =
        "POST /api/auth/login HTTP/1.1\r\nHost: localhost\r\n"
        "X-Forwarded-For: 203.0.114.200, 198.51.100.77\r\nContent-Length: 2\r\n"
        "Connection: close\r\n\r\n{}";
    csrf_send_http(srv.port, req_proxy11, resp, sizeof(resp));
    assert(strstr(resp, "HTTP/1.1 429") != NULL);

    config_secret_set_test_override("TRUST_PROXY", "0");
    csilk_server_stop(srv.srv);
    pthread_join(srv.thread, NULL);
    csilk_app_free(srv.app);
}

static void
test_server_logout_revokes_token_version(csilk_db_pool_t* pool)
{
    printf("  [9] Testing auth_usecase_logout increments token_version...\n");
    mf_user_t before = {0};
    assert(mf_auth_repo_find_by_username(pool, "totp_replay_audit_u1", &before) == 0);
    auth_usecase_result_t lres = {0};
    assert(auth_usecase_logout(pool, before.id, &lres) == 0 && lres.code == 0);
    mf_user_t after = {0};
    assert(mf_auth_repo_get_by_id(pool, before.id, &after) == 0);
    assert(after.token_version == before.token_version + 1);
}

static void
test_totp_replay_and_window_hardening(csilk_db_pool_t* pool)
{
    printf("  [8] Testing TOTP replay rejection and configurable window...\n");
    setenv("JWT_SECRET", "test_totp_audit_jwt_secret_123456", 1);

    /* (a) Enable -> immediate login in same step succeeds, replay in same step is rejected */
    register_user_cmd_t reg1 = {.username = "totp_replay_audit_u1", .plain_password = "Password123!"};
    csilk_json_t*       reg1_data = NULL;
    auth_usecase_result_t ares = {0};
    assert(auth_usecase_register(pool, &reg1, NULL, &reg1_data, &ares) == 0);
    csilk_json_free(reg1_data);

    mf_user_t u1 = {0};
    assert(mf_auth_repo_find_by_username(pool, "totp_replay_audit_u1", &u1) == 0);
    csilk_json_t* setup_data = NULL;
    assert(auth_usecase_2fa_setup(pool, u1.id, &setup_data, &ares) == 0 && setup_data != NULL);
    const char* s1_ptr = csilk_json_get_string(setup_data, "secret");
    assert(s1_ptr && s1_ptr[0]);
    char secret1[128] = {0};
    snprintf(secret1, sizeof(secret1), "%s", s1_ptr);
    csilk_json_free(setup_data);

    char code1[8] = {0};
    assert(csilk_totp_generate_code(secret1, (uint64_t)time(NULL), code1, sizeof(code1)) == 0);

    enable_2fa_cmd_t en1 = {.user_id = u1.id, .code = code1};
    csilk_json_t*    en1_data = NULL;
    assert(auth_usecase_2fa_enable(pool, &en1, &en1_data, &ares) == 0);
    csilk_json_free(en1_data);

    login_user_cmd_t log1 = {.username = "totp_replay_audit_u1", .plain_password = "Password123!"};
    csilk_json_t*    log1_data = NULL;
    assert(auth_usecase_login(pool, &log1, NULL, &log1_data, &ares) == 0);
    const char* tok1 = csilk_json_get_string(log1_data, "temp_token");
    assert(tok1 && tok1[0]);

    verify_2fa_login_cmd_t v1 = {.temp_token = tok1, .code = code1};
    csilk_json_t*          v1_data = NULL;
    assert(auth_usecase_2fa_verify_login(pool, &v1, &v1_data, &ares) == 0);
    assert(ares.code == 0 && v1_data != NULL);
    csilk_json_free(v1_data);
    csilk_json_free(log1_data);

    /* Second login attempt within the same step with the same TOTP MUST fail */
    csilk_json_t* log1_replay_data = NULL;
    assert(auth_usecase_login(pool, &log1, NULL, &log1_replay_data, &ares) == 0);
    const char* tok1_replay = csilk_json_get_string(log1_replay_data, "temp_token");
    verify_2fa_login_cmd_t v1_replay = {.temp_token = tok1_replay, .code = code1};
    csilk_json_t*          v1_replay_data = NULL;
    assert(auth_usecase_2fa_verify_login(pool, &v1_replay, &v1_replay_data, &ares) != 0);
    assert(ares.code == 1002);
    csilk_json_free(v1_replay_data);
    csilk_json_free(log1_replay_data);

    /* (b) Default ±2 window rejects -4 step code, configurable MINEFOLIO_TOTP_WINDOW_STEPS=5 allows it */
    unsetenv("MINEFOLIO_TOTP_WINDOW_STEPS");
    register_user_cmd_t reg2 = {.username = "totp_window_audit_u2", .plain_password = "Password123!"};
    csilk_json_t*       reg2_data = NULL;
    assert(auth_usecase_register(pool, &reg2, NULL, &reg2_data, &ares) == 0);
    csilk_json_free(reg2_data);

    mf_user_t u2 = {0};
    assert(mf_auth_repo_find_by_username(pool, "totp_window_audit_u2", &u2) == 0);
    setup_data = NULL;
    assert(auth_usecase_2fa_setup(pool, u2.id, &setup_data, &ares) == 0 && setup_data != NULL);
    char secret2[128] = {0};
    snprintf(secret2, sizeof(secret2), "%s", csilk_json_get_string(setup_data, "secret"));
    csilk_json_free(setup_data);

    char cur2[8] = {0};
    assert(csilk_totp_generate_code(secret2, (uint64_t)time(NULL), cur2, sizeof(cur2)) == 0);

    enable_2fa_cmd_t en2 = {.user_id = u2.id, .code = cur2};
    csilk_json_t*    en2_data = NULL;
    assert(auth_usecase_2fa_enable(pool, &en2, &en2_data, &ares) == 0);
    csilk_json_free(en2_data);

    login_user_cmd_t log2 = {.username = "totp_window_audit_u2", .plain_password = "Password123!"};
    csilk_json_t*    log2_data = NULL;
    assert(auth_usecase_login(pool, &log2, NULL, &log2_data, &ares) == 0);
    const char* tok2 = csilk_json_get_string(log2_data, "temp_token");

    char drift4[8] = {0};
    assert(csilk_totp_generate_code(secret2, (uint64_t)time(NULL) - 120, drift4, sizeof(drift4)) == 0);

    verify_2fa_login_cmd_t v2_fail = {.temp_token = tok2, .code = drift4};
    csilk_json_t*          v2_data = NULL;
    assert(auth_usecase_2fa_verify_login(pool, &v2_fail, &v2_data, &ares) != 0);
    assert(ares.code == 1002);
    csilk_json_free(v2_data);

    setenv("MINEFOLIO_TOTP_WINDOW_STEPS", "5", 1);
    v2_data = NULL;
    assert(auth_usecase_2fa_verify_login(pool, &v2_fail, &v2_data, &ares) == 0);
    assert(ares.code == 0 && v2_data != NULL);
    csilk_json_free(v2_data);
    csilk_json_free(log2_data);
    unsetenv("MINEFOLIO_TOTP_WINDOW_STEPS");
}

static void
test_stage1_im_nonce_and_multi_card_executed(csilk_db_pool_t* pool)
{
    printf("[10] Stage 1 IM bind/chat tokens, custom nonce & multi-card executed persistence...\n");

    ai_confirmation_set_secret("test_stage1_confirm_secret_32bytes!");
    ai_confirmation_reset_nonce_cache();
    int64_t exp_ts = (int64_t)time(NULL) + 120;
    assert(ai_confirmation_consume_custom_nonce("im_bind:stage1_jti_abc", 1, exp_ts) ==
           AI_CONFIRM_OK);
    assert(ai_confirmation_consume_custom_nonce("im_bind:stage1_jti_abc", 1, exp_ts) ==
           AI_CONFIRM_ERR_REPLAY);

    char* bind_tok = jwt_generate_im_bind_token(NULL, 1, 0, 180);
    assert(bind_tok != NULL && strstr(bind_tok, ".") != NULL);
    free(bind_tok);

    char* chat_tok = jwt_generate_im_chat_token(NULL, 1, 0, "wechat", "wx_u_001", 3600);
    assert(chat_tok != NULL && strstr(chat_tok, ".") != NULL);
    free(chat_tok);

    /* Ensure multi-card content & tool_calls only update the card matching draft_token */
    mf_user_t u1 = {0};
    int64_t   uid = 1;
    if (mf_auth_repo_find_by_username(pool, "sec_audit_user", &u1) == 0) {
        uid = u1.id;
    }
    int64_t sid = mf_ai_session_insert(pool, uid, "MultiCard", "mock", "mockai");
    assert(sid > 0);

    const char* multi_content =
        "卡片1:\n```action\n{\"action_type\":\"add_expense\",\"status\":\"executed\","
        "\"draft_token\":\"tok_card_1\"}\n```\n\n"
        "卡片2:\n```action\n{\"action_type\":\"add_expense\",\"status\":\"pending\","
        "\"draft_token\":\"tok_card_2\"}\n```\n";
    const char* multi_tc =
        "[{\"id\":\"c1\",\"name\":\"propose_add_expense\",\"arguments\":\"{}\","
        "\"result\":\"{\\\"status\\\":\\\"executed\\\",\\\"draft_token\\\":\\\"tok_card_1\\\"}\"},"
        "{\"id\":\"c2\",\"name\":\"propose_add_expense\",\"arguments\":\"{}\","
        "\"result\":\"{\\\"status\\\":\\\"pending\\\",\\\"draft_token\\\":\\\"tok_card_2\\\"}\"}]";

    int64_t mid =
        mf_ai_message_insert(pool, sid, "assistant", multi_content, "mock", NULL, multi_tc);
    assert(mid > 0);

    assert(mf_ai_repo_mark_draft_executed(pool, uid, "tok_card_2") == 0);

    int64_t       msg_total = 0;
    csilk_json_t* msgs = mf_ai_message_list(pool, sid, 1, 10, &msg_total);
    assert(msgs && msg_total == 1 && csilk_json_array_size(msgs) == 1);
    const csilk_json_t* m = csilk_json_array_get(msgs, 0);
    const char*         c_after = csilk_json_get_string(m, "content");
    const char*         tc_after = csilk_json_get_string(m, "tool_calls");
    assert(c_after != NULL && tc_after != NULL);

    /* Verify card 2 in content is now executed and card 1 stayed executed */
    const char* p_c2 = strstr(c_after, "tok_card_2");
    assert(p_c2 != NULL);
    /* Look back within 120 bytes before tok_card_2 for "executed" */
    size_t back_off = (size_t)(p_c2 - c_after) > 120 ? (size_t)(p_c2 - c_after - 120) : 0;
    assert(strstr(c_after + back_off, "\"executed\"") != NULL);

    /* Parse updated tool_calls JSON array and confirm both entries have status=executed cleanly */
    csilk_json_t* tc_arr = csilk_json_parse(tc_after);
    assert(tc_arr && csilk_json_is_array(tc_arr) && csilk_json_array_size(tc_arr) == 2);
    for (size_t i = 0; i < 2; i++) {
        const char* rstr = csilk_json_get_string(csilk_json_array_get(tc_arr, i), "result");
        assert(rstr != NULL);
        csilk_json_t* robj = csilk_json_parse(rstr);
        assert(robj && strcmp(csilk_json_get_string(robj, "status"), "executed") == 0);
        csilk_json_free(robj);
    }
    csilk_json_free(tc_arr);
    csilk_json_free(msgs);

    /* Stage 2: MCP enabled on create honored, memory error propagation, message_list NULL total */
    mf_mcp_create_cmd_t dis_cmd = {
        .user_id = uid,
        .name = "disabled_mcp_s2",
        .transport = "http",
        .url = "https://8.8.8.8/mcp",
        .timeout_ms = 5000,
        .has_enabled = true,
        .enabled = false,
    };
    int64_t                 dis_id = 0;
    mf_mcp_usecase_result_t dis_res = {0};
    assert(mf_mcp_usecase_create(pool, &dis_cmd, &dis_id, &dis_res) == 0 && dis_id > 0);
    mf_mcp_server_t fetched_dis = {0};
    assert(mf_mcp_server_repo_find_by_id(pool, uid, dis_id, &fetched_dis) == 0);
    assert(fetched_dis.enabled == false);

    assert(mf_ai_memory_repo_list(NULL, 1, 0, true, NULL) == NULL);
    assert(mf_ai_memory_repo_count(NULL, 1) == -1);
    csilk_json_t* msgs_no_tot = mf_ai_message_list(pool, sid, 1, 10, NULL);
    assert(msgs_no_tot != NULL && csilk_json_array_size(msgs_no_tot) == 1);
    csilk_json_free(msgs_no_tot);
}
