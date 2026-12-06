#include "common/http_safety.h"
#include "common/config.h"
#include "common/ai_trace.h"
#include "common/ai_config.h"
#include "common/db.h"
#include "common/ledger_utils.h"
#include "config/secret.h"
#include "core/ledger/ledger_types.h"
#include "domain/mcp/rules.h"
#include "domain/auth/repository.h"
#include "domain/ledger/entity.h"
#include "domain/ledger/repository.h"
#include "infrastructure/repositories/daily_expense_repo_impl.h"
#include "infrastructure/repositories/ledger_repo_impl.h"
#include "application/category/usecases.h"
#include "application/auth/usecases.h"
#include "application/mcp/usecases.h"
#include "application/report/commands.h"
#include "application/task/async_task_manager.h"
#include "services/report_asset_service.h"
#include "services/ai/tools/registry.h"
#include "services/ai/tools/dispatcher.h"
#include "services/ai/tools/context.h"
#include "services/ai/tools/mcp/mcp_client.h"
#include "services/ai/policy/confirmation.h"
#include "common/jwt.h"
#include "infrastructure/repositories/ai_repo_impl.h"
#include "infrastructure/repositories/ai_session_repo_impl.h"
#include "infrastructure/repositories/ai_memory_repo_impl.h"
#include "infrastructure/repositories/mcp_server_repo_impl.h"
#include "middlewares/csrf_middleware.h"
#include "middlewares/rate_limit.h"
#include "csilk/core/totp.h"
#include "csilk/csilk.h"
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static const char* TEST_DB_PATH = "/tmp/test_mf_sec_audit_reg.db";

#include "test_security_audit_regressions_internal1.h"

static void*
mock_mcp_http_server_thread(void* arg)
{
    mock_mcp_http_srv_t* srv = (mock_mcp_http_srv_t*)arg;
    const char*          body = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"ok\":1}}";
    char                 resp[512];
    snprintf(resp,
             sizeof(resp),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/json\r\n"
             "Content-Length: %zu\r\n"
             "Connection: close\r\n\r\n%s",
             strlen(body),
             body);

    for (int i = 0; i < srv->expected_reqs; i++) {
        int cfd = accept(srv->listen_fd, NULL, NULL);
        if (cfd < 0) {
            break;
        }
        size_t total = 0;
        while (total + 1 < sizeof(srv->captured[i])) {
            ssize_t n = recv(cfd, srv->captured[i] + total, sizeof(srv->captured[i]) - 1 - total, 0);
            if (n <= 0) {
                break;
            }
            total += (size_t)n;
            srv->captured[i][total] = '\0';
            if (strstr(srv->captured[i], "\r\n\r\n") != NULL &&
                strstr(srv->captured[i], "\"method\"") != NULL) {
                break;
            }
        }
        size_t sent = 0;
        size_t rlen = strlen(resp);
        while (sent < rlen) {
            ssize_t w = send(cfd, resp + sent, rlen - sent, 0);
            if (w <= 0) {
                break;
            }
            sent += (size_t)w;
        }
        close(cfd);
    }
    return NULL;
}

#include "test_security_audit_regressions_internal2.h"

char* receipt_base64_encode(const unsigned char* data, size_t input_length, size_t* output_length);

static void
test_receipt_base64_padding(void)
{
    printf("[6] Receipt base64 RFC 4648 padding vectors...\n");

    static const struct {
        const char* input;
        const char* expected;
    } vectors[] = {
        {"", ""},
        {"f", "Zg=="},
        {"fo", "Zm8="},
        {"foo", "Zm9v"},
        {"foob", "Zm9vYg=="},
        {"fooba", "Zm9vYmE="},
        {"foobar", "Zm9vYmFy"},
    };

    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
        size_t out_len = 0;
        char*  enc = receipt_base64_encode(
            (const unsigned char*)vectors[i].input, strlen(vectors[i].input), &out_len);
        assert(enc != NULL);
        assert(out_len == strlen(vectors[i].expected));
        assert(strcmp(enc, vectors[i].expected) == 0);
        free(enc);
    }

    /* Binary input with high bit and trailing zero bytes to ensure proper masking/padding */
    const unsigned char bin[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    size_t              bin_len = 0;
    char*               bin_enc = receipt_base64_encode(bin, sizeof(bin), &bin_len);
    assert(bin_enc != NULL);
    assert(bin_len == 8);
    assert(strcmp(bin_enc, "3q2+7w==") == 0);
    free(bin_enc);
}

#include "test_security_audit_regressions_internal3.h"

#include "test_security_audit_regressions_internal4.h"

int
main(void)
{
    printf("=== Starting Security & Audit Regression Tests ===\n");
    test_ssrf_and_mcp_url_hardening();
    test_ai_internal_only_gating();
    test_ledger_loss_and_trace_config_bounds();
    test_db_dsn_redaction();

    csilk_db_pool_t* pool = setup_test_db();
    test_db_backed_regressions(pool);
    test_secret_path_traversal_and_mcp_crlf();
    test_receipt_base64_padding();
    test_config_get_str_oob_regression();
    test_csrf_middleware_oauth_and_no_duplicate_cookie();
    test_rate_limit_uses_peer_ip_when_proxy_untrusted();
    test_totp_replay_and_window_hardening(pool);
    test_server_logout_revokes_token_version(pool);
    test_stage1_im_nonce_and_multi_card_executed(pool);

    cleanup_db_files();
    printf("=== All Security & Audit Regression Tests Passed ===\n");
    return 0;
}
