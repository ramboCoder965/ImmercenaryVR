#pragma once

#include "assets/cel_assets.h"
#include "assets/font_loader.h"
#include "assets/opera_vfs.h"
#include "game/doasys.h"
#include "game/save_state.h"
#include "game/shell.h"
#include "media/cinepak_player.h"
#include "render/vk_context.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <vector>

namespace im {

// Renders Front-End screens (TitleScreen + Main Menu, Save/Load 8-slot browser,
// Stats Page 1 & 2, Cinepak Film Theater, and DOAsys Talking-Head Lip-Sync Terminal)
// onto a crisp 320x240 RGBA8 canvas, presented full-screen on Desktop or as a floating
// 2.4m x 1.8m VR Theater Screen in 6DoF stereo VR.
class VkFrontend {
public:
    static constexpr int kW = 320;
    static constexpr int kH = 240;

    bool load_assets(const OperaVfs& vfs);
    bool init_gpu(VkContext& vk);
    void shutdown_gpu(VkContext& vk);

    // Composite active non-overworld screen & upload to GPU texture
    void update_and_upload(VkContext& vk,
                           const GameShell& shell,
                           const SaveState& save,
                           const FontBank& fonts,
                           const CinepakPlayer& film,
                           const DoasysEngine& doasys);

    // Composite & upload zero-asset Missing-Disc setup panel (works even before any retail disc is loaded!)
    void update_missing_disc(VkContext& vk, const std::string& expected_path,
                             const std::string& detail = {});

    // Desktop 2D presentation (letterboxed 4:3)
    void record_draw_2d(VkCommandBuffer cb, VkExtent2D extent) const;

    // VR 6DoF Floating Theater Screen (2.4m x 1.8m at 2.6m in front of viewer)
    void record_draw_vr_theater(VkCommandBuffer cb, VkExtent2D extent,
                                const glm::mat4& view_proj) const;

    bool has_title_art() const { return !title_screen_.rgba.empty(); }
    bool has_stats_art() const { return !stats_page1_.rgba.empty() && !stats_page2_.rgba.empty(); }

private:
    struct Vertex {
        float pos[3];
        float uv[2];
        float color[4];
    };

    bool create_pipelines(VkContext& vk);
    bool create_texture_and_buffers(VkContext& vk);

    void clear(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void set_px(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void fill_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void stroke_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    void blit_scaled(const RgbaImage& img, int dx, int dy, int dw, int dh);
    void draw_builtin_text(int x, int y, const char* text, uint8_t r, uint8_t g, uint8_t b, int scale = 1);
    void upload_canvas(VkContext& vk);

    void render_title_menu(const GameShell& shell, const FontBank& fonts);
    void render_save_load(const GameShell& shell, const FontBank& fonts);
    void render_settings(const GameShell& shell, const FontBank& fonts);
    void render_boss_rush(const GameShell& shell, const FontBank& fonts);
    void render_film(const CinepakPlayer& film, const FontBank& fonts);
    void render_stats(const GameShell& shell, const SaveState& save, const FontBank& fonts);
    void render_doasys(const DoasysEngine& doasys, const SaveState& save, const FontBank& fonts);

    RgbaImage title_screen_{};
    RgbaImage stats_bg_{};
    RgbaImage stats_page1_{};
    RgbaImage stats_page2_{};
    RgbaImage lost_weapon_{};
    std::vector<RgbaImage> wpn_color_;
    std::vector<RgbaImage> wpn_bw_;

    std::vector<uint8_t> canvas_;  // kW * kH * 4 RGBA8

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
    bool gpu_ready_ = false;
};

}  // namespace im
