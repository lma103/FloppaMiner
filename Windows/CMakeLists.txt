cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    if(DEFINED ENV{VCPKG_ROOT} AND EXISTS "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
        set(CMAKE_TOOLCHAIN_FILE "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake"
            CACHE STRING "vcpkg toolchain (auto-detected from VCPKG_ROOT)")
    elseif(WIN32 AND EXISTS "C:/vcpkg/scripts/buildsystems/vcpkg.cmake")
        set(CMAKE_TOOLCHAIN_FILE "C:/vcpkg/scripts/buildsystems/vcpkg.cmake"
            CACHE STRING "vcpkg toolchain (auto-detected at C:/vcpkg)")
    endif()
endif()

if(WIN32 AND NOT DEFINED VCPKG_TARGET_TRIPLET)
    if(CMAKE_GENERATOR_PLATFORM MATCHES "^(Win32|x86)$")
        set(_floppa_vcpkg_triplet "x86-windows-static")
    elseif(CMAKE_GENERATOR_PLATFORM MATCHES "^(ARM64|arm64)$")
        set(_floppa_vcpkg_triplet "arm64-windows-static")
    else()
        set(_floppa_vcpkg_triplet "x64-windows-static")
    endif()
    set(VCPKG_TARGET_TRIPLET "${_floppa_vcpkg_triplet}" CACHE STRING "vcpkg triplet (static CRT, matches CMAKE_MSVC_RUNTIME_LIBRARY)")
endif()

project(FloppaMiner VERSION 0.2.0 LANGUAGES CXX)

configure_file(src/version.hpp.in "${CMAKE_BINARY_DIR}/generated/floppa/version.hpp" @ONLY)
add_library(floppa_version INTERFACE)
target_include_directories(floppa_version INTERFACE "${CMAKE_BINARY_DIR}/generated/floppa")

set(CMAKE_CUDA_RUNTIME_LIBRARY Static)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(_floppa_arch_hint "${CMAKE_SYSTEM_PROCESSOR}")
if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
    set(_floppa_arch_hint "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
endif()
string(TOLOWER "${_floppa_arch_hint}" _floppa_arch_hint)
if(_floppa_arch_hint MATCHES "^(x86_64|x86-64|amd64|x64)$")
    set(FLOPPA_TARGET_ARCH amd64)
elseif(_floppa_arch_hint MATCHES "^(i[3-6]86|x86)$")
    set(FLOPPA_TARGET_ARCH x86)
elseif(_floppa_arch_hint MATCHES "^(aarch64|arm64|armv8-a|armv8)$")
    set(FLOPPA_TARGET_ARCH arm64)
elseif(_floppa_arch_hint MATCHES "^arm")
    set(FLOPPA_TARGET_ARCH arm32)
elseif(_floppa_arch_hint STREQUAL "riscv64")
    set(FLOPPA_TARGET_ARCH riscv64)
else()
    set(FLOPPA_TARGET_ARCH unknown)
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    if(FLOPPA_TARGET_ARCH STREQUAL "amd64")
        set(FLOPPA_TARGET_ARCH x86)
    elseif(FLOPPA_TARGET_ARCH STREQUAL "arm64")
        set(FLOPPA_TARGET_ARCH arm32)
    endif()
endif()
if(FLOPPA_TARGET_ARCH STREQUAL "unknown")
    message(WARNING "Unrecognised target processor '${_floppa_arch_hint}'; only portable code paths are used")
endif()
set(FLOPPA_BUILDINFO_TARGET "${CMAKE_SYSTEM_NAME}/${FLOPPA_TARGET_ARCH} (${CMAKE_SIZEOF_VOID_P}-byte pointers), ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "Target: ${FLOPPA_BUILDINFO_TARGET}")

set(FLOPPA_SANITIZER "none" CACHE STRING "Runtime checks: none, address, or thread")
set_property(CACHE FLOPPA_SANITIZER PROPERTY STRINGS none address thread)
if(FLOPPA_SANITIZER STREQUAL "address")
    if(MSVC)
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/fsanitize=address>)
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Zi>)
        add_link_options($<$<LINK_LANGUAGE:CXX>:/INCREMENTAL:NO>)
        add_link_options($<$<LINK_LANGUAGE:CXX>:/DEBUG>)
    else()
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fsanitize=address,undefined>
                            $<$<COMPILE_LANGUAGE:CXX>:-fno-omit-frame-pointer>)
        add_link_options($<$<LINK_LANGUAGE:CXX>:-fsanitize=address,undefined>)
    endif()
elseif(FLOPPA_SANITIZER STREQUAL "thread")
    if(MSVC)
        message(FATAL_ERROR "ThreadSanitizer requires a supported Clang/GCC host; MSVC does not provide it")
    endif()
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fsanitize=thread>
                        $<$<COMPILE_LANGUAGE:CXX>:-fno-omit-frame-pointer>)
    add_link_options($<$<LINK_LANGUAGE:CXX>:-fsanitize=thread>)
elseif(NOT FLOPPA_SANITIZER STREQUAL "none")
    message(FATAL_ERROR "FLOPPA_SANITIZER must be none, address, or thread")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/libs")

if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX,C>:/W4>)
else()
    add_compile_options($<$<COMPILE_LANGUAGE:CXX,C>:-Wall> $<$<COMPILE_LANGUAGE:CXX,C>:-Wextra> $<$<COMPILE_LANGUAGE:CXX,C>:-Wpedantic>)
endif()

if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX,C>:/guard:cf>)
    add_link_options($<$<LINK_LANGUAGE:CXX,C>:/guard:cf>)
else()
    add_compile_options($<$<COMPILE_LANGUAGE:CXX,C>:-fstack-protector-strong>)
    add_compile_options($<$<AND:$<COMPILE_LANGUAGE:CXX,C>,$<NOT:$<CONFIG:Debug>>>:-D_FORTIFY_SOURCE=2>)
    if(UNIX AND NOT APPLE)
        add_link_options(-Wl,-z,relro -Wl,-z,now)
    endif()
endif()

set(FLOPPA_PROGPOW_GROUP_SIZE "256" CACHE STRING "KawPow work-group size (multiple of 16); 256 is measured-optimal on AMD RDNA2")
add_compile_definitions(FLOPPA_PROGPOW_GROUP_SIZE=${FLOPPA_PROGPOW_GROUP_SIZE})

find_package(Threads REQUIRED)

option(FLOPPA_BUILD_TESTS "Build the test suite (also enables test-only seams)" ON)
if(FLOPPA_BUILD_TESTS AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test")
    message(STATUS "test/ not found: building without tests")
    set(FLOPPA_BUILD_TESTS OFF CACHE BOOL "Build the test suite (also enables test-only seams)" FORCE)
endif()

add_library(floppa_util STATIC
    src/gpu/gpu_stall_watchdog.cpp
    src/util/cancellation.cpp
    src/util/console_color.cpp
    src/util/console_output.cpp
    src/util/sanitize.cpp
)
target_include_directories(floppa_util PUBLIC src)

add_library(floppa_crypto STATIC
    src/mining/algorithm.cpp
    src/crypto/keccak.cpp
    src/crypto/primes.cpp
    src/crypto/ethash_cache.cpp
    src/crypto/progpow.cpp
    src/crypto/etchash.cpp
    src/crypto/verushash.cpp
    src/crypto/blake2b.cpp
    src/crypto/blake3.cpp
    src/crypto/chacha.cpp
    src/crypto/xelishash.cpp
    src/crypto/autolykos.cpp
    src/crypto/fishhash.cpp
    src/crypto/sha256.cpp
    src/crypto/secp256k1_schnorr.cpp
    src/crypto/nexapow.cpp
    src/crypto/kheavyhash.cpp
    src/crypto/alephium.cpp
    src/crypto/yespower.cpp
    src/crypto/scrypt.cpp
    src/crypto/sha512.cpp
    src/crypto/sha256d_scan.cpp
    src/crypto/argon2d.cpp
    src/crypto/beamhash3.cpp
    src/gpu/progpow_codegen.cpp
)
target_include_directories(floppa_crypto PUBLIC src)
target_link_libraries(floppa_crypto PUBLIC floppa_util Threads::Threads)

add_library(floppa_cli STATIC
    src/cli/cli_options.cpp
    src/cli/config_file.cpp
)
target_include_directories(floppa_cli PUBLIC src)
target_include_directories(floppa_cli SYSTEM PUBLIC third_party)
target_link_libraries(floppa_cli PUBLIC floppa_crypto)

add_library(floppa_cpu STATIC src/cpu/cpu_info.cpp src/cpu/cpu_miner.cpp src/cpu/cpu_thermal.cpp)
target_include_directories(floppa_cpu PUBLIC src)
target_link_libraries(floppa_cpu PUBLIC floppa_crypto Threads::Threads)

option(FLOPPA_ENABLE_RANDOMX "Build the RandomX CPU engine (Monero rx/0)" ON)
set(FLOPPA_RANDOMX_AVAILABLE FALSE)
if(FLOPPA_ENABLE_RANDOMX)
    enable_language(C)
    set(_rx third_party/RandomX/src)
    set(_floppa_randomx_sources
        ${_rx}/aes_hash.cpp ${_rx}/argon2_ref.c ${_rx}/argon2_ssse3.c ${_rx}/argon2_avx2.c
        ${_rx}/bytecode_machine.cpp ${_rx}/cpu.cpp ${_rx}/dataset.cpp ${_rx}/soft_aes.cpp
        ${_rx}/virtual_memory.c ${_rx}/vm_interpreted.cpp ${_rx}/allocator.cpp
        ${_rx}/assembly_generator_x86.cpp ${_rx}/instruction.cpp ${_rx}/randomx.cpp
        ${_rx}/superscalar.cpp ${_rx}/vm_compiled.cpp ${_rx}/vm_interpreted_light.cpp
        ${_rx}/argon2_core.c ${_rx}/blake2_generator.cpp ${_rx}/instructions_portable.cpp
        ${_rx}/reciprocal.c ${_rx}/virtual_machine.cpp ${_rx}/vm_compiled_light.cpp
        ${_rx}/blake2/blake2b.c)
    set(_floppa_randomx_arch_flags "")
    set(_floppa_randomx_jit "interpreter only")
    if(FLOPPA_TARGET_ARCH STREQUAL "amd64")
        list(APPEND _floppa_randomx_sources ${_rx}/jit_compiler_x86.cpp)
        if(MSVC)
            enable_language(ASM_MASM)
            list(APPEND _floppa_randomx_sources ${_rx}/jit_compiler_x86_static.asm)
            set_source_files_properties(${_rx}/argon2_avx2.c PROPERTIES COMPILE_OPTIONS /arch:AVX2)
        else()
            enable_language(ASM)
            list(APPEND _floppa_randomx_sources ${_rx}/jit_compiler_x86_static.S)
            set_source_files_properties(${_rx}/jit_compiler_x86_static.S PROPERTIES LANGUAGE ASM)
            set_source_files_properties(${_rx}/argon2_ssse3.c PROPERTIES COMPILE_OPTIONS -mssse3)
            set_source_files_properties(${_rx}/argon2_avx2.c PROPERTIES COMPILE_OPTIONS -mavx2)
            set(_floppa_randomx_arch_flags -maes)
        endif()
        set(_floppa_randomx_jit "x86-64 JIT")
    elseif(FLOPPA_TARGET_ARCH STREQUAL "arm64" AND NOT MSVC)
        enable_language(ASM)
        list(APPEND _floppa_randomx_sources ${_rx}/jit_compiler_a64_static.S ${_rx}/jit_compiler_a64.cpp)
        set_source_files_properties(${_rx}/jit_compiler_a64_static.S PROPERTIES LANGUAGE ASM)
        set(_floppa_randomx_arch_flags -march=armv8-a+crypto)
        set(_floppa_randomx_jit "AArch64 JIT")
    elseif(FLOPPA_TARGET_ARCH STREQUAL "riscv64")
        enable_language(ASM)
        list(APPEND _floppa_randomx_sources ${_rx}/jit_compiler_rv64_static.S ${_rx}/jit_compiler_rv64.cpp)
        set_source_files_properties(${_rx}/jit_compiler_rv64_static.S PROPERTIES LANGUAGE ASM)
        set(_floppa_randomx_arch_flags -march=rv64gc)
        set(_floppa_randomx_jit "RV64 JIT")
    elseif(FLOPPA_TARGET_ARCH STREQUAL "x86" AND NOT MSVC)
        set(_floppa_randomx_arch_flags -msse2 -mfpmath=sse)
    endif()
    message(STATUS "RandomX: ${_floppa_randomx_jit} for ${FLOPPA_TARGET_ARCH}")
    add_library(floppa_randomx STATIC ${_floppa_randomx_sources})
    target_include_directories(floppa_randomx SYSTEM PUBLIC third_party/RandomX/src)
    if(FLOPPA_TARGET_ARCH STREQUAL "arm64" AND CMAKE_SYSTEM_NAME MATCHES "^(Linux|Android)$")
        target_compile_definitions(floppa_randomx PRIVATE HAVE_HWCAP)
    endif()
    if(MSVC)
        target_compile_options(floppa_randomx PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:/W0>)
    else()
        target_compile_options(floppa_randomx PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-w> ${_floppa_randomx_arch_flags})
    endif()
    target_sources(floppa_cpu PRIVATE src/cpu/randomx_engine.cpp)
    target_link_libraries(floppa_cpu PUBLIC floppa_randomx)
    target_compile_definitions(floppa_crypto PUBLIC FLOPPA_HAVE_RANDOMX=1)
    set(FLOPPA_RANDOMX_AVAILABLE TRUE)
endif()

option(FLOPPA_ENABLE_TLS "Build TLS support (stratum+ssl://, --tls) via OpenSSL" ON)
set(FLOPPA_TLS_AVAILABLE FALSE)
if(FLOPPA_ENABLE_TLS)
    find_package(OpenSSL)
    if(OpenSSL_FOUND)
        set(FLOPPA_TLS_AVAILABLE TRUE)
    else()
        message(FATAL_ERROR
            "FLOPPA_ENABLE_TLS is ON but OpenSSL was not found. Install OpenSSL, or pass "
            "-DFLOPPA_ENABLE_TLS=OFF to build without TLS on purpose (--tls and stratum+ssl:// "
            "will then report a clear runtime error).")
    endif()
endif()

add_library(floppa_net STATIC
    src/net/socket.cpp
    src/net/stratum_client.cpp
    src/net/mining_difficulty.cpp
    src/net/job_epoch_resolution.cpp
    src/net/node_rpc.cpp
    src/net/eth_solo_client.cpp
    src/net/cryptonote_protocol.cpp
    src/net/cryptonote_client.cpp
    src/net/verus_protocol.cpp
    src/net/verus_client.cpp
    src/net/line_pool_client.cpp
    src/net/ergo_protocol.cpp
    src/net/ergo_client.cpp
    src/net/ironfish_protocol.cpp
    src/net/ironfish_client.cpp
    src/net/nexa_protocol.cpp
    src/net/nexa_client.cpp
    src/net/kaspa_protocol.cpp
    src/net/kaspa_client.cpp
    src/net/alephium_protocol.cpp
    src/net/alephium_client.cpp
    src/net/xelis_protocol.cpp
    src/net/xelis_client.cpp
    src/net/btc_stratum_protocol.cpp
    src/net/btc_stratum_client.cpp
)
target_include_directories(floppa_net PUBLIC src)
target_include_directories(floppa_net SYSTEM PUBLIC third_party)
target_link_libraries(floppa_net PUBLIC floppa_util floppa_crypto floppa_version Threads::Threads)
if(FLOPPA_BUILD_TESTS)
    target_compile_definitions(floppa_net PUBLIC FLOPPA_TESTING=1)
endif()
if(WIN32)
    target_link_libraries(floppa_net PUBLIC ws2_32)
endif()
if(FLOPPA_TLS_AVAILABLE)
    target_link_libraries(floppa_net PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(floppa_net PUBLIC FLOPPA_HAVE_TLS=1)
    if(WIN32)
        target_link_libraries(floppa_net PUBLIC crypt32)
    endif()
endif()

option(FLOPPA_ENABLE_OPENCL "Build the OpenCL GPU backend" ON)

if(FLOPPA_ENABLE_OPENCL)
    if(WIN32)
        set(ENABLE_OPENCL_LAYERINFO OFF CACHE BOOL "" FORCE)
        set(OPENCL_ICD_LOADER_HEADERS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/OpenCL-Headers" CACHE PATH "" FORCE)
        set(OPENCL_ICD_LOADER_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        add_subdirectory(third_party/OpenCL-ICD-Loader)

        if(TARGET OpenCL)
            if(MSVC)
                target_compile_options(OpenCL PRIVATE /W0)
            else()
                target_compile_options(OpenCL PRIVATE -w)
            endif()
        endif()
    else()
        add_library(floppa_opencl_runtime STATIC src/gpu/opencl/opencl_runtime_posix.cpp)
        target_include_directories(floppa_opencl_runtime SYSTEM PUBLIC third_party/OpenCL-Headers)
        target_compile_definitions(floppa_opencl_runtime PUBLIC CL_TARGET_OPENCL_VERSION=120)
        target_compile_options(floppa_opencl_runtime PRIVATE -fvisibility=hidden)
        target_link_libraries(floppa_opencl_runtime PRIVATE ${CMAKE_DL_LIBS})
        add_library(OpenCL::OpenCL ALIAS floppa_opencl_runtime)
        message(STATUS "OpenCL: libOpenCL.so.1 is loaded at run time (the binary starts without it)")
    endif()

    add_library(floppa_gpu_opencl STATIC
        src/gpu/opencl/opencl_backend.cpp
        src/gpu/opencl/gpu_dag.cpp
        src/gpu/opencl/gpu_miner.cpp
        src/gpu/opencl/autolykos_opencl.cpp
        src/gpu/opencl/fishhash_opencl.cpp
        src/gpu/opencl/nexapow_opencl.cpp
        src/gpu/opencl/kheavyhash_opencl.cpp
        src/gpu/opencl/alephium_opencl.cpp
        src/gpu/opencl/sha256d_opencl.cpp
    )
    target_include_directories(floppa_gpu_opencl PUBLIC src)
    target_link_libraries(floppa_gpu_opencl PUBLIC OpenCL::OpenCL floppa_crypto)
    target_compile_definitions(floppa_gpu_opencl PUBLIC CL_TARGET_OPENCL_VERSION=120)
    target_compile_definitions(floppa_gpu_opencl PUBLIC FLOPPA_HAVE_OPENCL=1)

    option(FLOPPA_ENABLE_AMD_ADL "Build AMD ADL hardware-telemetry support (--hwinfo)" ON)
    set(FLOPPA_AMD_ADL_AVAILABLE FALSE)
    if(FLOPPA_ENABLE_AMD_ADL AND WIN32)
        set(FLOPPA_AMD_ADL_AVAILABLE TRUE)
    else()
        message(STATUS "AMD ADL disabled or non-Windows build -- --hwinfo will report unavailable at runtime")
    endif()

    add_library(floppa_hw STATIC src/hw/amd_adl.cpp)
    target_include_directories(floppa_hw PUBLIC src)
    target_include_directories(floppa_hw SYSTEM PUBLIC third_party/AMD-ADL-SDK/include)
    target_link_libraries(floppa_hw PUBLIC floppa_gpu_opencl floppa_util)
    if(FLOPPA_AMD_ADL_AVAILABLE)
        target_compile_definitions(floppa_hw PUBLIC FLOPPA_HAVE_AMD_ADL=1)
    endif()
    set(FLOPPA_AMD_HWMON_AVAILABLE FALSE)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(floppa_hw PRIVATE src/hw/amd_hwmon_linux.cpp)
        target_compile_definitions(floppa_hw PUBLIC FLOPPA_HAVE_AMD_HWMON=1)
        set(FLOPPA_AMD_HWMON_AVAILABLE TRUE)
        message(STATUS "AMD GPU telemetry (--hwinfo) reads amdgpu hwmon from sysfs, read-only")
    endif()
endif()

if(NOT TARGET floppa_hw)
    add_library(floppa_hw STATIC src/hw/amd_adl.cpp)
    target_include_directories(floppa_hw PUBLIC src)
    target_link_libraries(floppa_hw PUBLIC floppa_util)
endif()

option(FLOPPA_ENABLE_CUDA "Build the CUDA GPU backend (auto-skipped if no CUDA compiler is found)" ON)
set(FLOPPA_CUDA_AVAILABLE FALSE)
if(FLOPPA_ENABLE_CUDA AND NOT (FLOPPA_TARGET_ARCH STREQUAL "amd64" OR (FLOPPA_TARGET_ARCH STREQUAL "arm64" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")))
    message(STATUS "CUDA backend is only built for x86-64 and Linux ARM64 targets; skipping it for ${CMAKE_SYSTEM_NAME}/${FLOPPA_TARGET_ARCH}")
elseif(FLOPPA_ENABLE_CUDA)
    include(CheckLanguage)
    check_language(CUDA)
    if(CMAKE_CUDA_COMPILER)
        enable_language(CUDA)
        find_package(CUDAToolkit REQUIRED)

        add_library(floppa_gpu_cuda STATIC
            src/gpu/cuda/cuda_backend.cu
            src/gpu/cuda/cuda_dag.cu
            src/gpu/cuda/etchash_search.cu
            src/gpu/cuda/autolykos_search.cu
            src/gpu/cuda/fishhash_search.cu
            src/gpu/cuda/nexapow_search.cu
            src/gpu/cuda/sha256d_search.cu
            src/gpu/cuda/cuda_search_preamble.cpp
            src/gpu/cuda/cuda_miner.cu
        )
        target_include_directories(floppa_gpu_cuda PUBLIC src)
        set_target_properties(floppa_gpu_cuda PROPERTIES CUDA_STANDARD 17)

        if(MSVC)
            target_compile_options(floppa_gpu_cuda PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/wd4211>)
        endif()

        if(NOT DEFINED FLOPPA_CUDA_ARCHITECTURES)
            set(_floppa_cuda_archs 75)
            if(CMAKE_CUDA_COMPILER_VERSION VERSION_GREATER_EQUAL 11.0)
                list(APPEND _floppa_cuda_archs 80)
            endif()
            if(CMAKE_CUDA_COMPILER_VERSION VERSION_GREATER_EQUAL 11.1)
                list(APPEND _floppa_cuda_archs 86)
            endif()
            if(CMAKE_CUDA_COMPILER_VERSION VERSION_GREATER_EQUAL 11.8)
                list(APPEND _floppa_cuda_archs 89 90)
            endif()
            if(CMAKE_CUDA_COMPILER_VERSION VERSION_GREATER_EQUAL 12.8)
                list(APPEND _floppa_cuda_archs 100 120)
            endif()
            list(GET _floppa_cuda_archs -1 _floppa_cuda_newest)
            list(APPEND _floppa_cuda_archs "${_floppa_cuda_newest}-virtual")
            set(FLOPPA_CUDA_ARCHITECTURES "${_floppa_cuda_archs}" CACHE STRING
                "CUDA architectures for the ahead-of-time kernels; 'native' builds only for this machine's own GPU")
        endif()
        set_target_properties(floppa_gpu_cuda PROPERTIES CUDA_ARCHITECTURES "${FLOPPA_CUDA_ARCHITECTURES}")
        message(STATUS "CUDA architectures: ${FLOPPA_CUDA_ARCHITECTURES}")
        if(WIN32)
            target_link_libraries(floppa_gpu_cuda PUBLIC CUDA::cudart_static CUDA::nvrtc CUDA::cuda_driver floppa_crypto)
        else()
            target_sources(floppa_gpu_cuda PRIVATE src/gpu/cuda/cuda_driver_posix.cpp)
            set_source_files_properties(src/gpu/cuda/cuda_driver_posix.cpp PROPERTIES COMPILE_OPTIONS -fvisibility=hidden)
            if(TARGET CUDA::nvrtc_static)
                target_link_libraries(floppa_gpu_cuda PUBLIC CUDA::cudart_static CUDA::nvrtc_static floppa_crypto
                                      ${CMAKE_DL_LIBS})
                message(STATUS "CUDA: cudart and NVRTC are linked statically; libcuda.so.1 is loaded at run time")
            else()
                target_link_libraries(floppa_gpu_cuda PUBLIC CUDA::cudart_static CUDA::nvrtc floppa_crypto
                                      ${CMAKE_DL_LIBS})
                message(STATUS "CUDA: NVRTC is linked as a shared library; libcuda.so.1 is loaded at run time")
            endif()
        endif()
        set_target_properties(floppa_gpu_cuda PROPERTIES CUDA_RUNTIME_LIBRARY Static)
        if(MSVC)
            target_link_options(floppa_gpu_cuda INTERFACE "/DELAYLOAD:nvcuda.dll")
            target_link_libraries(floppa_gpu_cuda INTERFACE delayimp)
            target_link_options(floppa_gpu_cuda INTERFACE "/IGNORE:4199")
        endif()

        if(MSVC)
            file(GLOB _floppa_nvrtc_dlls
                 "${CUDAToolkit_BIN_DIR}/nvrtc64_*_0.dll"
                 "${CUDAToolkit_BIN_DIR}/x64/nvrtc64_*_0.dll")
            if(_floppa_nvrtc_dlls)
                list(GET _floppa_nvrtc_dlls 0 _floppa_nvrtc_dll)
                get_filename_component(_floppa_nvrtc_name "${_floppa_nvrtc_dll}" NAME)
                get_filename_component(_floppa_nvrtc_dir "${_floppa_nvrtc_dll}" DIRECTORY)
                file(GLOB _floppa_nvrtc_builtins "${_floppa_nvrtc_dir}/nvrtc-builtins64_*.dll")
                set(FLOPPA_NVRTC_RUNTIME_DLLS "${_floppa_nvrtc_dll}" ${_floppa_nvrtc_builtins})
                set(_floppa_nvrtc_names "")
                foreach(_floppa_dll IN LISTS FLOPPA_NVRTC_RUNTIME_DLLS)
                    get_filename_component(_floppa_dll_name "${_floppa_dll}" NAME)
                    string(APPEND _floppa_nvrtc_names "${_floppa_dll_name}\n")
                endforeach()
                file(WRITE "${CMAKE_BINARY_DIR}/nvrtc_runtime_dlls.txt" "${_floppa_nvrtc_names}")
                target_compile_definitions(floppa_gpu_cuda PRIVATE FLOPPA_NVRTC_DLL_NAME="${_floppa_nvrtc_name}")
                message(STATUS "Delay-loading ${_floppa_nvrtc_name} (so the binary starts without the CUDA Toolkit)")
                target_link_options(floppa_gpu_cuda INTERFACE
                                    "/DELAYLOAD:${_floppa_nvrtc_name}" delayimp.lib)
            else()
                file(REMOVE "${CMAKE_BINARY_DIR}/nvrtc_runtime_dlls.txt")
                message(WARNING
                    "Could not find an nvrtc64_*_0.dll under ${CUDAToolkit_BIN_DIR} to delay-load.
"
                    "  The resulting binary will refuse to start on any machine without the CUDA Toolkit.")
            endif()
        endif()
        target_compile_definitions(floppa_gpu_cuda PUBLIC FLOPPA_HAVE_CUDA=1)
        set(FLOPPA_CUDA_AVAILABLE TRUE)
    else()
        message(STATUS "CUDA toolkit not found -- skipping CUDA backend (OpenCL-only build)")
        if(CMAKE_GENERATOR MATCHES "Visual Studio" AND DEFINED ENV{CUDA_PATH})
            file(TO_CMAKE_PATH "$ENV{CUDA_PATH}" _floppa_cuda_path_hint)
            message(WARNING
                "CUDA_PATH is set (${_floppa_cuda_path_hint}) but the Visual Studio generator found no CUDA toolset. "
                "Open a new terminal (so CUDA_PATH_V<major>_<minor> is defined), or configure a fresh build "
                "directory with: -T cuda=\"${_floppa_cuda_path_hint}\"")
        endif()
    endif()
endif()

if(FLOPPA_TLS_AVAILABLE)
    set(FLOPPA_BUILDINFO_TLS "yes")
else()
    set(FLOPPA_BUILDINFO_TLS "NO")
endif()
if(FLOPPA_CUDA_AVAILABLE)
    set(FLOPPA_BUILDINFO_CUDA "yes")
else()
    set(FLOPPA_BUILDINFO_CUDA "NO")
endif()
if(TARGET floppa_gpu_opencl)
    set(FLOPPA_BUILDINFO_OPENCL "yes")
else()
    set(FLOPPA_BUILDINFO_OPENCL "NO")
endif()
if(FLOPPA_AMD_ADL_AVAILABLE)
    set(FLOPPA_BUILDINFO_ADL "yes")
else()
    set(FLOPPA_BUILDINFO_ADL "NO")
endif()
if(FLOPPA_AMD_HWMON_AVAILABLE)
    set(FLOPPA_BUILDINFO_HWMON "yes (AMD GPUs only, amdgpu hwmon in sysfs, read-only)")
else()
    set(FLOPPA_BUILDINFO_HWMON "NO")
endif()
set(FLOPPA_BUILDINFO_ALGORITHMS "kawpow, firopow, evrprogpow, etchash (ECIP-1099), ethash")
if(FLOPPA_RANDOMX_AVAILABLE)
    string(APPEND FLOPPA_BUILDINFO_ALGORITHMS ", randomx (rx/0, CPU)")
endif()
string(APPEND FLOPPA_BUILDINFO_ALGORITHMS ", verushash (VerusHash 2.2, CPU), xelishash (XelisHash v3, CPU), yespower (Yespower 1.0 N=2048 r=32, CPU), yespowerr16 (Yespower 1.0 N=4096 r=16, CPU), yespowerr8 (Yespower 1.0 N=2048 r=8, CPU), yescrypt (Yespower 0.5 N=2048 r=8 header as personalization, CPU), yescryptr8 (Yespower 0.5 N=2048 r=8 Client Key, CPU), yescryptr16 (Yespower 0.5 N=4096 r=16 Client Key, CPU), yescryptr32 (Yespower 0.5 N=4096 r=32 WaviBanana, CPU), yespowersugar (Yespower 1.0 N=2048 r=32 Sugarchain, CPU), yespowerurx (Yespower 1.0 N=2048 r=32 UraniumX, CPU), scrypt (N=1024 r=1, CPU), sha256 (SHA-256d, CPU with SHA-NI when available), sha512256d (SHA-512/256d, CPU), power2b (Yespower 1.0 BLAKE2b, CPU), argon2d500 (Argon2d v1.0 m=500, CPU), argon2d1000 (Argon2d v1.0 m=1000, CPU), argon2d4096 (Argon2d v1.3 m=4096, CPU), argon2d16000 (Argon2d v1.0 m=16000, CPU)")
if(TARGET floppa_gpu_opencl OR TARGET floppa_gpu_cuda)
    set(_floppa_pow_backends "")
    if(TARGET floppa_gpu_opencl)
        set(_floppa_pow_backends "OpenCL")
    endif()
    if(TARGET floppa_gpu_cuda)
        if(_floppa_pow_backends)
            string(APPEND _floppa_pow_backends "/")
        endif()
        string(APPEND _floppa_pow_backends "CUDA not hardware tested")
    endif()
    string(APPEND FLOPPA_BUILDINFO_ALGORITHMS ", autolykos2 (Ergo, GPU ${_floppa_pow_backends}), fishhash (Iron Fish, GPU ${_floppa_pow_backends}), nexapow (Nexa, GPU ${_floppa_pow_backends}), sha256 (SHA-256d, GPU ${_floppa_pow_backends})")
    if(TARGET floppa_gpu_opencl)
        string(APPEND FLOPPA_BUILDINFO_ALGORITHMS ", kheavyhash (Kaspa, GPU OpenCL), alephium (Blake3, GPU OpenCL)")
    endif()
endif()
if(FLOPPA_BUILD_TESTS)
    set(FLOPPA_BUILDINFO_TESTING "yes -- development build, not a release")
else()
    set(FLOPPA_BUILDINFO_TESTING "no")
endif()
if(WIN32)
    configure_file(src/build_info.txt.in "${CMAKE_BINARY_DIR}/BUILD-INFO.txt" @ONLY)
else()
    configure_file(src/build_info_linux.txt.in "${CMAKE_BINARY_DIR}/BUILD-INFO.txt" @ONLY)
endif()

if(NOT FLOPPA_CUDA_AVAILABLE)
    message(STATUS "CUDA backend is not built; --backend=cuda is unavailable (see BUILD-INFO.txt)")
endif()

if(TARGET floppa_gpu_opencl)
    target_compile_definitions(floppa_crypto PUBLIC FLOPPA_BUILT_OPENCL=1)
endif()
if(FLOPPA_CUDA_AVAILABLE)
    target_compile_definitions(floppa_crypto PUBLIC FLOPPA_BUILT_CUDA=1)
endif()

option(FLOPPA_WITH_ICON "Embed asset/Icon.ico into floppaminer.exe" ON)
set(FLOPPAMINER_RC "")
if(WIN32 AND FLOPPA_WITH_ICON AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/asset/Icon.ico")
    configure_file(asset/floppaminer.rc.in ${CMAKE_CURRENT_BINARY_DIR}/floppaminer.rc @ONLY)
    set(FLOPPAMINER_RC ${CMAKE_CURRENT_BINARY_DIR}/floppaminer.rc)
elseif(WIN32 AND NOT FLOPPA_WITH_ICON)
    message(STATUS "FLOPPA_WITH_ICON is OFF -- floppaminer.exe will use the default .exe icon")
elseif(WIN32)
    message(STATUS "asset/Icon.ico not found -- floppaminer.exe will use the default .exe icon")
endif()

if(FLOPPA_RANDOMX_AVAILABLE)
    add_library(floppa_randomx_session STATIC src/mining/randomx_session.cpp src/mining/cpu_tuning.cpp)
    target_link_libraries(floppa_randomx_session PUBLIC floppa_cpu floppa_net floppa_util Threads::Threads)
endif()

add_library(floppa_verus_session STATIC src/mining/verus_session.cpp)
target_link_libraries(floppa_verus_session PUBLIC floppa_cpu floppa_net floppa_crypto floppa_util Threads::Threads)

add_library(floppa_xelis_session STATIC src/mining/xelis_session.cpp)
target_link_libraries(floppa_xelis_session PUBLIC floppa_cpu floppa_net floppa_crypto floppa_util Threads::Threads)

add_library(floppa_btc_cpu_session STATIC src/mining/btc_cpu_session.cpp)
target_link_libraries(floppa_btc_cpu_session PUBLIC floppa_cpu floppa_net floppa_crypto floppa_util Threads::Threads)

if(TARGET floppa_gpu_opencl OR TARGET floppa_gpu_cuda)
    add_library(floppa_pow_session STATIC src/mining/pow_session.cpp)
    target_link_libraries(floppa_pow_session PUBLIC floppa_hw floppa_net floppa_crypto floppa_util Threads::Threads)
    if(TARGET floppa_gpu_opencl)
        target_link_libraries(floppa_pow_session PUBLIC floppa_gpu_opencl)
    endif()
    if(TARGET floppa_gpu_cuda)
        target_link_libraries(floppa_pow_session PUBLIC floppa_gpu_cuda)
    endif()
    target_compile_definitions(floppa_crypto PUBLIC FLOPPA_HAVE_POW_GPU=1)
endif()

add_executable(floppaminer src/main.cpp src/gpu/gpu_miner_interface.cpp ${FLOPPAMINER_RC})
if(MSVC)
    target_sources(floppaminer PRIVATE asset/floppaminer.manifest)
endif()
target_include_directories(floppaminer PRIVATE src)
set(_floppa_cuda_oldest 0)
if(TARGET floppa_gpu_cuda)
    set(_floppa_cuda_numeric TRUE)
    foreach(_floppa_arch IN LISTS FLOPPA_CUDA_ARCHITECTURES)
        if(_floppa_arch MATCHES "^([0-9]+)(-real|-virtual)?$")
            if(_floppa_cuda_oldest EQUAL 0 OR CMAKE_MATCH_1 LESS _floppa_cuda_oldest)
                set(_floppa_cuda_oldest ${CMAKE_MATCH_1})
            endif()
        else()
            set(_floppa_cuda_numeric FALSE)
        endif()
    endforeach()
    if(NOT _floppa_cuda_numeric)
        set(_floppa_cuda_oldest 0)
    endif()
endif()
target_compile_definitions(floppaminer PRIVATE FLOPPA_CUDA_OLDEST_ARCH=${_floppa_cuda_oldest})
target_link_libraries(floppaminer PRIVATE floppa_crypto floppa_cpu floppa_cli floppa_net floppa_util floppa_verus_session
                      floppa_xelis_session floppa_btc_cpu_session Threads::Threads)
if(TARGET floppa_randomx_session)
    target_link_libraries(floppaminer PRIVATE floppa_randomx_session)
endif()
if(TARGET floppa_pow_session)
    target_link_libraries(floppaminer PRIVATE floppa_pow_session)
endif()
if(TARGET floppa_gpu_opencl)
    target_link_libraries(floppaminer PRIVATE floppa_gpu_opencl)
endif()
if(TARGET floppa_hw)
    target_link_libraries(floppaminer PRIVATE floppa_hw)
endif()
include(CheckIPOSupported)
check_ipo_supported(RESULT FLOPPA_IPO_SUPPORTED OUTPUT FLOPPA_IPO_UNSUPPORTED_REASON)
option(FLOPPA_IPO "Link-time code generation for this project's own libraries (never RandomX)" ON)
if(FLOPPA_IPO AND FLOPPA_IPO_SUPPORTED)
    foreach(_target floppa_crypto floppa_cpu floppa_net floppa_util floppa_verus_session floppa_xelis_session floppa_btc_cpu_session floppaminer)
        if(TARGET ${_target})
            set_property(TARGET ${_target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
        endif()
    endforeach()
elseif(FLOPPA_IPO)
    message(STATUS "Link-time code generation unavailable, building without it: ${FLOPPA_IPO_UNSUPPORTED_REASON}")
endif()

if(TARGET floppa_gpu_cuda)
    target_link_libraries(floppaminer PRIVATE floppa_gpu_cuda)
    if(FLOPPA_NVRTC_RUNTIME_DLLS)
        add_custom_command(TARGET floppaminer POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FLOPPA_NVRTC_RUNTIME_DLLS} $<TARGET_FILE_DIR:floppaminer>
            COMMENT "Copying NVRTC runtime DLLs next to floppaminer.exe")
    endif()
endif()

if(FLOPPA_BUILD_TESTS)

    enable_testing()

    add_executable(thermal_policy_test test/thermal_policy_test.cpp)
    target_include_directories(thermal_policy_test PRIVATE src)
    add_test(NAME thermal_policy_test COMMAND thermal_policy_test)
    set_tests_properties(thermal_policy_test PROPERTIES TIMEOUT 30)

    add_executable(kernel_parity_test test/kernel_parity_test.cpp src/gpu/cuda/cuda_search_preamble.cpp)
    target_include_directories(kernel_parity_test PRIVATE src)
    target_compile_definitions(kernel_parity_test PRIVATE FLOPPA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME kernel_parity_test COMMAND kernel_parity_test)
    set_tests_properties(kernel_parity_test PROPERTIES TIMEOUT 30)

    add_executable(gpu_fleet_state_test test/gpu_fleet_state_test.cpp)
    target_include_directories(gpu_fleet_state_test PRIVATE src)
    target_link_libraries(gpu_fleet_state_test PRIVATE floppa_net floppa_crypto floppa_util Threads::Threads)
    add_test(NAME gpu_fleet_state_test COMMAND gpu_fleet_state_test)
    set_tests_properties(gpu_fleet_state_test PROPERTIES TIMEOUT 120)

    add_executable(node_rpc_test test/node_rpc_test.cpp)
    target_include_directories(node_rpc_test PRIVATE src)
    target_link_libraries(node_rpc_test PRIVATE floppa_net)
    add_test(NAME node_rpc_test COMMAND node_rpc_test)
    set_tests_properties(node_rpc_test PROPERTIES TIMEOUT 30)

    add_executable(eth_solo_client_test test/eth_solo_client_test.cpp)
    target_include_directories(eth_solo_client_test PRIVATE src)
    target_link_libraries(eth_solo_client_test PRIVATE floppa_net Threads::Threads)
    add_test(NAME eth_solo_client_test COMMAND eth_solo_client_test)
    set_tests_properties(eth_solo_client_test PROPERTIES TIMEOUT 60)

    add_executable(gpu_stall_watchdog_test test/gpu_stall_watchdog_test.cpp)
    target_include_directories(gpu_stall_watchdog_test PRIVATE src)
    target_link_libraries(gpu_stall_watchdog_test PRIVATE floppa_util Threads::Threads)
    add_test(NAME gpu_stall_watchdog_test COMMAND gpu_stall_watchdog_test)
    set_tests_properties(gpu_stall_watchdog_test PROPERTIES TIMEOUT 30)

    add_executable(sanitize_test test/sanitize_test.cpp)
    target_include_directories(sanitize_test PRIVATE src)
    target_link_libraries(sanitize_test PRIVATE floppa_util)
    add_test(NAME sanitize_test COMMAND sanitize_test)
    set_tests_properties(sanitize_test PROPERTIES TIMEOUT 30)

    add_executable(config_file_test test/config_file_test.cpp)
    target_include_directories(config_file_test PRIVATE src)
    target_link_libraries(config_file_test PRIVATE floppa_cli)
    add_test(NAME config_file_test COMMAND config_file_test)
    set_tests_properties(config_file_test PROPERTIES TIMEOUT 30)

    add_executable(nonce_partition_test test/nonce_partition_test.cpp)
    target_include_directories(nonce_partition_test PRIVATE src)
    add_test(NAME nonce_partition_test COMMAND nonce_partition_test)
    set_tests_properties(nonce_partition_test PROPERTIES TIMEOUT 30)

    add_executable(socket_restore_blocking_test test/socket_restore_blocking_test.cpp)
    target_include_directories(socket_restore_blocking_test PRIVATE src)
    target_link_libraries(socket_restore_blocking_test PRIVATE floppa_net floppa_util Threads::Threads)
    add_test(NAME socket_restore_blocking_test COMMAND socket_restore_blocking_test)
    set_tests_properties(socket_restore_blocking_test PROPERTIES TIMEOUT 30)

    add_executable(cancellation_test test/cancellation_test.cpp)
    target_include_directories(cancellation_test PRIVATE src)
    target_link_libraries(cancellation_test PRIVATE floppa_net floppa_crypto floppa_util Threads::Threads)
    add_test(NAME cancellation_test COMMAND cancellation_test)
    set_tests_properties(cancellation_test PROPERTIES TIMEOUT 60)

    add_executable(gpu_recovery_test test/gpu_recovery_test.cpp)
    target_include_directories(gpu_recovery_test PRIVATE src)
    add_test(NAME gpu_recovery_test COMMAND gpu_recovery_test)
    set_tests_properties(gpu_recovery_test PROPERTIES TIMEOUT 30)

    add_executable(gpu_device_selection_test test/gpu_device_selection_test.cpp)
    target_include_directories(gpu_device_selection_test PRIVATE src)
    add_test(NAME gpu_device_selection_test COMMAND gpu_device_selection_test)
    set_tests_properties(gpu_device_selection_test PROPERTIES TIMEOUT 30)

    add_executable(interruptible_sleep_test test/interruptible_sleep_test.cpp)
    target_include_directories(interruptible_sleep_test PRIVATE src)
    target_link_libraries(interruptible_sleep_test PRIVATE Threads::Threads)
    add_test(NAME interruptible_sleep_test COMMAND interruptible_sleep_test)
    set_tests_properties(interruptible_sleep_test PROPERTIES TIMEOUT 30)

    add_executable(keccak_test test/keccak_test.cpp)
    target_include_directories(keccak_test PRIVATE src)
    target_link_libraries(keccak_test PRIVATE floppa_crypto)
    add_test(NAME keccak_test COMMAND keccak_test)
    set_tests_properties(keccak_test PROPERTIES TIMEOUT 30)

    add_executable(progpow_test test/progpow_test.cpp)
    target_include_directories(progpow_test PRIVATE src)
    target_link_libraries(progpow_test PRIVATE floppa_crypto)
    add_test(NAME progpow_test COMMAND progpow_test)
    set_tests_properties(progpow_test PROPERTIES TIMEOUT 30)

    add_executable(firopow_test test/firopow_test.cpp)
    target_include_directories(firopow_test PRIVATE src)
    target_link_libraries(firopow_test PRIVATE floppa_crypto)
    add_test(NAME firopow_test COMMAND firopow_test)
    set_tests_properties(firopow_test PROPERTIES TIMEOUT 180)

    add_executable(evrprogpow_test test/evrprogpow_test.cpp)
    target_include_directories(evrprogpow_test PRIVATE src)
    target_link_libraries(evrprogpow_test PRIVATE floppa_crypto)
    add_test(NAME evrprogpow_test COMMAND evrprogpow_test)
    set_tests_properties(evrprogpow_test PROPERTIES TIMEOUT 120)

    add_executable(verushash_test test/verushash_test.cpp)
    target_include_directories(verushash_test PRIVATE src)
    target_link_libraries(verushash_test PRIVATE floppa_crypto)
    add_test(NAME verushash_test COMMAND verushash_test)
    set_tests_properties(verushash_test PROPERTIES TIMEOUT 60)

    add_executable(blake_test test/blake_test.cpp)
    target_include_directories(blake_test PRIVATE src)
    target_link_libraries(blake_test PRIVATE floppa_crypto)
    add_test(NAME blake_test COMMAND blake_test)
    set_tests_properties(blake_test PROPERTIES TIMEOUT 60)

    add_executable(autolykos_test test/autolykos_test.cpp)
    target_include_directories(autolykos_test PRIVATE src)
    target_link_libraries(autolykos_test PRIVATE floppa_crypto)
    add_test(NAME autolykos_test COMMAND autolykos_test)
    set_tests_properties(autolykos_test PROPERTIES TIMEOUT 60)

    add_executable(fishhash_test test/fishhash_test.cpp)
    target_include_directories(fishhash_test PRIVATE src)
    target_link_libraries(fishhash_test PRIVATE floppa_crypto)
    add_test(NAME fishhash_test COMMAND fishhash_test)
    set_tests_properties(fishhash_test PROPERTIES TIMEOUT 300)

    add_executable(beamhash3_test test/beamhash3_test.cpp)
    target_include_directories(beamhash3_test PRIVATE src)
    target_link_libraries(beamhash3_test PRIVATE floppa_crypto)
    add_test(NAME beamhash3_test COMMAND beamhash3_test)
    set_tests_properties(beamhash3_test PROPERTIES TIMEOUT 60)

    add_executable(nexapow_test test/nexapow_test.cpp)
    target_include_directories(nexapow_test PRIVATE src)
    target_link_libraries(nexapow_test PRIVATE floppa_crypto)
    add_test(NAME nexapow_test COMMAND nexapow_test)
    set_tests_properties(nexapow_test PROPERTIES TIMEOUT 60)

    add_executable(pow_protocol_test test/pow_protocol_test.cpp)
    target_link_libraries(pow_protocol_test PRIVATE floppa_net)
    add_test(NAME pow_protocol_test COMMAND pow_protocol_test)
    set_tests_properties(pow_protocol_test PROPERTIES TIMEOUT 60)

    add_executable(pow_self_check_test test/pow_self_check_test.cpp)
    target_include_directories(pow_self_check_test PRIVATE src)
    target_link_libraries(pow_self_check_test PRIVATE floppa_net)
    add_test(NAME pow_self_check_test COMMAND pow_self_check_test)
    set_tests_properties(pow_self_check_test PROPERTIES TIMEOUT 60)

    add_executable(pow_client_test test/pow_client_test.cpp)
    target_link_libraries(pow_client_test PRIVATE floppa_net)
    add_test(NAME pow_client_test COMMAND pow_client_test)
    set_tests_properties(pow_client_test PROPERTIES TIMEOUT 120)

    add_executable(pow_fuzz_test test/pow_fuzz_test.cpp)
    target_link_libraries(pow_fuzz_test PRIVATE floppa_net)
    add_test(NAME pow_fuzz_test COMMAND pow_fuzz_test)
    set_tests_properties(pow_fuzz_test PROPERTIES TIMEOUT 300)

    add_executable(primes_test test/primes_test.cpp)
    target_include_directories(primes_test PRIVATE src)
    target_link_libraries(primes_test PRIVATE floppa_crypto)
    add_test(NAME primes_test COMMAND primes_test)
    set_tests_properties(primes_test PROPERTIES TIMEOUT 60)

    add_executable(etchash_test test/etchash_test.cpp)
    target_include_directories(etchash_test PRIVATE src)
    target_link_libraries(etchash_test PRIVATE floppa_crypto)
    add_test(NAME etchash_test COMMAND etchash_test)
    set_tests_properties(etchash_test PROPERTIES TIMEOUT 30)

    add_executable(xelis_test test/xelis_test.cpp)
    target_include_directories(xelis_test PRIVATE src)
    target_link_libraries(xelis_test PRIVATE floppa_xelis_session floppa_net floppa_crypto)
    add_test(NAME xelis_test COMMAND xelis_test)
    set_tests_properties(xelis_test PROPERTIES TIMEOUT 180)

    add_executable(xelishash_test test/xelishash_test.cpp)
    target_include_directories(xelishash_test PRIVATE src)
    target_link_libraries(xelishash_test PRIVATE floppa_crypto)
    add_test(NAME xelishash_test COMMAND xelishash_test)
    set_tests_properties(xelishash_test PROPERTIES TIMEOUT 120)

    add_executable(btc_stratum_test test/btc_stratum_test.cpp)
    target_include_directories(btc_stratum_test PRIVATE src)
    target_link_libraries(btc_stratum_test PRIVATE floppa_btc_cpu_session floppa_net floppa_crypto)
    add_test(NAME btc_stratum_test COMMAND btc_stratum_test)
    set_tests_properties(btc_stratum_test PROPERTIES TIMEOUT 300)

    add_executable(argon2d_test test/argon2d_test.cpp)
    target_include_directories(argon2d_test PRIVATE src)
    target_link_libraries(argon2d_test PRIVATE floppa_crypto)
    add_test(NAME argon2d_test COMMAND argon2d_test)
    set_tests_properties(argon2d_test PROPERTIES TIMEOUT 120)

    add_executable(sha256d_scan_test test/sha256d_scan_test.cpp)
    target_include_directories(sha256d_scan_test PRIVATE src)
    target_link_libraries(sha256d_scan_test PRIVATE floppa_crypto)
    add_test(NAME sha256d_scan_test COMMAND sha256d_scan_test)
    set_tests_properties(sha256d_scan_test PROPERTIES TIMEOUT 60)

    add_executable(sha256d_arm_shim_test test/sha256d_arm_shim_test.cpp)
    target_include_directories(sha256d_arm_shim_test PRIVATE src test)
    add_test(NAME sha256d_arm_shim_test COMMAND sha256d_arm_shim_test)
    set_tests_properties(sha256d_arm_shim_test PROPERTIES TIMEOUT 60)

    add_executable(sha512_test test/sha512_test.cpp)
    target_include_directories(sha512_test PRIVATE src)
    target_link_libraries(sha512_test PRIVATE floppa_crypto)
    add_test(NAME sha512_test COMMAND sha512_test)
    set_tests_properties(sha512_test PROPERTIES TIMEOUT 60)

    add_executable(scrypt_test test/scrypt_test.cpp)
    target_include_directories(scrypt_test PRIVATE src)
    target_link_libraries(scrypt_test PRIVATE floppa_crypto)
    add_test(NAME scrypt_test COMMAND scrypt_test)
    set_tests_properties(scrypt_test PROPERTIES TIMEOUT 300)

    add_executable(yespower_test test/yespower_test.cpp)
    target_include_directories(yespower_test PRIVATE src)
    target_link_libraries(yespower_test PRIVATE floppa_crypto)
    add_test(NAME yespower_test COMMAND yespower_test)
    set_tests_properties(yespower_test PROPERTIES TIMEOUT 300)

    add_executable(alephium_test test/alephium_test.cpp)
    target_include_directories(alephium_test PRIVATE src)
    target_link_libraries(alephium_test PRIVATE floppa_net floppa_crypto)
    add_test(NAME alephium_test COMMAND alephium_test)
    set_tests_properties(alephium_test PROPERTIES TIMEOUT 120)

    add_executable(kaspa_test test/kaspa_test.cpp)
    target_include_directories(kaspa_test PRIVATE src)
    target_link_libraries(kaspa_test PRIVATE floppa_net floppa_crypto)
    add_test(NAME kaspa_test COMMAND kaspa_test)
    set_tests_properties(kaspa_test PROPERTIES TIMEOUT 120)

    add_executable(kheavyhash_test test/kheavyhash_test.cpp)
    target_include_directories(kheavyhash_test PRIVATE src)
    target_link_libraries(kheavyhash_test PRIVATE floppa_crypto)
    add_test(NAME kheavyhash_test COMMAND kheavyhash_test)
    set_tests_properties(kheavyhash_test PROPERTIES TIMEOUT 60)

    add_executable(ethash_test test/ethash_test.cpp)
    target_include_directories(ethash_test PRIVATE src)
    target_link_libraries(ethash_test PRIVATE floppa_crypto floppa_net)
    add_test(NAME ethash_test COMMAND ethash_test)
    set_tests_properties(ethash_test PROPERTIES TIMEOUT 120)

    add_executable(cuda_dag_dispatch_test test/cuda_dag_dispatch_test.cpp)
    target_include_directories(cuda_dag_dispatch_test PRIVATE src)
    target_link_libraries(cuda_dag_dispatch_test PRIVATE floppa_crypto)
    add_test(NAME cuda_dag_dispatch_test COMMAND cuda_dag_dispatch_test)
    set_tests_properties(cuda_dag_dispatch_test PROPERTIES TIMEOUT 30)

    add_executable(stratum_protocol_test test/stratum_protocol_test.cpp)
    target_include_directories(stratum_protocol_test PRIVATE src)
    target_link_libraries(stratum_protocol_test PRIVATE floppa_crypto floppa_net)
    add_test(NAME stratum_protocol_test COMMAND stratum_protocol_test)
    set_tests_properties(stratum_protocol_test PROPERTIES TIMEOUT 30)

    add_executable(stratum_client_test test/stratum_client_test.cpp)
    target_include_directories(stratum_client_test PRIVATE src)
    target_link_libraries(stratum_client_test PRIVATE floppa_crypto floppa_net)
    add_test(NAME stratum_client_test COMMAND stratum_client_test)
    set_tests_properties(stratum_client_test PROPERTIES TIMEOUT 30)

    add_executable(job_epoch_resolution_test test/job_epoch_resolution_test.cpp)
    target_include_directories(job_epoch_resolution_test PRIVATE src)
    target_link_libraries(job_epoch_resolution_test PRIVATE floppa_crypto floppa_net)
    add_test(NAME job_epoch_resolution_test COMMAND job_epoch_resolution_test)
    set_tests_properties(job_epoch_resolution_test PROPERTIES TIMEOUT 30)

    add_executable(stratum_fuzz_test test/stratum_fuzz_test.cpp)
    target_include_directories(stratum_fuzz_test PRIVATE src)
    target_link_libraries(stratum_fuzz_test PRIVATE floppa_crypto floppa_net)
    add_test(NAME stratum_fuzz_test COMMAND stratum_fuzz_test)
    set_tests_properties(stratum_fuzz_test PROPERTIES TIMEOUT 60)

    if(TARGET floppa_gpu_opencl)
        add_executable(opencl_selftest test/opencl_selftest.cpp)
        target_include_directories(opencl_selftest PRIVATE src)
        target_link_libraries(opencl_selftest PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_selftest COMMAND opencl_selftest)
        set_tests_properties(opencl_selftest PROPERTIES TIMEOUT 30)

        add_executable(opencl_progpow_test test/opencl_progpow_test.cpp)
        target_include_directories(opencl_progpow_test PRIVATE src)
        target_link_libraries(opencl_progpow_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_progpow_test COMMAND opencl_progpow_test)
        set_tests_properties(opencl_progpow_test PROPERTIES TIMEOUT 30)

        add_executable(opencl_firopow_test test/opencl_firopow_test.cpp)
        target_include_directories(opencl_firopow_test PRIVATE src)
        target_link_libraries(opencl_firopow_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_firopow_test COMMAND opencl_firopow_test)
        set_tests_properties(opencl_firopow_test PROPERTIES TIMEOUT 60)

        add_executable(opencl_evrprogpow_test test/opencl_evrprogpow_test.cpp)
        target_include_directories(opencl_evrprogpow_test PRIVATE src)
        target_link_libraries(opencl_evrprogpow_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_evrprogpow_test COMMAND opencl_evrprogpow_test)
        set_tests_properties(opencl_evrprogpow_test PROPERTIES TIMEOUT 120)

        add_executable(opencl_etchash_test test/opencl_etchash_test.cpp)
        target_include_directories(opencl_etchash_test PRIVATE src)
        target_link_libraries(opencl_etchash_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_etchash_test COMMAND opencl_etchash_test)
        set_tests_properties(opencl_etchash_test PROPERTIES TIMEOUT 30)

        add_executable(opencl_alephium_test test/opencl_alephium_test.cpp)
        target_include_directories(opencl_alephium_test PRIVATE src)
        target_link_libraries(opencl_alephium_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_alephium_test COMMAND opencl_alephium_test)
        set_tests_properties(opencl_alephium_test PROPERTIES TIMEOUT 120)

        add_executable(opencl_kheavyhash_test test/opencl_kheavyhash_test.cpp)
        target_include_directories(opencl_kheavyhash_test PRIVATE src)
        target_link_libraries(opencl_kheavyhash_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_kheavyhash_test COMMAND opencl_kheavyhash_test)
        set_tests_properties(opencl_kheavyhash_test PROPERTIES TIMEOUT 120)

        add_executable(opencl_sha256d_test test/opencl_sha256d_test.cpp)
        target_include_directories(opencl_sha256d_test PRIVATE src)
        target_link_libraries(opencl_sha256d_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_sha256d_test COMMAND opencl_sha256d_test)
        set_tests_properties(opencl_sha256d_test PROPERTIES TIMEOUT 120)

        add_executable(opencl_ethash_test test/opencl_ethash_test.cpp)
        target_include_directories(opencl_ethash_test PRIVATE src)
        target_link_libraries(opencl_ethash_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_ethash_test COMMAND opencl_ethash_test)
        set_tests_properties(opencl_ethash_test PROPERTIES TIMEOUT 120)

        add_executable(opencl_autolykos_test test/opencl_autolykos_test.cpp)
        target_include_directories(opencl_autolykos_test PRIVATE src)
        target_link_libraries(opencl_autolykos_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_autolykos_test COMMAND opencl_autolykos_test)
        set_tests_properties(opencl_autolykos_test PROPERTIES TIMEOUT 600)

        add_executable(opencl_fishhash_test test/opencl_fishhash_test.cpp)
        target_include_directories(opencl_fishhash_test PRIVATE src)
        target_link_libraries(opencl_fishhash_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_fishhash_test COMMAND opencl_fishhash_test)
        set_tests_properties(opencl_fishhash_test PROPERTIES TIMEOUT 900)

        add_executable(opencl_nexapow_test test/opencl_nexapow_test.cpp)
        target_include_directories(opencl_nexapow_test PRIVATE src)
        target_link_libraries(opencl_nexapow_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_nexapow_test COMMAND opencl_nexapow_test)
        set_tests_properties(opencl_nexapow_test PROPERTIES TIMEOUT 600)

        add_executable(opencl_progpow_differential_test test/opencl_progpow_differential_test.cpp)
        target_include_directories(opencl_progpow_differential_test PRIVATE src)
        target_link_libraries(opencl_progpow_differential_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME opencl_progpow_differential_test COMMAND opencl_progpow_differential_test)
        set_tests_properties(opencl_progpow_differential_test PROPERTIES TIMEOUT 300)

        add_executable(gpu_epoch_switch_test test/gpu_epoch_switch_test.cpp)
        target_include_directories(gpu_epoch_switch_test PRIVATE src)
        target_link_libraries(gpu_epoch_switch_test PRIVATE floppa_gpu_opencl floppa_crypto)
        add_test(NAME gpu_epoch_switch_test COMMAND gpu_epoch_switch_test)
        set_tests_properties(gpu_epoch_switch_test PROPERTIES TIMEOUT 60)

        if(FLOPPA_AMD_HWMON_AVAILABLE)
            add_executable(amd_hwmon_test test/amd_hwmon_test.cpp)
            target_include_directories(amd_hwmon_test PRIVATE src)
            target_link_libraries(amd_hwmon_test PRIVATE floppa_hw)
            add_test(NAME amd_hwmon_test COMMAND amd_hwmon_test)
            set_tests_properties(amd_hwmon_test PROPERTIES TIMEOUT 30)
        endif()

        add_executable(amd_adl_test test/amd_adl_test.cpp)
        target_include_directories(amd_adl_test PRIVATE src)
        target_link_libraries(amd_adl_test PRIVATE floppa_hw)
        add_test(NAME amd_adl_test COMMAND amd_adl_test)
        set_tests_properties(amd_adl_test PROPERTIES TIMEOUT 30)

        add_executable(gpu_dag_test test/gpu_dag_test.cpp)
        target_include_directories(gpu_dag_test PRIVATE src)
        target_link_libraries(gpu_dag_test PRIVATE floppa_gpu_opencl)
        add_test(NAME gpu_dag_test COMMAND gpu_dag_test)
        set_tests_properties(gpu_dag_test PROPERTIES TIMEOUT 30)
    endif()

    if(TARGET floppa_gpu_cuda)
        add_executable(cuda_selftest test/cuda_selftest.cpp)
        target_include_directories(cuda_selftest PRIVATE src)
        target_link_libraries(cuda_selftest PRIVATE floppa_gpu_cuda floppa_crypto)
        add_test(NAME cuda_selftest COMMAND cuda_selftest)
        set_tests_properties(cuda_selftest PROPERTIES TIMEOUT 30)

        add_executable(cuda_dag_test test/cuda_dag_test.cpp)
        target_include_directories(cuda_dag_test PRIVATE src)
        target_link_libraries(cuda_dag_test PRIVATE floppa_gpu_cuda floppa_crypto)
        add_test(NAME cuda_dag_test COMMAND cuda_dag_test)
        set_tests_properties(cuda_dag_test PROPERTIES TIMEOUT 60)

        add_executable(cuda_etchash_test test/cuda_etchash_test.cpp)
        target_include_directories(cuda_etchash_test PRIVATE src)
        target_link_libraries(cuda_etchash_test PRIVATE floppa_gpu_cuda floppa_crypto)
        add_test(NAME cuda_etchash_test COMMAND cuda_etchash_test)
        set_tests_properties(cuda_etchash_test PROPERTIES TIMEOUT 60)

        add_executable(cuda_pow_test test/cuda_pow_test.cpp)
        target_include_directories(cuda_pow_test PRIVATE src)
        target_link_libraries(cuda_pow_test PRIVATE floppa_gpu_cuda floppa_crypto)
        add_test(NAME cuda_pow_test COMMAND cuda_pow_test)
        set_tests_properties(cuda_pow_test PROPERTIES TIMEOUT 900)

        add_executable(cuda_sha256d_test test/cuda_sha256d_test.cpp)
        target_include_directories(cuda_sha256d_test PRIVATE src)
        target_link_libraries(cuda_sha256d_test PRIVATE floppa_gpu_cuda floppa_crypto)
        add_test(NAME cuda_sha256d_test COMMAND cuda_sha256d_test)
        set_tests_properties(cuda_sha256d_test PROPERTIES TIMEOUT 120)

        add_executable(cuda_firopow_test test/cuda_firopow_test.cpp)
        target_include_directories(cuda_firopow_test PRIVATE src)
        target_link_libraries(cuda_firopow_test PRIVATE floppa_gpu_cuda floppa_crypto)
        add_test(NAME cuda_firopow_test COMMAND cuda_firopow_test)
        set_tests_properties(cuda_firopow_test PROPERTIES TIMEOUT 180)

        add_executable(cuda_progpow_test test/cuda_progpow_test.cpp)
        target_include_directories(cuda_progpow_test PRIVATE src)
        target_link_libraries(cuda_progpow_test PRIVATE floppa_gpu_cuda floppa_crypto)
        add_test(NAME cuda_progpow_test COMMAND cuda_progpow_test)
        set_tests_properties(cuda_progpow_test PROPERTIES TIMEOUT 120)
    endif()

    if(FLOPPA_TLS_AVAILABLE)
        add_executable(tls_selftest test/tls_selftest.cpp)
        target_include_directories(tls_selftest PRIVATE src)
        target_link_libraries(tls_selftest PRIVATE floppa_net floppa_util)
    endif()

    add_executable(engine_bench test/engine_bench.cpp)
    target_include_directories(engine_bench PRIVATE src)
    target_link_libraries(engine_bench PRIVATE floppa_crypto floppa_cpu floppa_util floppa_verus_session
                          Threads::Threads)
    if(TARGET floppa_randomx_session)
        target_link_libraries(engine_bench PRIVATE floppa_randomx_session)
    endif()
    if(TARGET floppa_pow_session)
        target_link_libraries(engine_bench PRIVATE floppa_pow_session)
    endif()
    if(TARGET floppa_gpu_opencl)
        target_link_libraries(engine_bench PRIVATE floppa_gpu_opencl)
    endif()

    if(TARGET floppa_gpu_opencl)
        add_executable(nexa_pool_live_test test/nexa_pool_live_test.cpp)
        target_include_directories(nexa_pool_live_test PRIVATE src)
        target_link_libraries(nexa_pool_live_test PRIVATE floppa_gpu_opencl floppa_net floppa_crypto floppa_util)

        add_executable(kernel_info test/kernel_info.cpp)
        target_include_directories(kernel_info PRIVATE src)
        target_link_libraries(kernel_info PRIVATE floppa_gpu_opencl floppa_crypto)
    endif()

    set(FLOPPA_GPU_BOUND_TESTS "")
    foreach(_t opencl_selftest opencl_progpow_test opencl_firopow_test opencl_evrprogpow_test opencl_progpow_differential_test
               opencl_etchash_test opencl_ethash_test opencl_kheavyhash_test opencl_sha256d_test opencl_alephium_test opencl_autolykos_test opencl_fishhash_test opencl_nexapow_test
               gpu_epoch_switch_test
               cuda_selftest cuda_dag_test cuda_etchash_test cuda_progpow_test cuda_firopow_test cuda_pow_test cuda_sha256d_test)
        if(TEST ${_t})
            list(APPEND FLOPPA_GPU_BOUND_TESTS ${_t})
        endif()
    endforeach()
    if(FLOPPA_GPU_BOUND_TESTS)
        set_tests_properties(${FLOPPA_GPU_BOUND_TESTS} PROPERTIES
                             LABELS "needs_gpu"
                             SKIP_RETURN_CODE 77)
    endif()


endif()

if(FLOPPA_BUILD_TESTS)
    add_executable(cpu_backend_test test/cpu_backend_test.cpp)
    target_link_libraries(cpu_backend_test PRIVATE floppa_cpu)
    add_test(NAME cpu_backend_test COMMAND cpu_backend_test)
    set_tests_properties(cpu_backend_test PROPERTIES TIMEOUT 180)

    add_executable(cpu_arch_test test/cpu_arch_test.cpp)
    target_link_libraries(cpu_arch_test PRIVATE floppa_cpu)
    add_test(NAME cpu_arch_test COMMAND cpu_arch_test)
    set_tests_properties(cpu_arch_test PROPERTIES TIMEOUT 60)

    add_executable(cpu_thermal_test test/cpu_thermal_test.cpp)
    target_link_libraries(cpu_thermal_test PRIVATE floppa_cpu)
    add_test(NAME cpu_thermal_test COMMAND cpu_thermal_test)
    set_tests_properties(cpu_thermal_test PROPERTIES TIMEOUT 60)

    add_executable(cli_fuzz_test test/cli_fuzz_test.cpp)
    target_link_libraries(cli_fuzz_test PRIVATE floppa_cli)
    add_test(NAME cli_fuzz_test COMMAND cli_fuzz_test)
    set_tests_properties(cli_fuzz_test PROPERTIES TIMEOUT 60)

    add_executable(gpu_batch_policy_test test/gpu_batch_policy_test.cpp)
    target_include_directories(gpu_batch_policy_test PRIVATE src)
    add_test(NAME gpu_batch_policy_test COMMAND gpu_batch_policy_test)
    set_tests_properties(gpu_batch_policy_test PROPERTIES TIMEOUT 30)

    add_executable(duty_cycle_test test/duty_cycle_test.cpp)
    target_include_directories(duty_cycle_test PRIVATE src)
    target_link_libraries(duty_cycle_test PRIVATE Threads::Threads)
    add_test(NAME duty_cycle_test COMMAND duty_cycle_test)
    set_tests_properties(duty_cycle_test PROPERTIES TIMEOUT 30)

    add_executable(share_target_test test/share_target_test.cpp)
    target_include_directories(share_target_test PRIVATE src)
    add_test(NAME share_target_test COMMAND share_target_test)
    set_tests_properties(share_target_test PROPERTIES TIMEOUT 30)

    add_executable(cli_sessions_test test/cli_sessions_test.cpp)
    target_link_libraries(cli_sessions_test PRIVATE floppa_cli)
    add_test(NAME cli_sessions_test COMMAND cli_sessions_test)
    set_tests_properties(cli_sessions_test PROPERTIES TIMEOUT 30)

    add_executable(gpu_host_safety_test test/gpu_host_safety_test.cpp)
    target_link_libraries(gpu_host_safety_test PRIVATE floppa_crypto)
    add_test(NAME gpu_host_safety_test COMMAND gpu_host_safety_test)

    if(MSVC)
        add_executable(engine_codepage_test test/engine_codepage_test.cpp asset/floppaminer.manifest)
        add_dependencies(engine_codepage_test floppaminer)
        add_test(NAME engine_codepage_test COMMAND engine_codepage_test "$<TARGET_FILE:floppaminer>")
        set_tests_properties(engine_codepage_test PROPERTIES TIMEOUT 60)
    endif()

    add_executable(opencl_lifecycle_test test/opencl_lifecycle_test.cpp
        src/gpu/opencl/gpu_miner.cpp src/gpu/opencl/gpu_dag.cpp src/gpu/opencl/opencl_backend.cpp
        src/gpu/opencl/autolykos_opencl.cpp src/gpu/opencl/fishhash_opencl.cpp src/gpu/opencl/nexapow_opencl.cpp)
    target_include_directories(opencl_lifecycle_test PRIVATE src third_party/OpenCL-Headers)
    target_compile_definitions(opencl_lifecycle_test PRIVATE CL_TARGET_OPENCL_VERSION=120)
    target_link_libraries(opencl_lifecycle_test PRIVATE floppa_crypto floppa_util Threads::Threads)
    add_test(NAME opencl_lifecycle_test COMMAND opencl_lifecycle_test)
    set_tests_properties(opencl_lifecycle_test PROPERTIES TIMEOUT 60)

    if(WIN32 OR OpenSSL_FOUND)
        add_executable(etchash_consensus_test test/etchash_consensus_test.cpp)
        target_link_libraries(etchash_consensus_test PRIVATE floppa_crypto)
        if(WIN32)
            target_link_libraries(etchash_consensus_test PRIVATE bcrypt)
        else()
            target_link_libraries(etchash_consensus_test PRIVATE OpenSSL::Crypto)
        endif()
        add_test(NAME etchash_consensus_test COMMAND etchash_consensus_test)
        set_tests_properties(etchash_consensus_test PROPERTIES TIMEOUT 180)
    endif()

    if(NOT WIN32)
        add_executable(thread_priority_test test/thread_priority_test.cpp)
        target_link_libraries(thread_priority_test PRIVATE floppa_cpu)
        add_test(NAME thread_priority_test COMMAND thread_priority_test)
        set_tests_properties(thread_priority_test PROPERTIES TIMEOUT 30)

        add_executable(socket_sigpipe_test test/socket_sigpipe_test.cpp)
        target_link_libraries(socket_sigpipe_test PRIVATE floppa_net)
        add_test(NAME socket_sigpipe_test COMMAND socket_sigpipe_test)
        set_tests_properties(socket_sigpipe_test PROPERTIES TIMEOUT 30)

        add_executable(ca_bundle_test test/ca_bundle_test.cpp)
        target_include_directories(ca_bundle_test PRIVATE src)
        add_test(NAME ca_bundle_test COMMAND ca_bundle_test)
        set_tests_properties(ca_bundle_test PROPERTIES TIMEOUT 30)
    endif()

    add_executable(cryptonote_protocol_test test/cryptonote_protocol_test.cpp)
    target_link_libraries(cryptonote_protocol_test PRIVATE floppa_net)
    add_test(NAME cryptonote_protocol_test COMMAND cryptonote_protocol_test)
    set_tests_properties(cryptonote_protocol_test PROPERTIES TIMEOUT 60)

    add_executable(cryptonote_client_test test/cryptonote_client_test.cpp)
    target_link_libraries(cryptonote_client_test PRIVATE floppa_net)
    add_test(NAME cryptonote_client_test COMMAND cryptonote_client_test)
    set_tests_properties(cryptonote_client_test PROPERTIES TIMEOUT 60)

    add_executable(verus_protocol_test test/verus_protocol_test.cpp)
    target_link_libraries(verus_protocol_test PRIVATE floppa_net)
    add_test(NAME verus_protocol_test COMMAND verus_protocol_test)
    set_tests_properties(verus_protocol_test PROPERTIES TIMEOUT 60)

    add_executable(verus_session_test test/verus_session_test.cpp)
    target_link_libraries(verus_session_test PRIVATE floppa_verus_session)
    add_test(NAME verus_session_test COMMAND verus_session_test)
    set_tests_properties(verus_session_test PROPERTIES TIMEOUT 300)

    add_executable(verus_fuzz_test test/verus_fuzz_test.cpp)
    target_link_libraries(verus_fuzz_test PRIVATE floppa_net)
    add_test(NAME verus_fuzz_test COMMAND verus_fuzz_test)
    set_tests_properties(verus_fuzz_test PROPERTIES TIMEOUT 180)

    add_executable(failback_policy_test test/failback_policy_test.cpp)
    target_include_directories(failback_policy_test PRIVATE src)
    add_test(NAME failback_policy_test COMMAND failback_policy_test)
    set_tests_properties(failback_policy_test PROPERTIES TIMEOUT 30)

    add_executable(pool_link_gate_test test/pool_link_gate_test.cpp)
    target_include_directories(pool_link_gate_test PRIVATE src)
    target_link_libraries(pool_link_gate_test PRIVATE Threads::Threads)
    add_test(NAME pool_link_gate_test COMMAND pool_link_gate_test)
    set_tests_properties(pool_link_gate_test PROPERTIES TIMEOUT 30)

    add_executable(pool_failback_test test/pool_failback_test.cpp)
    target_link_libraries(pool_failback_test PRIVATE floppa_net)
    add_test(NAME pool_failback_test COMMAND pool_failback_test)
    set_tests_properties(pool_failback_test PROPERTIES TIMEOUT 240)

    add_executable(pool_failover_chain_test test/pool_failover_chain_test.cpp)
    target_link_libraries(pool_failover_chain_test PRIVATE floppa_net)
    add_test(NAME pool_failover_chain_test COMMAND pool_failover_chain_test)
    set_tests_properties(pool_failover_chain_test PROPERTIES TIMEOUT 240)

    if(FLOPPA_RANDOMX_AVAILABLE)
        add_executable(randomx_engine_test test/randomx_engine_test.cpp)
        target_link_libraries(randomx_engine_test PRIVATE floppa_cpu)
        add_test(NAME randomx_engine_test COMMAND randomx_engine_test)
        set_tests_properties(randomx_engine_test PROPERTIES TIMEOUT 120)
        add_test(NAME randomx_dataset_test COMMAND randomx_engine_test --full-dataset)
        set_tests_properties(randomx_dataset_test PROPERTIES TIMEOUT 300 LABELS "needs_large_memory")

        add_executable(randomx_session_test test/randomx_session_test.cpp)
        target_link_libraries(randomx_session_test PRIVATE floppa_randomx_session)
        add_test(NAME randomx_session_test COMMAND randomx_session_test)
        set_tests_properties(randomx_session_test PROPERTIES TIMEOUT 180)

        add_executable(cpu_tuning_test test/cpu_tuning_test.cpp)
        target_link_libraries(cpu_tuning_test PRIVATE floppa_randomx_session)
        add_test(NAME cpu_tuning_test COMMAND cpu_tuning_test)
        set_tests_properties(cpu_tuning_test PROPERTIES TIMEOUT 30)
    endif()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME windows_examples_test COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test/windows_examples_test.py" --miner $<TARGET_FILE:floppaminer>)
        set_tests_properties(windows_examples_test PROPERTIES TIMEOUT 60)
        add_test(NAME build_info_test COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test/build_info_test.py" --miner $<TARGET_FILE:floppaminer>
            --build-info "${CMAKE_BINARY_DIR}/BUILD-INFO.txt")
        set_tests_properties(build_info_test PROPERTIES TIMEOUT 30)
        add_test(NAME log_wrapper_test COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test/log_wrapper_test.py")
        set_tests_properties(log_wrapper_test PROPERTIES TIMEOUT 30)
    endif()

    if(NOT FLOPPA_SANITIZER STREQUAL "none")
        set(_floppa_asan_runtime_dir "")
        if(MSVC AND FLOPPA_SANITIZER STREQUAL "address")
            get_filename_component(_floppa_asan_runtime_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        endif()
        get_property(_floppa_all_tests DIRECTORY PROPERTY TESTS)
        foreach(_t IN LISTS _floppa_all_tests)
            get_test_property(${_t} TIMEOUT _floppa_timeout)
            if(_floppa_timeout)
                math(EXPR _floppa_timeout "${_floppa_timeout} * 5")
                set_tests_properties(${_t} PROPERTIES TIMEOUT ${_floppa_timeout})
            endif()
            if(_floppa_asan_runtime_dir)
                set_tests_properties(${_t} PROPERTIES
                    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_floppa_asan_runtime_dir}")
            endif()
        endforeach()
    endif()
endif()

option(FLOPPA_BUILD_GUI "Build the desktop GUI (floppaminer-gui, FLTK) next to the miner" OFF)
if(FLOPPA_BUILD_GUI)
    add_subdirectory(src/gui)
endif()
