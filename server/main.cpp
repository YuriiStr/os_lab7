#include "server.hpp"
#include "util.hpp"

#include <cstdio>
#include <string>
#include <vector>

static CServer* g_server = nullptr;

static BOOL WINAPI on_ctrl(DWORD type)
{
    if (g_server && (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT)) {
        g_server->request_stop();
        return TRUE;
    }
    return FALSE;
}

static void usage()
{
    printf("usage: server [--port N] [--journal \"command line\"] [--log path]\n"
           "  defaults: --port 50707 --journal journal.exe --log server_log.csv\n");
}

static int app_main(const std::vector<std::string>& a)
{
    ServerConfig cfg;
    for (size_t i = 1; i < a.size(); i++) {
        bool has_val = i + 1 < a.size();
        if (a[i] == "--port" && has_val) {
            unsigned long long p = 0;
            if (!parse_uint(a[++i], p) || p == 0 || p > 65535) {
                printf("bad port\n");
                return 2;
            }
            cfg.port = (int)p;
        } else if (a[i] == "--journal" && has_val) {
            if (!to_wide(a[++i], cfg.journal_cmd)) {
                return 2;
            }
        } else if (a[i] == "--log" && has_val) {
            cfg.log_path = a[++i];
        } else {
            usage();
            return 2;
        }
    }

    if (!CLog::open(cfg.log_path)) {
        printf("warning: can't open log %s\n", cfg.log_path.c_str());
    }

    WSADATA wsa;
    int e = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (e) {
        CLog::write_srv("WSAStartup", "FAIL " + win_error_text(e));
        return 1;
    }

    CServer srv(cfg);
    g_server = &srv;
    SetConsoleCtrlHandler(on_ctrl, TRUE);
    int rc = srv.run();
    g_server = nullptr;

    WSACleanup();
    CLog::close();
    return rc;
}

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> a;
    for (int i = 0; i < argc; i++) {
        a.push_back(to_utf8(argv[i]));
    }
    return app_main(a);
}
