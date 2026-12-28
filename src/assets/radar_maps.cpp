#include "assets/radar_maps.h"
#include "core/log.h"

namespace im {

namespace {
// 0x01114c: raw 2-bit tile value -> ProbeResult
constexpr int kProbeOfRaw[4] = {PR_SOLID, PR_OPEN, PR_WALL, PR_ENCOUNTER};
}  // namespace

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
    IM_LOGI("RadarMaps: loaded NearHUD.Maps (4 MiB) + FarHUD.Maps (1 MiB)");
    return true;
}

void RadarMaps::look_from(int32_t cam_x, int32_t cam_y) {
    cx_ = (15 - ((cam_x - min_x_) >> 8)) & 15;
    cy_ = ((cam_y - min_y_) >> 8) & 15;
}

int RadarMaps::probe_at(int32_t wx, int32_t wy) const {
    if (!is_loaded()) return PR_OPEN;

    int32_t ox = max_x_ - ((cx_ + 1) * 256 + 128);
    int32_t oy = min_y_ + ((cy_ + 1) * 256 + 128);
    int32_t px = ((wx - ox + 1) >> 1) - 1;
    int32_t py = ((oy - wy + 1) >> 1) - 2;
    if (px >= 0 && px < 256 && py >= 0 && py < 256) {
        const uint8_t* tile = near_.data() + static_cast<size_t>(cy_ + (cx_ << 4)) * 0x4000u;
        uint8_t b = tile[static_cast<size_t>(py) * 64u + static_cast<size_t>(px >> 2)];
        return kProbeOfRaw[(b >> (6 - 2 * (px & 3))) & 3];
    }

    ox = max_x_ - (cx_ + 3) * 256;
    oy = min_y_ + (cy_ + 3) * 256;
    px = (wx - ox + 4) >> 3;
    py = (oy - wy + 4) >> 3;
    if (px >= 0 && px < 160 && py >= 0 && py < 160) {
        const uint8_t* tile = far_.data() + static_cast<size_t>(cy_ + (cx_ << 4)) * 0x1000u;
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
