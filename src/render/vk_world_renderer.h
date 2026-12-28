#pragma once

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "game/world_sim.h"
#include "render/texture_atlas.h"
#include "render/vk_context.h"

#include <glm/glm.hpp>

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
    VkDescriptorSet desc_set = VK_NULL_HANDLE;
};

// Unified Vulkan 1.1 3D overworld renderer (shared by Desktop Flatscreen AND Quest 3 / Steam Frame Stereo VR).
// Draws:
//  1) All 8,463 B3D wall quads in 1 batched draw call (static GPU buffer + packed wall/floor atlas)
//  2) Dynamic 33x33 floor tile patch around player with animated lake frames (1 draw call)
//  3) Upright cylindrical billboards for props, trees, item spawns, and 8-view turntable rithms (1 draw call)
class VkWorldRenderer {
public:
    VkWorldRenderer() = default;
    ~VkWorldRenderer() = default;

    bool init(VkContext& vk,
              const WorldB3D& world,
              const WorldCelBank& bank,
              const FloorAssets& floor,
              const OverworldSprites& sprites);

    void shutdown(VkContext& vk);

    // Build dynamic floor & sprite vertex buffers once per rendered frame (before drawing left/right eyes).
    void prepare_frame(const WorldB3D& world,
                       const FloorAssets& floor,
                       const WorldSim& sim,
                       float alpha,
                       const glm::vec3& eye_pos_m,
                       const glm::vec3& cam_right_horiz);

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

private:
    bool create_pipeline(VkContext& vk);
    bool create_buffer(VkContext& vk, VkDeviceSize size, VkBufferUsageFlags usage,
                       VkMemoryPropertyFlags props, GpuBuffer& out, bool map = false);
    void destroy_buffer(VkContext& vk, GpuBuffer& buf);
    bool upload_atlas(VkContext& vk, const TextureAtlas& atlas, GpuTexture& out);
    void destroy_texture(VkContext& vk, GpuTexture& tex);

    void build_static_walls(VkContext& vk, const WorldB3D& world, const WorldCelBank& bank,
                            const FloorAssets& floor, const OverworldSprites& sprites);

    VkDescriptorSetLayout desc_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;

    GpuTexture wall_floor_tex_{};
    GpuTexture sprite_tex_{};

    // Atlas lookup tables
    std::unordered_map<int, AtlasRect> wall_rects_;
    std::array<AtlasRect, 15> floor_rects_{};
    std::array<AtlasRect, 4> lake_rects_{};
    std::vector<AtlasRect> static_obj_rects_;
    std::array<std::vector<AtlasRect>, 27> prop_anim_rects_{};
    std::array<std::vector<AtlasRect>, 19> char_run_rects_{};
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

    // CPU scratch vectors (reused each frame, zero heap churn)
    std::vector<WorldVertex> floor_verts_cpu_;
    std::vector<uint32_t> floor_inds_cpu_;
    std::vector<WorldVertex> sprite_verts_cpu_;
    std::vector<uint32_t> sprite_inds_cpu_;
};

}  // namespace im
