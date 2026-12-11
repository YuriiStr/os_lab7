#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#include "Journal.h"
#include "client.h"

struct Reply {
    enum Status { Ok, Error, Timeout, Disconnected };
    Status status = Disconnected;
    std::string text;
    double rttMs = 0;
};

// Одне TCP-з'єднання. Окремий потік читає сокет і розділяє RES та EVT,
// тому події приходять навіть тоді, коли користувач нічого не вводить.
class Connection {
public:
    Connection(std::string clientId, bool verbose);
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool open(unsigned short port);
    bool alive() const { return alive_; }
    const std::string& id() const { return id_; }
    Journal& journal() { return journal_; }

    // REQ;<request_id>;<client_id>;<tail>\n і очікування RES
    Reply request(const std::string& tail);
    // Довільний кадр без перевірок — лише для тесту Т4 (некоректні запити)
    Reply rawLine(const std::string& line);
    // Перед QUIT: закриття сокета сервером є очікуваним
    void expectClose() { closing_ = true; }
    void close();

private:
    bool fail(const char* what);
    bool sendAll(const std::string& data);
    Reply exchange(const std::string& frame, const std::string& expectedId,
        const std::string& what);
    void readLoop();
    void handle(const std::string& line);

    const std::string id_;
    const bool verbose_;
    Journal journal_;
    SOCKET socket_ = INVALID_SOCKET;
    std::thread reader_;
    std::atomic<bool> alive_{ false }, stop_{ false }, closing_{ false };

    std::mutex mutex_;
    std::condition_variable cv_;
    bool waiting_ = false, ready_ = false;
    std::string expected_;
    Reply response_;
    Clock::time_point receivedAt_;
    unsigned long long nextId_ = 1;
};