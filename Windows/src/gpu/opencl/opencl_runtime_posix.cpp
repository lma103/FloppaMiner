#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#include <CL/cl.h>
#include <CL/cl_ext.h>

#include <dlfcn.h>

#include <initializer_list>

#include "opencl_runtime.hpp"

namespace {

void* runtime_handle() {
    static void* const handle = [] {
        for (const char* name : {"libOpenCL.so.1", "libOpenCL.so"})
            if (void* h = dlopen(name, RTLD_NOW | RTLD_LOCAL)) return h;
        return static_cast<void*>(nullptr);
    }();
    return handle;
}

template <class Fn> Fn runtime_symbol(const char* name) {
    void* const handle = runtime_handle();
    return handle ? reinterpret_cast<Fn>(dlsym(handle, name)) : nullptr;
}

}

namespace floppa {

bool opencl_runtime_loaded() { return runtime_handle() != nullptr; }

}

#define FLOPPA_CL_STATUS(name, params, args)                                          \
    CL_API_ENTRY cl_int CL_API_CALL name params {                                     \
        static const auto fn = runtime_symbol<decltype(&::name)>(#name);              \
        return fn ? fn args : CL_PLATFORM_NOT_FOUND_KHR;                              \
    }

#define FLOPPA_CL_OBJECT(type, name, params, args)                                    \
    CL_API_ENTRY type CL_API_CALL name params {                                       \
        static const auto fn = runtime_symbol<decltype(&::name)>(#name);              \
        if (fn) return fn args;                                                       \
        if (errcode_ret) *errcode_ret = CL_PLATFORM_NOT_FOUND_KHR;                    \
        return nullptr;                                                               \
    }

extern "C" {

CL_API_ENTRY cl_int CL_API_CALL clGetPlatformIDs(cl_uint num_entries, cl_platform_id* platforms,
                                                 cl_uint* num_platforms) {
    static const auto fn = runtime_symbol<decltype(&::clGetPlatformIDs)>("clGetPlatformIDs");
    if (fn) return fn(num_entries, platforms, num_platforms);
    if (num_platforms) *num_platforms = 0;
    return CL_PLATFORM_NOT_FOUND_KHR;
}

FLOPPA_CL_STATUS(clGetPlatformInfo,
                 (cl_platform_id platform, cl_platform_info param_name, size_t param_value_size, void* param_value,
                  size_t* param_value_size_ret),
                 (platform, param_name, param_value_size, param_value, param_value_size_ret))

FLOPPA_CL_STATUS(clGetDeviceIDs,
                 (cl_platform_id platform, cl_device_type device_type, cl_uint num_entries, cl_device_id* devices,
                  cl_uint* num_devices),
                 (platform, device_type, num_entries, devices, num_devices))

FLOPPA_CL_STATUS(clGetDeviceInfo,
                 (cl_device_id device, cl_device_info param_name, size_t param_value_size, void* param_value,
                  size_t* param_value_size_ret),
                 (device, param_name, param_value_size, param_value, param_value_size_ret))

FLOPPA_CL_OBJECT(cl_context, clCreateContext,
                 (const cl_context_properties* properties, cl_uint num_devices, const cl_device_id* devices,
                  void(CL_CALLBACK* pfn_notify)(const char*, const void*, size_t, void*), void* user_data,
                  cl_int* errcode_ret),
                 (properties, num_devices, devices, pfn_notify, user_data, errcode_ret))

FLOPPA_CL_STATUS(clReleaseContext, (cl_context context), (context))

FLOPPA_CL_OBJECT(cl_command_queue, clCreateCommandQueue,
                 (cl_context context, cl_device_id device, cl_command_queue_properties properties,
                  cl_int* errcode_ret),
                 (context, device, properties, errcode_ret))

FLOPPA_CL_STATUS(clReleaseCommandQueue, (cl_command_queue command_queue), (command_queue))

FLOPPA_CL_OBJECT(cl_mem, clCreateBuffer,
                 (cl_context context, cl_mem_flags flags, size_t size, void* host_ptr, cl_int* errcode_ret),
                 (context, flags, size, host_ptr, errcode_ret))

FLOPPA_CL_STATUS(clReleaseMemObject, (cl_mem memobj), (memobj))

FLOPPA_CL_OBJECT(cl_program, clCreateProgramWithSource,
                 (cl_context context, cl_uint count, const char** strings, const size_t* lengths,
                  cl_int* errcode_ret),
                 (context, count, strings, lengths, errcode_ret))

FLOPPA_CL_STATUS(clReleaseProgram, (cl_program program), (program))

FLOPPA_CL_STATUS(clBuildProgram,
                 (cl_program program, cl_uint num_devices, const cl_device_id* device_list, const char* options,
                  void(CL_CALLBACK* pfn_notify)(cl_program, void*), void* user_data),
                 (program, num_devices, device_list, options, pfn_notify, user_data))

FLOPPA_CL_STATUS(clGetProgramInfo,
                 (cl_program program, cl_program_info param_name, size_t param_value_size, void* param_value,
                  size_t* param_value_size_ret),
                 (program, param_name, param_value_size, param_value, param_value_size_ret))

FLOPPA_CL_STATUS(clGetProgramBuildInfo,
                 (cl_program program, cl_device_id device, cl_program_build_info param_name,
                  size_t param_value_size, void* param_value, size_t* param_value_size_ret),
                 (program, device, param_name, param_value_size, param_value, param_value_size_ret))

FLOPPA_CL_OBJECT(cl_kernel, clCreateKernel, (cl_program program, const char* kernel_name, cl_int* errcode_ret),
                 (program, kernel_name, errcode_ret))

FLOPPA_CL_STATUS(clReleaseKernel, (cl_kernel kernel), (kernel))

FLOPPA_CL_STATUS(clSetKernelArg, (cl_kernel kernel, cl_uint arg_index, size_t arg_size, const void* arg_value),
                 (kernel, arg_index, arg_size, arg_value))

FLOPPA_CL_STATUS(clGetKernelWorkGroupInfo,
                 (cl_kernel kernel, cl_device_id device, cl_kernel_work_group_info param_name,
                  size_t param_value_size, void* param_value, size_t* param_value_size_ret),
                 (kernel, device, param_name, param_value_size, param_value, param_value_size_ret))

FLOPPA_CL_STATUS(clFinish, (cl_command_queue command_queue), (command_queue))

FLOPPA_CL_STATUS(clEnqueueReadBuffer,
                 (cl_command_queue command_queue, cl_mem buffer, cl_bool blocking_read, size_t offset, size_t size,
                  void* ptr, cl_uint num_events_in_wait_list, const cl_event* event_wait_list, cl_event* event),
                 (command_queue, buffer, blocking_read, offset, size, ptr, num_events_in_wait_list,
                  event_wait_list, event))

FLOPPA_CL_STATUS(clEnqueueWriteBuffer,
                 (cl_command_queue command_queue, cl_mem buffer, cl_bool blocking_write, size_t offset,
                  size_t size, const void* ptr, cl_uint num_events_in_wait_list, const cl_event* event_wait_list,
                  cl_event* event),
                 (command_queue, buffer, blocking_write, offset, size, ptr, num_events_in_wait_list,
                  event_wait_list, event))

FLOPPA_CL_STATUS(clEnqueueNDRangeKernel,
                 (cl_command_queue command_queue, cl_kernel kernel, cl_uint work_dim,
                  const size_t* global_work_offset, const size_t* global_work_size, const size_t* local_work_size,
                  cl_uint num_events_in_wait_list, const cl_event* event_wait_list, cl_event* event),
                 (command_queue, kernel, work_dim, global_work_offset, global_work_size, local_work_size,
                  num_events_in_wait_list, event_wait_list, event))

}
