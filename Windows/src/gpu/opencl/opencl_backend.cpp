#include "opencl_backend.hpp"
#include "device_queries.hpp"

#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#include <CL/cl.h>

#include <stdexcept>
#include <string>

namespace floppa {
namespace {

std::string cl_device_name(cl_device_id device) {
    return opencl_detail::device_string(device, CL_DEVICE_NAME);
}

std::string cl_platform_name(cl_platform_id platform) {
    size_t size = 0;
    opencl_detail::check(clGetPlatformInfo(platform, CL_PLATFORM_NAME, 0, nullptr, &size), "clGetPlatformInfo (name size)");
    if (size == 0) return {};
    std::string name(size, '\0');
    opencl_detail::check(clGetPlatformInfo(platform, CL_PLATFORM_NAME, size, name.data(), nullptr), "clGetPlatformInfo (name)");
    while (!name.empty() && name.back() == '\0') name.pop_back();
    return name;
}

void check(cl_int err, const char* what) {
    if (err != CL_SUCCESS)
        throw std::runtime_error(std::string(what) + " failed with OpenCL error code " + std::to_string(err));
}

struct OpenClSelfTestResources {
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_program program = nullptr;
    cl_kernel kernel = nullptr;
    cl_mem buf_u = nullptr;
    cl_mem buf_v = nullptr;
    cl_mem buf_out = nullptr;

    ~OpenClSelfTestResources() {
        if (buf_out) clReleaseMemObject(buf_out);
        if (buf_v) clReleaseMemObject(buf_v);
        if (buf_u) clReleaseMemObject(buf_u);
        if (kernel) clReleaseKernel(kernel);
        if (program) clReleaseProgram(program);
        if (queue) clReleaseCommandQueue(queue);
        if (context) clReleaseContext(context);
    }
};

constexpr const char* kFnv1aKernelSource = R"CLC(
__kernel void fnv1a_test(__global const uint* u, __global const uint* v, __global uint* out) {
    out[0] = (u[0] ^ v[0]) * 0x01000193u;
}
)CLC";

std::vector<cl_platform_id> get_platforms() {
    return opencl_detail::get_platforms();
}

std::vector<cl_device_id> get_devices(cl_platform_id platform) {
    return opencl_detail::get_devices(platform);
}

}

std::vector<GpuDeviceInfo> enumerate_opencl_devices() {
    std::vector<GpuDeviceInfo> result;

    const auto platforms = get_platforms();
    for (size_t p = 0; p < platforms.size(); ++p) {
        const auto devices = get_devices(platforms[p]);
        const std::string platform_name = cl_platform_name(platforms[p]);
        for (size_t d = 0; d < devices.size(); ++d) {
            cl_device_type type = 0;
            check(clGetDeviceInfo(devices[d], CL_DEVICE_TYPE, sizeof(type), &type, nullptr), "clGetDeviceInfo (type)");
            if ((type & CL_DEVICE_TYPE_GPU) == 0) continue;
            GpuDeviceInfo info;
            info.backend = GpuBackend::OpenCL;
            info.platform_name = platform_name;
            info.device_name = cl_device_name(devices[d]);
            info.platform_index = static_cast<int>(p);
            info.device_index = static_cast<int>(d);
            info.physical_id = opencl_detail::physical_id(devices[d]);
            result.push_back(info);
        }
    }
    return result;
}

uint32_t run_opencl_fnv1a_selftest(const GpuDeviceInfo& device, uint32_t u, uint32_t v) {
    const auto platforms = get_platforms();
    if (device.platform_index < 0 || static_cast<size_t>(device.platform_index) >= platforms.size())
        throw std::runtime_error("OpenCL platform index out of range");
    const cl_platform_id platform = platforms[static_cast<size_t>(device.platform_index)];

    const auto devices = get_devices(platform);
    if (device.device_index < 0 || static_cast<size_t>(device.device_index) >= devices.size())
        throw std::runtime_error("OpenCL device index out of range");
    const cl_device_id dev = devices[static_cast<size_t>(device.device_index)];

    cl_int err = CL_SUCCESS;
    OpenClSelfTestResources r;

    r.context = clCreateContext(nullptr, 1, &dev, nullptr, nullptr, &err);
    check(err, "clCreateContext");

    r.queue = clCreateCommandQueue(r.context, dev, 0, &err);
    check(err, "clCreateCommandQueue");

    const char* source = kFnv1aKernelSource;
    r.program = clCreateProgramWithSource(r.context, 1, &source, nullptr, &err);
    check(err, "clCreateProgramWithSource");

    err = clBuildProgram(r.program, 1, &dev, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS) {
        size_t log_size = 0;
        clGetProgramBuildInfo(r.program, dev, CL_PROGRAM_BUILD_LOG, 0, nullptr, &log_size);
        std::string log(log_size, '\0');
        if (log_size > 0) clGetProgramBuildInfo(r.program, dev, CL_PROGRAM_BUILD_LOG, log_size, log.data(), nullptr);
        throw std::runtime_error("OpenCL kernel build failed: " + log);
    }

    r.kernel = clCreateKernel(r.program, "fnv1a_test", &err);
    check(err, "clCreateKernel");

    r.buf_u = clCreateBuffer(r.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, sizeof(uint32_t), &u, &err);
    check(err, "clCreateBuffer(u)");
    r.buf_v = clCreateBuffer(r.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, sizeof(uint32_t), &v, &err);
    check(err, "clCreateBuffer(v)");
    r.buf_out = clCreateBuffer(r.context, CL_MEM_WRITE_ONLY, sizeof(uint32_t), nullptr, &err);
    check(err, "clCreateBuffer(out)");

    check(clSetKernelArg(r.kernel, 0, sizeof(cl_mem), &r.buf_u), "clSetKernelArg(0)");
    check(clSetKernelArg(r.kernel, 1, sizeof(cl_mem), &r.buf_v), "clSetKernelArg(1)");
    check(clSetKernelArg(r.kernel, 2, sizeof(cl_mem), &r.buf_out), "clSetKernelArg(2)");

    const size_t global_work_size = 1;
    check(clEnqueueNDRangeKernel(r.queue, r.kernel, 1, nullptr, &global_work_size, nullptr, 0, nullptr, nullptr),
          "clEnqueueNDRangeKernel");

    uint32_t out = 0;
    check(clEnqueueReadBuffer(r.queue, r.buf_out, CL_TRUE, 0, sizeof(uint32_t), &out, 0, nullptr, nullptr),
          "clEnqueueReadBuffer");

    return out;
}

}
