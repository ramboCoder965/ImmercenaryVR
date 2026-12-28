#pragma once

#include "assets/opera_vfs.h"

#include <array>
#include <cstdint>
#include <vector>

namespace im {

struct WorldB3D;

enum ProbeResult : int {
    PR_SOLID = 0,
    PR_ENCOUNTER = 1,
    PR_WALL = 2,
    PR_OPEN = 3,
};

enum class RadarMapMode : int {
    Overworld = 0,         // NearHUD/FarHUD switched per-cell with NoEncounter*HUD via 0x01ec44
    FinalEncounterP1E = 1, // P1ENearHUD.Maps + P1EFarHUD.Maps (no encounter sites)
    ArenaBounds = 2,       // Instanced lieutenant arena (bounding box + optional wall-segment collider)
};

// Exact encounter trigger box from SetHomeBoxes (0x0226f0) / fn_0223ec (0x0223ec).
struct EncounterHomeBox {
    int cid = 0;           // 6=Medusa .. 14=Loki
    uint32_t flag_bit = 0; // 1 << (cid - 3)
    int32_t min_x = 0;
    int32_t max_x = 0;
    int32_t min_y = 0;
    int32_t max_y = 0;
};

// NearHUD.Maps / NoEncounterNearHUD.Maps / P1ENearHUD.Maps + Far equivalents.
// Drives both the overworld radar display and Immercenary's exact MapProbe collision (0x011094).
class RadarMaps {
public:
    bool load(const OperaVfs& vfs,
              int32_t min_x = -1948, int32_t max_x = 2146,
              int32_t min_y = -1483, int32_t max_y = 2611);

    // Configure active map mode and live lieutenant flags (SaveState::flags bits 3..10).
    void set_mode(RadarMapMode mode) { mode_ = mode; }
    RadarMapMode mode() const { return mode_; }
    void set_lieutenant_flags(uint32_t flags) { lt_flags_ = flags; }
    uint32_t lieutenant_flags() const { return lt_flags_; }
    void set_city_power_off(bool off) { city_power_off_ = off; }

    // Configure instanced boss arena bounds and optional wall-quad collision segments.
    void set_arena_collision(int32_t min_x, int32_t max_x, int32_t min_y, int32_t max_y,
                             const WorldB3D* arena_b3d = nullptr, float wall_margin = 3.0f);

    // Exact 0x01ec44 HUDMapIsEncounter(cellX, cellY): returns true when cell should load NoEncounter*.Maps.
    static bool cell_uses_no_encounter(int cell_x, int cell_y, uint32_t flags, bool city_power_off = false);

    // Exact SetHomeBoxes (0x0226f0) + fn_0223ec (0x0223ec) overworld encounter trigger check.
    // Returns lieutenant cid (6..14) if player entered an active boss trigger box, or -1.
    // Note: Loki (cid 14, 0x800) only triggers after all 8 lieutenants (0x7f8) are defeated!
    static int check_encounter_trigger(float wx, float wy, uint32_t flags);
    static const std::array<EncounterHomeBox, 9>& home_boxes();

    // Update the resident radar tile indices from camera position (0x01170c).
    void look_from(int32_t cam_x, int32_t cam_y);

    // Exact 0x011094 -> 0x011180 MapProbe(wx, wy) in integer world units.
    int probe_at(int32_t wx, int32_t wy) const;

    // Exact 0x00652c InsideWorld(wx, wy).
    bool inside_world(int32_t wx, int32_t wy) const {
        if (mode_ == RadarMapMode::ArenaBounds) {
            return wx >= arena_min_x_ && wx <= arena_max_x_ && wy >= arena_min_y_ && wy <= arena_max_y_;
        }
        return wx >= min_x_ && wx <= max_x_ && wy >= min_y_ && wy <= max_y_;
    }

    // Exact 0x04439c LineBlocked(X0, Y0, X1, Y1) in 16.16 fixed point.
    int32_t line_blocked(int32_t x0_f16, int32_t y0_f16, int32_t x1_f16, int32_t y1_f16) const;

    bool is_loaded() const { return near_.size() == 256 * 0x4000u && far_.size() == 256 * 0x1000u; }
    bool has_no_encounter_maps() const {
        return noenc_near_.size() == 256 * 0x4000u && noenc_far_.size() == 256 * 0x1000u;
    }
    bool has_p1e_maps() const {
        return p1e_near_.size() == 256 * 0x4000u && p1e_far_.size() == 256 * 0x1000u;
    }

    int current_cell_x() const { return cx_; }
    int current_cell_y() const { return cy_; }

private:
    struct WallSeg {
        float x0, y0, x1, y1;
    };

    const uint8_t* active_near_tile(int cx, int cy) const;
    const uint8_t* active_far_tile(int cx, int cy) const;

    std::vector<uint8_t> near_;
    std::vector<uint8_t> far_;
    std::vector<uint8_t> noenc_near_;
    std::vector<uint8_t> noenc_far_;
    std::vector<uint8_t> p1e_near_;
    std::vector<uint8_t> p1e_far_;

    int32_t min_x_ = -1948, max_x_ = 2146;
    int32_t min_y_ = -1483, max_y_ = 2611;
    int cx_ = 0, cy_ = 0;

    RadarMapMode mode_ = RadarMapMode::Overworld;
    uint32_t lt_flags_ = 0xff8u;
    bool city_power_off_ = false;

    int32_t arena_min_x_ = -124, arena_max_x_ = 124;
    int32_t arena_min_y_ = -124, arena_max_y_ = 124;
    float arena_wall_margin_ = 3.0f;
    std::vector<WallSeg> arena_walls_;
};

}  // namespace im
