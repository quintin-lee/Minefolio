#include "config.h"
#include "setup_page.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

std::string
make_temp_ini_path()
{
#ifdef _WIN32
    return "test_win_config_tmp_" + std::to_string(_getpid()) + ".ini";
#else
    return "/tmp/test_win_config_tmp_" + std::to_string(getpid()) + ".ini";
#endif
}

void
test_normalize_server_url()
{
    std::string out, err;

    assert(mf_win::normalize_server_url("http://127.0.0.1:8080/", out, err));
    assert(out == "http://127.0.0.1:8080");

    assert(mf_win::normalize_server_url("  HTTPS://Finance.Example.com/app/// ", out, err));
    assert(out == "https://Finance.Example.com/app");

    assert(!mf_win::normalize_server_url("", out, err));
    assert(!mf_win::normalize_server_url("127.0.0.1:8080", out, err));
    assert(!mf_win::normalize_server_url("javascript:alert(1)", out, err));
    assert(!mf_win::normalize_server_url("file:///etc/passwd", out, err));
    assert(!mf_win::normalize_server_url("http://host with space:8080", out, err));
    assert(!mf_win::normalize_server_url("http:///missing-host", out, err));
}

void
test_origin_helpers()
{
    assert(mf_win::extract_origin("https://Example.COM:8443/dashboard?a=1") ==
           "https://example.com:8443");
    assert(mf_win::extract_origin("http://127.0.0.1:8080") == "http://127.0.0.1:8080");
    assert(mf_win::extract_origin("not-a-url").empty());

    assert(mf_win::is_same_origin("http://127.0.0.1:8080", "http://127.0.0.1:8080/reports"));
    assert(!mf_win::is_same_origin("http://127.0.0.1:8080", "http://127.0.0.1:9090/reports"));
    assert(!mf_win::is_same_origin("http://127.0.0.1:8080", "https://127.0.0.1:8080/"));
    assert(!mf_win::is_same_origin("http://127.0.0.1:8080", "https://github.com/"));
}

void
test_is_http_or_https_url()
{
    assert(mf_win::is_http_or_https_url("http://example.com"));
    assert(mf_win::is_http_or_https_url("https://app.local:8443/path?x=1"));
    assert(mf_win::is_http_or_https_url("HTTPS://EXAMPLE.COM"));

    assert(!mf_win::is_http_or_https_url(""));
    assert(!mf_win::is_http_or_https_url("file:///C:/Windows/win.ini"));
    assert(!mf_win::is_http_or_https_url("javascript:alert(1)"));
    assert(!mf_win::is_http_or_https_url("ms-msdt:/id"));
    assert(!mf_win::is_http_or_https_url("mailto:a@b.com"));
    assert(!mf_win::is_http_or_https_url("http:///nohost"));
    assert(!mf_win::is_http_or_https_url("https://bad host"));
    assert(!mf_win::is_http_or_https_url("https://example.com/\n"));
}

void
test_config_roundtrip()
{
    const std::string path = make_temp_ini_path();

    mf_win::DesktopConfig wcfg;
    wcfg.server_url = "https://minefolio.local:8443";
    wcfg.minimize_to_tray = true;
    wcfg.devtools = true;
    wcfg.window_width = 1440;
    wcfg.window_height = 900;
    assert(mf_win::save_config(path, wcfg));

    mf_win::DesktopConfig rcfg;
    assert(mf_win::load_config(path, rcfg));
    assert(rcfg.server_url == "https://minefolio.local:8443");
    assert(rcfg.minimize_to_tray == true);
    assert(rcfg.devtools == true);
    assert(rcfg.window_width == 1440);
    assert(rcfg.window_height == 900);

    // Clamping check
    wcfg.window_width = 100;
    wcfg.window_height = 99999;
    assert(mf_win::save_config(path, wcfg));
    assert(mf_win::load_config(path, rcfg));
    assert(rcfg.window_width == 800);
    assert(rcfg.window_height == 4320);

    std::remove(path.c_str());
}

void
test_parse_cli_args()
{
    mf_win::CliOptions opts;
    std::string        err;

    assert(mf_win::parse_cli_args(
        {"--url", "http://192.168.1.50:8080/", "--devtools", "--minimize-to-tray"}, opts, err));
    assert(opts.url == "http://192.168.1.50:8080");
    assert(opts.devtools_set && opts.devtools);
    assert(opts.tray_set && opts.minimize_to_tray);

    assert(mf_win::parse_cli_args({"--reset-server", "--version", "--help"}, opts, err));
    assert(opts.reset_server && opts.show_version && opts.show_help);

    assert(!mf_win::parse_cli_args({"--url"}, opts, err));
    assert(!mf_win::parse_cli_args({"--url", "ftp://bad"}, opts, err));
    assert(!mf_win::parse_cli_args({"--unknown"}, opts, err));
}

void
test_setup_and_offline_html()
{
    assert(mf_win::html_escape("<script>\"a&b'</script>") ==
           "&lt;script&gt;&quot;a&amp;b&#39;&lt;/script&gt;");

    std::string setup = mf_win::render_setup_html("http://127.0.0.1:8080", "Check <alert>");
    assert(setup.find("http://127.0.0.1:8080") != std::string::npos);
    assert(setup.find("Check &lt;alert&gt;") != std::string::npos);
    assert(setup.find("postMessage(p + 'save_server:' + v)") != std::string::npos);

    std::string setup_nonced = mf_win::render_setup_html_with_nonce(
        "http://127.0.0.1:8080", "", "deadbeef01234567");
    assert(setup_nonced.find("const IPC_NONCE = 'deadbeef01234567';") != std::string::npos);

    std::string offline =
        mf_win::render_offline_html("https://bad.local\"x", "ERR_CONNECTION_REFUSED");
    assert(offline.find("https://bad.local&quot;x") != std::string::npos);
    assert(offline.find("ERR_CONNECTION_REFUSED") != std::string::npos);
    assert(offline.find("sendMsg('retry')") != std::string::npos);
    assert(offline.find("sendMsg('open_setup')") != std::string::npos);
}

} // namespace

int
main()
{
    test_normalize_server_url();
    test_origin_helpers();
    test_is_http_or_https_url();
    test_config_roundtrip();
    test_parse_cli_args();
    test_setup_and_offline_html();
    std::printf("All desktop-win config/setup tests passed.\n");
    return 0;
}
