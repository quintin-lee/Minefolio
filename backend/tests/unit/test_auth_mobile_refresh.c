#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "application/auth/commands.h"
#include "application/auth/dtos.h"
#include "application/auth/usecases.h"
#include "common/db.h"
#include "common/jwt.h"
#include "domain/auth/repository.h"

int
main(void)
{
    printf("=== Running test_auth_mobile_refresh ===\n");
    unlink("/tmp/test_auth_mobile_refresh.db");
    setenv("MINEFOLIO_DB_DSN", "/tmp/test_auth_mobile_refresh.db", 1);
    setenv("DB_DRIVER", "sqlite", 1);
    setenv("JWT_SECRET", "test_secret_for_mobile_refresh_123456", 1);

    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);

    /* 1. 验证默认 JWT TTL 为 24 小时 (86400 秒) */
    char* pc_token = jwt_generate_token(NULL, 1001, 0);
    assert(pc_token != NULL);
    csilk_jwt_options_t opts = {
        .algorithm = CSILK_JWT_HS256,
        .flags = CSILK_JWT_REQUIRE_EXP,
        .leeway_sec = 0,
    };
    const char*   secret = "test_secret_for_mobile_refresh_123456";
    csilk_json_t* payload = csilk_jwt_verify_options(NULL, pc_token, secret, strlen(secret), &opts);
    assert(payload != NULL);
    int64_t iat = (int64_t)csilk_json_get_number(payload, "iat");
    int64_t exp = (int64_t)csilk_json_get_number(payload, "exp");
    assert(exp - iat == 86400);
    csilk_json_free(payload);
    free(pc_token);
    printf("PASS: test_pc_jwt_24h_ttl\n");

    /* 2. 注册用户 */
    register_user_cmd_t reg_cmd = {
        .username = "mobile_bio_user",
        .plain_password = "Password123!",
    };
    csilk_json_t*         reg_data = NULL;
    auth_usecase_result_t reg_res = {0};
    assert(auth_usecase_register(pool, &reg_cmd, NULL, &reg_data, &reg_res) == 0);
    csilk_json_free(reg_data);

    mf_user_t user = {0};
    assert(mf_auth_repo_find_by_username(pool, "mobile_bio_user", &user) == 0);
    assert(user.id > 0);

    /* 3. 注册移动端指纹设备凭证 (30 天有效) */
    mobile_biometric_register_cmd_t bio_reg_cmd = {
        .user_id = user.id,
        .device_id = "device-uuid-001",
        .device_name = "Pixel 9 Pro",
    };
    csilk_json_t*         bio_reg_data = NULL;
    auth_usecase_result_t bio_reg_res = {0};
    assert(auth_usecase_mobile_biometric_register(pool, &bio_reg_cmd, &bio_reg_data, &bio_reg_res) ==
           0);
    assert(bio_reg_res.code == 0);
    const char* rt1_ptr = csilk_json_get_string(bio_reg_data, "refresh_token");
    assert(rt1_ptr != NULL && strlen(rt1_ptr) == 64);
    assert((int64_t)csilk_json_get_number(bio_reg_data, "refresh_expires_in") == 2592000);

    char rt1[128] = {0};
    snprintf(rt1, sizeof(rt1), "%s", rt1_ptr);
    csilk_json_free(bio_reg_data);
    printf("PASS: test_mobile_biometric_register\n");

    /* 4. 设备 ID 不匹配应拒绝刷新 */
    mobile_refresh_cmd_t wrong_dev_cmd = {
        .device_id = "device-uuid-other",
        .refresh_token = rt1,
    };
    csilk_json_t*         wrong_data = NULL;
    auth_usecase_result_t wrong_res = {0};
    assert(auth_usecase_mobile_refresh(pool, &wrong_dev_cmd, NULL, &wrong_data, &wrong_res) != 0);
    assert(wrong_res.code == 1001);
    assert(wrong_data == NULL);
    printf("PASS: test_mobile_refresh_device_mismatch_rejected\n");

    /* 5. 正确刷新并执行 Token 轮换 */
    mobile_refresh_cmd_t ok_cmd = {
        .device_id = "device-uuid-001",
        .refresh_token = rt1,
    };
    csilk_json_t*         ref_data = NULL;
    auth_usecase_result_t ref_res = {0};
    assert(auth_usecase_mobile_refresh(pool, &ok_cmd, NULL, &ref_data, &ref_res) == 0);
    assert(ref_res.code == 0);
    const char* new_jwt = csilk_json_get_string(ref_data, "token");
    const char* rt2_ptr = csilk_json_get_string(ref_data, "refresh_token");
    assert(new_jwt != NULL && new_jwt[0] != '\0');
    assert(rt2_ptr != NULL && strlen(rt2_ptr) == 64);
    assert(strcmp(rt1, rt2_ptr) != 0);
    assert((int64_t)csilk_json_get_number(ref_data, "expires_in") == 86400);
    assert((int64_t)csilk_json_get_number(ref_data, "refresh_expires_in") == 2592000);

    char rt2[128] = {0};
    snprintf(rt2, sizeof(rt2), "%s", rt2_ptr);
    csilk_json_free(ref_data);
    printf("PASS: test_mobile_refresh_rotation\n");

    /* 6. 旧 refresh_token 重放应被拒绝 */
    csilk_json_t*         replay_data = NULL;
    auth_usecase_result_t replay_res = {0};
    assert(auth_usecase_mobile_refresh(pool, &ok_cmd, NULL, &replay_data, &replay_res) != 0);
    assert(replay_res.code == 1001);
    printf("PASS: test_mobile_refresh_replay_rejected\n");

    /* 7. 用户 token_version 自增（改密/全端登出）后，新 refresh_token 也应失效 */
    assert(mf_auth_repo_update_token_version(pool, user.id) == 0);
    mobile_refresh_cmd_t after_tv_cmd = {
        .device_id = "device-uuid-001",
        .refresh_token = rt2,
    };
    csilk_json_t*         tv_data = NULL;
    auth_usecase_result_t tv_res = {0};
    assert(auth_usecase_mobile_refresh(pool, &after_tv_cmd, NULL, &tv_data, &tv_res) != 0);
    assert(tv_res.code == 1001);
    printf("PASS: test_mobile_refresh_invalidated_on_token_version_bump\n");

    /* 8. 重新注册后吊销设备，再刷新应被拒绝 */
    csilk_json_t*         bio_reg2_data = NULL;
    auth_usecase_result_t bio_reg2_res = {0};
    assert(auth_usecase_mobile_biometric_register(
               pool, &bio_reg_cmd, &bio_reg2_data, &bio_reg2_res) == 0);
    char rt3[128] = {0};
    snprintf(rt3, sizeof(rt3), "%s", csilk_json_get_string(bio_reg2_data, "refresh_token"));
    csilk_json_free(bio_reg2_data);

    mobile_biometric_revoke_cmd_t revoke_cmd = {
        .user_id = user.id,
        .device_id = "device-uuid-001",
    };
    auth_usecase_result_t revoke_res = {0};
    assert(auth_usecase_mobile_biometric_revoke(pool, &revoke_cmd, &revoke_res) == 0);

    mobile_refresh_cmd_t after_rev_cmd = {
        .device_id = "device-uuid-001",
        .refresh_token = rt3,
    };
    csilk_json_t*         rev_data = NULL;
    auth_usecase_result_t rev_res = {0};
    assert(auth_usecase_mobile_refresh(pool, &after_rev_cmd, NULL, &rev_data, &rev_res) != 0);
    assert(rev_res.code == 1001);
    printf("PASS: test_mobile_biometric_revoke\n");

    unlink("/tmp/test_auth_mobile_refresh.db");
    printf("=== All test_auth_mobile_refresh tests passed ===\n");
    return 0;
}
