#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>

// Окремий лог для кожного клієнта: log_client_<ID>.csv
// Формат: час;PID;роль;client_id;request_id;операція;результат
class Journal {
public:
    void open(const std::string& clientId);
    void write(const std::string& client, const std::string& reqId,
        const std::string& op, const std::string& result);

private:
    static std::string sanitize(const std::string& s);

    std::ofstream out_;
    std::mutex mutex_;
};