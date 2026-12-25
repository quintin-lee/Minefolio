#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "setup_page.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char*
mf_desktop_html_escape(const char* text)
{
    if (!text) {
        char* empty = malloc(1);
        if (empty) {
            empty[0] = '\0';
        }
        return empty;
    }

    size_t cap = strlen(text) * 6 + 1;
    char*  out = malloc(cap);
    if (!out) {
        return NULL;
    }

    size_t pos = 0;
    for (const unsigned char* p = (const unsigned char*)text; *p; p++) {
        const char* rep = NULL;
        size_t      rlen = 0;
        switch (*p) {
        case '&':
            rep = "&amp;";
            rlen = 5;
            break;
        case '<':
            rep = "&lt;";
            rlen = 4;
            break;
        case '>':
            rep = "&gt;";
            rlen = 4;
            break;
        case '"':
            rep = "&quot;";
            rlen = 6;
            break;
        case '\'':
            rep = "&#39;";
            rlen = 5;
            break;
        default:
            out[pos++] = (char)*p;
            continue;
        }
        memcpy(out + pos, rep, rlen);
        pos += rlen;
    }
    out[pos] = '\0';
    return out;
}

static char*
alloc_vprintf(const char* fmt, ...)
{
    va_list ap1;
    va_start(ap1, fmt);
    int len = vsnprintf(NULL, 0, fmt, ap1);
    va_end(ap1);
    if (len < 0) {
        return NULL;
    }
    char* buf = malloc((size_t)len + 1);
    if (!buf) {
        return NULL;
    }
    va_list ap2;
    va_start(ap2, fmt);
    vsnprintf(buf, (size_t)len + 1, fmt, ap2);
    va_end(ap2);
    return buf;
}

char*
mf_desktop_render_setup_html(mf_desktop_mode_t current_mode,
                             const char*       current_url,
                             const char*       notice)
{
    return mf_desktop_render_setup_html_with_nonce(current_mode, current_url, notice, NULL);
}

char*
mf_desktop_render_setup_html_with_nonce(mf_desktop_mode_t current_mode,
                                        const char*       current_url,
                                        const char*       notice,
                                        const char*       ipc_nonce)
{
    const char* initial_url =
        (current_url && current_url[0]) ? current_url : "http://127.0.0.1:8080";
    char* escaped_url = mf_desktop_html_escape(initial_url);
    char* escaped_notice = (notice && notice[0]) ? mf_desktop_html_escape(notice) : NULL;
    char* escaped_nonce = mf_desktop_html_escape((ipc_nonce && ipc_nonce[0]) ? ipc_nonce : "");
    if (!escaped_url || !escaped_nonce) {
        free(escaped_url);
        free(escaped_notice);
        free(escaped_nonce);
        return NULL;
    }

    char* notice_html = NULL;
    if (escaped_notice) {
        notice_html = alloc_vprintf("<div class='notice'>%s</div>", escaped_notice);
        free(escaped_notice);
        if (!notice_html) {
            free(escaped_url);
            return NULL;
        }
    }

    const char* mode_badge = (current_mode == MF_DESKTOP_MODE_REMOTE)
                                 ? "当前模式：远程服务端"
                                 : "当前模式：本地单机（内置引擎）";

    char* html = alloc_vprintf(
        "<!doctype html>\n"
        "<html lang='zh-CN'>\n"
        "<head>\n"
        "<meta charset='utf-8'>\n"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>\n"
        "<title>Minefolio Desktop - 运行模式与服务端设置</title>\n"
        "<style>\n"
        "  :root { color-scheme: dark; }\n"
        "  * { box-sizing: border-box; }\n"
        "  body {\n"
        "    margin: 0; min-height: 100vh; background: #0c0b0a; color: #eceff4;\n"
        "    font-family: system-ui, -apple-system, 'Noto Sans SC', sans-serif;\n"
        "    display: flex; align-items: center; justify-content: center; padding: 24px;\n"
        "  }\n"
        "  .card {\n"
        "    width: 100%%; max-width: 560px; background: #181614; border: 1px solid #302c28;\n"
        "    border-radius: 14px; padding: 28px 30px; box-shadow: 0 18px 44px rgba(0,0,0,0.5);\n"
        "  }\n"
        "  .head { display: flex; align-items: center; justify-content: space-between; gap: 12px; margin-bottom: 8px; }\n"
        "  h1 { margin: 0; font-size: 21px; font-weight: 600; }\n"
        "  .badge {\n"
        "    font-size: 12px; padding: 4px 10px; border-radius: 999px;\n"
        "    background: rgba(129,161,193,0.14); border: 1px solid rgba(129,161,193,0.35); color: #81a1c1;\n"
        "  }\n"
        "  .sub { margin: 0 0 18px; color: #b5afa6; font-size: 14px; line-height: 1.5; }\n"
        "  .section {\n"
        "    border: 1px solid #2b2723; border-radius: 11px; padding: 16px 18px;\n"
        "    background: #141210; margin-bottom: 14px;\n"
        "  }\n"
        "  .section h2 { margin: 0 0 6px; font-size: 15px; color: #eceff4; }\n"
        "  .section p { margin: 0 0 12px; font-size: 13px; color: #9c958c; line-height: 1.45; }\n"
        "  label { display: block; font-size: 13px; color: #d8d2c9; margin-bottom: 8px; }\n"
        "  input[type=url] {\n"
        "    width: 100%%; padding: 11px 13px; border-radius: 9px; border: 1px solid #3d3833;\n"
        "    background: #0f0e0d; color: #eceff4; font-size: 14px; outline: none;\n"
        "  }\n"
        "  input[type=url]:focus { border-color: #81a1c1; }\n"
        "  .presets { display: flex; gap: 8px; flex-wrap: wrap; margin: 10px 0 14px; }\n"
        "  .chip {\n"
        "    background: #24211d; color: #d8d2c9; border: 1px solid #3d3833;\n"
        "    border-radius: 999px; padding: 5px 11px; font-size: 12px; cursor: pointer;\n"
        "  }\n"
        "  .chip:hover { border-color: #81a1c1; color: #fff; }\n"
        "  .actions { display: flex; gap: 10px; }\n"
        "  .btn {\n"
        "    border: 0; border-radius: 9px; padding: 10px 16px;\n"
        "    font-size: 14px; font-weight: 600; cursor: pointer;\n"
        "  }\n"
        "  .btn-primary { background: #81a1c1; color: #0c0b0a; flex: 1; }\n"
        "  .btn-secondary { background: #26231f; color: #eceff4; border: 1px solid #3d3833; }\n"
        "  .status { margin-top: 12px; font-size: 13px; color: #b5afa6; min-height: 20px; line-height: 1.45; }\n"
        "  .status.err { color: #e57373; }\n"
        "  .status.ok { color: #a3be8c; }\n"
        "  .notice {\n"
        "    margin-bottom: 16px; padding: 10px 12px; border-radius: 8px;\n"
        "    background: rgba(235,203,139,0.12); border: 1px solid rgba(235,203,139,0.35);\n"
        "    color: #ebcb8b; font-size: 13px; line-height: 1.45;\n"
        "  }\n"
        "  .hint { margin-top: 14px; font-size: 12px; color: #8c857b; line-height: 1.5; }\n"
        "</style>\n"
        "</head>\n"
        "<body>\n"
        "  <div class='card'>\n"
        "    <div class='head'>\n"
        "      <h1>Minefolio Linux Desktop</h1>\n"
        "      <span class='badge'>%s</span>\n"
        "    </div>\n"
        "    <p class='sub'>选择在本地运行内置资产引擎，或连接远程/局域网的自托管 Minefolio 服务端。</p>\n"
        "    %s\n"
        "    <div class='section'>\n"
        "      <h2>本地单机模式（内置引擎）</h2>\n"
        "      <p>单进程内置 C23 后端与本地 SQLite 数据库（无需 Docker 或外部服务）。</p>\n"
        "      <div class='actions'>\n"
        "        <button type='button' class='btn btn-secondary' style='flex:1' onclick='useLocal()'>使用本地内置引擎</button>\n"
        "      </div>\n"
        "    </div>\n"
        "    <div class='section'>\n"
        "      <h2>连接远程服务端</h2>\n"
        "      <p>连接已部署的 Docker / NAS / 云端 Minefolio 实例（配置将保存至 desktop.ini）。</p>\n"
        "      <label for='url'>服务端地址 (Server URL)</label>\n"
        "      <input id='url' type='url' value='%s' placeholder='http://127.0.0.1:8080' autocomplete='url' />\n"
        "      <div class='presets'>\n"
        "        <button type='button' class='chip' onclick=\"setUrl('http://127.0.0.1:8080')\">本机 Docker (127.0.0.1:8080)</button>\n"
        "        <button type='button' class='chip' onclick=\"setUrl('http://localhost:8080')\">localhost:8080</button>\n"
        "      </div>\n"
        "      <div class='actions'>\n"
        "        <button id='connectBtn' type='button' class='btn btn-primary' onclick='testAndConnect()'>测试并连接</button>\n"
        "        <button type='button' class='btn btn-secondary' onclick='connectDirect()'>直接连接</button>\n"
        "      </div>\n"
        "      <div id='status' class='status'></div>\n"
        "    </div>\n"
        "    <div class='hint'>提示：按 Ctrl+Shift+S 可随时切回此模式设置页；按 F5 刷新页面。</div>\n"
        "  </div>\n"
        "<script>\n"
        "  const input = document.getElementById('url');\n"
        "  const statusEl = document.getElementById('status');\n"
        "  const IPC_NONCE = '%s';\n"
        "  function postHost(msg) {\n"
        "    if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.minefolioDesktop) {\n"
        "      const p = IPC_NONCE ? (IPC_NONCE + ':') : '';\n"
        "      window.webkit.messageHandlers.minefolioDesktop.postMessage(p + msg);\n"
        "    }\n"
        "  }\n"
        "  function useLocal() {\n"
        "    statusEl.className = 'status';\n"
        "    statusEl.textContent = '正在启动或切换至本地内置服务 ...';\n"
        "    postHost('use_local');\n"
        "  }\n"
        "  function setUrl(v) { input.value = v; input.focus(); }\n"
        "  function normalizeInput() {\n"
        "    let v = (input.value || '').trim().replace(/\\/+$/, '');\n"
        "    if (!/^https?:\\/\\//i.test(v)) {\n"
        "      statusEl.className = 'status err';\n"
        "      statusEl.textContent = '请输入以 http:// 或 https:// 开头的完整服务端地址。';\n"
        "      return null;\n"
        "    }\n"
        "    return v;\n"
        "  }\n"
        "  function connectDirect() {\n"
        "    const v = normalizeInput();\n"
        "    if (v) postHost('save_remote:' + v);\n"
        "  }\n"
        "  async function testAndConnect() {\n"
        "    const v = normalizeInput();\n"
        "    if (!v) return;\n"
        "    statusEl.className = 'status';\n"
        "    statusEl.textContent = '正在探测 ' + v + '/healthz ...';\n"
        "    const ctrl = new AbortController();\n"
        "    const timer = setTimeout(() => ctrl.abort(), 4500);\n"
        "    try {\n"
        "      const resp = await fetch(v + '/healthz', { method: 'GET', signal: ctrl.signal });\n"
        "      clearTimeout(timer);\n"
        "      if (resp.ok) {\n"
        "        statusEl.className = 'status ok';\n"
        "        statusEl.textContent = '连接成功，正在进入 Minefolio ...';\n"
        "        postHost('save_remote:' + v);\n"
        "        return;\n"
        "      }\n"
        "      statusEl.className = 'status err';\n"
        "      statusEl.textContent = '服务端返回 HTTP ' + resp.status + '，若使用自定义反代请点击“直接连接”。';\n"
        "    } catch (e) {\n"
        "      clearTimeout(timer);\n"
        "      statusEl.className = 'status err';\n"
        "      statusEl.textContent = '探测失败（可能未启动、端口不可达或未放行 CORS）。如确认地址可访问，请点击“直接连接”。';\n"
        "    }\n"
        "  }\n"
        "  input.addEventListener('keydown', (e) => { if (e.key === 'Enter') testAndConnect(); });\n"
        "</script>\n"
        "</body>\n"
        "</html>\n",
        mode_badge,
        notice_html ? notice_html : "",
        escaped_url,
        escaped_nonce);

    free(notice_html);
    free(escaped_url);
    free(escaped_nonce);
    return html;
}

char*
mf_desktop_render_offline_html(const char*       failed_url,
                               const char*       reason,
                               mf_desktop_mode_t mode)
{
    return mf_desktop_render_offline_html_with_nonce(failed_url, reason, mode, NULL);
}

char*
mf_desktop_render_offline_html_with_nonce(const char*       failed_url,
                                          const char*       reason,
                                          mf_desktop_mode_t mode,
                                          const char*       ipc_nonce)
{
    char* escaped_url = mf_desktop_html_escape(failed_url ? failed_url : "");
    char* escaped_reason = mf_desktop_html_escape(
        (reason && reason[0]) ? reason : "Connection failed");
    char* escaped_nonce = mf_desktop_html_escape((ipc_nonce && ipc_nonce[0]) ? ipc_nonce : "");
    if (!escaped_url || !escaped_reason || !escaped_nonce) {
        free(escaped_url);
        free(escaped_reason);
        free(escaped_nonce);
        return NULL;
    }

    const char* title = (mode == MF_DESKTOP_MODE_REMOTE)
                            ? "无法连接到 Minefolio 服务端"
                            : "Minefolio 页面加载失败";

    char* html = alloc_vprintf(
        "<!doctype html>\n"
        "<html lang='zh-CN'>\n"
        "<head>\n"
        "<meta charset='utf-8'>\n"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>\n"
        "<title>Minefolio Desktop - Connection Error</title>\n"
        "<style>\n"
        "  body {\n"
        "    margin: 0; min-height: 100vh; background: #0c0b0a; color: #eceff4;\n"
        "    font-family: system-ui, -apple-system, 'Noto Sans SC', sans-serif;\n"
        "    display: flex; align-items: center; justify-content: center; padding: 24px;\n"
        "  }\n"
        "  .card {\n"
        "    width: 100%%; max-width: 520px; background: #181614; border: 1px solid #302c28;\n"
        "    border-radius: 14px; padding: 28px 30px;\n"
        "  }\n"
        "  h2 { margin: 0 0 12px; color: #ebcb8b; font-size: 20px; }\n"
        "  p { margin: 8px 0; color: #d8d2c9; font-size: 14px; line-height: 1.5; word-break: break-word; }\n"
        "  .actions { display: flex; gap: 10px; margin-top: 18px; }\n"
        "  button {\n"
        "    border: 0; border-radius: 9px; padding: 10px 16px;\n"
        "    font-size: 14px; font-weight: 600; cursor: pointer;\n"
        "  }\n"
        "  .primary { background: #81a1c1; color: #0c0b0a; }\n"
        "  .secondary { background: #26231f; color: #eceff4; border: 1px solid #3d3833; }\n"
        "</style>\n"
        "</head>\n"
        "<body>\n"
        "  <div class='card'>\n"
        "    <h2>%s</h2>\n"
        "    <p><strong>目标地址：</strong>%s</p>\n"
        "    <p><strong>原因：</strong>%s</p>\n"
        "    <div class='actions'>\n"
        "      <button class='primary' onclick=\"sendMsg('retry')\">重试连接</button>\n"
        "      <button class='secondary' onclick=\"sendMsg('open_setup')\">切换模式 / 服务端地址</button>\n"
        "    </div>\n"
        "  </div>\n"
        "<script>\n"
        "  const IPC_NONCE = '%s';\n"
        "  function sendMsg(msg) {\n"
        "    if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.minefolioDesktop) {\n"
        "      const p = IPC_NONCE ? (IPC_NONCE + ':') : '';\n"
        "      window.webkit.messageHandlers.minefolioDesktop.postMessage(p + msg);\n"
        "    }\n"
        "  }\n"
        "</script>\n"
        "</body>\n"
        "</html>\n",
        title,
        escaped_url,
        escaped_reason,
        escaped_nonce);

    free(escaped_url);
    free(escaped_reason);
    free(escaped_nonce);
    return html;
}
