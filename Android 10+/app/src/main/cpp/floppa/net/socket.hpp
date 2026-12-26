#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

namespace floppa {

class WinsockGuard {
public:
    WinsockGuard() {}
    ~WinsockGuard() {}
    WinsockGuard(const WinsockGuard&) = delete;
    WinsockGuard& operator=(const WinsockGuard&) = delete;
};

class TcpConnection {
public:
    TcpConnection() = default;
    ~TcpConnection();
    TcpConnection(const TcpConnection&) = delete;
    TcpConnection& operator=(const TcpConnection&) = delete;

    void connect(const std::string& host, uint16_t port, bool use_tls = false);
    void close();
    bool is_open() const { return handle_.load(std::memory_order_relaxed) != kNoHandle; }

    void send_line(const std::string& line, uint64_t expected_generation = 0);
    uint64_t connection_generation() const { return generation_.load(std::memory_order_seq_cst); }

    bool recv_line(std::string& out_line, bool* out_timed_out = nullptr);

    void shutdown_socket_for_read();
    void abort_transport();
    void clear_abort();

    void invalidate_cached_address() {}

#if defined(FLOPPA_TESTING)
    void set_read_budget_for_test(std::chrono::milliseconds budget) { read_budget_ = budget; }
#endif

private:
    bool fill_recv_buffer(bool* out_timed_out);
    void close_locked();

    static constexpr int64_t kNoHandle = -1;
    std::atomic<int64_t> handle_{kNoHandle};
    std::atomic<int64_t> pending_{kNoHandle};
    std::mutex identity_mutex_;
    std::atomic<uint64_t> generation_{0};
    std::atomic<bool> aborting_{false};
    std::string recv_buffer_;
    std::chrono::milliseconds read_budget_{20000};
    bool send_failed_ = false;
    std::timed_mutex mutate_mutex_;
    std::mutex write_mutex_;
};

}
