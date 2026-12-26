#include "android/miner_controller.hpp"

#include <algorithm>
#include <exception>

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "crypto/verushash.hpp"
#include "mining/btc_session.hpp"
#include "mining/randomx_session.hpp"
#include "mining/verus_session.hpp"
#include "util/cancellation.hpp"
#include "util/console_output.hpp"

namespace floppa::android {

MinerController& MinerController::instance() {
    static MinerController controller;
    return controller;
}

MinerController::~MinerController() { stop(); }

bool MinerController::start(const StartRequest& request, std::string& error) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    if (running_.load()) {
        error = "a mining session is already running";
        return false;
    }
    if (thread_.joinable()) thread_.join();
    stats_.reset();
    stop_.store(false);
    exit_code_.store(0);
    active_threads_.store(std::max(1u, request.threads));
    set_cancellation_source(&stop_);
    verushash_set_hardware_allowed(request.allow_verus_hardware);
    running_.store(true);
    auto session = [this, request] {
        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 0);
        int code = 1;
        try {
            if (request.algorithm == Algorithm::RandomX) {
                RandomxSessionConfig config;
                config.label = request.label;
                config.endpoints = request.endpoints;
                config.login = request.login;
                config.password = request.password;
                config.threads = request.threads;
                config.active_threads = &active_threads_;
                config.memory_budget_bytes = request.memory_budget_bytes;
                config.allow_jit = request.allow_jit;
                config.allow_hardware_aes = request.allow_hardware_aes;
                config.background_priority = !request.performance;
                config.dataset = request.dataset == 1   ? DatasetPolicy::Full
                                 : request.dataset == 2 ? DatasetPolicy::Light
                                                        : DatasetPolicy::Auto;
                config.stats = &stats_;
                code = run_randomx_pool_session(config, stop_);
            } else if (request.algorithm == Algorithm::Sha256d) {
                BtcSessionConfig config;
                config.label = request.label;
                config.endpoints = request.endpoints;
                config.login = request.login;
                config.password = request.password;
                config.threads = request.threads;
                config.active_threads = &active_threads_;
                config.background_priority = !request.performance;
                config.allow_hardware = request.allow_sha256_hardware;
                config.stats = &stats_;
                code = run_btc_pool_session(config, stop_);
            } else {
                VerusSessionConfig config;
                config.label = request.label;
                config.endpoints = request.endpoints;
                config.login = request.login;
                config.password = request.password;
                config.threads = request.threads;
                config.active_threads = &active_threads_;
                config.background_priority = !request.performance;
                config.stats = &stats_;
                code = run_verus_pool_session(config, stop_);
            }
        } catch (const std::exception& e) {
            stats_.set_error(e.what());
            stats_.set_phase(SessionPhase::Failed);
            ConsoleOutput::instance().log_error(std::string("session ended: ") + e.what());
        } catch (...) {
            stats_.set_error("unknown native error");
            stats_.set_phase(SessionPhase::Failed);
        }
        exit_code_.store(code);
        running_.store(false);
    };
    try {
        thread_ = std::thread(std::move(session));
    } catch (const std::exception& e) {
        running_.store(false);
        set_cancellation_source(nullptr);
        error = std::string("could not start the mining thread: ") + e.what();
        return false;
    }
    return true;
}

void MinerController::stop() {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    stop_.store(true);
    if (thread_.joinable()) thread_.join();
    set_cancellation_source(nullptr);
    running_.store(false);
}

void MinerController::set_active_threads(unsigned threads) {
    active_threads_.store(std::max(1u, threads));
    stats_.threads_active.store(std::min(std::max(1u, threads), stats_.threads_configured.load()));
}

}
