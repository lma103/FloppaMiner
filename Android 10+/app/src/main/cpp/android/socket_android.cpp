#include "net/socket.hpp"

#include <stdexcept>

#include "android/transport.hpp"
#include "util/cancellation.hpp"

namespace floppa {
namespace {

constexpr int kConnectTimeoutMs = 15'000;
constexpr int kReadSliceMs = 20'000;
constexpr size_t kMaxLineLength = 1u << 20;
constexpr auto kSendLockTimeout = std::chrono::milliseconds(250);

TransportBackend& backend() {
    TransportBackend* b = transport_backend();
    if (b == nullptr) throw std::runtime_error("no network transport installed");
    return *b;
}

}

TcpConnection::~TcpConnection() {
    std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
    close_locked();
}

void TcpConnection::connect(const std::string& host, uint16_t port, bool use_tls) {
    std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
    close_locked();
    if (aborting_.load(std::memory_order_relaxed))
        throw OperationCancelled(("cancelled before connecting to " + host).c_str());
    throw_if_cancelled("pool connect");

    TransportBackend& b = backend();
    const int64_t id = b.reserve();
    {
        std::lock_guard<std::mutex> identity(identity_mutex_);
        pending_.store(id, std::memory_order_relaxed);
    }
    std::string error;
    if (!aborting_.load(std::memory_order_seq_cst)) error = b.open(id, host, port, use_tls, kConnectTimeoutMs);
    {
        std::lock_guard<std::mutex> identity(identity_mutex_);
        pending_.store(kNoHandle, std::memory_order_relaxed);
        if (aborting_.load(std::memory_order_relaxed) || cancellation_requested()) {
            b.release(id);
            throw OperationCancelled(("cancelled while connecting to " + host).c_str());
        }
        if (!error.empty()) {
            b.release(id);
            throw std::runtime_error(error);
        }
        handle_.store(id, std::memory_order_relaxed);
    }
    generation_.fetch_add(1, std::memory_order_seq_cst);
    recv_buffer_.clear();
    send_failed_ = false;
}

void TcpConnection::close() {
    std::lock_guard<std::timed_mutex> lock(mutate_mutex_);
    close_locked();
}

void TcpConnection::close_locked() {
    int64_t id = kNoHandle;
    {
        std::lock_guard<std::mutex> identity(identity_mutex_);
        id = handle_.exchange(kNoHandle, std::memory_order_relaxed);
    }
    if (id != kNoHandle) {
        if (TransportBackend* b = transport_backend()) b->release(id);
        generation_.fetch_add(1, std::memory_order_seq_cst);
    }
}

void TcpConnection::clear_abort() { aborting_.store(false, std::memory_order_relaxed); }

void TcpConnection::shutdown_socket_for_read() {
    aborting_.store(true, std::memory_order_seq_cst);
    std::lock_guard<std::mutex> identity(identity_mutex_);
    TransportBackend* b = transport_backend();
    if (b == nullptr) return;
    const int64_t open_id = handle_.load(std::memory_order_relaxed);
    if (open_id != kNoHandle) b->abort(open_id);
    const int64_t pending_id = pending_.load(std::memory_order_relaxed);
    if (pending_id != kNoHandle) b->abort(pending_id);
}

void TcpConnection::abort_transport() {
    std::lock_guard<std::mutex> identity(identity_mutex_);
    TransportBackend* b = transport_backend();
    if (b == nullptr) return;
    const int64_t open_id = handle_.load(std::memory_order_relaxed);
    if (open_id != kNoHandle) b->abort(open_id);
}

void TcpConnection::send_line(const std::string& line, uint64_t expected_generation) {
    std::unique_lock<std::timed_mutex> lock(mutate_mutex_, kSendLockTimeout);
    if (!lock.owns_lock()) throw std::runtime_error("send: connection busy (reconnect in progress), dropping this message");
    const int64_t id = handle_.load(std::memory_order_relaxed);
    if (id == kNoHandle || send_failed_) throw std::runtime_error("send: not connected");
    if (expected_generation != 0 && connection_generation() != expected_generation)
        throw std::runtime_error("send: work belongs to an earlier connection, dropping stale share");
    const std::string data = line + "\n";
    std::string error;
    bool ok = false;
    {
        std::lock_guard<std::mutex> write_lock(write_mutex_);
        ok = backend().write(id, data.data(), data.size(), error);
    }
    if (!ok) {
        send_failed_ = true;
        generation_.fetch_add(1, std::memory_order_seq_cst);
        backend().abort(id);
        throw std::runtime_error("send failed: " + error);
    }
}

bool TcpConnection::fill_recv_buffer(bool* out_timed_out) {
    const int64_t id = handle_.load(std::memory_order_relaxed);
    if (id == kNoHandle) return false;
    char buf[4096];
    const int n = backend().read(id, buf, static_cast<int>(sizeof(buf)), kReadSliceMs);
    if (n == TransportBackend::kReadTimeout) {
        if (out_timed_out) *out_timed_out = true;
        return false;
    }
    if (n < 0) {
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
            return false;
        }
    }
}

namespace {
std::atomic<TransportBackend*> g_backend{nullptr};
}

void set_transport_backend(TransportBackend* backend) { g_backend.store(backend, std::memory_order_release); }
TransportBackend* transport_backend() { return g_backend.load(std::memory_order_acquire); }

}
