#include "node_rpc.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <stdexcept>
#include <limits>

#include "net/bounded_json.hpp"
#include "util/cancellation.hpp"
#include "util/sanitize.hpp"

namespace floppa {
namespace {

constexpr size_t kMaxResponseBytes = 8u * 1024 * 1024;
constexpr int kMaxHeaderLines = 100;
constexpr size_t kMaxHeaderBytes = 64u * 1024;

std::string base64(const std::string& in) {
    static const char* kTable = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    while (i + 2 < in.size()) {
        const uint32_t n = (static_cast<uint8_t>(in[i]) << 16) | (static_cast<uint8_t>(in[i + 1]) << 8) |
                           static_cast<uint8_t>(in[i + 2]);
        out += kTable[(n >> 18) & 63];
        out += kTable[(n >> 12) & 63];
        out += kTable[(n >> 6) & 63];
        out += kTable[n & 63];
        i += 3;
    }
    if (i + 1 == in.size()) {
        const uint32_t n = static_cast<uint32_t>(static_cast<uint8_t>(in[i])) << 16;
        out += kTable[(n >> 18) & 63];
        out += kTable[(n >> 12) & 63];
        out += "==";
    } else if (i + 2 == in.size()) {
        const uint32_t n = (static_cast<uint32_t>(static_cast<uint8_t>(in[i])) << 16) |
                           (static_cast<uint32_t>(static_cast<uint8_t>(in[i + 1])) << 8);
        out += kTable[(n >> 18) & 63];
        out += kTable[(n >> 12) & 63];
        out += kTable[(n >> 6) & 63];
        out += '=';
    }
    return out;
}

bool has_no_control_or_space(const std::string& s) {
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u == 0x7F) return false;
    }
    return true;
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool header_has_token(const std::string& value, const std::string& token) {
    size_t start = 0;
    while (start <= value.size()) {
        const auto comma = value.find(',', start);
        const auto end = comma == std::string::npos ? value.size() : comma;
        const auto first = value.find_first_not_of(" \t", start);
        if (first != std::string::npos && first < end) {
            const auto last = value.find_last_not_of(" \t", end - 1);
            if (to_lower_ascii(value.substr(first, last - first + 1)) == token) return true;
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return false;
}

}

std::string redact_node_url(const std::string& url) {
    size_t start = 0;
    const auto scheme = url.find("://");
    if (scheme != std::string::npos) start = scheme + 3;
    const auto path = url.find('/', start);
    const auto search_end = path == std::string::npos ? url.size() : path;
    const auto at = url.rfind('@', search_end == 0 ? 0 : search_end - 1);
    if (at == std::string::npos || at < start || at >= search_end) return url;
    return url.substr(0, start) + "***@" + url.substr(at + 1);
}

bool parse_node_url(const std::string& url, NodeEndpoint& out, std::string& error) {
    const std::string shown = sanitize_for_console(redact_node_url(url));
    NodeEndpoint ep;
    std::string rest = url;

    if (rest.rfind("http://", 0) == 0) {
        rest = rest.substr(7);
    } else if (rest.rfind("https://", 0) == 0) {
        rest = rest.substr(8);
        ep.use_tls = true;
    } else if (rest.find("://") != std::string::npos) {
        error = "unsupported scheme in \"" + shown + "\" (expected http:// or https://)";
        return false;
    }

    const auto slash = rest.find('/');
    if (slash != std::string::npos) {
        ep.path = rest.substr(slash);
        rest = rest.substr(0, slash);
    }
    if (!has_no_control_or_space(ep.path)) {
        error = "the path in \"" + shown +
                "\" contains a control character or a space -- refusing it, since those are what let a URL inject "
                "extra HTTP requests into the node (see has_no_control_or_space in net/node_rpc.cpp)";
        return false;
    }

    const auto at = rest.rfind('@');
    if (at != std::string::npos) {
        const std::string creds = rest.substr(0, at);
        rest = rest.substr(at + 1);
        const auto colon = creds.find(':');
        if (colon == std::string::npos) {
            ep.user = creds;
        } else {
            ep.user = creds.substr(0, colon);
            ep.password = creds.substr(colon + 1);
        }
    }

    const auto colon = rest.rfind(':');
    if (colon == std::string::npos) {
        error = "no port in \"" + shown + "\" -- a node's RPC port must be given explicitly (e.g. " +
                "http://127.0.0.1:8545)";
        return false;
    }
    std::string host = rest.substr(0, colon);
    const std::string port_str = rest.substr(colon + 1);
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
    if (host.empty()) {
        error = "no host in \"" + shown + "\"";
        return false;
    }
    if (!has_no_control_or_space(host)) {
        error = "the host in \"" + shown +
                "\" contains a control character or a space -- refusing it, since those are what let a URL inject "
                "extra HTTP requests into the node (see has_no_control_or_space in net/node_rpc.cpp)";
        return false;
    }
    if (port_str.empty() ||
        !std::all_of(port_str.begin(), port_str.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
        error = "malformed port in \"" + shown + "\"";
        return false;
    }
    const long port = std::strtol(port_str.c_str(), nullptr, 10);
    if (port < 1 || port > 65535) {
        error = "port out of range in \"" + shown + "\"";
        return false;
    }

    ep.host = host;
    ep.port = static_cast<uint16_t>(port);
    out = ep;
    return true;
}

bool node_credentials_travel_in_clear(const NodeEndpoint& endpoint) {
    if (endpoint.user.empty() && endpoint.password.empty()) return false;
    if (endpoint.use_tls) return false;
    const std::string& h = endpoint.host;
    if (h == "127.0.0.1" || h == "::1" || to_lower_ascii(h) == "localhost") return false;
    if (h.rfind("127.", 0) == 0) {
        size_t start = 0;
        bool ipv4 = true;
        for (int part = 0; part < 4; ++part) {
            const auto end = h.find('.', start);
            const auto digits = std::string_view(h).substr(start, end == std::string::npos ? end : end - start);
            uint64_t octet = 0;
            if (!parse_bounded_unsigned(digits, 255, octet) ||
                ((part == 3) != (end == std::string::npos))) { ipv4 = false; break; }
            start = end + 1;
        }
        if (ipv4) return false;
    }
    return true;
}

NodeRpcClient::~NodeRpcClient() { close(); }

void NodeRpcClient::connect(const NodeEndpoint& endpoint) {
    std::lock_guard<std::mutex> lock(mutex_);
    endpoint_ = endpoint;
    conn_.clear_abort();
    conn_.connect(endpoint_.host, endpoint_.port, endpoint_.use_tls);
    connected_ = true;
}

void NodeRpcClient::close() {
    conn_.shutdown_socket_for_read();
    std::lock_guard<std::mutex> lock(mutex_);
    conn_.close();
    connected_ = false;
}

void NodeRpcClient::reconnect() {
    conn_.close();
    connected_ = false;
    throw_if_cancelled("node RPC reconnect");
    conn_.connect(endpoint_.host, endpoint_.port, endpoint_.use_tls);
    connected_ = true;
}

nlohmann::json NodeRpcClient::call(const std::string& method, const nlohmann::json& params) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!connected_) reconnect();
    try {
        return call_once(method, params);
    } catch (const NodeRpcError&) {
        throw;
    } catch (const OperationCancelled&) {
        throw;
    } catch (const std::exception&) {
        conn_.close();
        connected_ = false;
        if (method != "eth_getWork") throw;
        reconnect();
        try {
            return call_once(method, params);
        } catch (const NodeRpcError&) {
            throw;
        } catch (...) {
            conn_.close();
            connected_ = false;
            throw;
        }
    }
}

nlohmann::json NodeRpcClient::call_once(const std::string& method, const nlohmann::json& params) {
    nlohmann::json request;
    request["jsonrpc"] = "2.0";
    const int request_id = next_id_;
    next_id_ = next_id_ == (std::numeric_limits<int>::max)() ? 1 : next_id_ + 1;
    request["id"] = request_id;
    request["method"] = method;
    request["params"] = params;
    const std::string body = request.dump();

    std::string head;
    head += "POST " + endpoint_.path + " HTTP/1.1\r\n";
    const std::string host = endpoint_.host.find(':') == std::string::npos ? endpoint_.host : "[" + endpoint_.host + "]";
    head += "Host: " + host + ":" + std::to_string(endpoint_.port) + "\r\n";
    head += "Content-Type: application/json\r\n";
    head += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    head += "Connection: keep-alive\r\n";
    if (!endpoint_.user.empty() || !endpoint_.password.empty())
        head += "Authorization: Basic " + base64(endpoint_.user + ":" + endpoint_.password) + "\r\n";
    head += "\r\n";

    conn_.send_raw(head + body);

    std::string line;
    bool timed_out = false;
    if (!conn_.recv_line(line, &timed_out))
        throw std::runtime_error(timed_out ? "node did not answer in time" : "node closed the connection");
    if ((line.rfind("HTTP/1.1 ", 0) != 0 && line.rfind("HTTP/1.0 ", 0) != 0) || line.size() < 12 ||
        (line.size() > 12 && line[12] != ' ')) throw std::runtime_error("not an HTTP response from the node");
    uint64_t status_value = 0;
    if (!parse_bounded_unsigned(std::string_view(line).substr(9, 3), 599, status_value) || status_value < 100)
        throw std::runtime_error("invalid HTTP status from the node");
    const int status = static_cast<int>(status_value);
    bool keep_alive = line.rfind("HTTP/1.1 ", 0) == 0;

    size_t content_length = 0;
    bool have_length = false;
    bool chunked = false;
    bool headers_complete = false;
    size_t header_bytes = line.size();
    for (int i = 0; i < kMaxHeaderLines; ++i) {
        if (!conn_.recv_line(line, &timed_out))
            throw std::runtime_error(timed_out ? "node did not finish its headers in time"
                                                : "node closed the connection mid-header");
        header_bytes += line.size() + 2;
        if (header_bytes > kMaxHeaderBytes) throw std::runtime_error("node response headers exceed byte limit");
        if (line.empty()) { headers_complete = true; break; }
        const auto colon = line.find(':');
        if (colon == std::string::npos || colon == 0) throw std::runtime_error("malformed node response header");
        const std::string name = to_lower_ascii(line.substr(0, colon));
        std::string value = line.substr(colon + 1);
        const auto first = value.find_first_not_of(" \t");
        value = first == std::string::npos ? std::string() : value.substr(first);
        const auto last = value.find_last_not_of(" \t");
        value = last == std::string::npos ? std::string() : value.substr(0, last + 1);
        if (name == "content-length") {
            uint64_t length = 0;
            if (!parse_bounded_unsigned(value, kMaxResponseBytes, length) ||
                (have_length && content_length != length))
                throw std::runtime_error("invalid or conflicting node Content-Length");
            content_length = static_cast<size_t>(length);
            have_length = true;
        } else if (name == "transfer-encoding") {
            chunked = true;
        } else if (name == "connection") {
            if (header_has_token(value, "close")) keep_alive = false;
            else if (header_has_token(value, "keep-alive")) keep_alive = true;
        }
    }
    if (!headers_complete) throw std::runtime_error("node response exceeds header count limit");

    if (chunked) {
        throw std::runtime_error(
            "the node replied with transfer-encoding, which this client does not implement");
    }
    if (!have_length) throw std::runtime_error("node reply had no Content-Length");
    if (content_length > kMaxResponseBytes)
        throw std::runtime_error("node reply is implausibly large (" + std::to_string(content_length) + " bytes)");

    std::string payload;
    if (content_length > 0 && !conn_.recv_bytes(content_length, payload, &timed_out))
        throw std::runtime_error(timed_out ? "node did not send its whole reply in time"
                                            : "node closed the connection mid-reply");
    if (!keep_alive) {
        conn_.close();
        connected_ = false;
    }

    if (status == 401) {
        throw std::runtime_error(
            "the node rejected our credentials (HTTP 401). Put them in the --solo URL, as "
            "http://user:password@host:port. A Bitcoin-family node (Ravencoin) takes its rpcuser/rpcpassword "
            "from its own configuration file; a geth-family node (Ethereum Classic) usually needs none at all, so "
            "a 401 there more often means something else is listening on that port.");
    }
    if (status < 200 || status >= 300) {
        throw std::runtime_error("node returned HTTP " + std::to_string(status) + ": " +
                                  sanitize_for_console(payload));
    }

    nlohmann::json reply;
    try {
        reply = parse_network_json(payload, NetworkJsonLimits{kMaxResponseBytes, 32, 131072, 1u << 20});
    } catch (const std::exception& e) {
        throw std::runtime_error("malformed JSON from the node: " + sanitize_for_console(e.what()));
    }

    int response_id = 0;
    if (!reply.is_object() || !reply.contains("id") ||
        !json_integer_in_range(reply["id"], 1, (std::numeric_limits<int>::max)(), response_id) ||
        response_id != request_id || !reply.contains("jsonrpc") || reply["jsonrpc"] != "2.0")
        throw std::runtime_error("node JSON-RPC response does not match this request");
    if (reply.contains("error") && !reply["error"].is_null()) {
        const auto& err = reply["error"];
        int code = 0;
        std::string message = err.dump();
        if (err.is_object()) {
            if (err.contains("code"))
                json_integer_in_range(err["code"], (std::numeric_limits<int>::min)(), (std::numeric_limits<int>::max)(), code);
            if (err.contains("message") && err["message"].is_string()) message = err["message"].get<std::string>();
        }
        throw NodeRpcError(code, sanitize_for_console(message));
    }
    if (!reply.contains("result")) throw std::runtime_error("node reply had neither \"result\" nor \"error\"");
    return reply["result"];
}

}
