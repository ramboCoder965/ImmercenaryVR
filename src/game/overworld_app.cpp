#include "game/overworld_app.h"
#include "core/log.h"

#include <algorithm>

namespace im {

bool OverworldApp::load_assets(const OperaVfs& vfs) {
    if (!world_.load(vfs)) return false;
    if (!movers_b3d_.load(vfs)) return false;
    if (!cel_bank_.load(vfs)) return false;
    if (!floor_.load(vfs)) return false;
    if (!sprites_.load(vfs)) return false;
    if (!radar_.load(vfs, world_.min_x, world_.max_x, world_.min_y, world_.max_y)) return false;

    sim_.init(world_, movers_b3d_, floor_, radar_, 1);
    sim_accum_ = 0.0;
    assets_loaded_ = true;
    IM_LOGI("OverworldApp: all native disc assets loaded cleanly.");
    return true;
}

bool OverworldApp::init_gpu(VkContext& vk) {
    if (!assets_loaded_) return false;
    if (!renderer_.init(vk, world_, cel_bank_, floor_, sprites_)) return false;
    gpu_ready_ = true;
    return true;
}

void OverworldApp::shutdown_gpu(VkContext& vk) {
    if (gpu_ready_) {
        renderer_.shutdown(vk);
        gpu_ready_ = false;
    }
}

float OverworldApp::update(float dt_sec, const PlayerInput& input) {
    if (!assets_loaded_) return 0.0f;
    dt_sec = std::clamp(dt_sec, 0.0f, 0.1f);
    sim_accum_ += static_cast<double>(dt_sec);

    PlayerInput step_in = input;
    int steps = 0;
    while (sim_accum_ >= static_cast<double>(WorldSim::kTickDt) && steps < 6) {
        sim_.step_tick(step_in, floor_, radar_);
        step_in.snap_yaw_deg = 0.0f;  // consume snap turn only once
        sim_accum_ -= static_cast<double>(WorldSim::kTickDt);
        ++steps;
    }
    return static_cast<float>(std::clamp(sim_accum_ / static_cast<double>(WorldSim::kTickDt), 0.0, 1.0));
}

}  // namespace im
