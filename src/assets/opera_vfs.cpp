#include "assets/opera_vfs.h"
#include "core/log.h"

extern "C" {
#include "tdk_opera.h"
}

#include <algorithm>
#include <cctype>
#include <fstream>
#include <utility>

namespace fs = std::filesystem;

namespace im {

namespace {

std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string expand_alias(const std::string& p) {
    // Standard Immercenary AppStartup aliases ($boot, $Perfect, $Floor, $DOASys, $Characters, $Music, $Film, $Stream, $Objects, $HUD, $Weapons).
    static const std::pair<const char*, const char*> kAliases[] = {
        {"$boot/",       ""},
        {"$perfect/",    "Perfect/"},
        {"$floor/",      "Perfect/Floor/"},
        {"$doasys/",     "Perfect/DOASys/"},
        {"$characters/", "Perfect/Characters/"},
        {"$music/",      "Perfect/Music/"},
        {"$film/",       "Perfect/Film/"},
        {"$stream/",     "Perfect/Stream/"},
        {"$objects/",    "Perfect/Objects/"},
        {"$hud/",        "Perfect/HUD/"},
        {"$weapons/",    "Perfect/Weapons/"},
        {"$audio/",      "System/Audio/"},
    };
    std::string low = to_lower_ascii(p);
    for (const auto& [prefix, repl] : kAliases) {
        std::string lp(prefix);
        if (low.rfind(lp, 0) == 0) {
            return std::string(repl) + p.substr(lp.size());
        }
    }
    return p;
}

}  // namespace

OperaVfs::~OperaVfs() {
    close();
}

void OperaVfs::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (disc_) {
        tdk_disc_close(disc_);
        disc_ = nullptr;
    }
    dir_root_.clear();
    info_ = {};
    last_error_.clear();
}

bool OperaVfs::is_open() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return disc_ != nullptr || !dir_root_.empty();
}

bool OperaVfs::open(const fs::path& path) {
    close();
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        last_error_ = "Path does not exist: " + path.string();
        return false;
    }

    if (fs::is_directory(path, ec)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            dir_root_ = path;
            info_.source_path = path.string();
            info_.volume_label = "HOST-DIR";
            info_.is_disc_image = false;
        }
        if (!exists("Perfect/CondensedPerfectWorld.B3D")) {
            last_error_ = "Directory does not contain Immercenary files: " + path.string();
            close();
            return false;
        }
        populate_disc_summary();
        IM_LOGI("Opened Immercenary directory: %s (%d files)", info_.source_path.c_str(), info_.file_count);
        return true;
    }

    tdk_disc* d = tdk_disc_open(path.string().c_str());
    if (!d) {
        last_error_ = tdk_disc_error() ? tdk_disc_error() : ("Failed to open disc image: " + path.string());
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        disc_ = d;
        info_.source_path = path.string();
        info_.volume_label = tdk_disc_label(d) ? tdk_disc_label(d) : "";
        info_.is_disc_image = true;
    }

    if (!exists("Perfect/CondensedPerfectWorld.B3D")) {
        last_error_ = "Disc image is not Immercenary: " + path.string();
        close();
        return false;
    }

    populate_disc_summary();
    IM_LOGI("Opened Immercenary disc image: %s (label='%s', %d files, p=%u B, p1e=%u B, launchme=%u B)",
            info_.source_path.c_str(), info_.volume_label.c_str(), info_.file_count,
            info_.p_size, info_.p1e_size, info_.launchme_size);
    return true;
}

bool OperaVfs::open_first_valid(const std::vector<fs::path>& candidates) {
    for (const auto& c : candidates) {
        std::error_code ec;
        if (!fs::exists(c, ec)) continue;
        if (open(c)) return true;

        // If candidate is a directory containing disc images (.cue/.bin/.img/.iso), probe those too.
        if (fs::is_directory(c, ec)) {
            for (const auto& entry : fs::directory_iterator(c, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                std::string ext = to_lower_ascii(entry.path().extension().string());
                if (ext == ".cue" || ext == ".bin" || ext == ".img" || ext == ".iso") {
                    if (open(entry.path())) return true;
                }
            }
        }
    }
    last_error_ = "No valid Immercenary disc image (.bin/.img/.iso/.cue) or extracted directory found.";
    return false;
}

std::string OperaVfs::normalize_path(const std::string& path) const {
    std::string s = path;
    std::replace(s.begin(), s.end(), '\\', '/');
    while (!s.empty() && (s.front() == '/' || s.front() == '^')) {
        s.erase(s.begin());
    }
    s = expand_alias(s);
    while (!s.empty() && s.front() == '/') {
        s.erase(s.begin());
    }
    return s;
}

fs::path OperaVfs::resolve_host_path(const std::string& norm_path) const {
    fs::path cur = dir_root_;
    size_t pos = 0;
    while (pos < norm_path.size()) {
        size_t slash = norm_path.find('/', pos);
        std::string part = (slash == std::string::npos)
                               ? norm_path.substr(pos)
                               : norm_path.substr(pos, slash - pos);
        pos = (slash == std::string::npos) ? norm_path.size() : slash + 1;
        if (part.empty() || part == ".") continue;

        fs::path direct = cur / part;
        std::error_code ec;
        if (fs::exists(direct, ec)) {
            cur = direct;
            continue;
        }
        bool matched = false;
        for (const auto& ent : fs::directory_iterator(cur, ec)) {
            if (iequals(ent.path().filename().string(), part)) {
                cur = ent.path();
                matched = true;
                break;
            }
        }
        if (!matched) return {};
    }
    return cur;
}

void OperaVfs::populate_disc_summary() {
    auto files = list_files();
    info_.file_count = static_cast<int>(files.size());
    info_.p_size = file_size("p");
    info_.p1e_size = file_size("p1e");
    info_.launchme_size = file_size("launchme");
}

bool OperaVfs::exists(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string norm = normalize_path(path);
    if (disc_) {
        const tdk_entry* e = tdk_disc_find(disc_, norm.c_str());
        return e != nullptr && !e->is_dir;
    }
    if (!dir_root_.empty()) {
        fs::path p = resolve_host_path(norm);
        std::error_code ec;
        return !p.empty() && fs::is_regular_file(p, ec);
    }
    return false;
}

uint32_t OperaVfs::file_size(const std::string& path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string norm = normalize_path(path);
    if (disc_) {
        const tdk_entry* e = tdk_disc_find(disc_, norm.c_str());
        return (e && !e->is_dir) ? e->size : 0;
    }
    if (!dir_root_.empty()) {
        fs::path p = resolve_host_path(norm);
        std::error_code ec;
        if (!p.empty() && fs::is_regular_file(p, ec)) {
            return static_cast<uint32_t>(fs::file_size(p, ec));
        }
    }
    return 0;
}

bool OperaVfs::read_file(const std::string& path, std::vector<uint8_t>& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    out.clear();
    std::string norm = normalize_path(path);
    if (disc_) {
        const tdk_entry* e = tdk_disc_find(disc_, norm.c_str());
        if (!e || e->is_dir) return false;
        out.resize(e->size);
        if (e->size == 0) return true;
        uint32_t got = tdk_disc_read(disc_, e, 0, out.data(), e->size);
        if (got != e->size) {
            out.clear();
            return false;
        }
        return true;
    }
    if (!dir_root_.empty()) {
        fs::path p = resolve_host_path(norm);
        if (p.empty()) return false;
        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if (!f) return false;
        std::streamsize sz = f.tellg();
        if (sz < 0) return false;
        f.seekg(0, std::ios::beg);
        out.resize(static_cast<size_t>(sz));
        if (sz > 0 && !f.read(reinterpret_cast<char*>(out.data()), sz)) {
            out.clear();
            return false;
        }
        return true;
    }
    return false;
}

bool OperaVfs::read_range(const std::string& path, uint32_t offset, uint32_t length, std::vector<uint8_t>& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    out.clear();
    std::string norm = normalize_path(path);
    if (disc_) {
        const tdk_entry* e = tdk_disc_find(disc_, norm.c_str());
        if (!e || e->is_dir || offset > e->size) return false;
        uint32_t avail = std::min(length, e->size - offset);
        out.resize(avail);
        if (avail == 0) return true;
        uint32_t got = tdk_disc_read(disc_, e, offset, out.data(), avail);
        out.resize(got);
        return true;
    }
    if (!dir_root_.empty()) {
        fs::path p = resolve_host_path(norm);
        if (p.empty()) return false;
        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if (!f) return false;
        std::streamsize sz = f.tellg();
        if (sz < 0 || static_cast<uint64_t>(offset) > static_cast<uint64_t>(sz)) return false;
        uint32_t avail = static_cast<uint32_t>(std::min<uint64_t>(length, static_cast<uint64_t>(sz) - offset));
        f.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        out.resize(avail);
        if (avail > 0 && !f.read(reinterpret_cast<char*>(out.data()), avail)) {
            out.clear();
            return false;
        }
        return true;
    }
    return false;
}

std::vector<std::string> OperaVfs::list_files() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> files;
    if (disc_) {
        int n = tdk_disc_count(disc_);
        files.reserve(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            const tdk_entry* e = tdk_disc_entry(disc_, i);
            if (e && !e->is_dir) {
                files.emplace_back(e->path);
            }
        }
    } else if (!dir_root_.empty()) {
        std::error_code ec;
        for (const auto& ent : fs::recursive_directory_iterator(dir_root_, ec)) {
            if (!ent.is_regular_file(ec)) continue;
            fs::path rel = fs::relative(ent.path(), dir_root_, ec);
            if (!ec) {
                files.push_back(rel.generic_string());
            }
        }
        std::sort(files.begin(), files.end());
    }
    return files;
}

}  // namespace im
