#pragma once

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/radar_maps.h"
#include "audio/audio_engine.h"
#include "game/combat.h"
#include "game/save_state.h"

#include <array>
#include <cstdint>
#include <vector>

namespace im {

struct PlayerInput {
    float move_forward = 0.0f;  // [-1, 1] along look/heading forward
    float move_right = 0.0f;    // [-1, 1] strafe right
    float turn_yaw = 0.0f;      // continuous yaw rate (deg/sec)
    float snap_yaw_deg = 0.0f;  // instant snap turn delta (degrees, consumed once)
    bool sprint = false;
    bool authentic_momentum = false;

    // Phase 2 combat & HUD controls
    bool fire = false;
    bool fire_pressed = false;
    bool cycle_weapon_next = false;
    bool cycle_weapon_prev = false;
    int select_slot = -1;       // 0, 1, 2 to switch active HUD slot, or -1
    int equip_weapon_id = -1;   // Direct weapon equip from 3D VR Radial Weapon Wheel, or -1
    bool toggle_map = false;
    bool toggle_pause = false;

    // Pause menu navigation (when paused)
    bool menu_up = false;
    bool menu_down = false;
    bool menu_select = false;

    // Optional 6DoF VR hand aim ray in Immercenary world coordinates (x=East, y=North, z=Up)
    bool use_aim_ray = false;
    float aim_origin_wx = 0.0f;
    float aim_origin_wy = 0.0f;
    float aim_origin_wz = 5.0f;
    float aim_dir_wx = 0.0f;
    float aim_dir_wy = 1.0f;
    float aim_dir_wz = 0.0f;

    // Optional 6DoF VR physical roomscale lean / ducking dodge offsets
    float hmd_lean_wx = 0.0f;
    float hmd_lean_wy = 0.0f;
    bool hmd_ducking = false;
};

struct MoverState {
    int32_t x = 0, y = 0;            // 16.16 fixed point
    int32_t prev_x = 0, prev_y = 0;  // previous tick for smooth 72-120 Hz interpolation
    int32_t heading = 0;             // 16.16 (0..256 << 16)
    int32_t want_heading = 0;
    int32_t vx = 0, vy = 0;
    int32_t acc = 0;
    int32_t step = 0x10000;
    int32_t rate = 0x3000;
    int gait = 2;                    // 0=stand, 1=half, 2=normal, 3=fast
    int phase = 0;                   // 0..7 walk cycle
    bool in_lake = false;
    int cid = 0;                     // 0=Goner .. 18=PerfectRobot
    int crowd = 0;                   // 0..3 or -1 for loner
    int dest_x = 0, dest_y = 0;
    int decide_at = 0;
    int aim_at = 0;
    int32_t d = 0x20000, o = 0x20000, a = 0x20000;
    int32_t dmax = 0x20000, omax = 0x20000, amax = 0x20000;
    float width = 6.0f;
    float height = 14.0f;
    float ground_offset = 0.0f;

    // Phase 2 combat state
    int rank = 255;
    bool crashed = false;
    bool huffman_available = false;
    uint64_t huffman_expire_tick = 0;
    bool stunned = false;            // STUNYA (0x40)
    bool frozen = false;             // ICE / OFA (0x04000000)
    uint64_t status_until_tick = 0;
    bool alarmed = false;            // hostile to player
    uint64_t next_shoot_tick = 0;
    int goner_doa_kind = 1;          // 1=A, 2=O, 3=D bonus on Goner Huffman

    // Phase 4/5 Boss, Final Encounter & Expressive Animation state
    bool invulnerable = false;       // Tesla/Balkan shield, PerfectFemale melt puddle
    bool cloaked = false;            // Chameleon stealth cloak
    int boss_phase = 0;              // Multi-phase encounter state (bits 24-25 in p1e)
    uint64_t boss_ability_tick = 0;  // Next special-attack/gimmick tick
    uint64_t hit_anim_until_tick = 0;
    uint64_t strike_anim_until_tick = 0;
    bool special_anim_active = false;  // Crab/melt/flip/defend/stealth active
};

struct CrowdCenter {
    int32_t x = 0, y = 0;
    int32_t target_x = 0, target_y = 0;
    int retarget_at = 0;
    int want = 8;
    bool alarmed = false;
    uint64_t alarm_until_tick = 0;
};

// Fixed 60 Hz deterministic overworld simulation (player, MapProbe collision, lake, DOA field, movers, combat).
class WorldSim {
public:
    static constexpr float kTickHz = 59.94f;
    static constexpr float kTickDt = 1.0f / kTickHz;
    static constexpr float kWorldToMeters = 0.28f;  // 6.0 world eye height -> ~1.68 m

    void init(const WorldB3D& world, const MoversB3D& movers_b3d,
              const FloorAssets& floor, RadarMaps& radar, uint32_t seed = 1, int game_mode = 0);

    // Step simulation by one 60 Hz tick.
    void step_tick(const PlayerInput& input, const FloorAssets& floor, RadarMaps& radar);

    // Apply room-scale HMD world-unit horizontal delta safely through MapProbe collision.
    void apply_hmd_offset(float dx_world, float dy_world, RadarMaps& radar);

    // Interpolated player pose for high-refresh rendering (alpha in [0, 1]).
    float interp_x(float alpha) const { return prev_x_ + (x_ - prev_x_) * alpha; }
    float interp_y(float alpha) const { return prev_y_ + (y_ - prev_y_) * alpha; }
    float interp_eye_z(float alpha) const { return prev_eye_z_ + (eye_z_ - prev_eye_z_) * alpha; }
    float player_x() const { return x_; }
    float player_y() const { return y_; }
    float player_eye_z() const { return eye_z_; }
    float yaw_deg() const { return yaw_deg_; }  // 0=+X (East), 90=+Y (North), CCW
    void set_yaw_deg(float deg);
    void teleport_player(float wx, float wy, float yaw_deg);
    void apply_player_impulse(float dx, float dy, const RadarMaps& radar);

    int lake_phase() const { return lake_phase_; }
    int city_power_level() const { return city_power_level_; }
    float draw_distance() const { return draw_distance_; }
    uint64_t tick_count() const { return tick_; }
    double sim_time_sec() const { return static_cast<double>(tick_) / static_cast<double>(kTickHz); }

    // Phase 2 SaveState, Combat, Weapon & HUD state
    const SaveState& save() const { return save_; }
    SaveState& save() { return save_; }
    const CombatSystem& combat() const { return combat_; }
    CombatSystem& combat() { return combat_; }
    int active_weapon_slot() const { return active_slot_; }
    int active_weapon_id() const { return save_.slot_weapon(active_slot_); }
    void set_active_weapon_slot(int slot);
    void cycle_active_weapon(int dir);

    bool map_large_mode() const { return map_large_mode_; }
    void toggle_map_mode() { map_large_mode_ = !map_large_mode_; }
    bool is_paused() const { return paused_; }
    void set_paused(bool p) { paused_ = p; }
    int pause_cursor() const { return pause_cursor_; }
    bool is_game_over() const { return game_over_; }
    bool return_to_lab_requested() const { return return_to_lab_; }
    void clear_transition_flags() { game_over_ = false; return_to_lab_ = false; }

    // Phase 4 Encounter / Final Encounter flags (mirrors render-flag bit 0x20000000 in `p`)
    bool in_encounter() const { return in_encounter_; }
    void set_in_encounter(bool v) { in_encounter_ = v; }
    bool is_final_encounter() const { return is_final_encounter_; }
    void set_final_encounter(bool v) { is_final_encounter_ = v; }
    void set_world_bounds(int32_t min_x, int32_t max_x, int32_t min_y, int32_t max_y);
    int spawn_boss_mover(int cid, int rank, float wx, float wy, float ground_offset = 0.0f);
    void restore_overworld_movers(const MoversB3D& movers_b3d, RadarMaps& radar);

    void set_audio(AudioEngine* audio) { audio_ = audio; }
    AudioEngine* audio() const { return audio_; }

    const std::vector<MoverState>& movers() const { return movers_; }
    std::vector<MoverState>& movers() { return movers_; }
    std::array<CrowdCenter, 4>& crowds() { return crowds_; }
    const std::array<CrowdCenter, 4>& crowds() const { return crowds_; }
    const std::array<uint16_t, 256>& doa_field() const { return doa_field_; }
    Rand3DO& rng() { return rng_; }
    const MoversB3D* movers_b3d() const { return movers_b3d_; }

    // Practice / Cyber-Cheat modifiers & 6DoF Roomscale Dodge state
    void set_practice_modifiers(bool god_mode, bool infinite_ammo) {
        god_mode_ = god_mode;
        infinite_ammo_ = infinite_ammo;
    }
    bool god_mode() const { return god_mode_; }
    bool infinite_ammo() const { return infinite_ammo_; }
    float hmd_lean_wx() const { return hmd_lean_wx_; }
    float hmd_lean_wy() const { return hmd_lean_wy_; }
    bool is_ducking() const { return hmd_ducking_; }

    // Spawn a replacement mover after one crashes (CrashMover 0x00b4d8)
    void spawn_replacement_mover(int cid, const RadarMaps& radar);

    // Exact 3DO octant arctangent (0x0184b4) returning -128..128 for a full turn of 256.
    static int atan2_3do(int dx, int dy);

private:
    void seed_doa_field();
    void spawn_initial_movers(const MoversB3D& movers_b3d, RadarMaps& radar);
    bool find_open_spot(int anchor_x, int anchor_y, int spread, const RadarMaps& radar, int& out_x, int& out_y);
    void step_mover(MoverState& m, const FloorAssets& floor, const RadarMaps& radar);
    void set_mover_heading(MoverState& m, int32_t h_f16);
    void update_mover_velocity(MoverState& m);
    void handle_pause_input(const PlayerInput& input);

    int32_t min_x_ = -1948, max_x_ = 2146;
    int32_t min_y_ = -1483, max_y_ = 2611;
    int game_mode_ = 0;

    // Player pose in world units (x=East, y=North, z=Up)
    float x_ = 0.0f, y_ = -200.0f;
    float prev_x_ = 0.0f, prev_y_ = -200.0f;
    float eye_z_ = 6.0f, prev_eye_z_ = 6.0f;
    float yaw_deg_ = 90.0f;  // facing North toward DOAsys Spire

    // Authentic 3DO momentum state (ControlFrame 0x05803c)
    float speed_3do_ = 0.0f;
    int hold_ticks_ = 0;
    float bob_phase_ = 0.0f;

    // Environment
    uint64_t tick_ = 0;
    int lake_timer_ = 0;
    int lake_phase_ = 0;
    int city_power_level_ = 7;
    float draw_distance_ = 250.0f;

    // Phase 2 live game state
    SaveState save_{};
    CombatSystem combat_{};
    int active_slot_ = 2;       // HUD slot 3 (default Laser = 13)
    bool map_large_mode_ = false;
    bool paused_ = false;
    int pause_cursor_ = 0;      // 0..3 matching DrawPauseRow (0x024adc)
    bool game_over_ = false;
    bool return_to_lab_ = false;
    bool in_encounter_ = false;
    bool is_final_encounter_ = false;
    bool god_mode_ = false;
    bool infinite_ammo_ = false;
    float hmd_lean_wx_ = 0.0f;
    float hmd_lean_wy_ = 0.0f;
    bool hmd_ducking_ = false;
    int shape_cache_[2] = {0, 1};

    Rand3DO rng_{1};
    const MoversB3D* movers_b3d_ = nullptr;
    AudioEngine* audio_ = nullptr;
    std::array<uint16_t, 256> doa_field_{};
    std::array<CrowdCenter, 4> crowds_{};
    std::vector<MoverState> movers_;
};

}  // namespace im
