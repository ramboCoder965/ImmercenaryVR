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

void WorldSim::teleport_player(float wx, float wy, float yaw_deg) {
    x_ = prev_x_ = std::clamp(wx, static_cast<float>(min_x_), static_cast<float>(max_x_));
    y_ = prev_y_ = std::clamp(wy, static_cast<float>(min_y_), static_cast<float>(max_y_));
    set_yaw_deg(yaw_deg);
    speed_3do_ = 0.0f;
}

void WorldSim::set_world_bounds(int32_t min_x, int32_t max_x, int32_t min_y, int32_t max_y) {
    min_x_ = min_x;
    max_x_ = max_x;
    min_y_ = min_y;
    max_y_ = max_y;
}

int WorldSim::spawn_boss_mover(int cid, int rank, float wx, float wy, float ground_offset) {
    MoverState m{};
    m.x = m.prev_x = static_cast<int32_t>(wx * 65536.0f);
    m.y = m.prev_y = static_cast<int32_t>(wy * 65536.0f);
    m.cid = cid;
    m.crowd = -1;
    m.gait = 2;
    m.rate = 0x3800;
    m.rank = rank;
    m.alarmed = true;
    m.decide_at = static_cast<int>(tick_) + 20;
    m.aim_at = static_cast<int>(tick_) + 10;
    m.next_shoot_tick = tick_ + 45;

    if (movers_b3d_ && cid >= 0 && static_cast<size_t>(cid) < movers_b3d_->classes.size()) {
        const auto& cls = movers_b3d_->classes[static_cast<size_t>(cid)];
        size_t slot = (cls.anims.size() > 1) ? 1 : 0;
        if (slot < cls.anims.size()) {
            const auto& an = cls.anims[slot];
            m.width = static_cast<float>(an.width_f16) / 65536.0f;
            m.height = static_cast<float>(an.height_f16) / 65536.0f;
            m.ground_offset = static_cast<float>(an.ground_f16) / 65536.0f;
            m.step = an.rate_f16 > 0 ? an.rate_f16 : 0x10000;
        }
        // Exact PerfectMovers.B3D D/O/A bytes at stats[4..6] (docs/20 §7: +0x1c..+0x1e)
        int base_d = std::max<int>(20, cls.stats[4]);
        int base_o = std::max<int>(20, cls.stats[5]);
        int base_a = std::max<int>(16, cls.stats[6]);
        m.d = m.dmax = base_d << 16;
        m.o = m.omax = base_o << 16;
        m.a = m.amax = base_a << 16;
    } else {
        m.d = m.dmax = 40 << 16;
        m.o = m.omax = 40 << 16;
        m.a = m.amax = 40 << 16;
    }
    if (ground_offset > 0.0f) m.ground_offset = ground_offset;
    if (m.width <= 0.1f) m.width = 9.0f;
    if (m.height <= 0.1f) m.height = 16.0f;
    int ang = atan2_3do(static_cast<int>(x_ - wx), static_cast<int>(y_ - wy)) & 0xff;
    set_mover_heading(m, ang << 16);
    m.dest_x = static_cast<int>(x_);
    m.dest_y = static_cast<int>(y_);
    movers_.push_back(m);
    return static_cast<int>(movers_.size() - 1);
}

void WorldSim::restore_overworld_movers(const MoversB3D& movers_b3d, RadarMaps& radar) {
    spawn_initial_movers(movers_b3d, radar);
}

void WorldSim::apply_player_impulse(float dx, float dy, const RadarMaps& radar) {
    int32_t nx = static_cast<int32_t>(std::floor(x_ + dx));
    int32_t cy = static_cast<int32_t>(std::floor(y_));
    if ((radar.probe_at(nx, cy) & 1) && radar.inside_world(nx, cy)) x_ += dx;
    int32_t cx = static_cast<int32_t>(std::floor(x_));
    int32_t ny = static_cast<int32_t>(std::floor(y_ + dy));
    if ((radar.probe_at(cx, ny) & 1) && radar.inside_world(cx, ny)) y_ += dy;
}

void WorldSim::set_active_weapon_slot(int slot) {
    active_slot_ = std::clamp(slot, 0, 2);
}

void WorldSim::cycle_active_weapon(int dir) {
    int cur = save_.slot_weapon(active_slot_);
    int nxt = save_.next_weapon(cur, dir, game_mode_);
    save_.set_slot_weapon(active_slot_, nxt);
    combat_.post_banner(save_, std::string("EQUIPPED: ") + SaveState::weapon_name(nxt), false, tick_, 90);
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

bool WorldSim::find_open_spot(int anchor_x, int anchor_y, int spread, const RadarMaps& radar, int& out_x, int& out_y) {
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

void WorldSim::spawn_replacement_mover(int cid, const RadarMaps& radar) {
    int sx = 0, sy = 0;
    if (!find_open_spot(static_cast<int>(x_), static_cast<int>(y_), 260, radar, sx, sy)) return;

    MoverState m{};
    m.x = m.prev_x = sx << 16;
    m.y = m.prev_y = sy << 16;
    m.cid = cid;
    m.crowd = -1;
    m.gait = 2;
    m.rate = 0x3000;
    m.decide_at = static_cast<int>(tick_) + static_cast<int>(rng_.below(60));
    m.aim_at = static_cast<int>(tick_) + static_cast<int>(rng_.below(30));
    m.rank = save_.alloc_mover_rank_for_tier(cid);
    m.goner_doa_kind = 1 + static_cast<int>(rng_.below(3));

    if (movers_b3d_ && cid >= 0 && static_cast<size_t>(cid) < movers_b3d_->classes.size()) {
        const auto& cls = movers_b3d_->classes[static_cast<size_t>(cid)];
        size_t slot = (cls.anims.size() > 1) ? 1 : 0;
        if (slot < cls.anims.size()) {
            const auto& an = cls.anims[slot];
            m.width = static_cast<float>(an.width_f16) / 65536.0f;
            m.height = static_cast<float>(an.height_f16) / 65536.0f;
            m.ground_offset = static_cast<float>(an.ground_f16) / 65536.0f;
            m.step = an.rate_f16 > 0 ? an.rate_f16 : 0x10000;
        }
        int base_d = std::max<int>(2, cls.stats[0]);
        int base_o = std::max<int>(2, cls.stats[1]);
        int base_a = std::max<int>(2, cls.stats[2]);
        m.d = m.dmax = base_d << 16;
        m.o = m.omax = base_o << 16;
        m.a = m.amax = base_a << 16;
    }
    if (m.width <= 0.1f) m.width = 6.0f;
    if (m.height <= 0.1f) m.height = 14.0f;
    set_mover_heading(m, static_cast<int32_t>(rng_.bits(8) << 16));
    m.dest_x = sx;
    m.dest_y = sy;
    movers_.push_back(m);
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
        m.rank = save_.alloc_mover_rank_for_tier(cid);
        m.goner_doa_kind = 1 + static_cast<int>(rng_.below(3));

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
            int base_d = std::max<int>(2, cls.stats[0]);
            int base_o = std::max<int>(2, cls.stats[1]);
            int base_a = std::max<int>(2, cls.stats[2]);
            m.d = m.dmax = base_d << 16;
            m.o = m.omax = base_o << 16;
            m.a = m.amax = base_a << 16;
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
        crowds_[i].alarmed = false;
        crowds_[i].alarm_until_tick = 0;

        for (int k = 0; k < crowds_[i].want; ++k) {
            int sx = 0, sy = 0;
            if (find_open_spot(crowds_[i].x, crowds_[i].y, 128, radar, sx, sy)) {
                make_mover(0, i, sx, sy);
            }
        }
    }

    // PopulateWorld near player (10..13 rithms within 128 units + tier leaders Picasso/Tork)
    int near_count = 10 + static_cast<int>(rng_.bits(2));
    for (int k = 0; k < near_count; ++k) {
        int sx = 0, sy = 0;
        if (find_open_spot(static_cast<int>(x_), static_cast<int>(y_), 128, radar, sx, sy)) {
            int cid = (k < 2) ? 1 : ((k == 2) ? 2 : 0);  // Picasso, Tork, Goners
            make_mover(cid, -1, sx, sy);
        }
    }

    IM_LOGI("WorldSim: spawned %zu living overworld rithms (rank=%u, tier=%d, 64 pickups)",
            movers_.size(), static_cast<unsigned>(save_.rank()), save_.player_tier());
}

void WorldSim::init(const WorldB3D& world, const MoversB3D& movers_b3d,
                    const FloorAssets& floor, RadarMaps& radar, uint32_t seed, int game_mode) {
    min_x_ = world.min_x;
    max_x_ = world.max_x;
    min_y_ = world.min_y;
    max_y_ = world.max_y;
    game_mode_ = game_mode;
    movers_b3d_ = &movers_b3d;

    // Starting point from PerfectLocation.Init: south of the DOAsys spire, looking North
    x_ = prev_x_ = 0.0f;
    y_ = prev_y_ = -200.0f;
    yaw_deg_ = 90.0f;
    bool in_lake = (!in_encounter_ || radar.mode() != RadarMapMode::ArenaBounds) &&
                   (floor.tile_at_world(x_, y_) == kLakeTile);
    eye_z_ = prev_eye_z_ = in_lake ? 2.0f : 6.0f;

    speed_3do_ = 0.0f;
    hold_ticks_ = 0;
    bob_phase_ = 0.0f;
    tick_ = 0;
    lake_timer_ = 0;
    lake_phase_ = 0;
    city_power_level_ = 7;
    draw_distance_ = 250.0f;

    active_slot_ = 2;
    map_large_mode_ = false;
    paused_ = false;
    pause_cursor_ = 0;
    game_over_ = false;
    return_to_lab_ = false;
    in_encounter_ = false;
    is_final_encounter_ = false;
    shape_cache_[0] = 0;
    shape_cache_[1] = 1;

    rng_.srand(seed);
    radar.look_from(static_cast<int32_t>(std::floor(x_)), static_cast<int32_t>(std::floor(y_)));
    save_.init_new_game(&movers_b3d, rng_, &radar, min_x_, max_x_, min_y_, max_y_, game_mode_);
    save_.enter_perfect(game_mode_);
    combat_.reset();

    seed_doa_field();
    spawn_initial_movers(movers_b3d, radar);
}

void WorldSim::apply_hmd_offset(float dx_world, float dy_world, RadarMaps& radar) {
    if (paused_ || (std::abs(dx_world) < 1e-5f && std::abs(dy_world) < 1e-5f)) return;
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

void WorldSim::handle_pause_input(const PlayerInput& input) {
    // 4 rows matching DrawPauseRow (0x024adc):
    //   0: SELECT AMMO (cycles active slot weapon)
    //   1: MESSAGE VERBOSITY (0x0254cc)
    //   2: MUSIC ON / OFF (0x025518)
    //   3: RETURN TO LAB
    if (input.menu_up) {
        pause_cursor_ = (pause_cursor_ + 3) % 4;
    }
    if (input.menu_down) {
        pause_cursor_ = (pause_cursor_ + 1) % 4;
    }
    if (input.menu_select) {
        switch (pause_cursor_) {
            case 0:
                cycle_active_weapon(1);
                break;
            case 1:
                save_.cycle_message_verbosity();
                break;
            case 2:
                save_.toggle_music();
                break;
            case 3:
                return_to_lab_ = true;
                paused_ = false;
                break;
            default:
                break;
        }
    }
}

void WorldSim::step_mover(MoverState& m, const FloorAssets& floor, const RadarMaps& radar) {
    m.prev_x = m.x;
    m.prev_y = m.y;

    if (m.crashed) return;

    // Expire stun / ice statuses
    if ((m.stunned || m.frozen) && tick_ >= m.status_until_tick) {
        m.stunned = false;
        m.frozen = false;
    }
    if (m.stunned || m.frozen) return;

    int32_t wx = m.x >> 16;
    int32_t wy = m.y >> 16;
    m.in_lake = (floor.tile_at_world(static_cast<float>(wx), static_cast<float>(wy)) == kLakeTile);

    // Periodic decision / destination refresh (every ~60 ticks or on arrival)
    int dist_dest = oct_dist(wx, wy, m.dest_x, m.dest_y);
    if (static_cast<int>(tick_) >= m.decide_at || dist_dest < 16) {
        m.decide_at = static_cast<int>(tick_) + 60 + static_cast<int>(rng_.below(60));
        int anchor_x = (m.crowd >= 0 && m.crowd < 4) ? crowds_[m.crowd].x : wx;
        int anchor_y = (m.crowd >= 0 && m.crowd < 4) ? crowds_[m.crowd].y : wy;
        if (m.alarmed) {
            // Hostile mover moves toward player neighborhood
            anchor_x = static_cast<int>(x_);
            anchor_y = static_cast<int>(y_);
        }
        int nx = wx, ny = wy;
        if (find_open_spot(anchor_x, anchor_y, m.alarmed ? 64 : 160, radar, nx, ny)) {
            m.dest_x = nx;
            m.dest_y = ny;
        }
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
    // Pause toggle & pause menu handling
    if (input.toggle_pause) {
        paused_ = !paused_;
    }
    if (input.toggle_map) {
        toggle_map_mode();
    }
    if (paused_) {
        prev_x_ = x_;
        prev_y_ = y_;
        prev_eye_z_ = eye_z_;
        handle_pause_input(input);
        return;
    }

    prev_x_ = x_;
    prev_y_ = y_;
    prev_eye_z_ = eye_z_;

    // Weapon selection, radial wheel equip & cycling
    if (input.select_slot >= 0 && input.select_slot <= 2) {
        set_active_weapon_slot(input.select_slot);
    }
    if (input.equip_weapon_id >= 0 && input.equip_weapon_id <= 13) {
        int wid = input.equip_weapon_id;
        if (wid == WPN_STANDARD || wid == WPN_DEFAULT13 || infinite_ammo_ || save_.have_ammo(wid) > 0) {
            save_.set_slot_weapon(active_slot_, wid == WPN_STANDARD ? WPN_DEFAULT13 : wid);
        }
    }
    if (input.cycle_weapon_next) {
        cycle_active_weapon(1);
    } else if (input.cycle_weapon_prev) {
        cycle_active_weapon(-1);
    }

    // Sanitize incoming analog/ray floats against NaN/Inf from hardware or XR drivers
    auto finite_or = [](float v, float fallback = 0.0f) { return std::isfinite(v) ? v : fallback; };
    const float in_fwd = std::clamp(finite_or(input.move_forward), -1.5f, 1.5f);
    const float in_right = std::clamp(finite_or(input.move_right), -1.5f, 1.5f);
    const float in_snap = finite_or(input.snap_yaw_deg);
    const float in_turn = finite_or(input.turn_yaw);
    hmd_lean_wx_ = std::clamp(finite_or(input.hmd_lean_wx), -12.0f, 12.0f);
    hmd_lean_wy_ = std::clamp(finite_or(input.hmd_lean_wy), -12.0f, 12.0f);
    hmd_ducking_ = input.hmd_ducking;

    // Yaw turning (continuous + snap)
    if (std::abs(in_snap) > 1e-4f) {
        set_yaw_deg(yaw_deg_ + in_snap);
    }
    if (std::abs(in_turn) > 1e-4f) {
        set_yaw_deg(yaw_deg_ + in_turn * kTickDt);
    }

    double rad = static_cast<double>(yaw_deg_) * (kPi / 180.0);
    float fx = static_cast<float>(std::cos(rad));
    float fy = static_cast<float>(std::sin(rad));
    float rx = fy;
    float ry = -fx;

    bool in_lake = (!in_encounter_ || radar.mode() != RadarMapMode::ArenaBounds) &&
                   (floor.tile_at_world(x_, y_) == kLakeTile);
    float dx = 0.0f, dy = 0.0f;
    float cur_agility = save_.a_float();
    int32_t speed_for_tick_f16 = 0;

    if (input.authentic_momentum) {
        // Authentic 3DO ControlFrame momentum (0x01fd2c)
        float max_fwd = 16.0f + cur_agility * 0.125f;
        float max_rev = -4.0f - cur_agility * 0.125f;
        float accel = 0.125f + cur_agility / 1024.0f;
        if (in_fwd > 0.15f) {
            hold_ticks_ = std::min(120, hold_ticks_ + 1);
            speed_3do_ = std::min(max_fwd, speed_3do_ + accel + static_cast<float>(hold_ticks_) / 256.0f);
        } else if (in_fwd < -0.15f) {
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
        speed_for_tick_f16 = static_cast<int32_t>(speed_3do_ * 65536.0f);
    } else {
        // VR Comfort Direct Locomotion: agility scales top speed slightly, sprinting drains Agility
        float agility_bonus = std::min(10.0f, cur_agility * 0.12f);
        bool can_sprint = input.sprint && (save_.a > 0x8000);
        float top_units_per_sec = (can_sprint ? 32.0f : 20.0f) + agility_bonus;
        if (in_lake) top_units_per_sec *= 0.35f;
        float step_scale = top_units_per_sec * kTickDt;
        float mf = in_fwd;
        float mr = in_right;
        float len = std::sqrt(mf * mf + mr * mr);
        if (len > 1.0f) { mf /= len; mr /= len; }
        dx = (fx * mf + rx * mr) * step_scale;
        dy = (fy * mf + ry * mr) * step_scale;
        // Feed realistic speed magnitude to GameTick's Agility drain when sprinting
        if (can_sprint && len > 0.2f) {
            speed_for_tick_f16 = static_cast<int32_t>(len * 18.0f * 65536.0f);
        }
    }

    radar.set_lieutenant_flags(save_.flags);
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

    // Smooth eye height transition (6.0 normal, 2.0 in lake; instanced arenas stay dry at 6.0)
    float target_z = ((!in_encounter_ || radar.mode() != RadarMapMode::ArenaBounds) &&
                      floor.tile_at_world(x_, y_) == kLakeTile)
                         ? 2.0f
                         : 6.0f;
    eye_z_ += (target_z - eye_z_) * 0.15f;

    // Run GameTick (0x01c764): Agility drain/refill & game over check
    if (save_.game_tick(speed_for_tick_f16, 1, game_mode_)) {
        game_over_ = true;
    }
    if (input.authentic_momentum && save_.a == 0) {
        speed_3do_ = 200.0f / 65536.0f;
    }

    // Fire active weapon (either from 6DoF VR hand ray or desktop camera muzzle)
    int active_wid = active_weapon_id();
    bool trigger_fire = (active_wid == WPN_STANDARD || active_wid == WPN_DEFAULT13)
                            ? (input.fire || input.fire_pressed)
                            : input.fire_pressed;
    if (trigger_fire) {
        float ox, oy, oz, adx, ady, adz;
        if (input.use_aim_ray &&
            std::isfinite(input.aim_origin_wx) && std::isfinite(input.aim_origin_wy) &&
            std::isfinite(input.aim_origin_wz) && std::isfinite(input.aim_dir_wx) &&
            std::isfinite(input.aim_dir_wy) && std::isfinite(input.aim_dir_wz)) {
            ox = input.aim_origin_wx;
            oy = input.aim_origin_wy;
            oz = input.aim_origin_wz;
            adx = input.aim_dir_wx;
            ady = input.aim_dir_wy;
            adz = input.aim_dir_wz;
        } else {
            // Authentic side offset from state word bit 23 (FireShot 0x029770)
            float side_sign = save_.fire_side_left() ? -1.0f : 1.0f;
            ox = x_ + rx * (1.2f * side_sign) + fx * 1.5f;
            oy = y_ + ry * (1.2f * side_sign) + fy * 1.5f;
            oz = eye_z_ - 0.8f;
            adx = fx;
            ady = fy;
            adz = 0.0f;
        }
        bool fired = combat_.fire_player_weapon(*this, active_wid, ox, oy, oz, adx, ady, adz, game_mode_);
        if (fired && active_wid == WPN_PUSHYA) {
            // PUSHYA backward recoil (FireShot case 5)
            apply_player_impulse(-adx * 3.0f, -ady * 3.0f, radar);
        }
    }

    // Animate lake palette every 6 ticks (0x00fd60)
    if (++lake_timer_ > 6) {
        lake_timer_ = 0;
        lake_phase_ = (lake_phase_ + 1) & 3;
    }

    // Step wandering crowd centers (overworld only — no rithm ecology inside boss arenas or p1e)
    if (!in_encounter_ && !is_final_encounter_) {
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
    }

    // Step all living movers
    for (auto& m : movers_) {
        step_mover(m, floor, radar);
    }

    // Step combat: projectiles, AoE, Huffman collection, weapon pickups, enemy fire
    combat_.step_tick(*this, radar, game_mode_);

    // Update saved position snapshot (overworld only; don't clobber overworld return coords during instanced arenas)
    if (!in_encounter_ && !is_final_encounter_) {
        save_.saved_x = static_cast<int32_t>(std::floor(x_));
        save_.saved_y = static_cast<int32_t>(std::floor(y_));
        save_.saved_facing = (static_cast<int32_t>(yaw_deg_ * (256.0f / 360.0f)) & 0xff);
    }

    ++tick_;
}

}  // namespace im
