#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>

#include "net/socket.hpp"

namespace floppa {

struct NodeEndpoint {
    std::string host;
    uint16_t port = 0;
    bool use_tls = false;
    std::string path = "/";
    std::string user;
    std::string password;
};

bool parse_node_url(const std::string& url, NodeEndpoint& out, std::string& error);

std::string redact_node_url(const std::string& url);

bool node_credentials_travel_in_clear(const NodeEndpoint& endpoint);

class NodeRpcError : public std::runtime_error {
public:
    NodeRpcError(int code, const std::string& message)
        : std::runtime_error("node RPC error " + std::to_string(code) + ": " + message), code_(code) {}
    int code() const { return code_; }

private:
    int code_;
};

class NodeRpcClient {
public:
    NodeRpcClient() = default;
    ~NodeRpcClient();
    NodeRpcClient(const NodeRpcClient&) = delete;
    NodeRpcClient& operator=(const NodeRpcClient&) = delete;

    void connect(const NodeEndpoint& endpoint);

    nlohmann::json call(const std::string& method, const nlohmann::json& params);

    void close();

private:
    nlohmann::json call_once(const std::string& method, const nlohmann::json& params);
    void reconnect();

    WinsockGuard winsock_;
    TcpConnection conn_;
    NodeEndpoint endpoint_;
    bool connected_ = false;
    int next_id_ = 1;
    std::mutex mutex_;
};

}
