#include "util.hpp"

#include <cstdio>
#include <mutex>

bool to_wide(const std::string& s, std::wstring& out) {
    out.clear();
    if (s.empty()) return true;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return false;
    out.resize(n);
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), &out[0], n) == n;
}

std::string to_utf8(const wchar_t* w, int len) {
    if (!w) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, &s[0], n, nullptr, nullptr);
    if (len == -1) s.pop_back();  // drop terminating zero
    return s;
}

std::string win_error_text(int code) {
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, (DWORD)code, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), (LPWSTR)&msg, 0, nullptr);
    if (!msg)
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, (DWORD)code, 0, (LPWSTR)&msg, 0, nullptr);
    std::string text = msg ? to_utf8(msg) : "";
    if (msg) LocalFree(msg);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == '.')) text.pop_back();
    return "error " + std::to_string(code) + ": " + text;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        size_t p = s.find(sep, start);
        if (p == std::string::npos) {
            out.push_back(s.substr(start));
            return out;
        }
        out.push_back(s.substr(start, p - start));
        start = p + 1;
    }
}

bool parse_int(const std::string& s, long long& out) {
    if (s.empty() || s.size() > 18) return false;
    long long v = 0;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '-') { neg = true; i = 1; }
    if (i == s.size()) return false;
    for (; i < s.size(); i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    out = neg ? -v : v;
    return true;
}

std::string now_str() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char buf[64];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d",
             t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    return buf;
}

static std::mutex g_log_mx;
static FILE* g_log_f = nullptr;

static std::string clean(std::string s) {
    for (char& c : s)
        if (c == ';' || c == '\n' || c == '\r') c = ' ';
    return s.empty() ? "-" : s;
}

bool CLog::open(const std::string& path) {
    std::lock_guard<std::mutex> lk(g_log_mx);
    g_log_f = fopen(path.c_str(), "a");
    if (!g_log_f) return false;
    fseek(g_log_f, 0, SEEK_END);
    if (ftell(g_log_f) == 0) fprintf(g_log_f, "time;pid;role;client_id;ref;op;result\n");
    fflush(g_log_f);
    return true;
}

void CLog::close() {
    std::lock_guard<std::mutex> lk(g_log_mx);
    if (g_log_f) fclose(g_log_f);
    g_log_f = nullptr;
}

void CLog::write(const std::string& role, const std::string& client,
                 const std::string& ref, const std::string& op, const std::string& result) {
    std::string line = now_str() + ";" + std::to_string(GetCurrentProcessId()) + ";" + clean(role) + ";" +
                       clean(client) + ";" + clean(ref) + ";" + clean(op) + ";" + clean(result) + "\n";
    std::lock_guard<std::mutex> lk(g_log_mx);
    fputs(line.c_str(), stdout);
    fflush(stdout);
    if (g_log_f) {
        fputs(line.c_str(), g_log_f);
        fflush(g_log_f);
    }
}
