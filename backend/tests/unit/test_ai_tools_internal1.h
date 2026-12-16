#pragma once

static void*
registry_reader_worker(void* arg)
{
    const registry_race_expect_t* exp = (const registry_race_expect_t*)arg;
    for (int iter = 0; iter < 2000; iter++) {
        size_t           all_cnt = 0;
        size_t           full_cnt = 0;
        size_t           ro_cnt = 0;
        const ai_tool_t**      all = ai_tool_list_all(&all_cnt);
        const csilk_ai_tool_t* full = ai_tool_get_csilk_definitions(&full_cnt);
        const csilk_ai_tool_t* ro = ai_tool_get_readonly_csilk_definitions(&ro_cnt);

        assert(all != NULL && all_cnt == exp->expected_all);
        assert(full != NULL && full_cnt == exp->expected_full);
        assert(ro != NULL && ro_cnt == exp->expected_ro);
        assert(ro_cnt <= full_cnt && full_cnt <= all_cnt);

        for (size_t i = 0; i < full_cnt; i++) {
            assert(full[i].function.name != NULL && full[i].function.name[0] != '\0');
            const ai_tool_t* meta = ai_tool_find(full[i].function.name);
            assert(meta != NULL && !meta->internal_only);
        }
        for (size_t i = 0; i < ro_cnt; i++) {
            assert(ro[i].function.name != NULL && ro[i].function.name[0] != '\0');
            const ai_tool_t* meta = ai_tool_find(ro[i].function.name);
            assert(meta != NULL && !meta->internal_only && !meta->is_mutation);
        }
    }
    return NULL;
}

static void
test_registry_thread_safety(void)
{
    printf("[Test Registry Concurrency] Spawning 8 reader threads...\n");
    registry_race_expect_t exp = {0};
    assert(ai_tool_list_all(&exp.expected_all) != NULL && exp.expected_all > 0);
    assert(ai_tool_get_csilk_definitions(&exp.expected_full) != NULL && exp.expected_full > 0);
    assert(ai_tool_get_readonly_csilk_definitions(&exp.expected_ro) != NULL && exp.expected_ro > 0);

    pthread_t tids[8];
    for (int i = 0; i < 8; i++) {
        int rc = pthread_create(&tids[i], NULL, registry_reader_worker, &exp);
        assert(rc == 0);
    }
    for (int i = 0; i < 8; i++) {
        pthread_join(tids[i], NULL);
    }
    printf("[Test Registry Concurrency] PASS: 8 threads x 2000 iterations race-free\n");
}

static void
init_test_db(const char* db_path)
{
    setenv("MINEFOLIO_DB_DRIVER", "sqlite", 1);
    setenv("MINEFOLIO_DB_DSN", db_path, 1);
    setenv("MINEFOLIO_JWT_SECRET", "test_ai_tools_jwt_secret_32bytes_len", 1);
    csilk_db_pool_t* pool = mf_test_db_setup(db_path);
    assert(pool != NULL);
}


static void
test_ai_ssrf_url_validation(void)
{
    printf("[Test SSRF] Testing mf_ai_rule_validate_url...\n");
    /* Null & empty */
    assert(!mf_ai_rule_validate_url(NULL, 4096));
    assert(!mf_ai_rule_validate_url("", 4096));

    /* Scheme checks: use RFC 5737 public IP literals to avoid live runner DNS flakiness */
    assert(mf_ai_rule_validate_url("https://203.0.113.10/blog/test", 4096));
    assert(mf_ai_rule_validate_url("http://198.51.100.42/path?a=1&b=2", 4096));
    assert(!mf_ai_rule_validate_url("ftp://example.com", 4096));
    assert(!mf_ai_rule_validate_url("file:///etc/passwd", 4096));
    assert(!mf_ai_rule_validate_url("javascript:alert(1)", 4096));

    /* Loopback & Localhost */
    assert(!mf_ai_rule_validate_url("http://localhost/admin", 4096));
    assert(!mf_ai_rule_validate_url("http://localhost:8080/api", 4096));
    assert(!mf_ai_rule_validate_url("http://127.0.0.1:8080/api", 4096));
    assert(!mf_ai_rule_validate_url("http://127.0.0.2:3000", 4096));
    assert(!mf_ai_rule_validate_url("http://0.0.0.0", 4096));
    assert(!mf_ai_rule_validate_url("http://0:8080", 4096));
    assert(!mf_ai_rule_validate_url("http://017700000001:8080/", 4096));
    assert(!mf_ai_rule_validate_url("http://2130706433:8080/", 4096));
    assert(!mf_ai_rule_validate_url("http://0x7f000001:8080/", 4096));
    assert(!mf_ai_rule_validate_url("http://[::1]:8080", 4096));
    assert(!mf_ai_rule_validate_url("http://::1", 4096));
    assert(!mf_ai_rule_validate_url("http://[::ffff:127.0.0.1]:8080", 4096));

    /* Private IPv4 subnets */
    assert(!mf_ai_rule_validate_url("http://10.0.0.1/status", 4096));
    assert(!mf_ai_rule_validate_url("http://10.255.255.255", 4096));
    assert(!mf_ai_rule_validate_url("http://192.168.1.100", 4096));
    assert(!mf_ai_rule_validate_url("http://192.168.0.1:80", 4096));
    assert(!mf_ai_rule_validate_url("http://172.16.5.1", 4096));
    assert(!mf_ai_rule_validate_url("http://172.31.255.255", 4096));
    assert(mf_ai_rule_validate_url("http://172.15.0.1", 4096));  /* Public 172.15 */
    assert(mf_ai_rule_validate_url("http://172.32.0.1", 4096));  /* Public 172.32 */
    assert(!mf_ai_rule_validate_url("http://169.254.1.1", 4096)); /* Link-local */
    /* Private TLD domains (SEC-03) */
    assert(!mf_ai_rule_validate_url("http://service.local/api", 4096));
    assert(!mf_ai_rule_validate_url("http://meta.internal/latest", 4096));
    assert(!mf_ai_rule_validate_url("http://nas.lan/share", 4096));
    assert(!mf_ai_rule_validate_url("http://gateway.home.arpa/status", 4096));

    /* Length limits */
    char long_url[5000];
    memset(long_url, 'a', sizeof(long_url));
    memcpy(long_url, "https://203.0.113.1/", 20);
    long_url[4000] = '\0';
    assert(mf_ai_rule_validate_url(long_url, 4096)); /* 4000 <= 4096 */

    memset(long_url + 4000, 'b', 97);
    long_url[4097] = '\0';
    assert(!mf_ai_rule_validate_url(long_url, 4096)); /* 4097 > 4096 */
    printf("[Test SSRF] PASS: mf_ai_rule_validate_url verified\n");
}

/** iLink query+confirm 能力档白名单：只能取到 propose_*，绝不包含 internal_only 的 confirm_*。 */
static void
test_im_bookkeeping_tool_subset(void)
{
    static const char* const names[] = {
        "propose_daily_expense", "confirm_proposed_expense", "confirm_proposed_transfer",
        "confirm_l3_skill", "no_such_tool"};
    csilk_ai_tool_t subset[8] = {0};
    size_t          n = ai_tool_get_csilk_definitions_subset(names, 4, subset, 8);
    assert(n == 1);
    assert(strcmp(subset[0].function.name, "propose_daily_expense") == 0);

    size_t                 ro_count = 0;
    const csilk_ai_tool_t* ro = ai_tool_get_readonly_csilk_definitions(&ro_count);
    assert(ro != NULL);
    for (size_t i = 0; i < ro_count; i++) {
        assert(strcmp(ro[i].function.name, "propose_daily_expense") != 0);
        assert(strcmp(ro[i].function.name, "confirm_proposed_expense") != 0);
    }
    printf("[Test IM Bookkeeping Whitelist] PASS: propose only, no confirm tools\n");
}
