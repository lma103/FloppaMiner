#pragma once

#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#include <CL/cl.h>
#include <CL/cl_ext.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace floppa::opencl_detail {

inline void check(cl_int err, const char* what) {
    if (err != CL_SUCCESS)
        throw std::runtime_error(std::string(what) + " failed with OpenCL error code " + std::to_string(err));
}

inline std::vector<cl_platform_id> get_platforms() {
    cl_uint count = 0;
    const cl_int err = clGetPlatformIDs(0, nullptr, &count);
    if (err == CL_PLATFORM_NOT_FOUND_KHR) return {};
    check(err, "clGetPlatformIDs (count)");
    std::vector<cl_platform_id> platforms(count);
    if (count) check(clGetPlatformIDs(count, platforms.data(), nullptr), "clGetPlatformIDs");
    return platforms;
}

inline std::vector<cl_device_id> get_devices(cl_platform_id platform) {
    cl_uint count = 0;
    const cl_int err = clGetDeviceIDs(platform, CL_DEVICE_TYPE_ALL, 0, nullptr, &count);
    if (err == CL_DEVICE_NOT_FOUND) return {};
    check(err, "clGetDeviceIDs (count)");
    std::vector<cl_device_id> devices(count);
    if (count) check(clGetDeviceIDs(platform, CL_DEVICE_TYPE_ALL, count, devices.data(), nullptr), "clGetDeviceIDs");
    return devices;
}

inline std::string device_string(cl_device_id device, cl_device_info field) {
    size_t size = 0;
    check(clGetDeviceInfo(device, field, 0, nullptr, &size), "clGetDeviceInfo (string size)");
    std::string value(size, '\0');
    if (size) check(clGetDeviceInfo(device, field, size, value.data(), nullptr), "clGetDeviceInfo (string)");
    while (!value.empty() && value.back() == '\0') value.pop_back();
    return value;
}

inline std::string physical_id(cl_device_id device) {
    cl_device_pci_bus_info_khr pci{};
    if (clGetDeviceInfo(device, CL_DEVICE_PCI_BUS_INFO_KHR, sizeof(pci), &pci, nullptr) != CL_SUCCESS)
        return {};
    char id[64];
    std::snprintf(id, sizeof(id), "pci:%04x:%02x:%02x.%x", pci.pci_domain, pci.pci_bus,
                  pci.pci_device, pci.pci_function);
    return id;
}

}
