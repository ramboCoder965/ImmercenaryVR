#pragma once

#include "assets/opera_vfs.h"

#include <cstdint>
#include <vector>

namespace im {

enum ProbeResult : int {
    PR_SOLID = 0,
    PR_ENCOUNTER = 1,
    PR_WALL = 2,
    PR_OPEN = 3,
};

// NearHUD.Maps (4 MiB, 256 x 256x256 2bpp) + FarHUD.Maps (1 MiB, 256 x 160x160 1bpp).
// Drives both the overworld radar display and Immercenary's exact MapProbe collision (0x011094).
class RadarMaps {
public:
    bool load(const OperaVfs& vfs,
              int32_t min_x = -1948, int32_t max_x = 2146,
              int32_t min_y = -1483, int32_t max_y = 2611);

    // Update the resident radar tile indices from camera position (0x01170c).
    void look_from(int32_t cam_x, int32_t cam_y);

    // Exact 0x011094 -> 0x011180 MapProbe(wx, wy) in integer world units.
    int probe_at(int32_t wx, int32_t wy) const;

    // Exact 0x00652c InsideWorld(wx, wy).
    bool inside_world(int32_t wx, int32_t wy) const {
        return wx >= min_x_ && wx <= max_x_ && wy >= min_y_ && wy <= max_y_;
    }

    // Exact 0x04439c LineBlocked(X0, Y0, X1, Y1) in 16.16 fixed point.
    int32_t line_blocked(int32_t x0_f16, int32_t y0_f16, int32_t x1_f16, int32_t y1_f16) const;

    bool is_loaded() const { return near_.size() == 256 * 0x4000u && far_.size() == 256 * 0x1000u; }

private:
    std::vector<uint8_t> near_;
    std::vector<uint8_t> far_;
    int32_t min_x_ = -1948, max_x_ = 2146;
    int32_t min_y_ = -1483, max_y_ = 2611;
    int cx_ = 0, cy_ = 0;
};

}  // namespace im
