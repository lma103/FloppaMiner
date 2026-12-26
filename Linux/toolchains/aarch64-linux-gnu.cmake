set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_ASM_COMPILER aarch64-linux-gnu-gcc)

set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)
set(ENV{PKG_CONFIG_LIBDIR} "/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/lib/pkgconfig:/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

if(DEFINED ENV{FLOPPA_QEMU_SYSROOT})
    set(CMAKE_CROSSCOMPILING_EMULATOR
        "qemu-aarch64;-L;$ENV{FLOPPA_QEMU_SYSROOT};-E;LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib:/usr/lib/aarch64-linux-gnu")
endif()

if(DEFINED ENV{FLOPPA_CUDA_HOME})
    set(CMAKE_CUDA_COMPILER "$ENV{FLOPPA_CUDA_HOME}/bin/nvcc")
    set(CMAKE_CUDA_HOST_COMPILER aarch64-linux-gnu-g++)
    set(CUDAToolkit_ROOT "$ENV{FLOPPA_CUDA_HOME}")
    set(CMAKE_CUDA_FLAGS_INIT "--threads=0")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    set(CMAKE_EXE_LINKER_FLAGS_INIT "-L$ENV{FLOPPA_CUDA_HOME}/targets/sbsa-linux/lib")
endif()
