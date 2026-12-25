#include "setup_page.h"

namespace mf_win {

std::string
html_escape(const std::string& text)
{
    std::string out;
    out.reserve(text.size() + 16);
    for (char ch : text) {
        switch (ch) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += ch; break;
        }
    }
    return out;
}

std::string
render_setup_html(const std::string& current_url, const std::string& notice)
{
    return render_setup_html_with_nonce(current_url, notice, {});
}

std::string
render_setup_html_with_nonce(const std::string& current_url,
                             const std::string& notice,
                             const std::string& ipc_nonce)
{
    const std::string initial_url =
        current_url.empty() ? "http://127.0.0.1:8080" : current_url;
    const std::string escaped_url = html_escape(initial_url);
    const std::string escaped_notice = html_escape(notice);
    const std::string escaped_nonce = html_escape(ipc_nonce);

    std::string notice_html;
    if (!escaped_notice.empty()) {
        notice_html = "<div class='notice'>" + escaped_notice + "</div>";
    }

    return R"HTML(<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Minefolio Desktop - Server Setup</title>
<style>
  :root { color-scheme: dark; }
  * { box-sizing: border-box; }
  body {
    margin: 0;
    min-height: 100vh;
    background: #0c0b0a;
    color: #eceff4;
    font-family: "Segoe UI", "Microsoft YaHei UI", system-ui, sans-serif;
    display: flex;
    align-items: center;
    justify-content: center;
    padding: 24px;
  }
  .card {
    width: 100%;
    max-width: 520px;
    background: #181614;
    border: 1px solid #302c28;
    border-radius: 14px;
    padding: 28px 30px;
    box-shadow: 0 18px 44px rgba(0, 0, 0, 0.5);
  }
  h1 { margin: 0 0 8px; font-size: 22px; font-weight: 600; }
  .sub { margin: 0 0 20px; color: #b5afa6; font-size: 14px; line-height: 1.5; }
  label { display: block; font-size: 13px; color: #d8d2c9; margin-bottom: 8px; }
  input[type=url] {
    width: 100%;
    padding: 11px 13px;
    border-radius: 9px;
    border: 1px solid #3d3833;
    background: #0f0e0d;
    color: #eceff4;
    font-size: 14px;
    outline: none;
  }
  input[type=url]:focus { border-color: #81a1c1; }
  .presets { display: flex; gap: 8px; flex-wrap: wrap; margin: 12px 0 18px; }
  .chip {
    background: #24211d;
    color: #d8d2c9;
    border: 1px solid #3d3833;
    border-radius: 999px;
    padding: 5px 11px;
    font-size: 12px;
    cursor: pointer;
  }
  .chip:hover { border-color: #81a1c1; color: #fff; }
  .actions { display: flex; gap: 10px; margin-top: 8px; }
  .btn {
    border: 0;
    border-radius: 9px;
    padding: 10px 16px;
    font-size: 14px;
    font-weight: 600;
    cursor: pointer;
  }
  .btn-primary { background: #81a1c1; color: #0c0b0a; flex: 1; }
  .btn-secondary { background: #26231f; color: #eceff4; border: 1px solid #3d3833; }
  .status { margin-top: 14px; font-size: 13px; color: #b5afa6; min-height: 20px; line-height: 1.45; }
  .status.err { color: #e57373; }
  .status.ok { color: #a3be8c; }
  .notice {
    margin-bottom: 16px;
    padding: 10px 12px;
    border-radius: 8px;
    background: rgba(235, 203, 139, 0.12);
    border: 1px solid rgba(235, 203, 139, 0.35);
    color: #ebcb8b;
    font-size: 13px;
  }
  .hint { margin-top: 18px; font-size: 12px; color: #8c857b; line-height: 1.5; }
</style>
</head>
<body>
  <div class="card">
    <h1>Minefolio Windows Desktop</h1>
    <p class="sub">连接你的自托管 Minefolio 服务端（本地 Docker / WSL2 / 局域网 / HTTPS）。</p>
    )HTML" +
           notice_html + R"HTML(
    <label for="url">服务端地址 (Server URL)</label>
    <input id="url" type="url" value=")HTML" +
           escaped_url + R"HTML(" placeholder="http://127.0.0.1:8080" autocomplete="url" />
    <div class="presets">
      <button type="button" class="chip" onclick="setUrl('http://127.0.0.1:8080')">本机 / WSL2 / Docker (127.0.0.1:8080)</button>
      <button type="button" class="chip" onclick="setUrl('http://localhost:8080')">localhost:8080</button>
    </div>
    <div class="actions">
      <button id="connectBtn" type="button" class="btn btn-primary" onclick="testAndConnect()">测试并连接</button>
      <button type="button" class="btn btn-secondary" onclick="connectDirect()">直接连接</button>
    </div>
    <div id="status" class="status"></div>
    <div class="hint">提示：按 Ctrl+Shift+S 可随时切回此设置页；按 F5 刷新页面。</div>
  </div>
<script>
  const input = document.getElementById('url');
  const statusEl = document.getElementById('status');
  function setUrl(v) { input.value = v; input.focus(); }
  function normalizeInput() {
    let v = (input.value || '').trim().replace(/\/+$/, '');
    if (!/^https?:\/\//i.test(v)) {
      statusEl.className = 'status err';
      statusEl.textContent = '请输入以 http:// 或 https:// 开头的完整服务端地址。';
      return null;
    }
    return v;
  }
  const IPC_NONCE = ')HTML" +
           escaped_nonce + R"HTML(';
  function postSave(v) {
    if (window.chrome && window.chrome.webview) {
      const p = IPC_NONCE ? (IPC_NONCE + ':') : '';
      window.chrome.webview.postMessage(p + 'save_server:' + v);
    }
  }
  function connectDirect() {
    const v = normalizeInput();
    if (v) postSave(v);
  }
  async function testAndConnect() {
    const v = normalizeInput();
    if (!v) return;
    statusEl.className = 'status';
    statusEl.textContent = '正在探测 ' + v + '/healthz ...';
    const ctrl = new AbortController();
    const timer = setTimeout(() => ctrl.abort(), 4500);
    try {
      const resp = await fetch(v + '/healthz', { method: 'GET', signal: ctrl.signal });
      clearTimeout(timer);
      if (resp.ok) {
        statusEl.className = 'status ok';
        statusEl.textContent = '连接成功，正在进入 Minefolio ...';
        postSave(v);
        return;
      }
      statusEl.className = 'status err';
      statusEl.textContent = '服务端返回 HTTP ' + resp.status + '，若使用自定义反代请点击“直接连接”。';
    } catch (e) {
      clearTimeout(timer);
      statusEl.className = 'status err';
      statusEl.textContent = '探测失败（可能未启动、端口不可达或未放行 CORS）。如确认地址可访问，请点击“直接连接”。';
    }
  }
  input.addEventListener('keydown', (e) => {
    if (e.key === 'Enter') testAndConnect();
  });
</script>
</body>
</html>)HTML";
}

std::string
render_offline_html(const std::string& failed_url, const std::string& reason)
{
    return render_offline_html_with_nonce(failed_url, reason, {});
}

std::string
render_offline_html_with_nonce(const std::string& failed_url,
                               const std::string& reason,
                               const std::string& ipc_nonce)
{
    const std::string escaped_url = html_escape(failed_url);
    const std::string escaped_reason = html_escape(reason.empty() ? "Connection failed" : reason);
    const std::string escaped_nonce = html_escape(ipc_nonce);

    return R"HTML(<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Minefolio Desktop - Connection Error</title>
<style>
  body {
    margin: 0;
    min-height: 100vh;
    background: #0c0b0a;
    color: #eceff4;
    font-family: "Segoe UI", "Microsoft YaHei UI", system-ui, sans-serif;
    display: flex;
    align-items: center;
    justify-content: center;
    padding: 24px;
  }
  .card {
    width: 100%;
    max-width: 520px;
    background: #181614;
    border: 1px solid #302c28;
    border-radius: 14px;
    padding: 28px 30px;
  }
  h2 { margin: 0 0 12px; color: #ebcb8b; font-size: 20px; }
  p { margin: 8px 0; color: #d8d2c9; font-size: 14px; line-height: 1.5; word-break: break-word; }
  .actions { display: flex; gap: 10px; margin-top: 18px; }
  button {
    border: 0;
    border-radius: 9px;
    padding: 10px 16px;
    font-size: 14px;
    font-weight: 600;
    cursor: pointer;
  }
  .primary { background: #81a1c1; color: #0c0b0a; }
  .secondary { background: #26231f; color: #eceff4; border: 1px solid #3d3833; }
</style>
</head>
<body>
  <div class="card">
    <h2>无法连接到 Minefolio 服务端</h2>
    <p><strong>目标地址：</strong>)HTML" +
           escaped_url + R"HTML(</p>
    <p><strong>原因：</strong>)HTML" +
           escaped_reason + R"HTML(</p>
    <div class="actions">
      <button class="primary" onclick="sendMsg('retry')">重试连接</button>
      <button class="secondary" onclick="sendMsg('open_setup')">更换服务端地址</button>
    </div>
  </div>
<script>
  const IPC_NONCE = ')HTML" +
           escaped_nonce + R"HTML(';
  function sendMsg(msg) {
    if (window.chrome && window.chrome.webview) {
      const p = IPC_NONCE ? (IPC_NONCE + ':') : '';
      window.chrome.webview.postMessage(p + msg);
    }
  }
</script>
</body>
</html>)HTML";
}

} // namespace mf_win
