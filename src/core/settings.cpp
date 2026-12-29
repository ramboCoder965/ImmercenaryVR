#include "core/settings.h"
#include "core/localization.h"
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

    bool saw_language_mode = false;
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

        if (key == "language_mode") {
            int m = parse_int(val, language_mode);
            if (m >= 0 && m <= 2) {
                language_mode = m;
                english_language = (m == 1);
                saw_language_mode = true;
            }
        } else if (key == "english_language") {
            english_language = parse_bool(val, english_language);
            if (!saw_language_mode) language_mode = english_language ? 1 : 0;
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
        } else if (key == "visual_style") {
            int vs = parse_int(val, static_cast<int>(visual_style));
            if (vs >= 0 && vs <= 2) visual_style = static_cast<VisualStyle>(vs);
        } else if (key == "dynamic_lighting") {
            dynamic_lighting = parse_bool(val, dynamic_lighting);
        } else if (key == "wrist_flashlight") {
            wrist_flashlight = parse_bool(val, wrist_flashlight);
        } else if (key == "ambient_particles") {
            ambient_particles = parse_bool(val, ambient_particles);
        } else if (key == "crisp_textures") {
            crisp_textures = parse_bool(val, crisp_textures);
        } else if (key == "procedural_world_audio") {
            procedural_world_audio = parse_bool(val, procedural_world_audio);
        } else if (key == "binaural_3d_audio") {
            binaural_3d_audio = parse_bool(val, binaural_3d_audio);
        } else if (key == "sky_time_mode") {
            int sm = parse_int(val, sky_time_mode);
            if (sm >= 0 && sm <= 3) sky_time_mode = sm;
        } else if (key == "damage_popups") {
            damage_popups = parse_bool(val, damage_popups);
        } else if (key == "perf_hud") {
            perf_hud = parse_bool(val, perf_hud);
        } else if (key == "god_mode") {
            god_mode = parse_bool(val, god_mode);
        } else if (key == "infinite_ammo") {
            infinite_ammo = parse_bool(val, infinite_ammo);
        } else if (key == "character_mode") {
            int cm = parse_int(val, character_mode);
            if (cm >= 0 && cm <= 2) character_mode = cm;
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
        f << "language_mode=" << language_mode << "\n";
        f << "english_language=" << (language_mode == 1 ? 1 : 0) << "\n";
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
        f << "visual_style=" << static_cast<int>(visual_style) << "\n";
        f << "dynamic_lighting=" << (dynamic_lighting ? 1 : 0) << "\n";
        f << "wrist_flashlight=" << (wrist_flashlight ? 1 : 0) << "\n";
        f << "ambient_particles=" << (ambient_particles ? 1 : 0) << "\n";
        f << "crisp_textures=" << (crisp_textures ? 1 : 0) << "\n";
        f << "procedural_world_audio=" << (procedural_world_audio ? 1 : 0) << "\n";
        f << "binaural_3d_audio=" << (binaural_3d_audio ? 1 : 0) << "\n";
        f << "sky_time_mode=" << sky_time_mode << "\n";
        f << "damage_popups=" << (damage_popups ? 1 : 0) << "\n";
        f << "perf_hud=" << (perf_hud ? 1 : 0) << "\n";
        f << "god_mode=" << (god_mode ? 1 : 0) << "\n";
        f << "infinite_ammo=" << (infinite_ammo ? 1 : 0) << "\n";
        f << "character_mode=" << character_mode << "\n";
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
            language_mode = (language_mode + step + 3) % 3;
            english_language = (language_mode == 1);
            break;
        case 1:
            visual_style = static_cast<VisualStyle>((static_cast<int>(visual_style) + step + 3) % 3);
            break;
        case 2:
            dynamic_lighting = !dynamic_lighting;
            break;
        case 3:
            wrist_flashlight = !wrist_flashlight;
            break;
        case 4:
            ambient_particles = !ambient_particles;
            break;
        case 5:
            crisp_textures = !crisp_textures;
            break;
        case 6:
            procedural_world_audio = !procedural_world_audio;
            break;
        case 7:
            high_refresh_120hz = !high_refresh_120hz;
            break;
        case 8:
            smooth_turn = !smooth_turn;
            break;
        case 9: {
            static constexpr int kSnaps[3] = {15, 30, 45};
            int idx = (snap_turn_deg == 15) ? 0 : (snap_turn_deg == 45 ? 2 : 1);
            idx = (idx + step + 3) % 3;
            snap_turn_deg = kSnaps[idx];
            break;
        }
        case 10:
            left_handed = !left_handed;
            break;
        case 11:
            comfort_vignette = !comfort_vignette;
            break;
        case 12:
            haptics_enabled = !haptics_enabled;
            break;
        case 13: {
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
        case 14: {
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
        case 15:
            authentic_momentum = !authentic_momentum;
            break;
        case 16:
            binaural_3d_audio = !binaural_3d_audio;
            break;
        case 17:
            sky_time_mode = (sky_time_mode + step + 4) % 4;
            break;
        case 18:
            damage_popups = !damage_popups;
            break;
        case 19:
            perf_hud = !perf_hud;
            break;
        case 20:
            god_mode = !god_mode;
            break;
        case 21:
            infinite_ammo = !infinite_ammo;
            break;
        case 22:
            character_mode = (character_mode + step + 3) % 3;
            break;
        default:
            break;
    }
}

std::string UserSettings::format_row(int row) const {
    const bool ja = Localization::instance().is_japanese();
    char buf[96];
    switch (row) {
        case 0:
            if (language_mode == 2) return "言語: 日本語 (JAPANESE)";
            if (language_mode == 0) return ja ? "言語: オリジナル" : "LANGUAGE: ORIGINAL";
            return ja ? "言語: 英語 (ENGLISH)" : "LANGUAGE: ENGLISH";
        case 1:
            if (visual_style == VisualStyle::Enhanced)
                return ja ? "グラフィック: サイバーパンク拡張" : "VISUAL STYLE: ENHANCED";
            if (visual_style == VisualStyle::Classic1995)
                return ja ? "グラフィック: クラシック 1995" : "VISUAL STYLE: CLASSIC 1995";
            return ja ? "グラフィック: 3DO レトロディザ" : "VISUAL STYLE: 3DO RETRO DITHER";
        case 2:
            if (ja) return dynamic_lighting ? "動的ライティング・影: オン" : "動的ライティング・影: オフ";
            return dynamic_lighting ? "DYNAMIC LIGHTING: ON" : "DYNAMIC LIGHTING: OFF";
        case 3:
            if (ja) return wrist_flashlight ? "VRフラッシュライト: オン" : "VRフラッシュライト: オフ";
            return wrist_flashlight ? "WRIST FLASHLIGHT: ON" : "WRIST FLASHLIGHT: OFF";
        case 4:
            if (ja) return ambient_particles ? "3D天候・パーティクル: オン" : "3D天候・パーティクル: オフ";
            return ambient_particles ? "3D PARTICLES / RAIN: ON" : "3D PARTICLES / RAIN: OFF";
        case 5:
            if (ja) return crisp_textures ? "テクスチャ補間: ピクセル鮮明" : "テクスチャ補間: スムーズ";
            return crisp_textures ? "TEXTURES: CRISP PIXEL ART" : "TEXTURES: SMOOTH LINEAR";
        case 6:
            if (ja) return procedural_world_audio ? "足音・環境音: オン" : "足音・環境音: オフ";
            return procedural_world_audio ? "WORLD AUDIO / STEPS: ON" : "WORLD AUDIO / STEPS: OFF";
        case 7:
            if (ja) return high_refresh_120hz ? "FPSモード: 120 HZ" : "FPSモード: 90/標準";
            return high_refresh_120hz ? "FPS MODE: 120 HZ" : "FPS MODE: 90/STD";
        case 8:
            if (ja) return smooth_turn ? "VR旋回: スムーズ" : "VR旋回: スナップ";
            return smooth_turn ? "VR TURN: SMOOTH" : "VR TURN: SNAP";
        case 9:
            std::snprintf(buf, sizeof(buf), ja ? "スナップ角度: %d度" : "SNAP ANGLE: %d DEG", snap_turn_deg);
            return buf;
        case 10:
            if (ja) return left_handed ? "利き手: 左手" : "利き手: 右手";
            return left_handed ? "DOMINANT HAND: LEFT" : "DOMINANT HAND: RIGHT";
        case 11:
            if (ja) return comfort_vignette ? "VR快適ビネット: オン" : "VR快適ビネット: オフ";
            return comfort_vignette ? "VR VIGNETTE: ON" : "VR VIGNETTE: OFF";
        case 12:
            if (ja) return haptics_enabled ? "コントローラ振動: オン" : "コントローラ振動: オフ";
            return haptics_enabled ? "VR HAPTICS: ON" : "VR HAPTICS: OFF";
        case 13:
            std::snprintf(buf, sizeof(buf), ja ? "着座オフセット: %+.2f M" : "SEATED OFFSET: %+.2f M",
                          seated_height_offset_m);
            return buf;
        case 14:
            std::snprintf(buf, sizeof(buf), ja ? "マスター音量: %d%%" : "MASTER VOLUME: %d%%",
                          static_cast<int>(std::round(master_volume * 100.0f)));
            return buf;
        case 15:
            if (ja) return authentic_momentum ? "移動方式: 1995 慣性" : "移動方式: ダイレクトVR";
            return authentic_momentum ? "MOVEMENT: 1995 INERTIA" : "MOVEMENT: DIRECT VR";
        case 16:
            if (ja) return binaural_3d_audio ? "立体音響: 3Dバイノーラル+残響" : "立体音響: クラシックステレオ";
            return binaural_3d_audio ? "AUDIO: 3D BINAURAL + REVERB" : "AUDIO: CLASSIC STEREO";
        case 17: {
            static const char* kSkyEn[4] = {"AUTO CYCLE", "CYBER-MIDNIGHT", "NEON DUSK", "ELECTRIC DAWN"};
            static const char* kSkyJa[4] = {"自動サイクル", "サイバー深夜", "ネオン黄昏", "エレクトリック夜明け"};
            int sm = std::clamp(sky_time_mode, 0, 3);
            std::snprintf(buf, sizeof(buf), ja ? "空・時間帯: %s" : "SKY / TIME: %s", ja ? kSkyJa[sm] : kSkyEn[sm]);
            return buf;
        }
        case 18:
            if (ja) return damage_popups ? "3Dダメージ表示: オン" : "3Dダメージ表示: オフ";
            return damage_popups ? "3D DAMAGE POPUPS: ON" : "3D DAMAGE POPUPS: OFF";
        case 19:
            if (ja) return perf_hud ? "FPS・性能表示: オン" : "FPS・性能表示: オフ";
            return perf_hud ? "PERFORMANCE HUD: ON" : "PERFORMANCE HUD: OFF";
        case 20:
            if (ja) return god_mode ? "練習チート・無敵: オン" : "練習チート・無敵: オフ";
            return god_mode ? "CYBER-CHEAT GOD MODE: ON" : "CYBER-CHEAT GOD MODE: OFF";
        case 21:
            if (ja) return infinite_ammo ? "練習チート・弾無限: オン" : "練習チート・弾無限: オフ";
            return infinite_ammo ? "CYBER-CHEAT INF AMMO: ON" : "CYBER-CHEAT INF AMMO: OFF";
        case 22: {
            static const char* kCharEn[3] = {"CLASSIC 2D SPRITES", "2.5D DEPTH RELIEF", "3D RIGGED MODELS"};
            static const char* kCharJa[3] = {"クラシック 2D", "2.5D 深度レリーフ", "3D ポリゴンモデル"};
            int cm = std::clamp(character_mode, 0, 2);
            std::snprintf(buf, sizeof(buf), ja ? "キャラクター表示: %s" : "CHARACTERS: %s",
                          ja ? kCharJa[cm] : kCharEn[cm]);
            return buf;
        }
        default:
            return "";
    }
}

}  // namespace im
