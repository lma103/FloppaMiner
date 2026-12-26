#pragma once

#include <chrono>
#include <cstdint>

#include "crypto/keccak.hpp"

namespace floppa {

struct StratumJob;
struct ExtranonceState;

class IWorkSource {
public:
    virtual ~IWorkSource() = default;

    virtual bool wait_for_first_job(StratumJob& out, std::chrono::milliseconds timeout) = 0;

    virtual StratumJob current_job() = 0;

    virtual bool submit_share(const StratumJob& job, uint64_t nonce, const Hash256& mix_hash,
                               unsigned agent_index) = 0;

    virtual uint64_t shares_accepted() const = 0;
    virtual uint64_t shares_rejected() const = 0;
    virtual uint64_t shares_accepted_for_agent(unsigned agent_index) const = 0;

    virtual ExtranonceState extranonce_state() = 0;

    virtual uint64_t clean_job_signal() const = 0;

    virtual void disconnect() = 0;

    virtual bool pool_link_up() const { return true; }
};

}
