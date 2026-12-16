/** IM 小票 OCR 直出待确认草案与校验逻辑单元测试 (M2). */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "application/ai/im_bot_confirm_usecases.h"
#include "application/ai/im_bot_gateway_usecases.h"
#include "application/ai/im_bot_ocr_usecases.h"
#include "common/db.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "services/ai/model/vision_structured.h"
#include "services/ai/tools/registry.h"

static const char* TEST_DB = "/tmp/test_mf_im_ocr_bookkeeping.db";

static void
cleanup_db(void)
{
    unlink(TEST_DB);
    char buf[256];
    snprintf(buf, sizeof(buf), "%s-shm", TEST_DB);
    unlink(buf);
    snprintf(buf, sizeof(buf), "%s-wal", TEST_DB);
    unlink(buf);
}

static csilk_db_pool_t*
setup_db(void)
{
    cleanup_db();
    config_secret_set_test_mode(true);
    config_secret_set_test_override("DB_DRIVER", "sqlite");
    config_secret_set_test_override("DB_DSN", TEST_DB);
    config_secret_set_test_override("JWT_SECRET", "test_im_ocr_secret_32bytes!!!!!!");
    csilk_db_pool_t* pool = NULL;
    assert(db_init(&pool) == 0 && pool != NULL);
    assert(db_run_migrations(pool) == 0);
    ai_tool_registry_init();
    return pool;
}

static void
seed_user_portfolio(csilk_db_pool_t* pool, int64_t uid)
{
    char uid_s[32], uname[64], cat_exp[32], a_cash[32];
    snprintf(uid_s, sizeof(uid_s), "%lld", (long long)uid);
    snprintf(uname, sizeof(uname), "im_ocr_%lld", (long long)uid);
    snprintf(cat_exp, sizeof(cat_exp), "%lld", (long long)(1000 + uid));
    snprintf(a_cash, sizeof(a_cash), "%lld", (long long)(2000 + uid));

    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO users (id, username, password) VALUES (?, ?, 'hash')",
        (const char*[]){uid_s, uname, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO ledgers (id, owner_id, name, is_default) VALUES (1, ?, '默认账本', 1)",
        (const char*[]){uid_s, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO ledger_members (ledger_id, user_id, role) VALUES (1, ?, 'owner')",
        (const char*[]){uid_s, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO categories (id, user_id, name, type, icon) VALUES (?, ?, '餐饮美食', 'expense', '')",
        (const char*[]){cat_exp, uid_s, NULL}));
    csilk_json_free(csilk_db_query_param_json(
        pool,
        "INSERT INTO assets (id, user_id, category_id, name, current_value, currency, ledger_id) "
        "VALUES (?, ?, ?, '现金钱包', 1000.00, 'CNY', 1)",
        (const char*[]){a_cash, uid_s, cat_exp, NULL}));
}

static char*
b64_encode(const unsigned char* src, size_t len)
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t            olen = ((len + 2) / 3) * 4;
    char*             out = malloc(olen + 1);
    assert(out != NULL);
    size_t j = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)src[i]) << 16;
        if (i + 1 < len) {
            v |= ((uint32_t)src[i + 1]) << 8;
        }
        if (i + 2 < len) {
            v |= (uint32_t)src[i + 2];
        }
        out[j++] = tbl[(v >> 18) & 0x3F];
        out[j++] = tbl[(v >> 12) & 0x3F];
        out[j++] = (i + 1 < len) ? tbl[(v >> 6) & 0x3F] : '=';
        out[j++] = (i + 2 < len) ? tbl[v & 0x3F] : '=';
    }
    out[j] = '\0';
    return out;
}

static char*
make_data_uri(const char* mime, const unsigned char* raw, size_t len)
{
    char*  b64 = b64_encode(raw, len);
    size_t cap = strlen(mime) + strlen(b64) + 32;
    char*  uri = malloc(cap);
    assert(uri != NULL);
    snprintf(uri, cap, "data:%s;base64,%s", mime, b64);
    free(b64);
    return uri;
}

static int         g_vision_calls = 0;
static const char* g_mock_vision_json = NULL;

static int
mock_vision_hook(const ai_vision_structured_req_t* req,
                 char**                            out_raw_text,
                 char*                             err_buf,
                 size_t                            err_cap)
{
    (void)req;
    (void)err_buf;
    (void)err_cap;
    g_vision_calls++;
    *out_raw_text = strdup(g_mock_vision_json ? g_mock_vision_json : "{}");
    return 0;
}

static void
test_validate_image_data_uri(void)
{
    const unsigned char jpeg_hdr[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01};
    const unsigned char png_hdr[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D};
    const unsigned char webp_hdr[] = {'R', 'I', 'F', 'F', 0x24, 0x00, 0x00, 0x00, 'W', 'E', 'B', 'P'};
    const unsigned char gif_hdr[] = {'G', 'I', 'F', '8', '9', 'a', 0x01, 0x00, 0x01, 0x00, 0x00, 0x00};

    char* jpeg_uri = make_data_uri("image/jpeg", jpeg_hdr, sizeof(jpeg_hdr));
    char* png_uri = make_data_uri("image/png", png_hdr, sizeof(png_hdr));
    char* webp_uri = make_data_uri("image/webp", webp_hdr, sizeof(webp_hdr));
    char* mismatch_uri = make_data_uri("image/jpeg", png_hdr, sizeof(png_hdr));
    char* gif_uri = make_data_uri("image/gif", gif_hdr, sizeof(gif_hdr));

    char err[256] = {0};
    assert(im_bot_validate_image_data_uri(jpeg_uri, err, sizeof(err)) == 0);
    assert(im_bot_validate_image_data_uri(png_uri, err, sizeof(err)) == 0);
    assert(im_bot_validate_image_data_uri(webp_uri, err, sizeof(err)) == 0);

    assert(im_bot_validate_image_data_uri(mismatch_uri, err, sizeof(err)) != 0);
    assert(err[0] != '\0');
    assert(im_bot_validate_image_data_uri(gif_uri, err, sizeof(err)) != 0);
    assert(im_bot_validate_image_data_uri("data:image/svg+xml;base64,PHN2Zy8+", err, sizeof(err)) != 0);
    assert(im_bot_validate_image_data_uri("http://example.com/a.jpg", err, sizeof(err)) != 0);

    /* > 4 MiB payload rejected */
    size_t         over_sz = IM_BOT_MAX_IMAGE_BYTES + 64U;
    unsigned char* big = calloc(1, over_sz);
    assert(big != NULL);
    memcpy(big, jpeg_hdr, sizeof(jpeg_hdr));
    char* big_uri = make_data_uri("image/jpeg", big, over_sz);
    free(big);
    assert(im_bot_validate_image_data_uri(big_uri, err, sizeof(err)) != 0);

    free(jpeg_uri);
    free(png_uri);
    free(webp_uri);
    free(mismatch_uri);
    free(gif_uri);
    free(big_uri);
    printf("[Test Validate Image Data URI] PASS\n");
}

static void
test_ocr_execute_gating_and_confirm(csilk_db_pool_t* pool)
{
    const int64_t uid = 901;
    seed_user_portfolio(pool, uid);
    assert(mf_im_bot_repo_upsert(pool, "qq", "ocr_u1", uid, "query+confirm") == 0);
    int64_t sid = mf_ai_session_insert(pool, uid, "IM:qq:ocr_u1", NULL, NULL);
    assert(sid > 0);

    const unsigned char jpeg_hdr[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01};
    char*               jpeg_uri = make_data_uri("image/jpeg", jpeg_hdr, sizeof(jpeg_hdr));

    ai_vision_structured_set_test_hook(mock_vision_hook);
    g_vision_calls = 0;

    char* reply = NULL;
    char  err[256] = {0};

    /* 1. readonly gating */
    assert(im_bot_ocr_execute(pool,
                              uid,
                              sid,
                              1,
                              "qq",
                              "ocr_u1",
                              "readonly",
                              AI_PRIVACY_FULL,
                              jpeg_uri,
                              NULL,
                              &reply,
                              err,
                              sizeof(err)) == 0);
    assert(g_vision_calls == 0);
    assert(reply != NULL && strstr(reply, "暂不支持发图记账") != NULL);
    free(reply);
    reply = NULL;

    /* 2. ratio_only gating */
    assert(im_bot_ocr_execute(pool,
                              uid,
                              sid,
                              1,
                              "qq",
                              "ocr_u1",
                              "query+confirm",
                              AI_PRIVACY_RATIO_ONLY,
                              jpeg_uri,
                              NULL,
                              &reply,
                              err,
                              sizeof(err)) == 0);
    assert(g_vision_calls == 0);
    assert(reply != NULL && strstr(reply, "纯比例") != NULL);
    free(reply);
    reply = NULL;

    /* 3. OCR -> pending draft -> gateway confirm */
    g_mock_vision_json =
        "{\"date\":\"2026-12-16\",\"amount\":68.50,\"type\":\"expense\","
        "\"category\":\"餐饮美食\",\"counterparty\":\"星巴克\","
        "\"description\":\"拿铁\",\"currency\":\"CNY\",\"confidence\":0.96}";
    assert(im_bot_ocr_execute(pool,
                              uid,
                              sid,
                              1,
                              "qq",
                              "ocr_u1",
                              "query+confirm",
                              AI_PRIVACY_FULL,
                              jpeg_uri,
                              "下午茶",
                              &reply,
                              err,
                              sizeof(err)) == 0);
    assert(g_vision_calls == 1);
    assert(reply != NULL && strstr(reply, "确认 ") != NULL);
    free(reply);
    reply = NULL;

    csilk_json_t* list = im_bot_usecase_list_pending_actions(pool, uid, "qq", "ocr_u1", "pending");
    assert(list != NULL && csilk_json_array_size(list) == 1);
    csilk_json_t* item = csilk_json_array_get(list, 0);
    const char*   src = csilk_json_get_string(item, "source");
    const char*   code = csilk_json_get_string(item, "code");
    assert(src != NULL && strcmp(src, "receipt_ocr") == 0);
    assert(code != NULL && strlen(code) == 8);

    char code_buf[16];
    snprintf(code_buf, sizeof(code_buf), "%s", code);
    csilk_json_free(list);

    int code_rc = 0;
    assert(im_bot_gateway_confirm(
               pool, "qq", "ocr_u1", code_buf, &reply, &code_rc, err, sizeof(err)) == 0);
    assert(code_rc == 0 && reply != NULL);
    free(reply);
    reply = NULL;

    csilk_json_t* cash_res = csilk_db_query_param_json(
        pool,
        "SELECT current_value FROM assets WHERE user_id = ? AND name = '现金钱包'",
        (const char*[]){"901", NULL});
    assert(cash_res != NULL && csilk_json_array_size(cash_res) == 1);
    double val = db_get_num(csilk_json_array_get(cash_res, 0), "current_value");
    assert(fabs(val - 931.50) < 0.01);
    csilk_json_free(cash_res);

    csilk_json_t* exp_res = csilk_db_query_param_json(
        pool, "SELECT amount FROM daily_expenses WHERE user_id = ?", (const char*[]){"901", NULL});
    assert(exp_res != NULL && csilk_json_array_size(exp_res) == 1);
    double exp_amt = db_get_num(csilk_json_array_get(exp_res, 0), "amount");
    assert(fabs(exp_amt - 68.50) < 0.01);
    csilk_json_free(exp_res);

    /* 4. Unrecognized / zero amount produces friendly reply and 0 pending drafts */
    g_mock_vision_json =
        "{\"date\":\"2026-12-16\",\"amount\":0,\"type\":\"expense\","
        "\"category\":\"\",\"counterparty\":\"\",\"description\":\"模糊图片\","
        "\"currency\":\"CNY\",\"confidence\":0.2}";
    assert(im_bot_ocr_execute(pool,
                              uid,
                              sid,
                              1,
                              "qq",
                              "ocr_u1",
                              "query+confirm",
                              AI_PRIVACY_FULL,
                              jpeg_uri,
                              NULL,
                              &reply,
                              err,
                              sizeof(err)) == 0);
    assert(g_vision_calls == 2);
    assert(reply != NULL && strlen(reply) > 0);
    free(reply);
    reply = NULL;

    csilk_json_t* after_zero =
        im_bot_usecase_list_pending_actions(pool, uid, "qq", "ocr_u1", "pending");
    assert(after_zero != NULL && csilk_json_array_size(after_zero) == 0);
    csilk_json_free(after_zero);

    ai_vision_structured_set_test_hook(NULL);
    free(jpeg_uri);
    printf("[Test IM OCR Gating & Confirm] PASS\n");
}

int
main(void)
{
    printf("=== Running IM OCR Bookkeeping Tests ===\n");
    csilk_db_pool_t* pool = setup_db();
    test_validate_image_data_uri();
    test_ocr_execute_gating_and_confirm(pool);
    cleanup_db();
    printf("ALL IM OCR BOOKKEEPING TESTS PASSED!\n");
    return 0;
}
