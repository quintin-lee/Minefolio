#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "services/ai/tools/mcp/mcp_client.h"

int main(void) {
    printf("Running test_mcp_child_sanitation...\n");

    /* Create dummy file descriptors that parent process holds open */
    int dummy_pipe1[2];
    int dummy_pipe2[2];
    assert(pipe(dummy_pipe1) == 0);
    assert(pipe(dummy_pipe2) == 0);

    /* Set sensitive secrets in parent environment */
    setenv("JWT_SECRET", "super_secret_jwt_key_12345", 1);
    setenv("MINEFOLIO_DB_DSN", "postgres://user:pass@localhost/db", 1);

    /* Use bash script checking that descriptors are clean AND secrets are not leaked */
    mf_mcp_server_t s = {
        .transport = MCP_TRANSPORT_STDIO,
        .command = "bash",
        .args_json = "[\"-c\", \"if ls /proc/self/fd | grep -E '^([4-9]|[1-9][0-9]+)$' >/dev/null; then echo '{\\\"error\\\":\\\"leaked_fds\\\"}'; elif [ -n \\\"$JWT_SECRET\\\" ] || [ -n \\\"$MINEFOLIO_DB_DSN\\\" ]; then echo '{\\\"error\\\":\\\"leaked_secrets\\\"}'; else echo '{\\\"jsonrpc\\\":\\\"2.0\\\",\\\"id\\\":1,\\\"result\\\":{\\\"clean\\\":true}}'; fi\"]",
        .timeout_ms = 4000
    };

    mf_mcp_client_t* c = mf_mcp_client_new(&s);
    assert(c != NULL);

    char err[256] = {0};
    char* resp = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
    assert(resp != NULL);
    assert(strstr(resp, "\"clean\":true") != NULL);
    free(resp);

    close(dummy_pipe1[0]);
    close(dummy_pipe1[1]);
    close(dummy_pipe2[0]);
    close(dummy_pipe2[1]);
    mf_mcp_client_free(c);

    /* Test argv truncation when argc exceeds 40 arguments */
    {
        mf_mcp_server_t s_trunc = {
            .name = "test_trunc",
            .transport = MCP_TRANSPORT_STDIO,
            .command = "bash",
            .args_json = "[\"-c\", \"echo '{\\\"jsonrpc\\\":\\\"2.0\\\",\\\"id\\\":1,\\\"result\\\":{\\\"count\\\":'$#'}}'\", \"x\", "
                         "\"1\",\"2\",\"3\",\"4\",\"5\",\"6\",\"7\",\"8\",\"9\",\"10\","
                         "\"11\",\"12\",\"13\",\"14\",\"15\",\"16\",\"17\",\"18\",\"19\",\"20\","
                         "\"21\",\"22\",\"23\",\"24\",\"25\",\"26\",\"27\",\"28\",\"29\",\"30\","
                         "\"31\",\"32\",\"33\",\"34\",\"35\",\"36\",\"37\",\"38\",\"39\",\"40\","
                         "\"41\",\"42\",\"43\",\"44\",\"45\"]",
            .timeout_ms = 4000
        };
        mf_mcp_client_t* c_trunc = mf_mcp_client_new(&s_trunc);
        assert(c_trunc != NULL);
        char err_trunc[256] = {0};
        char* resp_trunc = mf_mcp_client_call_tool(c_trunc, "dummy", "{}", err_trunc, sizeof(err_trunc));
        assert(resp_trunc != NULL);
        /* Total args in argv capped at 40: argv[0]=bash, argv[1]=-c, argv[2]=script, argv[3]=$0, argv[4..39]=$1..$36 */
        assert(strstr(resp_trunc, "\"count\":36") != NULL);
        free(resp_trunc);
        mf_mcp_client_free(c_trunc);
    }

    /* Test child process group isolation (pgid == pid) and RLIMIT_CORE == 0 */
    {
        mf_mcp_server_t s_pg = {
            .name = "test_pgid_rlimit",
            .transport = MCP_TRANSPORT_STDIO,
            .command = "bash",
            .args_json = "[\"-c\", \"pg=$(ps -o pgid= -p $$ | tr -d ' '); core=$(ulimit -c); echo '{\\\"jsonrpc\\\":\\\"2.0\\\",\\\"id\\\":1,\\\"result\\\":{\\\"isolated\\\":'$([ \\\"$pg\\\" = \\\"$$\\\" ] && echo true || echo false)',\\\"core\\\":\\\"'$core'\\\"}}'\"]",
            .timeout_ms = 4000
        };
        mf_mcp_client_t* c_pg = mf_mcp_client_new(&s_pg);
        assert(c_pg != NULL);
        char err_pg[256] = {0};
        char* resp_pg = mf_mcp_client_call_tool(c_pg, "dummy", "{}", err_pg, sizeof(err_pg));
        assert(resp_pg != NULL);
        assert(strstr(resp_pg, "\"isolated\":true") != NULL);
        assert(strstr(resp_pg, "\"core\":\"0\"") != NULL);
        free(resp_pg);
        mf_mcp_client_free(c_pg);
    }

    /* Test unsolicited JSON-RPC notifications do not derail synchronous stdio calls */
    {
        mf_mcp_server_t s_notif = {
            .name = "test_notif_skip",
            .transport = MCP_TRANSPORT_STDIO,
            .command = "bash",
            .args_json = "[\"-c\", \"printf '{\\\"jsonrpc\\\":\\\"2.0\\\",\\\"method\\\":\\\"notifications/progress\\\",\\\"params\\\":{}}\\n{\\\"jsonrpc\\\":\\\"2.0\\\",\\\"id\\\":1,\\\"result\\\":{\\\"ok\\\":true}}\\n'\"]",
            .timeout_ms = 4000
        };
        mf_mcp_client_t* c_notif = mf_mcp_client_new(&s_notif);
        assert(c_notif != NULL);
        char  err_notif[256] = {0};
        char* resp_notif = mf_mcp_client_call_tool(c_notif, "dummy", "{}", err_notif, sizeof(err_notif));
        assert(resp_notif != NULL);
        assert(strstr(resp_notif, "\"ok\":true") != NULL);
        free(resp_notif);
        mf_mcp_client_free(c_notif);
    }

    printf("PASS: test_mcp_child_sanitation completed successfully\n");
    return 0;
}
