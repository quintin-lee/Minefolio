#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "services/ai/tools/mcp/mcp_client.h"
#include "services/ai/tools/mcp/mcp_client_internal.h"

typedef struct {
    int    pipe_fd;
    size_t total_bytes;
} feeder_arg_t;

typedef struct {
    int         listen_fd;
    const char* bodies[2];
    const char* content_types[2];
} http_mock_arg_t;

static void* http_sse_mock_server(void* raw) {
    http_mock_arg_t* m = (http_mock_arg_t*)raw;
    for (int i = 0; i < 2; i++) {
        int cfd = accept(m->listen_fd, NULL, NULL);
        if (cfd < 0) break;
        char buf[2048];
        (void)read(cfd, buf, sizeof(buf) - 1);
        size_t blen = strlen(m->bodies[i]);
        char   hdr[512];
        int    hlen = snprintf(hdr, sizeof(hdr),
                            "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n"
                            "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                            m->content_types[i], blen);
        if (hlen > 0) {
            (void)write(cfd, hdr, (size_t)hlen);
            (void)write(cfd, m->bodies[i], blen);
        }
        close(cfd);
    }
    return NULL;
}

static void* huge_stream_feeder(void* arg) {
    feeder_arg_t* a = (feeder_arg_t*)arg;
    char chunk[4096];
    memset(chunk, 'X', sizeof(chunk));
    size_t written = 0;
    while (written < a->total_bytes) {
        size_t to_write = (a->total_bytes - written > sizeof(chunk)) ? sizeof(chunk) : (a->total_bytes - written);
        ssize_t w = write(a->pipe_fd, chunk, to_write);
        if (w <= 0) break;
        written += w;
    }
    close(a->pipe_fd);
    return NULL;
}

int main(void) {
    /* Ignore SIGPIPE so feeder does not kill test process when framer caps at 1MB */
    signal(SIGPIPE, SIG_IGN);
    printf("Running test_mcp_client_io...\n");

    mf_mcp_server_t s = {
        .transport = MCP_TRANSPORT_STDIO,
        .timeout_ms = 2000
    };
    mf_mcp_client_t* c = mf_mcp_client_new(&s);
    assert(c != NULL);
    assert(c->err_fd == -1);
    assert(c->framer.head == 0 && c->framer.tail == 0);
    assert(sizeof(c->last_error) >= 1024);

    int out_pipe[2];
    int in_pipe[2];
    assert(pipe(out_pipe) == 0);
    assert(pipe(in_pipe) == 0);
    c->read_fd = out_pipe[0];
    c->write_fd = in_pipe[1];

    /* Test 1: Single small frame */
    const char* frame1 = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"status\":\"ok\"}}\n";
    assert(write(out_pipe[1], frame1, strlen(frame1)) == (ssize_t)strlen(frame1));

    char err[256] = {0};
    char* resp1 = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
    assert(resp1 != NULL);
    assert(strstr(resp1, "\"status\":\"ok\"") != NULL);
    free(resp1);

    /* Test 2: Frame crossing 4KB buffer boundary (8KB payload) */
    size_t big_sz = 8192;
    char* big_frame = (char*)malloc(big_sz + 64);
    assert(big_frame != NULL);
    strcpy(big_frame, "{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"data\":\"");
    size_t prefix_len = strlen(big_frame);
    memset(big_frame + prefix_len, 'A', big_sz);
    big_frame[prefix_len + big_sz] = '\0';
    strcat(big_frame, "\"}}\n");

    assert(write(out_pipe[1], big_frame, strlen(big_frame)) == (ssize_t)strlen(big_frame));
    char* resp2 = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
    assert(resp2 != NULL);
    assert(strlen(resp2) > big_sz);
    free(resp2);
    free(big_frame);

    /* Test 3: Multiple small frames in one buffer (framing cursor advancement) */
    const char* multi = "{\"jsonrpc\":\"2.0\",\"id\":3,\"result\":{\"idx\":3}}\n{\"jsonrpc\":\"2.0\",\"id\":4,\"result\":{\"idx\":4}}\n";
    assert(write(out_pipe[1], multi, strlen(multi)) == (ssize_t)strlen(multi));
    char* resp_m1 = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
    assert(resp_m1 != NULL);
    assert(strstr(resp_m1, "\"idx\":3") != NULL);
    free(resp_m1);
    char* resp_m2 = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
    assert(resp_m2 != NULL);
    assert(strstr(resp_m2, "\"idx\":4") != NULL);
    free(resp_m2);

    /* Close previous out_pipe ends before Test 4 to avoid descriptor leaks */
    close(out_pipe[1]);
    close(out_pipe[0]);

    /* Test 4: Frame exceeding 1MB cap safely intercepted without pipe deadlock */
    int huge_pipe[2];
    assert(pipe(huge_pipe) == 0);
    c->read_fd = huge_pipe[0];
    feeder_arg_t f_arg = { .pipe_fd = huge_pipe[1], .total_bytes = 1024 * 1024 + 16 };
    pthread_t f_th;
    assert(pthread_create(&f_th, NULL, huge_stream_feeder, &f_arg) == 0);

    char* resp3 = mf_mcp_client_call_tool(c, "dummy", "{}", err, sizeof(err));
    pthread_join(f_th, NULL);
    assert(resp3 == NULL);
    assert(strstr(err, "1MB limit") != NULL);

    /* Cleanly close huge_pipe and set c->read_fd to -1 to avoid double-close in free */
    close(huge_pipe[0]);
    c->read_fd = -1;
    close(in_pipe[0]);
    mf_mcp_client_free(c);

    /* Test 5: Monotonic deadline prevents stderr trickling from resetting timeout_ms forever */
    {
        mf_mcp_server_t s_trickle = {
            .name = "stderr_trickle",
            .transport = MCP_TRANSPORT_STDIO,
            .command = "bash",
            .args_json = "[\"-c\", \"i=0; while [ $i -lt 25 ]; do printf x >&2; sleep 0.05; i=$((i+1)); done\"]",
            .timeout_ms = 200
        };
        mf_mcp_client_t* ct = mf_mcp_client_new(&s_trickle);
        assert(ct != NULL);

        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        char err_t[256] = {0};
        char* resp_t = mf_mcp_client_call_tool(ct, "dummy", "{}", err_t, sizeof(err_t));
        clock_gettime(CLOCK_MONOTONIC, &t1);

        long elapsed_ms = (long)((t1.tv_sec - t0.tv_sec) * 1000LL +
                                 (t1.tv_nsec - t0.tv_nsec) / 1000000LL);
        assert(resp_t == NULL);
        assert(strstr(err_t, "timed out") != NULL);
        assert(elapsed_ms >= 180 && elapsed_ms < 500);
        mf_mcp_client_free(ct);
    }

    /* Test 6: NULL out_err / err_sz == 0 does not crash on stdio failure or success */
    {
        mf_mcp_server_t s_null = {.name = "null_err_fail",
                                  .transport = MCP_TRANSPORT_STDIO,
                                  .command = "/nonexistent_mcp_bin_xyz_999",
                                  .timeout_ms = 500};
        mf_mcp_client_t* cn = mf_mcp_client_new(&s_null);
        assert(cn != NULL);
        char* rfail = mf_mcp_stdio_call(cn, "{}", NULL, 0);
        assert(rfail == NULL);
        mf_mcp_client_free(cn);

        int p_out[2], p_in[2];
        assert(pipe(p_out) == 0 && pipe(p_in) == 0);
        mf_mcp_server_t s_ok = {.transport = MCP_TRANSPORT_STDIO, .timeout_ms = 500};
        mf_mcp_client_t* cok = mf_mcp_client_new(&s_ok);
        assert(cok != NULL);
        cok->read_fd = p_out[0];
        cok->write_fd = p_in[1];
        const char* ok_frame = "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"null-err-ok\"}]}}\n";
        assert(write(p_out[1], ok_frame, strlen(ok_frame)) == (ssize_t)strlen(ok_frame));
        char* rok = mf_mcp_client_call_tool(cok, "dummy", "{}", NULL, 0);
        assert(rok != NULL && strcmp(rok, "null-err-ok") == 0);
        free(rok);
        close(p_out[1]);
        close(p_in[0]);
        mf_mcp_client_free(cok);
    }

    /* Test 7: HTTP SSE skips notification frames & NULL out_err / invalid JSON leaves out_headers NULL */
    {
        setenv("MINEFOLIO_MCP_ALLOW_LOCAL", "1", 1);
        int lfd = socket(AF_INET, SOCK_STREAM, 0);
        assert(lfd >= 0);
        int yes = 1;
        setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        struct sockaddr_in addr = {0};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        assert(bind(lfd, (struct sockaddr*)&addr, sizeof(addr)) == 0);
        assert(listen(lfd, 4) == 0);
        socklen_t alen = sizeof(addr);
        assert(getsockname(lfd, (struct sockaddr*)&addr, &alen) == 0);

        http_mock_arg_t marg = {
            .listen_fd = lfd,
            .content_types = {"text/event-stream", "text/plain"},
            .bodies =
                {
                    "event: message\ndata: {\"jsonrpc\":\"2.0\",\"method\":\"notifications/progress\",\"params\":{\"progress\":1}}\n\n"
                    "event: message\ndata: {\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"sse-ok\"}]}}\n\n",
                    "not-valid-json",
                },
        };
        pthread_t htid;
        assert(pthread_create(&htid, NULL, http_sse_mock_server, &marg) == 0);

        mf_mcp_server_t sh = {
            .name = "http_sse_test",
            .transport = MCP_TRANSPORT_HTTP,
            .timeout_ms = 2000,
        };
        snprintf(sh.url, sizeof(sh.url), "http://127.0.0.1:%u/mcp", (unsigned)ntohs(addr.sin_port));
        mf_mcp_client_t* ch = mf_mcp_client_new(&sh);
        assert(ch != NULL);

        char herr[256] = {0};
        char* sse_res = mf_mcp_client_call_tool(ch, "dummy", "{}", herr, sizeof(herr));
        assert(sse_res != NULL && strcmp(sse_res, "sse-ok") == 0);
        free(sse_res);

        struct curl_slist* leak_check_hdrs = (struct curl_slist*)(uintptr_t)0x1;
        int http_code = 0;
        char* bad_res = mf_mcp_http_call(ch, "{}", 2000, &leak_check_hdrs, NULL, 0, &http_code);
        assert(bad_res == NULL);
        assert(leak_check_hdrs == NULL);

        mf_mcp_client_free(ch);
        pthread_join(htid, NULL);
        close(lfd);
    }

    printf("PASS: test_mcp_client_io completed successfully\n");
    return 0;
}
