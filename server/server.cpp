#include "server.hpp"

#include <ws2tcpip.h>
#include <psapi.h>

#include <iostream>

CServer::CServer(const ServerConfig& cfg) : cfg_(cfg)
{
    for (const char* n : {"S1", "S2", "S3"}) {
        res_[n] = Resource{};
    }
}

// Enter in server console -> log CPU time and Working Set (for T7)
static void console_thread()
{
    std::string line;
    while (std::getline(std::cin, line)) {
        FILETIME cr, ex, kt, ut;
        PROCESS_MEMORY_COUNTERS pmc{};
        if (!GetProcessTimes(GetCurrentProcess(), &cr, &ex, &kt, &ut) ||
            !GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
            CLog::write_srv("STATS", "FAIL " + win_error_text(GetLastError()));
            continue;
        }
        ULARGE_INTEGER k, u;
        k.LowPart = kt.dwLowDateTime;
        k.HighPart = kt.dwHighDateTime;
        u.LowPart = ut.dwLowDateTime;
        u.HighPart = ut.dwHighDateTime;
        unsigned long long cpu_ms = (k.QuadPart + u.QuadPart) / 10000;  // 100 ns units
        CLog::write_srv("STATS", "cpu_ms=" + std::to_string(cpu_ms) +
                                 " ws_kb=" + std::to_string(pmc.WorkingSetSize / 1024));
    }
}

static bool valid_id(const std::string& s)
{
    if (s.empty() || s.size() > 16) {
        return false;
    }
    for (char c : s) {
        if (!isalnum((unsigned char)c)) {
            return false;
        }
    }
    return true;
}

int CServer::run()
{
    if (int e = journal_.start(cfg_.journal_cmd)) {
        CLog::write_srv("START_JOURNAL", "FAIL " + win_error_text(e));
        return 1;
    }
    CLog::write_srv("START", "journal pid " + std::to_string(journal_.pid()));

    SOCKET listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_sock == INVALID_SOCKET) {
        CLog::write_srv("SOCKET", "FAIL " + win_error_text(WSAGetLastError()));
        journal_.stop();
        return 1;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)cfg_.port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (
        bind(listen_sock, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR
        || listen(listen_sock, SOMAXCONN) == SOCKET_ERROR
    ) {
        CLog::write_srv("LISTEN", "FAIL " + win_error_text(WSAGetLastError()));
        closesocket(listen_sock);
        journal_.stop();
        return 1;
    }
    listen_sock_ = listen_sock;
    CLog::write_srv("LISTEN", "127.0.0.1:" + std::to_string(cfg_.port));

    exp_th_ = std::thread(&CServer::expiry_thread_, this);
    std::thread(console_thread).detach();  // blocks in getline, not joined

    while (!stop_) {
        SOCKET cs = accept(listen_sock, nullptr, nullptr);
        if (cs == INVALID_SOCKET) {
            if (stop_) {
                break;
            }
            CLog::write_srv("ACCEPT", "FAIL " + win_error_text(WSAGetLastError()));
            continue;
        }
        auto c = std::make_shared<CClientConn>(cs);
        if (active_ >= MAX_CLIENTS) {
            c->send_line("RES;0;ERR;BUSY");
            CLog::write_srv("CONNECT", "ERR BUSY (too many clients)");
            continue;
        }
        active_++;
        workers_.emplace_back(c, std::thread(&CServer::client_thread_, this, c));
    }

    // shutdown
    CLog::write_srv("STOP", "stopping");
    
    for (auto& w : workers_) {
        w.first->shutdown_both();
    }
    for (auto& w : workers_) {
        w.second.join();
    }
    workers_.clear();
    
    {
        std::lock_guard<std::mutex> lk(st_mx_);
        exp_stop_ = true;
        exp_cv_.notify_all();
    }
    exp_th_.join();
    journal_.stop();
    CLog::write_srv("STOP", "done");
    return 0;
}

void CServer::request_stop()
{
    stop_ = true;
    SOCKET ls = listen_sock_.exchange(INVALID_SOCKET);
    if (ls != INVALID_SOCKET) {
        closesocket(ls);  // unblocks accept()
    }
}

void CServer::client_thread_(std::shared_ptr<CClientConn> c)
{
    CLog::write_srv("CONNECT", "OK");
    for (;;) {
        std::string line;
        auto r = c->read_line(line);
        if (r == CClientConn::READ_CLOSED) {
            CLog::write("server", c->id, "-", "DISCONNECT", stop_ ? "server stop" : "EOF or error");
            break;
        }
        if (r == CClientConn::READ_TOO_LONG) {
            c->send_line("RES;0;ERR;BAD_REQUEST");
            CLog::write("server", c->id, "-", "READ", "ERR BAD_REQUEST frame too long, disconnect");
            break;
        }
        if (line.empty()) {
            continue;
        }
        bool quit = false;
        std::string resp = handle_(c, line, quit);
        if (!c->send_line(resp)) {
            CLog::write("server", c->id, "-", "SEND", "FAIL " + win_error_text(WSAGetLastError()));
            break;
        }
        if (quit) {
            break;
        }
    }
    if (!c->id.empty()) {
        std::lock_guard<std::mutex> lk(cl_mx_);
        by_id_.erase(c->id);
    }
    c->shutdown_both();
    active_--;
}

std::string CServer::handle_(const std::shared_ptr<CClientConn>& cp, const std::string& line, bool& quit)
{
    CClientConn& c = *cp;
    auto f = split(line, ';');
    unsigned long long rid = 0;
    if (f.size() < 4 || f[0] != "REQ" || !parse_uint(f[1], rid) || rid == 0) {
        CLog::write("server", c.id, "-", line, "ERR BAD_REQUEST");
        return "RES;0;ERR;BAD_REQUEST";
    }
    const std::string& who = f[2];
    const std::string& op = f[3];
    std::vector<std::string> a(f.begin() + 4, f.end());

    std::string body, note;
    if (op == "HELLO") {
        body = a.empty() ? op_hello_(cp, who, note) : "ERR;BAD_REQUEST";
    } else if (op == "QUIT") {
        body = "OK;QUIT";
        quit = true;
    } else if (c.id.empty()) {
        body = "ERR;BAD_STATE";
        note = "HELLO first";
    } else if (who != c.id) {
        body = "ERR;BAD_REQUEST";
        note = "client_id mismatch";
    } else if (op == "PROBE") {
        body = a.size() == 1 && !a[0].empty() ? op_probe_(a[0], note) : "ERR;BAD_REQUEST";
    } else if (op == "RESERVE") {
        body = a.size() == 2 ? op_reserve_(who, a[0], a[1], note) : "ERR;BAD_REQUEST";
    } else if (op == "CANCEL") {
        body = a.size() == 1 ? op_cancel_(who, a[0], note) : "ERR;BAD_REQUEST";
    } else if (op == "STATUS") {
        body = a.size() == 1 ? op_status_(a[0]) : "ERR;BAD_REQUEST";
    } else if (op == "LIST") {
        body = a.empty() ? op_list_() : "ERR;BAD_REQUEST";
    } else {
        body = "ERR;UNKNOWN_OP";
    }

    std::string op_txt = op;
    for (auto& x : a) {
        op_txt += " " + x;
    }
    CLog::write("server", c.id.empty() ? who : c.id, std::to_string(rid), op_txt,
                note.empty() ? body : body + " (" + note + ")");
    return "RES;" + std::to_string(rid) + ";" + body;
}

std::string CServer::op_hello_(const std::shared_ptr<CClientConn>& cp, const std::string& id, std::string& note)
{
    CClientConn& c = *cp;
    if (!c.id.empty()) {
        note = "already HELLO as " + c.id;
        return "ERR;BAD_STATE";
    }
    if (!valid_id(id)) {
        return "ERR;BAD_REQUEST";
    }
    
    {
        std::lock_guard<std::mutex> lk(cl_mx_);
        if (by_id_.count(id)) {
            return "ERR;DUPLICATE";
        }
        by_id_[id] = cp;
    }

    c.id = id;
    note = "server pid " + std::to_string(GetCurrentProcessId()) + ", journal pid " + std::to_string(journal_.pid());
    return "OK;HELLO";
}

std::string CServer::op_probe_(const std::string& token, std::string& note)
{
    auto r = journal_.probe(token);
    if (r.st == CJournalConn::J_ACK) {
        return "OK;" + token;
    }
    note = r.info;
    return "ERR;HELPER_ERROR";
}

std::string CServer::op_reserve_(const std::string& who, const std::string& res, const std::string& ttl_s,
                                 std::string& note)
{
    unsigned long long ttl = 0;
    if (!parse_uint(ttl_s, ttl) || ttl < 3000 || ttl > 30000) {
        note = "ttl must be 3000..30000";
        return "ERR;BAD_REQUEST";
    }

    std::lock_guard<std::mutex> lk(st_mx_);
    
    auto it = res_.find(res);
    if (it == res_.end()) {
        return "ERR;NOT_FOUND";
    }
    Resource& r = it->second;
    if (r.reserved) {
        note = "held by " + r.owner;
        return "ERR;CONFLICT";
    }

    auto jr = journal_.record("RESERVE", res, who, ttl);
    if (jr.st != CJournalConn::J_ACK) {
        note = "journal: " + jr.info;
        return "ERR;HELPER_ERROR";
    }

    r.reserved = true;
    r.owner = who;
    r.deadline = Clock::now() + std::chrono::milliseconds(ttl);
    exp_cv_.notify_all();

    return "OK;RESERVED;" + res + ";" + std::to_string(ttl);
}

std::string CServer::op_cancel_(const std::string& who, const std::string& res, std::string& note)
{
    std::lock_guard<std::mutex> lk(st_mx_);

    auto it = res_.find(res);
    if (it == res_.end()) {
        return "ERR;NOT_FOUND";
    }
    Resource& r = it->second;
    if (!r.reserved || r.owner != who) {
        note = r.reserved ? "owner is " + r.owner : "not reserved";
        return "ERR;CONFLICT";
    }

    auto jr = journal_.record("CANCEL", res, who, 0);
    if (jr.st != CJournalConn::J_ACK) {
        note = "journal: " + jr.info;
        return "ERR;HELPER_ERROR";
    }

    r = Resource{};
    return "OK;FREE;" + res;
}

std::string CServer::describe_(const std::string& name, const Resource& r, char sep)
{
    std::string s(1, sep);
    if (!r.reserved) {
        return name + s + "FREE" + s + "-" + s + "0";
    }
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(r.deadline - Clock::now()).count();
    if (left < 0) {
        left = 0;
    }
    return name + s + "RESERVED" + s + r.owner + s + std::to_string(left);
}

std::string CServer::op_status_(const std::string& res)
{
    std::lock_guard<std::mutex> lk(st_mx_);
    auto it = res_.find(res);
    if (it == res_.end()) {
        return "ERR;NOT_FOUND";
    }
    return "OK;" + describe_(it->first, it->second, ';');
}

std::string CServer::op_list_()
{
    std::lock_guard<std::mutex> lk(st_mx_);
    std::string out;
    for (auto& kv : res_) {
        if (!out.empty()) {
            out += ",";
        }
        out += describe_(kv.first, kv.second, ':');
    }
    return "OK;" + out;
}

void CServer::broadcast_(const std::string& line)
{
    std::vector<std::pair<std::string, std::shared_ptr<CClientConn>>> cs;
    {
        std::lock_guard<std::mutex> lk(cl_mx_);
        for (auto& kv : by_id_) {
            cs.push_back(kv);
        }
    }
    for (auto& c : cs) {
        if (!c.second->send_line(line)) {
            // client thread will see the closed socket and clean up
            CLog::write("server", c.first, "-", "SEND " + line, "FAIL " + win_error_text(WSAGetLastError()));
            c.second->shutdown_both();
        }
    }
}

void CServer::expiry_thread_()
{
    std::unique_lock<std::mutex> lk(st_mx_);
    while (!exp_stop_) {
        auto now = Clock::now();
        auto next = Clock::time_point::max();
        std::vector<std::pair<std::string, std::string>> fired;

        for (auto& kv : res_) {
            Resource& r = kv.second;
            if (!r.reserved || r.stuck) {
                continue;
            }
            if (r.deadline > now) {
                if (r.deadline < next) {
                    next = r.deadline;
                }
                continue;
            }
            auto jr = journal_.record("EXPIRE", kv.first, r.owner, 0);
            if (jr.st == CJournalConn::J_ACK) {
                CLog::write("server", r.owner, "EXPIRED", "EXPIRE " + kv.first, "OK");
                fired.push_back({kv.first, r.owner});
                r = Resource{};
            } else {
                // not journaled -> keep state, no retry
                r.stuck = true;
                CLog::write("server", r.owner, "EXPIRED", "EXPIRE " + kv.first,
                            "ERR HELPER_ERROR (journal: " + jr.info + "), resource stays RESERVED");
            }
        }

        if (!fired.empty()) {
            lk.unlock();
            for (auto& f : fired) {
                broadcast_("EVT;EXPIRED;" + f.first + ";" + f.second);
            }
            lk.lock();
            continue;
        }
        if (next == Clock::time_point::max()) {
            exp_cv_.wait(lk);
        } else {
            exp_cv_.wait_until(lk, next);
        }
    }
}
