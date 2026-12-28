#include "game/world_sim.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>

namespace im {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int32_t kTurnDead = 0x8000;
constexpr int32_t kTurnSnap = 0x58000;
constexpr uint8_t kLakeTile = 9;

// 0x058274: 6-entry stride surge table
constexpr float kStrideTable[6] = {
    0.0703125f, 0.125f, 0.1875f, 0.25f, 0.15625f, 0.09375f,
};

inline int32_t mulsf16(int32_t a, int32_t b) {
    return static_cast<int32_t>((static_cast<int64_t>(a) * static_cast<int64_t>(b)) >> 16);
}

inline int32_t trig_sin_f16(int32_t angle_f16) {
    double rad = static_cast<double>(angle_f16 & 0xffffff) * (2.0 * kPi / 16777216.0);
    return static_cast<int32_t>(std::llround(std::sin(rad) * 65536.0));
}

inline int32_t trig_cos_f16(int32_t angle_f16) {
    double rad = static_cast<double>(angle_f16 & 0xffffff) * (2.0 * kPi / 16777216.0);
    return static_cast<int32_t>(std::llround(std::cos(rad) * 65536.0));
}

inline int32_t oct_dist(int32_t ax, int32_t ay, int32_t bx, int32_t by) {
    int32_t dx = std::abs(ax - bx);
    int32_t dy = std::abs(ay - by);
    return dx <= dy ? dy + (dx >> 1) : dx + (dy >> 1);
}

}  // namespace

int WorldSim::atan2_3do(int dx, int dy) {
    int a = dx < 0 ? -dx : dx;
    int b = dy < 0 ? -dy : dy;
    if (!a && !b) return 0;
    if (a < b) {
        int q = (a << 5) / b;
        if (dx >= 0) return dy >= 0 ? 64 - q : q - 64;
        return dy >= 0 ? 64 + q : -64 - q;
    }
    int q = (b << 5) / a;
    if (dx >= 0) return dy >= 0 ? q : -q;
    return dy >= 0 ? 128 - q : q - 128;
}

void WorldSim::set_yaw_deg(float deg) {
    yaw_deg_ = std::fmod(deg, 360.0f);
    if (yaw_deg_ < 0.0f) yaw_deg_ += 360.0f;
}

void WorldSim::seed_doa_field() {
    // 0x01a1cc mode 0: diagonal kind shear (0, 1, 2 with extra step per row) + charge 10..500
    int kind = 0;
    int charge = 10;
    for (int row = 0; row < 16; ++row) {
        for (int col = 0; col < 16; ++col) {
            uint16_t word = static_cast<uint16_t>(0x8000u | ((kind & 3) << 13) | (charge & 0x1ff));
            doa_field_[static_cast<size_t>(row * 16 + col)] = word;
            kind = (kind + 1) % 3;
            charge += 10;
            if (charge > 500) charge = 10;
        }
        kind = (kind + 1) % 3;
    }
}

bool WorldSim::find_open_spot(int anchor_x, int anchor_y, int spread, RadarMaps& radar, int& out_x, int& out_y) {
    int s = spread;
    for (int widen = 0; widen < 4; ++widen) {
        for (int tries = 0; tries < 32; ++tries) {
            int ox = static_cast<int>(rng_.below(static_cast<uint32_t>(s * 2 + 1))) - s;
            int oy = static_cast<int>(rng_.below(static_cast<uint32_t>(s * 2 + 1))) - s;
            int cx = std::clamp(anchor_x + ox, min_x_, max_x_);
            int cy = std::clamp(anchor_y + oy, min_y_, max_y_);
            if (radar.probe_at(cx, cy) == PR_OPEN) {
                out_x = cx;
                out_y = cy;
                return true;
            }
        }
        s += 64;
    }
    return false;
}

void WorldSim::update_mover_velocity(MoverState& m) {
    m.vx = mulsf16(m.step, trig_cos_f16(m.heading));
    m.vy = mulsf16(m.step, trig_sin_f16(m.heading));
}

void WorldSim::set_mover_heading(MoverState& m, int32_t h_f16) {
    m.want_heading = m.heading = h_f16 & 0xffffff;
    update_mover_velocity(m);
}

void WorldSim::spawn_initial_movers(const MoversB3D& movers_b3d, RadarMaps& radar) {
    movers_.clear();
    radar.look_from(static_cast<int32_t>(std::floor(x_)), static_cast<int32_t>(std::floor(y_)));

    // 4 quadrant crowd centers (NewCrowds 0x0083d0)
    int mid_x = (min_x_ + max_x_) / 2;
    int mid_y = (min_y_ + max_y_) / 2;
    const int qx[4] = {(min_x_ + mid_x) / 2, (mid_x + max_x_) / 2, (min_x_ + mid_x) / 2, (mid_x + max_x_) / 2};
    const int qy[4] = {(min_y_ + mid_y) / 2, (min_y_ + mid_y) / 2, (mid_y + max_y_) / 2, (mid_y + max_y_) / 2};

    auto make_mover = [&](int cid, int crowd_idx, int wx, int wy) {
        MoverState m{};
        m.x = m.prev_x = wx << 16;
        m.y = m.prev_y = wy << 16;
        m.cid = cid;
        m.crowd = crowd_idx;
        m.gait = 2;
        m.rate = 0x3000;  // 0.1875 world units / tick (NewCrowds)
        m.decide_at = static_cast<int>(rng_.below(60));
        m.aim_at = static_cast<int>(rng_.below(30));

        if (cid >= 0 && static_cast<size_t>(cid) < movers_b3d.classes.size()) {
            const auto& cls = movers_b3d.classes[static_cast<size_t>(cid)];
            size_t slot = (cls.anims.size() > 1) ? 1 : 0;
            if (slot < cls.anims.size()) {
                const auto& an = cls.anims[slot];
                m.width = static_cast<float>(an.width_f16) / 65536.0f;
                m.height = static_cast<float>(an.height_f16) / 65536.0f;
                m.ground_offset = static_cast<float>(an.ground_f16) / 65536.0f;
                m.step = an.rate_f16 > 0 ? an.rate_f16 : 0x10000;
            }
        }
        if (m.width <= 0.1f) m.width = 6.0f;
        if (m.height <= 0.1f) m.height = 14.0f;

        set_mover_heading(m, static_cast<int32_t>(rng_.bits(8) << 16));
        m.dest_x = wx;
        m.dest_y = wy;
        movers_.push_back(m);
    };

    for (int i = 0; i < 4; ++i) {
        crowds_[i].x = qx[i] + static_cast<int>(rng_.below(512)) - 256;
        crowds_[i].y = qy[i] + static_cast<int>(rng_.below(512)) - 256;
        crowds_[i].target_x = crowds_[i].x;
        crowds_[i].target_y = crowds_[i].y;
        crowds_[i].retarget_at = 0x4b0;
        crowds_[i].want = 6 + static_cast<int>(rng_.below(5));

        for (int k = 0; k < crowds_[i].want; ++k) {
            int sx = 0, sy = 0;
            if (find_open_spot(crowds_[i].x, crowds_[i].y, 128, radar, sx, sy)) {
                make_mover(0, i, sx, sy);
            }
        }
    }

    // PopulateWorld near player (10..13 rithms within 128 units + a few tier leaders Picasso/Tork)
    int near_count = 10 + static_cast<int>(rng_.bits(2));
    for (int k = 0; k < near_count; ++k) {
        int sx = 0, sy = 0;
        if (find_open_spot(static_cast<int>(x_), static_cast<int>(y_), 128, radar, sx, sy)) {
            int cid = (k < 2) ? 1 : ((k == 2) ? 2 : 0);  // Picasso, Tork, Goners
            make_mover(cid, -1, sx, sy);
        }
    }

    IM_LOGI("WorldSim: spawned %zu living overworld rithms (4 crowds + player neighborhood)", movers_.size());
}

void WorldSim::init(const WorldB3D& world, const MoversB3D& movers_b3d,
                    const FloorAssets& floor, RadarMaps& radar, uint32_t seed) {
    min_x_ = world.min_x;
    max_x_ = world.max_x;
    min_y_ = world.min_y;
    max_y_ = world.max_y;

    // Starting point from PerfectLocation.Init: south of the DOAsys spire, looking North
    x_ = prev_x_ = 0.0f;
    y_ = prev_y_ = -200.0f;
    yaw_deg_ = 90.0f;
    bool in_lake = (floor.tile_at_world(x_, y_) == kLakeTile);
    eye_z_ = prev_eye_z_ = in_lake ? 2.0f : 6.0f;

    speed_3do_ = 0.0f;
    hold_ticks_ = 0;
    bob_phase_ = 0.0f;
    agility_ = agility_max_ = 12.0f;
    tick_ = 0;
    lake_timer_ = 0;
    lake_phase_ = 0;
    city_power_level_ = 7;
    draw_distance_ = 250.0f;

    rng_.srand(seed);
    seed_doa_field();
    spawn_initial_movers(movers_b3d, radar);
}

void WorldSim::apply_hmd_offset(float dx_world, float dy_world, RadarMaps& radar) {
    if (std::abs(dx_world) < 1e-5f && std::abs(dy_world) < 1e-5f) return;
    radar.look_from(static_cast<int32_t>(std::floor(x_)), static_cast<int32_t>(std::floor(y_)));
    int32_t nx = static_cast<int32_t>(std::floor(x_ + dx_world));
    int32_t cy = static_cast<int32_t>(std::floor(y_));
    if ((radar.probe_at(nx, cy) & 1) && radar.inside_world(nx, cy)) {
        x_ += dx_world;
    }
    int32_t cx = static_cast<int32_t>(std::floor(x_));
    int32_t ny = static_cast<int32_t>(std::floor(y_ + dy_world));
    if ((radar.probe_at(cx, ny) & 1) && radar.inside_world(cx, ny)) {
        y_ += dy_world;
    }
}

void WorldSim::step_mover(MoverState& m, const FloorAssets& floor, RadarMaps& radar) {
    m.prev_x = m.x;
    m.prev_y = m.y;

    int32_t wx = m.x >> 16;
    int32_t wy = m.y >> 16;
    m.in_lake = (floor.tile_at_world(static_cast<float>(wx), static_cast<float>(wy)) == kLakeTile);

    // Periodic decision / destination refresh (every ~60 ticks or on arrival)
    int dist_dest = oct_dist(wx, wy, m.dest_x, m.dest_y);
    if (static_cast<int>(tick_) >= m.decide_at || dist_dest < 16) {
        m.decide_at = static_cast<int>(tick_) + 60 + static_cast<int>(rng_.below(60));
        int anchor_x = (m.crowd >= 0 && m.crowd < 4) ? crowds_[m.crowd].x : wx;
        int anchor_y = (m.crowd >= 0 && m.crowd < 4) ? crowds_[m.crowd].y : wy;
        int nx = wx, ny = wy;
        if (find_open_spot(anchor_x, anchor_y, 160, radar, nx, ny)) {
            m.dest_x = nx;
            m.dest_y = ny;
        }
        // Choose gait: mostly walking (2), occasionally pausing (0) or jogging (3)
        uint32_t r = rng_.below(10);
        m.gait = (r == 0) ? 0 : ((r >= 8) ? 3 : 2);
    }

    // Periodic aim toward destination
    if (static_cast<int>(tick_) >= m.aim_at) {
        m.aim_at = static_cast<int>(tick_) + (m.gait ? 30 : 60);
        int ang = atan2_3do(m.dest_x - wx, m.dest_y - wy) & 0xff;
        m.want_heading = ang << 16;
    }

    // TurnMover (0x00a4a4)
    int32_t diff = static_cast<int32_t>(static_cast<uint32_t>(m.heading) - static_cast<uint32_t>(m.want_heading));
    // Wrap signed shortest arc in 24-bit angle space
    if (diff > 0x800000) diff -= 0x1000000;
    if (diff < -0x800000) diff += 0x1000000;
    int32_t ad = std::abs(diff);
    if (ad >= kTurnDead) {
        if (ad < kTurnSnap) {
            m.heading = m.want_heading & 0xffffff;
        } else {
            int32_t turn_rate = 0x10000 + (m.a >> 5);
            m.heading = (m.heading + (diff >= 0 ? -turn_rate : turn_rate)) & 0xffffff;
        }
        update_mover_velocity(m);
    }

    // Gait accumulator -> MoverStep (0x007658)
    int32_t gait_add = 0;
    switch (m.gait) {
        case 0: gait_add = 0; break;
        case 1: gait_add = m.rate >> 1; break;
        case 2: gait_add = m.rate; break;
        default: gait_add = m.rate + (m.rate >> 1); break;
    }
    m.acc += gait_add;

    if (m.step <= m.acc) {
        int32_t dx = m.in_lake ? (m.vx >> 2) : m.vx;
        int32_t dy = m.in_lake ? (m.vy >> 2) : m.vy;
        bool okx = true, oky = true;
        while (m.step <= m.acc) {
            m.acc -= m.step;
            m.phase = (m.phase + 1) & 7;
            if (okx) {
                int32_t nx = (m.x + dx) >> 16;
                int32_t ny = m.y >> 16;
                if ((radar.probe_at(nx, ny) & 1) && radar.inside_world(nx, ny)) m.x += dx;
                else okx = false;
            }
            if (oky) {
                int32_t nx = m.x >> 16;
                int32_t ny = (m.y + dy) >> 16;
                if ((radar.probe_at(nx, ny) & 1) && radar.inside_world(nx, ny)) m.y += dy;
                else oky = false;
            }
        }
        if (!okx || !oky) {
            int quad = (m.vx < 0 ? 1 : 0) + (m.vy < 0 ? 2 : 0);
            int32_t h = m.heading;
            if (okx) {
                h = (quad == 0 || quad == 3) ? h - 0x80000 : h + 0x80000;
            } else if (oky) {
                h = (quad == 1 || quad == 2) ? h - 0x80000 : h + 0x80000;
            } else {
                h += 0x200000;
            }
            set_mover_heading(m, h & 0xff0000);
        }
    }
}

void WorldSim::step_tick(const PlayerInput& input, const FloorAssets& floor, RadarMaps& radar) {
    prev_x_ = x_;
    prev_y_ = y_;
    prev_eye_z_ = eye_z_;

    // Yaw turning (continuous + snap)
    if (std::abs(input.snap_yaw_deg) > 1e-4f) {
        set_yaw_deg(yaw_deg_ + input.snap_yaw_deg);
    }
    if (std::abs(input.turn_yaw) > 1e-4f) {
        set_yaw_deg(yaw_deg_ + input.turn_yaw * kTickDt);
    }

    double rad = static_cast<double>(yaw_deg_) * (kPi / 180.0);
    float fx = static_cast<float>(std::cos(rad));
    float fy = static_cast<float>(std::sin(rad));
    // Right vector in Immercenary (x=East, y=North, z=Up): (fy, -fx)
    float rx = fy;
    float ry = -fx;

    bool in_lake = (floor.tile_at_world(x_, y_) == kLakeTile);
    float dx = 0.0f, dy = 0.0f;

    if (input.authentic_momentum) {
        // Authentic 3DO ControlFrame momentum (0x01fd2c)
        float max_fwd = 16.0f + agility_ * 0.125f;
        float max_rev = -4.0f - agility_ * 0.125f;
        float accel = 0.125f + agility_ / 1024.0f;
        if (input.move_forward > 0.15f) {
            hold_ticks_ = std::min(120, hold_ticks_ + 1);
            speed_3do_ = std::min(max_fwd, speed_3do_ + accel + static_cast<float>(hold_ticks_) / 256.0f);
        } else if (input.move_forward < -0.15f) {
            hold_ticks_ = std::min(120, hold_ticks_ + 1);
            speed_3do_ = std::max(max_rev, speed_3do_ - accel - static_cast<float>(hold_ticks_) / 256.0f);
        } else {
            hold_ticks_ = 0;
            if (speed_3do_ > 8.0f) {
                speed_3do_ = std::max(8.0f, speed_3do_ - (2184.0f / 65536.0f));
            } else if (speed_3do_ > 1.0f) {
                speed_3do_ -= (200.0f / 65536.0f);
            } else if (speed_3do_ >= -1.0f) {
                speed_3do_ = 0.0f;
            }
        }
        bob_phase_ = std::fmod(bob_phase_ + std::abs(speed_3do_), 382.0f);
        int stride_idx = std::clamp(static_cast<int>(bob_phase_ / 64.0f), 0, 5);
        float step_len = (kStrideTable[stride_idx] * speed_3do_) * 0.25f;
        if (in_lake) step_len *= 0.25f;
        dx = fx * step_len;
        dy = fy * step_len;
    } else {
        // VR Comfort Direct Locomotion: responsive thumbstick/WASD with authentic top speed & lake slow
        float top_units_per_sec = input.sprint ? 35.0f : 22.0f;
        if (in_lake) top_units_per_sec *= 0.35f;
        float step_scale = top_units_per_sec * kTickDt;
        float mf = input.move_forward;
        float mr = input.move_right;
        float len = std::sqrt(mf * mf + mr * mr);
        if (len > 1.0f) { mf /= len; mr /= len; }
        dx = (fx * mf + rx * mr) * step_scale;
        dy = (fy * mf + ry * mr) * step_scale;
    }

    radar.look_from(static_cast<int32_t>(std::floor(x_)), static_cast<int32_t>(std::floor(y_)));
    if (std::abs(dx) > 1e-6f) {
        int32_t nx = static_cast<int32_t>(std::floor(x_ + dx));
        int32_t cy = static_cast<int32_t>(std::floor(y_));
        if ((radar.probe_at(nx, cy) & 1) && radar.inside_world(nx, cy)) x_ += dx;
    }
    if (std::abs(dy) > 1e-6f) {
        int32_t cx = static_cast<int32_t>(std::floor(x_));
        int32_t ny = static_cast<int32_t>(std::floor(y_ + dy));
        if ((radar.probe_at(cx, ny) & 1) && radar.inside_world(cx, ny)) y_ += dy;
    }

    // Smooth eye height transition (6.0 normal, 2.0 in lake)
    float target_z = (floor.tile_at_world(x_, y_) == kLakeTile) ? 2.0f : 6.0f;
    eye_z_ += (target_z - eye_z_) * 0.15f;

    // Animate lake palette every 6 ticks (0x00fd60)
    if (++lake_timer_ > 6) {
        lake_timer_ = 0;
        lake_phase_ = (lake_phase_ + 1) & 3;
    }

    // Step wandering crowd centers
    for (int i = 0; i < 4; ++i) {
        auto& c = crowds_[i];
        if (static_cast<int>(tick_) >= c.retarget_at) {
            c.retarget_at = static_cast<int>(tick_) + 0x4b0;
            int dir = static_cast<int>(rng_.bits(3));
            static const int kDx[8] = {256, 256, 0, -256, -256, -256, 0, 256};
            static const int kDy[8] = {0, 256, 256, 256, 0, -256, -256, -256};
            c.target_x = std::clamp(c.x + kDx[dir], min_x_ + 128, max_x_ - 128);
            c.target_y = std::clamp(c.y + kDy[dir], min_y_ + 128, max_y_ - 128);
        }
        if (c.x < c.target_x) ++c.x;
        else if (c.x > c.target_x) --c.x;
        if (c.y < c.target_y) ++c.y;
        else if (c.y > c.target_y) --c.y;
    }

    // Step all living movers
    for (auto& m : movers_) {
        step_mover(m, floor, radar);
    }

    ++tick_;
}

}  // namespace im
