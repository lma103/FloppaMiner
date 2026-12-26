#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "core/config.hpp"

namespace floppa::gui {

struct Profile {
    std::string name;
    std::string ui_mode = "simple";
    MinerConfig config;
};

struct ProfileEntry {
    std::string name;
    std::filesystem::path path;
    bool valid = true;
    std::string problem;
};

constexpr size_t kMaxProfiles = 200;
constexpr size_t kMaxProfileNameLength = 60;

class ProfileStore {
public:
    explicit ProfileStore(std::filesystem::path directory);

    std::vector<ProfileEntry> list() const;
    bool exists(const std::string& name) const;
    bool load(const std::string& name, Profile& out, std::vector<std::string>& warnings, std::string& error) const;
    bool save(const Profile& profile, std::string& error) const;
    bool remove(const std::string& name, std::string& error) const;
    bool rename(const std::string& from, const std::string& to, std::string& error) const;
    bool duplicate(const std::string& from, const std::string& to, std::string& error) const;

    static std::string serialize(const Profile& profile);
    static bool parse(const std::string& text, Profile& out, std::vector<std::string>& warnings, std::string& error);

    const std::filesystem::path& directory() const { return directory_; }

private:
    bool find(const std::string& name, std::filesystem::path& path) const;
    std::filesystem::path path_for_new(const std::string& name) const;

    std::filesystem::path directory_;
};

bool load_working_config(const std::filesystem::path& path, Profile& out, std::vector<std::string>& warnings, std::string& error);
bool save_working_config(const std::filesystem::path& path, const Profile& profile, std::string& error);

}
