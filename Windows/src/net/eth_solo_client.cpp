#include "eth_solo_client.hpp"

#include <cstring>

#include "crypto/hex.hpp"
#include "util/cancellation.hpp"
#include "util/console_color.hpp"
#include "util/console_output.hpp"
#include "util/interruptible_sleep.hpp"
#include "util/sanitize.hpp"

namespace floppa {
namespace {

constexpr auto kPollInterval = std::chrono::milliseconds(500);
constexpr auto kPollErrorBackoff = std::chrono::seconds(3);
constexpr auto kPollErrorLogInterval = std::chrono::seconds(30);
constexpr long long kMaxSaneSoloHeight = 50'000'000;

bool parse_hex32(const nlohmann::json& value, Hash256& out) {
    if (!value.is_string()) return false;
    return hex_to_bytes_padded(value.get<std::string>(), out.bytes, 32);
}

}

EthSoloClient::~EthSoloClient() { disconnect(); }

void EthSoloClient::connect(const NodeEndpoint& endpoint) {
    endpoint_ = endpoint;
    rpc_.connect(endpoint_);

    nlohmann::json work;
    try {
        work = rpc_.call("eth_getWork", nlohmann::json::array());
    } catch (const NodeRpcError& e) {
        throw std::runtime_error(
            std::string("the node answered, but not with work: ") + e.what() +
            ". Check that mining is enabled on it (core-geth: --mine, or at least --miner.etherbase set so it can "
            "build a block template) and that the 'eth' RPC module is exposed (--http.api eth,...).");
    }

    StratumJob first;
    if (!parse_work(work, first)) {
        throw std::runtime_error("the node's eth_getWork reply was not in the expected form");
    }

    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        first.sequence = 1;
        current_job_ = first;
    }
    clean_job_signal_.fetch_add(1, std::memory_order_release);

    node_ok_.store(true, std::memory_order_relaxed);
    running_.store(true, std::memory_order_relaxed);
    poller_ = std::thread([this] { poll_loop(); });
}

void EthSoloClient::disconnect() {
    running_.store(false, std::memory_order_relaxed);
    node_ok_.store(false, std::memory_order_relaxed);
    rpc_.close();
    if (poller_.joinable()) poller_.join();
}

bool EthSoloClient::parse_work(const nlohmann::json& result, StratumJob& out) const {
    if (!result.is_array() || result.size() < 3) return false;

    StratumJob job;
    if (!parse_hex32(result[0], job.header_hash)) return false;
    if (!parse_hex32(result[1], job.seed_hash)) return false;
    if (!parse_hex32(result[2], job.boundary)) return false;

    job.height = -1;
    if (result.size() >= 4 && result[3].is_string()) {
        const std::string hex = result[3].get<std::string>();
        try {
            const unsigned long long n = std::stoull(hex.rfind("0x", 0) == 0 ? hex.substr(2) : hex, nullptr, 16);
            if (n <= static_cast<unsigned long long>(kMaxSaneSoloHeight)) job.height = static_cast<int>(n);
        } catch (const std::exception&) {
        }
    }

    job.job_id = to_hex(job.header_hash.bytes, 32).substr(0, 16);
    job.clean_jobs = true;
    out = job;
    return true;
}

void EthSoloClient::poll_loop() {
    auto last_error_log = std::chrono::steady_clock::now() - kPollErrorLogInterval;

    while (running_.load(std::memory_order_relaxed)) {
        interruptible_sleep(kPollInterval, [this] { return !running_.load(std::memory_order_relaxed); });
        if (!running_.load(std::memory_order_relaxed)) break;

        StratumJob job;
        try {
            if (!parse_work(rpc_.call("eth_getWork", nlohmann::json::array()), job)) {
                throw std::runtime_error("eth_getWork reply was not in the expected form");
            }
            node_ok_.store(true, std::memory_order_relaxed);
        } catch (const OperationCancelled&) {
            break;
        } catch (const std::exception& e) {
            node_ok_.store(false, std::memory_order_relaxed);
            const auto now = std::chrono::steady_clock::now();
            if (now - last_error_log >= kPollErrorLogInterval) {
                last_error_log = now;
                ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "[solo] cannot get work from the node: " +
                                                     sanitize_for_console(e.what()) + kAnsiReset);
            }
            interruptible_sleep(kPollErrorBackoff, [this] { return !running_.load(std::memory_order_relaxed); });
            continue;
        }

        bool is_new = false;
        {
            std::lock_guard<std::mutex> lock(job_mutex_);
            if (std::memcmp(job.header_hash.bytes, current_job_.header_hash.bytes, 32) != 0) {
                job.sequence = current_job_.sequence + 1;
                current_job_ = job;
                is_new = true;
            }
        }

        if (is_new) {
            clean_job_signal_.fetch_add(1, std::memory_order_release);
            job_cv_.notify_all();
            std::string height_note;
            if (job.height >= 0) height_note = " height=" + std::to_string(job.height);
            ConsoleOutput::instance().log_line("[solo] new block work " + sanitize_for_console(job.job_id) +
                                                height_note);
        }
    }
}

bool EthSoloClient::wait_for_first_job(StratumJob& out, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(job_mutex_);
    if (!job_cv_.wait_for(lock, timeout, [this] { return current_job_.sequence > 0; })) return false;
    out = current_job_;
    return true;
}

StratumJob EthSoloClient::current_job() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    return current_job_;
}

bool EthSoloClient::submit_share(const StratumJob& job, uint64_t nonce, const Hash256& mix_hash,
                                  unsigned agent_index) {
    nlohmann::json params = nlohmann::json::array();
    params.push_back("0x" + to_hex(nonce));
    params.push_back("0x" + to_hex(job.header_hash.bytes, 32));
    params.push_back("0x" + to_hex(mix_hash.bytes, 32));

    bool accepted = false;
    try {
        const nlohmann::json result = rpc_.call("eth_submitWork", params);
        accepted = result.is_boolean() && result.get<bool>();
    } catch (const std::exception& e) {
        ConsoleOutput::instance().log_error(std::string(kAnsiRed) + "[solo] failed to submit a solution: " +
                                             sanitize_for_console(e.what()) + kAnsiReset);
        return false;
    }

    if (accepted) {
        accepted_.fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(agent_mutex_);
            ++accepted_by_agent_[agent_index];
        }
        ConsoleOutput::instance().log_line(std::string(kAnsiGreen) +
                                            "[solo] *** BLOCK ACCEPTED BY THE NODE *** nonce=0x" + to_hex(nonce) +
                                            kAnsiReset);
    } else {
        rejected_.fetch_add(1, std::memory_order_relaxed);
        ConsoleOutput::instance().log_error(
            std::string(kAnsiRed) +
            "[solo] the node rejected a solution (usually means it was stale -- a new block arrived while it was "
            "being found)" +
            kAnsiReset);
    }
    return true;
}

uint64_t EthSoloClient::shares_accepted() const { return accepted_.load(std::memory_order_relaxed); }
uint64_t EthSoloClient::shares_rejected() const { return rejected_.load(std::memory_order_relaxed); }

uint64_t EthSoloClient::shares_accepted_for_agent(unsigned agent_index) const {
    std::lock_guard<std::mutex> lock(agent_mutex_);
    const auto it = accepted_by_agent_.find(agent_index);
    return it == accepted_by_agent_.end() ? 0 : it->second;
}

ExtranonceState EthSoloClient::extranonce_state() {
    return ExtranonceState{};
}

uint64_t EthSoloClient::clean_job_signal() const { return clean_job_signal_.load(std::memory_order_acquire); }

}
