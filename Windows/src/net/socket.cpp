#include "socket.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#if defined(FLOPPA_HAVE_TLS)
#include <wincrypt.h>
#endif
#else
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <netdb.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#endif

#if defined(FLOPPA_HAVE_TLS)
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>
#if !defined(_WIN32)
#include <cstdlib>

#include "ca_bundle.hpp"
#endif
#endif

#include <atomic>
#include <algorithm>
#include <chrono>
#include <limits>
#include <stdexcept>

#include "util/cancellation.hpp"

namespace floppa {
namespace {

#if defined(_WIN32)
using socket_t = SOCKET;
constexpr socket_t kInvalidPlatformSocket = INVALID_SOCKET;
void close_platform_socket(socket_t s) { closesocket(s); }
void shutdown_platform_socket(socket_t s) { shutdown(s, SD_BOTH); }
int last_socket_error() { return WSAGetLastError(); }
bool is_timeout_error() { return WSAGetLastError() == WSAETIMEDOUT; }
#else
using socket_t = int;
constexpr socket_t kInvalidPlatformSocket = -1;
void close_platform_socket(socket_t s) { ::close(s); }
void shutdown_platform_socket(socket_t s) { shutdown(s, SHUT_RDWR); }
int last_socket_error() { return errno; }
bool is_timeout_error() { return errno == EAGAIN || errno == EWOULDBLOCK; }
#endif

constexpr int kSocketTimeoutMs = 20'000;

#if defined(_WIN32)
void set_socket_timeouts(socket_t s) {
    DWORD timeout_ms = kSocketTimeoutMs;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
}
#else
void set_socket_timeouts(socket_t s) {
    struct timeval tv {};
    tv.tv_sec = kSocketTimeoutMs / 1000;
    tv.tv_usec = (kSocketTimeoutMs % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}
#endif

constexpr int kConnectSliceMs = 100;
constexpr int kConnectTimeoutMs = 15'000;

constexpr auto kSendLockTimeout = std::chrono::milliseconds(250);

int wait_socket_readable(socket_t s, int timeout_ms) {
#if defined(_WIN32)
    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(s, &read_set);
    struct timeval tv {};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    const int ready = select(static_cast<int>(s) + 1, &read_set, nullptr, nullptr, &tv);
    if (ready < 0) return -1;
    return ready == 0 ? 0 : 1;
#else
    struct pollfd pfd {};
    pfd.fd = s;
    pfd.events = POLLIN;
    const int ready = poll(&pfd, 1, timeout_ms);
    if (ready < 0) return errno == EINTR ? 0 : -1;
    if (ready == 0) return 0;
    if ((pfd.revents & (POLLERR | POLLNVAL)) != 0) return -1;
    return 1;
#endif
}

constexpr auto kCachedAddressTtl = std::chrono::minutes(5);
constexpr int kMaxCachedAddressFailures = 2;

bool set_socket_nonblocking(socket_t s, bool nonblocking) {
#if defined(_WIN32)
    u_long mode = nonblocking ? 1 : 0;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
#else
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    const int wanted = nonblocking ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    return fcntl(s, F_SETFL, wanted) == 0;
#endif
}

#if defined(FLOPPA_TESTING)
std::atomic<bool> g_fail_restore_blocking{false};
#endif

bool connect_in_progress() {
#if defined(_WIN32)
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EINPROGRESS;
#endif
}

bool connect_with_cancellation(socket_t s, const sockaddr* addr, size_t addr_len, bool& out_cancelled,
                                const std::atomic<bool>& aborting) {
    out_cancelled = false;
    if (!set_socket_nonblocking(s, true)) return ::connect(s, addr, static_cast<int>(addr_len)) == 0;

    bool connected = false;
    if (::connect(s, addr, static_cast<int>(addr_len)) == 0) {
        connected = true;
    } else if (connect_in_progress()) {
        for (int waited_ms = 0; waited_ms < kConnectTimeoutMs; waited_ms += kConnectSliceMs) {
            if (cancellation_requested() || aborting.load(std::memory_order_relaxed)) {
                out_cancelled = true;
                break;
            }
            bool writable = false;
            bool failed = false;
#if defined(_WIN32)
            fd_set write_set;
            FD_ZERO(&write_set);
            FD_SET(s, &write_set);
            fd_set error_set = write_set;
            struct timeval tv {};
            tv.tv_sec = 0;
            tv.tv_usec = kConnectSliceMs * 1000;
            const int ready = select(static_cast<int>(s) + 1, nullptr, &write_set, &error_set, &tv);
            if (ready < 0) break;
            if (ready == 0) continue;
            failed = FD_ISSET(s, &error_set) != 0;
            writable = FD_ISSET(s, &write_set) != 0;
#else
            struct pollfd pfd {};
            pfd.fd = s;
            pfd.events = POLLOUT;
            const int ready = poll(&pfd, 1, kConnectSliceMs);
            if (ready < 0) break;
            if (ready == 0) continue;
            failed = (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0;
            writable = (pfd.revents & POLLOUT) != 0;
#endif
            if (failed && !writable) break;
            int so_error = 0;
            socklen_t len = sizeof(so_error);
            if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len) != 0) break;
            connected = so_error == 0;
            break;
        }
    }

#if defined(FLOPPA_TESTING)
    const bool restored =
        g_fail_restore_blocking.load(std::memory_order_relaxed) ? false : set_socket_nonblocking(s, false);
#else
    const bool restored = set_socket_nonblocking(s, false);
#endif
    if (!restored) return false;
    return connected;
}

constexpr size_t kMaxLineLength = 1u << 20;
constexpr size_t kMaxFramedReadBytes = 8u * 1024 * 1024;

std::string g_tls_client_cert_path;
std::string g_tls_client_key_path;

#if defined(FLOPPA_HAVE_TLS)
#if defined(_WIN32)
void load_os_trust_store(X509_STORE* store) {
    HCERTSTORE win_store = CertOpenSystemStoreW(0, L"ROOT");
    if (!win_store) return;

    PCCERT_CONTEXT cert_ctx = nullptr;
    while ((cert_ctx = CertEnumCertificatesInStore(win_store, cert_ctx)) != nullptr) {
        const unsigned char* der = cert_ctx->pbCertEncoded;
        X509* x509 = d2i_X509(nullptr, &der, static_cast<long>(cert_ctx->cbCertEncoded));
        if (x509) {
            X509_STORE_add_cert(store, x509);
            X509_free(x509);
        }
    }
    CertCloseStore(win_store, 0);
}
#else
void load_os_trust_store(SSL_CTX* ctx) {
    SSL_CTX_set_default_verify_paths(ctx);
    if (std::getenv("SSL_CERT_FILE") || std::getenv("SSL_CERT_DIR")) return;
    if (is_readable_file(X509_get_default_cert_file())) return;
    const std::string bundle = first_system_ca_bundle();
    if (!bundle.empty()) SSL_CTX_load_verify_locations(ctx, bundle.c_str(), nullptr);
}
#endif

SSL_CTX* create_ssl_ctx() {
    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) throw std::runtime_error("SSL_CTX_new failed");
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
    SSL_CTX_set_verify_depth(ctx, 10);
    SSL_CTX_set_security_level(ctx, 2);
    if (!g_tls_client_cert_path.empty()) {
        if (SSL_CTX_use_certificate_chain_file(ctx, g_tls_client_cert_path.c_str()) != 1 ||
            SSL_CTX_use_PrivateKey_file(ctx, g_tls_client_key_path.c_str(), SSL_FILETYPE_PEM) != 1 ||
            SSL_CTX_check_private_key(ctx) != 1) {
            SSL_CTX_free(ctx);
            throw std::runtime_error(
                "failed to load the TLS client certificate/key given via --tls-client-cert/--tls-client-key");
        }
    }
#if defined(_WIN32)
    load_os_trust_store(SSL_CTX_get_cert_store(ctx));
#else
    load_os_trust_store(ctx);
#endif
    return ctx;
}
#endif

}

WinsockGuard::WinsockGuard() {
#if defined(_WIN32)
    WSADATA wsa_data;
    const int err = WSAStartup(MAKEWORD(2, 2), &wsa_data);
    if (err != 0) throw std::runtime_error("WSAStartup failed with error " + std::to_string(err));
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
}

WinsockGuard::~WinsockGuard() {
#if defined(_WIN32)
    WSACleanup();
#endif
}

TcpConnection::~TcpConnection() {
    close();
#if defined(FLOPPA_HAVE_TLS)
    if (ssl_ctx_) {
        SSL_CTX_free(static_cast<SSL_CTX*>(ssl_ctx_));
        ssl_ctx_ = nullptr;
    }
#endif
}

void set_tls_client_identity(const std::string& cert_pem_path, const std::string& key_pem_path) {
    g_tls_client_cert_path = cert_pem_path;
    g_tls_client_key_path = key_pem_path;
}

bool tls_support_built() {
#if defined(FLOPPA_HAVE_TLS)
    return true;
#else
    return false;
#endif
}

void TcpConnection::invalidate_cached_address() {
    std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
    cached_sockaddr_.clear();
    cached_host_.clear();
    cached_port_ = 0;
    cached_failures_ = 0;
}

#if defined(FLOPPA_TESTING)
void set_connect_restore_blocking_failure_for_test(bool fail) {
    g_fail_restore_blocking.store(fail, std::memory_order_relaxed);
}
#endif

void TcpConnection::connect(const std::string& host, uint16_t port, bool use_tls) {
    std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
    close_locked();

    if (aborting_.load(std::memory_order_relaxed))
        throw OperationCancelled(("cancelled before connecting to " + host).c_str());

    socket_t s = kInvalidPlatformSocket;
    bool cancelled = false;

    const bool cache_usable =
        !cached_sockaddr_.empty() && cached_host_ == host && cached_port_ == port &&
        cached_failures_ < kMaxCachedAddressFailures &&
        std::chrono::steady_clock::now() - cached_at_ < kCachedAddressTtl;
    if (cache_usable) {
        s = socket(cached_family_, cached_socktype_, cached_protocol_);
        if (s != kInvalidPlatformSocket) {
            const sockaddr* addr = reinterpret_cast<const sockaddr*>(cached_sockaddr_.data());
            if (connect_with_cancellation(s, addr, cached_sockaddr_.size(), cancelled, aborting_)) {
                cached_failures_ = 0;
            } else {
                close_platform_socket(s);
                s = kInvalidPlatformSocket;
                if (!cancelled) ++cached_failures_;
            }
        }
    }

    if (s == kInvalidPlatformSocket && !cancelled) {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        addrinfo* result = nullptr;
        const int gai_err = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &result);
        if (gai_err != 0)
            throw std::runtime_error("DNS resolution failed for " + host + ": " + std::to_string(gai_err));

        for (addrinfo* p = result; p != nullptr; p = p->ai_next) {
            s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
            if (s == kInvalidPlatformSocket) continue;
            if (connect_with_cancellation(s, p->ai_addr, p->ai_addrlen, cancelled, aborting_)) {
                cached_host_ = host;
                cached_port_ = port;
                cached_family_ = p->ai_family;
                cached_socktype_ = p->ai_socktype;
                cached_protocol_ = p->ai_protocol;
                const uint8_t* raw = reinterpret_cast<const uint8_t*>(p->ai_addr);
                cached_sockaddr_.assign(raw, raw + p->ai_addrlen);
                cached_at_ = std::chrono::steady_clock::now();
                cached_failures_ = 0;
                break;
            }
            close_platform_socket(s);
            s = kInvalidPlatformSocket;
            if (cancelled) break;
        }
        freeaddrinfo(result);
    }

    if (cancelled) throw OperationCancelled(("cancelled while connecting to " + host).c_str());

    if (s == kInvalidPlatformSocket)
        throw std::runtime_error("Failed to connect to " + host + ":" + std::to_string(port));

    set_socket_timeouts(s);
    {
        std::lock_guard<std::mutex> identity_lock(socket_identity_mutex_);
        if (aborting_.load(std::memory_order_relaxed)) {
            close_platform_socket(s);
            throw OperationCancelled("cancelled while publishing connected socket");
        }
        socket_.store(static_cast<uintptr_t>(s), std::memory_order_relaxed);
    }
    generation_.fetch_add(1, std::memory_order_seq_cst);
    recv_buffer_.clear();
    send_failed_ = false;

    if (use_tls) {
        try {
            setup_tls(host);
        } catch (...) {
            close_locked();
            throw;
        }
    }
}

#if defined(FLOPPA_HAVE_TLS)
void TcpConnection::setup_tls(const std::string& host) {
    if (!ssl_ctx_) ssl_ctx_ = create_ssl_ctx();
    SSL_CTX* ctx = static_cast<SSL_CTX*>(ssl_ctx_);
    SSL* ssl = SSL_new(ctx);
    if (!ssl) {
        throw std::runtime_error("SSL_new failed");
    }

    if (SSL_set_tlsext_host_name(ssl, host.c_str()) != 1) {
        SSL_free(ssl);
        throw std::runtime_error("SSL_set_tlsext_host_name (SNI) failed for " + host);
    }
    if (SSL_set1_host(ssl, host.c_str()) != 1) {
        SSL_free(ssl);
        throw std::runtime_error("SSL_set1_host failed for " + host + " -- cannot safely verify certificate hostname");
    }

    if (SSL_set_fd(ssl, static_cast<int>(static_cast<socket_t>(socket_))) != 1) {
        SSL_free(ssl);
        throw std::runtime_error("SSL_set_fd failed");
    }

    const int handshake_result = SSL_connect(ssl);
    if (handshake_result != 1) {
        const int err = SSL_get_error(ssl, handshake_result);
        const long verify_result = SSL_get_verify_result(ssl);
        const std::string reason =
            verify_result != X509_V_OK ? std::string(": ") + X509_verify_cert_error_string(verify_result) : "";
        SSL_free(ssl);
        throw std::runtime_error("TLS handshake with " + host + " failed (SSL_get_error=" + std::to_string(err) +
                                  ")" + reason);
    }

    const long verify_result = SSL_get_verify_result(ssl);
    if (verify_result != X509_V_OK) {
        SSL_free(ssl);
        throw std::runtime_error("TLS certificate verification failed for " + host + ": " +
                                  X509_verify_cert_error_string(verify_result));
    }

    ssl_ = ssl;
}
#else
void TcpConnection::setup_tls(const std::string&) {
    throw std::runtime_error("TLS was requested but this build has no TLS support (rebuild with OpenSSL available)");
}
#endif

void TcpConnection::close() {
    std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
    close_locked();
}

void TcpConnection::clear_abort() { aborting_.store(false, std::memory_order_relaxed); }

void TcpConnection::close_locked() {
#if defined(FLOPPA_HAVE_TLS)
    if (ssl_) {
        SSL* ssl = static_cast<SSL*>(ssl_);
        SSL_shutdown(ssl);
        SSL_free(ssl);
        ssl_ = nullptr;
    }
#endif
    std::lock_guard<std::mutex> identity_lock(socket_identity_mutex_);
    const uintptr_t s = socket_.load(std::memory_order_relaxed);
    if (s != kInvalidSocket) {
        close_platform_socket(static_cast<socket_t>(s));
        socket_.store(kInvalidSocket, std::memory_order_relaxed);
        generation_.fetch_add(1, std::memory_order_seq_cst);
    }
}

void TcpConnection::shutdown_socket_for_read() {
    aborting_.store(true, std::memory_order_seq_cst);
    std::lock_guard<std::mutex> identity_lock(socket_identity_mutex_);
    const uintptr_t s = socket_.load(std::memory_order_relaxed);
    if (s != kInvalidSocket) shutdown_platform_socket(static_cast<socket_t>(s));
}

void TcpConnection::send_line(const std::string& line, uint64_t expected_generation) {
    send_raw(line + "\n", expected_generation);
}

void TcpConnection::retire_failed_send_locked() {
    send_failed_ = true;
    generation_.fetch_add(1, std::memory_order_seq_cst);
    std::lock_guard<std::mutex> identity_lock(socket_identity_mutex_);
    const uintptr_t s = socket_.load(std::memory_order_relaxed);
    if (s != kInvalidSocket) shutdown_platform_socket(static_cast<socket_t>(s));
}

void TcpConnection::send_raw(const std::string& data, uint64_t expected_generation) {
    std::unique_lock<std::timed_mutex> lock(mutate_mutex_, kSendLockTimeout);
    if (!lock.owns_lock())
        throw std::runtime_error("send: connection busy (reconnect in progress), dropping this message");
    if (!is_open() || send_failed_) throw std::runtime_error("send: not connected");
    if (expected_generation != 0 && connection_generation() != expected_generation)
        throw std::runtime_error("send: work belongs to an earlier connection, dropping stale share");
    size_t sent = 0;
    bool attempted_write = false;
    try {
    while (sent < data.size()) {
        size_t chunk = (std::min)(data.size() - sent, static_cast<size_t>((std::numeric_limits<int>::max)()));
#if defined(FLOPPA_TESTING)
        if (sent >= fail_send_after_bytes_) throw std::runtime_error("injected partial send failure");
        chunk = (std::min)(chunk, fail_send_after_bytes_ - sent);
#endif
#if defined(FLOPPA_HAVE_TLS)
        if (ssl_) {
            SSL* ssl = static_cast<SSL*>(ssl_);
            std::unique_lock<std::timed_mutex> ssl_lock(ssl_io_mutex_, kSendLockTimeout);
            if (!ssl_lock.owns_lock())
                throw std::runtime_error("send: TLS connection busy (read in progress), dropping this message");
            attempted_write = true;
            const int n = SSL_write(ssl, data.data() + sent, static_cast<int>(chunk));
            if (n <= 0)
                throw std::runtime_error("SSL_write failed (SSL_get_error=" +
                                          std::to_string(SSL_get_error(ssl, n)) + ")");
            sent += static_cast<size_t>(n);
            continue;
        }
#endif
        int flags = 0;
#if defined(MSG_NOSIGNAL)
        flags = MSG_NOSIGNAL;
#endif
        attempted_write = true;
        const auto n = send(static_cast<socket_t>(socket_.load(std::memory_order_relaxed)), data.data() + sent,
                             static_cast<int>(chunk), flags);
        if (n <= 0) throw std::runtime_error("send() failed: " + std::to_string(last_socket_error()));
        sent += static_cast<size_t>(n);
    }
    } catch (...) {
        if (attempted_write) retire_failed_send_locked();
        throw;
    }
}

bool TcpConnection::fill_recv_buffer(bool* out_timed_out) {
    if (!is_open()) return false;

    char buf[4096];
#if defined(FLOPPA_HAVE_TLS)
    if (ssl_) {
        SSL* ssl = static_cast<SSL*>(ssl_);
        int n = 0;
        int ssl_err = SSL_ERROR_NONE;
        bool read_done = false;
        {
            std::lock_guard<std::timed_mutex> ssl_lock(ssl_io_mutex_);
            if (SSL_pending(ssl) > 0) {
                n = SSL_read(ssl, buf, static_cast<int>(sizeof(buf)));
                ssl_err = n > 0 ? SSL_ERROR_NONE : SSL_get_error(ssl, n);
                read_done = true;
            }
        }
        if (!read_done) {
            const uintptr_t raw_socket = socket_.load(std::memory_order_relaxed);
            if (raw_socket == kInvalidSocket) return false;
            const int ready = wait_socket_readable(static_cast<socket_t>(raw_socket), kSocketTimeoutMs);
            if (ready == 0) {
                if (out_timed_out) *out_timed_out = true;
                return false;
            }
            if (ready < 0) {
                std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
                close_locked();
                return false;
            }
            std::lock_guard<std::timed_mutex> ssl_lock(ssl_io_mutex_);
            n = SSL_read(ssl, buf, static_cast<int>(sizeof(buf)));
            ssl_err = n > 0 ? SSL_ERROR_NONE : SSL_get_error(ssl, n);
        }
        if (n <= 0) {
            if (ssl_err == SSL_ERROR_WANT_READ || ssl_err == SSL_ERROR_WANT_WRITE) return false;
            if (ssl_err == SSL_ERROR_SYSCALL && is_timeout_error()) {
                if (out_timed_out) *out_timed_out = true;
                return false;
            }
            std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
            close_locked();
            return false;
        }
        recv_buffer_.append(buf, static_cast<size_t>(n));
        return true;
    }
#endif
    const auto n = recv(static_cast<socket_t>(socket_.load(std::memory_order_relaxed)), buf,
                         static_cast<int>(sizeof(buf)), 0);
    if (n <= 0) {
        if (n < 0 && is_timeout_error()) {
            if (out_timed_out) *out_timed_out = true;
            return false;
        }
        std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
        close_locked();
        return false;
    }
    recv_buffer_.append(buf, static_cast<size_t>(n));
    return true;
}

bool TcpConnection::recv_line(std::string& out_line, bool* out_timed_out) {
    if (out_timed_out) *out_timed_out = false;
    const auto deadline = std::chrono::steady_clock::now() + read_budget_;
    for (;;) {
        const size_t nl = recv_buffer_.find('\n');
        if (nl != std::string::npos) {
            if (nl > kMaxLineLength) {
                std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
                close_locked();
                return false;
            }
            size_t end = nl;
            if (end > 0 && recv_buffer_[end - 1] == '\r') --end;
            out_line = recv_buffer_.substr(0, end);
            recv_buffer_.erase(0, nl + 1);
            return true;
        }

        if (recv_buffer_.size() > kMaxLineLength) {
            std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
            close_locked();
            return false;
        }

        if (std::chrono::steady_clock::now() >= deadline) {
            if (out_timed_out) *out_timed_out = true;
            return false;
        }
        bool timed_out = false;
        if (!fill_recv_buffer(&timed_out)) {
            if (out_timed_out) *out_timed_out = timed_out;
            if (!timed_out && is_open()) continue;
            return false;
        }
    }
}

bool TcpConnection::recv_bytes(size_t count, std::string& out, bool* out_timed_out) {
    if (out_timed_out) *out_timed_out = false;
    const auto deadline = std::chrono::steady_clock::now() + read_budget_;
    if (count > kMaxFramedReadBytes) {
        std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
        close_locked();
        return false;
    }
    while (recv_buffer_.size() < count) {
        if (std::chrono::steady_clock::now() >= deadline) {
            if (out_timed_out) *out_timed_out = true;
            return false;
        }
        bool timed_out = false;
        if (!fill_recv_buffer(&timed_out)) {
            if (out_timed_out) *out_timed_out = timed_out;
            if (!timed_out && is_open()) continue;
            return false;
        }
    }
    out.assign(recv_buffer_, 0, count);
    recv_buffer_.erase(0, count);
    return true;
}

}
