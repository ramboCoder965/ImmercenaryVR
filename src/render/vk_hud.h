#pragma once

#include "assets/cel_assets.h"
#include "assets/font_loader.h"
#include "assets/opera_vfs.h"
#include "assets/radar_maps.h"
#include "game/world_sim.h"
#include "render/vk_context.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <vector>

namespace im {

// Optional extra overlays for VkHud (Boss Intro Title Card & In-Game Performance HUD).
struct HudExtraState {
    int boss_intro_cid = -1;
    float boss_intro_timer = 0.0f;  // 0..3.6s (0 = inactive)
    bool show_perf_hud = false;
    float fps = 0.0f;
    float frame_ms = 0.0f;
    int active_lights = 0;
    int visual_style = 0;
    bool binaural_3d = true;
};

// Native 3DO-authentic HUD & Diegetic VR Wrist Display renderer.
// Composites D/O/A bars, rank/tier, 3 weapon slots (with decoded AllWeaponIcons CELs),
// rotating Near+Far radar (NearHUD.Maps + FarHUD.Maps), warning banners, and Pause Menu
// (DrawPauseRow 0x024adc) into a crisp 320x240 RGBA8 canvas, then renders:
//   - On Desktop: 2D full-viewport alpha-blended HUD overlay
//   - In VR: 3D diegetic wrist display mounted on the off-hand controller + floating visor when paused
class VkHud {
public:
    static constexpr int kHudW = 320;
    static constexpr int kHudH = 240;

    bool load_assets(const OperaVfs& vfs);
    bool init_gpu(VkContext& vk);
    void shutdown_gpu(VkContext& vk);

    // Redraw the 320x240 HUD canvas from live sim/radar state and upload to GPU texture.
    void update_and_upload(VkContext& vk, const WorldSim& sim, const RadarMaps& radar,
                           float alpha, bool vr_mode, const HudExtraState* extra = nullptr);

    // Record 2D screen-space HUD draw (Desktop flatscreen, depth test OFF).
    void record_draw_2d(VkCommandBuffer cb, VkExtent2D extent) const;

    // Record 3D diegetic off-hand wrist display (VR stereo eyes, depth test ON).
    void record_draw_vr_wrist(VkCommandBuffer cb, VkExtent2D extent,
                              const glm::mat4& view_proj,
                              const glm::vec3& wrist_hand_pos_m,
                              const glm::quat& wrist_hand_rot,
                              bool left_handed = false) const;

    // Record optional floating VR visor (shown when paused).
    void record_draw_vr_visor(VkCommandBuffer cb, VkExtent2D extent,
                              const glm::mat4& view_proj,
                              const glm::vec3& eye_pos_m,
                              const glm::quat& eye_rot,
                              const WorldSim& sim) const;

    // Record peripheral VR/Desktop eye effects (motion comfort vignette, crimson hit flash, low-D pulse, nuke flash).
    void record_draw_eye_effects(VkCommandBuffer cb, VkExtent2D extent,
                                 const WorldSim& sim, float vignette_alpha, float time_sec) const;

    const FontBank& fonts() const { return fonts_; }
    const std::vector<RgbaImage>& weapon_icons() const { return weapon_icons_; }

private:
    struct HudVertex {
        float pos[3];
        float uv[2];
        float color[4];
    };

    bool create_pipelines(VkContext& vk);
    bool create_texture_and_buffers(VkContext& vk);
    void render_canvas(const WorldSim& sim, const RadarMaps& radar, float alpha, bool vr_mode,
                       const HudExtraState* extra);
    void draw_boss_intro_card(int boss_cid, float timer_sec);
    void draw_perf_overlay(const HudExtraState& extra);

    // Software canvas drawing primitives
    void clear_canvas(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void fill_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void stroke_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void set_px(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void blit_image(const RgbaImage& img, int dx, int dy, int max_w, int max_h);
    void draw_radar(const WorldSim& sim, const RadarMaps& radar, float alpha,
                    int cx, int cy, int radius, float units_per_px);
    void draw_pause_menu(const WorldSim& sim);

    FontBank fonts_{};
    std::vector<RgbaImage> weapon_icons_;
    std::vector<uint8_t> canvas_;  // kHudW * kHudH * 4 RGBA8

    VkDescriptorSetLayout desc_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_2d_ = VK_NULL_HANDLE;
    VkPipeline pipeline_3d_ = VK_NULL_HANDLE;

    VkImage tex_image_ = VK_NULL_HANDLE;
    VkDeviceMemory tex_memory_ = VK_NULL_HANDLE;
    VkImageView tex_view_ = VK_NULL_HANDLE;
    VkDescriptorSet desc_set_ = VK_NULL_HANDLE;

    VkBuffer staging_buf_ = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem_ = VK_NULL_HANDLE;
    void* staging_mapped_ = nullptr;

    VkBuffer quad_vb_ = VK_NULL_HANDLE;
    VkDeviceMemory quad_vb_mem_ = VK_NULL_HANDLE;

    // Peripheral feathered vignette / flash overlay resources
    VkImage fx_tex_image_ = VK_NULL_HANDLE;
    VkDeviceMemory fx_tex_memory_ = VK_NULL_HANDLE;
    VkImageView fx_tex_view_ = VK_NULL_HANDLE;
    VkDescriptorSet fx_desc_set_ = VK_NULL_HANDLE;
    VkBuffer fx_quad_vb_ = VK_NULL_HANDLE;
    VkDeviceMemory fx_quad_vb_mem_ = VK_NULL_HANDLE;
    void* fx_quad_mapped_ = nullptr;
    bool boss_intro_active_ = false;
    bool gpu_ready_ = false;
};

}  // namespace im
