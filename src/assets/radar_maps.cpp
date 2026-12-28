#include "assets/radar_maps.h"
#include "assets/b3d_loader.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>

namespace im {

namespace {
// 0x01114c: raw 2-bit tile value -> ProbeResult
constexpr int kProbeOfRaw[4] = {PR_SOLID, PR_OPEN, PR_WALL, PR_ENCOUNTER};

// Exact 9 encounter trigger boxes from SetHomeBoxes (0x000226f0) in `p`.
constexpr std::array<EncounterHomeBox, 9> kHomeBoxes = {{
    {6,  0x008u,   510,   541,   160,   174},  // Medusa (bit 3)
    {7,  0x010u, -1460, -1450,  1986,  2014},  // Tesla (bit 4)
    {8,  0x020u,  1815,  1850,  2396,  2424},  // Balkan (bit 5)
    {9,  0x040u,  -183,   -70,   838,   920},  // Silva (bit 6, overworld ambush)
    {10, 0x080u, -1257, -1167,  -820,  -793},  // Fly (bit 7)
    {11, 0x100u,   -40,   -20,  -947,  -927},  // Riberto (bit 8)
    {12, 0x200u,  1708,  1720,   474,   488},  // Chameleon (bit 9)
    {13, 0x400u,  -631,  -591,    24,    64},  // Chance (bit 10)
    {14, 0x800u,  -604,  -580,   872,   880},  // Loki (bit 11, unlocked when 0x7f8 == 0)
}};

float point_seg_dist_sq(float px, float py, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    if (len2 < 1e-6f) {
        float ex = px - x0, ey = py - y0;
        return ex * ex + ey * ey;
    }
    float t = std::clamp(((px - x0) * dx + (py - y0) * dy) / len2, 0.0f, 1.0f);
    float cx = x0 + t * dx;
    float cy = y0 + t * dy;
    float ex = px - cx, ey = py - cy;
    return ex * ex + ey * ey;
}

}  // namespace

const std::array<EncounterHomeBox, 9>& RadarMaps::home_boxes() {
    return kHomeBoxes;
}

bool RadarMaps::load(const OperaVfs& vfs, int32_t min_x, int32_t max_x, int32_t min_y, int32_t max_y) {
    min_x_ = min_x;
    max_x_ = max_x;
    min_y_ = min_y;
    max_y_ = max_y;

    if (!vfs.read_file("Perfect/HUD/NearHUD.Maps", near_) || near_.size() != 256u * 0x4000u) {
        IM_LOGE("RadarMaps: failed to load NearHUD.Maps (got %zu bytes)", near_.size());
        return false;
    }
    if (!vfs.read_file("Perfect/HUD/FarHUD.Maps", far_) || far_.size() != 256u * 0x1000u) {
        IM_LOGE("RadarMaps: failed to load FarHUD.Maps (got %zu bytes)", far_.size());
        return false;
    }

    // Phase 4: load NoEncounter*HUD.Maps (used by 0x01ec44 when lieutenants are defeated)
    if (!vfs.read_file("Perfect/HUD/NoEncounterNearHUD.Maps", noenc_near_) ||
        noenc_near_.size() != 256u * 0x4000u) {
        IM_LOGW("RadarMaps: NoEncounterNearHUD.Maps unavailable");
        noenc_near_.clear();
    }
    if (!vfs.read_file("Perfect/HUD/NoEncounterFarHUD.Maps", noenc_far_) ||
        noenc_far_.size() != 256u * 0x1000u) {
        IM_LOGW("RadarMaps: NoEncounterFarHUD.Maps unavailable");
        noenc_far_.clear();
    }

    // Phase 4: load P1E*HUD.Maps (used by p1e Final Encounter)
    if (!vfs.read_file("Perfect/HUD/P1ENearHUD.Maps", p1e_near_) ||
        p1e_near_.size() != 256u * 0x4000u) {
        IM_LOGW("RadarMaps: P1ENearHUD.Maps unavailable");
        p1e_near_.clear();
    }
    if (!vfs.read_file("Perfect/HUD/P1EFarHUD.Maps", p1e_far_) ||
        p1e_far_.size() != 256u * 0x1000u) {
        IM_LOGW("RadarMaps: P1EFarHUD.Maps unavailable");
        p1e_far_.clear();
    }

    IM_LOGI("RadarMaps: loaded Near/FarHUD + NoEncounter(%s) + P1E(%s)",
            has_no_encounter_maps() ? "OK" : "missing",
            has_p1e_maps() ? "OK" : "missing");
    return true;
}

bool RadarMaps::cell_uses_no_encounter(int cx, int cy, uint32_t flags, bool city_power_off) {
    // Exact port of HUDMapIsEncounter (0x0001ec44) from `p`!
    // Returns true (1) if the cell should load NoEncounter*HUD.Maps instead of NearHUD/FarHUD.
    if (city_power_off) return true;

    // 8 lieutenant patrol territories (bits 3..10, movers 6..13):
    // If bit is CLEAR (defeated) and cell lies in that territory -> use NoEncounter maps!
    if ((flags & 0x008u) == 0 && cx >= 4  && cx <= 7  && cy >= 4  && cy <= 7)  return true;  // Medusa
    if ((flags & 0x010u) == 0 && cx >= 11 && cx <= 15 && cy >= 11 && cy <= 15) return true;  // Tesla
    if ((flags & 0x020u) == 0 && cx >= 0  && cx <= 2  && cy >= 13 && cy <= 15) return true;  // Balkan
    if ((flags & 0x040u) == 0 && cx >= 7  && cx <= 10 && cy >= 8  && cy <= 10) return true;  // Silva
    if ((flags & 0x080u) == 0 && cx >= 11 && cx <= 15 && cy >= 0  && cy <= 4)  return true;  // Fly
    if ((flags & 0x100u) == 0 && cx >= 7  && cx <= 9  && cy >= 1  && cy <= 3)  return true;  // Riberto
    if ((flags & 0x200u) == 0 && cx >= 0  && cx <= 2  && cy >= 5  && cy <= 9)  return true;  // Chameleon
    if ((flags & 0x400u) == 0 && cx >= 8  && cx <= 13 && cy >= 3  && cy <= 8)  return true;  // Chance
    return false;
}

int RadarMaps::check_encounter_trigger(float wx, float wy, uint32_t flags) {
    // Exact port of fn_0223ec (0x000223ec) using SetHomeBoxes (0x000226f0).
    for (int i = 0; i < 8; ++i) {
        const auto& b = kHomeBoxes[static_cast<size_t>(i)];
        if ((flags & b.flag_bit) != 0 &&
            wx > static_cast<float>(b.min_x) && wx < static_cast<float>(b.max_x) &&
            wy > static_cast<float>(b.min_y) && wy < static_cast<float>(b.max_y)) {
            return b.cid;
        }
    }
    // Loki (bit 11 = 0x800): only triggers after ALL 8 lieutenants (0x7f8) have been defeated!
    if ((flags & 0x7f8u) == 0 && (flags & 0x800u) != 0) {
        const auto& b = kHomeBoxes[8];
        if (wx > static_cast<float>(b.min_x) && wx < static_cast<float>(b.max_x) &&
            wy > static_cast<float>(b.min_y) && wy < static_cast<float>(b.max_y)) {
            return b.cid;
        }
    }
    return -1;
}

void RadarMaps::set_arena_collision(int32_t min_x, int32_t max_x, int32_t min_y, int32_t max_y,
                                    const WorldB3D* arena_b3d, float wall_margin) {
    arena_min_x_ = min_x;
    arena_max_x_ = max_x;
    arena_min_y_ = min_y;
    arena_max_y_ = max_y;
    arena_wall_margin_ = wall_margin;
    arena_walls_.clear();
    if (arena_b3d) {
        arena_walls_.reserve(arena_b3d->quads.size());
        for (const auto& q : arena_b3d->quads) {
            // Bottom edge connects v[2] -> v[3] (or top v[1] -> v[0])
            float x0 = q.v[2][0], y0 = q.v[2][1];
            float x1 = q.v[3][0], y1 = q.v[3][1];
            float dx = x1 - x0, dy = y1 - y0;
            if (dx * dx + dy * dy > 1.0f) {
                arena_walls_.push_back({x0, y0, x1, y1});
            }
        }
    }
}

const uint8_t* RadarMaps::active_near_tile(int cx, int cy) const {
    const size_t off = static_cast<size_t>(cy + (cx << 4)) * 0x4000u;
    if (mode_ == RadarMapMode::FinalEncounterP1E && has_p1e_maps()) {
        return p1e_near_.data() + off;
    }
    if (mode_ == RadarMapMode::Overworld && has_no_encounter_maps() &&
        cell_uses_no_encounter(cx, cy, lt_flags_, city_power_off_)) {
        return noenc_near_.data() + off;
    }
    return near_.data() + off;
}

const uint8_t* RadarMaps::active_far_tile(int cx, int cy) const {
    const size_t off = static_cast<size_t>(cy + (cx << 4)) * 0x1000u;
    if (mode_ == RadarMapMode::FinalEncounterP1E && has_p1e_maps()) {
        return p1e_far_.data() + off;
    }
    if (mode_ == RadarMapMode::Overworld && has_no_encounter_maps() &&
        cell_uses_no_encounter(cx, cy, lt_flags_, city_power_off_)) {
        return noenc_far_.data() + off;
    }
    return far_.data() + off;
}

void RadarMaps::look_from(int32_t cam_x, int32_t cam_y) {
    cx_ = (15 - ((cam_x - min_x_) >> 8)) & 15;
    cy_ = ((cam_y - min_y_) >> 8) & 15;
}

int RadarMaps::probe_at(int32_t wx, int32_t wy) const {
    if (mode_ == RadarMapMode::ArenaBounds) {
        if (wx <= arena_min_x_ || wx >= arena_max_x_ || wy <= arena_min_y_ || wy >= arena_max_y_) {
            return PR_WALL;
        }
        if (!arena_walls_.empty() && arena_wall_margin_ > 0.0f) {
            const float m2 = arena_wall_margin_ * arena_wall_margin_;
            const float fx = static_cast<float>(wx);
            const float fy = static_cast<float>(wy);
            for (const auto& s : arena_walls_) {
                if (point_seg_dist_sq(fx, fy, s.x0, s.y0, s.x1, s.y1) < m2) {
                    return PR_WALL;
                }
            }
        }
        return PR_OPEN;
    }

    if (!is_loaded()) return PR_OPEN;

    int32_t ox = max_x_ - ((cx_ + 1) * 256 + 128);
    int32_t oy = min_y_ + ((cy_ + 1) * 256 + 128);
    int32_t px = ((wx - ox + 1) >> 1) - 1;
    int32_t py = ((oy - wy + 1) >> 1) - 2;
    if (px >= 0 && px < 256 && py >= 0 && py < 256) {
        const uint8_t* tile = active_near_tile(cx_, cy_);
        uint8_t b = tile[static_cast<size_t>(py) * 64u + static_cast<size_t>(px >> 2)];
        return kProbeOfRaw[(b >> (6 - 2 * (px & 3))) & 3];
    }

    ox = max_x_ - (cx_ + 3) * 256;
    oy = min_y_ + (cy_ + 3) * 256;
    px = (wx - ox + 4) >> 3;
    py = (oy - wy + 4) >> 3;
    if (px >= 0 && px < 160 && py >= 0 && py < 160) {
        const uint8_t* tile = active_far_tile(cx_, cy_);
        uint8_t b = tile[static_cast<size_t>(py) * 20u + static_cast<size_t>(px >> 3)];
        return ((b >> (7 - (px & 7))) & 1) ? PR_SOLID : PR_OPEN;
    }
    return PR_OPEN;
}

int32_t RadarMaps::line_blocked(int32_t x0_f16, int32_t y0_f16, int32_t x1_f16, int32_t y1_f16) const {
    int32_t x0 = x0_f16 >> 16;
    int32_t y0 = y0_f16 >> 16;
    int32_t x1 = x1_f16 >> 16;
    int32_t y1 = y1_f16 >> 16;
    int32_t dx = x1 - x0, sx = 1;
    int32_t dy = y1 - y0, sy = 1;
    int32_t acc = 0;
    if (dx < 0) { dx = -dx; sx = -1; }
    if (dy < 0) { dy = -dy; sy = -1; }

    if (dx > dy) {
        for (int32_t i = 0; i < dx; ++i) {
            x0 += sx;
            acc += dy;
            if (acc > dx) { acc -= dx; y0 += sy; }
            if (!(probe_at(x0, y0) & 2)) return (x0 << 16) + y0;
        }
    } else {
        for (int32_t i = 0; i < dy; ++i) {
            y0 += sy;
            acc += dx;
            if (acc > dy) { acc -= dy; x0 += sx; }
            if (!(probe_at(x0, y0) & 2)) return (x0 << 16) + y0;
        }
    }
    return 0;
}

}  // namespace im
