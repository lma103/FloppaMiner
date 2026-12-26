#include "android/jni_env.hpp"

#include <atomic>

namespace floppa::android {
namespace {

std::atomic<JavaVM*> g_vm{nullptr};

struct AttachGuard {
    bool attached = false;
    ~AttachGuard() {
        if (!attached) return;
        if (JavaVM* vm = g_vm.load()) vm->DetachCurrentThread();
    }
};

thread_local AttachGuard t_guard;

}

void set_java_vm(JavaVM* vm) { g_vm.store(vm); }

JNIEnv* current_env() {
    JavaVM* vm = g_vm.load();
    if (vm == nullptr) return nullptr;
    JNIEnv* env = nullptr;
    const jint state = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (state == JNI_OK) return env;
    if (state != JNI_EDETACHED) return nullptr;
    JavaVMAttachArgs args{JNI_VERSION_1_6, const_cast<char*>("floppa-native"), nullptr};
    if (vm->AttachCurrentThread(&env, &args) != JNI_OK) return nullptr;
    t_guard.attached = true;
    return env;
}

std::string take_exception(JNIEnv* env) {
    if (env == nullptr || !env->ExceptionCheck()) return {};
    jthrowable error = env->ExceptionOccurred();
    env->ExceptionClear();
    std::string message = "Java exception";
    if (error != nullptr) {
        jclass throwable = env->FindClass("java/lang/Throwable");
        jmethodID to_string = throwable ? env->GetMethodID(throwable, "toString", "()Ljava/lang/String;") : nullptr;
        if (to_string != nullptr) {
            auto text = static_cast<jstring>(env->CallObjectMethod(error, to_string));
            if (!env->ExceptionCheck() && text != nullptr) message = to_std_string(env, text);
            env->ExceptionClear();
            if (text != nullptr) env->DeleteLocalRef(text);
        }
        if (throwable != nullptr) env->DeleteLocalRef(throwable);
        env->DeleteLocalRef(error);
    }
    return message;
}

std::string to_std_string(JNIEnv* env, jstring value) {
    if (env == nullptr || value == nullptr) return {};
    const char* chars = env->GetStringUTFChars(value, nullptr);
    if (chars == nullptr) return {};
    std::string out(chars);
    env->ReleaseStringUTFChars(value, chars);
    return out;
}

}
