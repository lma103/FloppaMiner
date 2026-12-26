#include "core/updater.hpp"

#include <nlohmann/json.hpp>

#include "core/text.hpp"

namespace floppa::gui {
namespace {

bool is_loopback_http(const std::string& url) {
    static const std::string scheme = "http://";
    if (!starts_with(url, scheme) || url.find('@') != std::string::npos) return false;
    const size_t end = url.find_first_of("/?#", scheme.size());
    std::string authority = url.substr(scheme.size(), end == std::string::npos ? std::string::npos : end - scheme.size());
    if (authority.empty() || authority.find('@') != std::string::npos) return false;
    std::string host = authority;
    if (host.front() == '[') {
        const size_t close = host.find(']');
        if (close == std::string::npos) return false;
        const std::string rest = host.substr(close + 1);
        host = host.substr(0, close + 1);
        if (!rest.empty() && rest.front() != ':') return false;
        for (size_t i = 1; i < rest.size(); ++i)
            if (rest[i] < '0' || rest[i] > '9') return false;
    } else {
        const size_t colon = host.find(':');
        if (colon != std::string::npos) {
            const std::string port = host.substr(colon + 1);
            host = host.substr(0, colon);
            for (char c : port)
                if (c < '0' || c > '9') return false;
        }
    }
    return host == "127.0.0.1" || host == "localhost" || host == "[::1]";
}

std::string string_field(const nlohmann::json& j, const char* key, size_t max_len) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return {};
    return sanitize_line(it->get<std::string>(), max_len);
}

int compare_pre(const std::string& a, const std::string& b) {
    if (a.empty() && b.empty()) return 0;
    if (a.empty()) return 1;
    if (b.empty()) return -1;
    const auto pa = split(a, '.');
    const auto pb = split(b, '.');
    for (size_t i = 0; i < std::min(pa.size(), pb.size()); ++i) {
        int na = 0, nb = 0;
        const bool a_num = parse_int(pa[i], na);
        const bool b_num = parse_int(pb[i], nb);
        if (a_num && b_num) {
            if (na != nb) return na < nb ? -1 : 1;
        } else if (a_num != b_num) {
            return a_num ? -1 : 1;
        } else if (pa[i] != pb[i]) {
            return pa[i] < pb[i] ? -1 : 1;
        }
    }
    if (pa.size() == pb.size()) return 0;
    return pa.size() < pb.size() ? -1 : 1;
}

}

Version parse_version(const std::string& input) {
    Version v;
    std::string text = trim(input);
    if (!text.empty() && (text[0] == 'v' || text[0] == 'V')) text = text.substr(1);
    const auto plus = text.find('+');
    if (plus != std::string::npos) text = text.substr(0, plus);
    const auto dash = text.find('-');
    if (dash != std::string::npos) {
        v.pre = text.substr(dash + 1);
        text = text.substr(0, dash);
    }
    const auto parts = split(text, '.');
    if (parts.size() < 2 || parts.size() > 3) return v;
    int numbers[3] = {0, 0, 0};
    for (size_t i = 0; i < parts.size(); ++i)
        if (!parse_int(parts[i], numbers[i]) || numbers[i] < 0 || numbers[i] > 100000) return v;
    v.major = numbers[0];
    v.minor = numbers[1];
    v.patch = numbers[2];
    v.valid = true;
    return v;
}

int compare_versions(const Version& a, const Version& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return compare_pre(a.pre, b.pre);
}

bool safe_release_link(const std::string& url) {
    if (url.size() > 2048) return false;
    for (unsigned char c : url)
        if (c <= 32 || c == 127) return false;
    return starts_with(url, "https://");
}

std::string validate_update_source(const std::string& url) {
    if (url.empty()) return "No update source is configured.";
    if (url.size() > 2048) return "The update source URL is too long.";
    for (unsigned char c : url)
        if (c <= 32 || c == 127) return "The update source URL contains spaces or control characters.";
    if (starts_with(url, "https://") || is_loopback_http(url)) return {};
    return "The update source must be an https:// URL.";
}

bool parse_update_manifest(const std::string& text, UpdateInfo& out, std::string& error) {
    if (text.size() > 512 * 1024) {
        error = "The update information is too large.";
        return false;
    }
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        error = "The update information is not valid JSON.";
        return false;
    }
    UpdateInfo info;
    info.version = string_field(j, "version", 64);
    if (info.version.empty()) info.version = string_field(j, "tag_name", 64);
    info.url = string_field(j, "url", 2048);
    if (info.url.empty()) info.url = string_field(j, "html_url", 2048);
    info.notes = string_field(j, "notes", 2000);
    if (info.notes.empty()) info.notes = string_field(j, "body", 2000);
    info.published = string_field(j, "published", 40);
    if (info.published.empty()) info.published = string_field(j, "published_at", 40);
    if (!parse_version(info.version).valid) {
        error = "The update information has no valid version number.";
        return false;
    }
    if (!info.url.empty() && !safe_release_link(info.url)) {
        error = "The update information contains a link that is not a plain https:// address.";
        return false;
    }
    out = info;
    return true;
}

UpdateCheckResult UpdateChecker::check(const AppSettings& settings, long long now_epoch, const std::string& current_version,
                                       bool force) const {
    UpdateCheckResult result;
    if (!settings.check_updates && !force) {
        result.status = UpdateStatus::Disabled;
        result.message = "Update checks are turned off.";
        return result;
    }
    if (settings.update_url.empty()) {
        result.status = UpdateStatus::NoSource;
        result.message = "No update source is configured. FloppaMiner has no official release feed yet, so nothing is checked.";
        return result;
    }
    const std::string source_problem = validate_update_source(settings.update_url);
    if (!source_problem.empty()) {
        result.status = UpdateStatus::Error;
        result.message = source_problem;
        return result;
    }
    if (!force) {
        const long long interval = static_cast<long long>(settings.update_interval_hours) * 3600;
        if (settings.last_update_check > 0 && now_epoch >= settings.last_update_check && now_epoch - settings.last_update_check < interval) {
            result.status = UpdateStatus::NotDue;
            result.message = "The next update check is not due yet.";
            return result;
        }
    }
    if (!fetcher_) {
        result.status = UpdateStatus::Error;
        result.message = "This build cannot download update information.";
        return result;
    }
    std::string body;
    std::string error;
    if (!fetcher_(settings.update_url, body, error)) {
        result.status = UpdateStatus::Error;
        result.message = "Could not read the update information: " + error;
        return result;
    }
    UpdateInfo info;
    if (!parse_update_manifest(body, info, error)) {
        result.status = UpdateStatus::Error;
        result.message = error;
        return result;
    }
    const Version current = parse_version(current_version);
    const Version latest = parse_version(info.version);
    result.info = info;
    if (!current.valid || compare_versions(latest, current) <= 0) {
        result.status = UpdateStatus::UpToDate;
        result.message = "FloppaMiner " + current_version + " is up to date.";
        return result;
    }
    if (!force && !settings.ignored_version.empty() && parse_version(settings.ignored_version).valid &&
        compare_versions(latest, parse_version(settings.ignored_version)) <= 0) {
        result.status = UpdateStatus::Ignored;
        result.message = "Version " + info.version + " is available but was ignored.";
        return result;
    }
    result.status = UpdateStatus::Available;
    result.message = "FloppaMiner " + info.version + " is available.";
    return result;
}

}
