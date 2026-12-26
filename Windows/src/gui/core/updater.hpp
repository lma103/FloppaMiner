#pragma once

#include <functional>
#include <string>

#include "core/settings.hpp"

namespace floppa::gui {

struct Version {
    bool valid = false;
    int major = 0;
    int minor = 0;
    int patch = 0;
    std::string pre;
};

struct UpdateInfo {
    std::string version;
    std::string url;
    std::string notes;
    std::string published;
};

enum class UpdateStatus { Disabled, NoSource, NotDue, UpToDate, Available, Ignored, Error };

struct UpdateCheckResult {
    UpdateStatus status = UpdateStatus::Disabled;
    UpdateInfo info;
    std::string message;
};

Version parse_version(const std::string& text);
int compare_versions(const Version& a, const Version& b);
bool parse_update_manifest(const std::string& text, UpdateInfo& out, std::string& error);
std::string validate_update_source(const std::string& url);
bool safe_release_link(const std::string& url);

class UpdateChecker {
public:
    using Fetcher = std::function<bool(const std::string& url, std::string& body, std::string& error)>;

    explicit UpdateChecker(Fetcher fetcher) : fetcher_(std::move(fetcher)) {}

    UpdateCheckResult check(const AppSettings& settings, long long now_epoch, const std::string& current_version, bool force) const;

private:
    Fetcher fetcher_;
};

bool http_get(const std::string& url, std::string& body, std::string& error);

}
