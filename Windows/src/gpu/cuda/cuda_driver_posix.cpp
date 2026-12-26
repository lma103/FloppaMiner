#include <cuda.h>

#include <dlfcn.h>

#include <initializer_list>

#include "cuda_driver.hpp"

namespace {

void* driver_handle() {
    static void* const handle = [] {
        for (const char* name : {"libcuda.so.1", "libcuda.so"})
            if (void* h = dlopen(name, RTLD_NOW | RTLD_LOCAL)) return h;
        return static_cast<void*>(nullptr);
    }();
    return handle;
}

template <class Fn> Fn driver_symbol(const char* name) {
    void* const handle = driver_handle();
    return handle ? reinterpret_cast<Fn>(dlsym(handle, name)) : nullptr;
}

}

namespace floppa {

bool cuda_driver_loaded() { return driver_handle() != nullptr; }

}

#define FLOPPA_CU_FORWARD(name, params, args)                                         \
    CUresult CUDAAPI name params {                                                    \
        static const auto fn = driver_symbol<decltype(&::name)>(#name);               \
        return fn ? fn args : CUDA_ERROR_SHARED_OBJECT_INIT_FAILED;                   \
    }

extern "C" {

CUresult CUDAAPI cuGetErrorString(CUresult error, const char** pStr) {
    static const auto fn = driver_symbol<decltype(&::cuGetErrorString)>("cuGetErrorString");
    if (fn) return fn(error, pStr);
    if (pStr) *pStr = "the NVIDIA driver library libcuda.so.1 was not found";
    return CUDA_ERROR_SHARED_OBJECT_INIT_FAILED;
}

FLOPPA_CU_FORWARD(cuInit, (unsigned int Flags), (Flags))

FLOPPA_CU_FORWARD(cuModuleLoadDataEx,
                  (CUmodule * module, const void* image, unsigned int numOptions, CUjit_option* options,
                   void** optionValues),
                  (module, image, numOptions, options, optionValues))

FLOPPA_CU_FORWARD(cuModuleGetFunction, (CUfunction * hfunc, CUmodule hmod, const char* name), (hfunc, hmod, name))

FLOPPA_CU_FORWARD(cuModuleUnload, (CUmodule hmod), (hmod))

FLOPPA_CU_FORWARD(cuLaunchKernel,
                  (CUfunction f, unsigned int gridDimX, unsigned int gridDimY, unsigned int gridDimZ,
                   unsigned int blockDimX, unsigned int blockDimY, unsigned int blockDimZ,
                   unsigned int sharedMemBytes, CUstream hStream, void** kernelParams, void** extra),
                  (f, gridDimX, gridDimY, gridDimZ, blockDimX, blockDimY, blockDimZ, sharedMemBytes, hStream,
                   kernelParams, extra))

}
