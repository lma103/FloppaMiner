#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace floppa {

class TransportBackend {
public:
    virtual ~TransportBackend() = default;

    virtual int64_t reserve() = 0;

    virtual std::string open(int64_t id, const std::string& host, uint16_t port, bool tls, int timeout_ms) = 0;

    static constexpr int kReadTimeout = 0;
    static constexpr int kReadClosed = -1;
    virtual int read(int64_t id, char* buf, int capacity, int timeout_ms) = 0;

    virtual bool write(int64_t id, const char* data, size_t size, std::string& error) = 0;

    virtual void abort(int64_t id) = 0;

    virtual void release(int64_t id) = 0;
};

void set_transport_backend(TransportBackend* backend);
TransportBackend* transport_backend();

}
