#include "cpu_miner.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include "crypto/etchash.hpp"
#include "util/cancellation.hpp"

namespace floppa {

EthashCpuMiner::EthashCpuMiner(Algo algorithm, const EpochContext& context, bool full,
                             unsigned build_threads, uint64_t memory_budget, Progress progress)
    : algorithm_(algorithm_for(algorithm)), context_(context) {
    if (algorithm_.metadata.family != AlgoFamily::Ethash || !algorithm_.reference_hash)
        throw std::invalid_argument("EthashCpuMiner requires an Ethash-family algorithm");
    if (context.light_cache.empty() || context.full_dataset_num_items < 2 || context.l1_cache.empty())
        throw std::invalid_argument("CPU miner requires a complete epoch context");
    if (!full) return;
    const uint64_t count = static_cast<uint64_t>(context.full_dataset_num_items) * 2;
    const uint64_t required = count * sizeof(Hash512);
    if (required > memory_budget || required > std::numeric_limits<size_t>::max())
        throw std::runtime_error("CPU dataset needs " + std::to_string((required + 1048575) / 1048576) +
                                 " MiB, exceeding --cpu-memory-limit; select light mode or raise the explicit budget");
    throw_if_cancelled("CPU dataset allocation");
    dataset_.resize(static_cast<size_t>(count));
    const unsigned threads = std::max(1u, std::min(1024u, build_threads));
    std::atomic<uint64_t> next{0}, complete{0};
    std::atomic<unsigned> active{0};
    std::atomic<bool> failed{false};
    std::exception_ptr error;
    std::mutex error_mutex;
    std::vector<std::thread> builders;
    builders.reserve(threads);
    const auto join = [&] { for (auto& thread : builders) if (thread.joinable()) thread.join(); };
    try {
        for (unsigned t = 0; t < threads; ++t) {
            active.fetch_add(1, std::memory_order_relaxed);
            try {
                builders.emplace_back([&] {
                    try {
                        constexpr uint64_t batch = 64;
                        while (!failed.load(std::memory_order_relaxed)) {
                            throw_if_cancelled("CPU dataset generation");
                            const uint64_t begin = next.fetch_add(batch, std::memory_order_relaxed);
                            if (begin >= count) break;
                            const uint64_t end = std::min(count, begin + batch);
                            for (uint64_t i = begin; i < end; ++i)
                                dataset_[static_cast<size_t>(i)] = calculate_dataset_item_512(context, static_cast<int64_t>(i), algorithm_.metadata.dataset_parents);
                            complete.fetch_add(end - begin, std::memory_order_relaxed);
                        }
                    } catch (...) {
                        failed.store(true, std::memory_order_relaxed);
                        std::lock_guard<std::mutex> lock(error_mutex);
                        if (!error) error = std::current_exception();
                    }
                    active.fetch_sub(1, std::memory_order_release);
                });
            } catch (...) { active.fetch_sub(1, std::memory_order_relaxed); throw; }
        }
        auto last_progress = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        while (active.load(std::memory_order_acquire)) {
            const auto now = std::chrono::steady_clock::now();
            if (progress && now - last_progress >= std::chrono::seconds(1)) {
                progress(complete.load(std::memory_order_relaxed), count);
                last_progress = now;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        join();
        if (error) std::rethrow_exception(error);
        if (progress) progress(count, count);
    } catch (...) { failed.store(true, std::memory_order_relaxed); join(); throw; }
}

ProgpowResult EthashCpuMiner::hash(int height, const Hash256& header, uint64_t nonce) const {
    if (dataset_.empty()) return algorithm_.reference_hash(context_, height, header, nonce);
    if (algorithm_.metadata.legacy_id == Algo::KawPow) return progpow_hash_full(context_, height, header, nonce, dataset_);
    if (algorithm_.metadata.legacy_id == Algo::FiroPow) return firopow_hash_full(context_, height, header, nonce, dataset_);
    if (algorithm_.metadata.legacy_id == Algo::EvrProgPow) return evrprogpow_hash_full(context_, height, header, nonce, dataset_);
    return etchash_hash_full(context_, header, nonce, dataset_);
}

uint64_t EthashCpuMiner::memory_bytes() const {
    return static_cast<uint64_t>(dataset_.size()) * sizeof(Hash512) +
           static_cast<uint64_t>(context_.light_cache.size()) * sizeof(Hash512) +
           static_cast<uint64_t>(context_.l1_cache.size()) * sizeof(uint32_t);
}
}
