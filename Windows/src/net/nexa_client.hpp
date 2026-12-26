#pragma once

#include <string>
#include <vector>

#include "net/line_pool_client.hpp"

namespace floppa {

class NexaStratumClient : public LinePoolClient {
public:
    NexaStratumClient() = default;
    ~NexaStratumClient() override;

protected:
    std::string tag() const override { return "[nexapow pool] "; }
    void perform_handshake() override;
    void handle_message(const nlohmann::json& message) override;
    std::string submit_line(int request_id, const PowJob& job, uint64_t nonce) override;

private:
    void handle_notify(const nlohmann::json& params);
    void handle_set_difficulty(const nlohmann::json& params);
    void handle_set_extranonce(const nlohmann::json& params);

    bool authorized_ = false;
    std::vector<uint8_t> extranonce1_;
    uint8_t nonce_size_ = 16;
    double difficulty_ = 1.0;
    bool has_job_ = false;
    PowJob last_job_;
};

}
