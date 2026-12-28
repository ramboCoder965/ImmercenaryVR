#pragma once

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/radar_maps.h"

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
};

struct CrowdCenter {
    int32_t x = 0, y = 0;
    int32_t target_x = 0, target_y = 0;
    int retarget_at = 0;
    int want = 8;
};

// Fixed 60 Hz deterministic overworld simulation (player, MapProbe collision, lake, DOA field, movers).
class WorldSim {
public:
    static constexpr float kTickHz = 59.94f;
    static constexpr float kTickDt = 1.0f / kTickHz;
    static constexpr float kWorldToMeters = 0.28f;  // 6.0 world eye height -> ~1.68 m

    void init(const WorldB3D& world, const MoversB3D& movers_b3d,
              const FloorAssets& floor, RadarMaps& radar, uint32_t seed = 1);

    // Step simulation by one 60 Hz tick.
    void step_tick(const PlayerInput& input, const FloorAssets& floor, RadarMaps& radar);

    // Apply room-scale HMD world-unit horizontal delta safely through MapProbe collision.
    void apply_hmd_offset(float dx_world, float dy_world, RadarMaps& radar);

    // Interpolated player pose for high-refresh rendering (alpha in [0, 1]).
    float interp_x(float alpha) const { return prev_x_ + (x_ - prev_x_) * alpha; }
    float interp_y(float alpha) const { return prev_y_ + (y_ - prev_y_) * alpha; }
    float interp_eye_z(float alpha) const { return prev_eye_z_ + (eye_z_ - prev_eye_z_) * alpha; }
    float yaw_deg() const { return yaw_deg_; }  // 0=+X (East), 90=+Y (North), CCW
    void set_yaw_deg(float deg);

    int lake_phase() const { return lake_phase_; }
    int city_power_level() const { return city_power_level_; }
    float draw_distance() const { return draw_distance_; }
    uint64_t tick_count() const { return tick_; }
    double sim_time_sec() const { return static_cast<double>(tick_) / static_cast<double>(kTickHz); }

    const std::vector<MoverState>& movers() const { return movers_; }
    const std::array<uint16_t, 256>& doa_field() const { return doa_field_; }

    // Exact 3DO octant arctangent (0x0184b4) returning -128..128 for a full turn of 256.
    static int atan2_3do(int dx, int dy);

private:
    void seed_doa_field();
    void spawn_initial_movers(const MoversB3D& movers_b3d, RadarMaps& radar);
    bool find_open_spot(int anchor_x, int anchor_y, int spread, RadarMaps& radar, int& out_x, int& out_y);
    void step_mover(MoverState& m, const FloorAssets& floor, RadarMaps& radar);
    void set_mover_heading(MoverState& m, int32_t h_f16);
    void update_mover_velocity(MoverState& m);

    int32_t min_x_ = -1948, max_x_ = 2146;
    int32_t min_y_ = -1483, max_y_ = 2611;

    // Player pose in world units (x=East, y=North, z=Up)
    float x_ = 0.0f, y_ = -200.0f;
    float prev_x_ = 0.0f, prev_y_ = -200.0f;
    float eye_z_ = 6.0f, prev_eye_z_ = 6.0f;
    float yaw_deg_ = 90.0f;  // facing North toward DOAsys Spire

    // Authentic 3DO momentum state (ControlFrame 0x05803c)
    float speed_3do_ = 0.0f;
    int hold_ticks_ = 0;
    float bob_phase_ = 0.0f;

    // Stats (NewGame: 8.0, 8.0, 12.0)
    float agility_ = 12.0f;
    float agility_max_ = 12.0f;

    // Environment
    uint64_t tick_ = 0;
    int lake_timer_ = 0;
    int lake_phase_ = 0;
    int city_power_level_ = 7;
    float draw_distance_ = 250.0f;

    Rand3DO rng_{1};
    std::array<uint16_t, 256> doa_field_{};
    std::array<CrowdCenter, 4> crowds_{};
    std::vector<MoverState> movers_;
};

}  // namespace im
