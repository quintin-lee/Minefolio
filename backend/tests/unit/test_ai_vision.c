#include "services/ai/model/vision.h"
#include "services/ai/model/provider.h"
#include "config/secret.h"
#include "csilk/csilk.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void
test_parse_data_url_valid(void)
{
    ai_vision_image_t img;

    assert(ai_vision_parse_data_url("data:image/png;base64,iVBORw0KGgo=", &img) == 0);
    assert(strcmp(img.mime, "image/png") == 0);
    assert(strcmp(img.b64_data, "iVBORw0KGgo=") == 0);

    assert(ai_vision_parse_data_url("DATA:IMAGE/JPG;BASE64,/9j/4AAQ", &img) == 0);
    assert(strcmp(img.mime, "image/jpeg") == 0);
    assert(strcmp(img.b64_data, "/9j/4AAQ") == 0);

    assert(ai_vision_parse_data_url("data:image/jpeg;base64,/9j/4AAQ", &img) == 0);
    assert(strcmp(img.mime, "image/jpeg") == 0);

    assert(ai_vision_parse_data_url("data:image/webp;base64,UklGRh4=", &img) == 0);
    assert(strcmp(img.mime, "image/webp") == 0);

    assert(ai_vision_parse_data_url("data:image/gif;base64,R0lGODlh", &img) == 0);
    assert(strcmp(img.mime, "image/gif") == 0);
}

static void
test_parse_data_url_rejects_invalid(void)
{
    ai_vision_image_t img;

    assert(ai_vision_parse_data_url(NULL, &img) != 0);
    assert(ai_vision_parse_data_url("", &img) != 0);
    assert(ai_vision_parse_data_url("http://example.com/a.png", &img) != 0);
    assert(ai_vision_parse_data_url("https://example.com/a.png", &img) != 0);
    assert(ai_vision_parse_data_url("file:///etc/passwd", &img) != 0);
    assert(ai_vision_parse_data_url("data:image/svg+xml;base64,PHN2Zz4=", &img) != 0);
    assert(ai_vision_parse_data_url("data:image/png,iVBORw0KGgo=", &img) != 0);
    assert(ai_vision_parse_data_url("data:image/png;base64,", &img) != 0);
    assert(ai_vision_parse_data_url("data:image/png;base64,\r\n", &img) != 0);
    assert(ai_vision_parse_data_url("data:image/png;base64,abc$def", &img) != 0);

    size_t oversized_len = AI_VISION_MAX_B64_BYTES + 32;
    char*  oversized = malloc(oversized_len);
    assert(oversized != NULL);
    const char* prefix = "data:image/png;base64,";
    size_t      plen = strlen(prefix);
    memcpy(oversized, prefix, plen);
    memset(oversized + plen, 'A', oversized_len - plen - 1);
    oversized[oversized_len - 1] = '\0';
    assert(ai_vision_parse_data_url(oversized, &img) != 0);
    free(oversized);
}

static void
test_build_request_openai(void)
{
    ai_vision_image_t imgs[2];
    const char*       u1 = "data:image/png;base64,iVBORw0KGgo=";
    const char*       u2 = "data:image/webp;base64,UklGRh4=";
    assert(ai_vision_parse_data_url(u1, &imgs[0]) == 0);
    assert(ai_vision_parse_data_url(u2, &imgs[1]) == 0);

    size_t out_len = 0;
    char*  json = ai_vision_build_request_json("openai", "gpt-4o", "请分析持仓", imgs, 2, &out_len);
    assert(json != NULL);
    assert(out_len > 0);

    csilk_json_t* root = csilk_json_parse(json);
    assert(root != NULL);
    assert(strcmp(csilk_json_get_string(root, "model"), "gpt-4o") == 0);
    const csilk_json_t* msgs = csilk_json_get(root, "messages");
    assert(msgs && csilk_json_array_size(msgs) == 1);
    const csilk_json_t* m0 = csilk_json_array_get(msgs, 0);
    const csilk_json_t* parts = csilk_json_get(m0, "content");
    assert(parts && csilk_json_array_size(parts) == 3);

    const csilk_json_t* p0 = csilk_json_array_get(parts, 0);
    assert(strcmp(csilk_json_get_string(p0, "type"), "text") == 0);
    assert(strstr(csilk_json_get_string(p0, "text"), "请分析持仓") != NULL);

    const csilk_json_t* p1 = csilk_json_array_get(parts, 1);
    assert(strcmp(csilk_json_get_string(p1, "type"), "image_url") == 0);
    const csilk_json_t* iu1 = csilk_json_get(p1, "image_url");
    assert(strcmp(csilk_json_get_string(iu1, "url"), u1) == 0);
    assert(strcmp(csilk_json_get_string(iu1, "detail"), "auto") == 0);

    const csilk_json_t* p2 = csilk_json_array_get(parts, 2);
    assert(strcmp(csilk_json_get_string(p2, "type"), "image_url") == 0);
    const csilk_json_t* iu2 = csilk_json_get(p2, "image_url");
    assert(strcmp(csilk_json_get_string(iu2, "url"), u2) == 0);

    csilk_json_free(root);
    free(json);
}

static void
test_build_request_anthropic(void)
{
    ai_vision_image_t img;
    assert(ai_vision_parse_data_url("data:image/jpg;base64,/9j/4AAQ", &img) == 0);

    char* json = ai_vision_build_request_json(
        "anthropic", "claude-3-5-sonnet-latest", "核对账单", &img, 1, NULL);
    assert(json != NULL);

    csilk_json_t* root = csilk_json_parse(json);
    assert(root != NULL);
    assert(strcmp(csilk_json_get_string(root, "model"), "claude-3-5-sonnet-latest") == 0);
    const csilk_json_t* msgs = csilk_json_get(root, "messages");
    const csilk_json_t* m0 = csilk_json_array_get(msgs, 0);
    const csilk_json_t* parts = csilk_json_get(m0, "content");
    assert(parts && csilk_json_array_size(parts) == 2);

    const csilk_json_t* p0 = csilk_json_array_get(parts, 0);
    assert(strcmp(csilk_json_get_string(p0, "type"), "image") == 0);
    const csilk_json_t* src = csilk_json_get(p0, "source");
    assert(strcmp(csilk_json_get_string(src, "type"), "base64") == 0);
    assert(strcmp(csilk_json_get_string(src, "media_type"), "image/jpeg") == 0);
    assert(strcmp(csilk_json_get_string(src, "data"), "/9j/4AAQ") == 0);

    const csilk_json_t* p1 = csilk_json_array_get(parts, 1);
    assert(strcmp(csilk_json_get_string(p1, "type"), "text") == 0);
    assert(strstr(csilk_json_get_string(p1, "text"), "核对账单") != NULL);

    csilk_json_free(root);
    free(json);
}

static void
test_extract_response_text(void)
{
    char* t1 = ai_vision_extract_response_text(
        "openai", "{\"choices\":[{\"message\":{\"content\":\"星巴克 45.00 元\"}}]}");
    assert(t1 && strcmp(t1, "星巴克 45.00 元") == 0);
    free(t1);

    char* t2 = ai_vision_extract_response_text(
        "openai",
        "{\"choices\":[{\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"A\"},"
        "{\"type\":\"text\",\"text\":\"B\"}]}}]}");
    assert(t2 && strcmp(t2, "A\nB") == 0);
    free(t2);

    char* t3 = ai_vision_extract_response_text(
        "anthropic",
        "{\"content\":[{\"type\":\"text\",\"text\":\"Line1\"},"
        "{\"type\":\"text\",\"text\":\"Line2\"}]}");
    assert(t3 && strcmp(t3, "Line1\nLine2") == 0);
    free(t3);

    assert(ai_vision_extract_response_text("openai", "{}") == NULL);
    assert(ai_vision_extract_response_text("anthropic", "{\"content\":[]}") == NULL);
    assert(ai_vision_extract_response_text("openai", "not-json") == NULL);
}

static void
test_analyze_guardrails_no_network(void)
{
    const char*        urls[] = {"data:image/png;base64,iVBORw0KGgo=",
                          "data:image/png;base64,iVBORw0KGgo=",
                          "data:image/png;base64,iVBORw0KGgo=",
                          "data:image/png;base64,iVBORw0KGgo="};
    ai_vision_result_t res;
    ai_provider_t      prov;
    memset(&prov, 0, sizeof(prov));
    snprintf(prov.id, sizeof(prov.id), "openai");
    snprintf(prov.name, sizeof(prov.name), "OpenAI");
    snprintf(prov.base_url, sizeof(prov.base_url), "https://api.openai.com/v1");

    /* Hermeticity: with an empty provider->api_key, ai_provider_resolve_api_key()
     * falls back to config_secret_get("AI_API_KEY"), which reads the ambient
     * environment (AI_API_KEY / MINEFOLIO_AI_API_KEY, plus the *_FILE variants).
     * A developer exporting AI_API_KEY would otherwise make the "missing API
     * key" assertion below fail even though the code under test is correct.
     * Clear every fallback source for the duration of this case. */
    unsetenv("AI_API_KEY");
    unsetenv("MINEFOLIO_AI_API_KEY");
    unsetenv("AI_API_KEY_FILE");
    unsetenv("MINEFOLIO_AI_API_KEY_FILE");

    /* 0 images / > 3 images rejected */
    assert(ai_vision_analyze_images(&prov, "gpt-4o", NULL, urls, 0, AI_PRIVACY_FULL, &res) != 0);
    assert(res.error[0] != '\0');
    assert(ai_vision_analyze_images(&prov, "gpt-4o", NULL, urls, 4, AI_PRIVACY_FULL, &res) != 0);
    assert(res.error[0] != '\0');

    /* Missing API key on non-ollama provider */
    assert(ai_vision_analyze_images(&prov, "gpt-4o", NULL, urls, 1, AI_PRIVACY_FULL, &res) != 0);
    assert(strstr(res.error, "API Key") != NULL);

    /* Non-ollama loopback URL blocked by SSRF guard by default */
    snprintf(prov.api_key, sizeof(prov.api_key), "sk-test-key");
    snprintf(prov.base_url, sizeof(prov.base_url), "http://127.0.0.1:59998/v1");
    config_secret_set_test_mode(true);
    config_secret_set_test_override("MINEFOLIO_AI_ALLOW_LOCAL", NULL);
    assert(!ai_provider_allow_local("openai"));
    assert(ai_vision_analyze_images(&prov, "gpt-4o", NULL, urls, 1, AI_PRIVACY_FULL, &res) != 0);
    assert(strstr(res.error, "SSRF") != NULL);

    /* With MINEFOLIO_AI_ALLOW_LOCAL=1, openai driver local URL passes SSRF check */
    config_secret_set_test_override("MINEFOLIO_AI_ALLOW_LOCAL", "1");
    assert(ai_provider_allow_local("openai"));
    assert(ai_vision_analyze_images(&prov, "gpt-4o", NULL, urls, 1, AI_PRIVACY_FULL, &res) != 0);
    assert(strstr(res.error, "SSRF") == NULL);
    config_secret_set_test_override("MINEFOLIO_AI_ALLOW_LOCAL", NULL);

    /* Even ollama blocks cloud metadata 169.254.169.254 */
    snprintf(prov.id, sizeof(prov.id), "ollama");
    snprintf(prov.base_url, sizeof(prov.base_url), "http://169.254.169.254/latest/meta-data");
    assert(ai_vision_analyze_images(&prov, "llava", NULL, urls, 1, AI_PRIVACY_FULL, &res) != 0);
    assert(strstr(res.error, "SSRF") != NULL);
}

static void
test_vision_privacy_mode_redaction_and_prompts(void)
{
    ai_vision_image_t img;
    assert(ai_vision_parse_data_url("data:image/png;base64,iVBORw0KGgo=", &img) == 0);

    char* qjson = ai_vision_build_request_json_ex(
        "openai", "gpt-4o", "分析截图", &img, 1, AI_PRIVACY_RATIO_ONLY, NULL);
    assert(qjson != NULL);
    assert(strstr(qjson, "RATIO_ONLY") != NULL);
    free(qjson);

    char* masked_full =
        ai_vision_sanitize_output_text("卡号 6222021234567890123 消费 ¥128.50", AI_PRIVACY_FULL);
    assert(masked_full != NULL);
    assert(strstr(masked_full, "6222021234567890123") == NULL);
    assert(strstr(masked_full, "128.50") != NULL);
    free(masked_full);

    char* masked_ratio = ai_vision_sanitize_output_text(
        "2026-12-01 星巴克消费 ¥128.50，占比 15.5%，余额 CNY 9,800，持仓 1000 股，负债 180万元",
        AI_PRIVACY_RATIO_ONLY);
    assert(masked_ratio != NULL);
    assert(strstr(masked_ratio, "128.50") == NULL);
    assert(strstr(masked_ratio, "9,800") == NULL);
    assert(strstr(masked_ratio, "1000") == NULL);
    assert(strstr(masked_ratio, "180") == NULL);
    assert(strstr(masked_ratio, "2026-12-01") != NULL);
    assert(strstr(masked_ratio, "15.5%") != NULL);
    free(masked_ratio);
}

int
main(void)
{
    test_parse_data_url_valid();
    test_parse_data_url_rejects_invalid();
    test_build_request_openai();
    test_build_request_anthropic();
    test_extract_response_text();
    test_analyze_guardrails_no_network();
    test_vision_privacy_mode_redaction_and_prompts();
    printf("test_ai_vision: all assertions passed\n");
    return 0;
}
