#pragma once

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/opera_vfs.h"
#include "assets/radar_maps.h"
#include "game/world_sim.h"

#include <array>
#include <cstdint>
#include <string>

namespace im {

enum class EncounterOutcome : int {
    Active = 0,       // Fight still in progress
    Victory = 2,      // Boss defeated! (matches RunEncounter return 2 -> clears bit cid - 3)
    PlayerDied = 1,   // Player D <= 0 (matches RunEncounter return 1 -> exit to shell)
    Retreated = 3,    // Player retreated (returns to overworld without clearing lieutenant bit)
};

enum class ArenaB3DFormat : int {
    OverworldInPlace = 0,  // Silva (cid 9): fought in CondensedPerfectWorld.B3D
    B3D1Standard = 1,      // Tesla, Fly, Chance, Loki
    B3D1WithPerimeter = 2, // Balkan (props in B3D1 + perimeter arena walls)
    B3D2Standard = 3,      // Riberto, Chameleon
    B3D2Medusa = 4,        // Medusa (pyramid variant with grouped door walls)
};

struct LieutenantSpec {
    int cid = 6;                      // 6..14
    uint32_t flag_bit = 0x008u;       // 1 << (cid - 3)
    int rank = 11;                    // 11 (Medusa) down to 3 (Loki)
    const char* name = "";
    const char* arena_b3d = "";       // VFS path (empty for Silva)
    const char* wall_cels = "";       // VFS path (empty for Silva)
    const char* floor_cel = "";       // Dedicated boss arena floor texture
    const char* prop_anim = "";       // Signature boss arena animated prop
    int wall_cel_stride = 1;          // 3 for TeslaWallCels (8x3 mips)
    ArenaB3DFormat format = ArenaB3DFormat::B3D1Standard;
    int32_t arena_min_x = -128, arena_max_x = 128;
    int32_t arena_min_y = -128, arena_max_y = 128;
    float player_start_x = 0.0f, player_start_y = -90.0f, player_start_yaw = 90.0f;
    float boss_start_x = 0.0f, boss_start_y = 50.0f, boss_ground_offset = 0.0f;
    float exit_overworld_x = 0.0f, exit_overworld_y = -200.0f, exit_overworld_yaw = 270.0f;
};

// Native C++20 port of `RunEncounter` (0x03c9ac), `LoadEncounterB3D` (0x03d42c),
// `LieutenantGone` (0x03e7b0), and all 9 Lieutenant Boss Encounters (Medusa through Loki).
class EncounterManager {
public:
    static constexpr int kLieutenantCount = 9;

    static const std::array<LieutenantSpec, kLieutenantCount>& specs();
    static const LieutenantSpec* spec_for_cid(int cid);

    // Exact LieutenantGone (0x0003e7b0): returns true if cid in 6..14 and bit (cid - 3) is clear.
    static bool lieutenant_gone(int cid, uint32_t flags);

    // Load arena geometry & CEL bank for a lieutenant (cid 6..14) and enter combat.
    // Returns false if assets fail to load or cid is invalid.
    bool start_encounter(int cid, const OperaVfs& vfs, WorldSim& sim, RadarMaps& radar,
                         const WorldB3D& overworld_b3d);

    // Step boss-specific AI, gimmicks, and victory/defeat detection once per 60 Hz tick.
    EncounterOutcome step_tick(WorldSim& sim, RadarMaps& radar);

    // Cleanly exit encounter: restore overworld bounds, radar mode, player position & movers.
    // On Victory: clears bit (cid - 3) in SaveState::flags, awards boss Huffman static, and updates radar.
    void finish_encounter(EncounterOutcome outcome, WorldSim& sim, RadarMaps& radar,
                          const WorldB3D& overworld_b3d, const MoversB3D& movers_b3d);

    bool is_active() const { return active_; }
    bool uses_instanced_arena() const { return active_ && spec_ && spec_->format != ArenaB3DFormat::OverworldInPlace; }
    int active_cid() const { return (active_ && spec_) ? spec_->cid : -1; }
    const LieutenantSpec* active_spec() const { return active_ ? spec_ : nullptr; }

    const WorldB3D& arena_b3d() const { return arena_b3d_; }
    const WorldCelBank& arena_cels() const { return arena_cels_; }
    const RgbaImage* arena_floor_tex() const {
        return (active_ && arena_floor_tex_.w > 0 && !arena_floor_tex_.rgba.empty()) ? &arena_floor_tex_ : nullptr;
    }
    const std::vector<RgbaImage>& arena_prop_frames() const { return arena_prop_frames_; }
    bool is_loki_stadium() const { return active_ && spec_ && spec_->cid == 14; }
    int boss_mover_index() const { return boss_mover_idx_; }
    int ally_mover_index() const { return ally_mover_idx_; }

    // Helper for tests & verification: load any lieutenant's arena B3D + WallCels + Floor/Prop standalone.
    static bool load_arena_assets(int cid, const OperaVfs& vfs, WorldB3D& out_b3d, WorldCelBank& out_cels,
                                  RgbaImage* out_floor = nullptr, std::vector<RgbaImage>* out_prop = nullptr);

private:
    void step_boss_gimmick(MoverState& boss, WorldSim& sim, const RadarMaps& radar);

    bool active_ = false;
    const LieutenantSpec* spec_ = nullptr;
    WorldB3D arena_b3d_{};
    WorldCelBank arena_cels_{};
    RgbaImage arena_floor_tex_{};
    std::vector<RgbaImage> arena_prop_frames_;

    int boss_mover_idx_ = -1;
    int ally_mover_idx_ = -1;  // Raven during Loki encounter
    uint64_t start_tick_ = 0;
    uint64_t victory_delay_ticks_ = 0;
    bool boss_defeated_ = false;

    // Saved overworld state to restore after encounter
    float saved_ow_x_ = 0.0f;
    float saved_ow_y_ = -200.0f;
    float saved_ow_yaw_ = 90.0f;
};

}  // namespace im
