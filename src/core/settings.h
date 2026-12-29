#pragma once

#include <filesystem>
#include <string>

namespace im {

enum class VisualStyle : int {
    Enhanced = 0,     // Dynamic point lights, contact AO/shadows, cyberpunk sky, lake shimmer
    Classic1995 = 1,  // Authentic flat 1995 3DO shading & distance fog
    Retro3DO = 2,     // Classic 1995 + ordered 4x4 Bayer RGB555 15-bit dither
};

// Persistent user preferences for Desktop & 6DoF VR (saved atomically to settings.ini).
struct UserSettings {
    int language_mode = 1;               // 0 = Original, 1 = English, 2 = Japanese (日本語)
    bool english_language = true;        // Legacy mirror kept in sync with language_mode == 1
    bool high_refresh_120hz = false;     // 120 Hz on Quest 3 / Steam Frame + Mailbox/Immediate on Desktop
    bool smooth_turn = false;            // false = Snap Turn, true = Smooth Turn
    int snap_turn_deg = 30;              // 15, 30, or 45 degrees
    float smooth_turn_dps = 95.0f;       // Smooth turn angular velocity (deg/sec)
    bool left_handed = false;            // Swap dominant cyber-arm emitter & off-hand diegetic wrist HUD
    bool comfort_vignette = true;        // Peripheral motion vignette during VR locomotion/turning
    bool haptics_enabled = true;         // OpenXR controller rumble pulses (weapons, hits, pickups)
    float seated_height_offset_m = 0.0f; // Vertical rig offset in meters (0.0, +0.25, +0.45, -0.20)
    float master_volume = 1.0f;          // AudioEngine master volume [0.0..1.0]
    bool authentic_momentum = false;     // 1995 sliding inertia toggle

    // Optional Visual, Lighting, 3D Audio & Practice Enhancements (all toggleable)
    VisualStyle visual_style = VisualStyle::Enhanced;
    bool dynamic_lighting = true;        // 16-light real-time point lights + ground AO + contact shadows
    bool wrist_flashlight = true;        // Directional spotlight beam on dominant VR hand / camera
    bool ambient_particles = true;       // 3D cyber-rain/embers, water ripples, spark bursts & trails
    bool crisp_textures = false;         // false = smooth linear filtering, true = crisp nearest-neighbor
    bool procedural_world_audio = true;  // Pavement footsteps, lake splashes & subtle city ambience
    bool binaural_3d_audio = true;       // True 3D HRTF-style binaural spatial audio + arena reverb
    int sky_time_mode = 0;               // 0 = Auto Cycle, 1 = Cyber-Midnight, 2 = Neon Dusk, 3 = Electric Dawn
    bool damage_popups = true;           // Diegetic 3D floating damage numbers & Rank-Up popups
    bool perf_hud = false;               // In-game live FPS / frame-time / light-count overlay
    bool god_mode = false;               // Practice / Cyber-Cheat: invincible Defense
    bool infinite_ammo = false;          // Practice / Cyber-Cheat: infinite weapon ammo & Offense
    int character_mode = 2;              // 0 = Classic 2D Sprites, 1 = 2.5D Depth Relief, 2 = 3D Models (auto-fallback)

    // Atomic load/save (tolerates missing, empty, or malformed files safely)
    bool load_from_file(const std::filesystem::path& path);
    bool save_to_file(const std::filesystem::path& path) const;

    // Cycle individual menu rows (0..kRowCount-1) for the Settings UI
    static constexpr int kRowCount = 23;
    void cycle_row(int row, int dir = 1);
    std::string format_row(int row) const;
};

}  // namespace im
