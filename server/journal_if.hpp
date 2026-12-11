#ifndef JOURNAL_IF_HPP
#define JOURNAL_IF_HPP

#include "util.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

// Talks to JournalService over two anonymous pipes (child's stdin/stdout).
// One request at a time; replies are read by a separate reader thread.
class CJournalIF {
public:
    enum Status { J_ACK, J_NAK, J_FAIL };
    struct Reply {
        Status st;
        std::string info;  // token for PROBE, reason for NAK/Fail
    };

    static const int TIMEOUT_MS = 5000;

    CJournalIF() = default;
    ~CJournalIF()
    {
        stop();
    }
    CJournalIF(const CJournalIF&) = delete;
    CJournalIF& operator=(const CJournalIF&) = delete;

    // Returns 0 or win32 error code.
    int start(const std::wstring& cmdline);
    void stop();

    DWORD pid() const
    {
        return pid_;
    }

    Reply record(const std::string& op, const std::string& res, const std::string& owner, long long ttl_ms);
    Reply probe(const std::string& token);

private:
    Reply call_(const std::string& kind, const std::string& rest);
    void reader_();
    bool write_line_(const std::string& line);

    HANDLE proc_ = nullptr;
    HANDLE wr_ = nullptr;
    HANDLE rd_ = nullptr;
    DWORD pid_ = 0;
    std::thread reader_th_;

    std::mutex call_mx_;
    unsigned long long seq_ = 0;

    std::mutex q_mx_;
    std::condition_variable q_cv_;
    std::deque<std::string> q_;
    bool dead_ = false;
};

#endif // JOURNAL_IF_HPP
