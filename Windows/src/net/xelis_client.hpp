#pragma once

#include <string>
#include <vector>

#include "net/line_pool_client.hpp"
#include "net/xelis_protocol.hpp"

namespace floppa {

class XelisStratumClient : public LinePoolClient {
public:
    XelisStratumClient() = default;
    ~XelisStratumClient() override;

protected:
    std::string tag() const override { return "[xelishash pool] "; }
    void perform_handshake() override;
    void handle_message(const nlohmann::json& message) override;
    std::string submit_line(int request_id, const PowJob& job, uint64_t nonce) override;

private:
    void handle_notify(const nlohmann::json& params);
    void handle_set_difficulty(const nlohmann::json& params);
    void handle_set_extranonce(const nlohmann::json& params);
    void republish_current();

    bool authorized_ = false;
    XelisSession session_;
    uint64_t difficulty_ = 0;
    bool has_raw_job_ = false;
    PowJob raw_job_;
    std::string last_logged_job_id_;
};

}
