#ifndef SERVER_HPP_
#define SERVER_HPP_

#include "client_conn.hpp"
#include "journal_conn.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ServerConfig {
    int port = 50707;
    std::wstring journal_cmd = L"journal.exe";
    std::string log_path = "server_log.csv";
};

class CServer {
public:
    using Clock = std::chrono::steady_clock;

    static const int MAX_CLIENTS = 16;

    explicit CServer(const ServerConfig& cfg);
    int run();           // blocks until request_stop()
    void request_stop(); // safe to call from another thread

private:
    struct Resource {
        bool reserved{false};
        std::string owner;
        Clock::time_point deadline;
        bool stuck{false};  // EXPIRE was not journaled
    };

    void client_thread_(std::shared_ptr<CClientConn> c);
    void expiry_thread_();
    std::string handle_(const std::shared_ptr<CClientConn>& cp, const std::string& line, bool& quit);

    std::string op_hello_(const std::shared_ptr<CClientConn>& cp, const std::string& id, std::string& note);
    std::string op_probe_(const std::string& token, std::string& note);
    std::string op_reserve_(const std::string& who, const std::string& res, const std::string& ttl, std::string& note);
    std::string op_cancel_(const std::string& who, const std::string& res, std::string& note);
    std::string op_status_(const std::string& res);
    std::string op_list_();

    std::string describe_(const std::string& name, const Resource& r, char sep);
    void broadcast_(const std::string& line);

    ServerConfig cfg_;
    std::atomic<bool> stop_{false};
    std::atomic<SOCKET> listen_sock_{INVALID_SOCKET};
    std::atomic<int> active_{0};

    CJournalConn journal_;

    // resource state; check + journal + commit happen under this one lock
    std::mutex st_mx_;
    std::condition_variable exp_cv_;
    std::map<std::string, Resource> res_;
    bool exp_stop_ = false;
    std::thread exp_th_;

    // client connection
    std::mutex cl_mx_;
    std::map<std::string, std::shared_ptr<CClientConn>> by_id_;
    std::vector<std::pair<std::shared_ptr<CClientConn>, std::thread>> workers_;
};

#endif // SERVER_HPP_
