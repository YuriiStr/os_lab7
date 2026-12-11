#ifndef UTIL_HPP
#define UTIL_HPP

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>

#include <string>
#include <vector>

bool to_wide(const std::string& s, std::wstring& out);
std::string to_utf8(const wchar_t* w);
std::string win_error_text(int code);

std::vector<std::string> split(const std::string& s, char sep);
bool parse_uint(const std::string& s, unsigned long long& out);
std::string now_str();

// General operation log: time;pid;role;client_id;ref;op;result
class CLog {
public:
    static bool open(const std::string& path);
    static void close();
    static void write(const std::string& role, const std::string& client,
                      const std::string& ref, const std::string& op, const std::string& result);
    // server-level event, no client/ref
    static void write_srv(const std::string& op, const std::string& result)
    {
        write("server", "-", "-", op, result);
    }
};

#endif // UTIL_HPP
