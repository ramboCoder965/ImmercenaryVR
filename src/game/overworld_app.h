#pragma once

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/char_model.h"
#include "assets/opera_vfs.h"
#include "assets/radar_maps.h"
#include "audio/audio_engine.h"
#include "game/doasys.h"
#include "game/encounters.h"
#include "game/final_encounter.h"
#include "game/shell.h"
#include "game/world_sim.h"
#include "media/cinepak_player.h"
#include "render/vk_context.h"
#include "render/vk_frontend.h"
#include "render/vk_hud.h"
#include "render/vk_world_renderer.h"

#include <string>

namespace im {

struct FrontendInput {
    bool up = false;
    bool down = false;
    bool confirm = false;
    bool back = false;
    bool next_page = false;
    bool watch_intro = false;
    int quick_num = -1;  // 1, 2, 3 for DOAsys speaker quick-select
};

// Shared Immercenary native engine controller: owns disc assets, Shell state machine,
// Front-End UI & Cinepak Theater, DOAsys Spire + Lip-Sync, 44.1 kHz Audio Engine,
// fixed-60 Hz Overworld simulation + combat, and Vulkan World/HUD/Frontend renderers.
class OverworldApp {
public:
    bool load_assets(const OperaVfs& vfs, bool start_in_overworld = true);
    bool init_gpu(VkContext& vk);
    void sync_gpu_world(VkContext& vk);
    void shutdown_gpu(VkContext& vk);

    // Advance active mode (TitleMenu / FilmTheater / Overworld / DoasysSpire / StatsScreen / BossEncounter / FinalEncounter).
    // Returns overworld interpolation alpha in [0, 1].
    float update(float dt_sec, const PlayerInput& input, const FrontendInput& fe_in = {});

    // Build per-frame visual/lighting/VR-polish options from UserSettings, active arena, and weapon recoil state.
    WorldRenderOptions build_render_options(const glm::vec3& cam_forward_m = {0.0f, 0.0f, -1.0f}) const;
    HudExtraState build_hud_extra() const;

    // Explicit transitions
    void start_new_jump(int mode = 0, bool play_opening_film = false);
    void enter_doasys_spire();
    bool enter_boss_encounter(int cid);
    bool enter_final_encounter(bool use_random_start_pos = true, int forced_form_cid = -1);
    bool start_boss_rush_entry(int index_0_to_11);
    void play_film(const std::string& vfs_path, int64_t seek_marker, ShellMode return_mode);
    void play_film_chain(const std::string& first_vfs_path, const std::string& next_vfs_path,
                         ShellMode final_return_mode);

    bool is_assets_loaded() const { return assets_loaded_; }
    bool is_gpu_ready() const { return gpu_ready_; }

    const WorldB3D& world() const { return world_; }
    const WorldB3D& active_world() const;
    const WorldCelBank& active_cel_bank() const;
    const MoversB3D& movers_b3d() const { return movers_b3d_; }
    const FloorAssets& floor() const { return floor_; }
    const OverworldSprites& sprites() const { return sprites_; }
    const CharacterModelBank& char_models() const { return char_models_; }
    const RadarMaps& radar() const { return radar_; }
    RadarMaps& radar() { return radar_; }
    const WorldSim& sim() const { return sim_; }
    WorldSim& sim() { return sim_; }
    const GameShell& shell() const { return shell_; }
    GameShell& shell() { return shell_; }
    const DoasysEngine& doasys() const { return doasys_; }
    DoasysEngine& doasys() { return doasys_; }
    const EncounterManager& encounters() const { return encounters_; }
    EncounterManager& encounters() { return encounters_; }
    const FinalEncounter& final_encounter() const { return final_encounter_; }
    FinalEncounter& final_encounter() { return final_encounter_; }
    const CinepakPlayer& film() const { return film_; }
    CinepakPlayer& film() { return film_; }
    AudioEngine& audio() { return audio_; }
    VkWorldRenderer& renderer() { return renderer_; }
    VkHud& hud() { return hud_; }
    const VkHud& hud() const { return hud_; }
    VkFrontend& frontend() { return frontend_; }

private:
    void handle_frontend_input(const FrontendInput& fe);
    void update_ambient_audio();

    const OperaVfs* vfs_ = nullptr;
    WorldB3D world_;
    MoversB3D movers_b3d_;
    WorldCelBank cel_bank_;
    FloorAssets floor_;
    OverworldSprites sprites_;
    CharacterModelBank char_models_;
    RadarMaps radar_;
    WorldSim sim_;
    GameShell shell_;
    DoasysEngine doasys_;
    EncounterManager encounters_;
    FinalEncounter final_encounter_;
    CinepakPlayer film_;
    AudioEngine audio_;

    VkWorldRenderer renderer_;
    VkHud hud_;
    VkFrontend frontend_;

    ShellMode film_return_mode_ = ShellMode::TitleMenu;
    std::string queued_next_film_;
    ShellMode queued_return_mode_ = ShellMode::TitleMenu;
    double sim_accum_ = 0.0;
    float muzzle_flash_01_ = 0.0f;
    float recoil_01_ = 0.0f;
    int boss_intro_cid_ = -1;
    float boss_intro_timer_ = 0.0f;
    float smooth_fps_ = 60.0f;
    float smooth_frame_ms_ = 16.6f;
    float step_dist_accum_ = 0.0f;
    float prev_step_x_ = 0.0f;
    float prev_step_y_ = 0.0f;
    bool step_pos_init_ = false;
    bool next_left_foot_ = true;
    bool assets_loaded_ = false;
    bool gpu_ready_ = false;
    bool geometry_dirty_ = false;
};

}  // namespace im
