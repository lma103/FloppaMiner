#include "stratum_client.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <thread>

#include <nlohmann/json.hpp>

#include "crypto/etchash.hpp"
#include "crypto/hex.hpp"
#include "crypto/progpow.hpp"
#include "net/mining_difficulty.hpp"
#include "net/bounded_json.hpp"
#include "net/reconnect_backoff.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/cancellation.hpp"
#include "util/log_masking.hpp"
#include "util/sanitize.hpp"
#include "util/secure_wipe.hpp"
#include "version.hpp"

namespace floppa {
namespace {

constexpr auto kReconnectDelay = std::chrono::seconds(5);
constexpr auto kHandshakeTimeout = std::chrono::seconds(15);
constexpr auto kStaleConnectionTimeout = std::chrono::seconds(180);
constexpr auto kNoTargetWarningDelay = std::chrono::minutes(3);

constexpr uint64_t kMinAnsweredSharesForRejectionAlert = 8;
constexpr double kRejectionRateAlertThreshold = 0.25;
constexpr auto kRejectionAlertInterval = std::chrono::minutes(1);
constexpr size_t kRejectionWindowSize = 64;
constexpr size_t kMaxPendingSubmits = 256;
constexpr auto kPendingSubmitTimeout = std::chrono::minutes(5);
constexpr uint64_t kMaxUnansweredSubmits = 8;
constexpr int kMaxConsecutiveFailuresBeforeFailover = 3;

int64_t steady_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string vformat(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list args_copy;
    va_copy(args_copy, args);
    const int needed = std::vsnprintf(nullptr, 0, fmt, args);
    va_end(args);
    if (needed < 0) {
        va_end(args_copy);
        return std::string();
    }
    std::string out(static_cast<size_t>(needed) + 1, '\0');
    std::vsnprintf(&out[0], out.size(), fmt, args_copy);
    va_end(args_copy);
    out.resize(static_cast<size_t>(needed));
    return out;
}

constexpr int kMaxSaneKawPowHeight = 20'000'000;
constexpr int kMaxSaneEtchashHeight = 50'000'000;

constexpr int kEpochsOfHeightDrift = 4;
constexpr int kMaxKawPowHeightDrift = kEpochsOfHeightDrift * kProgpowEpochLength;
constexpr int kMaxEtchashHeightDrift = kEpochsOfHeightDrift * kEtchashEpochLength;
constexpr int kHeightReanchorJobs = 3;

bool parse_header_hash(const std::string& hex, Hash256& out) { return hex_to_bytes_padded(hex, out.bytes, 32); }

std::string hash_to_hex(const Hash256& h) { return to_hex(h.bytes, 32); }

bool is_all_zero(const Hash256& h) {
    for (uint8_t b : h.bytes)
        if (b != 0) return false;
    return true;
}

int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parse_extranonce(const std::string& hex, uint32_t& out_value, int& out_bits) {
    if (hex.empty() || hex.size() > 6 || hex.size() % 2 != 0) return false;
    uint32_t value = 0;
    for (char c : hex) {
        const int nibble = hex_nibble(c);
        if (nibble < 0) return false;
        value = (value << 4) | static_cast<uint32_t>(nibble);
    }
    out_value = value;
    out_bits = static_cast<int>(hex.size()) * 4;
    return true;
}

}

StratumClient::StratumClient() : reconnect_delay_(kReconnectDelay) {}

StratumClient::~StratumClient() {
    disconnect();
    secure_wipe(password_);
}

void StratumClient::touch_activity() { last_activity_ms_.store(steady_now_ms(), std::memory_order_relaxed); }

int64_t StratumClient::milliseconds_since_activity() const {
    return steady_now_ms() - last_activity_ms_.load(std::memory_order_relaxed);
}

void StratumClient::handshake_or_retire_address() {
    try {
        perform_handshake();
    } catch (const OperationCancelled&) {
        throw;
    } catch (const std::exception&) {
        conn_.invalidate_cached_address();
        throw;
    }
}

void StratumClient::perform_handshake() {
    session_reference_height_ = -1;
    distant_height_streak_ = 0;
    std::vector<std::string> early;
    nlohmann::json subscribe_req;
    const int subscribe_id = next_id_.fetch_add(1);
    subscribe_req["id"] = subscribe_id;
    subscribe_req["jsonrpc"] = "2.0";
    subscribe_req["method"] = "mining.subscribe";
    if (flavor_ == StratumFlavor::EthereumFamily)
        subscribe_req["params"] = {kFloppaUserAgent, "EthereumStratum/1.0.0"};
    else
        subscribe_req["params"] = {kFloppaUserAgent};
    conn_.send_line(subscribe_req.dump());

    const auto deadline = std::chrono::steady_clock::now() + kHandshakeTimeout;
    std::string line;
    while (true) {
        throw_if_cancelled("Stratum handshake");
        if (std::chrono::steady_clock::now() > deadline)
            throw std::runtime_error("Timed out waiting for mining.subscribe response");
        bool timed_out = false;
        if (!conn_.recv_line(line, &timed_out)) {
            if (timed_out) continue;
            throw std::runtime_error("Connection closed during subscribe");
        }

        nlohmann::json msg;
        try {
            msg = parse_network_json(line);
        } catch (const std::exception&) {
            continue;
        }
        if (msg.is_object() && msg.contains("method")) {
            if (early.size() < 16) early.push_back(line);
            continue;
        }
        int response_id = 0;
        if (!msg.is_object() || !msg.contains("id") ||
            !json_integer_in_range(msg["id"], 1, (std::numeric_limits<int>::max)(), response_id) ||
            response_id != subscribe_id)
            continue;

        if (msg.contains("error") && !msg["error"].is_null())
            throw std::runtime_error("Pool rejected mining.subscribe: " + sanitize_for_console(msg["error"].dump()));

        {
            const auto& result = msg.value("result", nlohmann::json{});
            uint32_t parsed_value = 0;
            int parsed_bits = 0;
            bool parsed = false;
            try {
                if (result.is_array() && result.size() >= 2 && result[1].is_string())
                    parsed = parse_extranonce(result[1].get<std::string>(), parsed_value, parsed_bits);
            } catch (const std::exception&) {
                parsed = false;
            }
            std::lock_guard<std::mutex> lock(job_mutex_);
            extranonce_value_ = parsed ? parsed_value : 0;
            extranonce_bits_ = parsed ? parsed_bits : 0;

            current_target_ = Hash256{};
            pending_job_ = StratumJob{};
            has_pending_job_ = false;
            session_start_ = std::chrono::steady_clock::now();
        }

        ConsoleOutput::instance().log_line(
            vformat("%s[stratum] subscribe accepted: %s%s", kAnsiGreen,
                    sanitize_for_console(msg.value("result", nlohmann::json{}).dump()).c_str(), kAnsiReset));
        break;
    }

    nlohmann::json authorize_req;
    const int authorize_id = next_id_.fetch_add(1);
    authorize_req["id"] = authorize_id;
    authorize_req["jsonrpc"] = "2.0";
    authorize_req["method"] = "mining.authorize";
    authorize_req["params"] = {wallet_worker_, password_};
    conn_.send_line(authorize_req.dump());

    const auto authorize_deadline = std::chrono::steady_clock::now() + kHandshakeTimeout;
    while (true) {
        throw_if_cancelled("Stratum handshake");
        if (std::chrono::steady_clock::now() > authorize_deadline)
            throw std::runtime_error("Timed out waiting for mining.authorize response");
        bool timed_out = false;
        if (!conn_.recv_line(line, &timed_out)) {
            if (timed_out) continue;
            throw std::runtime_error("Connection closed during authorize");
        }

        nlohmann::json msg;
        try {
            msg = parse_network_json(line);
        } catch (const std::exception&) {
            continue;
        }
        if (msg.is_object() && msg.contains("method")) {
            if (early.size() < 16) early.push_back(line);
            continue;
        }
        int response_id = 0;
        if (!msg.is_object() || !msg.contains("id") ||
            !json_integer_in_range(msg["id"], 1, (std::numeric_limits<int>::max)(), response_id) ||
            response_id != authorize_id)
            continue;

        if (msg.contains("error") && !msg["error"].is_null())
            throw std::runtime_error("Pool rejected mining.authorize: " + sanitize_for_console(msg["error"].dump()));
        const auto result = msg.value("result", nlohmann::json{});
        const bool accepted = result.is_boolean() && result.get<bool>();
        if (!accepted) throw std::runtime_error("Pool did not confirm mining.authorize (expected result: true)");
        ConsoleOutput::instance().log_line(
            vformat("%s[stratum] authorize accepted for %s%s", kAnsiGreen,
                    mask_for_log(wallet_worker_).c_str(),
                    kAnsiReset));
        break;
    }
    for (const auto& notification : early) handle_message(notification);
}

void StratumClient::connect_and_login(const std::vector<StratumEndpoint>& endpoints,
                                       const std::string& wallet_worker, const std::string& password,
                                       StratumFlavor flavor) {
    if (endpoints.empty()) throw std::runtime_error("connect_and_login: no pool endpoints given");
    if (reader_thread_.joinable()) throw std::runtime_error("connect_and_login: disconnect the active session first");
    endpoints_ = endpoints;
    current_endpoint_ = 0;
    reconnect_failures_ = 0;
    wallet_worker_ = wallet_worker;
    password_ = password;
    flavor_ = flavor;
    conn_.clear_abort();

    std::string last_error;
    for (size_t attempt = 0; attempt < endpoints_.size(); ++attempt) {
        const StratumEndpoint& ep = endpoints_[current_endpoint_];
        host_ = ep.host;
        port_ = ep.port;
        tls_ = ep.use_tls;
        try {
            conn_.connect(host_, port_, tls_);
            handshake_or_retire_address();
            touch_activity();
            logged_in_.store(true, std::memory_order_relaxed);
            failback_.on_connected(current_endpoint_, std::chrono::steady_clock::now());
            connected_at_ = std::chrono::steady_clock::now();
            note_new_job();

            running_.store(true, std::memory_order_relaxed);
            reader_thread_ = std::thread([this] { reader_loop(); });
            return;
        } catch (const OperationCancelled&) {
            conn_.close();
            throw;
        } catch (const std::exception& e) {
            last_error = e.what();
            conn_.close();
            ConsoleOutput::instance().log_error(vformat("%s[stratum] connecting to %s:%u failed: %s%s", kAnsiRed,
                                                        host_.c_str(), port_, e.what(), kAnsiReset));
            if (attempt + 1 < endpoints_.size()) {
                current_endpoint_ = (current_endpoint_ + 1) % endpoints_.size();
                ConsoleOutput::instance().log_line(vformat("%s[stratum] trying next pool: %s:%u%s", kAnsiRed,
                                                            endpoints_[current_endpoint_].host.c_str(),
                                                            endpoints_[current_endpoint_].port, kAnsiReset));
            }
        }
    }
    throw std::runtime_error("failed to connect to any configured pool (last error: " + last_error + ")");
}

void StratumClient::disconnect() {
    running_.store(false, std::memory_order_relaxed);
    logged_in_.store(false, std::memory_order_relaxed);
    conn_.shutdown_socket_for_read();
    if (reader_thread_.joinable()) reader_thread_.join();
}

void StratumClient::reader_loop() {
    std::string line;
    while (running_.load(std::memory_order_relaxed)) {
        if (!conn_.is_open()) {
            logged_in_.store(false, std::memory_order_relaxed);
            const bool immediate = skip_reconnect_delay_;
            skip_reconnect_delay_ = false;
            if (!immediate) {
                const auto delay = reconnect_backoff(reconnect_delay_, reconnect_failures_);
                ConsoleOutput::instance().log_line(vformat("%s[stratum] disconnected, reconnecting in %lld ms...%s",
                                                            kAnsiRed, static_cast<long long>(delay.count()),
                                                            kAnsiReset));
                interruptible_sleep(delay, [this] { return !running_.load(std::memory_order_relaxed); });
            }
            if (!running_.load(std::memory_order_relaxed)) break;

            const StratumEndpoint& ep = endpoints_[current_endpoint_];
            host_ = ep.host;
            port_ = ep.port;
            tls_ = ep.use_tls;
            try {
                conn_.connect(host_, port_, tls_);
                handshake_or_retire_address();
                touch_activity();
                logged_in_.store(true, std::memory_order_relaxed);
                {
                    std::lock_guard<std::mutex> lock(submit_mutex_);
                    pending_submits_.clear();
                }
                const bool failed_back = failback_.probing();
                failback_.on_connected(current_endpoint_, std::chrono::steady_clock::now());
                connected_at_ = std::chrono::steady_clock::now();
                note_new_job();
                ConsoleOutput::instance().log_line(vformat("%s[stratum] %s %s:%u%s", kAnsiGreen,
                                                            failed_back ? "back on the preferred pool" : "reconnected to",
                                                            host_.c_str(), port_, kAnsiReset));
                reconnect_failures_ = 0;
            } catch (const OperationCancelled&) {
                conn_.close();
                continue;
            } catch (const std::exception& e) {
                ConsoleOutput::instance().log_error(vformat("%s[stratum] reconnect to %s:%u failed: %s%s", kAnsiRed,
                                                            host_.c_str(), port_, e.what(), kAnsiReset));
                conn_.close();
                if (failback_.probing()) {
                    current_endpoint_ = failback_.probe_failed(std::chrono::steady_clock::now());
                    reconnect_failures_ = 0;
                    skip_reconnect_delay_ = true;
                    const StratumEndpoint& backup = endpoints_[current_endpoint_];
                    ConsoleOutput::instance().log_line(vformat(
                        "%s[stratum] preferred pool still unavailable; back to %s:%u, next try in %lld min%s", kAnsiRed,
                        backup.host.c_str(), backup.port,
                        static_cast<long long>(std::chrono::duration_cast<std::chrono::minutes>(failback_.interval()).count()),
                        kAnsiReset));
                    continue;
                }
                ++reconnect_failures_;
                if (reconnect_failures_ >= kMaxConsecutiveFailuresBeforeFailover && endpoints_.size() > 1) {
                    current_endpoint_ = (current_endpoint_ + 1) % endpoints_.size();
                    reconnect_failures_ = 0;
                    const StratumEndpoint& next = endpoints_[current_endpoint_];
                    ConsoleOutput::instance().log_line(vformat("%s[stratum] switching to backup pool: %s:%u%s",
                                                                kAnsiRed, next.host.c_str(), next.port, kAnsiReset));
                }
            }
            continue;
        }

        {
            const auto now = std::chrono::steady_clock::now();
            if (failback_.should_probe(current_endpoint_, endpoints_.size(), now)) {
                const StratumEndpoint& preferred = endpoints_[0];
                ConsoleOutput::instance().log_line(
                    vformat("[stratum] trying the preferred pool %s:%u again", preferred.host.c_str(), preferred.port));
                current_endpoint_ = failback_.begin_probe(current_endpoint_);
                reconnect_failures_ = 0;
                skip_reconnect_delay_ = true;
                conn_.close();
                continue;
            }
            const int64_t now_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
            if (now - connected_at_ > no_new_job_timeout_ &&
                now_ms - last_new_job_ms_.load(std::memory_order_relaxed) > no_new_job_timeout_.count()) {
                ConsoleOutput::instance().log_error(vformat(
                    "%s[stratum] no new job from %s:%u in %lld s although the connection is alive -- reconnecting%s",
                    kAnsiRed, host_.c_str(), port_,
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(no_new_job_timeout_).count()),
                    kAnsiReset));
                if (endpoints_.size() > 1) current_endpoint_ = (current_endpoint_ + 1) % endpoints_.size();
                reconnect_failures_ = 0;
                conn_.close();
                continue;
            }
        }
        warn_if_no_target_yet();
        maybe_warn_unanswered_submits();

        bool timed_out = false;
        if (!conn_.recv_line(line, &timed_out)) {
            if (timed_out) {
                if (milliseconds_since_activity() > kStaleConnectionTimeout.count() * 1000) {
                    ConsoleOutput::instance().log_error(
                        vformat("%s[stratum] no data from pool in %lld s, forcing reconnect%s", kAnsiRed,
                                static_cast<long long>(kStaleConnectionTimeout.count()), kAnsiReset));
                    conn_.close();
                }
                continue;
            }
            continue;
        }
        touch_activity();
        bool rate_limit_enabled = true;
#if defined(FLOPPA_TESTING)
        rate_limit_enabled = message_rate_limit_enabled_;
#endif
        switch (rate_limit_enabled ? message_rate_.note_message(std::chrono::steady_clock::now())
                                   : MessageRateLimiter::Verdict::Ok) {
            case MessageRateLimiter::Verdict::Warn:
                ConsoleOutput::instance().log_error(
                    vformat("%s[stratum] pool is sending messages far faster than mining traffic warrants (>%d in "
                            "%d s) -- tolerating for now%s",
                            kAnsiRed, MessageRateLimiter::kWarnPerWindow,
                            static_cast<int>(MessageRateLimiter::kWindow.count()), kAnsiReset));
                break;
            case MessageRateLimiter::Verdict::Excessive:
                ConsoleOutput::instance().log_error(
                    vformat("%s[stratum] message flood from pool (>%d in %d s) -- disconnecting%s", kAnsiRed,
                            MessageRateLimiter::kExcessivePerWindow,
                            static_cast<int>(MessageRateLimiter::kWindow.count()), kAnsiReset));
                conn_.close();
                ++reconnect_failures_;
                continue;
            case MessageRateLimiter::Verdict::Ok:
                break;
        }
        handle_message(line);
    }
    conn_.close();
}

void StratumClient::note_new_job() {
    last_new_job_ms_.store(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
        std::memory_order_relaxed);
}

bool StratumClient::height_is_plausible_for_session(int height) const {
    if (session_reference_height_ < 0) return true;
    const int max_drift = flavor_ == StratumFlavor::EthereumFamily ? kMaxEtchashHeightDrift : kMaxKawPowHeightDrift;
    const int drift = height > session_reference_height_ ? height - session_reference_height_
                                                          : session_reference_height_ - height;
    return drift <= max_drift;
}

void StratumClient::note_accepted_height(int height) {
    if (height < 0) return;
    if (session_reference_height_ < 0 || height > session_reference_height_) session_reference_height_ = height;
}

bool StratumClient::height_passes_or_reanchors(int height) {
    if (height_is_plausible_for_session(height)) {
        distant_height_streak_ = 0;
        return true;
    }
    const int max_drift = flavor_ == StratumFlavor::EthereumFamily ? kMaxEtchashHeightDrift : kMaxKawPowHeightDrift;
    const int apart = height > distant_height_ ? height - distant_height_ : distant_height_ - height;
    distant_height_streak_ = distant_height_streak_ > 0 && apart <= max_drift ? distant_height_streak_ + 1 : 1;
    distant_height_ = height;
    if (distant_height_streak_ < kHeightReanchorJobs) return false;
    session_reference_height_ = height;
    distant_height_streak_ = 0;
    ConsoleOutput::instance().log_line(vformat("[stratum] %d consecutive jobs agree on height %d, far from the previous chain: "
                                                "the pool switched chain, following it",
                                                kHeightReanchorJobs, height));
    return true;
}

void StratumClient::warn_if_no_target_yet() {
    if (flavor_ != StratumFlavor::EthereumFamily) return;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (!is_all_zero(current_target_)) return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - session_start_ < kNoTargetWarningDelay) return;
    if (now - last_no_target_warning_ < kNoTargetWarningDelay) return;
    last_no_target_warning_ = now;
    ConsoleOutput::instance().log_error(
        vformat("%s[stratum] no mining.set_difficulty received in %lld min -- this pool has never sent a usable "
                "target, so nothing can be mined on this connection. Jobs are being held, not mined. Check the pool "
                "URL/port and that it really speaks EthereumStratum/1.0.0.%s",
                kAnsiRed, static_cast<long long>(std::chrono::duration_cast<std::chrono::minutes>(
                                                      now - session_start_)
                                                      .count()),
                kAnsiReset));
}

void StratumClient::handle_notify_kawpow(const nlohmann::json& msg) {
    const auto params = msg.value("params", nlohmann::json::array());
    if (!params.is_array() || params.size() < 6) {
        ConsoleOutput::instance().log_error(vformat(
            "%s[stratum] malformed mining.notify (expected >=6 params), ignoring%s", kAnsiRed, kAnsiReset));
        return;
    }

    StratumJob job;
    job.source_generation = conn_.connection_generation();
    std::string header_hex;
    std::string target_hex;
    try {
        job.job_id = params[0].get<std::string>();
        if (job.job_id.empty() || job.job_id.size() > 256) throw std::runtime_error("invalid job id length");
        header_hex = params[1].get<std::string>();
        target_hex = params[3].get<std::string>();
        if (params[4].is_boolean())
            job.clean_jobs = params[4].get<bool>();
        else if (params[4].is_string())
            job.clean_jobs = params[4].get<std::string>() == "true";
        else
            job.clean_jobs = false;

        const auto& height_field = params[5];
        if (height_field.is_number()) {
            if (!json_integer_in_range(height_field, 0, kMaxSaneKawPowHeight, job.height))
                throw std::runtime_error("invalid integer height");
        } else {
            const std::string height_str = height_field.get<std::string>();
            const bool is_hex =
                height_str.size() > 1 && height_str[0] == '0' && (height_str[1] == 'x' || height_str[1] == 'X');
            uint64_t height = 0;
            const std::string_view digits = is_hex ? std::string_view(height_str).substr(2) : std::string_view(height_str);
            if (!parse_bounded_unsigned(digits, kMaxSaneKawPowHeight, height, is_hex ? 16 : 10))
                throw std::runtime_error("invalid height string");
            job.height = static_cast<int>(height);
        }
    } catch (const std::exception&) {
        ConsoleOutput::instance().log_error(vformat(
            "%s[stratum] malformed mining.notify (unexpected field type/value), ignoring job%s", kAnsiRed, kAnsiReset));
        return;
    }

    if (job.height < 0 || job.height > kMaxSaneKawPowHeight) {
        ConsoleOutput::instance().log_error(vformat(
            "%s[stratum] implausible height %d in mining.notify, ignoring job%s", kAnsiRed, job.height, kAnsiReset));
        return;
    }
    if (!height_passes_or_reanchors(job.height)) {
        ConsoleOutput::instance().log_error(
            vformat("%s[stratum] height %d is implausibly far from this session's own height, ignoring job (a pool "
                    "flipping the height between distant epochs forces a costly DAG rebuild every job; %d consecutive "
                    "jobs at the same distant height are taken as a chain switch)%s",
                    kAnsiRed, job.height, kHeightReanchorJobs, kAnsiReset));
        return;
    }

    if (!parse_header_hash(header_hex, job.header_hash) ||
        !hex_to_bytes_padded(target_hex, job.boundary.bytes, 32)) {
        ConsoleOutput::instance().log_error(vformat(
            "%s[stratum] malformed header/target hex in mining.notify, ignoring job%s", kAnsiRed, kAnsiReset));
        return;
    }

    if (is_all_zero(job.boundary)) {
        ConsoleOutput::instance().log_error(vformat(
            "%s[stratum] empty/all-zero target in mining.notify, ignoring job%s", kAnsiRed, kAnsiReset));
        return;
    }

    warn_if_target_implausible(job.boundary);

    note_accepted_height(job.height);

    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        job.sequence = current_job_.sequence + 1;
        current_job_ = job;
    }
    note_new_job();
    if (job.clean_jobs) clean_job_signal_.fetch_add(1, std::memory_order_release);
    job_cv_.notify_all();
    ConsoleOutput::instance().log_line(vformat("[stratum] new job %s height=%d target=0x%s%s",
                                                sanitize_for_console(job.job_id).c_str(), job.height,
                                                hash_to_hex(job.boundary).c_str(),
                                                job.clean_jobs ? " (clean)" : ""));
}

void StratumClient::handle_notify_ethereum_family(const nlohmann::json& msg) {
    const auto params = msg.value("params", nlohmann::json::array());
    if (!params.is_array() || params.size() < 4) {
        ConsoleOutput::instance().log_error(vformat(
            "%s[stratum] malformed mining.notify (expected >=4 params), ignoring%s", kAnsiRed, kAnsiReset));
        return;
    }

    StratumJob job;
    job.source_generation = conn_.connection_generation();
    std::string seed_hex;
    std::string header_hex;
    try {
        job.job_id = params[0].get<std::string>();
        if (job.job_id.empty() || job.job_id.size() > 256) throw std::runtime_error("invalid job id length");
        seed_hex = params[1].get<std::string>();
        header_hex = params[2].get<std::string>();
        if (params[3].is_boolean())
            job.clean_jobs = params[3].get<bool>();
        else if (params[3].is_string())
            job.clean_jobs = params[3].get<std::string>() == "true";
        else
            job.clean_jobs = false;
    } catch (const std::exception&) {
        ConsoleOutput::instance().log_error(vformat(
            "%s[stratum] malformed mining.notify (unexpected field type/value), ignoring job%s", kAnsiRed, kAnsiReset));
        return;
    }

    job.height = -1;
    try {
        int height = -1;
        if (msg.contains("height") && json_integer_in_range(msg["height"], 0, kMaxSaneEtchashHeight, height)) {
            if (height >= 0 && height <= kMaxSaneEtchashHeight && height_is_plausible_for_session(height))
                job.height = height;
        }
    } catch (const std::exception&) {
    }

    if (!parse_header_hash(seed_hex, job.seed_hash) || !parse_header_hash(header_hex, job.header_hash)) {
        ConsoleOutput::instance().log_error(vformat(
            "%s[stratum] malformed seed/header hex in mining.notify, ignoring job%s", kAnsiRed, kAnsiReset));
        return;
    }

    std::string height_note;
    if (job.height >= 0) height_note = " height=" + std::to_string(job.height);

    note_accepted_height(job.height);

    bool deferred = false;
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (is_all_zero(current_target_)) {
            pending_job_ = job;
            has_pending_job_ = true;
            deferred = true;
        } else {
            job.boundary = current_target_;
            job.sequence = current_job_.sequence + 1;
            current_job_ = job;
            note_new_job();
        }
    }

    if (deferred) {
        ConsoleOutput::instance().log_line(
            vformat("%s[stratum] job %s%s received before any mining.set_difficulty -- holding it until the pool "
                    "sends a difficulty (mining it now would use an unsatisfiable all-zero target)%s",
                    kAnsiRed, sanitize_for_console(job.job_id).c_str(), height_note.c_str(), kAnsiReset));
        return;
    }

    if (job.clean_jobs) clean_job_signal_.fetch_add(1, std::memory_order_release);
    job_cv_.notify_all();
    ConsoleOutput::instance().log_line(vformat("[stratum] new job %s%s%s", sanitize_for_console(job.job_id).c_str(),
                                                height_note.c_str(), job.clean_jobs ? " (clean)" : ""));
}

void StratumClient::warn_if_target_implausible(const Hash256& boundary) {
    if (std::memcmp(boundary.bytes, last_warned_boundary_.bytes, sizeof(boundary.bytes)) == 0) return;
    switch (classify_target_plausibility(boundary)) {
        case TargetPlausibility::SuspiciouslyEasy:
            last_warned_boundary_ = boundary;
            ConsoleOutput::instance().log_error(
                vformat("%s[stratum] pool-assigned share target is suspiciously easy (a share every <4096 hashes) -- "
                        "expect a submission flood; an honest pool has no reason to do this%s",
                        kAnsiRed, kAnsiReset));
            break;
        case TargetPlausibility::PracticallyImpossible:
            last_warned_boundary_ = boundary;
            ConsoleOutput::instance().log_error(
                vformat("%s[stratum] pool-assigned share target is practically unreachable (>2^80 hashes per share) -- "
                        "mining will produce no shares at this difficulty%s",
                        kAnsiRed, kAnsiReset));
            break;
        case TargetPlausibility::Plausible:
            break;
    }
}

void StratumClient::handle_set_difficulty(const nlohmann::json& msg) {
    try {
        const auto params = msg.value("params", nlohmann::json::array());
        if (!params.is_array() || params.empty() || !params[0].is_number()) {
            ConsoleOutput::instance().log_error(
                vformat("%s[stratum] malformed mining.set_difficulty, ignoring%s", kAnsiRed, kAnsiReset));
            return;
        }
        const double difficulty = params[0].get<double>();
        if (!(difficulty > 0.0) || !std::isfinite(difficulty))
            throw std::runtime_error("difficulty must be finite and positive");
        const Hash256 target = difficulty_to_target(difficulty);
        if (is_all_zero(target)) {
            ConsoleOutput::instance().log_error(
                vformat("%s[stratum] mining.set_difficulty %.6g yields an all-zero (unsatisfiable) target, ignoring%s",
                        kAnsiRed, difficulty, kAnsiReset));
            return;
        }

        warn_if_target_implausible(target);

        StratumJob promoted;
        bool promote = false;
        bool retargeted = false;
        {
            std::lock_guard<std::mutex> lock(job_mutex_);
            current_target_ = target;
            if (has_pending_job_) {
                pending_job_.boundary = target;
                pending_job_.sequence = current_job_.sequence + 1;
                current_job_ = pending_job_;
                note_new_job();
                promoted = pending_job_;
                has_pending_job_ = false;
                pending_job_ = StratumJob{};
                promote = true;
            } else if (current_job_.sequence > 0 && current_job_.source_generation == conn_.connection_generation() &&
                       std::memcmp(current_job_.boundary.bytes, target.bytes, sizeof(target.bytes)) != 0) {
                current_job_.boundary = target;
                ++current_job_.sequence;
                retargeted = true;
            }
        }
        ConsoleOutput::instance().log_line(
            vformat("[stratum] new difficulty %.6g (target=0x%s)", difficulty, hash_to_hex(target).c_str()));

        if (retargeted) job_cv_.notify_all();
        if (promote) {
            if (promoted.clean_jobs) clean_job_signal_.fetch_add(1, std::memory_order_release);
            job_cv_.notify_all();
            ConsoleOutput::instance().log_line(vformat("[stratum] held job %s is now minable%s",
                                                        sanitize_for_console(promoted.job_id).c_str(),
                                                        promoted.clean_jobs ? " (clean)" : ""));
        }
    } catch (const std::exception&) {
        ConsoleOutput::instance().log_error(
            vformat("%s[stratum] malformed mining.set_difficulty, ignoring%s", kAnsiRed, kAnsiReset));
    }
}

void StratumClient::handle_set_extranonce(const nlohmann::json& msg) {
    try {
        const auto params = msg.value("params", nlohmann::json::array());
        if (!params.is_array() || params.empty() || !params[0].is_string()) {
            ConsoleOutput::instance().log_error(
                vformat("%s[stratum] malformed mining.set_extranonce, ignoring%s", kAnsiRed, kAnsiReset));
            return;
        }
        uint32_t parsed_value = 0;
        int parsed_bits = 0;
        if (!parse_extranonce(params[0].get<std::string>(), parsed_value, parsed_bits)) {
            ConsoleOutput::instance().log_error(
                vformat("%s[stratum] malformed mining.set_extranonce, ignoring%s", kAnsiRed, kAnsiReset));
            return;
        }
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(job_mutex_);
            changed = parsed_value != extranonce_value_ || parsed_bits != extranonce_bits_;
            extranonce_value_ = parsed_value;
            extranonce_bits_ = parsed_bits;
            if (changed && current_job_.sequence > 0) ++current_job_.sequence;
        }
        if (changed) job_cv_.notify_all();
        ConsoleOutput::instance().log_line(vformat("%s[stratum] pool assigned extranonce 0x%s (%d bits)%s",
                                                    kAnsiGreen, params[0].get<std::string>().c_str(), parsed_bits,
                                                    kAnsiReset));
    } catch (const std::exception&) {
        ConsoleOutput::instance().log_error(
            vformat("%s[stratum] malformed mining.set_extranonce, ignoring%s", kAnsiRed, kAnsiReset));
    }
}

void StratumClient::handle_set_target(const nlohmann::json& msg) {
    try {
        const auto params = msg.value("params", nlohmann::json::array());
        if (!params.is_array() || params.empty() || !params[0].is_string()) {
            ConsoleOutput::instance().log_error(
                vformat("%s[stratum] malformed mining.set_target, ignoring%s", kAnsiRed, kAnsiReset));
            return;
        }

        Hash256 target{};
        if (!hex_to_bytes_padded(params[0].get<std::string>(), target.bytes, 32)) {
            ConsoleOutput::instance().log_error(
                vformat("%s[stratum] malformed target hex in mining.set_target, ignoring%s", kAnsiRed, kAnsiReset));
            return;
        }
        if (is_all_zero(target)) {
            ConsoleOutput::instance().log_error(vformat(
                "%s[stratum] all-zero (unsatisfiable) target in mining.set_target, ignoring%s", kAnsiRed, kAnsiReset));
            return;
        }

        warn_if_target_implausible(target);

        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(job_mutex_);
            current_target_ = target;
            if (has_pending_job_) {
                pending_job_.boundary = target;
                pending_job_.sequence = current_job_.sequence + 1;
                current_job_ = pending_job_;
                if (current_job_.clean_jobs) clean_job_signal_.fetch_add(1, std::memory_order_release);
                has_pending_job_ = false;
                pending_job_ = StratumJob{};
                note_new_job();
                changed = true;
            } else if (current_job_.sequence > 0 && current_job_.source_generation == conn_.connection_generation() &&
                std::memcmp(current_job_.boundary.bytes, target.bytes, sizeof(target.bytes)) != 0) {
                current_job_.boundary = target;
                ++current_job_.sequence;
                changed = true;
            }
        }

        if (changed) {
            job_cv_.notify_all();
            ConsoleOutput::instance().log_line(
                vformat("[stratum] new target 0x%s (applied to the current job)", hash_to_hex(target).c_str()));
        } else {
            ConsoleOutput::instance().log_line(
                vformat("[stratum] target confirmed 0x%s (unchanged)", hash_to_hex(target).c_str()));
        }
    } catch (const std::exception&) {
        ConsoleOutput::instance().log_error(
            vformat("%s[stratum] malformed mining.set_target, ignoring%s", kAnsiRed, kAnsiReset));
    }
}

void StratumClient::handle_message(const std::string& line) {
    nlohmann::json msg;
    try {
        msg = parse_network_json(line);
    } catch (const std::exception& e) {
        ConsoleOutput::instance().log_error(
            vformat("%s[stratum] malformed JSON from pool, ignoring: %s%s", kAnsiRed,
                    sanitize_for_console(e.what()).c_str(), kAnsiReset));
        return;
    }

    std::string method;
    try {
        method = msg.value("method", "");
    } catch (const std::exception&) {
        ConsoleOutput::instance().log_error(
            vformat("%s[stratum] malformed \"method\" field from pool, ignoring message%s", kAnsiRed, kAnsiReset));
        return;
    }

    if (method == "mining.notify") {
        if (flavor_ == StratumFlavor::EthereumFamily)
            handle_notify_ethereum_family(msg);
        else
            handle_notify_kawpow(msg);
        return;
    }

    if (method == "mining.set_difficulty") {
        handle_set_difficulty(msg);
        return;
    }

    if (method == "mining.set_extranonce") {
        handle_set_extranonce(msg);
        return;
    }

    if (method == "mining.set_target") {
        handle_set_target(msg);
        return;
    }

    if (msg.contains("id") && !msg["id"].is_null()) {
        try {
            int id = 0;
            if (!json_integer_in_range(msg["id"], 1, (std::numeric_limits<int>::max)(), id)) {
                ConsoleOutput::instance().log_error(
                    vformat("%s[stratum] malformed response from pool (unexpected \"id\" type), ignoring%s", kAnsiRed,
                            kAnsiReset));
                return;
            }
            const bool has_error = msg.contains("error") && !msg["error"].is_null();
            if (!has_error && (!msg.contains("result") || !msg["result"].is_boolean())) {
                ConsoleOutput::instance().log_error("[stratum] submit response has no boolean verdict, ignoring");
                return;
            }

            const auto agent = take_pending_submit(id);
            if (!agent) {
                ConsoleOutput::instance().log_line(
                    vformat("[stratum] response to unknown id %d (not one of our submissions), not counted", id));
                return;
            }

            if (has_error || !msg["result"].get<bool>()) {
                shares_rejected_.fetch_add(1, std::memory_order_relaxed);
                const std::string reason = has_error ? sanitize_for_console(msg["error"].dump()) : "result: false";
                {
                    std::lock_guard<std::mutex> lock(submit_mutex_);
                    last_reject_reason_ = reason;
                    record_outcome_locked(false);
                }
                ConsoleOutput::instance().log_line(
                    vformat("%s[stratum] submit id %d REJECTED: %s%s", kAnsiRed, id, reason.c_str(), kAnsiReset));
            } else {
                shares_accepted_.fetch_add(1, std::memory_order_relaxed);
                {
                    std::lock_guard<std::mutex> lock(submit_mutex_);
                    ++accepted_by_agent_[*agent];
                    record_outcome_locked(true);
                }
                ConsoleOutput::instance().log_line(
                    vformat("%s[stratum] submit id %d accepted%s", kAnsiGreen, id, kAnsiReset));
            }
            maybe_warn_rejection_rate();
        } catch (const std::exception&) {
            ConsoleOutput::instance().log_error(vformat(
                "%s[stratum] malformed response from pool (unexpected \"id\" type), ignoring%s", kAnsiRed, kAnsiReset));
        }
        return;
    }

    ConsoleOutput::instance().log_line(
        vformat("[stratum] ignoring unrecognized message: %s", sanitize_for_console(line).c_str()));
}

bool StratumClient::wait_for_first_job(StratumJob& out, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(job_mutex_);
    if (!job_cv_.wait_for(lock, timeout, [this] { return current_job_.sequence > 0; })) return false;
    out = current_job_;
    return true;
}

StratumJob StratumClient::current_job() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    return current_job_;
}

uint64_t StratumClient::shares_accepted() const { return shares_accepted_.load(std::memory_order_relaxed); }

uint64_t StratumClient::shares_rejected() const { return shares_rejected_.load(std::memory_order_relaxed); }

uint64_t StratumClient::shares_accepted_for_agent(unsigned agent_index) const {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    const auto it = accepted_by_agent_.find(agent_index);
    return it == accepted_by_agent_.end() ? 0 : it->second;
}

void StratumClient::record_submit(int id, const std::string& job_id, unsigned agent_index) {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(submit_mutex_);
    while (!pending_submits_.empty() && now - pending_submits_.front().sent_at > kPendingSubmitTimeout) {
        ++unanswered_submits_;
        pending_submits_.pop_front();
    }
    while (pending_submits_.size() >= kMaxPendingSubmits) pending_submits_.pop_front();
    pending_submits_.push_back(PendingSubmit{id, agent_index, job_id, now});
}

std::optional<unsigned> StratumClient::take_pending_submit(int id) {
    std::lock_guard<std::mutex> lock(submit_mutex_);
    for (auto it = pending_submits_.begin(); it != pending_submits_.end(); ++it) {
        if (it->id != id) continue;
        const unsigned agent = it->agent_index;
        pending_submits_.erase(it);
        unanswered_submits_ = 0;
        return agent;
    }
    return std::nullopt;
}

void StratumClient::record_outcome_locked(bool accepted) {
    recent_outcomes_.push_back(accepted);
    while (recent_outcomes_.size() > kRejectionWindowSize) recent_outcomes_.pop_front();
}

void StratumClient::maybe_warn_unanswered_submits() {
    uint64_t unanswered = 0;
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        unanswered = unanswered_submits_;
    }
    if (unanswered < kMaxUnansweredSubmits) return;

    const auto now = std::chrono::steady_clock::now();
    if (now - last_unanswered_warning_ < kRejectionAlertInterval) return;
    last_unanswered_warning_ = now;
    ConsoleOutput::instance().log_error(
        vformat("%s[stratum] WARNING: %llu submitted shares have gone more than %lld minutes without any answer from "
                "the pool. The shares are reaching the socket but nothing is confirming them -- check the pool URL "
                "and port, and that this is really a Stratum endpoint for this algorithm.%s",
                kAnsiRed, static_cast<unsigned long long>(unanswered),
                static_cast<long long>(std::chrono::duration_cast<std::chrono::minutes>(kPendingSubmitTimeout).count()),
                kAnsiReset));
}

void StratumClient::maybe_warn_rejection_rate() {
    size_t window_size = 0;
    size_t window_rejects = 0;
    std::string reason;
    {
        std::lock_guard<std::mutex> lock(submit_mutex_);
        window_size = recent_outcomes_.size();
        for (bool ok : recent_outcomes_)
            if (!ok) ++window_rejects;
        reason = last_reject_reason_;
    }
    if (window_size < kMinAnsweredSharesForRejectionAlert) return;

    const double rate = static_cast<double>(window_rejects) / static_cast<double>(window_size);
    if (rate < kRejectionRateAlertThreshold) return;

    const uint64_t rejected = window_rejects;
    const uint64_t answered = window_size;

    const auto now = std::chrono::steady_clock::now();
    if (now - last_rejection_warning_ < kRejectionAlertInterval) return;
    last_rejection_warning_ = now;

    ConsoleOutput::instance().log_error(
        vformat("%s[stratum] WARNING: the pool is rejecting %.0f%% of submitted shares (%llu rejected / %llu "
                "answered). Mining looks healthy locally but is earning little or nothing. Last reason given: %s%s",
                kAnsiRed, rate * 100.0, static_cast<unsigned long long>(rejected),
                static_cast<unsigned long long>(answered), reason.empty() ? "(none)" : reason.c_str(), kAnsiReset));
}

int StratumClient::extranonce_bits() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    return extranonce_bits_;
}

uint64_t StratumClient::extranonce_prefix() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    if (extranonce_bits_ == 0) return 0;
    return static_cast<uint64_t>(extranonce_value_) << (64 - extranonce_bits_);
}

ExtranonceState StratumClient::extranonce_state() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    ExtranonceState state;
    state.bits = extranonce_bits_;
    state.prefix = extranonce_bits_ == 0 ? 0 : static_cast<uint64_t>(extranonce_value_) << (64 - extranonce_bits_);
    return state;
}

uint64_t StratumClient::clean_job_signal() const { return clean_job_signal_.load(std::memory_order_acquire); }

bool StratumClient::submit_share(const StratumJob& job, uint64_t nonce, const Hash256& mix_hash,
                                  unsigned agent_index) {
    nlohmann::json req;
    const int id = next_id_.fetch_add(1);
    req["id"] = id;
    req["jsonrpc"] = "2.0";
    req["method"] = "mining.submit";

    if (flavor_ == StratumFlavor::EthereumFamily) {
        const ExtranonceState extranonce = extranonce_state();
        const int miner_nonce_bits = 64 - extranonce.bits;
        const uint64_t mask = miner_nonce_bits >= 64 ? ~0ULL : ((1ULL << miner_nonce_bits) - 1);

        if (extranonce.bits > 0 && (nonce & ~mask) != extranonce.prefix) {
            ConsoleOutput::instance().log_error(vformat(
                "%s[stratum] nonce 0x%s no longer matches our assigned extranonce prefix (nonce space "
                "exhausted for this job) -- dropping share instead of submitting one the pool would reject anyway%s",
                kAnsiRed, to_hex(nonce).c_str(), kAnsiReset));
            return false;
        }

        const int miner_nonce_hex_chars = (miner_nonce_bits + 3) / 4;
        std::string nonce_hex = to_hex(nonce & mask);
        nonce_hex = nonce_hex.substr(nonce_hex.size() - static_cast<size_t>(miner_nonce_hex_chars));
        req["params"] = {wallet_worker_, job.job_id, nonce_hex};
    } else {
        const ExtranonceState extranonce = extranonce_state();
        if (extranonce.bits > 0) {
            const uint64_t prefix_mask = ~((1ULL << (64 - extranonce.bits)) - 1);
            if ((nonce & prefix_mask) != extranonce.prefix) {
                ConsoleOutput::instance().log_error(vformat(
                    "%s[stratum] nonce 0x%s no longer matches our assigned extranonce prefix (nonce space "
                    "exhausted for this job) -- dropping share instead of submitting one the pool would reject "
                    "anyway%s",
                    kAnsiRed, to_hex(nonce).c_str(), kAnsiReset));
                return false;
            }
        }
        req["params"] = {
            wallet_worker_,
            job.job_id,
            "0x" + to_hex(nonce),
            "0x" + hash_to_hex(job.header_hash),
            "0x" + hash_to_hex(mix_hash),
        };
    }

    try {
        record_submit(id, job.job_id, agent_index);
        if (job.source_generation == 0) throw std::runtime_error("share has no source connection");
        conn_.send_line(req.dump(), job.source_generation);
        ConsoleOutput::instance().log_line(
            vformat("%s[stratum] submitted share (id=%d) job=%s nonce=0x%s%s", kAnsiGreen, id,
                    sanitize_for_console(job.job_id).c_str(), to_hex(nonce).c_str(), kAnsiReset));
        return true;
    } catch (const std::exception& e) {
        {
            std::lock_guard<std::mutex> lock(submit_mutex_);
            for (auto it = pending_submits_.begin(); it != pending_submits_.end(); ++it) {
                if (it->id == id) { pending_submits_.erase(it); break; }
            }
        }
        ConsoleOutput::instance().log_error(
            vformat("%s[stratum] failed to submit share: %s%s", kAnsiRed, e.what(), kAnsiReset));
        return false;
    }
}

}
