#pragma once

#include <jni.h>

#include "android/transport.hpp"

namespace floppa::android {

bool install_jni_transport(JNIEnv* env);

}
