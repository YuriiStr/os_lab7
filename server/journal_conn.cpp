#include "journal_conn.hpp"

#include <chrono>

int CJournalConn::start(const std::wstring& cmdline)
{
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE child_in = nullptr, parent_out = nullptr;
    HANDLE parent_in = nullptr, child_out = nullptr;

    if (!CreatePipe(&child_in, &parent_out, &sa, 0)) {
        return GetLastError();
    }
    if (!CreatePipe(&parent_in, &child_out, &sa, 0)) {
        int e = GetLastError();
        CloseHandle(child_in);
        CloseHandle(parent_out);
        return e;
    }
    if (!SetHandleInformation(parent_in, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(parent_out, HANDLE_FLAG_INHERIT, 0)) {
        int e = GetLastError();
        CloseHandle(child_in);
        CloseHandle(parent_out);
        CloseHandle(parent_in);
        CloseHandle(child_out);
        return e;
    }

    // child's stderr -> our stderr (needs an inheritable copy)
    HANDLE err = nullptr;
    HANDLE my_err = GetStdHandle(STD_ERROR_HANDLE);
    if (my_err && my_err != INVALID_HANDLE_VALUE) {
        DuplicateHandle(GetCurrentProcess(), my_err, GetCurrentProcess(), &err, 0, TRUE, DUPLICATE_SAME_ACCESS);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = child_in;
    si.hStdOutput = child_out;
    si.hStdError = err;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdline;  // CreateProcessW may modify the buffer
    // new process group: Ctrl+C in console goes only to server, journal gets END
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NEW_PROCESS_GROUP,
                             nullptr, nullptr, &si, &pi);
    int e = ok ? 0 : GetLastError();

    CloseHandle(child_in);
    CloseHandle(child_out);
    if (err) {
        CloseHandle(err);
    }
    if (!ok) {
        CloseHandle(parent_in);
        CloseHandle(parent_out);
        return e;
    }
    CloseHandle(pi.hThread);

    proc_ = pi.hProcess;
    pid_ = pi.dwProcessId;
    wr_ = parent_out;
    rd_ = parent_in;
    reader_th_ = std::thread(&CJournalConn::reader_, this);
    return 0;
}

void CJournalConn::reader_()
{
    char buf[512];
    std::string acc;
    std::string why = "EOF";
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(rd_, buf, sizeof(buf), &got, nullptr)) {
            DWORD e = GetLastError();
            if (e != ERROR_BROKEN_PIPE) {
                why = win_error_text(e);
            }
            break;
        }
        if (got == 0) {
            break;
        }
        acc.append(buf, got);
        size_t p;
        while ((p = acc.find('\n')) != std::string::npos) {
            std::string line = acc.substr(0, p);
            acc.erase(0, p + 1);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            std::lock_guard<std::mutex> lk(q_mx_);
            q_.push_back(line);
            q_cv_.notify_all();
        }
        if (acc.size() > 4096) {
            why = "reply line too long";
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lk(q_mx_);
        dead_ = true;
        q_cv_.notify_all();
    }
    CLog::write("journal_conn", "-", "pid " + std::to_string(pid_), "READ", "journal channel closed: " + why);
}

bool CJournalConn::write_line_(const std::string& line)
{
    const char* p = line.data();
    size_t left = line.size();
    while (left > 0) {
        DWORD sent = 0;
        if (!WriteFile(wr_, p, (DWORD)left, &sent, nullptr)) {
            return false;
        }
        p += sent;
        left -= sent;
    }
    return true;
}


CJournalConn::Reply CJournalConn::call_(const std::string& kind, const std::string& rest)
{
    std::lock_guard<std::mutex> cl(call_mx_);
    {
        std::lock_guard<std::mutex> lk(q_mx_);
        if (!proc_ || dead_) {
            return {J_FAIL, "journal down"};
        }
    }

    std::string seq = std::to_string(++seq_);
    if (!write_line_(kind + ";" + seq + ";" + rest + "\n")) {
        std::string why = "write failed: " + win_error_text(GetLastError());
        std::lock_guard<std::mutex> lk(q_mx_);
        dead_ = true;
        return {J_FAIL, why};
    }

    std::unique_lock<std::mutex> lk(q_mx_);
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(TIMEOUT_MS);
    for (;;) {
        while (!q_.empty()) {
            std::string line = q_.front();
            q_.pop_front();
            auto f = split(line, ';');
            if (f.size() >= 2 && f[1] == seq) {
                std::string info = f.size() >= 3 ? f[2] : "";
                if (f[0] == "ACK") {
                    return {J_ACK, info};
                }
                if (f[0] == "NAK") {
                    return {J_NAK, info.empty() ? "NAK" : info};
                }
            }
            CLog::write("journal_conn", "-", seq, "READ", "unexpected reply ignored: " + line);
        }
        if (dead_) {
            return {J_FAIL, "journal closed"};
        }
        if (q_cv_.wait_until(lk, until) == std::cv_status::timeout && q_.empty()) {
            // result unknown -> stop all dependent changes
            dead_ = true;
            return {J_FAIL, "timeout"};
        }
    }
}

CJournalConn::Reply CJournalConn::record(const std::string& op, const std::string& res,
                                     const std::string& owner, long long ttl_ms)
{
    return call_("J", op + ";" + res + ";" + owner + ";" + std::to_string(ttl_ms));
}

CJournalConn::Reply CJournalConn::probe(const std::string& token)
{
    Reply r = call_("PROBE", token);
    if (r.st == J_ACK && r.info != token) {
        return {J_FAIL, "token mismatch: " + r.info};
    }
    return r;
}

void CJournalConn::stop()
{
    if (!proc_) {
        return;
    }
    bool was_dead;
    {
        std::lock_guard<std::mutex> lk(q_mx_);
        was_dead = dead_;
    }
    if (!was_dead) {
        write_line_("END\n");
    }
    CloseHandle(wr_);
    wr_ = nullptr;

    if (WaitForSingleObject(proc_, 3000) != WAIT_OBJECT_0) {
        CLog::write("journal_conn", "-", "pid " + std::to_string(pid_), "STOP", "no exit after END, terminating");
        TerminateProcess(proc_, 1);
        WaitForSingleObject(proc_, 2000);
    }
    DWORD code = 0;
    GetExitCodeProcess(proc_, &code);
    CLog::write("journal_conn", "-", "pid " + std::to_string(pid_), "STOP", "exit code " + std::to_string(code));

    if (reader_th_.joinable()) {
        reader_th_.join();
    }
    CloseHandle(rd_);
    CloseHandle(proc_);
    rd_ = nullptr;
    proc_ = nullptr;
}
