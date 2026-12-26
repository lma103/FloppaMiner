#pragma once

#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "net/line_pool_client.hpp"
#include "net/kaspa_protocol.hpp"

namespace floppa {

class KaspaStratumClient : public LinePoolClient {
public:
    KaspaStratumClient() = default;
    ~KaspaStratumClient() override;

protected:
    std::string tag() const override { return "[kheavyhash pool] "; }
    void perform_handshake() override;
    void handle_message(const nlohmann::json& message) override;
    std::string submit_line(int request_id, const PowJob& job, uint64_t nonce) override;

private:
    void handle_notify(const nlohmann::json& params);
    void handle_set_difficulty(const nlohmann::json& params);
    void handle_set_extranonce(const nlohmann::json& params);
    void republish_locked_job();
    void retry_with_form(const PowJob& job, uint64_t nonce, unsigned agent, KaspaNonceForm form);

    struct SentShare {
        PowJob job;
        uint64_t nonce = 0;
        KaspaNonceForm form = KaspaNonceForm::Whole;
        bool retry = false;
    };
    std::mutex form_mutex_;
    std::map<int, SentShare> sent_;
    KaspaNonceForm nonce_form_ = KaspaNonceForm::Whole;
    bool form_confirmed_ = false;
    int retries_used_ = 0;
    bool retry_exhausted_ = false;

    bool authorized_ = false;
    std::vector<uint8_t> extranonce_;
    double difficulty_ = 0.0;
    bool has_raw_job_ = false;
    PowJob raw_job_;
    std::string last_logged_job_id_;
};

}
