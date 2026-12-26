#pragma once

#include <jni.h>

#include <string>

namespace floppa::android {

void set_java_vm(JavaVM* vm);
JNIEnv* current_env();

std::string take_exception(JNIEnv* env);

std::string to_std_string(JNIEnv* env, jstring value);

}
