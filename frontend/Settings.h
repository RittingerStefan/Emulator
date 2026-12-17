#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace frontend {

// Persistent application settings: a flat, sorted "key=value" text file (UTF-8) in the user
// data folder. Unknown keys are kept, so older and newer versions can share the file.
class Settings {
public:
    void load(const std::filesystem::path& path);
    bool save() const; // to the path given to load()

    std::string getString(std::string_view key, std::string_view fallback = {}) const;
    int getInt(std::string_view key, int fallback) const;
    bool getBool(std::string_view key, bool fallback) const;
    std::vector<std::string> getList(std::string_view key) const; // '|'-separated

    // Distinct names: with overloads, a string literal would silently pick the bool version.
    void setString(std::string_view key, std::string_view value);
    void setInt(std::string_view key, int value) { setString(key, std::to_string(value)); }
    void setBool(std::string_view key, bool value) { setString(key, value ? std::string_view("1") : std::string_view("0")); }
    void setList(std::string_view key, const std::vector<std::string>& values);
    void erase(std::string_view key);

private:
    std::filesystem::path path_;
    std::map<std::string, std::string, std::less<>> values_;
};

} // namespace frontend
