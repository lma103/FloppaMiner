#pragma once

#include <string>
#include <vector>

#include "net/line_pool_client.hpp"

namespace floppa {

class AlephiumStratumClient : public LinePoolClient {
public:
    AlephiumStratumClient() = default;
    ~AlephiumStratumClient() override;

protected:
    std::string tag() const override { return "[alephium pool] "; }
    void perform_handshake() override;
    void handle_message(const nlohmann::json& message) override;
    std::string submit_line(int request_id, const PowJob& job, uint64_t nonce) override;

private:
    void handle_notify(const nlohmann::json& params);
    void handle_set_extranonce(const nlohmann::json& params);

    bool authorized_ = false;
    std::vector<uint8_t> extranonce_;
    bool has_raw_job_ = false;
    PowJob raw_job_;
    double difficulty_ = 0.0;
    std::string last_logged_job_id_;
};

}
