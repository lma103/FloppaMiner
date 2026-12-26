cmake_minimum_required(VERSION 3.22)
project(floppaminer_android LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(RX ${CMAKE_CURRENT_SOURCE_DIR}/third_party/RandomX/src)

set(randomx_sources
    ${RX}/aes_hash.cpp ${RX}/argon2_ref.c ${RX}/argon2_ssse3.c ${RX}/argon2_avx2.c ${RX}/bytecode_machine.cpp
    ${RX}/cpu.cpp ${RX}/dataset.cpp ${RX}/soft_aes.cpp ${RX}/virtual_memory.c ${RX}/vm_interpreted.cpp
    ${RX}/allocator.cpp ${RX}/assembly_generator_x86.cpp ${RX}/instruction.cpp ${RX}/randomx.cpp
    ${RX}/superscalar.cpp ${RX}/vm_compiled.cpp ${RX}/vm_interpreted_light.cpp ${RX}/argon2_core.c
    ${RX}/blake2_generator.cpp ${RX}/instructions_portable.cpp ${RX}/reciprocal.c ${RX}/virtual_machine.cpp
    ${RX}/vm_compiled_light.cpp ${RX}/blake2/blake2b.c)

if(ANDROID_ABI STREQUAL "arm64-v8a")
    list(APPEND randomx_sources ${RX}/jit_compiler_a64_static.S ${RX}/jit_compiler_a64.cpp)
    set(FLOPPA_CRYPTO_FLAGS "-march=armv8-a+crypto")
elseif(ANDROID_ABI STREQUAL "x86_64")
    list(APPEND randomx_sources ${RX}/jit_compiler_x86.cpp ${RX}/jit_compiler_x86_static.S)
    set_source_files_properties(${RX}/argon2_ssse3.c PROPERTIES COMPILE_FLAGS -mssse3)
    set_source_files_properties(${RX}/argon2_avx2.c PROPERTIES COMPILE_FLAGS -mavx2)
    set(FLOPPA_CRYPTO_FLAGS "-maes")
else()
    message(FATAL_ERROR "unsupported ABI ${ANDROID_ABI}")
endif()

add_library(floppa_randomx STATIC ${randomx_sources})
target_include_directories(floppa_randomx PUBLIC ${RX})
target_compile_options(floppa_randomx PRIVATE ${FLOPPA_CRYPTO_FLAGS} -O3 -Wno-unused-parameter)
target_compile_definitions(floppa_randomx PRIVATE HAVE_HWCAP)

set(F ${CMAKE_CURRENT_SOURCE_DIR}/floppa)
set(A ${CMAKE_CURRENT_SOURCE_DIR}/android)

add_library(floppaminer SHARED
    ${F}/crypto/verushash.cpp
    ${F}/crypto/sha256.cpp
    ${F}/crypto/sha256d_scan.cpp
    ${F}/cpu/randomx_engine.cpp
    ${F}/net/cryptonote_protocol.cpp
    ${F}/net/cryptonote_client.cpp
    ${F}/net/verus_protocol.cpp
    ${F}/net/verus_client.cpp
    ${F}/net/btc_stratum_protocol.cpp
    ${F}/net/btc_client.cpp
    ${F}/mining/randomx_session.cpp
    ${F}/mining/verus_session.cpp
    ${F}/mining/btc_session.cpp
    ${F}/util/cancellation.cpp
    ${F}/util/sanitize.cpp
    ${A}/console_output_android.cpp
    ${A}/cpu_info_android.cpp
    ${A}/jni_bridge.cpp
    ${A}/jni_env.cpp
    ${A}/jni_transport.cpp
    ${A}/log_ring.cpp
    ${A}/miner_controller.cpp
    ${A}/socket_android.cpp)

target_include_directories(floppaminer PRIVATE
    ${F}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_definitions(floppaminer PRIVATE FLOPPA_ANDROID=1)
target_compile_options(floppaminer PRIVATE -O3 -Wall -Wextra -Wno-unused-parameter -fvisibility=hidden)
set_source_files_properties(${F}/crypto/verushash.cpp PROPERTIES COMPILE_OPTIONS "${FLOPPA_CRYPTO_FLAGS}")
target_link_libraries(floppaminer PRIVATE floppa_randomx log)
target_link_options(floppaminer PRIVATE "-Wl,-z,max-page-size=16384")
target_link_options(floppaminer PRIVATE "-Wl,-Bsymbolic")
