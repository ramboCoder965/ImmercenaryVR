#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

struct tdk_disc;

namespace im {

struct DiscInfo {
    std::string source_path;
    std::string volume_label;
    bool is_disc_image = false;
    int file_count = 0;
    uint32_t p_size = 0;
    uint32_t p1e_size = 0;
    uint32_t launchme_size = 0;
};

// Unified case-insensitive Virtual Filesystem over either:
//  - a retail 3DO Opera disc image (.bin / .img / .iso / .cue) via 3dokit's tdk_opera, OR
//  - an extracted host directory tree.
// Thread-safe for concurrent asset loading.
class OperaVfs {
public:
    OperaVfs() = default;
    ~OperaVfs();

    OperaVfs(const OperaVfs&) = delete;
    OperaVfs& operator=(const OperaVfs&) = delete;

    // Open a specific .bin/.img/.iso/.cue file or extracted directory.
    bool open(const std::filesystem::path& path);

    // Search a list of candidate paths (files or directories) and open the first valid Immercenary disc.
    bool open_first_valid(const std::vector<std::filesystem::path>& candidates);

    void close();
    bool is_open() const;

    const DiscInfo& info() const { return info_; }
    const std::string& last_error() const { return last_error_; }

    // Path may use '/' or '\\' and optional leading '/', or 3DO aliases like "$Perfect/..." / "$Floor/...".
    bool exists(const std::string& path) const;
    bool read_file(const std::string& path, std::vector<uint8_t>& out) const;
    bool read_range(const std::string& path, uint32_t offset, uint32_t length, std::vector<uint8_t>& out) const;
    uint32_t file_size(const std::string& path) const;

    // Enumerate all files (relative paths with '/').
    std::vector<std::string> list_files() const;

private:
    std::string normalize_path(const std::string& path) const;
    std::filesystem::path resolve_host_path(const std::string& norm_path) const;
    void populate_disc_summary();

    mutable std::mutex mutex_;
    tdk_disc* disc_ = nullptr;
    std::filesystem::path dir_root_;
    DiscInfo info_;
    std::string last_error_;
};

}  // namespace im
