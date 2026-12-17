#pragma once

#include "emu/SystemRegistry.h"

#include <cstdint>
#include <filesystem>
#include <future>
#include <string>
#include <vector>

namespace frontend {

// The ROM library: files with a supported extension found under the user's library folders.
// Scanning runs on a worker thread; detection uses the file extension only (the system is
// confirmed from the file's contents when it is opened).
class RomLibrary {
public:
    struct Entry {
        std::filesystem::path path;
        std::string name;       // file name (UTF-8)
        std::string folder;     // folder relative to the library folder it was found in
        std::string systemName; // from the extension
        std::uintmax_t size = 0;
    };

    explicit RomLibrary(const emu::SystemRegistry& registry) : registry_(registry) {}
    ~RomLibrary();

    std::vector<std::filesystem::path>& folders() { return folders_; }

    void rescan();
    bool scanning() const { return scan_.valid(); }
    // Picks up a finished scan; call once per UI frame.
    void poll();

    const std::vector<Entry>& entries() const { return entries_; }

private:
    static std::vector<Entry> scanFolders(std::vector<std::filesystem::path> folders,
                                          std::vector<std::pair<std::string, std::string>> extensions);

    const emu::SystemRegistry& registry_;
    std::vector<std::filesystem::path> folders_;
    std::vector<Entry> entries_;
    std::future<std::vector<Entry>> scan_;
};

} // namespace frontend
