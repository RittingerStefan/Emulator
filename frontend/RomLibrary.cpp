#include "RomLibrary.h"

#include "emu/Util.h"

#include <algorithm>

namespace frontend {

namespace fs = std::filesystem;

namespace {
constexpr std::size_t kMaxFiles = 50000; // stop runaway scans (e.g. a whole drive)
}

RomLibrary::~RomLibrary()
{
    if (scan_.valid())
        scan_.wait();
}

void RomLibrary::rescan()
{
    if (scan_.valid())
        return; // one scan at a time; the user can rescan when it is done
    std::vector<std::pair<std::string, std::string>> extensions;
    for (const auto& d : registry_.all())
        for (const auto& ext : d.extensions)
            extensions.emplace_back(ext, d.name);
    scan_ = std::async(std::launch::async, &RomLibrary::scanFolders, folders_, std::move(extensions));
}

void RomLibrary::poll()
{
    if (scan_.valid() && scan_.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        entries_ = scan_.get();
}

std::vector<RomLibrary::Entry> RomLibrary::scanFolders(std::vector<fs::path> folders,
                                                       std::vector<std::pair<std::string, std::string>> extensions)
{
    std::vector<Entry> out;
    for (const auto& root : folders) {
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (out.size() >= kMaxFiles)
                return out;
            std::error_code fileEc;
            if (!it->is_regular_file(fileEc))
                continue;
            const std::string ext = emu::lowerExtension(it->path());
            const auto match = std::find_if(extensions.begin(), extensions.end(),
                                            [&](const auto& e) { return e.first == ext; });
            if (match == extensions.end())
                continue;
            Entry e;
            e.path = it->path();
            e.name = emu::pathToUtf8(it->path().filename());
            e.folder = emu::pathToUtf8(it->path().parent_path().lexically_relative(root));
            if (e.folder == ".")
                e.folder.clear();
            e.systemName = match->second;
            e.size = it->file_size(fileEc);
            out.push_back(std::move(e));
        }
    }
    std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    return out;
}

} // namespace frontend
