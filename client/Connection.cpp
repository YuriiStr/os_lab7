#include "Connection.h"
#include "client.h"

Connection::Connection(std::string clientId, bool verbose) : id_(std::move(clientId)), verbose_(verbose) {
    journal_.open(id_);
}
Connection::~Connection() { close(); }
bool Connection::open(unsigned short port) {
    socket_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_ == INVALID_SOCKET) return fail("socket");

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(socket_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR)
        return fail("connect");

    DWORD sendTimeout = 10000;
    setsockopt(socket_, SOL_SOCKET, SO_SNDTIMEO,
        reinterpret_cast<const char*>(&sendTimeout), sizeof(sendTimeout));

    alive_ = true;
    reader_ = std::thread(&Connection::readLoop, this);
    return true;
}

Reply Connection::request(const std::string& tail) {
    const unsigned long long number = nextId_++;
    const std::string frame =
        "REQ;" + std::to_string(number) + ";" + id_ + ";" + tail + "\n";
    if (frame.size() > MAX_REQUEST) {
        Reply r;
        r.status = Reply::Error;
        r.text = "request exceeds 512 bytes, not sent";
        return r;
    }
    return exchange(frame, std::to_string(number), tail);
}

Reply Connection::rawLine(const std::string& line) {
    return exchange(line + "\n", "-", line);
}

void Connection::close() {
    closing_ = true;
    stop_ = true;
    if (reader_.joinable()) reader_.join();
    if (socket_ != INVALID_SOCKET) {
        shutdown(socket_, SD_BOTH);
        closesocket(socket_);
        socket_ = INVALID_SOCKET;
    }
    alive_ = false;
}





bool Connection::fail(const char* what) {
    say("[" + id_ + "] " + what + " failed, WSA error: " + std::to_string(WSAGetLastError()));
    if (socket_ != INVALID_SOCKET) closesocket(socket_);
    socket_ = INVALID_SOCKET;
    return false;
}

bool Connection::sendAll(const std::string& data) {
    const char* p = data.data();
    int left = static_cast<int>(data.size());
    while (left > 0) {
        int n = send(socket_, p, left, 0);
        if (n == SOCKET_ERROR || n == 0) return false;
        p += n;
        left -= n;
    }
    return true;
}

// expectedId "-" — приймається будь-яка наступна RES (для rawLine)
Reply Connection::exchange(const std::string& frame, const std::string& expectedId,
    const std::string& what) {
    Reply reply;
    if (!alive_) return reply;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        waiting_ = true;
        ready_ = false;
        expected_ = (expectedId == "-") ? "" : expectedId;
    }

    const Clock::time_point sent = Clock::now();
    if (!sendAll(frame)) {
        alive_ = false;
        journal_.write(id_, expectedId, what, "SEND_FAILED");
        return reply;
    }
    // Фіксуємо факт відправки запиту
    journal_.write(id_, expectedId, what, "SENT");

    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, REPLY_TIMEOUT, [this] { return ready_ || !alive_; });
    waiting_ = false;

    if (ready_) {
        reply = response_;
        reply.rttMs = std::chrono::duration<double, std::milli>(receivedAt_ - sent).count();
    }
    else if (alive_) {
        reply.status = Reply::Timeout;
        alive_ = false;
        closing_ = true;
        stop_ = true;
    }
    lock.unlock();

    // Фіксуємо отриману відповідь (OK/ERR або збій)
    const std::string outcome =
        reply.status == Reply::Ok ? "OK/" + reply.text :
        reply.status == Reply::Error ? "ERR/" + reply.text :
        reply.status == Reply::Timeout ? "TIMEOUT" : "DISCONNECTED";
    journal_.write(id_, expectedId, what, outcome);
    return reply;
}

void Connection::readLoop() {
    std::string buffer;
    char chunk[1024];
    std::string reason;

    while (!stop_) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(socket_, &set);
        timeval tick{ 0, 200000 };           // 200 мс, щоб помітити stop_
        int ready = select(0, &set, nullptr, nullptr, &tick);
        if (ready == 0) continue;          // простій — не помилка
        if (ready == SOCKET_ERROR) { reason = "select error"; break; }

        int n = recv(socket_, chunk, sizeof(chunk), 0);
        if (n == 0) { reason = "server closed connection"; break; }
        if (n == SOCKET_ERROR) {
            reason = "recv error, code " + std::to_string(WSAGetLastError());
            break;
        }

        // recv не зберігає меж повідомлень: накопичуємо до LF
        buffer.append(chunk, n);
        size_t lf;
        bool tooLong = false;
        while ((lf = buffer.find('\n')) != std::string::npos) {
            if (lf + 1 > MAX_REPLY) { tooLong = true; break; }
            std::string line = buffer.substr(0, lf);
            buffer.erase(0, lf + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            handle(line);
        }
        if (tooLong || buffer.size() >= MAX_REPLY) {
            reason = "frame from server exceeds 4096 bytes";
            break;
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        alive_ = false;
    }
    cv_.notify_all();
    if (!reason.empty() && !closing_) {
        journal_.write(id_, "-", "CONNECTION", reason);
        say("\n[" + id_ + "] CONNECTION LOST: " + reason +
            (verbose_ ? ". Press Enter to exit." : ""));
    }
}

void Connection::handle(const std::string& line) {
    const std::vector<std::string> f = split(line, ';');

    if (f[0] == "EVT" && f.size() >= 2) {
        // Для EVT у request_id пишемо тип події (напр. EXPIRED),
        // а в результат — ресурс і власника через слеш (S1/A)
        std::string evtResult;
        for (size_t i = 2; i < f.size(); ++i) {
            if (!evtResult.empty()) evtResult += "/";
            evtResult += f[i];
        }
        if (evtResult.empty()) evtResult = "-";

        journal_.write(id_, f[1], "EVT", evtResult);

        if (verbose_) {
            if (f[1] == "EXPIRED" && f.size() == 4)
                say("\n>>> " + line + "   (reservation of " + f[2] +
                    " by " + f[3] + " expired, resource is now FREE)");
            else
                say("\n>>> " + line);
        }
        return;
    }

    if (f[0] == "RES" && f.size() >= 3 && (f[2] == "OK" || f[2] == "ERR")) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (waiting_ && !ready_ && (expected_.empty() || f[1] == expected_)) {
            receivedAt_ = Clock::now();
            response_.status = f[2] == "OK" ? Reply::Ok : Reply::Error;
            const size_t skip = f[0].size() + f[1].size() + f[2].size() + 3;
            response_.text = line.size() > skip ? line.substr(skip) : "";
            ready_ = true;
            cv_.notify_all();
            return;
        }
    }
    say("[" + id_ + "] unexpected frame: " + line);
    journal_.write(id_, "-", "UNEXPECTED", line);
}
