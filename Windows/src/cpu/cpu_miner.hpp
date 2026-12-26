#pragma once

#include <functional>
#include <vector>
#include "mining/algorithm.hpp"

namespace floppa {

class ICpuMiner {
public:
    virtual ~ICpuMiner() = default;
    virtual ProgpowResult hash(int height, const Hash256& header, uint64_t nonce) const = 0;
    virtual uint64_t memory_bytes() const = 0;
};

class EthashCpuMiner final : public ICpuMiner {
public:
    using Progress = std::function<void(uint64_t done, uint64_t total)>;
    EthashCpuMiner(Algo algorithm, const EpochContext& context, bool full,
                  unsigned build_threads, uint64_t memory_budget, Progress progress = {});
    ProgpowResult hash(int height, const Hash256& header, uint64_t nonce) const override;
    uint64_t memory_bytes() const override;
    bool full_mode() const { return !dataset_.empty(); }
private:
    const AlgorithmImplementation& algorithm_;
    const EpochContext& context_;
    std::vector<Hash512> dataset_;
};

}
