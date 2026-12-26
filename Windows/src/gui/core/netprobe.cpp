#include "core/netprobe.hpp"

#include <chrono>
#include <cstring>

#include "core/text.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace floppa::gui {

bool split_pool_endpoint(const std::string& text, std::string& host, int& port) {
    std::string rest = text;
    const auto scheme = rest.find("://");
    if (scheme != std::string::npos) rest = rest.substr(scheme + 3);
    const auto slash = rest.find('/');
    if (slash != std::string::npos) rest = rest.substr(0, slash);
    const auto at = rest.rfind('@');
    if (at != std::string::npos) rest = rest.substr(at + 1);
    const auto colon = rest.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= rest.size()) return false;
    std::string h = rest.substr(0, colon);
    if (h.size() >= 2 && h.front() == '[' && h.back() == ']') h = h.substr(1, h.size() - 2);
    int p = 0;
    if (!parse_int(rest.substr(colon + 1), p) || p < 1 || p > 65535 || h.empty()) return false;
    host = h;
    port = p;
    return true;
}

#if defined(_WIN32)

namespace {

bool ensure_winsock() {
    static const bool ok = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ok;
}

}

double measure_tcp_latency_ms(const std::string& host, int port, int timeout_ms) {
    if (!ensure_winsock()) return -1.0;
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &result) != 0 || !result) return -1.0;
    double best = -1.0;
    for (addrinfo* it = result; it; it = it->ai_next) {
        SOCKET s = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        u_long nonblocking = 1;
        ioctlsocket(s, FIONBIO, &nonblocking);
        const auto start = std::chrono::steady_clock::now();
        const int rc = connect(s, it->ai_addr, static_cast<int>(it->ai_addrlen));
        bool connected = rc == 0;
        if (!connected && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set write_set, error_set;
            FD_ZERO(&write_set);
            FD_ZERO(&error_set);
            FD_SET(s, &write_set);
            FD_SET(s, &error_set);
            timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
            if (select(0, nullptr, &write_set, &error_set, &tv) > 0 && FD_ISSET(s, &write_set) && !FD_ISSET(s, &error_set)) connected = true;
        }
        const auto end = std::chrono::steady_clock::now();
        closesocket(s);
        if (connected) {
            best = std::chrono::duration<double, std::milli>(end - start).count();
            break;
        }
    }
    freeaddrinfo(result);
    return best;
}

#else

double measure_tcp_latency_ms(const std::string& host, int port, int timeout_ms) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &result) != 0 || !result) return -1.0;
    double best = -1.0;
    for (addrinfo* it = result; it; it = it->ai_next) {
#if defined(SOCK_CLOEXEC)
        const int s = socket(it->ai_family, it->ai_socktype | SOCK_CLOEXEC, it->ai_protocol);
#else
        const int s = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
#endif
        if (s < 0) continue;
        fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
        const auto start = std::chrono::steady_clock::now();
        const int rc = connect(s, it->ai_addr, it->ai_addrlen);
        bool connected = rc == 0;
        if (!connected && errno == EINPROGRESS) {
            pollfd entry{s, POLLOUT, 0};
            if (poll(&entry, 1, timeout_ms) > 0 && (entry.revents & POLLOUT)) {
                int err = 0;
                socklen_t len = sizeof(err);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) connected = true;
            }
        }
        const auto end = std::chrono::steady_clock::now();
        close(s);
        if (connected) {
            best = std::chrono::duration<double, std::milli>(end - start).count();
            break;
        }
    }
    freeaddrinfo(result);
    return best;
}

#endif

}
