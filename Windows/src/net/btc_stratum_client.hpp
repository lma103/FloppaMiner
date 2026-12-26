#pragma once

#include <string>
#include <vector>

#include "net/btc_stratum_protocol.hpp"
#include "net/line_pool_client.hpp"

namespace floppa {

class BtcStratumClient : public LinePoolClient {
public:
    explicit BtcStratumClient(unsigned diff1_extra_bits = 16, std::string label = "bitcoin", unsigned min_zero_prefix_bytes = 0);
    ~BtcStratumClient() override;

protected:
    std::string tag() const override { return "[" + label_ + " pool] "; }
    void perform_handshake() override;
    void handle_message(const nlohmann::json& message) override;
    std::string submit_line(int request_id, const PowJob& job, uint64_t nonce) override;

private:
    void handle_notify(const nlohmann::json& params);
    void republish_locked_template();
    bool build_job_locked(PowJob& job) const;

    unsigned diff1_extra_bits_;
    unsigned min_zero_prefix_bytes_;
    std::string label_;
    bool authorized_ = false;
    BtcSubscription subscription_;
    double difficulty_ = 0.0;
    bool has_template_ = false;
    BtcTemplate template_;
    std::string last_logged_job_id_;
};

}
