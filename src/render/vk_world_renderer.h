#pragma once

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/char_model.h"
#include "core/settings.h"
#include "game/world_sim.h"
#include "render/texture_atlas.h"
#include "render/vk_context.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace im {

struct WorldVertex {
    float pos[3];
    float uv[2];
    float shade;
    float bright;
};

struct FxVertex {
    float pos[3];
    float color[4];
};

struct GpuBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize size = 0;
};

struct GpuTexture {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet desc_set_linear = VK_NULL_HANDLE;
    VkDescriptorSet desc_set_nearest = VK_NULL_HANDLE;
};

// Toggleable visual, lighting, and VR weapon polish options passed per frame.
struct WorldRenderOptions {
    VisualStyle visual_style = VisualStyle::Enhanced;
    bool dynamic_lighting = true;
    bool wrist_flashlight = true;
    bool ambient_particles = true;
    bool crisp_textures = false;
    int sky_time_mode = 0;          // 0=Auto, 1=Cyber-Midnight, 2=Neon Dusk, 3=Electric Dawn
    int character_mode = 2;         // 0=Classic 2D, 1=2.5D Depth Relief, 2=3D Rigged Models (auto-fallback)
    bool damage_popups = true;      // 3D floating damage numbers & Rank-Up popups
    bool weapon_wheel_open = false; // Physical 3D radial weapon wheel open
    int weapon_wheel_hover = -1;    // 0..7 highlighted wedge index
    int active_boss_cid = -1;       // 6..14 = Lieutenant boss arena, 16..18 = Perfect One, -1 = overworld
    float muzzle_flash_01 = 0.0f;   // 0..1 decays after weapon fire
    float recoil_01 = 0.0f;         // 0..1 visual cyber-arm kickback
    glm::vec3 cam_forward_m{0.0f, 0.0f, -1.0f};
};

// Optional 6DoF VR hand poses in Vulkan world meters (x=East, y=Up, z=South).
struct VrHandVisual {
    bool left_handed = false;  // false = right hand aims & left hand holds wrist HUD; true = mirrored
    bool right_valid = false;
    glm::vec3 right_pos_m{0.0f};
    glm::quat right_rot{1.0f, 0.0f, 0.0f, 0.0f};
    float laser_length_m = 25.0f;

    bool left_valid = false;
    glm::vec3 left_pos_m{0.0f};
    glm::quat left_rot{1.0f, 0.0f, 0.0f, 0.0f};
};

// Unified Vulkan 1.1 3D overworld renderer (shared by Desktop Flatscreen AND Quest 3 / Steam Frame Stereo VR).
// Draws:
//  1) All 8,463 B3D wall quads in 1 batched draw call (static GPU buffer + packed wall/floor atlas)
//  2) Dynamic 35x35 floor tile patch around player with animated lake frames (1 draw call)
//  3) Upright cylindrical billboards for props, trees, item spawns, and 8-view turntable rithms (1 draw call)
//  4) Alpha-blended 3D FX: energy bolts/beams, AoE explosions, Huffman static drops, weapon pickups, VR cyber-arm & laser
class VkWorldRenderer {
public:
    VkWorldRenderer() = default;
    ~VkWorldRenderer() = default;

    bool init(VkContext& vk,
              const WorldB3D& world,
              const WorldCelBank& bank,
              const FloorAssets& floor,
              const OverworldSprites& sprites);

    // Optional: upload packed 3D rigged character model atlas & dynamic skinning buffers.
    void load_character_models(VkContext& vk, const CharacterModelBank& models);

    // Hot-swap active arena walls & wall texture atlas (Overworld <-> Boss Arena <-> P1E) without leaking Vulkan memory.
    bool reload_world_geometry(VkContext& vk,
                               const WorldB3D& world,
                               const WorldCelBank& bank,
                               const FloorAssets& floor,
                               const RgbaImage* override_floor_tex = nullptr,
                               bool use_stadium_cloud = false,
                               const std::vector<RgbaImage>* arena_prop_frames = nullptr);

    void shutdown(VkContext& vk);

    // Build dynamic floor, sprite & 3D FX vertex buffers + Lighting UBO once per rendered frame.
    void prepare_frame(const WorldB3D& world,
                       const FloorAssets& floor,
                       const WorldSim& sim,
                       float alpha,
                       const glm::vec3& eye_pos_m,
                       const glm::vec3& cam_right_horiz,
                       const VrHandVisual* vr_hands = nullptr,
                       const WorldRenderOptions* opts = nullptr);

    // Record 3D draw commands into an active render pass (works for both desktop & each XR eye).
    void record_draw(VkCommandBuffer cb,
                     VkExtent2D extent,
                     const glm::mat4& view_proj,
                     const glm::vec3& eye_pos_m,
                     const WorldSim& sim) const;

    // Helper: convert Immercenary world units (x=East, y=North, z=Up) -> Vulkan/XR meters (x=East, y=Up, z=South).
    static glm::vec3 world_to_vk(float wx, float wy, float wz) {
        constexpr float s = WorldSim::kWorldToMeters;
        return {wx * s, wz * s, -wy * s};
    }

    // Inverse helper: Vulkan/XR meters (x=East, y=Up, z=South) -> Immercenary world units (x=East, y=North, z=Up).
    static glm::vec3 vk_to_world(const glm::vec3& p) {
        constexpr float inv = 1.0f / WorldSim::kWorldToMeters;
        return {p.x * inv, -p.z * inv, p.y * inv};
    }

    static glm::vec3 vk_dir_to_world(const glm::vec3& d) {
        return {d.x, -d.z, d.y};
    }

    int last_light_count() const { return last_light_count_; }
    int last_shadow_count() const { return last_shadow_count_; }

private:
    bool create_pipeline(VkContext& vk);
    bool create_fx_pipeline(VkContext& vk);
    bool create_buffer(VkContext& vk, VkDeviceSize size, VkBufferUsageFlags usage,
                       VkMemoryPropertyFlags props, GpuBuffer& out, bool map = false);
    void destroy_buffer(VkContext& vk, GpuBuffer& buf);
    bool upload_atlas(VkContext& vk, const TextureAtlas& atlas, GpuTexture& out);
    void destroy_texture(VkContext& vk, GpuTexture& tex, bool keep_desc_set = false);

    void rebuild_wall_atlas_and_mesh(VkContext& vk, const WorldB3D& world, const WorldCelBank& bank,
                                     const FloorAssets& floor, const RgbaImage* override_floor_tex = nullptr,
                                     bool use_stadium_cloud = false,
                                     const std::vector<RgbaImage>* arena_prop_frames = nullptr);
    void build_static_walls(VkContext& vk, const WorldB3D& world, const WorldCelBank& bank,
                            const FloorAssets& floor, const OverworldSprites& sprites);
    void build_lighting_ubo(const WorldB3D& world, const WorldSim& sim, float alpha,
                            const glm::vec3& eye_pos_m, const VrHandVisual* vr_hands,
                            const WorldRenderOptions& opts);
    void build_fx_geometry(const WorldB3D& world, const FloorAssets& floor, const WorldSim& sim, float alpha,
                           const VrHandVisual* vr_hands, const WorldRenderOptions& opts);

    VkDescriptorSetLayout desc_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;
    VkSampler sampler_linear_ = VK_NULL_HANDLE;
    VkSampler sampler_nearest_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;

    VkPipelineLayout fx_pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline fx_pipeline_ = VK_NULL_HANDLE;

    GpuBuffer lighting_ubo_{};
    bool use_crisp_textures_ = false;
    int last_character_mode_ = 2;
    float last_time_sec_ = 0.0f;
    int last_light_count_ = 0;
    int last_shadow_count_ = 0;

    GpuTexture wall_floor_tex_{};
    GpuTexture sprite_tex_{};
    GpuTexture char3d_tex_{};
    const CharacterModelBank* char_models_ = nullptr;
    std::array<AtlasRect, CharacterModelBank::kNumChars> char3d_rects_{};

    // Atlas lookup tables
    std::unordered_map<int, AtlasRect> wall_rects_;
    std::array<AtlasRect, 15> floor_rects_{};
    std::array<AtlasRect, 4> lake_rects_{};
    AtlasRect override_floor_rect_{};
    AtlasRect cloud_rect_{};
    AtlasRect stadium_cloud_rect_{};
    bool use_stadium_cloud_ = false;
    std::vector<AtlasRect> arena_prop_rects_;
    uint32_t arena_prop_index_start_ = 0;
    uint32_t arena_prop_index_count_ = 0;
    std::vector<AtlasRect> static_obj_rects_;
    std::array<std::vector<AtlasRect>, 27> prop_anim_rects_{};
    std::array<std::vector<AtlasRect>, 19> char_run_rects_{};
    std::array<std::vector<AtlasRect>, 19> char_stand_rects_{};
    std::array<std::vector<AtlasRect>, 19> char_hit_rects_{};
    std::array<std::vector<AtlasRect>, 19> char_strike_rects_{};
    std::array<std::vector<AtlasRect>, 19> char_special_rects_{};
    AtlasRect fallback_rect_{};

    // Static walls GPU buffers
    GpuBuffer wall_vb_{};
    GpuBuffer wall_ib_{};
    uint32_t wall_index_count_ = 0;

    // Dynamic floor GPU buffers (host-visible mapped)
    GpuBuffer floor_vb_{};
    GpuBuffer floor_ib_{};
    uint32_t floor_index_count_ = 0;

    // Dynamic sprite GPU buffers (host-visible mapped)
    GpuBuffer sprite_vb_{};
    GpuBuffer sprite_ib_{};
    uint32_t sprite_index_count_ = 0;

    // Dynamic 3D skinned character GPU buffers (host-visible mapped)
    GpuBuffer char3d_vb_{};
    GpuBuffer char3d_ib_{};
    uint32_t char3d_index_count_ = 0;

    // Dynamic 3D FX GPU buffers (bolts, beams, explosions, Huffmans, weapon pickups, VR cyber-arm & laser)
    GpuBuffer fx_vb_{};
    GpuBuffer fx_ib_{};
    uint32_t fx_index_count_ = 0;

    // CPU scratch vectors (reused each frame, zero heap churn)
    std::vector<WorldVertex> floor_verts_cpu_;
    std::vector<uint32_t> floor_inds_cpu_;
    std::vector<WorldVertex> sprite_verts_cpu_;
    std::vector<uint32_t> sprite_inds_cpu_;
    std::vector<WorldVertex> char3d_verts_cpu_;
    std::vector<uint32_t> char3d_inds_cpu_;
    std::vector<FxVertex> fx_verts_cpu_;
    std::vector<uint32_t> fx_inds_cpu_;
};

}  // namespace im
