#pragma once

#if defined(_M_X64) || defined(__x86_64__) || defined(__amd64__)
#define FLOPPA_ARCH_X86_64 1
#define FLOPPA_ARCH_NAME "x86-64"
#elif defined(_M_IX86) || defined(__i386__) || defined(__i386)
#define FLOPPA_ARCH_X86 1
#define FLOPPA_ARCH_NAME "x86"
#elif defined(_M_ARM64) || defined(__aarch64__)
#define FLOPPA_ARCH_ARM64 1
#define FLOPPA_ARCH_NAME "arm64"
#elif defined(_M_ARM) || defined(__arm__)
#define FLOPPA_ARCH_ARM32 1
#define FLOPPA_ARCH_NAME "arm"
#else
#define FLOPPA_ARCH_UNKNOWN 1
#define FLOPPA_ARCH_NAME "unknown"
#endif

#if defined(FLOPPA_ARCH_X86_64) || defined(FLOPPA_ARCH_X86)
#define FLOPPA_ARCH_X86_FAMILY 1
#endif

#if defined(_WIN32)
#define FLOPPA_OS_NAME "windows"
#elif defined(__ANDROID__)
#define FLOPPA_OS_NAME "android"
#elif defined(__linux__)
#define FLOPPA_OS_NAME "linux"
#elif defined(__APPLE__)
#define FLOPPA_OS_NAME "macos"
#else
#define FLOPPA_OS_NAME "unknown"
#endif

#if defined(FLOPPA_ARCH_ARM64) && !defined(_MSC_VER)
#if defined(__clang__)
#define FLOPPA_ARM_CRYPTO_TARGET __attribute__((target("aes,sha2")))
#else
#define FLOPPA_ARM_CRYPTO_TARGET __attribute__((target("+crypto")))
#endif
#else
#define FLOPPA_ARM_CRYPTO_TARGET
#endif

namespace floppa {

constexpr const char* build_architecture() { return FLOPPA_ARCH_NAME; }
constexpr const char* build_operating_system() { return FLOPPA_OS_NAME; }
constexpr unsigned build_pointer_bits() { return static_cast<unsigned>(sizeof(void*) * 8); }

}
