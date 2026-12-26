#pragma once

#include <filesystem>
#include <initializer_list>
#include <string>
#include <system_error>

namespace floppa {

inline constexpr std::initializer_list<const char*> kSystemCaBundles = {
    "/etc/ssl/certs/ca-certificates.crt",
    "/etc/pki/tls/certs/ca-bundle.crt",
    "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
    "/etc/ssl/ca-bundle.pem",
    "/etc/ssl/cert.pem",
    "/etc/pki/tls/cacert.pem",
};

inline bool is_readable_file(const std::string& path) {
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(path, ec) && !ec;
}

inline std::string first_system_ca_bundle(const std::string& root = std::string()) {
    for (const char* candidate : kSystemCaBundles) {
        const std::string path = root + candidate;
        if (is_readable_file(path)) return path;
    }
    return std::string();
}

}
