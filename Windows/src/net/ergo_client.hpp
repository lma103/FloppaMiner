#pragma once

#include <string>
#include <vector>

#include "net/line_pool_client.hpp"

namespace floppa {

class ErgoStratumClient : public LinePoolClient {
public:
    ErgoStratumClient() = default;
    ~ErgoStratumClient() override;

protected:
    std::string tag() const override { return "[autolykos pool] "; }
    void perform_handshake() override;
    void handle_message(const nlohmann::json& message) override;
    std::string submit_line(int request_id, const PowJob& job, uint64_t nonce) override;

private:
    void handle_notify(const nlohmann::json& params);
    void handle_set_difficulty(const nlohmann::json& params);
    void publish_scaled(PowJob job, double difficulty);

    bool authorized_ = false;
    std::vector<uint8_t> extranonce1_;
    double difficulty_ = 1.0;
    bool has_raw_job_ = false;
    PowJob raw_job_;
    std::string last_logged_job_id_;
};

}
