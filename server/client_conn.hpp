#ifndef CLIENT_CONN_HPP_
#define CLIENT_CONN_HPP_

#include "util.hpp"

#include <mutex>
#include <string>

// One TCP client connection: LF framing on read, serialized writes.
class CClientConn {
public:
    static const size_t MAX_REQ = 512;  // including LF

    enum ReadRes { READ_LINE, READ_CLOSED, READ_TOO_LONG };

    explicit CClientConn(SOCKET s) : s_(s)
    {}
    
    ~CClientConn()
    {
        closesocket(s_);
    }

    CClientConn(const CClientConn&) = delete;
    CClientConn& operator=(const CClientConn&) = delete;

    ReadRes read_line(std::string& out);
    bool send_line(const std::string& line);

    void shutdown_both()
    {
        shutdown(s_, SD_BOTH);
    }

    // touched only by the connection's own thread
    std::string id;

private:
    SOCKET s_;
    std::string buf_;
    std::mutex wmx_;
};

#endif // CLIENT_CONN_HPP_
