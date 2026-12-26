#pragma once
#include <functional>
#include <thread>
#include <utility>
#include <vector>

namespace floppa {
class JoiningWorkers {
public:
    explicit JoiningWorkers(std::function<void()> stop) : stop_(std::move(stop)) {}
    JoiningWorkers(const JoiningWorkers&) = delete;
    JoiningWorkers& operator=(const JoiningWorkers&) = delete;
    ~JoiningWorkers() {
        bool running = false;
        for (const auto& worker : workers_) running = running || worker.joinable();
        if (running) stop_();
        for (auto& worker : workers_) if (worker.joinable()) worker.join();
    }
    void reserve(size_t size) { workers_.reserve(size); }
    template<class F> void emplace_back(F&& work) { workers_.emplace_back(std::forward<F>(work)); }
    auto begin() { return workers_.begin(); }
    auto end() { return workers_.end(); }
private:
    std::function<void()> stop_;
    std::vector<std::thread> workers_;
};
}
