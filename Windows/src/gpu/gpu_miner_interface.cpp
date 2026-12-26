#include "gpu_miner_interface.hpp"

#include <stdexcept>
#include <string>

#ifdef FLOPPA_HAVE_OPENCL
#include "opencl/gpu_miner.hpp"
#include "opencl/opencl_backend.hpp"
#endif

#ifdef FLOPPA_HAVE_CUDA
#include "cuda/cuda_backend.hpp"
#include "cuda/cuda_miner.hpp"
#endif

#if !defined(_WIN32) && defined(FLOPPA_HAVE_OPENCL)
#include "opencl/opencl_runtime.hpp"
#endif
#if !defined(_WIN32) && defined(FLOPPA_HAVE_CUDA)
#include "cuda/cuda_driver.hpp"
#endif

#ifndef FLOPPA_CUDA_OLDEST_ARCH
#define FLOPPA_CUDA_OLDEST_ARCH 0
#endif

namespace floppa {

std::vector<GpuDeviceInfo> enumerate_gpu_devices(GpuBackendPreference preference, bool cuda_serves_algorithm) {
    std::vector<GpuDeviceInfo> opencl_devices, cuda_devices;
#ifdef FLOPPA_HAVE_CUDA
    if (preference != GpuBackendPreference::OpenCl) cuda_devices = enumerate_cuda_devices();
#endif
#ifdef FLOPPA_HAVE_OPENCL
    if (preference != GpuBackendPreference::Cuda) opencl_devices = enumerate_opencl_devices();
#endif
    return combine_gpu_devices(opencl_devices, cuda_devices, preference, FLOPPA_CUDA_OLDEST_ARCH, cuda_serves_algorithm);
}

std::unique_ptr<IGpuMiner> create_gpu_miner(const GpuDeviceInfo& device) {
    (void)device;
#ifdef FLOPPA_HAVE_CUDA
    if (device.backend == GpuBackend::Cuda) return std::make_unique<CudaMiner>(device);
#endif
#ifdef FLOPPA_HAVE_OPENCL
    if (device.backend == GpuBackend::OpenCL) return std::make_unique<GpuMiner>(device);
#endif
    throw std::runtime_error("The selected GPU backend is not available in this build");
}

std::vector<std::string> gpu_runtime_notes(GpuBackendPreference preference) {
    std::vector<std::string> notes;
    (void)preference;
#if !defined(_WIN32) && defined(FLOPPA_HAVE_CUDA)
    if (preference != GpuBackendPreference::OpenCl && !cuda_driver_loaded())
        notes.emplace_back("CUDA: the NVIDIA driver library libcuda.so.1 was not found, so no CUDA device is available "
                           "(install the NVIDIA proprietary driver to mine on an NVIDIA GPU with CUDA).");
#endif
#ifdef FLOPPA_HAVE_CUDA
    if (preference != GpuBackendPreference::OpenCl && FLOPPA_CUDA_OLDEST_ARCH > 0) {
        for (const auto& device : enumerate_cuda_devices()) {
            if (cuda_device_has_kernels(device, FLOPPA_CUDA_OLDEST_ARCH)) continue;
            notes.emplace_back("CUDA: " + device.device_name + " (compute capability " +
                               std::to_string(device.compute_capability / 10) + "." +
                               std::to_string(device.compute_capability % 10) +
                               ") is older than the oldest CUDA kernel in this build (sm_" +
                               std::to_string(FLOPPA_CUDA_OLDEST_ARCH) +
                               "), so CUDA does not use it; with --backend auto its OpenCL device is used when present.");
        }
    }
#endif
#if !defined(_WIN32) && defined(FLOPPA_HAVE_OPENCL)
    if (preference != GpuBackendPreference::Cuda && !opencl_runtime_loaded())
        notes.emplace_back("OpenCL: the OpenCL ICD loader libOpenCL.so.1 was not found, so no OpenCL device is available "
                           "(Debian/Ubuntu: apt install ocl-icd-libopencl1, plus the OpenCL driver of your GPU).");
#endif
    return notes;
}

}
