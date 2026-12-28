#pragma once

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/opera_vfs.h"
#include "assets/radar_maps.h"
#include "game/world_sim.h"
#include "render/vk_context.h"
#include "render/vk_world_renderer.h"

namespace im {

// Shared Phase 1 overworld controller: loads all disc assets natively, steps fixed-60 Hz simulation,
// and drives the Vulkan 3D renderer for Desktop Flatscreen, PCVR, Quest 3, and Steam Frame.
class OverworldApp {
public:
    bool load_assets(const OperaVfs& vfs);
    bool init_gpu(VkContext& vk);
    void shutdown_gpu(VkContext& vk);

    // Advance fixed-60 Hz simulation by dt_sec and return interpolation alpha in [0, 1].
    float update(float dt_sec, const PlayerInput& input);

    bool is_assets_loaded() const { return assets_loaded_; }
    bool is_gpu_ready() const { return gpu_ready_; }

    const WorldB3D& world() const { return world_; }
    const MoversB3D& movers_b3d() const { return movers_b3d_; }
    const FloorAssets& floor() const { return floor_; }
    const RadarMaps& radar() const { return radar_; }
    RadarMaps& radar() { return radar_; }
    const WorldSim& sim() const { return sim_; }
    WorldSim& sim() { return sim_; }
    VkWorldRenderer& renderer() { return renderer_; }

private:
    WorldB3D world_;
    MoversB3D movers_b3d_;
    WorldCelBank cel_bank_;
    FloorAssets floor_;
    OverworldSprites sprites_;
    RadarMaps radar_;
    WorldSim sim_;
    VkWorldRenderer renderer_;

    double sim_accum_ = 0.0;
    bool assets_loaded_ = false;
    bool gpu_ready_ = false;
};

}  // namespace im
