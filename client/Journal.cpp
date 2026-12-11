#include "Journal.h"
#include "client.h"

void Journal::open(const std::string& clientId) {
    const std::string path = "log_client_" + clientId + ".csv";
    std::ifstream probe(path);
    bool isNew = !probe.good() || probe.peek() == EOF;
    probe.close();
    out_.open(path, std::ios::app);
    if (!out_) {
        say("[WARN] Failed to open log file: " + path);
    }
    else if (isNew) {
        out_ << "час;PID;роль;client_id;request_id;операція;результат\n";
    }
}

void Journal::write(const std::string& client, const std::string& reqId,
    const std::string& op, const std::string& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!out_) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char time[32];
    std::snprintf(time, sizeof(time), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
        t.wMilliseconds);
    out_ << time << ';' << GetCurrentProcessId() << ";CLIENT;" << client << ';'
        << reqId << ';' << sanitize(op) << ';' << sanitize(result) << std::endl;
}

std::string Journal::sanitize(const std::string& s) {
    std::string clean;
    clean.reserve(s.size());
    for (char c : s) {
        if (c == ';') clean += ',';
        else if (c != '\r' && c != '\n') clean += c;
    }
    return clean;
}