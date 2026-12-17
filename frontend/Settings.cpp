#include "Settings.h"

#include "emu/Util.h"

#include <charconv>

namespace frontend {

void Settings::load(const std::filesystem::path& path)
{
    path_ = path;
    values_.clear();
    const auto data = emu::readFile(path);
    if (!data)
        return;
    std::string_view text(reinterpret_cast<const char*>(data->data()), data->size());
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty() || line.front() == '#')
            continue;
        const auto eq = line.find('=');
        if (eq != std::string_view::npos)
            values_[std::string(line.substr(0, eq))] = std::string(line.substr(eq + 1));
    }
}

bool Settings::save() const
{
    if (path_.empty())
        return false;
    std::string text = "# Emulator settings. Edit while the emulator is closed.\n";
    for (const auto& [key, value] : values_)
        text += key + "=" + value + "\n";
    return emu::writeFile(path_, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

std::string Settings::getString(std::string_view key, std::string_view fallback) const
{
    const auto it = values_.find(key);
    return it != values_.end() ? it->second : std::string(fallback);
}

int Settings::getInt(std::string_view key, int fallback) const
{
    const auto it = values_.find(key);
    if (it == values_.end())
        return fallback;
    int value = fallback;
    const auto& s = it->second;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    return ec == std::errc{} && ptr == s.data() + s.size() ? value : fallback;
}

bool Settings::getBool(std::string_view key, bool fallback) const { return getInt(key, fallback ? 1 : 0) != 0; }

std::vector<std::string> Settings::getList(std::string_view key) const
{
    std::vector<std::string> out;
    const std::string value = getString(key);
    std::size_t start = 0;
    while (start < value.size()) {
        const auto bar = value.find('|', start);
        const auto end = bar == std::string::npos ? value.size() : bar;
        if (end > start)
            out.push_back(value.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

void Settings::setString(std::string_view key, std::string_view value)
{
    // Keys and values are single lines.
    std::string v(value);
    for (char& c : v)
        if (c == '\n' || c == '\r')
            c = ' ';
    values_[std::string(key)] = std::move(v);
}

void Settings::setList(std::string_view key, const std::vector<std::string>& values)
{
    std::string joined;
    for (const auto& v : values) {
        if (v.find('|') != std::string::npos)
            continue; // cannot be represented
        joined += (joined.empty() ? "" : "|") + v;
    }
    setString(key, joined);
}

void Settings::erase(std::string_view key)
{
    if (const auto it = values_.find(key); it != values_.end())
        values_.erase(it);
}

} // namespace frontend
