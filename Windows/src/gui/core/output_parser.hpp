#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "core/stats.hpp"

namespace floppa::gui {

struct SessionHint {
    std::string key;
    std::string algo;
    bool gpu = false;
};

struct ParsedLine {
    LineLevel level = LineLevel::Info;
    std::string text;
};

class OutputParser {
public:
    explicit OutputParser(StatsModel& model);

    void set_hints(std::vector<SessionHint> hints);
    ParsedLine feed(std::string_view raw, bool from_stderr, Clock::time_point now);

    static bool parse_rate(std::string_view text, double& hashes_per_second);

private:
    std::string resolve_key(const std::string& label) const;
    std::string key_for_event(const std::string& line) const;
    bool parse_status_line(const std::string& line, Clock::time_point now, MiningData& data);
    void parse_events(const std::string& line, Clock::time_point now, MiningData& data);

    StatsModel& model_;
    std::vector<SessionHint> hints_;
    std::string block_key_;
    std::string last_device_;
    bool skip_avg_pool_ = false;
    bool has_pending_hw_ = false;
    Telemetry pending_hw_;
};

}
