#include "client.h"

static std::mutex g_console;

void say(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_console);
    std::cout << text << std::endl;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> parts;
    size_t start = 0;
    for (;;) {
        size_t pos = s.find(sep, start);
        parts.push_back(s.substr(start, pos - start));
        if (pos == std::string::npos) return parts;
        start = pos + 1;
    }
}

void prompt(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_console);
    std::cout << text << std::flush;
}