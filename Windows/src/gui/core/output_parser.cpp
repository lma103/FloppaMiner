#include "core/output_parser.hpp"

#include <algorithm>
#include <regex>

#include "core/catalog.hpp"
#include "core/text.hpp"

namespace floppa::gui {
namespace {

const char* kRate = R"(([0-9]+(?:[.,][0-9]+)?\s*[kMGT]?H/s))";

const std::regex& re_status_header() {
    static const std::regex re(R"(^\[status(?:\s+(\S+))?(?:\s+(\S+))?\]$)");
    return re;
}

const std::regex& re_old_rate() {
    static const std::regex re(std::string(R"(^(gpu\d+|cpu|gpu_total):\s+)") + kRate + R"(\s*$)");
    return re;
}

const std::regex& re_avg() {
    static const std::regex re(std::string(R"(^avg:\s+)") + kRate + R"(\s*$)");
    return re;
}

const std::regex& re_pool() {
    static const std::regex re(std::string(R"(^pool:\s+)") + kRate + R"(\s*$)");
    return re;
}

const std::regex& re_new_rate() {
    static const std::regex re(std::string(R"(^(\w+):\s+)") + kRate + R"(\s+\(10s\)\s+)" + kRate + R"(\s+\(avg\)\s+)" + kRate +
                               R"(\s+\(pool\)\s*$)");
    return re;
}

const std::regex& re_not_hashing() {
    static const std::regex re(R"(^(\w+):\s+not hashing,\s*(.*)$)");
    return re;
}

const std::regex& re_pow_device() {
    static const std::regex re(
        R"(^(gpu\d+)\s+(.+?):\s+(preparing|stopped|[0-9]+(?:[.,][0-9]+)?\s*[kMGT]?H/s)(?:\s+edge\s+(-?\d+)C\s+hotspot\s+(-?\d+)C\s+mem\s+(-?\d+)C\s+(-?\d+)W)?\s*$)");
    return re;
}

const std::regex& re_pow_total() {
    static const std::regex re(std::string(R"(^total:\s+)") + kRate + R"(\s+pool:\s+)" + kRate + R"(\s*$)");
    return re;
}

const std::regex& re_gpu_failed() {
    static const std::regex re(R"(^(gpu\d+):\s+FAILED.*$)");
    return re;
}

const std::regex& re_shares() {
    static const std::regex re(
        R"(^(\d+) submitted(?: \([^)]*\))? / (\d+) accepted / (\d+) rejected(?: / (\d+) invalid)?, job (\S*?)(?: height (-?\d+))?(?:,\s*(?:diff ([0-9.eE+\-]+)|([0-9.eE+\-]+) hashes per share))?\s*$)");
    return re;
}

const std::regex& re_telemetry() {
    static const std::regex re(
        R"(^\[\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\]\s+(\d+)\s+(\S+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(-?\d+)C\s+(-?\d+)C\s+(-?\d+)C\s+([0-9.]+)%\s+(\d+)\s+(-?\d+)\s*mV\s+(-?\d+)\s*W.*$)");
    return re;
}

const std::regex& re_throttle() {
    static const std::regex re(R"(thermal throttle active: intensity (\d+)% \(configured (\d+)%\))");
    return re;
}

const std::regex& re_endpoint() {
    static const std::regex re(R"(([A-Za-z0-9][A-Za-z0-9.\-]*|\[[0-9A-Fa-f:]+\]):(\d{2,5}))");
    return re;
}

const std::regex& re_using_gpu() {
    static const std::regex re(R"(^Using GPU:\s+(.*?)\s+/\s+(.*)$)");
    return re;
}

const std::regex& re_threads() {
    static const std::regex re(R"((\d+) worker thread\(s\)|Mining with (\d+) thread\(s\)|\((\d+) CPU thread\(s\)|, (\d+) thread\(s\))");
    return re;
}

const std::regex& re_pool_tag() {
    static const std::regex re(R"(^\[(\w+) pool\])");
    return re;
}

std::string rate_group(const std::smatch& m, size_t index) { return m[index].str(); }

bool starts_with_tag(const std::string& line, const char* tag) { return line.compare(0, std::char_traits<char>::length(tag), tag) == 0; }

bool is_ethash_family_algo(const std::string& algo) {
    return algo == "kawpow" || algo == "etchash" || algo == "firopow" || algo == "evrprogpow";
}

}

OutputParser::OutputParser(StatsModel& model) : model_(model) {}

void OutputParser::set_hints(std::vector<SessionHint> hints) {
    hints_ = std::move(hints);
    for (auto& hint : hints_) hint.algo = normalize_algo_id(hint.algo);
}

bool OutputParser::parse_rate(std::string_view text, double& hashes_per_second) {
    const std::string copy = trim(text);
    if (copy.empty()) return false;
    size_t i = 0;
    std::string number;
    while (i < copy.size() && (std::isdigit(static_cast<unsigned char>(copy[i])) || copy[i] == '.' || copy[i] == ',')) {
        number.push_back(copy[i] == ',' ? '.' : copy[i]);
        ++i;
    }
    double value = 0.0;
    if (!parse_double(number, value)) return false;
    while (i < copy.size() && copy[i] == ' ') ++i;
    double scale = 1.0;
    if (i < copy.size()) {
        switch (copy[i]) {
            case 'k': scale = 1e3; break;
            case 'M': scale = 1e6; break;
            case 'G': scale = 1e9; break;
            case 'T': scale = 1e12; break;
            case 'H': scale = 1.0; break;
            default: return false;
        }
    }
    hashes_per_second = value * scale;
    return true;
}

std::string OutputParser::resolve_key(const std::string& label) const {
    if (hints_.empty()) return label.empty() ? "main" : label;
    for (const auto& hint : hints_)
        if (hint.key == label) return hint.key;
    if (hints_.size() == 1) return hints_.front().key;
    const bool want_gpu = label != "cpu";
    for (const auto& hint : hints_)
        if (hint.gpu == want_gpu) return hint.key;
    return hints_.front().key;
}

std::string OutputParser::key_for_event(const std::string& line) const {
    if (hints_.empty()) return "main";
    if (hints_.size() == 1) return hints_.front().key;
    std::smatch m;
    if (std::regex_search(line, m, re_pool_tag())) {
        const std::string algo = normalize_algo_id(m[1].str());
        for (const auto& hint : hints_)
            if (hint.algo == algo) return hint.key;
    }
    if (starts_with_tag(line, "[stratum]")) {
        for (const auto& hint : hints_)
            if (is_ethash_family_algo(hint.algo)) return hint.key;
    }
    return resolve_key("");
}

bool OutputParser::parse_status_line(const std::string& line, Clock::time_point now, MiningData& data) {
    std::smatch m;

    if (std::regex_match(line, m, re_status_header())) {
        block_key_ = resolve_key(m[1].matched ? m[1].str() : std::string());
        SessionStat& session = StatsModel::session_locked(data, block_key_);
        if (m[2].matched) session.algo = normalize_algo_id(m[2].str());
        last_device_.clear();
        skip_avg_pool_ = false;
        has_pending_hw_ = false;
        return true;
    }

    if (block_key_.empty()) block_key_ = resolve_key("");

    if (std::regex_match(line, m, re_telemetry())) {
        pending_hw_ = Telemetry{};
        pending_hw_.present = true;
        int value = 0;
        if (parse_int(m[4].str(), value)) pending_hw_.core_mhz = value;
        if (parse_int(m[6].str(), value)) pending_hw_.mem_mhz = value;
        if (parse_int(m[7].str(), value)) pending_hw_.temp_edge = value;
        if (parse_int(m[8].str(), value)) pending_hw_.temp_hotspot = value;
        if (parse_int(m[9].str(), value)) pending_hw_.temp_mem = value;
        double fan = 0.0;
        if (parse_double(m[10].str(), fan)) pending_hw_.fan_pct = fan;
        if (parse_int(m[11].str(), value)) pending_hw_.fan_rpm = value;
        if (parse_int(m[13].str(), value)) pending_hw_.power_w = value;
        has_pending_hw_ = true;
        return true;
    }

    if (std::regex_match(line, m, re_old_rate())) {
        double rate = 0.0;
        if (!parse_rate(rate_group(m, 2), rate)) return true;
        const std::string id = m[1].str();
        SessionStat& session = StatsModel::session_locked(data, block_key_);
        if (id == "gpu_total") {
            skip_avg_pool_ = true;
            last_device_.clear();
            return true;
        }
        skip_avg_pool_ = false;
        DeviceStat& device = StatsModel::device_locked(session, id);
        device.hps = rate;
        device.state = "mining";
        if (id.rfind("gpu", 0) == 0) {
            size_t index = 0;
            int parsed = 0;
            if (parse_int(id.substr(3), parsed) && parsed >= 0) index = static_cast<size_t>(parsed);
            if (device.name.empty() && index < data.gpu_names.size()) device.name = data.gpu_names[index];
        } else {
            device.name = "CPU";
        }
        if (has_pending_hw_) {
            device.hw = pending_hw_;
            has_pending_hw_ = false;
        }
        last_device_ = id;
        return true;
    }

    if (std::regex_match(line, m, re_avg())) {
        double rate = 0.0;
        if (!skip_avg_pool_ && !last_device_.empty() && parse_rate(rate_group(m, 1), rate))
            StatsModel::device_locked(StatsModel::session_locked(data, block_key_), last_device_).avg_hps = rate;
        return true;
    }

    if (std::regex_match(line, m, re_pool())) {
        double rate = 0.0;
        if (!skip_avg_pool_ && !last_device_.empty() && parse_rate(rate_group(m, 1), rate))
            StatsModel::device_locked(StatsModel::session_locked(data, block_key_), last_device_).pool_hps = rate;
        return true;
    }

    if (std::regex_match(line, m, re_new_rate())) {
        SessionStat& session = StatsModel::session_locked(data, block_key_);
        DeviceStat& device = StatsModel::device_locked(session, m[1].str());
        double rate = 0.0;
        if (parse_rate(rate_group(m, 2), rate)) device.hps = rate;
        if (parse_rate(rate_group(m, 3), rate)) device.avg_hps = rate;
        if (parse_rate(rate_group(m, 4), rate)) device.pool_hps = rate;
        device.state = "mining";
        if (device.name.empty()) device.name = m[1].str() == "cpu" ? "CPU" : m[1].str();
        session.phase.clear();
        return true;
    }

    if (std::regex_match(line, m, re_not_hashing())) {
        SessionStat& session = StatsModel::session_locked(data, block_key_);
        DeviceStat& device = StatsModel::device_locked(session, m[1].str());
        device.state = "preparing";
        device.hps = -1.0;
        if (device.name.empty()) device.name = m[1].str() == "cpu" ? "CPU" : m[1].str();
        session.phase = "Not hashing yet: " + m[2].str();
        return true;
    }

    if (std::regex_match(line, m, re_pow_device())) {
        SessionStat& session = StatsModel::session_locked(data, block_key_);
        DeviceStat& device = StatsModel::device_locked(session, m[1].str());
        device.name = trim(m[2].str());
        const std::string state_text = m[3].str();
        if (state_text == "preparing") {
            device.state = "preparing";
            device.hps = -1.0;
        } else if (state_text == "stopped") {
            device.state = "stopped";
            device.hps = 0.0;
        } else {
            double rate = 0.0;
            if (parse_rate(state_text, rate)) {
                device.hps = rate;
                device.state = "mining";
            }
        }
        if (m[4].matched) {
            device.hw.present = true;
            int value = 0;
            if (parse_int(m[4].str(), value)) device.hw.temp_edge = value;
            if (parse_int(m[5].str(), value)) device.hw.temp_hotspot = value;
            if (parse_int(m[6].str(), value)) device.hw.temp_mem = value;
            if (parse_int(m[7].str(), value)) device.hw.power_w = value;
        }
        return true;
    }

    if (std::regex_match(line, m, re_pow_total())) return true;

    if (std::regex_match(line, m, re_gpu_failed())) {
        SessionStat& session = StatsModel::session_locked(data, block_key_);
        DeviceStat& device = StatsModel::device_locked(session, m[1].str());
        device.state = "failed";
        device.hps = 0.0;
        return true;
    }

    if (std::regex_match(line, m, re_shares())) {
        SessionStat& session = StatsModel::session_locked(data, block_key_);
        unsigned long long value = 0;
        long long parsed = 0;
        if (parse_i64(m[1].str(), parsed) && parsed >= 0) value = static_cast<unsigned long long>(parsed);
        session.submitted = value;
        if (parse_i64(m[2].str(), parsed) && parsed >= 0) session.accepted = static_cast<uint64_t>(parsed);
        if (parse_i64(m[3].str(), parsed) && parsed >= 0) session.rejected = static_cast<uint64_t>(parsed);
        if (m[4].matched && parse_i64(m[4].str(), parsed) && parsed >= 0) {
            session.invalid = static_cast<uint64_t>(parsed);
            session.has_invalid = true;
        }
        session.job_id = m[5].str();
        if (m[6].matched && parse_i64(m[6].str(), parsed)) session.height = parsed;
        double number = 0.0;
        if (m[7].matched && parse_double(m[7].str(), number)) {
            session.pool_difficulty = number;
            session.hashes_per_share = number;
        } else if (m[8].matched && parse_double(m[8].str(), number)) {
            session.hashes_per_share = number;
        }
        session.has_status = true;
        session.last_status_time = now;
        session.phase.clear();
        StatsModel::recompute_locked(session, now);
        StatsModel::push_history_locked(data, block_key_, now, session.hps);
        last_device_.clear();
        skip_avg_pool_ = false;
        return true;
    }

    if (std::regex_search(line, m, re_throttle())) {
        SessionStat& session = StatsModel::session_locked(data, block_key_);
        session.throttled = true;
        int value = 0;
        if (parse_int(m[1].str(), value)) session.effective_intensity = value;
        return true;
    }

    if (starts_with_tag(line, "target: ")) {
        StatsModel::session_locked(data, block_key_).share_estimate = line.substr(8);
        return true;
    }

    if (std::regex_match(line, m, re_using_gpu())) {
        data.gpu_names.push_back(trim(m[2].str()));
        return true;
    }

    return false;
}

void OutputParser::parse_events(const std::string& line, Clock::time_point now, MiningData& data) {
    const auto has = [&](const char* needle) { return line.find(needle) != std::string::npos; };
    {
        std::smatch tm;
        if (std::regex_search(line, tm, re_threads())) {
            int count = 0;
            for (size_t g = 1; g < tm.size() && count == 0; ++g)
                if (tm[g].matched) parse_int(tm[g].str(), count);
            std::string cpu_key;
            for (const auto& hint : hints_)
                if (hint.key == "cpu") cpu_key = hint.key;
            if (cpu_key.empty())
                for (const auto& hint : hints_)
                    if (!hint.gpu) cpu_key = hint.key;
            if (hints_.empty()) cpu_key = "main";
            if (count > 0 && !cpu_key.empty()) StatsModel::session_locked(data, cpu_key).threads = count;
        }
    }
    const auto endpoint_in = [&](const std::string& text) {
        std::smatch m;
        std::string last;
        std::string::const_iterator begin = text.begin();
        while (std::regex_search(begin, text.end(), m, re_endpoint())) {
            last = m[1].str() + ":" + m[2].str();
            begin = m[0].second;
        }
        return last;
    };

    const bool tagged = starts_with_tag(line, "[") && (has(" pool]") || starts_with_tag(line, "[stratum]"));
    if (!tagged && !has("pool link") && !has("no pool") && !has("Building") && !has("dataset") && !has("initializing") &&
        !has("building the") && !has("generating") && !has("ready in") && !has("epoch") && !has("DAG"))
        return;

    const std::string key = key_for_event(line);
    SessionStat& session = StatsModel::session_locked(data, key);

    if (has("authorize accepted") || has("login accepted")) {
        session.conn = ConnState::Authorized;
    } else if (has("subscribe accepted")) {
        if (session.conn != ConnState::Authorized) session.conn = ConnState::Connected;
    } else if (has("back on the preferred pool")) {
        session.conn = ConnState::Authorized;
        const std::string endpoint = endpoint_in(line);
        if (!endpoint.empty()) session.pool = endpoint;
    } else if (has("reconnected to")) {
        session.conn = ConnState::Authorized;
        const std::string endpoint = endpoint_in(line);
        if (!endpoint.empty()) session.pool = endpoint;
    } else if (has("disconnected, reconnecting")) {
        session.conn = ConnState::Reconnecting;
        ++session.reconnects;
    } else if (has("switching to backup pool")) {
        session.conn = ConnState::Backup;
        ++session.failovers;
        const std::string endpoint = endpoint_in(line);
        if (!endpoint.empty()) session.pool = endpoint;
    } else if (has("trying next pool") || has("trying the preferred pool")) {
        const std::string endpoint = endpoint_in(line);
        if (!endpoint.empty()) session.pool = endpoint;
        session.conn = ConnState::Connecting;
    } else if (has("preferred pool still unavailable")) {
        const std::string endpoint = endpoint_in(line);
        if (!endpoint.empty()) session.pool = endpoint;
    } else if ((has("connecting to ") || has("reconnect to ")) && has(" failed")) {
        session.conn = ConnState::Reconnecting;
        ++session.reconnects;
    } else if (has("no data from pool")) {
        session.conn = ConnState::Reconnecting;
    } else if (has("pool link is back")) {
        session.conn = ConnState::Authorized;
    } else if (has("no pool for 5 s")) {
        session.conn = ConnState::Paused;
    } else if (has("REJECTED")) {
        ++session.events_rejected;
        const auto at = line.find("REJECTED");
        const auto colon = line.find(':', at);
        if (colon != std::string::npos) session.last_reject_reason = trim(line.substr(colon + 1));
    } else if (has("share accepted") || (has("submit id") && has(" accepted"))) {
        ++session.events_accepted;
        session.has_last_accept = true;
        session.last_accept_time = now;
    }

    if (!session.has_status &&
        (has("initializing") || has("dataset") || has("Building") || has("building the") || has("generating") || has("epoch"))) {
        std::string text = line;
        if (starts_with_tag(text, "[")) {
            const auto close = text.find("] ");
            if (close != std::string::npos) text = text.substr(close + 2);
        }
        session.phase = text;
    }
    if (has("ready in") && !session.has_status) session.phase = "Ready, waiting for the first hashrate report";
}

ParsedLine OutputParser::feed(std::string_view raw, bool from_stderr, Clock::time_point now) {
    ParsedLine result;
    const std::string clean = trim(sanitize_line(raw));
    if (clean.empty()) return result;
    result.text = clean;

    const bool red = raw.find("\x1b[31m") != std::string_view::npos;
    const bool green = raw.find("\x1b[32m") != std::string_view::npos;
    const bool warning_text = clean.find("Warning") != std::string::npos || clean.find("reconnect") != std::string::npos ||
                              clean.find("disconnected") != std::string::npos || clean.find("switching to backup") != std::string::npos ||
                              clean.find("trying next pool") != std::string::npos || clean.find("trying the preferred") != std::string::npos ||
                              clean.find("throttle") != std::string::npos || clean.find("mining paused") != std::string::npos;
    if (red) result.level = warning_text ? LineLevel::Warning : LineLevel::Error;
    else if (green) result.level = LineLevel::Good;
    else if (from_stderr) result.level = warning_text ? LineLevel::Warning : LineLevel::Error;
    else if (starts_with(clean, "Error")) result.level = LineLevel::Error;
    else if (clean.find("Warning") != std::string::npos) result.level = LineLevel::Warning;

    std::lock_guard<std::mutex> lock(model_.mutex());
    MiningData& data = model_.data();
    ++data.lines_seen;
    if (!parse_status_line(clean, now, data)) parse_events(clean, now, data);
    if (result.level == LineLevel::Error || result.level == LineLevel::Warning)
        StatsModel::push_event_locked(data, result.level, clean);
    return result;
}

}
