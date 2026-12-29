#include "core/settings.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace im {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool parse_bool(const std::string& v, bool fallback) {
    if (v == "1" || v == "true" || v == "TRUE" || v == "on" || v == "ON") return true;
    if (v == "0" || v == "false" || v == "FALSE" || v == "off" || v == "OFF") return false;
    return fallback;
}

float parse_float(const std::string& v, float fallback) {
    try {
        float f = std::stof(v);
        return std::isfinite(f) ? f : fallback;
    } catch (...) {
        return fallback;
    }
}

int parse_int(const std::string& v, int fallback) {
    try {
        return std::stoi(v);
    } catch (...) {
        return fallback;
    }
}

}  // namespace

bool UserSettings::load_from_file(const std::filesystem::path& path) {
    std::ifstream f(path);
    if (!f) return false;

    std::string line;
    int lines_read = 0;
    while (std::getline(f, line) && lines_read < 256) {
        ++lines_read;
        std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(t.substr(0, eq));
        std::string val = trim(t.substr(eq + 1));

        if (key == "english_language") {
            english_language = parse_bool(val, english_language);
        } else if (key == "high_refresh_120hz") {
            high_refresh_120hz = parse_bool(val, high_refresh_120hz);
        } else if (key == "smooth_turn") {
            smooth_turn = parse_bool(val, smooth_turn);
        } else if (key == "snap_turn_deg") {
            int d = parse_int(val, snap_turn_deg);
            if (d == 15 || d == 30 || d == 45) snap_turn_deg = d;
        } else if (key == "smooth_turn_dps") {
            smooth_turn_dps = std::clamp(parse_float(val, smooth_turn_dps), 45.0f, 180.0f);
        } else if (key == "left_handed") {
            left_handed = parse_bool(val, left_handed);
        } else if (key == "comfort_vignette") {
            comfort_vignette = parse_bool(val, comfort_vignette);
        } else if (key == "haptics_enabled") {
            haptics_enabled = parse_bool(val, haptics_enabled);
        } else if (key == "seated_height_offset_m") {
            seated_height_offset_m = std::clamp(parse_float(val, seated_height_offset_m), -0.5f, 0.8f);
        } else if (key == "master_volume") {
            master_volume = std::clamp(parse_float(val, master_volume), 0.0f, 1.0f);
        } else if (key == "authentic_momentum") {
            authentic_momentum = parse_bool(val, authentic_momentum);
        }
    }
    return true;
}

bool UserSettings::save_to_file(const std::filesystem::path& path) const {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            IM_LOGE("UserSettings: cannot write %s", tmp.string().c_str());
            return false;
        }
        f << "# ImmercenaryVR User Settings\n";
        f << "english_language=" << (english_language ? 1 : 0) << "\n";
        f << "high_refresh_120hz=" << (high_refresh_120hz ? 1 : 0) << "\n";
        f << "smooth_turn=" << (smooth_turn ? 1 : 0) << "\n";
        f << "snap_turn_deg=" << snap_turn_deg << "\n";
        f << "smooth_turn_dps=" << smooth_turn_dps << "\n";
        f << "left_handed=" << (left_handed ? 1 : 0) << "\n";
        f << "comfort_vignette=" << (comfort_vignette ? 1 : 0) << "\n";
        f << "haptics_enabled=" << (haptics_enabled ? 1 : 0) << "\n";
        f << "seated_height_offset_m=" << seated_height_offset_m << "\n";
        f << "master_volume=" << master_volume << "\n";
        f << "authentic_momentum=" << (authentic_momentum ? 1 : 0) << "\n";
        f.flush();
        if (!f.good()) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    return true;
}

void UserSettings::cycle_row(int row, int dir) {
    const int step = (dir >= 0) ? 1 : -1;
    switch (row) {
        case 0:
            english_language = !english_language;
            break;
        case 1:
            high_refresh_120hz = !high_refresh_120hz;
            break;
        case 2:
            smooth_turn = !smooth_turn;
            break;
        case 3: {
            static constexpr int kSnaps[3] = {15, 30, 45};
            int idx = (snap_turn_deg == 15) ? 0 : (snap_turn_deg == 45 ? 2 : 1);
            idx = (idx + step + 3) % 3;
            snap_turn_deg = kSnaps[idx];
            break;
        }
        case 4:
            left_handed = !left_handed;
            break;
        case 5:
            comfort_vignette = !comfort_vignette;
            break;
        case 6:
            haptics_enabled = !haptics_enabled;
            break;
        case 7: {
            static constexpr float kHeights[4] = {0.0f, 0.25f, 0.45f, -0.20f};
            int best = 0;
            float best_d = 999.0f;
            for (int i = 0; i < 4; ++i) {
                float d = std::abs(seated_height_offset_m - kHeights[i]);
                if (d < best_d) { best_d = d; best = i; }
            }
            seated_height_offset_m = kHeights[(best + step + 4) % 4];
            break;
        }
        case 8: {
            static constexpr float kVols[5] = {0.0f, 0.25f, 0.50f, 0.75f, 1.0f};
            int best = 4;
            float best_d = 999.0f;
            for (int i = 0; i < 5; ++i) {
                float d = std::abs(master_volume - kVols[i]);
                if (d < best_d) { best_d = d; best = i; }
            }
            master_volume = kVols[(best + step + 5) % 5];
            break;
        }
        case 9:
            authentic_momentum = !authentic_momentum;
            break;
        default:
            break;
    }
}

std::string UserSettings::format_row(int row) const {
    char buf[64];
    switch (row) {
        case 0:
            return english_language ? "LANGUAGE: ENGLISH" : "LANGUAGE: ORIGINAL";
        case 1:
            return high_refresh_120hz ? "FPS MODE: 120 HZ" : "FPS MODE: 90/STD";
        case 2:
            return smooth_turn ? "VR TURN: SMOOTH" : "VR TURN: SNAP";
        case 3:
            std::snprintf(buf, sizeof(buf), "SNAP ANGLE: %d DEG", snap_turn_deg);
            return buf;
        case 4:
            return left_handed ? "DOMINANT HAND: LEFT" : "DOMINANT HAND: RIGHT";
        case 5:
            return comfort_vignette ? "VR VIGNETTE: ON" : "VR VIGNETTE: OFF";
        case 6:
            return haptics_enabled ? "VR HAPTICS: ON" : "VR HAPTICS: OFF";
        case 7:
            std::snprintf(buf, sizeof(buf), "SEATED OFFSET: %+.2f M", seated_height_offset_m);
            return buf;
        case 8:
            std::snprintf(buf, sizeof(buf), "MASTER VOLUME: %d%%",
                          static_cast<int>(std::round(master_volume * 100.0f)));
            return buf;
        case 9:
            return authentic_momentum ? "MOVEMENT: 1995 INERTIA" : "MOVEMENT: DIRECT VR";
        default:
            return "";
    }
}

}  // namespace im
