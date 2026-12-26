#pragma once

#include <string>
#include <vector>

#include "net/line_pool_client.hpp"

namespace floppa {

class IronFishStratumClient : public LinePoolClient {
public:
    IronFishStratumClient() = default;
    ~IronFishStratumClient() override;

protected:
    std::string tag() const override { return "[fishhash pool] "; }
    void perform_handshake() override;
    void handle_message(const nlohmann::json& message) override;
    std::string submit_line(int request_id, const PowJob& job, uint64_t nonce) override;

private:
    void handle_notify(const nlohmann::json& body);
    void handle_set_target(const nlohmann::json& body);
    void handle_wait_for_work();

    bool subscribed_ = false;
    std::vector<uint8_t> xn_;
    bool has_target_ = false;
    U256Be target_{};
    bool has_parked_job_ = false;
    PowJob parked_job_;
    bool has_last_job_ = false;
    PowJob last_job_;
};

}
