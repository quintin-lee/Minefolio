#include "application/ai/im_bot_ocr_usecases.h"

#include "application/ai/im_bot_confirm_usecases.h"
#include "application/ai/im_bot_pending_helpers.h"
#include "application/import_export/receipt_usecases.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "core/financial/decimal.h"
#include "infrastructure/repositories/im_bot_repo_impl.h"
#include "services/ai/model/vision.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/dispatcher.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void
ocr_set_err(char* err, size_t cap, const char* msg)
{
    if (err && cap > 0) {
        snprintf(err, cap, "%s", msg ? msg : "");
    }
}

static int
b64_val(unsigned char ch)
{
    if (ch >= 'A' && ch <= 'Z') {
        return ch - 'A';
    }
    if (ch >= 'a' && ch <= 'z') {
        return ch - 'a' + 26;
    }
    if (ch >= '0' && ch <= '9') {
        return ch - '0' + 52;
    }
    if (ch == '+') {
        return 62;
    }
    if (ch == '/') {
        return 63;
    }
    return -1;
}

static size_t
decode_b64_prefix(const char* b64, unsigned char* out, size_t out_cap)
{
    if (!b64 || !out || out_cap == 0) {
        return 0;
    }
    size_t out_len = 0;
    int    vals[4];
    int    count = 0;
    for (const char* p = b64; *p && out_len < out_cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (isspace(c)) {
            continue;
        }
        if (c == '=') {
            vals[count++] = -2;
        } else {
            int v = b64_val(c);
            if (v < 0) {
                return 0;
            }
            vals[count++] = v;
        }
        if (count == 4) {
            if (vals[0] < 0 || vals[1] < 0) {
                return out_len;
            }
            if (out_len < out_cap) {
                out[out_len++] = (unsigned char)((vals[0] << 2) | (vals[1] >> 4));
            }
            if (vals[2] >= 0 && out_len < out_cap) {
                out[out_len++] = (unsigned char)(((vals[1] & 0x0f) << 4) | (vals[2] >> 2));
            }
            if (vals[3] >= 0 && out_len < out_cap) {
                out[out_len++] = (unsigned char)(((vals[2] & 0x03) << 6) | vals[3]);
            }
            count = 0;
        }
    }
    return out_len;
}

static size_t
estimate_decoded_size(const char* b64, size_t b64_len)
{
    size_t clean = 0;
    size_t pad = 0;
    for (size_t i = 0; i < b64_len; i++) {
        unsigned char c = (unsigned char)b64[i];
        if (isspace(c)) {
            continue;
        }
        if (c == '=') {
            pad++;
        }
        clean++;
    }
    if (clean == 0) {
        return 0;
    }
    size_t raw = (clean / 4) * 3;
    return (raw > pad) ? (raw - pad) : 0;
}

static bool
magic_matches_mime(const char* mime, const unsigned char* head, size_t n)
{
    if (!mime || !head) {
        return false;
    }
    if (strcmp(mime, "image/jpeg") == 0) {
        return n >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF;
    }
    if (strcmp(mime, "image/png") == 0) {
        static const unsigned char kPng[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
        return n >= 8 && memcmp(head, kPng, 8) == 0;
    }
    if (strcmp(mime, "image/webp") == 0) {
        return n >= 12 && memcmp(head, "RIFF", 4) == 0 && memcmp(head + 8, "WEBP", 4) == 0;
    }
    return false;
}

int
im_bot_validate_image_data_uri(const char* data_uri, char* err, size_t err_cap)
{
    ocr_set_err(err, err_cap, "");
    if (!data_uri || !data_uri[0]) {
        ocr_set_err(err, err_cap, "图片数据为空");
        return -1;
    }
    ai_vision_image_t img = {0};
    if (ai_vision_parse_data_url(data_uri, &img) != 0) {
        ocr_set_err(err, err_cap, "仅支持 base64 编码的 JPG/PNG/WebP 图片");
        return -1;
    }
    if (strcmp(img.mime, "image/jpeg") != 0 && strcmp(img.mime, "image/png") != 0 &&
        strcmp(img.mime, "image/webp") != 0) {
        ocr_set_err(err, err_cap, "仅支持 JPG、PNG 或 WebP 格式图片");
        return -1;
    }
    if (img.b64_len > 5592408U ||
        estimate_decoded_size(img.b64_data, img.b64_len) > IM_BOT_MAX_IMAGE_BYTES) {
        ocr_set_err(err, err_cap, "图片体积超过 4MB 上限");
        return -1;
    }
    unsigned char head[16] = {0};
    size_t        nhead = decode_b64_prefix(img.b64_data, head, sizeof(head));
    if (!magic_matches_mime(img.mime, head, nhead)) {
        ocr_set_err(err, err_cap, "图片文件头与声明类型不匹配");
        return -1;
    }
    return 0;
}

static void
build_ocr_note(const char* cp, const char* desc, const char* caption, char* out, size_t cap)
{
    if (!out || cap == 0) {
        return;
    }
    out[0] = '\0';
    size_t pos = 0;
    if (cp && cp[0]) {
        int n = snprintf(out + pos, cap - pos, "%s", cp);
        if (n < 0) {
            return;
        }
        pos += (size_t)n < (cap - pos) ? (size_t)n : (cap - pos - 1);
    }
    if (desc && desc[0] && pos + 4 < cap) {
        int n = snprintf(out + pos, cap - pos, "%s%s", pos > 0 ? " - " : "", desc);
        if (n < 0) {
            return;
        }
        pos += (size_t)n < (cap - pos) ? (size_t)n : (cap - pos - 1);
    }
    if (caption && caption[0] && strcmp(caption, "[图片小票]") != 0 && pos + 4 < cap) {
        bool wrapped = (pos > 0);
        int  n = snprintf(out + pos, cap - pos, "%s%s%s", wrapped ? " (" : "", caption, wrapped ? ")" : "");
        (void)n;
    }
}

int
im_bot_ocr_execute(csilk_db_pool_t*             pool,
                   int64_t           user_id,
                   int64_t           session_id,
                   int64_t           ledger_id,
                   const char*       platform,
                   const char*       im_user_id,
                   const char*       capability,
                   ai_privacy_mode_t effective_mode,
                   const char*       image_data_uri,
                   const char*       caption_opt,
                   char**            out_reply,
                   char*             err,
                   size_t            err_cap)
{
    if (out_reply) {
        *out_reply = NULL;
    }
    ocr_set_err(err, err_cap, "");
    if (!pool || user_id <= 0 || session_id <= 0) {
        ocr_set_err(err, err_cap, "参数错误");
        return -1;
    }
    if (!capability || strcmp(capability, "query+confirm") != 0 ||
        effective_mode == AI_PRIVACY_RATIO_ONLY) {
        if (out_reply) {
            *out_reply = strdup("当前未开启 IM 记账能力或已启用纯比例隐私模式，暂不支持发图记账。"
                                "请先在 App「设置 → IM 机器人」开启后再试。");
        }
        return 0;
    }
    if (im_bot_validate_image_data_uri(image_data_uri, err, err_cap) != 0) {
        if (out_reply) {
            char msg[320];
            snprintf(msg, sizeof(msg), "图片校验失败：%s", err && err[0] ? err : "格式无效");
            *out_reply = strdup(msg);
        }
        return 0;
    }

    csilk_db_pool_t* db_pool = pool;
    int64_t          eff_lid = ledger_id > 0 ? ledger_id : ledger_get_default(db_pool, user_id);
    csilk_json_t*    receipt = NULL;
    char             ocr_err[256] = {0};
    if (receipt_scan_extract_structured(
            pool, user_id, eff_lid, image_data_uri, NULL, NULL, &receipt, ocr_err, sizeof(ocr_err)) !=
            0 ||
        !receipt) {
        if (out_reply) {
            char msg[384];
            snprintf(msg,
                     sizeof(msg),
                     "小票识别失败：%s。你可以稍后重试或直接用文字描述记账。",
                     ocr_err[0] ? ocr_err : "视觉模型调用失败");
            *out_reply = strdup(msg);
        }
        return 0;
    }

    char        amt_buf[64] = {0};
    const char* raw_amt_str = csilk_json_get_string(receipt, "amount_str");
    if (!raw_amt_str || !raw_amt_str[0]) {
        raw_amt_str = db_get_decimal_str(receipt, "amount", amt_buf, sizeof(amt_buf));
    }
    char amt_str[64] = {0};
    if (raw_amt_str && raw_amt_str[0]) {
        snprintf(amt_str, sizeof(amt_str), "%s", raw_amt_str);
    }
    decimal_t amt_dec = decimal_zero();
    if (!amt_str[0] || decimal_from_string(amt_str, &amt_dec) != DECIMAL_OK ||
        !decimal_is_positive(amt_dec)) {
        csilk_json_free(receipt);
        if (out_reply) {
            *out_reply = strdup("未能从图片中识别出有效金额，请补充文字记账或回 App 扫描。");
        }
        return 0;
    }

    const char* r_type = csilk_json_get_string(receipt, "type");
    const char* r_date = csilk_json_get_string(receipt, "date");
    const char* r_cat = csilk_json_get_string(receipt, "category_name");
    const char* r_cp = csilk_json_get_string(receipt, "counterparty");
    const char* r_desc = csilk_json_get_string(receipt, "description");
    double      conf = db_get_num(receipt, "confidence");
    const char* eff_type = (r_type && strcmp(r_type, "income") == 0) ? "income" : "expense";

    char note_buf[256] = {0};
    build_ocr_note(r_cp, r_desc, caption_opt, note_buf, sizeof(note_buf));

    csilk_json_t* propose_args = csilk_json_object();
    csilk_json_add_string(propose_args, "type", eff_type);
    csilk_json_add_string(propose_args, "amount", amt_str);
    if (r_date && r_date[0]) {
        csilk_json_add_string(propose_args, "date", r_date);
    }
    csilk_json_add_string(propose_args, "category_name", r_cat ? r_cat : "");
    csilk_json_add_string(
        propose_args,
        "asset_name",
        (caption_opt && caption_opt[0] && strcmp(caption_opt, "[图片小票]") != 0) ? caption_opt
                                                                                  : "");
    csilk_json_add_string(propose_args, "note", note_buf);
    csilk_json_free(receipt);

    ai_tool_context_t* ctx = ai_tool_context_create(db_pool, user_id, session_id, NULL);
    if (!ctx) {
        csilk_json_free(propose_args);
        ocr_set_err(err, err_cap, "创建工具上下文失败");
        return -1;
    }
    if (eff_lid > 0) {
        csilk_json_add_int(ctx->metadata, "ledger_id", eff_lid);
        csilk_json_add_bool(ctx->metadata, "ledger_id_explicit", true);
    }
    char* tool_raw = ai_tool_dispatch_parsed(ctx, "propose_daily_expense", propose_args);
    ai_tool_context_free(ctx);
    csilk_json_free(propose_args);

    csilk_json_t* tool_res = tool_raw ? csilk_json_parse(tool_raw) : NULL;
    free(tool_raw);
    if (!tool_res) {
        ocr_set_err(err, err_cap, "生成记账草案失败");
        return -1;
    }
    const char* draft_tok = csilk_json_get_string(tool_res, "draft_token");
    const char* draft_args = csilk_json_get_string(tool_res, "draft_args_json");
    if (!draft_tok || !draft_tok[0] || !draft_args || !draft_args[0]) {
        const char* terr = csilk_json_get_string(tool_res, "error");
        if (out_reply) {
            char msg[320];
            snprintf(msg,
                     sizeof(msg),
                     "无法生成小票记账草案：%s",
                     (terr && terr[0]) ? terr : "请检查账本资金账户设置");
            *out_reply = strdup(msg);
        }
        csilk_json_free(tool_res);
        return 0;
    }

    char code[9];
    if (im_bot_generate_confirm_code(code, sizeof(code)) != 0) {
        csilk_json_free(tool_res);
        ocr_set_err(err, err_cap, "生成确认码失败");
        return -1;
    }
    char*                         summary_json = im_bot_build_action_summary_json("daily_expense", tool_res);
    int64_t                       now = (int64_t)time(NULL);
    mf_im_pending_action_create_t req = {
        .code = code,
        .user_id = user_id,
        .session_id = session_id,
        .ledger_id = eff_lid,
        .platform = (platform && platform[0]) ? platform : "wechat",
        .im_user_id = im_user_id ? im_user_id : "",
        .action_type = "daily_expense",
        .source = "receipt_ocr",
        .draft_token = draft_tok,
        .args_json = draft_args,
        .summary_json = summary_json ? summary_json : "{}",
        .expires_at = now + 600,
    };
    int ins_rc = mf_im_bot_pending_action_insert_v2(db_pool, &req);
    free(summary_json);
    if (ins_rc != 0) {
        csilk_json_free(tool_res);
        ocr_set_err(err, err_cap, "保存待确认草案失败");
        return -1;
    }

    const char* disp_cat = csilk_json_get_string(tool_res, "category_name");
    const char* disp_asset = csilk_json_get_string(tool_res, "asset_name");
    const char* disp_date = csilk_json_get_string(tool_res, "date");
    const char* disp_note = csilk_json_get_string(tool_res, "note");
    const char* pub_url = getenv("MINEFOLIO_PUBLIC_URL");
    bool        has_pub = pub_url && (strncmp(pub_url, "http://", 7) == 0 ||
                               strncmp(pub_url, "https://", 8) == 0);
    size_t      pub_len = has_pub ? strlen(pub_url) : 0;
    while (pub_len > 0 && pub_url[pub_len - 1] == '/') {
        pub_len--;
    }

    int pct = (conf > 0 && conf <= 1.0) ? (int)(conf * 100.0 + 0.5) : 90;
    size_t cap = 640 + (has_pub ? pub_len + 64 : 0);
    char*  reply = (char*)malloc(cap);
    if (reply) {
        size_t pos = (size_t)snprintf(
            reply,
            cap,
            "已识别小票草案（置信度 %d%%）：\n"
            "%s ¥%s · %s · %s\n"
            "日期：%s%s%s\n"
            "回复「确认 %s」记账，或「取消 %s」作废（10 分钟内有效）。",
            pct,
            strcmp(eff_type, "income") == 0 ? "收入" : "支出",
            amt_str,
            (disp_cat && disp_cat[0]) ? disp_cat : "未分类",
            (disp_asset && disp_asset[0]) ? disp_asset : "默认账户",
            (disp_date && disp_date[0]) ? disp_date : "-",
            (disp_note && disp_note[0]) ? " · 备注：" : "",
            (disp_note && disp_note[0]) ? disp_note : "",
            code,
            code);
        if (has_pub && pos + pub_len + 48 < cap) {
            snprintf(reply + pos,
                     cap - pos,
                     "\nApp 编辑确认：%.*s/settings?tab=im&confirm=%s",
                     (int)pub_len,
                     pub_url,
                     code);
        }
    }
    csilk_json_free(tool_res);
    if (out_reply) {
        *out_reply = reply;
    } else {
        free(reply);
    }
    return 0;
}
