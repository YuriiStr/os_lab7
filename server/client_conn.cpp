#include "client_conn.hpp"

CClientConn::ReadRes CClientConn::read_line(std::string& out)
{
    for (;;) {
        size_t p = buf_.find('\n');
        if (p != std::string::npos) {
            if (p + 1 > MAX_REQ) {
                return READ_TOO_LONG;
            }
            out = buf_.substr(0, p);
            buf_.erase(0, p + 1);
            if (!out.empty() && out.back() == '\r') {
                out.pop_back();
            }
            return READ_LINE;
        }
        if (buf_.size() >= MAX_REQ) {
            return READ_TOO_LONG;
        }

        char tmp[512];
        int n = recv(s_, tmp, sizeof(tmp), 0);
        if (n <= 0) {
            return READ_CLOSED;
        }
        buf_.append(tmp, n);
    }
}

bool CClientConn::send_line(const std::string& line)
{
    std::string s = line + "\n";
    std::lock_guard<std::mutex> lk(wmx_);
    const char* p = s.data();
    int left = (int)s.size();
    while (left > 0) {
        int n = send(s_, p, left, 0);
        if (n == SOCKET_ERROR) {
            return false;
        }
        p += n;
        left -= n;
    }
    return true;
}
