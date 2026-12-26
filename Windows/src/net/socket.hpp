#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace floppa {

class WinsockGuard {
public:
    WinsockGuard();
    ~WinsockGuard();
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
    bool is_open() const { return socket_.load(std::memory_order_relaxed) != kInvalidSocket; }

    void send_line(const std::string& line, uint64_t expected_generation = 0);
    uint64_t connection_generation() const { return generation_.load(std::memory_order_seq_cst); }

    void send_raw(const std::string& data, uint64_t expected_generation = 0);

    bool recv_line(std::string& out_line, bool* out_timed_out = nullptr);

    bool recv_bytes(size_t count, std::string& out, bool* out_timed_out = nullptr);

    void shutdown_socket_for_read();

    void clear_abort();

    void invalidate_cached_address();

#if defined(FLOPPA_TESTING)
    void set_read_budget_for_test(std::chrono::milliseconds budget) { read_budget_ = budget; }
    void fail_send_after_bytes_for_test(size_t bytes) { fail_send_after_bytes_ = bytes; }
#endif

private:
    void setup_tls(const std::string& host);
    bool fill_recv_buffer(bool* out_timed_out);
    void close_locked();
    void retire_failed_send_locked();

    static constexpr uintptr_t kInvalidSocket = ~static_cast<uintptr_t>(0);
    std::atomic<uintptr_t> socket_{kInvalidSocket};
    std::mutex socket_identity_mutex_;
    std::atomic<uint64_t> generation_{0};
    std::atomic<bool> aborting_{false};
    std::string recv_buffer_;
    std::chrono::milliseconds read_budget_{20000};
    bool send_failed_ = false;
#if defined(FLOPPA_TESTING)
    size_t fail_send_after_bytes_ = static_cast<size_t>(-1);
#endif

    std::string cached_host_;
    uint16_t cached_port_ = 0;
    int cached_family_ = 0;
    int cached_socktype_ = 0;
    int cached_protocol_ = 0;
    std::vector<uint8_t> cached_sockaddr_;
    std::chrono::steady_clock::time_point cached_at_{};
    int cached_failures_ = 0;

    void* ssl_ctx_ = nullptr;
    void* ssl_ = nullptr;

    std::timed_mutex mutate_mutex_;

    std::timed_mutex ssl_io_mutex_;
};

void set_tls_client_identity(const std::string& cert_pem_path, const std::string& key_pem_path);
bool tls_support_built();

#if defined(FLOPPA_TESTING)
void set_connect_restore_blocking_failure_for_test(bool fail);
#endif

}
