#include "render/vk_world_renderer.h"
#include "core/log.h"
#include "render/shaders_spv.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace im {

namespace {

struct PushConstants {
    glm::mat4 view_proj;
    glm::vec4 eye_pos_fog_end;
    glm::vec4 fog_color_start;
    glm::vec4 flags;
};

struct PointLightGpu {
    glm::vec4 pos_radius;   // xyz = world pos (m), w = radius (m)
    glm::vec4 color_int;    // rgb = color, w = intensity
};

struct LightingUboGpu {
    glm::vec4 style_params;     // x = style (0..2), y = dyn_light (0/1), z = light_count, w = shadow_count
    glm::vec4 ambient_mood;     // rgb = mood tint, w = mood strength
    glm::vec4 spot_pos_range;   // xyz = flashlight pos, w = range (0 = off)
    glm::vec4 spot_dir_cos;     // xyz = flashlight dir, w = outer cos
    glm::vec4 spot_color_inner; // rgb = flashlight color, w = inner cos
    PointLightGpu lights[16];
    glm::vec4 shadows[24];      // xyz = shadow caster pos, w = radius (m)
};
static_assert(sizeof(LightingUboGpu) == 976, "LightingUboGpu must match std140 layout");

struct FxPushConstants {
    glm::mat4 view_proj;
};

constexpr size_t kMaxFloorQuads = 41 * 41 + 32;  // 35x35 floor patch + 24-segment 360-deg VR sky ring
constexpr size_t kMaxSpriteQuads = 2048;
constexpr size_t kMaxChar3DVerts = 65536;
constexpr size_t kMaxChar3DInds = 196608;
constexpr size_t kMaxFxVerts = 24576;
constexpr size_t kMaxFxInds = 49152;

// 6 characters store 5 views (0..4) and mirror views 5,6,7 onto 3,2,1 (docs/24, docs/25).
bool char_mirrors_views(int cid) {
    return cid == 0 || cid == 1 || cid == 2 || cid == 3 || cid == 4 || cid == 5;
}

float wall_shade_from_angle(int8_t angle) {
    float rad = static_cast<float>(angle) * (3.14159265f / 128.0f);
    float d = 0.5f * std::cos(rad - 0.7f) + 0.5f;
    return 0.72f + 0.28f * d;
}

glm::vec4 weapon_fx_color(int weapon_id, bool from_player) {
    if (!from_player) return {1.0f, 0.22f, 0.15f, 0.92f};  // hostile crimson bolt
    switch (weapon_id) {
        case WPN_BOOMERANG: return {1.0f, 0.85f, 0.15f, 0.95f};
        case WPN_HEX:       return {1.0f, 0.20f, 0.95f, 0.95f};
        case WPN_NUKE:      return {1.0f, 0.55f, 0.10f, 0.98f};
        case WPN_STUNYA:    return {0.25f, 0.55f, 1.0f, 0.95f};
        case WPN_PUSHYA:    return {0.20f, 1.0f, 0.45f, 0.80f};
        case WPN_ICE:       return {0.55f, 0.92f, 1.0f, 0.92f};
        case WPN_OFA:       return {0.85f, 0.35f, 1.0f, 0.95f};
        case WPN_SWITCHYA:  return {0.15f, 1.0f, 0.85f, 0.95f};
        default:            return {0.20f, 0.95f, 1.0f, 0.95f};  // standard cyan laser
    }
}

}  // namespace

bool VkWorldRenderer::create_buffer(VkContext& vk, VkDeviceSize size, VkBufferUsageFlags usage,
                                    VkMemoryPropertyFlags props, GpuBuffer& out, bool map) {
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(vk.device(), &bci, nullptr, &out.buffer) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(vk.device(), out.buffer, &req);

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.find_memory_type(req.memoryTypeBits, props);
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &out.memory) != VK_SUCCESS) {
        destroy_buffer(vk, out);
        return false;
    }
    vkBindBufferMemory(vk.device(), out.buffer, out.memory, 0);
    out.size = size;
    if (map) {
        vkMapMemory(vk.device(), out.memory, 0, size, 0, &out.mapped);
    }
    return true;
}

void VkWorldRenderer::destroy_buffer(VkContext& vk, GpuBuffer& buf) {
    if (buf.mapped && buf.memory != VK_NULL_HANDLE) {
        vkUnmapMemory(vk.device(), buf.memory);
        buf.mapped = nullptr;
    }
    if (buf.buffer != VK_NULL_HANDLE) vkDestroyBuffer(vk.device(), buf.buffer, nullptr);
    if (buf.memory != VK_NULL_HANDLE) vkFreeMemory(vk.device(), buf.memory, nullptr);
    buf = {};
}

bool VkWorldRenderer::upload_atlas(VkContext& vk, const TextureAtlas& atlas, GpuTexture& out) {
    VkDeviceSize byte_size = static_cast<VkDeviceSize>(atlas.pixels().size());
    GpuBuffer staging{};
    if (!create_buffer(vk, byte_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       staging, true)) {
        return false;
    }
    std::memcpy(staging.mapped, atlas.pixels().data(), static_cast<size_t>(byte_size));

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_SRGB;
    ici.extent = {static_cast<uint32_t>(atlas.width()), static_cast<uint32_t>(atlas.height()), 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(vk.device(), &ici, nullptr, &out.image) != VK_SUCCESS) {
        destroy_buffer(vk, staging);
        return false;
    }

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(vk.device(), out.image, &req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &out.memory) != VK_SUCCESS) {
        destroy_buffer(vk, staging);
        destroy_texture(vk, out);
        return false;
    }
    vkBindImageMemory(vk.device(), out.image, out.memory, 0);

    bool copied = vk.submit_oneshot([&](VkCommandBuffer cb) {
        VkImageMemoryBarrier to_dst{};
        to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.image = out.image;
        to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_dst);

        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {static_cast<uint32_t>(atlas.width()), static_cast<uint32_t>(atlas.height()), 1};
        vkCmdCopyBufferToImage(cb, staging.buffer, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

        VkImageMemoryBarrier to_shader{};
        to_shader.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_shader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_shader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to_shader.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_shader.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_shader.image = out.image;
        to_shader.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        to_shader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_shader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_shader);
    });
    destroy_buffer(vk, staging);
    if (!copied) {
        destroy_texture(vk, out);
        return false;
    }

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = out.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_SRGB;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(vk.device(), &ivci, nullptr, &out.view) != VK_SUCCESS) {
        destroy_texture(vk, out);
        return false;
    }

    auto alloc_and_update = [&](VkDescriptorSet& ds, VkSampler samp) -> bool {
        if (ds == VK_NULL_HANDLE) {
            VkDescriptorSetAllocateInfo dsai{};
            dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            dsai.descriptorPool = desc_pool_;
            dsai.descriptorSetCount = 1;
            dsai.pSetLayouts = &desc_layout_;
            if (vkAllocateDescriptorSets(vk.device(), &dsai, &ds) != VK_SUCCESS) {
                return false;
            }
        }
        VkDescriptorImageInfo dii{};
        dii.sampler = samp;
        dii.imageView = out.view;
        dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkDescriptorBufferInfo dbi{};
        dbi.buffer = lighting_ubo_.buffer;
        dbi.offset = 0;
        dbi.range = sizeof(LightingUboGpu);

        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = ds;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &dii;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = ds;
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[1].pBufferInfo = &dbi;

        vkUpdateDescriptorSets(vk.device(), 2, writes, 0, nullptr);
        return true;
    };

    if (!alloc_and_update(out.desc_set_linear, sampler_linear_) ||
        !alloc_and_update(out.desc_set_nearest, sampler_nearest_)) {
        destroy_texture(vk, out);
        return false;
    }
    return true;
}

void VkWorldRenderer::destroy_texture(VkContext& vk, GpuTexture& tex, bool keep_desc_set) {
    VkDescriptorSet saved_lin = keep_desc_set ? tex.desc_set_linear : VK_NULL_HANDLE;
    VkDescriptorSet saved_near = keep_desc_set ? tex.desc_set_nearest : VK_NULL_HANDLE;
    if (tex.view != VK_NULL_HANDLE) vkDestroyImageView(vk.device(), tex.view, nullptr);
    if (tex.image != VK_NULL_HANDLE) vkDestroyImage(vk.device(), tex.image, nullptr);
    if (tex.memory != VK_NULL_HANDLE) vkFreeMemory(vk.device(), tex.memory, nullptr);
    tex = {};
    tex.desc_set_linear = saved_lin;
    tex.desc_set_nearest = saved_near;
}

bool VkWorldRenderer::create_pipeline(VkContext& vk) {
    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo dslci{};
    dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dslci.bindingCount = 2;
    dslci.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(vk.device(), &dslci, nullptr, &desc_layout_) != VK_SUCCESS) return false;

    VkDescriptorPoolSize pool_sizes[2]{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8},
    };
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 8;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = pool_sizes;
    if (vkCreateDescriptorPool(vk.device(), &dpci, nullptr, &desc_pool_) != VK_SUCCESS) return false;

    if (!create_buffer(vk, sizeof(LightingUboGpu), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       lighting_ubo_, true)) {
        return false;
    }
    LightingUboGpu init_ubo{};
    init_ubo.ambient_mood = {1.0f, 1.0f, 1.0f, 0.0f};
    std::memcpy(lighting_ubo_.mapped, &init_ubo, sizeof(init_ubo));

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(vk.device(), &sci, nullptr, &sampler_linear_) != VK_SUCCESS) return false;

    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_NEAREST;
    if (vkCreateSampler(vk.device(), &sci, nullptr, &sampler_nearest_) != VK_SUCCESS) return false;

    VkPushConstantRange pcr{};
    pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pcr.offset = 0;
    pcr.size = sizeof(PushConstants);

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &desc_layout_;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(vk.device(), &plci, nullptr, &pipeline_layout_) != VK_SUCCESS) return false;

    auto make_shader = [&](const uint32_t* code, size_t bytes) -> VkShaderModule {
        VkShaderModuleCreateInfo smci{};
        smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.codeSize = bytes;
        smci.pCode = code;
        VkShaderModule mod = VK_NULL_HANDLE;
        vkCreateShaderModule(vk.device(), &smci, nullptr, &mod);
        return mod;
    };

    VkShaderModule vert_mod = make_shader(kWorldVertSpv, sizeof(kWorldVertSpv));
    VkShaderModule frag_mod = make_shader(kWorldFragSpv, sizeof(kWorldFragSpv));
    if (!vert_mod || !frag_mod) return false;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert_mod;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag_mod;
    stages[1].pName = "main";

    VkVertexInputBindingDescription vbind{0, sizeof(WorldVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 3> vattrs{{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(WorldVertex, pos)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(WorldVertex, uv)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(WorldVertex, shade)},
    }};

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vbind;
    vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(vattrs.size());
    vi.pVertexAttributeDescriptions = vattrs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS;

    VkPipelineColorBlendAttachmentState cb_att{};
    cb_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    cb_att.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cb_att;

    const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pDepthStencilState = &ds;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = pipeline_layout_;
    gpci.renderPass = vk.render_pass();
    gpci.subpass = 0;

    VkResult res = vkCreateGraphicsPipelines(vk.device(), VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeline_);
    vkDestroyShaderModule(vk.device(), vert_mod, nullptr);
    vkDestroyShaderModule(vk.device(), frag_mod, nullptr);
    if (res != VK_SUCCESS) {
        IM_LOGE("vkCreateGraphicsPipelines (world) failed: %d", static_cast<int>(res));
        return false;
    }
    return true;
}

bool VkWorldRenderer::create_fx_pipeline(VkContext& vk) {
    VkPushConstantRange pcr{};
    pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pcr.offset = 0;
    pcr.size = sizeof(FxPushConstants);

    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(vk.device(), &plci, nullptr, &fx_pipeline_layout_) != VK_SUCCESS) return false;

    auto make_shader = [&](const uint32_t* code, size_t bytes) -> VkShaderModule {
        VkShaderModuleCreateInfo smci{};
        smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.codeSize = bytes;
        smci.pCode = code;
        VkShaderModule mod = VK_NULL_HANDLE;
        vkCreateShaderModule(vk.device(), &smci, nullptr, &mod);
        return mod;
    };

    VkShaderModule vert_mod = make_shader(kFxVertSpv, sizeof(kFxVertSpv));
    VkShaderModule frag_mod = make_shader(kFxFragSpv, sizeof(kFxFragSpv));
    if (!vert_mod || !frag_mod) return false;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert_mod;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag_mod;
    stages[1].pName = "main";

    VkVertexInputBindingDescription vbind{0, sizeof(FxVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 2> vattrs{{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(FxVertex, pos)},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(FxVertex, color)},
    }};

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vbind;
    vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(vattrs.size());
    vi.pVertexAttributeDescriptions = vattrs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS;

    VkPipelineColorBlendAttachmentState cb_att{};
    cb_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    cb_att.blendEnable = VK_TRUE;
    cb_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cb_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cb_att.colorBlendOp = VK_BLEND_OP_ADD;
    cb_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cb_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cb_att.alphaBlendOp = VK_BLEND_OP_ADD;

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cb_att;

    const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pDepthStencilState = &ds;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = fx_pipeline_layout_;
    gpci.renderPass = vk.render_pass();
    gpci.subpass = 0;

    VkResult res = vkCreateGraphicsPipelines(vk.device(), VK_NULL_HANDLE, 1, &gpci, nullptr, &fx_pipeline_);
    vkDestroyShaderModule(vk.device(), vert_mod, nullptr);
    vkDestroyShaderModule(vk.device(), frag_mod, nullptr);
    if (res != VK_SUCCESS) {
        IM_LOGE("vkCreateGraphicsPipelines (fx) failed: %d", static_cast<int>(res));
        return false;
    }
    return true;
}

void VkWorldRenderer::rebuild_wall_atlas_and_mesh(VkContext& vk, const WorldB3D& world,
                                                  const WorldCelBank& bank, const FloorAssets& floor,
                                                  const RgbaImage* override_floor_tex,
                                                  bool use_stadium_cloud,
                                                  const std::vector<RgbaImage>* arena_prop_frames) {
    wall_rects_.clear();
    wall_index_count_ = 0;
    override_floor_rect_ = {};
    cloud_rect_ = {};
    stadium_cloud_rect_ = {};
    arena_prop_rects_.clear();
    arena_prop_index_start_ = 0;
    arena_prop_index_count_ = 0;
    use_stadium_cloud_ = use_stadium_cloud;

    TextureAtlas wf_atlas(4096, 4096);
    fallback_rect_ = wf_atlas.add_solid(120, 128, 145, 255);

    for (int i = 0; i < 15; ++i) {
        floor_rects_[static_cast<size_t>(i)] = wf_atlas.add(floor.near_tiles[static_cast<size_t>(i)]);
    }
    for (int i = 0; i < 4; ++i) {
        lake_rects_[static_cast<size_t>(i)] = wf_atlas.add(floor.lake_frames[static_cast<size_t>(i)]);
    }
    if (override_floor_tex && override_floor_tex->w > 0 && !override_floor_tex->rgba.empty()) {
        override_floor_rect_ = wf_atlas.add(*override_floor_tex);
    }
    if (floor.long_cloud.w > 0 && !floor.long_cloud.rgba.empty()) {
        cloud_rect_ = wf_atlas.add(floor.long_cloud);
    }
    if (floor.stadium_cloud.w > 0 && !floor.stadium_cloud.rgba.empty()) {
        stadium_cloud_rect_ = wf_atlas.add(floor.stadium_cloud);
    }
    if (arena_prop_frames && !arena_prop_frames->empty()) {
        size_t step = (arena_prop_frames->size() > 12) ? (arena_prop_frames->size() / 12) : 1;
        for (size_t i = 0; i < arena_prop_frames->size(); i += step) {
            AtlasRect r = wf_atlas.add((*arena_prop_frames)[i]);
            if (r.valid) arena_prop_rects_.push_back(r);
        }
    }

    std::set<int> needed_ids;
    for (const auto& q : world.quads) {
        if (q.tex_id >= 0) needed_ids.insert(q.tex_id);
    }
    for (const auto& it : world.items) {
        if (it.from_bank && it.oid >= 0) needed_ids.insert(it.oid);
    }

    struct DecodedTex { int id; RgbaImage img; };
    std::vector<DecodedTex> wall_imgs;
    wall_imgs.reserve(needed_ids.size());
    for (int id : needed_ids) {
        RgbaImage img;
        if (bank.decode_wall_tex(id, img)) {
            wall_imgs.push_back({id, std::move(img)});
        }
    }
    std::sort(wall_imgs.begin(), wall_imgs.end(),
              [](const DecodedTex& a, const DecodedTex& b) { return a.img.h > b.img.h; });

    int packed_walls = 0;
    for (const auto& dt : wall_imgs) {
        AtlasRect r = wf_atlas.add(dt.img);
        if (r.valid) {
            wall_rects_[dt.id] = r;
            ++packed_walls;
        }
    }
    IM_LOGI("Packed %d/%zu unique wall/bank textures + 19 floor tiles into 4096x4096 atlas",
            packed_walls, wall_imgs.size());
    upload_atlas(vk, wf_atlas, wall_floor_tex_);

    std::vector<WorldVertex> verts;
    std::vector<uint32_t> inds;
    verts.reserve(world.quads.size() * 4);
    inds.reserve(world.quads.size() * 6);

    for (const auto& q : world.quads) {
        auto it = wall_rects_.find(q.tex_id);
        const AtlasRect& r = (it != wall_rects_.end() && it->second.valid) ? it->second : fallback_rect_;

        const float uvs[4][2] = {
            {r.u1, r.v0},
            {r.u0, r.v0},
            {r.u0, r.v1},
            {r.u1, r.v1},
        };
        float shade = wall_shade_from_angle(q.angle);
        uint32_t base = static_cast<uint32_t>(verts.size());
        for (int c = 0; c < 4; ++c) {
            glm::vec3 p = world_to_vk(q.v[c][0], q.v[c][1], q.v[c][2]);
            verts.push_back({{p.x, p.y, p.z}, {uvs[c][0], uvs[c][1]}, shade, 0.0f});
        }
        inds.push_back(base + 0);
        inds.push_back(base + 1);
        inds.push_back(base + 2);
        inds.push_back(base + 0);
        inds.push_back(base + 2);
        inds.push_back(base + 3);
    }

    wall_index_count_ = static_cast<uint32_t>(inds.size());
    if (wall_index_count_ > 0) {
        VkDeviceSize vb_sz = verts.size() * sizeof(WorldVertex);
        VkDeviceSize ib_sz = inds.size() * sizeof(uint32_t);
        create_buffer(vk, vb_sz, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      wall_vb_, true);
        std::memcpy(wall_vb_.mapped, verts.data(), static_cast<size_t>(vb_sz));
        create_buffer(vk, ib_sz, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      wall_ib_, true);
        std::memcpy(wall_ib_.mapped, inds.data(), static_cast<size_t>(ib_sz));
    }
    IM_LOGI("VkWorldRenderer: built static arena/city mesh (%zu verts, %u indices)", verts.size(), wall_index_count_);
}

bool VkWorldRenderer::reload_world_geometry(VkContext& vk,
                                            const WorldB3D& world,
                                            const WorldCelBank& bank,
                                            const FloorAssets& floor,
                                            const RgbaImage* override_floor_tex,
                                            bool use_stadium_cloud,
                                            const std::vector<RgbaImage>* arena_prop_frames) {
    if (vk.device() == VK_NULL_HANDLE || pipeline_ == VK_NULL_HANDLE) return false;
    vkDeviceWaitIdle(vk.device());
    destroy_buffer(vk, wall_vb_);
    destroy_buffer(vk, wall_ib_);
    destroy_texture(vk, wall_floor_tex_, true);  // reuse existing descriptor set!
    rebuild_wall_atlas_and_mesh(vk, world, bank, floor, override_floor_tex, use_stadium_cloud, arena_prop_frames);
    return true;
}

void VkWorldRenderer::build_static_walls(VkContext& vk, const WorldB3D& world, const WorldCelBank& bank,
                                         const FloorAssets& floor, const OverworldSprites& sprites) {
    rebuild_wall_atlas_and_mesh(vk, world, bank, floor, nullptr, false);

    VkPhysicalDeviceProperties dev_props{};
    if (vk.physical_device() != VK_NULL_HANDLE) {
        vkGetPhysicalDeviceProperties(vk.physical_device(), &dev_props);
    }
    const int sp_w = 4096;
    const int sp_h = (dev_props.limits.maxImageDimension2D >= 8192u) ? 8192 : 4096;
    TextureAtlas sp_atlas(sp_w, sp_h);
    static_obj_rects_.resize(sprites.static_near.size());
    for (size_t i = 0; i < 27; ++i) prop_anim_rects_[i].resize(sprites.prop_anims[i].frames.size());
    for (size_t cid = 0; cid < 19; ++cid) {
        char_run_rects_[cid].resize(sprites.char_run[cid].frames.size());
        char_stand_rects_[cid].resize(sprites.char_stand[cid].frames.size());
        char_hit_rects_[cid].resize(sprites.char_hit[cid].frames.size());
        char_strike_rects_[cid].resize(sprites.char_strike[cid].frames.size());
        char_special_rects_[cid].resize(sprites.char_special[cid].frames.size());
    }

    struct SpriteEntry {
        const RgbaImage* img;
        AtlasRect* dst;
    };
    std::vector<SpriteEntry> primary_list;
    for (size_t i = 0; i < sprites.static_near.size(); ++i) {
        primary_list.push_back({&sprites.static_near[i], &static_obj_rects_[i]});
    }
    for (size_t i = 0; i < 27; ++i) {
        const auto& frames = sprites.prop_anims[i].frames;
        for (size_t f = 0; f < frames.size(); ++f) {
            primary_list.push_back({&frames[f], &prop_anim_rects_[i][f]});
        }
    }
    for (size_t cid = 0; cid < 19; ++cid) {
        const auto& frames = sprites.char_run[cid].frames;
        for (size_t f = 0; f < frames.size(); ++f) {
            primary_list.push_back({&frames[f], &char_run_rects_[cid][f]});
        }
    }
    std::sort(primary_list.begin(), primary_list.end(),
              [](const SpriteEntry& a, const SpriteEntry& b) { return a.img->h > b.img->h; });
    int packed_primary = 0;
    for (const auto& se : primary_list) {
        *se.dst = sp_atlas.add(*se.img);
        if (se.dst->valid) ++packed_primary;
    }

    // Pack secondary expressive combat animations (stand, hit, strike, special) into remaining atlas space
    std::vector<SpriteEntry> extra_list;
    auto queue_extra = [&](const std::array<SpriteAnim, 19>& src, std::array<std::vector<AtlasRect>, 19>& dst) {
        for (size_t cid = 0; cid < 19; ++cid) {
            const auto& frames = src[cid].frames;
            // Pack all frames when 4096x8192 is available; subsample only on 4096x4096 fallback GPUs
            size_t step = (sp_h >= 8192 || frames.size() <= 8) ? 1 : (frames.size() / 8);
            for (size_t f = 0; f < frames.size(); f += step) {
                extra_list.push_back({&frames[f], &dst[cid][f]});
            }
        }
    };
    queue_extra(sprites.char_special, char_special_rects_);
    queue_extra(sprites.char_strike, char_strike_rects_);
    queue_extra(sprites.char_hit, char_hit_rects_);
    queue_extra(sprites.char_stand, char_stand_rects_);
    std::sort(extra_list.begin(), extra_list.end(),
              [](const SpriteEntry& a, const SpriteEntry& b) { return a.img->h > b.img->h; });
    int packed_extra = 0;
    for (const auto& se : extra_list) {
        *se.dst = sp_atlas.add(*se.img);
        if (se.dst->valid) ++packed_extra;
    }
    IM_LOGI("Packed %d/%zu primary + %d/%zu expressive combat sprite frames into %dx%d atlas",
            packed_primary, primary_list.size(), packed_extra, extra_list.size(), sp_w, sp_h);
    upload_atlas(vk, sp_atlas, sprite_tex_);
}

bool VkWorldRenderer::init(VkContext& vk,
                           const WorldB3D& world,
                           const WorldCelBank& bank,
                           const FloorAssets& floor,
                           const OverworldSprites& sprites) {
    if (!create_pipeline(vk)) return false;
    if (!create_fx_pipeline(vk)) return false;

    build_static_walls(vk, world, bank, floor, sprites);

    create_buffer(vk, kMaxFloorQuads * 4 * sizeof(WorldVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  floor_vb_, true);
    create_buffer(vk, kMaxFloorQuads * 6 * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  floor_ib_, true);

    create_buffer(vk, kMaxSpriteQuads * 4 * sizeof(WorldVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  sprite_vb_, true);
    create_buffer(vk, kMaxSpriteQuads * 6 * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  sprite_ib_, true);

    create_buffer(vk, kMaxFxVerts * sizeof(FxVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  fx_vb_, true);
    create_buffer(vk, kMaxFxInds * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  fx_ib_, true);

    floor_verts_cpu_.reserve(kMaxFloorQuads * 4);
    floor_inds_cpu_.reserve(kMaxFloorQuads * 6);
    sprite_verts_cpu_.reserve(kMaxSpriteQuads * 4);
    sprite_inds_cpu_.reserve(kMaxSpriteQuads * 6);
    fx_verts_cpu_.reserve(4096);
    fx_inds_cpu_.reserve(8192);
    return true;
}

void VkWorldRenderer::load_character_models(VkContext& vk, const CharacterModelBank& models) {
    char_models_ = &models;
    char3d_rects_.fill(AtlasRect{});
    if (models.loaded_count() <= 0 || vk.device() == VK_NULL_HANDLE) return;

    TextureAtlas atlas(2048, 1024);
    int packed = 0;
    for (int cid = 0; cid < CharacterModelBank::kNumChars; ++cid) {
        if (!models.has_model(cid)) continue;
        char3d_rects_[static_cast<size_t>(cid)] = atlas.add(models.model(cid).texture);
        if (char3d_rects_[static_cast<size_t>(cid)].valid) ++packed;
    }
    if (packed == 0) return;

    upload_atlas(vk, atlas, char3d_tex_);
    create_buffer(vk, kMaxChar3DVerts * sizeof(WorldVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  char3d_vb_, true);
    create_buffer(vk, kMaxChar3DInds * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  char3d_ib_, true);
    char3d_verts_cpu_.reserve(16384);
    char3d_inds_cpu_.reserve(49152);
    IM_LOGI("VkWorldRenderer: uploaded 3D character atlas (%d/%d rigged models, 2048x1024)",
            packed, models.loaded_count());
}

void VkWorldRenderer::build_lighting_ubo(const WorldB3D& world, const WorldSim& sim, float alpha,
                                         const glm::vec3& eye_pos_m, const VrHandVisual* vr_hands,
                                         const WorldRenderOptions& opts) {
    if (!lighting_ubo_.mapped) return;

    LightingUboGpu ubo{};
    const float t = static_cast<float>(sim.sim_time_sec());
    const float px = sim.interp_x(alpha);
    const float py = sim.interp_y(alpha);

    // Arena / overworld mood tinting (with Dynamic Day/Night / Neon Weather Cycle in Overworld)
    glm::vec4 mood(0.82f, 0.90f, 1.12f, 0.30f);  // Cyber-Midnight default
    if (opts.active_boss_cid < 0) {
        const glm::vec4 c_midnight(0.82f, 0.90f, 1.12f, 0.30f);
        const glm::vec4 c_dusk(1.20f, 0.78f, 1.06f, 0.38f);
        const glm::vec4 c_dawn(0.92f, 1.10f, 1.24f, 0.32f);
        if (opts.sky_time_mode == 1) {
            mood = c_midnight;
        } else if (opts.sky_time_mode == 2) {
            mood = c_dusk;
        } else if (opts.sky_time_mode == 3) {
            mood = c_dawn;
        } else {
            // Smooth 180-second auto cycle: Midnight -> Dusk -> Dawn -> Midnight
            float phase = std::fmod(t / 60.0f, 3.0f);
            if (phase < 1.0f) mood = glm::mix(c_midnight, c_dusk, phase);
            else if (phase < 2.0f) mood = glm::mix(c_dusk, c_dawn, phase - 1.0f);
            else mood = glm::mix(c_dawn, c_midnight, phase - 2.0f);
        }
    } else switch (opts.active_boss_cid) {
        case 6:  // Medusa (Pyramid): warm flickering amber torchlight
            mood = {1.22f, 0.90f, 0.62f, 0.45f};
            break;
        case 7:  // Chameleon (Mansion): moody emerald-noir
            mood = {0.75f, 1.06f, 0.85f, 0.42f};
            break;
        case 8:  // Tesla (Power Plant): pulsing electric blue
            mood = {0.68f, 0.95f, 1.35f + 0.14f * std::sin(t * 7.5f), 0.50f};
            break;
        case 9:  // Balkan (Dungeon): crimson forge glow
            mood = {1.20f, 0.76f, 0.70f, 0.46f};
            break;
        case 10: // Stiletto: neon magenta
            mood = {1.16f, 0.78f, 1.16f, 0.40f};
            break;
        case 11:
        case 12:
        case 13:
            mood = {0.84f, 0.98f, 1.16f, 0.36f};
            break;
        case 14: // Loki (Stadium): bright cool floodlights
            mood = {1.08f, 1.08f, 1.14f, 0.32f};
            break;
        case 16:
        case 17:
        case 18: // Perfect One: electric gold/violet pulse
            mood = {1.12f, 0.94f, 1.24f + 0.12f * std::sin(t * 5.0f), 0.45f};
            break;
        default:
            break;
    }
    ubo.ambient_mood = mood;

    int light_count = 0;
    auto push_light = [&](const glm::vec3& pos_m, float radius_m, const glm::vec3& col, float intensity) {
        if (light_count >= 16 || radius_m <= 0.1f || intensity <= 0.01f) return;
        ubo.lights[light_count].pos_radius = {pos_m.x, pos_m.y, pos_m.z, radius_m};
        ubo.lights[light_count].color_int = {col.r, col.g, col.b, intensity};
        ++light_count;
    };

    if (opts.visual_style == VisualStyle::Enhanced && opts.dynamic_lighting) {
        // 1. Instant muzzle flash light
        if (opts.muzzle_flash_01 > 0.02f) {
            glm::vec3 flash_pos = eye_pos_m + opts.cam_forward_m * 0.45f;
            if (vr_hands) {
                bool dom_valid = vr_hands->left_handed ? vr_hands->left_valid : vr_hands->right_valid;
                if (dom_valid) {
                    glm::vec3 dom_pos = vr_hands->left_handed ? vr_hands->left_pos_m : vr_hands->right_pos_m;
                    glm::quat dom_rot = vr_hands->left_handed ? vr_hands->left_rot : vr_hands->right_rot;
                    flash_pos = dom_pos + (dom_rot * glm::vec3(0.0f, 0.0f, -1.0f)) * 0.22f;
                }
            }
            glm::vec4 wc = weapon_fx_color(sim.active_weapon_id(), true);
            push_light(flash_pos, 7.5f, glm::vec3(wc.r, wc.g, wc.b), 1.65f * opts.muzzle_flash_01);
        }

        // 2. Active explosions & flying projectiles (explosions first so detonations always light the scene)
        for (int pass = 0; pass < 2 && light_count < 12; ++pass) {
            for (const auto& p : sim.combat().projectiles()) {
                if (p.state == PROJ_FREE || light_count >= 12) continue;
                bool is_det = (p.state != PROJ_FLIGHT && p.state != PROJ_LAUNCH);
                if ((pass == 0) != is_det) continue;
                float ix = p.prev_x + (p.x - p.prev_x) * alpha;
                float iy = p.prev_y + (p.y - p.prev_y) * alpha;
                float iz = p.prev_z + (p.z - p.prev_z) * alpha;
                glm::vec3 pos_m = world_to_vk(ix, iy, iz);
                glm::vec4 wc = weapon_fx_color(p.weapon_id, p.from_player);
                if (is_det) {
                    float rad = (p.weapon_id == WPN_NUKE) ? 20.0f : 11.5f;
                    push_light(pos_m, rad, glm::vec3(wc.r, wc.g, wc.b), 2.15f);
                } else {
                    push_light(pos_m, 6.5f, glm::vec3(wc.r, wc.g, wc.b), 1.25f);
                }
            }
        }

        // 3. Boss invulnerability / aura light
        for (const auto& m : sim.movers()) {
            if (light_count >= 14) break;
            if (m.crashed) continue;
            if (m.invulnerable || m.cid >= 16) {
                float mx = static_cast<float>(m.x) / 65536.0f;
                float my = static_cast<float>(m.y) / 65536.0f;
                glm::vec3 pos_m = world_to_vk(mx, my, m.ground_offset + m.height * 0.5f);
                float pulse = 0.85f + 0.25f * std::sin(t * 7.0f);
                glm::vec3 col = (m.cid >= 16) ? glm::vec3(1.0f, 0.65f, 1.0f) : glm::vec3(0.30f, 0.85f, 1.0f);
                push_light(pos_m, 10.5f, col, 1.35f * pulse);
            }
        }

        // 4. Boss arena signature animated props (torches, plasma, flames, fireplace)
        if (!arena_prop_rects_.empty()) {
            constexpr float kPropCoords[4][2] = {{-52.0f, 52.0f}, {52.0f, 52.0f}, {-52.0f, -52.0f}, {52.0f, -52.0f}};
            glm::vec3 prop_col = (opts.active_boss_cid == 8) ? glm::vec3(0.35f, 0.75f, 1.0f)
                                                             : glm::vec3(1.0f, 0.62f, 0.22f);
            for (int i = 0; i < 4 && light_count < 16; ++i) {
                float flick = 0.82f + 0.18f * std::sin(t * 11.0f + static_cast<float>(i) * 1.9f);
                push_light(world_to_vk(kPropCoords[i][0], kPropCoords[i][1], 14.0f), 14.0f, prop_col, 1.25f * flick);
            }
        }

        // 5. Nearest bright world props (retail pr.bright potflames / torches)
        if (light_count < 16) {
            for (const auto& pr : world.props) {
                if (!pr.bright || light_count >= 16) continue;
                float dx = pr.x - px, dy = pr.y - py;
                if (dx * dx + dy * dy > 160.0f * 160.0f) continue;
                float flick = 0.80f + 0.20f * std::sin(t * 13.0f + pr.x * 0.17f + pr.y * 0.13f);
                push_light(world_to_vk(pr.x, pr.y, pr.z + pr.h * 0.6f), 9.5f,
                           {1.0f, 0.64f, 0.24f}, 1.20f * flick);
            }
        }

        // 6. Nearby Huffman drops (cool cyan shimmer)
        if (light_count < 16) {
            for (const auto& m : sim.movers()) {
                if (!m.crashed || !m.huffman_available || light_count >= 16) continue;
                float mx = static_cast<float>(m.x) / 65536.0f;
                float my = static_cast<float>(m.y) / 65536.0f;
                float dx = mx - px, dy = my - py;
                if (dx * dx + dy * dy > 110.0f * 110.0f) continue;
                push_light(world_to_vk(mx, my, 4.5f), 6.0f, {0.30f, 0.92f, 1.0f}, 0.90f);
            }
        }

        // 7. VR Wrist / Weapon Flashlight Spotlight (falls back to camera forward on Desktop)
        if (opts.wrist_flashlight) {
            glm::vec3 spos = eye_pos_m;
            glm::vec3 sdir = glm::normalize(opts.cam_forward_m);
            if (!std::isfinite(sdir.x)) sdir = {0.0f, 0.0f, -1.0f};
            if (vr_hands) {
                bool dom_valid = vr_hands->left_handed ? vr_hands->left_valid : vr_hands->right_valid;
                if (dom_valid) {
                    glm::vec3 dom_pos = vr_hands->left_handed ? vr_hands->left_pos_m : vr_hands->right_pos_m;
                    glm::quat dom_rot = vr_hands->left_handed ? vr_hands->left_rot : vr_hands->right_rot;
                    sdir = glm::normalize(dom_rot * glm::vec3(0.0f, 0.0f, -1.0f));
                    spos = dom_pos + sdir * 0.15f;
                }
            }
            float range = (opts.active_boss_cid >= 0) ? 26.0f : 20.0f;
            ubo.spot_pos_range = {spos.x, spos.y, spos.z, range};
            ubo.spot_dir_cos = {sdir.x, sdir.y, sdir.z, 0.84f};       // ~33 deg outer cone
            ubo.spot_color_inner = {0.90f, 0.96f, 1.05f, 0.95f};     // ~18 deg inner cone
        }
    }

    // 8. Soft circular ground contact blob shadows under nearby movers & props
    int shadow_count = 0;
    if (opts.visual_style == VisualStyle::Enhanced && opts.dynamic_lighting) {
        constexpr float s = WorldSim::kWorldToMeters;
        for (const auto& m : sim.movers()) {
            if (shadow_count >= 24) break;
            if (m.crashed || m.cloaked) continue;
            float mx = static_cast<float>(m.prev_x + static_cast<int32_t>((m.x - m.prev_x) * alpha)) / 65536.0f;
            float my = static_cast<float>(m.prev_y + static_cast<int32_t>((m.y - m.prev_y) * alpha)) / 65536.0f;
            float dx = mx - px, dy = my - py;
            if (dx * dx + dy * dy > 180.0f * 180.0f) continue;
            glm::vec3 pm = world_to_vk(mx, my, 0.0f);
            float rad_m = std::clamp(m.width * s * 0.45f, 0.45f, 2.2f);
            ubo.shadows[shadow_count++] = {pm.x, pm.y, pm.z, rad_m};
        }
        for (const auto& pr : world.props) {
            if (shadow_count >= 24) break;
            float dx = pr.x - px, dy = pr.y - py;
            if (dx * dx + dy * dy > 110.0f * 110.0f) continue;
            glm::vec3 pm = world_to_vk(pr.x, pr.y, 0.0f);
            float rad_m = std::clamp(pr.w * s * 0.38f, 0.35f, 1.8f);
            ubo.shadows[shadow_count++] = {pm.x, pm.y, pm.z, rad_m};
        }
    }

    last_light_count_ = light_count;
    last_shadow_count_ = shadow_count;
    ubo.style_params = {
        static_cast<float>(opts.visual_style),
        opts.dynamic_lighting ? 1.0f : 0.0f,
        static_cast<float>(light_count),
        static_cast<float>(shadow_count),
    };
    std::memcpy(lighting_ubo_.mapped, &ubo, sizeof(ubo));
}

void VkWorldRenderer::build_fx_geometry(const WorldB3D& world, const FloorAssets& floor,
                                        const WorldSim& sim, float alpha,
                                        const VrHandVisual* vr_hands, const WorldRenderOptions& opts) {
    fx_verts_cpu_.clear();
    fx_inds_cpu_.clear();

    auto push_quad = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d,
                         const glm::vec4& col) {
        if (fx_verts_cpu_.size() + 4 > kMaxFxVerts || fx_inds_cpu_.size() + 6 > kMaxFxInds) return;
        uint32_t base = static_cast<uint32_t>(fx_verts_cpu_.size());
        fx_verts_cpu_.push_back({{a.x, a.y, a.z}, {col.r, col.g, col.b, col.a}});
        fx_verts_cpu_.push_back({{b.x, b.y, b.z}, {col.r, col.g, col.b, col.a}});
        fx_verts_cpu_.push_back({{c.x, c.y, c.z}, {col.r, col.g, col.b, col.a}});
        fx_verts_cpu_.push_back({{d.x, d.y, d.z}, {col.r, col.g, col.b, col.a}});
        fx_inds_cpu_.push_back(base + 0);
        fx_inds_cpu_.push_back(base + 1);
        fx_inds_cpu_.push_back(base + 2);
        fx_inds_cpu_.push_back(base + 0);
        fx_inds_cpu_.push_back(base + 2);
        fx_inds_cpu_.push_back(base + 3);
    };

    auto push_beam = [&](const glm::vec3& p0, const glm::vec3& p1, float radius, const glm::vec4& col) {
        glm::vec3 d = p1 - p0;
        float len = glm::length(d);
        if (len < 1e-4f) return;
        d /= len;
        glm::vec3 ref = (std::abs(d.y) < 0.9f) ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
        glm::vec3 side1 = glm::normalize(glm::cross(d, ref)) * radius;
        glm::vec3 side2 = glm::normalize(glm::cross(d, side1)) * radius;
        // Two perpendicular crossed ribbons -> volumetric from any 6DoF VR angle
        push_quad(p0 - side1, p0 + side1, p1 + side1, p1 - side1, col);
        push_quad(p0 - side2, p0 + side2, p1 + side2, p1 - side2, col);
    };

    auto push_octahedron = [&](const glm::vec3& center, float r, float spin_rad, const glm::vec4& col) {
        if (fx_verts_cpu_.size() + 6 > kMaxFxVerts || fx_inds_cpu_.size() + 24 > kMaxFxInds) return;
        float cs = std::cos(spin_rad), sn = std::sin(spin_rad);
        glm::vec3 top = center + glm::vec3(0.0f, r, 0.0f);
        glm::vec3 bot = center + glm::vec3(0.0f, -r, 0.0f);
        glm::vec3 e0 = center + glm::vec3(cs * r, 0.0f, sn * r);
        glm::vec3 e1 = center + glm::vec3(-sn * r, 0.0f, cs * r);
        glm::vec3 e2 = center + glm::vec3(-cs * r, 0.0f, -sn * r);
        glm::vec3 e3 = center + glm::vec3(sn * r, 0.0f, -cs * r);

        uint32_t b = static_cast<uint32_t>(fx_verts_cpu_.size());
        auto addv = [&](const glm::vec3& p, float mul) {
            fx_verts_cpu_.push_back({{p.x, p.y, p.z}, {col.r * mul, col.g * mul, col.b * mul, col.a}});
        };
        addv(top, 1.15f);
        addv(bot, 0.70f);
        addv(e0, 1.0f);
        addv(e1, 0.85f);
        addv(e2, 0.95f);
        addv(e3, 0.80f);
        const uint32_t tris[24] = {
            0, 2, 3,  0, 3, 4,  0, 4, 5,  0, 5, 2,
            1, 3, 2,  1, 4, 3,  1, 5, 4,  1, 2, 5,
        };
        for (uint32_t idx : tris) fx_inds_cpu_.push_back(b + idx);
    };

    auto push_box = [&](const glm::vec3& pos, const glm::quat& rot, const glm::vec3& half_ext,
                        const glm::vec4& col) {
        glm::vec3 c[8];
        int k = 0;
        for (int sx : {-1, 1})
            for (int sy : {-1, 1})
                for (int sz : {-1, 1})
                    c[k++] = pos + rot * glm::vec3(sx * half_ext.x, sy * half_ext.y, sz * half_ext.z);
        push_quad(c[0], c[1], c[3], c[2], col * glm::vec4(0.85f, 0.85f, 0.85f, 1.0f));
        push_quad(c[4], c[6], c[7], c[5], col);
        push_quad(c[0], c[4], c[5], c[1], col * glm::vec4(0.75f, 0.75f, 0.75f, 1.0f));
        push_quad(c[2], c[3], c[7], c[6], col * glm::vec4(1.05f, 1.05f, 1.05f, 1.0f));
        push_quad(c[0], c[2], c[6], c[4], col * glm::vec4(0.9f, 0.9f, 0.9f, 1.0f));
        push_quad(c[1], c[5], c[7], c[3], col * glm::vec4(0.9f, 0.9f, 0.9f, 1.0f));
    };

    float t = static_cast<float>(sim.sim_time_sec());
    float px = sim.interp_x(alpha);
    float py = sim.interp_y(alpha);
    float max_d2 = (sim.draw_distance() + 40.0f) * (sim.draw_distance() + 40.0f);

    // 1. Active Projectiles: energy bolts, DrawTo laser trails, & AoE explosions
    for (const auto& p : sim.combat().projectiles()) {
        if (p.state == PROJ_FREE) continue;
        float ix = p.prev_x + (p.x - p.prev_x) * alpha;
        float iy = p.prev_y + (p.y - p.prev_y) * alpha;
        float iz = p.prev_z + (p.z - p.prev_z) * alpha;
        glm::vec3 pos_m = world_to_vk(ix, iy, iz);
        glm::vec4 col = weapon_fx_color(p.weapon_id, p.from_player);

        if (p.state == PROJ_FLIGHT || p.state == PROJ_LAUNCH) {
            // Trail segment back along velocity (DrawTo energy beam feel)
            float trail_len = (p.weapon_id == WPN_STANDARD) ? 5.5f : 3.2f;
            glm::vec3 vel_w(p.vx, p.vy, p.vz);
            float vlen = glm::length(vel_w);
            glm::vec3 tail_w = (vlen > 1e-4f) ? (glm::vec3(ix, iy, iz) - (vel_w / vlen) * trail_len)
                                              : glm::vec3(p.origin_x, p.origin_y, p.origin_z);
            glm::vec3 tail_m = world_to_vk(tail_w.x, tail_w.y, tail_w.z);
            float rad = (p.weapon_id == WPN_NUKE || p.weapon_id == WPN_HEX) ? 0.24f
                        : (p.weapon_id == WPN_PUSHYA ? 0.45f : 0.10f);
            push_beam(tail_m, pos_m, rad, col);
            push_octahedron(pos_m, rad * 1.4f, t * 10.0f, {1.0f, 1.0f, 1.0f, 0.95f});
        } else {
            // Detonation / explosion expanding energy core
            float rem = (p.expire_tick > sim.tick_count())
                            ? static_cast<float>(p.expire_tick - sim.tick_count())
                            : 1.0f;
            float dur = (p.weapon_id == WPN_NUKE || p.weapon_id == WPN_HEX) ? 28.0f : 14.0f;
            float frac = 1.0f - std::clamp(rem / dur, 0.0f, 1.0f);
            float max_r = (p.weapon_id == WPN_NUKE) ? 14.0f
                          : ((p.weapon_id == WPN_HEX || p.weapon_id == WPN_ICE) ? 6.0f : 1.4f);
            float r = (0.3f + frac * max_r);
            glm::vec4 ecol(col.r, col.g, col.b, (1.0f - frac) * 0.72f);
            push_octahedron(pos_m, r, t * 6.0f, ecol);
            push_octahedron(pos_m, r * 0.55f, -t * 9.0f, {1.0f, 0.96f, 0.85f, (1.0f - frac) * 0.85f});

            // Radial impact spark burst streaks
            if (opts.ambient_particles) {
                for (int si = 0; si < 8; ++si) {
                    float sa = static_cast<float>(si) * 0.785398f + static_cast<float>(p.weapon_id) * 0.6f;
                    float el = ((si & 1) ? 0.35f : -0.15f) + 0.25f * std::sin(sa * 2.1f);
                    glm::vec3 sdir = glm::normalize(glm::vec3(std::cos(sa), el, std::sin(sa)));
                    float dist0 = r * (0.65f + 0.55f * frac);
                    float dist1 = dist0 + 0.55f + 0.45f * (1.0f - frac);
                    glm::vec4 scol(1.0f, 0.85f * col.g + 0.15f, 0.7f * col.b + 0.3f, (1.0f - frac) * 0.88f);
                    push_beam(pos_m + sdir * dist0, pos_m + sdir * dist1, 0.035f, scol);
                }
            }
        }
    }

    // 2. Huffman static drops over crashed movers
    for (const auto& m : sim.movers()) {
        if (!m.crashed || !m.huffman_available) continue;
        float mx = static_cast<float>(m.x) / 65536.0f;
        float my = static_cast<float>(m.y) / 65536.0f;
        float dx = mx - px, dy = my - py;
        if (dx * dx + dy * dy > max_d2) continue;
        float bob = 4.5f + 1.2f * std::sin(t * 5.0f + mx);
        glm::vec3 c = world_to_vk(mx, my, bob);
        push_octahedron(c, 0.75f, t * 3.5f, {0.35f, 0.95f, 1.0f, 0.80f});
        push_octahedron(c, 0.42f, -t * 6.0f, {1.0f, 1.0f, 1.0f, 0.95f});
    }

    // 3. World weapon pickups (overworld only — disabled inside instanced boss arenas & p1e)
    if (!sim.in_encounter() && !sim.is_final_encounter()) {
        const auto& save = sim.save();
        for (int i = 0; i < SaveState::kPickupCount; ++i) {
            int wid = 0, wx = 0, wy = 0;
            bool present = false, taken = false;
            SaveState::unpack_pickup_word(save.pickups[static_cast<size_t>(i)], wid, wx, wy, present, taken);
            if (!present || wid < 1 || wid > 12) continue;
            float dx = static_cast<float>(wx) - px;
            float dy = static_cast<float>(wy) - py;
            if (dx * dx + dy * dy > max_d2) continue;
            float bob = 4.0f + 0.9f * std::sin(t * 3.2f + static_cast<float>(i));
            glm::vec3 c = world_to_vk(static_cast<float>(wx), static_cast<float>(wy), bob);
            glm::vec4 wc = weapon_fx_color(wid, true);
            wc.a = 0.88f;
            push_octahedron(c, 0.65f, t * 2.5f + static_cast<float>(i), wc);
            // Subtle vertical locator beacon beam
            push_beam(world_to_vk(static_cast<float>(wx), static_cast<float>(wy), 0.2f),
                      world_to_vk(static_cast<float>(wx), static_cast<float>(wy), 8.5f),
                      0.06f, {wc.r, wc.g, wc.b, 0.28f});
        }
    }

    // 3b. Boss invulnerability / shield aura (Tesla/Balkan shield, PerfectFemale melt puddle)
    for (const auto& m : sim.movers()) {
        if (m.crashed || !m.invulnerable) continue;
        float mx = static_cast<float>(m.x) / 65536.0f;
        float my = static_cast<float>(m.y) / 65536.0f;
        glm::vec3 c = world_to_vk(mx, my, m.ground_offset + m.height * 0.45f);
        push_octahedron(c, 2.2f + 0.25f * std::sin(t * 10.0f), t * 4.0f, {0.35f, 0.85f, 1.0f, 0.42f});
    }

    // 3c. Optional 3D Stereo Weather / Arena Embers / Data-Motes & Water Wading Ripples
    if (opts.ambient_particles && opts.visual_style == VisualStyle::Enhanced) {
        const glm::vec3 p_vk = world_to_vk(px, py, 0.0f);
        const bool in_arena = (opts.active_boss_cid >= 0);
        const bool hot_arena = (opts.active_boss_cid == 6 || opts.active_boss_cid == 9);
        const bool elec_arena = (opts.active_boss_cid == 8 || opts.active_boss_cid >= 16);

        // 80 deterministic 3D stereo particles wrapping in a 22m x 10m x 22m box around player
        constexpr int kNumParticles = 80;
        for (int i = 0; i < kNumParticles; ++i) {
            uint32_t h = static_cast<uint32_t>(i) * 2654435761u;
            auto h01 = [&](uint32_t salt) -> float {
                uint32_t x = h ^ (salt * 2246822519u);
                x ^= x >> 15;
                x *= 0x85ebca6bu;
                return static_cast<float>(x & 0xffffu) / 65535.0f;
            };
            float rx = (h01(1) - 0.5f) * 22.0f;
            float rz = (h01(2) - 0.5f) * 22.0f;
            float phase = h01(3);
            if (!in_arena && (i % 4 != 0)) {
                // Neon cyber-rain streak falling diagonally
                float fy = 10.0f - std::fmod(phase * 10.0f + t * (5.2f + h01(4) * 2.5f), 10.0f);
                glm::vec3 top = p_vk + glm::vec3(rx, fy, rz);
                glm::vec3 bot = top + glm::vec3(0.08f, -0.42f, 0.05f);
                push_beam(top, bot, 0.008f, {0.30f, 0.85f, 1.0f, 0.34f});
            } else {
                // Rising glowing embers / electric sparks / drifting cyberpunk data-motes
                float speed = hot_arena ? 1.6f : (elec_arena ? 2.4f : 0.65f);
                float fy = std::fmod(phase * 8.0f + t * speed, 8.0f) + 0.3f;
                float sway = 0.35f * std::sin(t * 2.2f + phase * 6.28f);
                glm::vec3 pos = p_vk + glm::vec3(rx + sway, fy, rz + sway * 0.7f);
                glm::vec4 pcol = hot_arena ? glm::vec4(1.0f, 0.55f, 0.15f, 0.68f)
                               : elec_arena ? glm::vec4(0.45f, 0.85f, 1.0f, 0.72f)
                                            : glm::vec4(0.40f, 1.0f, 0.88f, 0.50f);
                push_octahedron(pos, 0.045f, t * 4.0f + phase * 6.0f, pcol);
            }
        }

        // Expanding 3D water-ripple rings on lake tiles
        auto push_ripple_ring = [&](const glm::vec3& center_m, float r_m, float a_alpha) {
            constexpr int kSegs = 12;
            constexpr float kStep = 6.28318530718f / kSegs;
            glm::vec4 rcol(0.42f, 0.90f, 1.0f, a_alpha);
            for (int k = 0; k < kSegs; ++k) {
                float a0 = k * kStep;
                float a1 = (k + 1) * kStep;
                glm::vec3 p0 = center_m + glm::vec3(std::cos(a0) * r_m, 0.04f, std::sin(a0) * r_m);
                glm::vec3 p1 = center_m + glm::vec3(std::cos(a1) * r_m, 0.04f, std::sin(a1) * r_m);
                push_beam(p0, p1, 0.018f, rcol);
            }
        };
        if (!sim.in_encounter() && !sim.is_final_encounter() && floor.tile_at_world(px, py) == 9) {
            for (int ri = 0; ri < 2; ++ri) {
                float frac = std::fmod(t * 0.85f + ri * 0.5f, 1.0f);
                push_ripple_ring(p_vk, 0.35f + frac * 1.45f, (1.0f - frac) * 0.55f);
            }
        }
        for (const auto& m : sim.movers()) {
            if (m.crashed || !m.in_lake) continue;
            float mx = static_cast<float>(m.x) / 65536.0f;
            float my = static_cast<float>(m.y) / 65536.0f;
            float dx = mx - px, dy = my - py;
            if (dx * dx + dy * dy > 110.0f * 110.0f) continue;
            float frac = std::fmod(t * 0.75f + mx * 0.03f, 1.0f);
            push_ripple_ring(world_to_vk(mx, my, 0.0f), 0.30f + frac * 1.35f, (1.0f - frac) * 0.42f);
        }
    }

    // 4. 6DoF VR Cyber-Arm / Emitter (with Recoil & Energy Coils) + Smart Raycast Laser Lock-On
    if (vr_hands) {
        const bool dom_valid = vr_hands->left_handed ? vr_hands->left_valid : vr_hands->right_valid;
        const glm::vec3 dom_pos = vr_hands->left_handed ? vr_hands->left_pos_m : vr_hands->right_pos_m;
        const glm::quat dom_rot = vr_hands->left_handed ? vr_hands->left_rot : vr_hands->right_rot;

        const bool off_valid = vr_hands->left_handed ? vr_hands->right_valid : vr_hands->left_valid;
        const glm::vec3 off_pos = vr_hands->left_handed ? vr_hands->right_pos_m : vr_hands->left_pos_m;
        const glm::quat off_rot = vr_hands->left_handed ? vr_hands->right_rot : vr_hands->left_rot;

        if (dom_valid) {
            // Apply tactile kickback recoil offset + subtle upward pitch kick
            float rec = std::clamp(opts.recoil_01, 0.0f, 1.0f);
            glm::quat rec_rot = dom_rot * glm::angleAxis(rec * 0.14f, glm::vec3(1.0f, 0.0f, 0.0f));
            glm::vec3 fwd = glm::normalize(rec_rot * glm::vec3(0.0f, 0.0f, -1.0f));
            glm::vec3 rec_pos = dom_pos - fwd * (rec * 0.055f);
            glm::vec3 emitter_center = rec_pos - fwd * 0.04f;
            glm::vec3 muzzle = rec_pos + fwd * 0.14f;

            int wid = sim.active_weapon_id();
            glm::vec4 wcol = weapon_fx_color(wid, true);
            bool low_ammo = SaveState::weapon_is_consumable(wid) && sim.save().have_ammo(wid) <= 2;
            glm::vec4 core_col = wcol;
            if (low_ammo && std::sin(t * 14.0f) > 0.0f) {
                core_col = {1.0f, 0.25f, 0.12f, 0.98f};
            }

            // Sleek dark metallic cyber-emitter housing + glowing barrel core + 3 weapon energy coils
            push_box(emitter_center, rec_rot, {0.032f, 0.028f, 0.11f}, {0.14f, 0.18f, 0.24f, 0.95f});
            push_box(rec_pos + fwd * 0.09f, rec_rot, {0.014f, 0.014f, 0.055f}, core_col);
            for (int ci = 0; ci < 3; ++ci) {
                float off_z = 0.02f + ci * 0.035f;
                float pulse = 0.78f + 0.22f * std::sin(t * 9.0f - ci * 1.1f);
                push_box(rec_pos + fwd * off_z, rec_rot, {0.036f, 0.032f, 0.006f},
                         {wcol.r * pulse, wcol.g * pulse, wcol.b * pulse, 0.92f});
            }

            // Muzzle flash 3D star on fire
            if (opts.muzzle_flash_01 > 0.08f) {
                push_octahedron(muzzle + fwd * 0.04f, 0.06f + 0.07f * opts.muzzle_flash_01,
                                t * 25.0f, {1.0f, 0.98f, 0.88f, opts.muzzle_flash_01 * 0.92f});
            }

            // Smart VR Laser Raycast: clip against floor, walls, and living movers
            float best_t = vr_hands->laser_length_m;
            bool hit_surface = false;
            const MoverState* locked_mover = nullptr;
            glm::vec3 locked_pos_m{0.0f};

            // Floor plane hit (y = 0)
            if (fwd.y < -0.01f && muzzle.y > 0.01f) {
                float ft = -muzzle.y / fwd.y;
                if (ft > 0.1f && ft < best_t) {
                    best_t = ft;
                    hit_surface = true;
                }
            }

            // Wall segment hit (2D XZ ray vs nearby B3D wall quads)
            for (const auto& q : world.quads) {
                glm::vec3 a = world_to_vk(q.v[0][0], q.v[0][1], q.v[0][2]);
                glm::vec3 b = world_to_vk(q.v[1][0], q.v[1][1], q.v[1][2]);
                float min_y = std::min(q.v[0][2], q.v[3][2]) * WorldSim::kWorldToMeters;
                float max_y = std::max(q.v[0][2], q.v[3][2]) * WorldSim::kWorldToMeters;
                // 2D ray-segment intersection in XZ
                float rx = fwd.x, rz = fwd.z;
                float sx = b.x - a.x, sz = b.z - a.z;
                float denom = rx * sz - rz * sx;
                if (std::abs(denom) < 1e-5f) continue;
                float qpx = a.x - muzzle.x, qpz = a.z - muzzle.z;
                float rt = (qpx * sz - qpz * sx) / denom;
                float u = (qpx * rz - qpz * rx) / denom;
                if (rt > 0.15f && rt < best_t && u >= 0.0f && u <= 1.0f) {
                    float hy = muzzle.y + fwd.y * rt;
                    if (hy >= min_y - 0.1f && hy <= max_y + 0.1f) {
                        best_t = rt;
                        hit_surface = true;
                    }
                }
            }

            // Living mover cylinder lock-on test
            for (const auto& m : sim.movers()) {
                if (m.crashed || m.cloaked) continue;
                float mx = static_cast<float>(m.prev_x + static_cast<int32_t>((m.x - m.prev_x) * alpha)) / 65536.0f;
                float my = static_cast<float>(m.prev_y + static_cast<int32_t>((m.y - m.prev_y) * alpha)) / 65536.0f;
                float h_m = m.height * WorldSim::kWorldToMeters;
                float r_m = std::max(0.45f, m.width * WorldSim::kWorldToMeters * 0.55f);
                glm::vec3 center = world_to_vk(mx, my, m.ground_offset + m.height * 0.5f);
                glm::vec3 to_c = center - muzzle;
                float proj = glm::dot(to_c, fwd);
                if (proj > 0.3f && proj < best_t) {
                    glm::vec3 closest = muzzle + fwd * proj;
                    float dx = closest.x - center.x;
                    float dz = closest.z - center.z;
                    float dy = std::abs(closest.y - center.y);
                    if (dx * dx + dz * dz <= r_m * r_m && dy <= h_m * 0.62f) {
                        best_t = proj;
                        hit_surface = true;
                        locked_mover = &m;
                        locked_pos_m = center;
                    }
                }
            }

            glm::vec3 laser_end = muzzle + fwd * best_t;
            glm::vec4 lcol = locked_mover ? glm::vec4(1.0f, 0.28f, 0.35f, 0.85f)
                                          : glm::vec4(wcol.r, wcol.g, wcol.b, 0.55f);
            push_beam(muzzle, laser_end, locked_mover ? 0.006f : 0.0045f, lcol);

            if (hit_surface) {
                push_octahedron(laser_end, locked_mover ? 0.08f : 0.04f, t * 12.0f,
                                {lcol.r, lcol.g, lcol.b, 0.95f});
            }

            // Holographic 3D lock-on diamond & floating health pip bar over targeted enemy
            if (locked_mover) {
                float h_m = locked_mover->height * WorldSim::kWorldToMeters;
                float rad = std::max(0.55f, locked_mover->width * WorldSim::kWorldToMeters * 0.55f);
                glm::vec4 dcol(1.0f, 0.32f, 0.42f, 0.85f);
                // Rotating diamond frame around enemy center
                float spin = t * 3.5f;
                glm::vec3 d0 = locked_pos_m + glm::vec3(std::cos(spin) * rad, 0.0f, std::sin(spin) * rad);
                glm::vec3 d1 = locked_pos_m + glm::vec3(-std::sin(spin) * rad, 0.0f, std::cos(spin) * rad);
                glm::vec3 d2 = locked_pos_m + glm::vec3(-std::cos(spin) * rad, 0.0f, -std::sin(spin) * rad);
                glm::vec3 d3 = locked_pos_m + glm::vec3(std::sin(spin) * rad, 0.0f, -std::cos(spin) * rad);
                push_beam(d0, d1, 0.022f, dcol);
                push_beam(d1, d2, 0.022f, dcol);
                push_beam(d2, d3, 0.022f, dcol);
                push_beam(d3, d0, 0.022f, dcol);

                // Floating 3D health bar above enemy head
                float hp_frac = (locked_mover->dmax > 0)
                                    ? std::clamp(static_cast<float>(locked_mover->d) /
                                                 static_cast<float>(locked_mover->dmax), 0.0f, 1.0f)
                                    : 1.0f;
                glm::vec3 bar_pos = locked_pos_m + glm::vec3(0.0f, h_m * 0.58f + 0.25f, 0.0f);
                glm::vec3 side = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));
                if (!std::isfinite(side.x)) side = {1.0f, 0.0f, 0.0f};
                float half_w = 0.48f;
                glm::vec3 b_left = bar_pos - side * half_w;
                glm::vec3 b_right = bar_pos + side * half_w;
                glm::vec3 b_fill = b_left + side * (2.0f * half_w * hp_frac);
                push_beam(b_left, b_right, 0.032f, {0.10f, 0.12f, 0.18f, 0.78f});
                push_beam(b_left, b_fill, 0.036f, {1.0f - hp_frac * 0.6f, 0.25f + hp_frac * 0.75f, 0.25f, 0.96f});
            }
        }
        if (off_valid) {
            // Off-hand cyber-wrist housing behind the diegetic wrist display
            push_box(off_pos, off_rot, {0.038f, 0.020f, 0.065f}, {0.12f, 0.16f, 0.22f, 0.92f});

            // 4b. Interactive 3D Minimap / Tactical Holotable hovering above off-hand wrist when Map is active
            if (sim.map_large_mode()) {
                glm::vec3 h_up = off_rot * glm::vec3(0.0f, 1.0f, 0.0f);
                glm::vec3 h_rt = off_rot * glm::vec3(1.0f, 0.0f, 0.0f);
                glm::vec3 h_fw = off_rot * glm::vec3(0.0f, 0.0f, -1.0f);
                glm::vec3 h_center = off_pos + h_up * 0.14f + h_fw * 0.04f;
                constexpr float kHalf = 0.11f;
                glm::vec4 frame_col(0.18f, 0.92f, 1.0f, 0.80f);
                glm::vec4 bg_col(0.02f, 0.08f, 0.16f, 0.55f);

                glm::vec3 c0 = h_center - h_rt * kHalf - h_fw * kHalf;
                glm::vec3 c1 = h_center + h_rt * kHalf - h_fw * kHalf;
                glm::vec3 c2 = h_center + h_rt * kHalf + h_fw * kHalf;
                glm::vec3 c3 = h_center - h_rt * kHalf + h_fw * kHalf;
                push_quad(c0, c1, c2, c3, bg_col);
                push_beam(c0, c1, 0.0028f, frame_col);
                push_beam(c1, c2, 0.0028f, frame_col);
                push_beam(c2, c3, 0.0028f, frame_col);
                push_beam(c3, c0, 0.0028f, frame_col);
                // Player center marker
                push_octahedron(h_center + h_up * 0.008f, 0.007f, t * 4.0f, {0.25f, 1.0f, 0.45f, 0.95f});

                // Project nearby movers onto the 3D holographic slab (range = 240 world units)
                float pyaw = glm::radians(sim.yaw_deg() - 90.0f);
                float cy = std::cos(pyaw), sy = std::sin(pyaw);
                for (const auto& m : sim.movers()) {
                    if (m.crashed && !m.huffman_available) continue;
                    float mx = static_cast<float>(m.x) / 65536.0f - px;
                    float my = static_cast<float>(m.y) / 65536.0f - py;
                    // Rotate into player-heading-up frame
                    float rx_u = mx * cy + my * sy;
                    float ry_u = -mx * sy + my * cy;
                    float nx = rx_u / 240.0f;
                    float ny = ry_u / 240.0f;
                    if (std::abs(nx) > 0.95f || std::abs(ny) > 0.95f) continue;
                    glm::vec3 pip_p = h_center + h_rt * (nx * kHalf) + h_fw * (ny * kHalf) + h_up * 0.012f;
                    glm::vec4 pcol = m.crashed ? glm::vec4(0.30f, 0.95f, 1.0f, 0.90f)
                                   : (m.cid >= 6 ? glm::vec4(1.0f, 0.25f, 0.95f, 0.98f)
                                   : (m.alarmed ? glm::vec4(1.0f, 0.22f, 0.18f, 0.95f)
                                                : glm::vec4(1.0f, 0.78f, 0.20f, 0.85f)));
                    push_octahedron(pip_p, (m.cid >= 6) ? 0.008f : 0.0045f, t * 3.0f, pcol);
                }
            }
        }

        // 4c. Physical 3D Holographic Radial Weapon Wheel around dominant wrist when held open
        if (dom_valid && opts.weapon_wheel_open) {
            static constexpr int kWheelWeapons[8] = {
                WPN_STANDARD, WPN_BOOMERANG, WPN_HEX, WPN_NUKE,
                WPN_STUNYA, WPN_PUSHYA, WPN_ICE, WPN_SWITCHYA
            };
            glm::vec3 w_fwd = dom_rot * glm::vec3(0.0f, 0.0f, -1.0f);
            glm::vec3 w_rt = dom_rot * glm::vec3(1.0f, 0.0f, 0.0f);
            glm::vec3 w_up = dom_rot * glm::vec3(0.0f, 1.0f, 0.0f);
            glm::vec3 center = dom_pos + w_fwd * 0.22f;
            constexpr float kRad = 0.115f;
            constexpr float kStep = 6.28318530718f / 8.0f;
            for (int i = 0; i < 8; ++i) {
                float a = i * kStep;
                glm::vec3 node = center + (w_rt * std::cos(a) + w_up * std::sin(a)) * kRad;
                int wid = kWheelWeapons[i];
                bool has = (wid == WPN_STANDARD) || sim.infinite_ammo() || sim.save().have_ammo(wid) > 0;
                bool sel = (i == opts.weapon_wheel_hover);
                glm::vec4 nc = weapon_fx_color(wid, true);
                if (!has) nc = {0.25f, 0.28f, 0.34f, 0.40f};
                else if (sel) nc = {1.0f, 1.0f, 1.0f, 0.98f};
                push_octahedron(node, sel ? 0.022f : 0.013f, t * (sel ? 7.0f : 2.5f) + a, nc);
                float a_next = (i + 1) * kStep;
                glm::vec3 node_next = center + (w_rt * std::cos(a_next) + w_up * std::sin(a_next)) * kRad;
                push_beam(node, node_next, sel ? 0.004f : 0.002f, {0.20f, 0.85f, 1.0f, 0.45f});
            }
        }
    }

    // 5. Diegetic 3D Floating Damage Numbers & Rank-Up Popups (7-segment neon vector digits)
    if (opts.damage_popups) {
        // 7-segment bitmask per digit 0..9: bit0=top, 1=tr, 2=br, 3=bot, 4=bl, 5=tl, 6=mid
        static constexpr uint8_t kSegs[10] = {
            0x3Fu, 0x06u, 0x5Bu, 0x4Fu, 0x66u, 0x6Du, 0x7Du, 0x07u, 0x7Fu, 0x6Fu
        };
        const uint64_t now = sim.tick_count();
        glm::vec3 cam_r = glm::normalize(glm::cross(opts.cam_forward_m, glm::vec3(0.0f, 1.0f, 0.0f)));
        if (!std::isfinite(cam_r.x)) cam_r = {1.0f, 0.0f, 0.0f};
        const glm::vec3 cam_u(0.0f, 1.0f, 0.0f);

        for (const auto& dp : sim.combat().damage_popups()) {
            if (!dp.active || now >= dp.expire_tick) continue;
            float dur = static_cast<float>(std::max<uint64_t>(1, dp.expire_tick - dp.spawn_tick));
            float frac = std::clamp(static_cast<float>(now - dp.spawn_tick) / dur, 0.0f, 1.0f);
            float alpha_p = (frac < 0.7f) ? 0.96f : (1.0f - (frac - 0.7f) / 0.3f) * 0.96f;

            glm::vec3 base_m = world_to_vk(dp.wx, dp.wy, dp.wz + frac * 6.5f);
            glm::vec4 col = dp.is_rank_up ? glm::vec4(1.0f, 0.90f, 0.20f, alpha_p)
                          : (dp.is_crit ? glm::vec4(1.0f, 0.32f, 0.18f, alpha_p)
                                        : glm::vec4(0.32f, 0.96f, 1.0f, alpha_p));

            if (dp.is_rank_up) {
                // Golden ascending chevron crown for Rank Promotion!
                float s = 0.55f;
                push_beam(base_m - cam_r * s + cam_u * 0.4f, base_m + cam_u * 0.95f, 0.045f, col);
                push_beam(base_m + cam_r * s + cam_u * 0.4f, base_m + cam_u * 0.95f, 0.045f, col);
            }

            int val = std::clamp(dp.amount, 0, 999);
            int digits[3];
            int nd = 0;
            if (val == 0) digits[nd++] = 0;
            else {
                int tmp = val;
                while (tmp > 0 && nd < 3) { digits[nd++] = tmp % 10; tmp /= 10; }
            }
            float dw = dp.is_crit ? 0.24f : 0.18f;
            float dh = dp.is_crit ? 0.38f : 0.28f;
            float spacing = dw * 1.45f;
            float start_x = -0.5f * static_cast<float>(nd - 1) * spacing;
            for (int di = 0; di < nd; ++di) {
                int d = digits[nd - 1 - di];
                uint8_t mask = kSegs[d];
                glm::vec3 o = base_m + cam_r * (start_x + di * spacing);
                glm::vec3 tl = o - cam_r * (dw * 0.5f) + cam_u * (dh * 0.5f);
                glm::vec3 tr = o + cam_r * (dw * 0.5f) + cam_u * (dh * 0.5f);
                glm::vec3 ml = o - cam_r * (dw * 0.5f);
                glm::vec3 mr = o + cam_r * (dw * 0.5f);
                glm::vec3 bl = o - cam_r * (dw * 0.5f) - cam_u * (dh * 0.5f);
                glm::vec3 br = o + cam_r * (dw * 0.5f) - cam_u * (dh * 0.5f);
                float th = dp.is_crit ? 0.032f : 0.024f;
                if (mask & 0x01u) push_beam(tl, tr, th, col);
                if (mask & 0x02u) push_beam(tr, mr, th, col);
                if (mask & 0x04u) push_beam(mr, br, th, col);
                if (mask & 0x08u) push_beam(bl, br, th, col);
                if (mask & 0x10u) push_beam(ml, bl, th, col);
                if (mask & 0x20u) push_beam(tl, ml, th, col);
                if (mask & 0x40u) push_beam(ml, mr, th, col);
            }
        }
    }

    fx_index_count_ = static_cast<uint32_t>(fx_inds_cpu_.size());
    if (fx_index_count_ > 0 && fx_vb_.mapped && fx_ib_.mapped) {
        std::memcpy(fx_vb_.mapped, fx_verts_cpu_.data(), fx_verts_cpu_.size() * sizeof(FxVertex));
        std::memcpy(fx_ib_.mapped, fx_inds_cpu_.data(), fx_inds_cpu_.size() * sizeof(uint32_t));
    }
}

void VkWorldRenderer::prepare_frame(const WorldB3D& world,
                                    const FloorAssets& floor,
                                    const WorldSim& sim,
                                    float alpha,
                                    const glm::vec3& eye_pos_m,
                                    const glm::vec3& cam_right_horiz,
                                    const VrHandVisual* vr_hands,
                                    const WorldRenderOptions* opts_ptr) {
    WorldRenderOptions default_opts{};
    const WorldRenderOptions& opts = opts_ptr ? *opts_ptr : default_opts;
    use_crisp_textures_ = opts.crisp_textures;
    last_character_mode_ = opts.character_mode;
    char3d_verts_cpu_.clear();
    char3d_inds_cpu_.clear();
    float px = sim.interp_x(alpha);
    float py = sim.interp_y(alpha);
    double t_sec = sim.sim_time_sec();
    last_time_sec_ = static_cast<float>(t_sec);
    int lake_phase = sim.lake_phase();

    // 1. Rebuild 35x35 floor tile patch around player
    floor_verts_cpu_.clear();
    floor_inds_cpu_.clear();
    constexpr int kRadius = 17;
    int center_tx = static_cast<int>(std::floor(px / static_cast<float>(FloorAssets::kTileSize)));
    int center_ty = static_cast<int>(std::floor(py / static_cast<float>(FloorAssets::kTileSize)));

    for (int dy = -kRadius; dy <= kRadius; ++dy) {
        for (int dx = -kRadius; dx <= kRadius; ++dx) {
            float x0 = static_cast<float>((center_tx + dx) * FloorAssets::kTileSize);
            float y0 = static_cast<float>((center_ty + dy) * FloorAssets::kTileSize);
            float x1 = x0 + static_cast<float>(FloorAssets::kTileSize);
            float y1 = y0 + static_cast<float>(FloorAssets::kTileSize);
            uint8_t tile = floor.tile_at_world(x0 + 8.0f, y0 + 8.0f);
            if (tile >= 15) continue;

            const AtlasRect& r = override_floor_rect_.valid
                                     ? override_floor_rect_
                                     : ((tile == 9) ? lake_rects_[static_cast<size_t>(lake_phase & 3)]
                                                    : floor_rects_[tile]);
            if (!r.valid) continue;

            glm::vec3 p0 = world_to_vk(x0, y0, 0.0f);
            glm::vec3 p1 = world_to_vk(x1, y0, 0.0f);
            glm::vec3 p2 = world_to_vk(x1, y1, 0.0f);
            glm::vec3 p3 = world_to_vk(x0, y1, 0.0f);
            float floor_tag = (!override_floor_rect_.valid && tile == 9) ? 0.25f : 0.0f;

            uint32_t base = static_cast<uint32_t>(floor_verts_cpu_.size());
            floor_verts_cpu_.push_back({{p0.x, p0.y, p0.z}, {r.u0, r.v0}, 1.0f, floor_tag});
            floor_verts_cpu_.push_back({{p1.x, p1.y, p1.z}, {r.u1, r.v0}, 1.0f, floor_tag});
            floor_verts_cpu_.push_back({{p2.x, p2.y, p2.z}, {r.u1, r.v1}, 1.0f, floor_tag});
            floor_verts_cpu_.push_back({{p3.x, p3.y, p3.z}, {r.u0, r.v1}, 1.0f, floor_tag});
            floor_inds_cpu_.push_back(base + 0);
            floor_inds_cpu_.push_back(base + 1);
            floor_inds_cpu_.push_back(base + 2);
            floor_inds_cpu_.push_back(base + 0);
            floor_inds_cpu_.push_back(base + 2);
            floor_inds_cpu_.push_back(base + 3);
        }
    }

    // 1b. 360-degree VR Scrolling Cloud Dome (LongCloud.cel / Loki StadiumCloud.cel)
    const AtlasRect& sky_r = (use_stadium_cloud_ && stadium_cloud_rect_.valid) ? stadium_cloud_rect_ : cloud_rect_;
    if (sky_r.valid) {
        constexpr int kSkySegs = 24;
        constexpr float kSkyRadius = 195.0f;
        constexpr float kSkyBotZ = 22.0f;
        constexpr float kSkyTopZ = 98.0f;
        constexpr float kTwoPi = 6.28318530718f;
        float drift = static_cast<float>(std::fmod(t_sec * 0.015, 1.0));
        for (int i = 0; i < kSkySegs; ++i) {
            float a0 = (static_cast<float>(i) / kSkySegs + drift) * kTwoPi;
            float a1 = (static_cast<float>(i + 1) / kSkySegs + drift) * kTwoPi;
            float wx0 = px + std::cos(a0) * kSkyRadius;
            float wy0 = py + std::sin(a0) * kSkyRadius;
            float wx1 = px + std::cos(a1) * kSkyRadius;
            float wy1 = py + std::sin(a1) * kSkyRadius;

            // Tile the cloud strip 4 times around the 360-deg horizon
            float t0 = std::fmod(static_cast<float>(i) * (4.0f / kSkySegs), 1.0f);
            float t1 = t0 + (4.0f / kSkySegs);
            if (t1 > 1.0f) t1 = 1.0f;
            float u0 = sky_r.u0 + (sky_r.u1 - sky_r.u0) * t0;
            float u1 = sky_r.u0 + (sky_r.u1 - sky_r.u0) * t1;

            glm::vec3 bl = world_to_vk(wx0, wy0, kSkyBotZ);
            glm::vec3 br = world_to_vk(wx1, wy1, kSkyBotZ);
            glm::vec3 tr = world_to_vk(wx1, wy1, kSkyTopZ);
            glm::vec3 tl = world_to_vk(wx0, wy0, kSkyTopZ);

            uint32_t base = static_cast<uint32_t>(floor_verts_cpu_.size());
            floor_verts_cpu_.push_back({{tl.x, tl.y, tl.z}, {u0, sky_r.v0}, 0.85f, 0.50f});
            floor_verts_cpu_.push_back({{tr.x, tr.y, tr.z}, {u1, sky_r.v0}, 0.85f, 0.50f});
            floor_verts_cpu_.push_back({{br.x, br.y, br.z}, {u1, sky_r.v1}, 0.85f, 0.50f});
            floor_verts_cpu_.push_back({{bl.x, bl.y, bl.z}, {u0, sky_r.v1}, 0.85f, 0.50f});
            floor_inds_cpu_.push_back(base + 0);
            floor_inds_cpu_.push_back(base + 1);
            floor_inds_cpu_.push_back(base + 2);
            floor_inds_cpu_.push_back(base + 0);
            floor_inds_cpu_.push_back(base + 2);
            floor_inds_cpu_.push_back(base + 3);
        }
    }
    floor_index_count_ = static_cast<uint32_t>(floor_inds_cpu_.size());
    arena_prop_index_start_ = floor_index_count_;
    arena_prop_index_count_ = 0;

    glm::vec3 right_dir = glm::normalize(glm::vec3(cam_right_horiz.x, 0.0f, cam_right_horiz.z));
    if (!std::isfinite(right_dir.x)) right_dir = {1.0f, 0.0f, 0.0f};
    const glm::vec3 up_dir = {0.0f, 1.0f, 0.0f};
    constexpr float s = WorldSim::kWorldToMeters;

    // 1c. Signature animated boss-arena props (waterfall, plasma, torches, gears, fireplace, flames, flags)
    if (!arena_prop_rects_.empty()) {
        size_t fi = static_cast<size_t>(t_sec * 10.0) % arena_prop_rects_.size();
        const AtlasRect& pr = arena_prop_rects_[fi];
        if (pr.valid) {
            constexpr float kPropCoords[4][2] = {{-52.0f, 52.0f}, {52.0f, 52.0f}, {-52.0f, -52.0f}, {52.0f, -52.0f}};
            constexpr float kPropW = 18.0f;
            constexpr float kPropH = 26.0f;
            for (const auto& xy : kPropCoords) {
                if (floor_verts_cpu_.size() / 4 >= kMaxFloorQuads) break;
                glm::vec3 base_m = world_to_vk(xy[0], xy[1], 0.0f);
                float half_w = 0.5f * kPropW * s;
                float full_h = kPropH * s;
                glm::vec3 bl = base_m - right_dir * half_w;
                glm::vec3 br = base_m + right_dir * half_w;
                glm::vec3 tr = br + up_dir * full_h;
                glm::vec3 tl = bl + up_dir * full_h;
                uint32_t base = static_cast<uint32_t>(floor_verts_cpu_.size());
                floor_verts_cpu_.push_back({{tl.x, tl.y, tl.z}, {pr.u0, pr.v0}, 1.0f, 1.0f});
                floor_verts_cpu_.push_back({{tr.x, tr.y, tr.z}, {pr.u1, pr.v0}, 1.0f, 1.0f});
                floor_verts_cpu_.push_back({{br.x, br.y, br.z}, {pr.u1, pr.v1}, 1.0f, 1.0f});
                floor_verts_cpu_.push_back({{bl.x, bl.y, bl.z}, {pr.u0, pr.v1}, 1.0f, 1.0f});
                floor_inds_cpu_.push_back(base + 0);
                floor_inds_cpu_.push_back(base + 1);
                floor_inds_cpu_.push_back(base + 2);
                floor_inds_cpu_.push_back(base + 0);
                floor_inds_cpu_.push_back(base + 2);
                floor_inds_cpu_.push_back(base + 3);
            }
            arena_prop_index_count_ = static_cast<uint32_t>(floor_inds_cpu_.size()) - arena_prop_index_start_;
        }
    }

    if (!floor_inds_cpu_.empty() && floor_vb_.mapped && floor_ib_.mapped &&
        floor_verts_cpu_.size() <= kMaxFloorQuads * 4 && floor_inds_cpu_.size() <= kMaxFloorQuads * 6) {
        std::memcpy(floor_vb_.mapped, floor_verts_cpu_.data(), floor_verts_cpu_.size() * sizeof(WorldVertex));
        std::memcpy(floor_ib_.mapped, floor_inds_cpu_.data(), floor_inds_cpu_.size() * sizeof(uint32_t));
    }

    // 2. Rebuild upright cylindrical billboards (props, trees/items, living movers)
    sprite_verts_cpu_.clear();
    sprite_inds_cpu_.clear();
    const float max_d2 = (sim.draw_distance() + 40.0f) * (sim.draw_distance() + 40.0f);

    auto emit_billboard = [&](float wx, float wy, float wz, float w_units, float h_units,
                              const AtlasRect& r, bool mirror_u, bool bright, float v_crop_bottom = 0.0f,
                              float shade = 1.0f) {
        if (!r.valid || sprite_verts_cpu_.size() / 4 >= kMaxSpriteQuads) return;
        glm::vec3 base_m = world_to_vk(wx, wy, wz);
        float half_w = 0.5f * w_units * s;
        float full_h = h_units * s * (1.0f - v_crop_bottom);
        glm::vec3 bl = base_m - right_dir * half_w;
        glm::vec3 br = base_m + right_dir * half_w;
        glm::vec3 tr = br + up_dir * full_h;
        glm::vec3 tl = bl + up_dir * full_h;

        float u_left = mirror_u ? r.u1 : r.u0;
        float u_right = mirror_u ? r.u0 : r.u1;
        float v_bot = r.v0 + (r.v1 - r.v0) * (1.0f - v_crop_bottom);
        float br_flag = bright ? 1.0f : 0.0f;

        uint32_t base = static_cast<uint32_t>(sprite_verts_cpu_.size());
        sprite_verts_cpu_.push_back({{tl.x, tl.y, tl.z}, {u_left, r.v0}, shade, br_flag});
        sprite_verts_cpu_.push_back({{tr.x, tr.y, tr.z}, {u_right, r.v0}, shade, br_flag});
        sprite_verts_cpu_.push_back({{br.x, br.y, br.z}, {u_right, v_bot}, shade, br_flag});
        sprite_verts_cpu_.push_back({{bl.x, bl.y, bl.z}, {u_left, v_bot}, shade, br_flag});
        sprite_inds_cpu_.push_back(base + 0);
        sprite_inds_cpu_.push_back(base + 1);
        sprite_inds_cpu_.push_back(base + 2);
        sprite_inds_cpu_.push_back(base + 0);
        sprite_inds_cpu_.push_back(base + 2);
        sprite_inds_cpu_.push_back(base + 3);
    };

    for (const auto& it : world.items) {
        if (it.from_bank) continue;
        float dx = it.x - px, dy = it.y - py;
        if (dx * dx + dy * dy > max_d2) continue;
        if (it.oid >= 0 && static_cast<size_t>(it.oid) < static_obj_rects_.size()) {
            emit_billboard(it.x, it.y, it.z, it.w, it.h, static_obj_rects_[static_cast<size_t>(it.oid)], false, false);
        }
    }

    for (const auto& pr : world.props) {
        float dx = pr.x - px, dy = pr.y - py;
        if (dx * dx + dy * dy > max_d2) continue;
        if (pr.oid >= 27) continue;
        const auto& frames = prop_anim_rects_[pr.oid];
        if (frames.empty()) continue;

        size_t fi = 0;
        if (pr.sub == 6) {
            constexpr double kRate = static_cast<double>(0x2222) / 65536.0;
            fi = static_cast<size_t>(t_sec * 59.94 * kRate) % frames.size();
        } else {
            int sector = pr.k ? (256 / pr.k) : 256;
            int ang = (WorldSim::atan2_3do(static_cast<int>(pr.x - px), static_cast<int>(pr.y - py))
                       - (pr.face - sector / 2) + 128) & 0xff;
            fi = static_cast<size_t>(ang / sector) % frames.size();
        }
        emit_billboard(pr.x, pr.y, pr.z, pr.w, pr.h, frames[fi], false, pr.bright);
    }

    // 2c. Living movers (skip crashed movers — their Huffman static is drawn in FX pass!)
    for (const auto& m : sim.movers()) {
        if (m.crashed) continue;
        float mx = static_cast<float>(m.prev_x + static_cast<int32_t>((m.x - m.prev_x) * alpha)) / 65536.0f;
        float my = static_cast<float>(m.prev_y + static_cast<int32_t>((m.y - m.prev_y) * alpha)) / 65536.0f;
        float dx = mx - px, dy = my - py;
        if (dx * dx + dy * dy > max_d2) continue;
        if (m.cid < 0 || m.cid >= 19) continue;
        const auto& frames = char_run_rects_[static_cast<size_t>(m.cid)];
        if (frames.empty()) continue;

        int heading_byte = (m.heading >> 16) & 0xff;
        int ang = (WorldSim::atan2_3do(static_cast<int>(mx - px), static_cast<int>(my - py))
                   - (heading_byte - 16) + 128) & 0xff;
        int view = (ang / 32) & 7;
        bool mirror = false;
        if (char_mirrors_views(m.cid) && view >= 5) {
            view = 8 - view;
            mirror = true;
        }
        // Chameleon stealth cloak: invisible beyond 45 units, ghostly silhouette up close
        if (m.cloaked && (dx * dx + dy * dy) > 45.0f * 45.0f) continue;

        // Expressive animation state selection: Special -> Hit -> Strike -> Stand -> Run turntable
        auto pick_valid_anim = [&](const std::vector<AtlasRect>& arr, size_t idx) -> const AtlasRect* {
            if (arr.empty()) return nullptr;
            size_t n = arr.size();
            const AtlasRect& cand = arr[idx % n];
            if (cand.valid) return &cand;
            for (const auto& r : arr) {
                if (r.valid) return &r;
            }
            return nullptr;
        };

        const AtlasRect* chosen_rect = nullptr;
        const size_t anim_step = static_cast<size_t>(t_sec * 10.0);
        const size_t cid_u = static_cast<size_t>(m.cid);
        if (m.special_anim_active) {
            chosen_rect = pick_valid_anim(char_special_rects_[cid_u], anim_step);
        } else if (sim.tick_count() < m.hit_anim_until_tick) {
            chosen_rect = pick_valid_anim(char_hit_rects_[cid_u], anim_step);
        } else if (sim.tick_count() < m.strike_anim_until_tick) {
            chosen_rect = pick_valid_anim(char_strike_rects_[cid_u], anim_step);
        } else if (m.gait == 0) {
            chosen_rect = pick_valid_anim(char_stand_rects_[cid_u], static_cast<size_t>(view));
        }

        size_t fi = static_cast<size_t>(view * 8 + (m.phase & 7)) % frames.size();
        const AtlasRect& final_rect = chosen_rect ? *chosen_rect : frames[fi];
        float crop = m.in_lake ? 0.45f : 0.0f;
        float shade = 1.0f;
        bool bright = m.frozen;
        if (m.cloaked) {
            shade = 0.22f;
        } else if (sim.tick_count() < m.hit_anim_until_tick) {
            bright = true;
            shade = 1.35f;
        } else if (m.frozen || m.stunned) {
            shade = 0.55f + 0.45f * std::sin(static_cast<float>(t_sec) * 14.0f);
        }

        // Method 1: Full 360-degree rigged & animated 3D model when enabled and loaded for this character
        if (opts.character_mode == 2 && char_models_ && char_models_->has_model(m.cid) &&
            char3d_rects_[cid_u].valid && char3d_vb_.mapped && char3d_ib_.mapped) {
            const CharacterModel& mdl = char_models_->model(m.cid);
            if (char3d_verts_cpu_.size() + mdl.vertices.size() <= kMaxChar3DVerts &&
                char3d_inds_cpu_.size() + mdl.indices.size() <= kMaxChar3DInds) {
                // Choose animation clip: 0=Idle, 1=Run, 2=Strike, 3=Hit
                uint32_t clip = (m.gait == 0) ? 0u : 1u;
                float anim_t = static_cast<float>(t_sec) * ((m.gait == 0) ? 0.55f : 1.35f);
                if (sim.tick_count() < m.hit_anim_until_tick && mdl.num_clips >= 4) {
                    clip = 3u;
                    anim_t = static_cast<float>(t_sec) * 2.2f;
                } else if ((sim.tick_count() < m.strike_anim_until_tick || m.special_anim_active) && mdl.num_clips >= 3) {
                    clip = 2u;
                    anim_t = static_cast<float>(t_sec) * 1.8f;
                }

                std::array<glm::mat4, CharacterModel::kMaxBones> bones{};
                mdl.eval_pose(clip, anim_t, bones);

                const float yaw = static_cast<float>(heading_byte) * (6.2831853f / 256.0f);
                const float cy = std::cos(yaw);
                const float sy = std::sin(yaw);
                const float world_scale = m.height / 1.85f;
                const float base_z = m.ground_offset - (m.in_lake ? (m.height * 0.32f) : 0.0f);
                const AtlasRect& tr = char3d_rects_[cid_u];
                const float du = tr.u1 - tr.u0;
                const float dv = tr.v1 - tr.v0;
                const uint32_t base_v = static_cast<uint32_t>(char3d_verts_cpu_.size());
                const float bright_f = bright ? 1.0f : 0.0f;

                for (const auto& v : mdl.vertices) {
                    glm::vec4 lp(v.pos[0], v.pos[1], v.pos[2], 1.0f);
                    glm::vec3 ln(v.norm[0], v.norm[1], v.norm[2]);
                    glm::vec3 sp(0.0f);
                    glm::vec3 sn(0.0f);
                    for (int k = 0; k < 4; ++k) {
                        if (v.weights[k] == 0) continue;
                        float w = static_cast<float>(v.weights[k]) * (1.0f / 255.0f);
                        const glm::mat4& bm = bones[v.joints[k]];
                        sp += glm::vec3(bm * lp) * w;
                        sn += (glm::mat3(bm) * ln) * w;
                    }
                    // Rotate into Immercenary world space (X=East, Y=North, Z=Up)
                    float wx = mx + (sp.x * cy + sp.y * sy) * world_scale;
                    float wy = my + (-sp.x * sy + sp.y * cy) * world_scale;
                    float wz = base_z + sp.z * world_scale;
                    glm::vec3 vp = world_to_vk(wx, wy, wz);

                    float wnx = sn.x * cy + sn.y * sy;
                    float wny = -sn.x * sy + sn.y * cy;
                    float wnz = sn.z;
                    float nlen = std::sqrt(wnx * wnx + wny * wny + wnz * wnz) + 1e-5f;
                    // Directional hemisphere shading + mover tint
                    float ndl = (wnx * 0.40f + wny * 0.35f + wnz * 0.85f) / nlen;
                    float vshade = shade * (0.62f + 0.42f * std::clamp(ndl * 0.5f + 0.5f, 0.0f, 1.0f));

                    float u = tr.u0 + std::clamp(v.uv[0], 0.0f, 1.0f) * du;
                    float vv = tr.v0 + std::clamp(v.uv[1], 0.0f, 1.0f) * dv;
                    char3d_verts_cpu_.push_back({{vp.x, vp.y, vp.z}, {u, vv}, vshade, bright_f});
                }
                for (uint32_t idx : mdl.indices) {
                    char3d_inds_cpu_.push_back(base_v + idx);
                }
                continue;  // Skip 2D billboard when 3D model rendered!
            }
        }

        emit_billboard(mx, my, m.ground_offset, m.width, m.height, final_rect, mirror, bright, crop, shade);
    }

    sprite_index_count_ = static_cast<uint32_t>(sprite_inds_cpu_.size());
    if (sprite_index_count_ > 0 && sprite_vb_.mapped && sprite_ib_.mapped &&
        sprite_verts_cpu_.size() <= kMaxSpriteQuads * 4 && sprite_inds_cpu_.size() <= kMaxSpriteQuads * 6) {
        std::memcpy(sprite_vb_.mapped, sprite_verts_cpu_.data(), sprite_verts_cpu_.size() * sizeof(WorldVertex));
        std::memcpy(sprite_ib_.mapped, sprite_inds_cpu_.data(), sprite_inds_cpu_.size() * sizeof(uint32_t));
    }

    char3d_index_count_ = static_cast<uint32_t>(char3d_inds_cpu_.size());
    if (char3d_index_count_ > 0 && char3d_vb_.mapped && char3d_ib_.mapped &&
        char3d_verts_cpu_.size() <= kMaxChar3DVerts && char3d_inds_cpu_.size() <= kMaxChar3DInds) {
        std::memcpy(char3d_vb_.mapped, char3d_verts_cpu_.data(), char3d_verts_cpu_.size() * sizeof(WorldVertex));
        std::memcpy(char3d_ib_.mapped, char3d_inds_cpu_.data(), char3d_inds_cpu_.size() * sizeof(uint32_t));
    }

    // 3. Update dynamic Lighting UBO (16 point lights, flashlight cone, mood, contact shadows)
    build_lighting_ubo(world, sim, alpha, eye_pos_m, vr_hands, opts);

    // 4. Build 3D FX geometry (bolts, beams, explosions, weather, ripples, Huffmans, VR cyber-arm & smart laser)
    build_fx_geometry(world, floor, sim, alpha, vr_hands, opts);
}

void VkWorldRenderer::record_draw(VkCommandBuffer cb,
                                  VkExtent2D extent,
                                  const glm::mat4& view_proj,
                                  const glm::vec3& eye_pos_m,
                                  const WorldSim& sim) const {
    if (pipeline_ == VK_NULL_HANDLE) return;

    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = 0.0f;
    vp.width = static_cast<float>(extent.width);
    vp.height = static_cast<float>(extent.height);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(cb, 0, 1, &vp);

    VkRect2D sc{{0, 0}, extent};
    vkCmdSetScissor(cb, 0, 1, &sc);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);

    VkDescriptorSet wf_ds = use_crisp_textures_ ? wall_floor_tex_.desc_set_nearest : wall_floor_tex_.desc_set_linear;
    VkDescriptorSet sp_ds = use_crisp_textures_ ? sprite_tex_.desc_set_nearest : sprite_tex_.desc_set_linear;

    PushConstants pc{};
    pc.view_proj = view_proj;
    pc.eye_pos_fog_end = {eye_pos_m.x, eye_pos_m.y, eye_pos_m.z, sim.draw_distance() * WorldSim::kWorldToMeters};
    pc.fog_color_start = {0.02f, 0.03f, 0.07f, 130.0f * WorldSim::kWorldToMeters};
    pc.flags = {0.0f, 0.35f + 0.65f * (static_cast<float>(sim.city_power_level()) / 7.0f), last_time_sec_, 0.0f};

    VkDeviceSize zero_off = 0;

    // Pass 1: Static City Walls (pass_kind = 0.0 -> ground contact AO enabled)
    if (wall_index_count_ > 0 && wall_vb_.buffer != VK_NULL_HANDLE && wall_ib_.buffer != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                                0, 1, &wf_ds, 0, nullptr);
        vkCmdPushConstants(cb, pipeline_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(cb, 0, 1, &wall_vb_.buffer, &zero_off);
        vkCmdBindIndexBuffer(cb, wall_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, wall_index_count_, 1, 0, 0, 0);
    }

    // Pass 2: Dynamic Floor Patch + Animated Lake + 360-deg VR Cloud Dome (pass_kind = 1.0 -> blob shadows)
    if (floor_index_count_ > 0 && floor_vb_.buffer != VK_NULL_HANDLE && floor_ib_.buffer != VK_NULL_HANDLE) {
        pc.flags.w = 1.0f;
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                                0, 1, &wf_ds, 0, nullptr);
        vkCmdPushConstants(cb, pipeline_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(cb, 0, 1, &floor_vb_.buffer, &zero_off);
        vkCmdBindIndexBuffer(cb, floor_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, floor_index_count_, 1, 0, 0, 0);

        // Pass 2b: Alpha-cutout Boss Arena Signature Props (same atlas & buffers)
        if (arena_prop_index_count_ > 0) {
            pc.flags.x = 0.5f;
            pc.flags.w = 2.0f;
            vkCmdPushConstants(cb, pipeline_layout_,
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, sizeof(pc), &pc);
            vkCmdDrawIndexed(cb, arena_prop_index_count_, 1, arena_prop_index_start_, 0, 0);
        }
    }

    // Pass 3: Billboards — Props, Procedural Trees, Item Spawns, Living Movers
    // (pass_kind = 3.0 enables Method 2: 2.5D Depth-Relief normal-mapped parallax shading!)
    if (sprite_index_count_ > 0) {
        pc.flags.x = 0.5f;
        pc.flags.w = (last_character_mode_ == 1) ? 3.0f : 2.0f;
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                                0, 1, &sp_ds, 0, nullptr);
        vkCmdPushConstants(cb, pipeline_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(cb, 0, 1, &sprite_vb_.buffer, &zero_off);
        vkCmdBindIndexBuffer(cb, sprite_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, sprite_index_count_, 1, 0, 0, 0);
    }

    // Pass 3b: Method 1 — Full 360-degree Rigged & Animated 3D Character Models (1 batched draw call!)
    if (char3d_index_count_ > 0 && char3d_tex_.image != VK_NULL_HANDLE &&
        char3d_vb_.buffer != VK_NULL_HANDLE && char3d_ib_.buffer != VK_NULL_HANDLE) {
        VkDescriptorSet c3d_ds = use_crisp_textures_ ? char3d_tex_.desc_set_nearest : char3d_tex_.desc_set_linear;
        pc.flags.x = 0.0f;
        pc.flags.w = 0.0f;
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                                0, 1, &c3d_ds, 0, nullptr);
        vkCmdPushConstants(cb, pipeline_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(cb, 0, 1, &char3d_vb_.buffer, &zero_off);
        vkCmdBindIndexBuffer(cb, char3d_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, char3d_index_count_, 1, 0, 0, 0);
    }

    // Pass 4: Alpha-blended 3D FX (bolts, beams, explosions, weather, ripples, Huffmans, VR cyber-arm & laser)
    if (fx_index_count_ > 0 && fx_pipeline_ != VK_NULL_HANDLE) {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, fx_pipeline_);
        FxPushConstants fpc{view_proj};
        vkCmdPushConstants(cb, fx_pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(fpc), &fpc);
        vkCmdBindVertexBuffers(cb, 0, 1, &fx_vb_.buffer, &zero_off);
        vkCmdBindIndexBuffer(cb, fx_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, fx_index_count_, 1, 0, 0, 0);
    }
}

void VkWorldRenderer::shutdown(VkContext& vk) {
    if (vk.device() == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(vk.device());
    destroy_buffer(vk, wall_vb_);
    destroy_buffer(vk, wall_ib_);
    destroy_buffer(vk, floor_vb_);
    destroy_buffer(vk, floor_ib_);
    destroy_buffer(vk, sprite_vb_);
    destroy_buffer(vk, sprite_ib_);
    destroy_buffer(vk, char3d_vb_);
    destroy_buffer(vk, char3d_ib_);
    destroy_buffer(vk, fx_vb_);
    destroy_buffer(vk, fx_ib_);
    destroy_buffer(vk, lighting_ubo_);
    destroy_texture(vk, wall_floor_tex_);
    destroy_texture(vk, sprite_tex_);
    destroy_texture(vk, char3d_tex_);
    if (fx_pipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(vk.device(), fx_pipeline_, nullptr);
    if (fx_pipeline_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(vk.device(), fx_pipeline_layout_, nullptr);
    if (pipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(vk.device(), pipeline_, nullptr);
    if (pipeline_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(vk.device(), pipeline_layout_, nullptr);
    if (sampler_linear_ != VK_NULL_HANDLE) vkDestroySampler(vk.device(), sampler_linear_, nullptr);
    if (sampler_nearest_ != VK_NULL_HANDLE) vkDestroySampler(vk.device(), sampler_nearest_, nullptr);
    if (desc_pool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(vk.device(), desc_pool_, nullptr);
    if (desc_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(vk.device(), desc_layout_, nullptr);
    fx_pipeline_ = VK_NULL_HANDLE;
    fx_pipeline_layout_ = VK_NULL_HANDLE;
    pipeline_ = VK_NULL_HANDLE;
    pipeline_layout_ = VK_NULL_HANDLE;
    sampler_linear_ = VK_NULL_HANDLE;
    sampler_nearest_ = VK_NULL_HANDLE;
    desc_pool_ = VK_NULL_HANDLE;
    desc_layout_ = VK_NULL_HANDLE;
}

}  // namespace im
