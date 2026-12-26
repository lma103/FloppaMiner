#include "android/jni_transport.hpp"

#include <algorithm>

#include "android/jni_env.hpp"

namespace floppa::android {
namespace {

struct Methods {
    jclass cls = nullptr;
    jmethodID reserve = nullptr;
    jmethodID open = nullptr;
    jmethodID read = nullptr;
    jmethodID write = nullptr;
    jmethodID abort = nullptr;
    jmethodID release = nullptr;
};

Methods g_methods;

class JniTransport final : public TransportBackend {
public:
    int64_t reserve() override {
        JNIEnv* env = current_env();
        if (env == nullptr) return -1;
        const jlong id = env->CallStaticLongMethod(g_methods.cls, g_methods.reserve);
        if (!take_exception(env).empty()) return -1;
        return id;
    }

    std::string open(int64_t id, const std::string& host, uint16_t port, bool tls, int timeout_ms) override {
        JNIEnv* env = current_env();
        if (env == nullptr) return "no Java environment for the network thread";
        if (id < 0) return "transport id unavailable";
        jstring jhost = env->NewStringUTF(host.c_str());
        if (jhost == nullptr) {
            take_exception(env);
            return "host name could not be passed to Java";
        }
        auto result = static_cast<jstring>(env->CallStaticObjectMethod(
            g_methods.cls, g_methods.open, static_cast<jlong>(id), jhost, static_cast<jint>(port),
            static_cast<jboolean>(tls), static_cast<jint>(timeout_ms)));
        env->DeleteLocalRef(jhost);
        const std::string exception = take_exception(env);
        if (!exception.empty()) return "connect failed: " + exception;
        if (result == nullptr) return {};
        std::string error = to_std_string(env, result);
        env->DeleteLocalRef(result);
        return error.empty() ? std::string("connect failed") : error;
    }

    int read(int64_t id, char* buf, int capacity, int timeout_ms) override {
        JNIEnv* env = current_env();
        if (env == nullptr || capacity <= 0) return kReadClosed;
        jbyteArray array = env->NewByteArray(capacity);
        if (array == nullptr) {
            take_exception(env);
            return kReadClosed;
        }
        const jint n = env->CallStaticIntMethod(g_methods.cls, g_methods.read, static_cast<jlong>(id), array,
                                                static_cast<jint>(timeout_ms));
        int result = kReadClosed;
        if (take_exception(env).empty()) {
            if (n > 0 && n <= capacity) {
                env->GetByteArrayRegion(array, 0, n, reinterpret_cast<jbyte*>(buf));
                result = take_exception(env).empty() ? n : kReadClosed;
            } else if (n == 0) {
                result = kReadTimeout;
            }
        }
        env->DeleteLocalRef(array);
        return result;
    }

    bool write(int64_t id, const char* data, size_t size, std::string& error) override {
        JNIEnv* env = current_env();
        if (env == nullptr) {
            error = "no Java environment for this thread";
            return false;
        }
        if (size > (1u << 20)) {
            error = "message too large";
            return false;
        }
        jbyteArray array = env->NewByteArray(static_cast<jsize>(size));
        if (array == nullptr) {
            take_exception(env);
            error = "out of memory";
            return false;
        }
        env->SetByteArrayRegion(array, 0, static_cast<jsize>(size), reinterpret_cast<const jbyte*>(data));
        auto result = static_cast<jstring>(
            env->CallStaticObjectMethod(g_methods.cls, g_methods.write, static_cast<jlong>(id), array));
        env->DeleteLocalRef(array);
        const std::string exception = take_exception(env);
        if (!exception.empty()) {
            error = exception;
            return false;
        }
        if (result == nullptr) return true;
        error = to_std_string(env, result);
        env->DeleteLocalRef(result);
        return false;
    }

    void abort(int64_t id) override { call_void(g_methods.abort, id); }
    void release(int64_t id) override { call_void(g_methods.release, id); }

private:
    static void call_void(jmethodID method, int64_t id) {
        JNIEnv* env = current_env();
        if (env == nullptr || id < 0) return;
        env->CallStaticVoidMethod(g_methods.cls, method, static_cast<jlong>(id));
        take_exception(env);
    }
};

JniTransport g_transport;

}

bool install_jni_transport(JNIEnv* env) {
    jclass local = env->FindClass("com/floppaminer/android/PoolTransport");
    if (local == nullptr) {
        take_exception(env);
        return false;
    }
    g_methods.cls = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);
    g_methods.reserve = env->GetStaticMethodID(g_methods.cls, "reserve", "()J");
    g_methods.open = env->GetStaticMethodID(g_methods.cls, "open", "(JLjava/lang/String;IZI)Ljava/lang/String;");
    g_methods.read = env->GetStaticMethodID(g_methods.cls, "read", "(J[BI)I");
    g_methods.write = env->GetStaticMethodID(g_methods.cls, "write", "(J[B)Ljava/lang/String;");
    g_methods.abort = env->GetStaticMethodID(g_methods.cls, "abort", "(J)V");
    g_methods.release = env->GetStaticMethodID(g_methods.cls, "release", "(J)V");
    if (!take_exception(env).empty() || !g_methods.reserve || !g_methods.open || !g_methods.read || !g_methods.write ||
        !g_methods.abort || !g_methods.release)
        return false;
    set_transport_backend(&g_transport);
    return true;
}

}
