#include "cuda_backend.hpp"

#include <cuda_runtime.h>

#include <stdexcept>
#include <string>
#include <cstdio>

namespace floppa {
namespace {

void check(cudaError_t err, const char* what) {
    if (err != cudaSuccess) throw std::runtime_error(std::string(what) + " failed: " + cudaGetErrorString(err));
}

__global__ void fnv1a_test_kernel(const uint32_t* u, const uint32_t* v, uint32_t* out) {
    out[0] = (u[0] ^ v[0]) * 0x01000193u;
}

struct CudaSelfTestBuffers {
    void* u = nullptr;
    void* v = nullptr;
    void* out = nullptr;
    ~CudaSelfTestBuffers() {
        if (u) cudaFree(u);
        if (v) cudaFree(v);
        if (out) cudaFree(out);
    }
};

}

std::vector<GpuDeviceInfo> enumerate_cuda_devices() {
    std::vector<GpuDeviceInfo> result;

    int count = 0;
    if (cudaGetDeviceCount(&count) != cudaSuccess) return result;

    result.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        cudaDeviceProp props{};
        if (cudaGetDeviceProperties(&props, i) != cudaSuccess) continue;
        GpuDeviceInfo info;
        info.backend = GpuBackend::Cuda;
        info.platform_name = "CUDA";
        info.device_name = props.name;
        info.platform_index = 0;
        info.device_index = i;
        info.compute_capability = props.major * 10 + props.minor;
        char pci_bus_id[64]{};
        if (cudaDeviceGetPCIBusId(pci_bus_id, sizeof(pci_bus_id), i) == cudaSuccess) {
            unsigned domain = 0, bus = 0, slot = 0, function = 0;
            if (std::sscanf(pci_bus_id, "%x:%x:%x.%x", &domain, &bus, &slot, &function) == 4) {
                char id[64];
                std::snprintf(id, sizeof(id), "pci:%04x:%02x:%02x.%x", domain, bus, slot, function);
                info.physical_id = id;
            }
        }
        result.push_back(info);
    }
    return result;
}

uint32_t run_cuda_fnv1a_selftest(const GpuDeviceInfo& device, uint32_t u, uint32_t v) {
    check(cudaSetDevice(device.device_index), "cudaSetDevice");

    CudaSelfTestBuffers bufs;
    check(cudaMalloc(&bufs.u, sizeof(uint32_t)), "cudaMalloc(u)");
    check(cudaMalloc(&bufs.v, sizeof(uint32_t)), "cudaMalloc(v)");
    check(cudaMalloc(&bufs.out, sizeof(uint32_t)), "cudaMalloc(out)");

    check(cudaMemcpy(bufs.u, &u, sizeof(uint32_t), cudaMemcpyHostToDevice), "cudaMemcpy(u)");
    check(cudaMemcpy(bufs.v, &v, sizeof(uint32_t), cudaMemcpyHostToDevice), "cudaMemcpy(v)");

    fnv1a_test_kernel<<<1, 1>>>(static_cast<const uint32_t*>(bufs.u), static_cast<const uint32_t*>(bufs.v),
                                static_cast<uint32_t*>(bufs.out));
    check(cudaGetLastError(), "fnv1a_test_kernel launch");
    check(cudaDeviceSynchronize(), "cudaDeviceSynchronize");

    uint32_t result = 0;
    check(cudaMemcpy(&result, bufs.out, sizeof(uint32_t), cudaMemcpyDeviceToHost), "cudaMemcpy(out)");
    return result;
}

}
