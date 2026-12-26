#include "cpu/randomx_engine.hpp"

#include <algorithm>
#include <atomic>
#include <cfenv>
#include <chrono>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <thread>

#include <configuration.h>
#include <randomx.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>
#include <fstream>
#include <iterator>
#endif

#include "mining/worker_group.hpp"
#include "util/cancellation.hpp"

namespace floppa {
namespace {

constexpr uint64_t kCacheBytes = static_cast<uint64_t>(RANDOMX_ARGON_MEMORY) * 1024;
constexpr unsigned long kDatasetChunkItems = 1ul << 15;

randomx_flags as_flags(int value) { return static_cast<randomx_flags>(value); }

std::string mib(uint64_t bytes) { return std::to_string((bytes + 1048575) / 1048576) + " MiB"; }

std::string hex_of(const RandomxHash& hash) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint8_t byte : hash) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 15]);
    }
    return out;
}

#if defined(__linux__)
std::string request_transparent_huge_pages(void* memory, uint64_t bytes) {
    std::ifstream file("/sys/kernel/mm/transparent_hugepage/enabled");
    const std::string mode = parse_transparent_huge_pages_mode(
        std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()));
    if (mode != "always" && mode != "madvise")
        return mode.empty() ? "transparent huge pages unavailable" : "transparent huge pages disabled by the system (" + mode + ")";
    const long page_size = sysconf(_SC_PAGESIZE);
    const uintptr_t page = page_size > 0 ? static_cast<uintptr_t>(page_size) : 4096u;
    const uintptr_t begin = (reinterpret_cast<uintptr_t>(memory) + page - 1) & ~(page - 1);
    const uintptr_t end = (reinterpret_cast<uintptr_t>(memory) + static_cast<uintptr_t>(bytes)) & ~(page - 1);
    if (end <= begin || madvise(reinterpret_cast<void*>(begin), end - begin, MADV_HUGEPAGE) != 0)
        return "transparent huge pages refused by madvise";
    return "transparent huge pages requested for the dataset (system mode: " + mode + ")";
}
#endif

}

std::string parse_transparent_huge_pages_mode(const std::string& sysfs_text) {
    const auto open = sysfs_text.find('[');
    const auto close = sysfs_text.find(']', open == std::string::npos ? 0 : open);
    if (open == std::string::npos || close == std::string::npos || close <= open + 1) return {};
    return sysfs_text.substr(open + 1, close - open - 1);
}

std::string RandomxRuntimeFlags::describe() const {
    std::string text = std::string("dataset=") + (full_dataset ? "full" : "light");
    text += jit ? (secure_jit ? " JIT=on(W^X)" : " JIT=on") : " JIT=off(interpreter)";
    text += hardware_aes ? " AES=hardware" : " AES=software";
    text += std::string(" Argon2=") + argon2;
    text += large_pages ? " large-pages=requested" : " large-pages=off";
    return text;
}

int randomx_library_recommended_flags() { return static_cast<int>(randomx_get_flags()); }

bool randomx_host_uses_x86_feature_gate() {
#if defined(_M_X64) || defined(__x86_64__)
    return true;
#else
    return false;
#endif
}

RandomxRuntimeFlags choose_randomx_flags(const CpuFeatures& features, bool x86_feature_gate,
                                         const RandomxOptions& options, int recommended) {
    RandomxRuntimeFlags result;
    result.full_dataset = options.full_dataset;
    result.jit = options.jit && (recommended & RANDOMX_FLAG_JIT) != 0;
    result.secure_jit = result.jit && options.secure_jit;
    result.hardware_aes = options.hardware_aes && (recommended & RANDOMX_FLAG_HARD_AES) != 0 &&
                          (!x86_feature_gate || features.aes);
    result.large_pages = options.large_pages;

    int argon2 = 0;
    const int library_argon2 = recommended & RANDOMX_FLAG_ARGON2;
    if (library_argon2 != 0 && x86_feature_gate) {
        if ((library_argon2 & RANDOMX_FLAG_ARGON2_AVX2) != 0 && features.avx2) {
            argon2 = RANDOMX_FLAG_ARGON2_AVX2;
            result.argon2 = "AVX2";
        } else if (features.ssse3) {
            argon2 = RANDOMX_FLAG_ARGON2_SSSE3;
            result.argon2 = "SSSE3";
        }
    }

    result.cache_flags = (result.jit ? RANDOMX_FLAG_JIT : 0) | argon2 |
                         (result.large_pages ? RANDOMX_FLAG_LARGE_PAGES : 0);
    result.vm_flags = (result.jit ? RANDOMX_FLAG_JIT : 0) | (result.secure_jit ? RANDOMX_FLAG_SECURE : 0) |
                      (result.hardware_aes ? RANDOMX_FLAG_HARD_AES : 0) |
                      (result.full_dataset ? RANDOMX_FLAG_FULL_MEM : 0) |
                      (result.large_pages ? RANDOMX_FLAG_LARGE_PAGES : 0);
    return result;
}

uint64_t randomx_required_bytes(bool full_dataset) {
    const uint64_t dataset = static_cast<uint64_t>(randomx_dataset_item_count()) * RANDOMX_DATASET_ITEM_SIZE;
    return kCacheBytes + (full_dataset ? dataset : 0);
}

void RandomxCacheDeleter::operator()(randomx_cache* cache) const { randomx_release_cache(cache); }
void RandomxDatasetDeleter::operator()(randomx_dataset* dataset) const { randomx_release_dataset(dataset); }
void RandomxVmDeleter::operator()(randomx_vm* vm) const { randomx_destroy_vm(vm); }

RandomxContext::RandomxContext(const uint8_t* key, size_t key_size, const RandomxRuntimeFlags& flags,
                               const RandomxOptions& options, Progress progress) {
    if (key == nullptr || key_size == 0 || key_size > 256) throw std::invalid_argument("RandomX key must be 1-256 bytes");
    key_.assign(key, key + key_size);
    large_pages_requested_ = flags.large_pages;

    const uint64_t required = randomx_required_bytes(flags.full_dataset);
    if (required > options.memory_budget_bytes)
        throw std::runtime_error(std::string("RandomX ") + (flags.full_dataset ? "full dataset" : "light cache") +
                                 " needs " + mib(required) +
                                 ", exceeding --cpu-memory-limit; raise the limit or select --cpu-mode light");

    throw_if_cancelled("RandomX cache allocation");
    cache_.reset(randomx_alloc_cache(as_flags(flags.cache_flags)));
    bool cache_large_pages = cache_ != nullptr && (flags.cache_flags & RANDOMX_FLAG_LARGE_PAGES) != 0;
    if (!cache_ && (flags.cache_flags & RANDOMX_FLAG_LARGE_PAGES) != 0)
        cache_.reset(randomx_alloc_cache(as_flags(flags.cache_flags & ~RANDOMX_FLAG_LARGE_PAGES)));
    if (!cache_) throw std::runtime_error("RandomX cache allocation failed (" + mib(kCacheBytes) + ", " + flags.describe() + ")");
    randomx_init_cache(cache_.get(), key_.data(), key_.size());
    throw_if_cancelled("RandomX cache initialization");
    large_pages_ = cache_large_pages;
    if (!flags.full_dataset) return;

    throw_if_cancelled("RandomX dataset allocation");
    if (flags.large_pages) dataset_.reset(randomx_alloc_dataset(RANDOMX_FLAG_LARGE_PAGES));
    large_pages_ = dataset_ != nullptr;
    if (!dataset_) dataset_.reset(randomx_alloc_dataset(RANDOMX_FLAG_DEFAULT));
    if (!dataset_) throw std::runtime_error("RandomX dataset allocation failed (" + mib(required - kCacheBytes) + ")");
#if defined(__linux__)
    if (!large_pages_ && large_pages_requested_)
        transparent_huge_pages_ = request_transparent_huge_pages(randomx_get_dataset_memory(dataset_.get()),
                                                                 required - kCacheBytes);
#endif

    const unsigned long items = randomx_dataset_item_count();
    const unsigned threads = std::max(1u, std::min(options.init_threads, 256u));
    std::atomic<unsigned long> next{0};
    std::atomic<uint64_t> done{0};
    std::atomic<bool> stop{false};
    std::exception_ptr error;
    std::mutex error_mutex;
    {
        JoiningWorkers workers([&] { stop.store(true); });
        workers.reserve(threads);
        for (unsigned t = 0; t < threads; ++t) {
            workers.emplace_back([&] {
                try {
                    while (!stop.load(std::memory_order_relaxed)) {
                        throw_if_cancelled("RandomX dataset initialization");
                        const unsigned long start = next.fetch_add(kDatasetChunkItems, std::memory_order_relaxed);
                        if (start >= items) break;
                        const unsigned long count = std::min(kDatasetChunkItems, items - start);
                        randomx_init_dataset(dataset_.get(), cache_.get(), start, count);
                        done.fetch_add(count, std::memory_order_relaxed);
                    }
                } catch (...) {
                    stop.store(true);
                    std::lock_guard<std::mutex> lock(error_mutex);
                    if (!error) error = std::current_exception();
                }
            });
        }
        auto last_progress = std::chrono::steady_clock::now() - std::chrono::seconds(1);
        while (done.load(std::memory_order_relaxed) < items && !stop.load(std::memory_order_relaxed)) {
            throw_if_cancelled("RandomX dataset initialization");
            const auto now = std::chrono::steady_clock::now();
            if (progress && now - last_progress >= std::chrono::seconds(1)) {
                progress(done.load(std::memory_order_relaxed), items);
                last_progress = now;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    }
    if (error) std::rethrow_exception(error);
    if (done.load() != items) throw std::runtime_error("RandomX dataset initialization did not complete");
    if (progress) progress(items, items);
}

uint64_t RandomxContext::memory_bytes() const { return randomx_required_bytes(dataset_ != nullptr); }

std::string RandomxContext::large_pages_status() const {
    if (large_pages_) return "active";
    if (!large_pages_requested_) return "off";
    const std::string failed = "FAILED, normal pages: " + large_pages_failure_reason();
    return transparent_huge_pages_.empty() ? failed : failed + "; " + transparent_huge_pages_;
}

std::string large_pages_failure_reason() {
#if defined(_WIN32)
    if (GetLargePageMinimum() == 0) return "this Windows system does not support large pages";
    LUID lock_memory{};
    if (!LookupPrivilegeValueW(nullptr, L"SeLockMemoryPrivilege", &lock_memory))
        return "SeLockMemoryPrivilege could not be looked up";
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return "the process token could not be queried";
    DWORD size = 0;
    GetTokenInformation(token, TokenPrivileges, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    bool held = false;
    if (size != 0 && GetTokenInformation(token, TokenPrivileges, buffer.data(), size, &size)) {
        const auto* privileges = reinterpret_cast<const TOKEN_PRIVILEGES*>(buffer.data());
        for (DWORD i = 0; i < privileges->PrivilegeCount; ++i) {
            const LUID& luid = privileges->Privileges[i].Luid;
            if (luid.LowPart == lock_memory.LowPart && luid.HighPart == lock_memory.HighPart) held = true;
        }
    }
    CloseHandle(token);
    if (!held)
        return "this account does not hold \"Lock pages in memory\" (SeLockMemoryPrivilege); an administrator can grant it "
               "(secpol.msc, User Rights Assignment), then sign out and back in";
    return "Windows refused the allocation although the right is held (not enough contiguous free memory; a reboot "
           "usually helps)";
#elif defined(__linux__)
    return "no free huge pages (reserve them with vm.nr_hugepages)";
#else
    return "the operating system refused large pages";
#endif
}

RandomxVm::RandomxVm(const RandomxContext& context, const RandomxRuntimeFlags& flags, bool force_light) {
    light_ = force_light || !context.full_dataset();
    int vm_flags = flags.vm_flags & ~RANDOMX_FLAG_FULL_MEM;
    if (!light_) vm_flags |= RANDOMX_FLAG_FULL_MEM;
    randomx_cache* cache = light_ ? context.cache_.get() : nullptr;
    randomx_dataset* dataset = light_ ? nullptr : context.dataset_.get();
    vm_.reset(randomx_create_vm(as_flags(vm_flags), cache, dataset));
    if (!vm_ && (vm_flags & RANDOMX_FLAG_LARGE_PAGES) != 0)
        vm_.reset(randomx_create_vm(as_flags(vm_flags & ~RANDOMX_FLAG_LARGE_PAGES), cache, dataset));
    if (!vm_) throw std::runtime_error("RandomX VM creation failed (" + flags.describe() + ")");
}

RandomxHash RandomxVm::hash(const uint8_t* input, size_t size) {
    if (input == nullptr && size != 0) throw std::invalid_argument("RandomX input is null");
    RandomxHash out{};
    randomx_calculate_hash(vm_.get(), input, size, out.data());
    return out;
}

namespace {

class FloatingPointStateGuard {
public:
    FloatingPointStateGuard() { std::fegetenv(&state_); }
    ~FloatingPointStateGuard() { std::fesetenv(&state_); }
    FloatingPointStateGuard(const FloatingPointStateGuard&) = delete;
    FloatingPointStateGuard& operator=(const FloatingPointStateGuard&) = delete;

private:
    std::fenv_t state_;
};

}

void RandomxVm::begin(const uint8_t* input, size_t size) {
    if (input == nullptr && size != 0) throw std::invalid_argument("RandomX input is null");
    const FloatingPointStateGuard floating_point_state;
    randomx_calculate_hash_first(vm_.get(), input, size);
}

RandomxHash RandomxVm::next(const uint8_t* next_input, size_t size) {
    if (next_input == nullptr && size != 0) throw std::invalid_argument("RandomX input is null");
    RandomxHash out{};
    const FloatingPointStateGuard floating_point_state;
    randomx_calculate_hash_next(vm_.get(), next_input, size, out.data());
    return out;
}

bool randomx_self_test(const RandomxRuntimeFlags& flags, std::string& detail) {
    static const struct { const char* input; const char* expected; } kAnswers[] = {
        {"This is a test", "639183aae1bf4c9a35884cb46b09cad9175f04efd7684e7262a0ac1c2f0b4e3f"},
        {"Lorem ipsum dolor sit amet", "300a0adb47603dedb42228ccb2b211104f4da45af709cd7547cd049e9489c969"},
        {"sed do eiusmod tempor incididunt ut labore et dolore magna aliqua",
         "c36d4ed4191e617309867ed66a443be4075014e2b061bcdaf9ce7b721d2b77a8"},
    };
    static const char kKey[] = "test key 000";
    try {
        RandomxRuntimeFlags light = flags;
        light.full_dataset = false;
        light.vm_flags &= ~RANDOMX_FLAG_FULL_MEM;
        RandomxOptions options;
        options.full_dataset = false;
        options.memory_budget_bytes = randomx_required_bytes(false);
        const RandomxContext context(reinterpret_cast<const uint8_t*>(kKey), sizeof(kKey) - 1, light, options);
        RandomxVm vm(context, light, true);
        for (const auto& answer : kAnswers) {
            const std::string input(answer.input);
            const std::string actual = hex_of(vm.hash(reinterpret_cast<const uint8_t*>(input.data()), input.size()));
            if (actual != answer.expected) {
                detail = "RandomX reference vector mismatch for \"" + input + "\": got " + actual + ", expected " +
                         answer.expected + " (" + flags.describe() + ")";
                return false;
            }
        }
        detail = "3/3 RandomX rx/0 reference vectors passed (" + light.describe() + ")";
        return true;
    } catch (const OperationCancelled&) {
        throw;
    } catch (const std::exception& e) {
        detail = std::string("RandomX self-test could not run: ") + e.what();
        return false;
    }
}

}
