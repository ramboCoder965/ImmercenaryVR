#pragma once

#include "assets/b3d_loader.h"
#include "core/settings.h"
#include "game/save_state.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

namespace im {

enum class ShellMode : int {
    TitleMenu = 0,       // TitleScreen.3cel + Main Menu (New Jump, Resume, Save, Load, Practice)
    SaveLoadMenu = 1,    // 8-slot NVRAM/disk save browser ("Mission %d (%d)")
    FilmTheater = 2,     // Playing Cinepak film (Opening, Interlude, DeathScene, GameWin, Boss film)
    Overworld = 3,       // Live 3D overworld (`p`)
    DoasysSpire = 4,     // Inside DOAsys Spire (healing + talking-head conversation)
    StatsScreen = 5,     // Post-jump Stats Page 1 & Page 2 (`StatsPage1.cel`, `StatsPage2.cel`)
    BossEncounter = 6,   // Active Lieutenant Boss Encounter (`RunEncounter` 0x03c9ac)
    FinalEncounter = 7,  // Final Encounter vs Perfect One (`p1e`)
    SettingsMenu = 8,    // Persistent VR Comfort, Visuals, Lighting, Audio, Language & 120 FPS Settings
    BossRushMenu = 9,    // Optional Boss Rush / Arena Practice selector (all 9 Lieutenants + 3 P1E forms)
};

inline bool is_3d_gameplay_mode(ShellMode m) {
    return m == ShellMode::Overworld || m == ShellMode::BossEncounter || m == ShellMode::FinalEncounter;
}

struct SaveSlotSummary {
    bool occupied = false;
    int slot = 0;        // 1..8
    uint8_t rank = 255;
    std::string label;   // "Mission 1 (255)" or "empty"
    std::filesystem::path path;
};

// Native C++20 port of `launchme` (the shell message loop & jump bookkeeping) and
// `CinepakSubroutine`'s front-end state machine: 40-entry film table, 18-arm interlude
// chooser (0x12a0), Effectiveness formula (0x1c20), and 8-slot save/load manager.
class GameShell {
public:
    static constexpr int kFilmCount = 40;
    static constexpr int kSaveSlotCount = 8;

    // 40-entry film table from CinepakSubroutine (0x14b30)
    static const char* film_filename(int film_index);
    static std::string film_vfs_path(int film_index);
    static bool film_exists_on_retail_disc(int film_index);

    // Exact Effectiveness formula from 0x001c20 / 0x001560:
    //   clamp(0, 100, 100 * (DamageGiven - DamageTaken) / (4 * OffenseUsed))
    static int compute_effectiveness(const JumpStats& st);

    // Count dead lieutenants (clear bits 3..11 of SaveState::flags) — 0x00126c
    static int count_dead_lieutenants(uint32_t flags);

    // Exact 18-arm + random-pool Interlude Chooser (0x0012a0).
    // Updates `save.interludes[chosen]++` and returns the chosen film index (2..37, never 16..24).
    static int choose_next_interlude(SaveState& save, Rand3DO& rng);

    // 8-slot save/load directory management (mirrors /NVRAM "Immerce  %d (%d)")
    void set_save_dir(const std::filesystem::path& dir) {
        save_dir_ = dir;
        refresh_save_slots();
        load_settings();
    }
    const std::filesystem::path& save_dir() const { return save_dir_; }
    void refresh_save_slots();
    const std::array<SaveSlotSummary, kSaveSlotCount>& save_slots() const { return slots_; }
    bool any_save_exists() const;

    // Persistent settings.ini stored alongside saves
    std::filesystem::path settings_path() const { return save_dir_ / "settings.ini"; }
    bool load_settings() { return settings_.load_from_file(settings_path()); }
    bool save_settings() const { return settings_.save_to_file(settings_path()); }
    const UserSettings& settings() const { return settings_; }
    UserSettings& settings() { return settings_; }

    bool save_to_slot(int slot_1_to_8, const SaveState& save);
    bool load_from_slot(int slot_1_to_8, SaveState& out_save);

    // Shell verb 0x11: prepare start of jump (snapshot earned DOA into jump_base, clear stats_jump)
    static void begin_jump(SaveState& save);

    // Shell verb 0x10: end of jump (fold stats, apply crash penalty if D<=0)
    static void end_jump(SaveState& save, uint32_t crash_mask, Rand3DO& rng);

    // State machine
    ShellMode mode() const { return mode_; }
    void set_mode(ShellMode m) { mode_ = m; }

    bool in_active_game() const { return in_game_; }
    void set_in_active_game(bool v) { in_game_ = v; }

    bool practice_unlocked() const { return practice_unlocked_; }
    void set_practice_unlocked(bool v) { practice_unlocked_ = v; }

    int menu_cursor() const { return menu_cursor_; }
    void set_menu_cursor(int c) { menu_cursor_ = c; }
    bool save_browser_is_saving() const { return save_browser_saving_; }
    void set_save_browser_is_saving(bool s) { save_browser_saving_ = s; }
    int stats_page() const { return stats_page_; }
    void set_stats_page(int p) { stats_page_ = p & 1; }

    // Optional 120 FPS high-refresh mode (Quest 3 / Steam Frame 120 Hz + Desktop Mailbox/Immediate)
    bool high_refresh_120hz() const { return settings_.high_refresh_120hz; }
    void set_high_refresh_120hz(bool v) { settings_.high_refresh_120hz = v; }
    void toggle_high_refresh_120hz() {
        settings_.high_refresh_120hz = !settings_.high_refresh_120hz;
        save_settings();
    }

private:
    ShellMode mode_ = ShellMode::TitleMenu;
    bool in_game_ = false;
    bool practice_unlocked_ = true;  // Accessible from menu (and toggleable via classic cheat)
    int menu_cursor_ = 0;
    bool save_browser_saving_ = false;
    int stats_page_ = 0;

    UserSettings settings_{};
    std::filesystem::path save_dir_ = "build/saves";
    std::array<SaveSlotSummary, kSaveSlotCount> slots_{};
};

}  // namespace im
