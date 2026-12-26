#include "core/profiles.hpp"

#include <algorithm>
#include <system_error>

#include "core/paths.hpp"
#include "core/text.hpp"

namespace floppa::gui {
namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxProfileBytes = 256 * 1024;
constexpr int kProfileFormat = 1;

bool is_json_file(const fs::path& path) {
    return to_lower(path.extension().string()) == ".json";
}

}

ProfileStore::ProfileStore(fs::path directory) : directory_(std::move(directory)) {}

std::string ProfileStore::serialize(const Profile& profile) {
    nlohmann::json j;
    j["format"] = kProfileFormat;
    j["name"] = profile.name;
    j["ui_mode"] = profile.ui_mode;
    j["config"] = config_to_json(profile.config, profile.config.save_password);
    return j.dump(2) + "\n";
}

bool ProfileStore::parse(const std::string& text, Profile& out, std::vector<std::string>& warnings, std::string& error) {
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        error = "The profile file is damaged (it is not valid JSON).";
        return false;
    }
    const auto format = j.find("format");
    if (format == j.end() || !format->is_number_integer()) {
        error = "The profile file has no format version.";
        return false;
    }
    if (format->get<int>() > kProfileFormat) {
        error = "This profile was saved by a newer FloppaMiner (format " + std::to_string(format->get<int>()) +
                "). Update FloppaMiner to open it.";
        return false;
    }
    Profile profile;
    const auto name = j.find("name");
    if (name == j.end() || !name->is_string() || !is_safe_name(name->get<std::string>(), kMaxProfileNameLength)) {
        error = "The profile has no valid name.";
        return false;
    }
    profile.name = name->get<std::string>();
    const auto mode = j.find("ui_mode");
    if (mode != j.end() && mode->is_string() && (mode->get<std::string>() == "simple" || mode->get<std::string>() == "advanced"))
        profile.ui_mode = mode->get<std::string>();
    const auto config = j.find("config");
    if (config == j.end()) {
        error = "The profile has no configuration block.";
        return false;
    }
    if (!config_from_json(*config, profile.config, warnings)) {
        error = "The profile configuration is not valid.";
        return false;
    }
    out = profile;
    return true;
}

std::vector<ProfileEntry> ProfileStore::list() const {
    std::vector<ProfileEntry> entries;
    std::error_code ec;
    if (!fs::is_directory(directory_, ec)) return entries;
    for (const auto& item : fs::directory_iterator(directory_, ec)) {
        if (entries.size() >= kMaxProfiles) break;
        std::error_code file_ec;
        if (!item.is_regular_file(file_ec) || !is_json_file(item.path())) continue;
        ProfileEntry entry;
        entry.path = item.path();
        std::string text;
        std::string error;
        Profile profile;
        std::vector<std::string> warnings;
        if (read_text_file(item.path(), text, kMaxProfileBytes, error) && parse(text, profile, warnings, error)) {
            entry.name = profile.name;
        } else {
            entry.valid = false;
            entry.name = path_to_utf8(item.path().stem());
            entry.problem = error;
        }
        entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const ProfileEntry& a, const ProfileEntry& b) {
        return to_lower(a.name) < to_lower(b.name);
    });
    return entries;
}

bool ProfileStore::find(const std::string& name, fs::path& path) const {
    for (const auto& entry : list()) {
        if (entry.valid && entry.name == name) {
            path = entry.path;
            return true;
        }
    }
    return false;
}

bool ProfileStore::exists(const std::string& name) const {
    fs::path path;
    return find(name, path);
}

fs::path ProfileStore::path_for_new(const std::string& name) const {
    const std::string base = file_safe_name(name);
    for (int attempt = 0; attempt < 1000; ++attempt) {
        const std::string file = attempt == 0 ? base + ".json" : base + "-" + std::to_string(attempt + 1) + ".json";
        const fs::path candidate = directory_ / file;
        std::error_code ec;
        if (!fs::exists(candidate, ec)) return candidate;
    }
    return directory_ / (base + "-overflow.json");
}

bool ProfileStore::load(const std::string& name, Profile& out, std::vector<std::string>& warnings, std::string& error) const {
    fs::path path;
    if (!find(name, path)) {
        error = "No profile named \"" + name + "\".";
        return false;
    }
    std::string text;
    if (!read_text_file(path, text, kMaxProfileBytes, error)) return false;
    return parse(text, out, warnings, error);
}

bool ProfileStore::save(const Profile& profile, std::string& error) const {
    if (!is_safe_name(profile.name, kMaxProfileNameLength)) {
        error = "Profile names must be 1-60 characters and cannot contain / \\ : * ? \" < > | or start with a dot.";
        return false;
    }
    fs::path path;
    if (!find(profile.name, path)) {
        if (list().size() >= kMaxProfiles) {
            error = "Too many profiles (200 at most). Delete some first.";
            return false;
        }
        path = path_for_new(profile.name);
    }
    return write_text_file_atomic(path, serialize(profile), error);
}

bool ProfileStore::remove(const std::string& name, std::string& error) const {
    fs::path path;
    if (!find(name, path)) {
        error = "No profile named \"" + name + "\".";
        return false;
    }
    std::error_code ec;
    fs::remove(path, ec);
    if (ec) {
        error = "Cannot delete the profile file: " + ec.message();
        return false;
    }
    return true;
}

bool ProfileStore::rename(const std::string& from, const std::string& to, std::string& error) const {
    if (from == to) return true;
    if (!is_safe_name(to, kMaxProfileNameLength)) {
        error = "Profile names must be 1-60 characters and cannot contain / \\ : * ? \" < > | or start with a dot.";
        return false;
    }
    if (exists(to)) {
        error = "A profile named \"" + to + "\" already exists.";
        return false;
    }
    Profile profile;
    std::vector<std::string> warnings;
    if (!load(from, profile, warnings, error)) return false;
    fs::path old_path;
    find(from, old_path);
    profile.name = to;
    if (!write_text_file_atomic(old_path, serialize(profile), error)) return false;
    return true;
}

bool ProfileStore::duplicate(const std::string& from, const std::string& to, std::string& error) const {
    if (!is_safe_name(to, kMaxProfileNameLength)) {
        error = "Profile names must be 1-60 characters and cannot contain / \\ : * ? \" < > | or start with a dot.";
        return false;
    }
    if (exists(to)) {
        error = "A profile named \"" + to + "\" already exists.";
        return false;
    }
    Profile profile;
    std::vector<std::string> warnings;
    if (!load(from, profile, warnings, error)) return false;
    profile.name = to;
    return save(profile, error);
}

bool load_working_config(const fs::path& path, Profile& out, std::vector<std::string>& warnings, std::string& error) {
    std::string text;
    if (!read_text_file(path, text, kMaxProfileBytes, error)) return false;
    return ProfileStore::parse(text, out, warnings, error);
}

bool save_working_config(const fs::path& path, const Profile& profile, std::string& error) {
    return write_text_file_atomic(path, ProfileStore::serialize(profile), error);
}

}
