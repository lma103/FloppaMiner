#include "core/updater.hpp"

#if !defined(_WIN32)

#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

#if defined(FLOPPA_GUI_HAVE_OPENSSL)
#include <openssl/err.h>
#include <openssl/ssl.h>
#endif

#include "core/text.hpp"

namespace floppa::gui {
namespace {

constexpr size_t kMaxBody = 512 * 1024;

struct Target {
    bool secure = false;
    std::string host;
    std::string port;
    std::string path;
};

bool parse_target(const std::string& url, Target& out) {
    std::string rest;
    if (starts_with(url, "https://")) {
        out.secure = true;
        rest = url.substr(8);
    } else if (starts_with(url, "http://")) {
        out.secure = false;
        rest = url.substr(7);
    } else {
        return false;
    }
    const auto slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    out.path = slash == std::string::npos ? "/" : rest.substr(slash);
    if (authority.find('@') != std::string::npos || authority.empty()) return false;
    std::string port = out.secure ? "443" : "80";
    if (authority.front() == '[') {
        const auto close = authority.find(']');
        if (close == std::string::npos) return false;
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') return false;
            port = authority.substr(close + 2);
        }
    } else {
        const auto colon = authority.rfind(':');
        if (colon != std::string::npos) {
            out.host = authority.substr(0, colon);
            port = authority.substr(colon + 1);
        } else {
            out.host = authority;
        }
    }
    int number = 0;
    if (out.host.empty() || !parse_int(port, number) || number < 1 || number > 65535) return false;
    out.port = port;
    return true;
}

int connect_socket(const Target& target, std::string& error) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(target.host.c_str(), target.port.c_str(), &hints, &result) != 0 || !result) {
        error = "Cannot resolve the update server name.";
        return -1;
    }
    int fd = -1;
    for (addrinfo* it = result; it; it = it->ai_next) {
#if defined(SOCK_CLOEXEC)
        fd = socket(it->ai_family, it->ai_socktype | SOCK_CLOEXEC, it->ai_protocol);
#else
        fd = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
#endif
        if (fd < 0) continue;
        timeval timeout{8, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        if (connect(fd, it->ai_addr, it->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(result);
    if (fd < 0) error = "Cannot connect to the update server.";
    return fd;
}

bool split_response(const std::string& raw, std::string& body, std::string& error) {
    const auto header_end = raw.find("\r\n\r\n");
    if (header_end == std::string::npos) {
        error = "The update server sent an incomplete answer.";
        return false;
    }
    const std::string status_line = raw.substr(0, raw.find("\r\n"));
    if (status_line.find(" 200") == std::string::npos) {
        error = "The update server answered: " + sanitize_line(status_line, 80);
        return false;
    }
    body = raw.substr(header_end + 4);
    return true;
}

}

bool http_get(const std::string& url, std::string& body, std::string& error) {
    const std::string problem = validate_update_source(url);
    if (!problem.empty()) {
        error = problem;
        return false;
    }
    Target target;
    if (!parse_target(url, target)) {
        error = "The update source URL cannot be parsed.";
        return false;
    }
    const std::string request = "GET " + target.path + " HTTP/1.0\r\nHost: " + target.host +
                                "\r\nUser-Agent: FloppaMiner-update-check\r\nAccept: application/json\r\nConnection: close\r\n\r\n";
    const int fd = connect_socket(target, error);
    if (fd < 0) return false;
    std::string raw;

    if (target.secure) {
#if defined(FLOPPA_GUI_HAVE_OPENSSL)
        SSL_CTX* context = SSL_CTX_new(TLS_client_method());
        if (!context) {
            close(fd);
            error = "Cannot initialise TLS.";
            return false;
        }
        SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION);
        SSL_CTX_set_verify(context, SSL_VERIFY_PEER, nullptr);
        SSL_CTX_set_default_verify_paths(context);
        SSL* ssl = SSL_new(context);
        bool ok = ssl != nullptr;
        if (ok) {
            SSL_set_fd(ssl, fd);
            SSL_set_tlsext_host_name(ssl, target.host.c_str());
            SSL_set1_host(ssl, target.host.c_str());
            if (SSL_connect(ssl) != 1) {
                error = "The TLS handshake with the update server failed (certificate not trusted or connection refused).";
                ok = false;
            }
        }
        if (ok) {
            ok = SSL_write(ssl, request.data(), static_cast<int>(request.size())) == static_cast<int>(request.size());
            if (!ok) error = "Cannot send the request to the update server.";
        }
        char buffer[4096];
        while (ok && raw.size() <= kMaxBody + 8192) {
            const int got = SSL_read(ssl, buffer, sizeof(buffer));
            if (got <= 0) break;
            raw.append(buffer, static_cast<size_t>(got));
        }
        if (ssl) {
            SSL_shutdown(ssl);
            SSL_free(ssl);
        }
        SSL_CTX_free(context);
        close(fd);
        if (!ok) return false;
#else
        close(fd);
        error = "This build cannot make HTTPS requests.";
        return false;
#endif
    } else {
        if (send(fd, request.data(), request.size(), 0) != static_cast<ssize_t>(request.size())) {
            close(fd);
            error = "Cannot send the request to the update server.";
            return false;
        }
        char buffer[4096];
        while (raw.size() <= kMaxBody + 8192) {
            const ssize_t got = recv(fd, buffer, sizeof(buffer), 0);
            if (got <= 0) break;
            raw.append(buffer, static_cast<size_t>(got));
        }
        close(fd);
    }
    if (!split_response(raw, body, error)) return false;
    if (body.size() > kMaxBody) {
        error = "The update information is too large.";
        return false;
    }
    return true;
}

}

#endif
