#pragma once

static void
test_secret_path_traversal_and_mcp_crlf(void)
{
    printf("[5] config_secret_get traversal, mf_mcp_secret_ref_valid, MCP HTTP CRLF defense...\n");

    char sec_buf[256] = {0};
    assert(config_secret_get("../../etc/passwd", sec_buf, sizeof(sec_buf)) == NULL);
    assert(config_secret_get("foo/bar", sec_buf, sizeof(sec_buf)) == NULL);
    assert(config_secret_get("MINEFOLIO_../../etc/passwd", sec_buf, sizeof(sec_buf)) == NULL);
    assert(config_secret_get("MINEFOLIO_", sec_buf, sizeof(sec_buf)) == NULL);

    assert(mf_mcp_secret_ref_valid("JWT_SECRET") == false);
    assert(mf_mcp_secret_ref_valid("MCP_SECRET_../x") == false);
    assert(mf_mcp_secret_ref_valid("MCP_SECRET_") == false);
    assert(mf_mcp_secret_ref_valid("MCP_SECRET_BAD-NAME") == false);
    assert(mf_mcp_secret_ref_valid(NULL) == false);
    assert(mf_mcp_secret_ref_valid("") == false);
    assert(mf_mcp_secret_ref_valid("MCP_SECRET_GITHUB_TOKEN") == true);
    assert(mf_mcp_secret_ref_valid("MCP_SECRET_a1_B2") == true);

    /* Spin up local loopback HTTP mock to verify assembled wire headers */
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    assert(lfd >= 0);
    int yes = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(lfd, (struct sockaddr*)&addr, sizeof(addr)) == 0);
    assert(listen(lfd, 8) == 0);

    socklen_t alen = sizeof(addr);
    assert(getsockname(lfd, (struct sockaddr*)&addr, &alen) == 0);
    int port = (int)ntohs(addr.sin_port);

    mock_mcp_http_srv_t srv = {.listen_fd = lfd, .expected_reqs = 4};
    pthread_t           th;
    assert(pthread_create(&th, NULL, mock_mcp_http_server_thread, &srv) == 0);

    config_secret_set_test_mode(true);
    config_secret_set_test_override("MINEFOLIO_MCP_ALLOW_LOCAL", "1");
    config_secret_set_test_override("MCP_SECRET_TEST_CRLF", "tok\r\nX-Injected-Auth: evil");
    config_secret_set_test_override("MCP_SECRET_TEST_GOOD", "valid_mcp_token_99");

    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/mcp", port);

    /* Req 1: headers_json with CRLF in value and key must be skipped while good header remains */
    {
        mf_mcp_server_t s = {
            .name = "hdr_crlf",
            .transport = MCP_TRANSPORT_HTTP,
            .timeout_ms = 5000,
        };
        snprintf(s.url, sizeof(s.url), "%s", url);
        snprintf(s.headers_json,
                 sizeof(s.headers_json),
                 "{\"X-Good\":\"ok\",\"X-Bad-Val\":\"a\\r\\nX-Injected: evil\",\"X-Bad\\nKey\":\"1\"}");
        mf_mcp_client_t* c = mf_mcp_client_new(&s);
        assert(c != NULL);
        char  err[256] = {0};
        char* resp = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
        assert(resp != NULL);
        free(resp);
        mf_mcp_client_free(c);

        assert(strstr(srv.captured[0], "X-Good: ok") != NULL);
        assert(strstr(srv.captured[0], "X-Injected:") == NULL);
        assert(strstr(srv.captured[0], "X-Bad-Val:") == NULL);
        assert(strstr(srv.captured[0], "X-Bad") == NULL);
    }

    /* Req 2: secret_ref token containing CRLF must not be emitted in Authorization header */
    {
        mf_mcp_server_t s = {
            .name = "sec_crlf",
            .transport = MCP_TRANSPORT_HTTP,
            .timeout_ms = 5000,
        };
        snprintf(s.url, sizeof(s.url), "%s", url);
        snprintf(s.secret_ref, sizeof(s.secret_ref), "MCP_SECRET_TEST_CRLF");
        mf_mcp_client_t* c = mf_mcp_client_new(&s);
        assert(c != NULL);
        char  err[256] = {0};
        char* resp = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
        assert(resp != NULL);
        free(resp);
        mf_mcp_client_free(c);

        assert(strstr(srv.captured[1], "X-Injected-Auth:") == NULL);
        assert(strstr(srv.captured[1], "Authorization:") == NULL);
    }

    /* Req 3: non-MCP_SECRET_ secret_ref must not be read/sent even if present in config/env */
    {
        mf_mcp_server_t s = {
            .name = "sec_non_allow",
            .transport = MCP_TRANSPORT_HTTP,
            .timeout_ms = 5000,
        };
        snprintf(s.url, sizeof(s.url), "%s", url);
        snprintf(s.secret_ref, sizeof(s.secret_ref), "JWT_SECRET");
        mf_mcp_client_t* c = mf_mcp_client_new(&s);
        assert(c != NULL);
        char  err[256] = {0};
        char* resp = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
        assert(resp != NULL);
        free(resp);
        mf_mcp_client_free(c);

        assert(strstr(srv.captured[2], "Authorization:") == NULL);
        assert(strstr(srv.captured[2], "test_jwt_secret_sec_regressions_32b") == NULL);
    }

    /* Req 4: valid MCP_SECRET_* token without CRLF is sent in Authorization header */
    {
        mf_mcp_server_t s = {
            .name = "sec_good",
            .transport = MCP_TRANSPORT_HTTP,
            .timeout_ms = 5000,
        };
        snprintf(s.url, sizeof(s.url), "%s", url);
        snprintf(s.secret_ref, sizeof(s.secret_ref), "MCP_SECRET_TEST_GOOD");
        mf_mcp_client_t* c = mf_mcp_client_new(&s);
        assert(c != NULL);
        char  err[256] = {0};
        char* resp = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
        assert(resp != NULL);
        free(resp);
        mf_mcp_client_free(c);

        assert(strstr(srv.captured[3], "Authorization: Bearer valid_mcp_token_99") != NULL);
    }

    pthread_join(th, NULL);
    close(lfd);
    config_secret_set_test_override("MINEFOLIO_MCP_ALLOW_LOCAL", NULL);
    config_secret_set_test_override("MCP_SECRET_TEST_CRLF", NULL);
    config_secret_set_test_override("MCP_SECRET_TEST_GOOD", NULL);
}
