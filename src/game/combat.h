#pragma once

#include "assets/radar_maps.h"
#include "game/save_state.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace im {

struct MoverState;
class WorldSim;

enum ProjectileState : uint8_t {
    PROJ_FREE = 0,
    PROJ_LAUNCH = 1,
    PROJ_FLIGHT = 2,
    PROJ_DETONATE = 3,
    PROJ_EXPLOSION = 4,
};

struct Projectile {
    ProjectileState state = PROJ_FREE;
    int weapon_id = WPN_STANDARD;
    bool from_player = false;
    int owner_mover_idx = -1;  // -1 if player
    bool homing_to_player = false;

    float x = 0.0f, y = 0.0f, z = 5.0f;
    float prev_x = 0.0f, prev_y = 0.0f, prev_z = 5.0f;
    float origin_x = 0.0f, origin_y = 0.0f, origin_z = 5.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;

    int32_t damage_f16 = 0x18000;
    uint64_t spawn_tick = 0;
    uint64_t expire_tick = 0;
    float blast_radius = 4.0f;
};

struct HudBanner {
    std::string text;
    bool is_warning = false;
    uint64_t expire_tick = 0;
};

// Queued OpenXR controller haptic feedback pulse (consumed by XrContext each frame).
struct HapticPulse {
    bool dominant_hand = true;
    bool off_hand = false;
    float amplitude = 0.5f;      // [0.0..1.0]
    float duration_sec = 0.06f;  // seconds
    float frequency_hz = 0.0f;   // 0 = XR_FREQUENCY_UNSPECIFIED
};

// Diegetic 3D floating damage number / Rank-Up popup in Immercenary world coordinates.
struct DamagePopup {
    bool active = false;
    float wx = 0.0f, wy = 0.0f, wz = 8.0f;
    int amount = 0;
    bool is_crit = false;
    bool is_rank_up = false;
    uint64_t spawn_tick = 0;
    uint64_t expire_tick = 0;
};

// Native C++20 port of `p`'s overworld combat, 64-slot projectile pool (0x08a1ec),
// all 12 ammo algorithms (FireShot 0x0295fc, fn_029574, fn_044e98, fn_045e90, fn_046114),
// ResolveHit (0x00bff0), CrashMover (0x00b4d8), Huffman (0x00cb58), PickUpWeapon (0x043d0c),
// and MoverShoot/CrowdAim (0x006128, 0x006ac8).
class CombatSystem {
public:
    static constexpr size_t kMaxProjectiles = 64;
    static constexpr size_t kMaxDamagePopups = 24;
    static constexpr int kDefaultFireCooldownTicks = 10;
    static constexpr uint64_t kChaffDurationTicks = 600;   // 0x960 audio ticks @ 240Hz = 10 sec
    static constexpr uint64_t kStunDurationTicks = 600;    // 10 sec
    static constexpr uint64_t kIceDurationTicks = 600;     // 10 sec
    static constexpr uint64_t kOfaScrambleTicks = 120;     // 2 sec

    void reset();

    // Fire a player weapon (IDs 0..13) from a 3D origin & direction in world units.
    bool fire_player_weapon(WorldSim& sim, int weapon_id,
                            float origin_x, float origin_y, float origin_z,
                            float dir_x, float dir_y, float dir_z,
                            int game_mode = 0);

    // Spawn an enemy mover's standard shot (SpawnShot 0x0447fc).
    bool spawn_enemy_shot(WorldSim& sim, int mover_idx, float target_x, float target_y, float target_z);

    // Step all projectiles, collisions, AoE blasts, Huffman pickups, weapon pickups, and enemy shooting.
    void step_tick(WorldSim& sim, const RadarMaps& radar, int game_mode = 0);

    // Push a HUD status/warning banner (filtered by SaveState::message_verbosity()).
    void post_banner(const SaveState& save, const std::string& text, bool is_warning, uint64_t now_tick,
                     uint64_t duration_ticks = 180);

    const std::array<Projectile, kMaxProjectiles>& projectiles() const { return projectiles_; }
    const std::array<DamagePopup, kMaxDamagePopups>& damage_popups() const { return damage_popups_; }
    const HudBanner* active_banner(uint64_t now_tick) const;

    bool is_chaff_active(uint64_t now_tick) const { return now_tick < chaff_until_tick_; }
    float nuke_flash_alpha() const { return static_cast<float>(nuke_flash_ticks_) / 24.0f; }
    float damage_flash_alpha() const { return static_cast<float>(damage_flash_ticks_) / 18.0f; }
    float hit_marker_alpha() const { return static_cast<float>(hit_marker_ticks_) / 10.0f; }
    float screen_shake_01() const { return static_cast<float>(screen_shake_ticks_) / 16.0f; }
    float damage_dir_alpha() const { return static_cast<float>(damage_dir_ticks_) / 36.0f; }
    float damage_src_x() const { return damage_src_x_; }
    float damage_src_y() const { return damage_src_y_; }
    int fire_cooldown() const { return fire_cooldown_ticks_; }

    void push_damage_popup(float wx, float wy, float wz, int amount, bool is_crit, bool is_rank_up, uint64_t now_tick);

    void push_haptic(bool dominant, bool off_hand, float amplitude, float duration_sec, float freq_hz = 0.0f);
    std::vector<HapticPulse> consume_haptics();

    // Helpers for splash & damage semantics
    static bool is_splash_weapon(int weapon_id) {
        return weapon_id == WPN_HEX || weapon_id == WPN_NUKE || weapon_id == WPN_ICE;
    }

private:
    Projectile* alloc_projectile();
    void detonate_aoe(WorldSim& sim, const RadarMaps& radar, Projectile& p, int game_mode);
    void resolve_mover_hit(WorldSim& sim, const RadarMaps& radar, int mover_idx, Projectile& p, int game_mode);
    void resolve_player_hit(WorldSim& sim, const Projectile& p, int game_mode, bool is_splash = false);
    void crash_mover(WorldSim& sim, const RadarMaps& radar, int mover_idx, bool killed_by_player);
    void scramble_mover(WorldSim& sim, int mover_idx, int weapon_id);
    void apply_pushya_wave(WorldSim& sim, const RadarMaps& radar, const Projectile& p);
    void apply_switchya_swap(WorldSim& sim, int mover_idx);
    void check_huffman_pickups(WorldSim& sim);
    void check_weapon_pickups(WorldSim& sim);
    void step_enemy_shooting(WorldSim& sim, const RadarMaps& radar);

    std::array<Projectile, kMaxProjectiles> projectiles_{};
    std::array<DamagePopup, kMaxDamagePopups> damage_popups_{};
    size_t popup_write_idx_ = 0;
    HudBanner banner_{};
    uint64_t chaff_until_tick_ = 0;
    int fire_cooldown_ticks_ = 0;
    int nuke_flash_ticks_ = 0;
    int damage_flash_ticks_ = 0;
    int hit_marker_ticks_ = 0;
    int screen_shake_ticks_ = 0;
    int damage_dir_ticks_ = 0;
    float damage_src_x_ = 0.0f;
    float damage_src_y_ = 0.0f;
    std::vector<HapticPulse> pending_haptics_;
};

}  // namespace im
