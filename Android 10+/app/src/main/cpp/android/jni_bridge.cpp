#include <jni.h>

#include <randomx.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "android/jni_env.hpp"
#include "android/jni_transport.hpp"
#include "android/log_ring.hpp"
#include "android/miner_controller.hpp"
#include "cpu/cpu_info.hpp"
#include "cpu/randomx_engine.hpp"
#include "crypto/sha256d_scan.hpp"
#include "crypto/verushash.hpp"
#include "util/log_masking.hpp"

namespace {

using floppa::android::LogLevel;
using floppa::android::LogRing;
using floppa::android::MinerController;
using floppa::android::to_std_string;

constexpr size_t kMaxEndpoints = 8;
constexpr size_t kMaxHostLength = 253;
constexpr size_t kMaxLoginLength = 256;
constexpr size_t kMaxPasswordLength = 128;
constexpr int kMaxThreads = 64;

bool printable_ascii(const std::string& value, bool allow_space) {
    for (unsigned char c : value) {
        if (c < 0x20 || c > 0x7e) return false;
        if (!allow_space && c == ' ') return false;
    }
    return true;
}

bool valid_host(const std::string& host) {
    if (host.empty() || host.size() > kMaxHostLength) return false;
    for (unsigned char c : host) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '-' || c == ':';
        if (!ok) return false;
    }
    return true;
}

std::string to_modified_utf8(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    const auto* p = reinterpret_cast<const unsigned char*>(text.data());
    const size_t n = text.size();
    for (size_t i = 0; i < n;) {
        const unsigned char c = p[i];
        if (c >= 0x01 && c < 0x80) {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        const auto cont = [&](size_t k) { return i + k < n && (p[i + k] & 0xc0) == 0x80; };
        if (c >= 0xc2 && c <= 0xdf && cont(1)) {
            out.append(text, i, 2);
            i += 2;
            continue;
        }
        if (c >= 0xe0 && c <= 0xef && cont(1) && cont(2)) {
            const unsigned code = ((c & 0x0fu) << 12) | ((p[i + 1] & 0x3fu) << 6) | (p[i + 2] & 0x3fu);
            if (code >= 0x800 && (code < 0xd800 || code > 0xdfff)) {
                out.append(text, i, 3);
                i += 3;
                continue;
            }
        }
        out.push_back('?');
        ++i;
    }
    return out;
}

jstring new_string(JNIEnv* env, const std::string& text) { return env->NewStringUTF(to_modified_utf8(text).c_str()); }

jobjectArray string_array(JNIEnv* env, const std::vector<std::string>& values) {
    jclass string_class = env->FindClass("java/lang/String");
    if (string_class == nullptr) return nullptr;
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(values.size()), string_class, nullptr);
    env->DeleteLocalRef(string_class);
    if (array == nullptr) return nullptr;
    for (size_t i = 0; i < values.size(); ++i) {
        jstring s = new_string(env, values[i]);
        if (s == nullptr) return array;
        env->SetObjectArrayElement(array, static_cast<jsize>(i), s);
        env->DeleteLocalRef(s);
    }
    return array;
}

}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    floppa::android::set_java_vm(vm);
    if (!floppa::android::install_jni_transport(env)) return JNI_ERR;
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT jstring JNICALL Java_com_floppaminer_android_NativeBridge_nativeInit(JNIEnv* env, jclass) {
    const floppa::CpuInfo cpu = floppa::detect_cpu();
    const int rx = floppa::randomx_library_recommended_flags();
    std::string text = floppa::describe_cpu(cpu);
    text += std::string("\nRandomX: JIT ") + ((rx & RANDOMX_FLAG_JIT) ? "available" : "unavailable") + ", AES " +
            ((rx & RANDOMX_FLAG_HARD_AES) ? "hardware" : "software");
    text += std::string("\nVerusHash: ") +
            (floppa::verushash_arm_hwcap() ? "ARMv8 AES/PMULL present (checked against portable at start)"
                                           : "portable (no ARMv8 AES/PMULL)");
    text += std::string("\nSHA-256d: ") + floppa::sha256d_scan_implementation();
    return new_string(env, text);
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_floppaminer_android_NativeBridge_nativeVerusHwcap(JNIEnv*, jclass) {
    return floppa::verushash_arm_hwcap() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_floppaminer_android_NativeBridge_nativeClearLog(JNIEnv*, jclass) {
    LogRing::instance().clear();
}

extern "C" JNIEXPORT jint JNICALL Java_com_floppaminer_android_NativeBridge_nativeCpuCount(JNIEnv*, jclass) {
    return static_cast<jint>(floppa::detect_cpu().logical_cores);
}

extern "C" JNIEXPORT jint JNICALL Java_com_floppaminer_android_NativeBridge_nativeFastCpuCount(JNIEnv*, jclass) {
    return static_cast<jint>(floppa::detect_cpu().fast_cores);
}

extern "C" JNIEXPORT jstring JNICALL Java_com_floppaminer_android_NativeBridge_nativeStartMining(
    JNIEnv* env, jclass, jstring algo, jstring label, jobjectArray hosts, jintArray ports, jbooleanArray tls, jstring login,
    jstring password, jint threads, jint dataset, jlong memory_budget_mb, jboolean allow_jit, jboolean allow_hw_aes,
    jboolean allow_verus_hw, jboolean performance) {
    floppa::android::StartRequest request;
    const std::string algorithm = to_std_string(env, algo);
    if (algorithm == "randomx")
        request.algorithm = floppa::android::Algorithm::RandomX;
    else if (algorithm == "verushash")
        request.algorithm = floppa::android::Algorithm::VerusHash;
    else if (algorithm == "sha256")
        request.algorithm = floppa::android::Algorithm::Sha256d;
    else
        return new_string(env, "unsupported algorithm");

    request.label = to_std_string(env, label);
    if (request.label.empty() || request.label.size() > 12 || !printable_ascii(request.label, false))
        return new_string(env, "invalid coin label");

    if (hosts == nullptr || ports == nullptr || tls == nullptr) return new_string(env, "no pool configured");
    const jsize count = env->GetArrayLength(hosts);
    if (count < 1 || static_cast<size_t>(count) > kMaxEndpoints || env->GetArrayLength(ports) != count ||
        env->GetArrayLength(tls) != count)
        return new_string(env, "invalid pool list");
    std::vector<jint> port_values(static_cast<size_t>(count));
    std::vector<jboolean> tls_values(static_cast<size_t>(count));
    env->GetIntArrayRegion(ports, 0, count, port_values.data());
    env->GetBooleanArrayRegion(tls, 0, count, tls_values.data());
    for (jsize i = 0; i < count; ++i) {
        auto host_object = static_cast<jstring>(env->GetObjectArrayElement(hosts, i));
        floppa::StratumEndpoint endpoint;
        endpoint.host = to_std_string(env, host_object);
        if (host_object != nullptr) env->DeleteLocalRef(host_object);
        const jint port = port_values[static_cast<size_t>(i)];
        if (!valid_host(endpoint.host) || port < 1 || port > 65535) return new_string(env, "invalid pool address");
        endpoint.port = static_cast<uint16_t>(port);
        endpoint.use_tls = tls_values[static_cast<size_t>(i)] == JNI_TRUE;
        request.endpoints.push_back(endpoint);
    }

    request.login = to_std_string(env, login);
    request.password = to_std_string(env, password);
    if (request.login.empty() || request.login.size() > kMaxLoginLength || !printable_ascii(request.login, false))
        return new_string(env, "Invalid wallet address");
    if (request.password.size() > kMaxPasswordLength || !printable_ascii(request.password, false))
        return new_string(env, "invalid pool password / worker");
    if (threads < 1 || threads > kMaxThreads) return new_string(env, "invalid thread count");
    request.threads = static_cast<unsigned>(threads);
    if (dataset < 0 || dataset > 2) return new_string(env, "invalid dataset mode");
    request.dataset = dataset;
    if (memory_budget_mb < 0 || memory_budget_mb > (1ll << 24)) return new_string(env, "invalid memory budget");
    request.memory_budget_bytes = static_cast<uint64_t>(memory_budget_mb) << 20;
    request.allow_jit = allow_jit == JNI_TRUE;
    request.allow_hardware_aes = allow_hw_aes == JNI_TRUE;
    request.allow_verus_hardware = allow_verus_hw == JNI_TRUE;
    request.performance = performance == JNI_TRUE;

    LogRing::instance().push(LogLevel::Info, "login " + floppa::mask_for_log(request.login) + " on " +
                                                 request.endpoints.front().host + ":" +
                                                 std::to_string(request.endpoints.front().port) +
                                                 (request.endpoints.front().use_tls ? " (TLS)" : ""));
    std::string error;
    if (!MinerController::instance().start(request, error)) return new_string(env, error);
    return nullptr;
}

extern "C" JNIEXPORT void JNICALL Java_com_floppaminer_android_NativeBridge_nativeStopMining(JNIEnv*, jclass) {
    MinerController::instance().stop();
}

extern "C" JNIEXPORT void JNICALL Java_com_floppaminer_android_NativeBridge_nativeSetThreads(JNIEnv*, jclass, jint threads) {
    if (threads < 1 || threads > kMaxThreads) return;
    MinerController::instance().set_active_threads(static_cast<unsigned>(threads));
}

namespace {
constexpr jsize kStatsCount = 16;

void read_stats(double (&values)[kStatsCount]) {
    MinerController& controller = MinerController::instance();
    floppa::SessionStats& s = controller.stats();
    const int64_t since = s.mining_since_ms.load();
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    const double read[kStatsCount] = {
        static_cast<double>(s.phase.load()),
        s.hashrate_10s.load(),
        s.hashrate_avg.load(),
        static_cast<double>(s.total_hashes.load()),
        static_cast<double>(s.accepted.load()),
        static_cast<double>(s.rejected.load()),
        static_cast<double>(s.stale.load()),
        static_cast<double>(s.submitted.load()),
        s.connected.load() ? 1.0 : 0.0,
        static_cast<double>(s.threads_active.load()),
        static_cast<double>(s.threads_configured.load()),
        s.difficulty.load(),
        static_cast<double>(s.dataset.load()),
        since > 0 ? static_cast<double>(now - since) / 1000.0 : 0.0,
        controller.running() ? 1.0 : 0.0,
        static_cast<double>(controller.exit_code()),
    };
    for (jsize i = 0; i < kStatsCount; ++i) values[i] = read[i];
}
}

extern "C" JNIEXPORT jdoubleArray JNICALL Java_com_floppaminer_android_NativeBridge_nativeGetStats(JNIEnv* env, jclass) {
    double values[kStatsCount];
    read_stats(values);
    jdoubleArray array = env->NewDoubleArray(kStatsCount);
    if (array != nullptr) env->SetDoubleArrayRegion(array, 0, kStatsCount, values);
    return array;
}

extern "C" JNIEXPORT void JNICALL Java_com_floppaminer_android_NativeBridge_nativeReadStats(JNIEnv* env, jclass,
                                                                                          jdoubleArray out) {
    if (out == nullptr) return;
    double values[kStatsCount];
    read_stats(values);
    const jsize n = std::min(kStatsCount, env->GetArrayLength(out));
    env->SetDoubleArrayRegion(out, 0, n, values);
}

extern "C" JNIEXPORT jlong JNICALL Java_com_floppaminer_android_NativeBridge_nativeLogSeq(JNIEnv*, jclass) {
    return static_cast<jlong>(LogRing::instance().newest());
}

extern "C" JNIEXPORT void JNICALL Java_com_floppaminer_android_NativeBridge_nativeSetVerboseLogcat(JNIEnv*, jclass,
                                                                                                 jboolean verbose) {
    LogRing::instance().set_verbose_logcat(verbose == JNI_TRUE);
}

extern "C" JNIEXPORT jobjectArray JNICALL Java_com_floppaminer_android_NativeBridge_nativeGetText(JNIEnv* env, jclass) {
    floppa::SessionStats& s = MinerController::instance().stats();
    return string_array(env, {s.engine_text(), s.pool_text(), s.error_text()});
}

extern "C" JNIEXPORT jobjectArray JNICALL Java_com_floppaminer_android_NativeBridge_nativeGetLogs(JNIEnv* env, jclass,
                                                                                              jlong after) {
    uint64_t last = after > 0 ? static_cast<uint64_t>(after) : 0;
    std::vector<std::string> lines = LogRing::instance().since(last, 400, last);
    lines.insert(lines.begin(), std::to_string(last));
    return string_array(env, lines);
}

extern "C" JNIEXPORT void JNICALL Java_com_floppaminer_android_NativeBridge_nativeLog(JNIEnv* env, jclass, jint level,
                                                                                    jstring text) {
    const std::string message = to_std_string(env, text);
    const LogLevel l = level == 2 ? LogLevel::Error : level == 1 ? LogLevel::Warn : level == 3 ? LogLevel::Good : LogLevel::Info;
    LogRing::instance().push(l, message.size() > 1000 ? message.substr(0, 1000) : message);
}

extern "C" JNIEXPORT void JNICALL Java_com_floppaminer_android_NativeBridge_nativeShutdown(JNIEnv*, jclass) {
    MinerController::instance().stop();
}

extern "C" JNIEXPORT jstring JNICALL Java_com_floppaminer_android_NativeBridge_nativeProbe(JNIEnv* env, jclass, jint kind) {
    std::string detail;
    bool ok = false;
    if (kind >= 0 && kind <= 2) {
        floppa::RandomxOptions options;
        options.full_dataset = false;
        options.large_pages = false;
        options.jit = kind == 0;
        options.hardware_aes = kind != 2;
        options.memory_budget_bytes = floppa::randomx_required_bytes(false);
        const floppa::CpuInfo cpu = floppa::detect_cpu();
        const floppa::RandomxRuntimeFlags flags = floppa::choose_randomx_flags(
            cpu.features, floppa::randomx_host_uses_x86_feature_gate(), options, floppa::randomx_library_recommended_flags());
        ok = floppa::randomx_self_test(flags, detail);
    } else if (kind == 3 || kind == 4) {
        if (kind == 4) floppa::verushash_set_hardware_allowed(false);
        const bool hardware = floppa::verushash_simd_supported();
        ok = floppa::verushash_self_test(detail);
        floppa::VerusHasherV2_2 hasher;
        detail += std::string(" (") + hasher.implementation_name() + ")";
        if (kind == 3 && !hardware) {
            ok = false;
            detail = floppa::verushash_arm_hwcap() ? "ARMv8 AES/PMULL present but differs from the portable code"
                                                   : "no ARMv8 AES/PMULL on this CPU";
        }
    } else {
        detail = "unknown probe";
    }
    return new_string(env, std::string(ok ? "PASS " : "FAIL ") + detail);
}
