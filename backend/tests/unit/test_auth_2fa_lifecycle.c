#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "common/mf_totp.h"
#include "common/mf_totp_crypto.h"
#include "common/db.h"
#include "common/jwt.h"
#include "config/secret.h"
#include "application/auth/commands.h"
#include "application/auth/dtos.h"
#include "application/auth/usecases.h"
#include "application/ai/im_bot_usecases.h"
#include "domain/auth/repository.h"

int main(void) {
    printf("=== Running test_auth_2fa_lifecycle ===\n");
    unlink("/tmp/test_auth_2fa_lifecycle.db");
    setenv("MINEFOLIO_DB_DSN", "/tmp/test_auth_2fa_lifecycle.db", 1);
    setenv("DB_DRIVER", "sqlite", 1);
    setenv("JWT_SECRET", "test_secret_for_2fa_unit_tests_123456", 1);

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);

    /* 1. 测试 jwt_generate_temp_token 生成的载荷规范 */
    char* temp_token = jwt_generate_temp_token(NULL, 9999, 5, 300);
    assert(temp_token != NULL);

    csilk_jwt_options_t opts = {
        .algorithm = CSILK_JWT_HS256,
        .flags = CSILK_JWT_REQUIRE_EXP,
        .leeway_sec = 0,
    };
    const char* secret = "test_secret_for_2fa_unit_tests_123456";
    csilk_json_t* payload = csilk_jwt_verify_options(NULL, temp_token, secret, strlen(secret), &opts);
    assert(payload != NULL);

    int64_t sub = (int64_t)csilk_json_get_number(payload, "sub");
    int v = (int)csilk_json_get_number(payload, "v");
    const char* type = csilk_json_get_string(payload, "type");
    int64_t iat = (int64_t)csilk_json_get_number(payload, "iat");
    int64_t exp = (int64_t)csilk_json_get_number(payload, "exp");

    assert(sub == 9999);
    assert(v == 5);
    assert(type != NULL && strcmp(type, "2fa_pending") == 0);
    assert(exp - iat == 300);
    csilk_json_free(payload);
    printf("PASS: test_temp_token_claims\n");

    /* 2. 创建测试用户并开启 TOTP */
    register_user_cmd_t reg_cmd = {
        .username = "user_2fa_test",
        .plain_password = "Password123!",
    };
    csilk_json_t* reg_data = NULL;
    auth_usecase_result_t reg_res = {0};
    assert(auth_usecase_register(pool, &reg_cmd, NULL, &reg_data, &reg_res) == 0);
    csilk_json_free(reg_data);

    mf_user_t test_user = {0};
    assert(mf_auth_repo_find_by_username(pool, "user_2fa_test", &test_user) == 0);
    int64_t test_uid = test_user.id;
    assert(test_uid > 0);

    /* 手动设置 TOTP secret 并启用 */
    mf_auth_repo_set_totp_secret(pool, test_uid, "JBSWY3DPEHPK3PXP");
    mf_auth_repo_enable_totp(pool, test_uid, "[\"BACKUP01\"]");

    /* 验证 find_by_username 能正确解析 totp_enabled 与 totp_backup_codes */
    memset(&test_user, 0, sizeof(test_user));
    assert(mf_auth_repo_find_by_username(pool, "user_2fa_test", &test_user) == 0);
    assert(test_user.totp_enabled == true);
    assert(strcmp(test_user.totp_backup_codes, "[\"BACKUP01\"]") == 0);

    /* 3. 测试 2FA 开启后普通登录必须返回 require_2fa: true，禁止直接发放正式 Token */
    login_user_cmd_t login_cmd = {
        .username = "user_2fa_test",
        .plain_password = "Password123!",
    };
    csilk_json_t* login_data = NULL;
    auth_usecase_result_t login_res = {0};
    assert(auth_usecase_login(pool, &login_cmd, NULL, &login_data, &login_res) == 0);
    assert(login_res.code == 0);
    assert(login_data != NULL);
    assert(csilk_json_as_bool(csilk_json_get(login_data, "require_2fa"), false) == true);
    const char* login_temp_tok = csilk_json_get_string(login_data, "temp_token");
    assert(login_temp_tok != NULL && strlen(login_temp_tok) > 10);
    assert(csilk_json_get(login_data, "token") == NULL);
    printf("PASS: test_login_requires_2fa_when_enabled\n");

    /* 用生成的 temp_token 与备份码进行 2FA 验证登录，确保能正常换取正式 Token */
    verify_2fa_login_cmd_t verify_cmd_ok = {
        .temp_token = login_temp_tok,
        .code = "BACKUP01",
    };
    csilk_json_t* verify_ok_data = NULL;
    auth_usecase_result_t verify_ok_res = {0};
    assert(auth_usecase_2fa_verify_login(pool, &verify_cmd_ok, &verify_ok_data, &verify_ok_res) == 0);
    assert(verify_ok_res.code == 0 && verify_ok_data != NULL);
    assert(csilk_json_get_string(verify_ok_data, "token") != NULL);
    csilk_json_free(verify_ok_data);
    csilk_json_free(login_data);
    printf("PASS: test_2fa_verify_login_succeeds_with_backup_code\n");

    /* 测试备份码大小写容错：DB 中存为大写 BACKUP02，用户输入小写 backup02 亦应核销成功 */
    mf_auth_repo_enable_totp(pool, test_uid, "[\"BACKUP02\"]");
    login_data = NULL;
    memset(&login_res, 0, sizeof(login_res));
    assert(auth_usecase_login(pool, &login_cmd, NULL, &login_data, &login_res) == 0);
    const char* temp_tok_case = csilk_json_get_string(login_data, "temp_token");
    verify_2fa_login_cmd_t verify_cmd_lower = {
        .temp_token = temp_tok_case,
        .code = "  backup02  ",
    };
    csilk_json_t* verify_lower_data = NULL;
    auth_usecase_result_t verify_lower_res = {0};
    assert(auth_usecase_2fa_verify_login(pool, &verify_cmd_lower, &verify_lower_data, &verify_lower_res) == 0);
    assert(verify_lower_res.code == 0 && verify_lower_data != NULL);
    csilk_json_free(verify_lower_data);
    csilk_json_free(login_data);
    printf("PASS: test_2fa_verify_login_backup_code_case_and_spaces_tolerant\n");

    /* 测试 TOTP 动态码全角数字 (如 １２３４５６) 与 150s (5步) 时钟漂移校验通过
     * (通过 MINEFOLIO_TOTP_WINDOW_STEPS=6 显式放宽步长窗口以预留 1 步边界余量，
     *  先完成 bcrypt 登录再生成动态码，且先于当前步校验以保持防重放单调性) */
    setenv("MINEFOLIO_TOTP_WINDOW_STEPS", "6", 1);
    login_data = NULL;
    memset(&login_res, 0, sizeof(login_res));
    assert(auth_usecase_login(pool, &login_cmd, NULL, &login_data, &login_res) == 0);
    const char* temp_tok_fw = csilk_json_get_string(login_data, "temp_token");

    char drift_totp[8] = {0};
    assert(mf_totp_generate_code("JBSWY3DPEHPK3PXP", (uint64_t)time(NULL) - 150, drift_totp, sizeof(drift_totp)) == 0);
    char fullwidth_totp[32] = {0};
    size_t fw_len = 0;
    for (int i = 0; i < 6; i++) {
        fullwidth_totp[fw_len++] = (char)0xEF;
        fullwidth_totp[fw_len++] = (char)0xBC;
        fullwidth_totp[fw_len++] = (char)(0x90 + (drift_totp[i] - '0'));
    }
    fullwidth_totp[fw_len] = '\0';

    verify_2fa_login_cmd_t verify_cmd_fw = {
        .temp_token = temp_tok_fw,
        .code = fullwidth_totp,
    };
    csilk_json_t* verify_fw_data = NULL;
    auth_usecase_result_t verify_fw_res = {0};
    assert(auth_usecase_2fa_verify_login(pool, &verify_cmd_fw, &verify_fw_data, &verify_fw_res) == 0);
    assert(verify_fw_res.code == 0 && verify_fw_data != NULL);
    csilk_json_free(verify_fw_data);
    csilk_json_free(login_data);
    unsetenv("MINEFOLIO_TOTP_WINDOW_STEPS");
    printf("PASS: test_2fa_verify_login_fullwidth_digits_and_clock_drift_tolerant\n");

    /* 测试 TOTP 动态码带空格容错 (如 123 456) */
    login_data = NULL;
    memset(&login_res, 0, sizeof(login_res));
    assert(auth_usecase_login(pool, &login_cmd, NULL, &login_data, &login_res) == 0);
    const char* temp_tok_totp = csilk_json_get_string(login_data, "temp_token");

    char valid_totp[8] = {0};
    assert(mf_totp_generate_code("JBSWY3DPEHPK3PXP", (uint64_t)time(NULL), valid_totp, sizeof(valid_totp)) == 0);
    char totp_with_space[16] = {0};
    snprintf(totp_with_space, sizeof(totp_with_space), " %.3s %.3s ", valid_totp, valid_totp + 3);

    verify_2fa_login_cmd_t verify_cmd_totp = {
        .temp_token = temp_tok_totp,
        .code = totp_with_space,
    };
    csilk_json_t* verify_totp_data = NULL;
    auth_usecase_result_t verify_totp_res = {0};
    assert(auth_usecase_2fa_verify_login(pool, &verify_cmd_totp, &verify_totp_data, &verify_totp_res) == 0);
    assert(verify_totp_res.code == 0 && verify_totp_data != NULL);
    csilk_json_free(verify_totp_data);
    csilk_json_free(login_data);
    printf("PASS: test_2fa_verify_login_totp_with_space_tolerant\n");

    /* 测试备份码无连字符 (如 A1B2C3D4) 亦能核销成功 */
    mf_auth_repo_enable_totp(pool, test_uid, "[\"a1b2-c3d4\"]");
    login_data = NULL;
    memset(&login_res, 0, sizeof(login_res));
    assert(auth_usecase_login(pool, &login_cmd, NULL, &login_data, &login_res) == 0);
    const char* temp_tok_nodash = csilk_json_get_string(login_data, "temp_token");
    verify_2fa_login_cmd_t verify_cmd_nodash = {
        .temp_token = temp_tok_nodash,
        .code = "A1B2C3D4",
    };
    csilk_json_t* verify_nodash_data = NULL;
    auth_usecase_result_t verify_nodash_res = {0};
    assert(auth_usecase_2fa_verify_login(pool, &verify_cmd_nodash, &verify_nodash_data, &verify_nodash_res) == 0);
    assert(verify_nodash_res.code == 0 && verify_nodash_data != NULL);
    csilk_json_free(verify_nodash_data);
    csilk_json_free(login_data);
    printf("PASS: test_2fa_verify_login_backup_code_nodash_and_case_tolerant\n");

    /* 测试验证失败时返回诊断时间戳 server_unix_ts */
    login_data = NULL;
    memset(&login_res, 0, sizeof(login_res));
    assert(auth_usecase_login(pool, &login_cmd, NULL, &login_data, &login_res) == 0);
    const char* temp_tok_fail = csilk_json_get_string(login_data, "temp_token");
    verify_2fa_login_cmd_t verify_cmd_fail = {
        .temp_token = temp_tok_fail,
        .code = "000000",
    };
    csilk_json_t* verify_fail_data = NULL;
    auth_usecase_result_t verify_fail_res = {0};
    assert(auth_usecase_2fa_verify_login(pool, &verify_cmd_fail, &verify_fail_data, &verify_fail_res) != 0);
    assert(verify_fail_res.code == 1002);
    assert(verify_fail_data != NULL);
    assert(csilk_json_get(verify_fail_data, "server_unix_ts") != NULL);
    assert(csilk_json_get(verify_fail_data, "hint") != NULL);
    csilk_json_free(verify_fail_data);
    csilk_json_free(login_data);
    printf("PASS: test_2fa_verify_login_failure_surfaces_diagnostic_data\n");

    /* 4. 测试 auth_usecase_2fa_verify_login 拒绝非 2fa_pending 的普通 token */
    char* normal_token = jwt_generate_token(NULL, test_uid, 0);
    assert(normal_token != NULL);

    verify_2fa_login_cmd_t verify_cmd_bad = {
        .temp_token = normal_token,
        .code = "123456",
    };
    csilk_json_t* verify_data = NULL;
    auth_usecase_result_t verify_res = {0};
    int rc = auth_usecase_2fa_verify_login(pool, &verify_cmd_bad, &verify_data, &verify_res);
    assert(rc != 0 || verify_res.code != 0);
    printf("PASS: test_2fa_verify_login_rejects_normal_token\n");
    free(normal_token);

    /* 4. 测试 auth_usecase_2fa_disable: 无密码无code必须被拒绝 (1002) */
    disable_2fa_cmd_t dis_cmd_empty = {
        .user_id = test_uid,
        .password = NULL,
        .code = NULL,
    };
    auth_usecase_result_t dis_res = {0};
    rc = auth_usecase_2fa_disable(pool, &dis_cmd_empty, NULL, &dis_res);
    assert(rc != 0 && dis_res.code == 1002);
    printf("PASS: test_2fa_disable_rejects_empty_credentials\n");

    /* 5. 测试 auth_usecase_2fa_disable: 错误密码必须被拒绝 (1002) */
    disable_2fa_cmd_t dis_cmd_wrong_pw = {
        .user_id = test_uid,
        .password = "WrongPassword!",
        .code = NULL,
    };
    memset(&dis_res, 0, sizeof(dis_res));
    rc = auth_usecase_2fa_disable(pool, &dis_cmd_wrong_pw, NULL, &dis_res);
    assert(rc != 0 && dis_res.code == 1002);
    printf("PASS: test_2fa_disable_rejects_wrong_password\n");

    /* 6. 测试 auth_usecase_2fa_disable: 正确密码解绑成功 */
    disable_2fa_cmd_t dis_cmd_ok = {
        .user_id = test_uid,
        .password = "Password123!",
        .code = NULL,
    };
    memset(&dis_res, 0, sizeof(dis_res));
    rc = auth_usecase_2fa_disable(pool, &dis_cmd_ok, NULL, &dis_res);
    assert(rc == 0 && dis_res.code == 0);
    printf("PASS: test_2fa_disable_succeeds_with_correct_password\n");

    /* 7. 测试被禁用用户调用 im_bot_usecase_bind_auth 必须被 1004 拒绝 */
    assert(mf_auth_repo_set_disabled(pool, test_uid, true) == 0);
    csilk_json_t* bind_data = NULL;
    int bind_code = 0;
    char bind_err[256] = {0};
    int bind_rc = im_bot_usecase_bind_auth(pool,
                                           NULL,
                                           "qq",
                                           "qq_disabled_test",
                                           "user_2fa_test",
                                           "Password123!",
                                           &bind_data,
                                           &bind_code,
                                           bind_err,
                                           sizeof(bind_err));
    assert(bind_rc != 0 && bind_code == 1004 && bind_data == NULL);
    printf("PASS: test_im_bot_bind_auth_rejects_disabled_user\n");

    /* 7. temp_token without exp MUST be rejected by auth_usecase_2fa_verify_login (CSILK_JWT_REQUIRE_EXP) */
    assert(mf_auth_repo_set_disabled(pool, test_uid, false) == 0);
    assert(mf_auth_repo_enable_totp(pool, test_uid, "[\"CAS00001\"]") == 0);
    memset(&test_user, 0, sizeof(test_user));
    assert(mf_auth_repo_get_by_id(pool, test_uid, &test_user) == 0);

    csilk_json_t* no_exp_claims = csilk_json_object();
    csilk_json_add_number(no_exp_claims, "sub", (double)test_uid);
    csilk_json_add_number(no_exp_claims, "v", (double)test_user.token_version);
    csilk_json_add_string(no_exp_claims, "type", "2fa_pending");
    char* no_exp_tok = csilk_jwt_generate(NULL, no_exp_claims, secret);
    csilk_json_free(no_exp_claims);
    assert(no_exp_tok != NULL);
    verify_2fa_login_cmd_t no_exp_cmd = {.temp_token = no_exp_tok, .code = "123456"};
    csilk_json_t*          no_exp_data = NULL;
    memset(&dis_res, 0, sizeof(dis_res));
    assert(auth_usecase_2fa_verify_login(pool, &no_exp_cmd, &no_exp_data, &dis_res) != 0);
    assert(dis_res.code == 1001);
    free(no_exp_tok);
    csilk_json_free(no_exp_data);
    printf("PASS: test_2fa_verify_login_requires_exp\n");

    /* 8. CAS backup codes rejects duplicate concurrent swap cleanly */
    mf_user_t u_cas = {0};
    assert(mf_auth_repo_get_by_id(pool, test_uid, &u_cas) == 0);
    assert(u_cas.totp_backup_codes[0] != '\0');
    assert(mf_auth_repo_cas_backup_codes(pool, test_uid, u_cas.totp_backup_codes, "[\"USED1\"]") ==
           0);
    assert(mf_auth_repo_cas_backup_codes(pool, test_uid, u_cas.totp_backup_codes, "[\"USED2\"]") ==
           1);
    printf("PASS: test_2fa_backup_code_cas\n");

    /* 9. Disabling 2FA bumps token_version atomically */
    mf_user_t before_dis = {0};
    assert(mf_auth_repo_get_by_id(pool, test_uid, &before_dis) == 0);
    disable_2fa_cmd_t dis_cmd = {.user_id = test_uid, .password = "Password123!"};
    memset(&dis_res, 0, sizeof(dis_res));
    assert(auth_usecase_2fa_disable(pool, &dis_cmd, NULL, &dis_res) == 0 && dis_res.code == 0);
    mf_user_t after_dis = {0};
    assert(mf_auth_repo_get_by_id(pool, test_uid, &after_dis) == 0);
    assert(after_dis.totp_enabled == 0);
    assert(after_dis.token_version == before_dis.token_version + 1);
    printf("PASS: test_2fa_disable_increments_token_version\n");

    /* 10. AEAD TOTP secret encryption at rest + cross-restart replay protection */
    {
        const char* restart_db = "/tmp/test_auth_2fa_restart.db";
        unlink(restart_db);
        setenv("MINEFOLIO_DB_DSN", restart_db, 1);

        csilk_db_pool_t* p1 = NULL;
        assert(db_init(&p1) == 0 && p1 != NULL);
        assert(db_run_migrations(p1) == 0);

        register_user_cmd_t r1 = {.username = "totp_aead_u1", .plain_password = "Password123!"};
        csilk_json_t*       r1_data = NULL;
        auth_usecase_result_t r1_res = {0};
        assert(auth_usecase_register(p1, &r1, NULL, &r1_data, &r1_res) == 0);
        csilk_json_free(r1_data);

        mf_user_t u1 = {0};
        assert(mf_auth_repo_find_by_username(p1, "totp_aead_u1", &u1) == 0);

        csilk_json_t*         sdata = NULL;
        auth_usecase_result_t sres = {0};
        assert(auth_usecase_2fa_setup(p1, u1.id, &sdata, &sres) == 0 && sdata != NULL);
        const char* plain_sec_ptr = csilk_json_get_string(sdata, "secret");
        assert(plain_sec_ptr != NULL && strlen(plain_sec_ptr) >= 16);
        char plain_sec[64] = {0};
        snprintf(plain_sec, sizeof(plain_sec), "%s", plain_sec_ptr);
        csilk_json_free(sdata);

        mf_user_t stored_u1 = {0};
        assert(mf_auth_repo_get_by_id(p1, u1.id, &stored_u1) == 0);
        assert(mf_totp_secret_is_encrypted(stored_u1.totp_secret));
        assert(strcmp(stored_u1.totp_secret, plain_sec) != 0);

        char dec_check[64] = {0};
        assert(mf_totp_secret_decrypt(u1.id, stored_u1.totp_secret, dec_check, sizeof(dec_check)) ==
               0);
        assert(strcmp(dec_check, plain_sec) == 0);
        /* Cross-user AAD binding must reject copied ciphertext */
        assert(mf_totp_secret_decrypt(
                   u1.id + 1, stored_u1.totp_secret, dec_check, sizeof(dec_check)) != 0);
        /* Tampered ciphertext must reject */
        char tampered[256] = {0};
        snprintf(tampered, sizeof(tampered), "%s", stored_u1.totp_secret);
        size_t tlen = strlen(tampered);
        tampered[tlen - 2] = (tampered[tlen - 2] == 'A') ? 'B' : 'A';
        assert(mf_totp_secret_decrypt(u1.id, tampered, dec_check, sizeof(dec_check)) != 0);

        char cur_code[8] = {0};
        assert(mf_totp_generate_code(plain_sec, (uint64_t)time(NULL), cur_code, sizeof(cur_code)) ==
               0);
        enable_2fa_cmd_t      en_cmd = {.user_id = u1.id, .code = cur_code};
        csilk_json_t*         en_data = NULL;
        auth_usecase_result_t en_res = {0};
        assert(auth_usecase_2fa_enable(p1, &en_cmd, &en_data, &en_res) == 0);
        csilk_json_free(en_data);

        /* First verify-login succeeds on pool1 */
        char* tmp1 = jwt_generate_temp_token(NULL, u1.id, 0, 300);
        assert(tmp1 != NULL);
        verify_2fa_login_cmd_t v1 = {.temp_token = tmp1, .code = cur_code};
        csilk_json_t*          v1_data = NULL;
        auth_usecase_result_t  v1_res = {0};
        assert(auth_usecase_2fa_verify_login(p1, &v1, &v1_data, &v1_res) == 0);
        csilk_json_free(v1_data);
        free(tmp1);

        /* Simulate full process restart: drop pool1, reopen fresh pool2 on same DB file */
        csilk_db_pool_free(p1);
        csilk_db_pool_t* p2 = csilk_db_pool_new("sqlite", restart_db);
        assert(p2 != NULL);

        char* tmp2 = jwt_generate_temp_token(NULL, u1.id, 0, 300);
        assert(tmp2 != NULL);
        verify_2fa_login_cmd_t v2 = {.temp_token = tmp2, .code = cur_code};
        csilk_json_t*          v2_data = NULL;
        auth_usecase_result_t  v2_res = {0};
        assert(auth_usecase_2fa_verify_login(p2, &v2, &v2_data, &v2_res) != 0);
        assert(v2_res.code == 1002);
        csilk_json_free(v2_data);
        free(tmp2);

        /* Verify expired replay rows are purged on subsequent TOTP consumption */
        char uid_s[32];
        snprintf(uid_s, sizeof(uid_s), "%lld", (long long)u1.id);
        assert(csilk_db_exec_param(
                   p2,
                   "INSERT INTO totp_used_steps (user_id, time_step, expires_at, used_at) "
                   "VALUES (?, 1, 100, 100)",
                   (const char*[]){uid_s, NULL}) == 0);
        int64_t next_step = ((int64_t)time(NULL) / 30LL) + 1LL;
        assert(mf_auth_repo_totp_consume_step(
                   p2, u1.id, next_step, (next_step + 12LL) * 30LL, (int64_t)time(NULL)) == 0);
        /* Same (user_id, time_step) duplicate MUST fail; distinct user_id on same step succeeds */
        assert(mf_auth_repo_totp_consume_step(
                   p2, u1.id, next_step, (next_step + 12LL) * 30LL, (int64_t)time(NULL)) != 0);
        assert(mf_auth_repo_totp_consume_step(
                   p2, u1.id + 1, next_step, (next_step + 12LL) * 30LL, (int64_t)time(NULL)) == 0);
        csilk_json_t* exp_chk = csilk_db_query_param_json(
            p2,
            "SELECT COUNT(*) AS c FROM totp_used_steps WHERE user_id = ? AND time_step = 1",
            (const char*[]){uid_s, NULL});
        assert(exp_chk && db_get_int(csilk_json_array_get(exp_chk, 0), "c") == 0);
        csilk_json_free(exp_chk);

        csilk_db_pool_free(p2);
        unlink(restart_db);
        printf("PASS: test_2fa_aead_and_cross_restart_replay_rejected\n");
    }

    /* 11. Login for nonexistent user executes dummy bcrypt without leaking user existence */
    {
        uint64_t before_dummy = auth_usecase_dummy_bcrypt_count();

        login_user_cmd_t bad_pw_cmd = {
            .username = "user_2fa_test",
            .plain_password = "WrongPassword999!",
        };
        csilk_json_t*         bad_pw_data = NULL;
        auth_usecase_result_t bad_pw_res = {0};
        assert(auth_usecase_login(pool, &bad_pw_cmd, NULL, &bad_pw_data, &bad_pw_res) == -1);
        assert(bad_pw_res.code == 1001);
        assert(strcmp(bad_pw_res.message, "用户名或密码错误") == 0);
        assert(bad_pw_data == NULL);
        assert(auth_usecase_dummy_bcrypt_count() == before_dummy);

        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        login_user_cmd_t missing_user_cmd = {
            .username = "definitely_no_such_user_xyz",
            .plain_password = "AnyCandidatePassword123!",
        };
        csilk_json_t*         missing_data = NULL;
        auth_usecase_result_t missing_res = {0};
        assert(auth_usecase_login(pool, &missing_user_cmd, NULL, &missing_data, &missing_res) == -1);
        clock_gettime(CLOCK_MONOTONIC, &t1);

        int64_t elapsed_ms =
            (t1.tv_sec - t0.tv_sec) * 1000LL + (t1.tv_nsec - t0.tv_nsec) / 1000000LL;
        assert(missing_res.code == 1001);
        assert(strcmp(missing_res.message, "用户名或密码错误") == 0);
        assert(missing_data == NULL);
        assert(auth_usecase_dummy_bcrypt_count() == before_dummy + 1);
        assert(elapsed_ms >= 5LL);
        printf("PASS: test_login_nonexistent_user_runs_dummy_bcrypt (elapsed=%lld ms)\n",
               (long long)elapsed_ms);
    }

    /* 12. 2FA setup must refuse overwriting active secret, and enable must revoke refresh tokens */
    {
        register_user_cmd_t reg2 = {
            .username = "user_2fa_guard",
            .plain_password = "Password123!",
        };
        csilk_json_t*         reg2_data = NULL;
        auth_usecase_result_t reg2_res = {0};
        assert(auth_usecase_register(pool, &reg2, NULL, &reg2_data, &reg2_res) == 0);
        csilk_json_free(reg2_data);

        mf_user_t u2 = {0};
        assert(mf_auth_repo_find_by_username(pool, "user_2fa_guard", &u2) == 0);

        /* Insert an active mobile refresh token before enabling 2FA */
        int64_t now_ts = (int64_t)time(NULL);
        const char* rt_hash =
            "hash_guard_before_2fa_000000000000000000000000000000000000000000";
        assert(mf_auth_repo_create_refresh_token(
                   pool, u2.id, "dev_guard_1", "Phone", rt_hash, u2.token_version,
                   now_ts + 86400, now_ts) == 0);

        /* Initial setup succeeds */
        csilk_json_t*         setup_data = NULL;
        auth_usecase_result_t setup_res = {0};
        assert(auth_usecase_2fa_setup(pool, u2.id, &setup_data, &setup_res) == 0);
        const char* secret_plain = csilk_json_get_string(setup_data, "secret");
        assert(secret_plain != NULL && secret_plain[0] != '\0');
        char code_buf[16] = {0};
        assert(mf_totp_generate_code(secret_plain, (uint64_t)now_ts, code_buf, sizeof(code_buf)) ==
               0);
        csilk_json_free(setup_data);

        mf_user_t u2_before = {0};
        assert(mf_auth_repo_get_by_id(pool, u2.id, &u2_before) == 0);

        /* Enable 2FA must revoke pre-existing refresh token */
        enable_2fa_cmd_t      en_cmd = {.user_id = u2.id, .code = code_buf};
        csilk_json_t*         en_data = NULL;
        auth_usecase_result_t en_res = {0};
        assert(auth_usecase_2fa_enable(pool, &en_cmd, &en_data, &en_res) == 0);
        csilk_json_free(en_data);

        mf_refresh_token_t rt_after = {0};
        assert(mf_auth_repo_find_refresh_token_by_hash(pool, rt_hash, &rt_after) == -1);

        /* Calling setup again while 2FA is active must fail with 1004 and keep original secret */
        csilk_json_t*         setup2_data = NULL;
        auth_usecase_result_t setup2_res = {0};
        assert(auth_usecase_2fa_setup(pool, u2.id, &setup2_data, &setup2_res) == -1);
        assert(setup2_res.code == 1004);
        assert(setup2_data == NULL);

        mf_user_t u2_after = {0};
        assert(mf_auth_repo_get_by_id(pool, u2.id, &u2_after) == 0);
        assert(strcmp(u2_before.totp_secret, u2_after.totp_secret) == 0);
        printf("PASS: test_2fa_setup_refuses_overwrite_and_enable_revokes_refresh_tokens\n");
    }

    free(temp_token);
    unlink("/tmp/test_auth_2fa_lifecycle.db");
    printf("=== All test_auth_2fa_lifecycle tests passed ===\n");
    return 0;
}
