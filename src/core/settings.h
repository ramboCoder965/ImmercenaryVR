#pragma once

#include <filesystem>
#include <string>

namespace im {

// Persistent user preferences for Desktop & 6DoF VR (saved atomically to settings.ini).
struct UserSettings {
    bool english_language = true;       // Synced with Localization (English vs Original)
    bool high_refresh_120hz = false;    // 120 Hz on Quest 3 / Steam Frame + Mailbox/Immediate on Desktop
    bool smooth_turn = false;           // false = Snap Turn, true = Smooth Turn
    int snap_turn_deg = 30;             // 15, 30, or 45 degrees
    float smooth_turn_dps = 95.0f;      // Smooth turn angular velocity (deg/sec)
    bool left_handed = false;           // Swap dominant cyber-arm emitter & off-hand diegetic wrist HUD
    bool comfort_vignette = true;       // Peripheral motion vignette during VR locomotion/turning
    bool haptics_enabled = true;        // OpenXR controller rumble pulses (weapons, hits, pickups)
    float seated_height_offset_m = 0.0f; // Vertical rig offset in meters (0.0, +0.25, +0.45, -0.20)
    float master_volume = 1.0f;         // AudioEngine master volume [0.0..1.0]
    bool authentic_momentum = false;    // 1995 sliding inertia toggle

    // Atomic load/save (tolerates missing, empty, or malformed files safely)
    bool load_from_file(const std::filesystem::path& path);
    bool save_to_file(const std::filesystem::path& path) const;

    // Cycle individual menu rows (0..kRowCount-1) for the Settings UI
    static constexpr int kRowCount = 10;
    void cycle_row(int row, int dir = 1);
    std::string format_row(int row) const;
};

}  // namespace im
