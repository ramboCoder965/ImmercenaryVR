#include "render/vk_hud.h"
#include "core/localization.h"
#include "core/log.h"
#include "render/shaders_spv.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace im {

namespace {

constexpr float kPi = 3.14159265358979323846f;

struct HudPush {
    glm::mat4 mvp;
};

}  // namespace

bool VkHud::load_assets(const OperaVfs& vfs) {
    fonts_.load_all(vfs);

    // Load real 3DO weapon icons from Perfect/Weapons/AllWeaponIcons (best-effort)
    std::vector<uint8_t> raw;
    if (vfs.read_file("Perfect/Weapons/AllWeaponIcons", raw)) {
        decode_cel_file(raw, weapon_icons_);
        IM_LOGI("VkHud: decoded %zu weapon icon frames from AllWeaponIcons", weapon_icons_.size());
    }
    canvas_.assign(static_cast<size_t>(kHudW * kHudH * 4), 0);
    return fonts_.loaded_count() > 0;
}

bool VkHud::create_pipelines(VkContext& vk) {
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo dslci{};
    dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dslci.bindingCount = 1;
    dslci.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(vk.device(), &dslci, nullptr, &desc_layout_) != VK_SUCCESS) return false;

    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 2;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &pool_size;
    if (vkCreateDescriptorPool(vk.device(), &dpci, nullptr, &desc_pool_) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(vk.device(), &sci, nullptr, &sampler_) != VK_SUCCESS) return false;

    VkPushConstantRange pcr{};
    pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pcr.offset = 0;
    pcr.size = sizeof(HudPush);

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

    VkShaderModule vert = make_shader(kHudVertSpv, sizeof(kHudVertSpv));
    VkShaderModule frag = make_shader(kHudFragSpv, sizeof(kHudFragSpv));
    if (!vert || !frag) return false;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    VkVertexInputBindingDescription vbind{0, sizeof(HudVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 3> vattrs{{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(HudVertex, pos)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(HudVertex, uv)},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(HudVertex, color)},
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

    // 2D overlay pipeline (depth test OFF)
    VkPipelineDepthStencilStateCreateInfo ds2d{};
    ds2d.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds2d.depthTestEnable = VK_FALSE;
    ds2d.depthWriteEnable = VK_FALSE;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pDepthStencilState = &ds2d;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = pipeline_layout_;
    gpci.renderPass = vk.render_pass();
    gpci.subpass = 0;

    VkResult r1 = vkCreateGraphicsPipelines(vk.device(), VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeline_2d_);

    // 3D diegetic VR wrist/visor pipeline (depth test ON, depth write OFF)
    VkPipelineDepthStencilStateCreateInfo ds3d{};
    ds3d.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds3d.depthTestEnable = VK_TRUE;
    ds3d.depthWriteEnable = VK_FALSE;
    ds3d.depthCompareOp = VK_COMPARE_OP_LESS;
    gpci.pDepthStencilState = &ds3d;

    VkResult r2 = vkCreateGraphicsPipelines(vk.device(), VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeline_3d_);

    vkDestroyShaderModule(vk.device(), vert, nullptr);
    vkDestroyShaderModule(vk.device(), frag, nullptr);
    return (r1 == VK_SUCCESS && r2 == VK_SUCCESS);
}

bool VkHud::create_texture_and_buffers(VkContext& vk) {
    // 1. Dynamic RGBA8 texture (320x240)
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_SRGB;
    ici.extent = {kHudW, kHudH, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(vk.device(), &ici, nullptr, &tex_image_) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(vk.device(), tex_image_, &req);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &tex_memory_) != VK_SUCCESS) return false;
    vkBindImageMemory(vk.device(), tex_image_, tex_memory_, 0);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = tex_image_;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_SRGB;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(vk.device(), &ivci, nullptr, &tex_view_) != VK_SUCCESS) return false;

    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = desc_pool_;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &desc_layout_;
    if (vkAllocateDescriptorSets(vk.device(), &dsai, &desc_set_) != VK_SUCCESS) return false;

    VkDescriptorImageInfo dii{sampler_, tex_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wds{};
    wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wds.dstSet = desc_set_;
    wds.dstBinding = 0;
    wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wds.pImageInfo = &dii;
    vkUpdateDescriptorSets(vk.device(), 1, &wds, 0, nullptr);

    // 2. Host-visible staging buffer for canvas uploads
    VkDeviceSize staging_sz = static_cast<VkDeviceSize>(kHudW * kHudH * 4);
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = staging_sz;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(vk.device(), &bci, nullptr, &staging_buf_) != VK_SUCCESS) return false;
    vkGetBufferMemoryRequirements(vk.device(), staging_buf_, &req);
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.find_memory_type(
        req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &staging_mem_) != VK_SUCCESS) return false;
    vkBindBufferMemory(vk.device(), staging_buf_, staging_mem_, 0);
    vkMapMemory(vk.device(), staging_mem_, 0, staging_sz, 0, &staging_mapped_);

    // 3. Static unit quad vertex buffer ([-0.5..0.5] x [-0.5..0.5], Z=0, UV top-left (0,0) to bottom-right (1,1))
    const HudVertex quad[6] = {
        {{-0.5f,  0.5f, 0.0f}, {0.0f, 0.0f}, {1, 1, 1, 1}},
        {{ 0.5f,  0.5f, 0.0f}, {1.0f, 0.0f}, {1, 1, 1, 1}},
        {{ 0.5f, -0.5f, 0.0f}, {1.0f, 1.0f}, {1, 1, 1, 1}},
        {{-0.5f,  0.5f, 0.0f}, {0.0f, 0.0f}, {1, 1, 1, 1}},
        {{ 0.5f, -0.5f, 0.0f}, {1.0f, 1.0f}, {1, 1, 1, 1}},
        {{-0.5f, -0.5f, 0.0f}, {0.0f, 1.0f}, {1, 1, 1, 1}},
    };
    bci.size = sizeof(quad);
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (vkCreateBuffer(vk.device(), &bci, nullptr, &quad_vb_) != VK_SUCCESS) return false;
    vkGetBufferMemoryRequirements(vk.device(), quad_vb_, &req);
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.find_memory_type(
        req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &quad_vb_mem_) != VK_SUCCESS) return false;
    vkBindBufferMemory(vk.device(), quad_vb_, quad_vb_mem_, 0);
    void* ptr = nullptr;
    vkMapMemory(vk.device(), quad_vb_mem_, 0, sizeof(quad), 0, &ptr);
    std::memcpy(ptr, quad, sizeof(quad));
    vkUnmapMemory(vk.device(), quad_vb_mem_);

    // 4. Radial feathered peripheral vignette / flash texture (128x128 RGBA8, uploaded once)
    constexpr uint32_t kFxSz = 128;
    std::vector<uint8_t> fx_px(kFxSz * kFxSz * 4, 255);
    for (uint32_t y = 0; y < kFxSz; ++y) {
        float ny = (static_cast<float>(y) + 0.5f) / static_cast<float>(kFxSz) * 2.0f - 1.0f;
        for (uint32_t x = 0; x < kFxSz; ++x) {
            float nx = (static_cast<float>(x) + 0.5f) / static_cast<float>(kFxSz) * 2.0f - 1.0f;
            float r = std::sqrt(nx * nx + ny * ny);
            float t = std::clamp((r - 0.52f) / 0.62f, 0.0f, 1.0f);
            float alpha = t * t * (3.0f - 2.0f * t);
            size_t idx = (static_cast<size_t>(y) * kFxSz + x) * 4u;
            fx_px[idx + 0] = 255;
            fx_px[idx + 1] = 255;
            fx_px[idx + 2] = 255;
            fx_px[idx + 3] = static_cast<uint8_t>(std::round(alpha * 255.0f));
        }
    }
    ici.extent = {kFxSz, kFxSz, 1};
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    if (vkCreateImage(vk.device(), &ici, nullptr, &fx_tex_image_) != VK_SUCCESS) return false;
    vkGetImageMemoryRequirements(vk.device(), fx_tex_image_, &req);
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &fx_tex_memory_) != VK_SUCCESS) return false;
    vkBindImageMemory(vk.device(), fx_tex_image_, fx_tex_memory_, 0);

    ivci.image = fx_tex_image_;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    if (vkCreateImageView(vk.device(), &ivci, nullptr, &fx_tex_view_) != VK_SUCCESS) return false;
    if (vkAllocateDescriptorSets(vk.device(), &dsai, &fx_desc_set_) != VK_SUCCESS) return false;
    VkDescriptorImageInfo fx_dii{sampler_, fx_tex_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    wds.dstSet = fx_desc_set_;
    wds.pImageInfo = &fx_dii;
    vkUpdateDescriptorSets(vk.device(), 1, &wds, 0, nullptr);

    // Upload radial vignette pixels via existing staging buffer
    std::memcpy(staging_mapped_, fx_px.data(), fx_px.size());
    vk.submit_oneshot([&](VkCommandBuffer cb) {
        VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.image = fx_tex_image_;
        to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_dst);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {kFxSz, kFxSz, 1};
        vkCmdCopyBufferToImage(cb, staging_buf_, fx_tex_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        VkImageMemoryBarrier to_sh{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        to_sh.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_sh.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to_sh.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_sh.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_sh.image = fx_tex_image_;
        to_sh.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        to_sh.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_sh.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_sh);
    });

    // Dynamic host-visible quad VB for peripheral eye effects (color updated per pass)
    bci.size = sizeof(quad);
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (vkCreateBuffer(vk.device(), &bci, nullptr, &fx_quad_vb_) != VK_SUCCESS) return false;
    vkGetBufferMemoryRequirements(vk.device(), fx_quad_vb_, &req);
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.find_memory_type(
        req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &fx_quad_vb_mem_) != VK_SUCCESS) return false;
    vkBindBufferMemory(vk.device(), fx_quad_vb_, fx_quad_vb_mem_, 0);
    vkMapMemory(vk.device(), fx_quad_vb_mem_, 0, sizeof(quad), 0, &fx_quad_mapped_);
    std::memcpy(fx_quad_mapped_, quad, sizeof(quad));

    return true;
}

bool VkHud::init_gpu(VkContext& vk) {
    if (canvas_.size() != static_cast<size_t>(kHudW * kHudH * 4)) {
        canvas_.assign(static_cast<size_t>(kHudW * kHudH * 4), 0);
    }
    if (!create_pipelines(vk)) return false;
    if (!create_texture_and_buffers(vk)) return false;
    gpu_ready_ = true;
    return true;
}

void VkHud::shutdown_gpu(VkContext& vk) {
    if (!gpu_ready_ || vk.device() == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(vk.device());
    if (staging_mapped_ && staging_mem_ != VK_NULL_HANDLE) {
        vkUnmapMemory(vk.device(), staging_mem_);
        staging_mapped_ = nullptr;
    }
    if (fx_quad_mapped_ && fx_quad_vb_mem_ != VK_NULL_HANDLE) {
        vkUnmapMemory(vk.device(), fx_quad_vb_mem_);
        fx_quad_mapped_ = nullptr;
    }
    if (fx_quad_vb_ != VK_NULL_HANDLE) vkDestroyBuffer(vk.device(), fx_quad_vb_, nullptr);
    if (fx_quad_vb_mem_ != VK_NULL_HANDLE) vkFreeMemory(vk.device(), fx_quad_vb_mem_, nullptr);
    if (fx_tex_view_ != VK_NULL_HANDLE) vkDestroyImageView(vk.device(), fx_tex_view_, nullptr);
    if (fx_tex_image_ != VK_NULL_HANDLE) vkDestroyImage(vk.device(), fx_tex_image_, nullptr);
    if (fx_tex_memory_ != VK_NULL_HANDLE) vkFreeMemory(vk.device(), fx_tex_memory_, nullptr);
    if (quad_vb_ != VK_NULL_HANDLE) vkDestroyBuffer(vk.device(), quad_vb_, nullptr);
    if (quad_vb_mem_ != VK_NULL_HANDLE) vkFreeMemory(vk.device(), quad_vb_mem_, nullptr);
    if (staging_buf_ != VK_NULL_HANDLE) vkDestroyBuffer(vk.device(), staging_buf_, nullptr);
    if (staging_mem_ != VK_NULL_HANDLE) vkFreeMemory(vk.device(), staging_mem_, nullptr);
    if (tex_view_ != VK_NULL_HANDLE) vkDestroyImageView(vk.device(), tex_view_, nullptr);
    if (tex_image_ != VK_NULL_HANDLE) vkDestroyImage(vk.device(), tex_image_, nullptr);
    if (tex_memory_ != VK_NULL_HANDLE) vkFreeMemory(vk.device(), tex_memory_, nullptr);
    if (pipeline_2d_ != VK_NULL_HANDLE) vkDestroyPipeline(vk.device(), pipeline_2d_, nullptr);
    if (pipeline_3d_ != VK_NULL_HANDLE) vkDestroyPipeline(vk.device(), pipeline_3d_, nullptr);
    if (pipeline_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(vk.device(), pipeline_layout_, nullptr);
    if (sampler_ != VK_NULL_HANDLE) vkDestroySampler(vk.device(), sampler_, nullptr);
    if (desc_pool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(vk.device(), desc_pool_, nullptr);
    if (desc_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(vk.device(), desc_layout_, nullptr);
    fx_quad_vb_ = quad_vb_ = staging_buf_ = VK_NULL_HANDLE;
    fx_quad_vb_mem_ = fx_tex_memory_ = quad_vb_mem_ = staging_mem_ = tex_memory_ = VK_NULL_HANDLE;
    fx_tex_image_ = tex_image_ = VK_NULL_HANDLE;
    fx_tex_view_ = tex_view_ = VK_NULL_HANDLE;
    fx_desc_set_ = desc_set_ = VK_NULL_HANDLE;
    pipeline_2d_ = pipeline_3d_ = VK_NULL_HANDLE;
    pipeline_layout_ = VK_NULL_HANDLE;
    sampler_ = VK_NULL_HANDLE;
    desc_pool_ = VK_NULL_HANDLE;
    desc_layout_ = VK_NULL_HANDLE;
    gpu_ready_ = false;
}

void VkHud::clear_canvas(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    for (size_t i = 0; i < canvas_.size(); i += 4) {
        canvas_[i + 0] = r;
        canvas_[i + 1] = g;
        canvas_[i + 2] = b;
        canvas_[i + 3] = a;
    }
}

void VkHud::set_px(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < 0 || x >= kHudW || y < 0 || y >= kHudH || a == 0) return;
    uint8_t* dst = canvas_.data() + static_cast<size_t>((y * kHudW + x) * 4);
    if (a == 255) {
        dst[0] = r; dst[1] = g; dst[2] = b; dst[3] = 255;
    } else {
        uint32_t inv = 255u - a;
        dst[0] = static_cast<uint8_t>((r * a + dst[0] * inv) / 255u);
        dst[1] = static_cast<uint8_t>((g * a + dst[1] * inv) / 255u);
        dst[2] = static_cast<uint8_t>((b * a + dst[2] * inv) / 255u);
        dst[3] = static_cast<uint8_t>(std::min<uint32_t>(255u, a + (dst[3] * inv) / 255u));
    }
}

void VkHud::fill_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    int x0 = std::max(0, x), y0 = std::max(0, y);
    int x1 = std::min(kHudW, x + w), y1 = std::min(kHudH, y + h);
    for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
            set_px(px, py, r, g, b, a);
        }
    }
}

void VkHud::stroke_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    fill_rect(x, y, w, 1, r, g, b, a);
    fill_rect(x, y + h - 1, w, 1, r, g, b, a);
    fill_rect(x, y, 1, h, r, g, b, a);
    fill_rect(x + w - 1, y, 1, h, r, g, b, a);
}

void VkHud::blit_image(const RgbaImage& img, int dx, int dy, int max_w, int max_h) {
    if (img.w <= 0 || img.h <= 0 || img.rgba.empty()) return;
    int bw = std::min(img.w, max_w);
    int bh = std::min(img.h, max_h);
    for (int y = 0; y < bh; ++y) {
        int sy = (y * img.h) / bh;
        for (int x = 0; x < bw; ++x) {
            int sx = (x * img.w) / bw;
            const uint8_t* src = img.rgba.data() + static_cast<size_t>((sy * img.w + sx) * 4);
            if (src[3] > 16) set_px(dx + x, dy + y, src[0], src[1], src[2], src[3]);
        }
    }
}

void VkHud::draw_radar(const WorldSim& sim, const RadarMaps& radar, float alpha,
                       int cx, int cy, int radius, float units_per_px) {
    float px = sim.interp_x(alpha);
    float py = sim.interp_y(alpha);
    // Rotate so "up" on radar = player forward heading (docs/13-hud-maps.md)
    float yaw_rad = sim.yaw_deg() * (kPi / 180.0f);
    float fwd_x = std::cos(yaw_rad);
    float fwd_y = std::sin(yaw_rad);
    float right_x = fwd_y;
    float right_y = -fwd_x;

    int r2 = radius * radius;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            int d2 = dx * dx + dy * dy;
            if (d2 > r2) continue;
            if (d2 >= (radius - 1) * (radius - 1)) {
                set_px(cx + dx, cy + dy, 40, 220, 240, 235);
                continue;
            }
            // Radar screen: +dx = right, -dy = forward
            float wx = px + (right_x * static_cast<float>(dx) - fwd_x * static_cast<float>(dy)) * units_per_px;
            float wy = py + (right_y * static_cast<float>(dx) - fwd_y * static_cast<float>(dy)) * units_per_px;
            int pr = radar.probe_at(static_cast<int32_t>(std::floor(wx)),
                                    static_cast<int32_t>(std::floor(wy)));
            switch (pr) {
                case PR_SOLID:     set_px(cx + dx, cy + dy, 16, 42, 68, 220); break;
                case PR_WALL:      set_px(cx + dx, cy + dy, 52, 140, 185, 235); break;
                case PR_ENCOUNTER: set_px(cx + dx, cy + dy, 185, 60, 195, 235); break;
                default:           set_px(cx + dx, cy + dy, 6, 16, 26, 200); break;
            }
        }
    }

    auto plot_blip = [&](float wx, float wy, uint8_t r, uint8_t g, uint8_t b, int sz) {
        float rx = wx - px;
        float ry = wy - py;
        float sx = (rx * right_x + ry * right_y) / units_per_px;
        float sy = -(rx * fwd_x + ry * fwd_y) / units_per_px;
        if (sx * sx + sy * sy > static_cast<float>((radius - 2) * (radius - 2))) return;
        fill_rect(cx + static_cast<int>(std::round(sx)) - sz / 2,
                  cy + static_cast<int>(std::round(sy)) - sz / 2, sz, sz, r, g, b, 255);
    };

    // Plot world weapon pickups (gold dots)
    const auto& save = sim.save();
    for (int i = 0; i < SaveState::kPickupCount; ++i) {
        int wid = 0, wx = 0, wy = 0;
        bool present = false, taken = false;
        SaveState::unpack_pickup_word(save.pickups[static_cast<size_t>(i)], wid, wx, wy, present, taken);
        if (present && wid >= 1 && wid <= 12) {
            plot_blip(static_cast<float>(wx), static_cast<float>(wy), 255, 215, 64, 2);
        }
    }

    // Plot living movers & Huffman drops
    for (const auto& m : sim.movers()) {
        float mx = static_cast<float>(m.x) / 65536.0f;
        float my = static_cast<float>(m.y) / 65536.0f;
        if (m.crashed) {
            if (m.huffman_available) plot_blip(mx, my, 90, 255, 255, 3);
        } else if (m.alarmed) {
            plot_blip(mx, my, 255, 65, 65, 3);
        } else if (m.cid > 0) {
            plot_blip(mx, my, 255, 160, 45, 2);
        } else {
            plot_blip(mx, my, 120, 235, 130, 2);
        }
    }

    // Center player chevron (pointing UP = forward)
    set_px(cx, cy - 2, 255, 255, 255, 255);
    fill_rect(cx - 1, cy - 1, 3, 2, 255, 255, 255, 255);
    fill_rect(cx - 2, cy + 1, 5, 1, 60, 240, 255, 255);
}

void VkHud::draw_pause_menu(const WorldSim& sim) {
    // DrawPauseRow (0x024adc): 4 rows matching retail `p`
    fill_rect(48, 52, 224, 136, 6, 12, 24, 232);
    stroke_rect(48, 52, 224, 136, 70, 210, 245, 255);
    stroke_rect(50, 54, 220, 132, 30, 95, 130, 220);

    const ImmerFont& title_font = fonts_.led12.is_loaded() ? fonts_.led12 : fonts_.menu2;
    const ImmerFont& row_font = fonts_.message.is_loaded() ? fonts_.message : fonts_.mon8;
    const auto& loc = Localization::instance();

    title_font.draw_text(canvas_.data(), kHudW, kHudH, 118, 62,
                         loc.resolve("pause.title", "PAUSED"), 80, 240, 255);

    const SaveState& save = sim.save();
    const char* msg_label = nullptr;
    switch (save.message_verbosity() & 3) {
        case 0: msg_label = loc.resolve("pause.msg_all", "GIVE ALL MESSAGES"); break;
        case 1: msg_label = loc.resolve("pause.msg_info", "INFORMATION ONLY"); break;
        case 2: msg_label = loc.resolve("pause.msg_warn", "WARNINGS ONLY"); break;
        default: msg_label = loc.resolve("pause.msg_none", "GIVE NO MESSAGES"); break;
    }

    char ammo_row[72];
    const char* wname = loc.weapon_name(sim.active_weapon_id(), SaveState::weapon_name(sim.active_weapon_id()));
    std::snprintf(ammo_row, sizeof(ammo_row), loc.is_japanese() ? "武器選択: %s" : "SELECT AMMO: %s", wname);

    const char* rows[4] = {
        ammo_row,
        msg_label,
        save.music_on() ? loc.resolve("pause.music_on", "MUSIC ON")
                        : loc.resolve("pause.music_off", "MUSIC OFF"),
        loc.resolve("pause.return_lab", "RETURN TO LAB"),
    };

    for (int i = 0; i < 4; ++i) {
        int ry = 90 + i * 22;
        bool sel = (sim.pause_cursor() == i);
        if (sel) {
            fill_rect(58, ry - 3, 204, 17, 24, 95, 135, 220);
            stroke_rect(58, ry - 3, 204, 17, 100, 245, 255, 255);
        }
        row_font.draw_text(canvas_.data(), kHudW, kHudH, 66, ry, rows[i],
                           sel ? 255 : 175, sel ? 255 : 210, sel ? 180 : 230);
    }
}

void VkHud::draw_boss_intro_card(int boss_cid, float timer_sec) {
    if (boss_cid < 6 || timer_sec <= 0.0f) return;
    constexpr float kTotal = 3.6f;
    float elapsed = kTotal - std::clamp(timer_sec, 0.0f, kTotal);
    float fade = 1.0f;
    if (elapsed < 0.45f) fade = elapsed / 0.45f;
    else if (timer_sec < 0.70f) fade = timer_sec / 0.70f;
    fade = std::clamp(fade, 0.0f, 1.0f);
    if (fade < 0.02f) return;

    const auto& loc = Localization::instance();
    const ImmerFont& f_title = fonts_.menu.is_loaded() ? fonts_.menu : fonts_.led12;
    const ImmerFont& f_sub = fonts_.mon8.is_loaded() ? fonts_.mon8 : fonts_.mon6;

    const int cw = 264;
    const int ch = 58;
    const int cx = (kHudW - cw) / 2;
    const int cy = 66;
    const uint8_t a_bg = static_cast<uint8_t>(215.0f * fade);
    const uint8_t a_hi = static_cast<uint8_t>(255.0f * fade);
    const uint8_t a_line = static_cast<uint8_t>(120.0f * fade);

    const bool is_final = (boss_cid >= 16);
    const uint8_t acc_r = is_final ? 255 : 255;
    const uint8_t acc_g = is_final ? 200 : 55;
    const uint8_t acc_b = is_final ? 65  : 190;

    // Deep glassmorphic panel + subtle horizontal scanlines
    fill_rect(cx, cy, cw, ch, 6, 10, 24, a_bg);
    for (int y = cy + 2; y < cy + ch - 2; y += 3) {
        fill_rect(cx + 2, y, cw - 4, 1, 18, 32, 58, static_cast<uint8_t>(a_line / 2));
    }

    // Top & bottom neon accent bars + glowing corner L-brackets
    fill_rect(cx, cy, cw, 2, acc_r, acc_g, acc_b, a_hi);
    fill_rect(cx, cy + ch - 2, cw, 2, 60, 235, 255, a_hi);
    fill_rect(cx, cy, 2, 12, acc_r, acc_g, acc_b, a_hi);
    fill_rect(cx + cw - 2, cy, 2, 12, acc_r, acc_g, acc_b, a_hi);
    fill_rect(cx, cy + ch - 12, 2, 12, 60, 235, 255, a_hi);
    fill_rect(cx + cw - 2, cy + ch - 12, 2, 12, 60, 235, 255, a_hi);

    // Animated horizontal energy sweep bar
    float sweep = std::clamp(elapsed / 0.55f, 0.0f, 1.0f);
    int bar_w = static_cast<int>(static_cast<float>(cw - 36) * sweep);
    fill_rect(cx + (cw - bar_w) / 2, cy + 37, bar_w, 1, 80, 240, 255, a_hi);

    // Top header tag
    const char* tag = is_final
        ? (loc.is_japanese() ? "// 最終決戦 — パーフェクト1" : "// FINAL ENCOUNTER — PERFECT ONE")
        : (loc.is_japanese() ? "// ボス戦突入 — 幹部テリトリー" : "// BOSS ENCOUNTER — LIEUTENANT");
    int tag_w = f_sub.measure_text(tag);
    f_sub.draw_text(canvas_.data(), kHudW, kHudH, cx + (cw - tag_w) / 2, cy + 6,
                    tag, 90, 238, 255, a_hi);

    // Centered Boss Name with crisp 1px drop shadow
    static const char* kEnNames[19] = {
        "GONER", "PICASSO", "TORK", "DRACO", "PHANTOM", "VEX",
        "MEDUSA", "TESLA", "BALKAN", "SILVA", "FLY", "RIBERTO",
        "CHAMELEON", "CHANCE", "LOKI", "RAVEN",
        "PERFECT ONE (MALE)", "PERFECT ONE (FEMALE)", "PERFECT ONE (ROBOT)"
    };
    const char* fb = (boss_cid >= 0 && boss_cid < 19) ? kEnNames[boss_cid] : "BOSS";
    const char* name = loc.character_name(boss_cid, fb);
    int name_w = f_title.measure_text(name);
    int nx = cx + (cw - name_w) / 2;
    f_title.draw_text(canvas_.data(), kHudW, kHudH, nx + 1, cy + 20, name, 0, 0, 0, a_hi);
    f_title.draw_text(canvas_.data(), kHudW, kHudH, nx, cy + 19, name, 255, 255, 255, a_hi);

    // Localized Boss Subtitle
    const char* sub = loc.boss_subtitle(boss_cid);
    int sub_w = f_sub.measure_text(sub);
    f_sub.draw_text(canvas_.data(), kHudW, kHudH, cx + (cw - sub_w) / 2, cy + 42,
                    sub, 255, 215, 110, a_hi);
}

void VkHud::draw_perf_overlay(const HudExtraState& extra) {
    if (!extra.show_perf_hud) return;
    const ImmerFont& f = fonts_.mon6.is_loaded() ? fonts_.mon6 : fonts_.mon8;
    static const char* kStyles[3] = {"ENH", "1995", "3DO"};
    int vs = std::clamp(extra.visual_style, 0, 2);
    char buf[96];
    std::snprintf(buf, sizeof(buf), "FPS:%3.0f  %.1fms  L:%d  %s  %s",
                  extra.fps, extra.frame_ms, extra.active_lights,
                  kStyles[vs], extra.binaural_3d ? "3D" : "ST");
    int w = std::min(kHudW - 12, f.measure_text(buf) + 10);
    fill_rect(6, kHudH - 54, w, 12, 4, 10, 20, 195);
    stroke_rect(6, kHudH - 54, w, 12, 55, 210, 165, 210);
    f.draw_text(canvas_.data(), kHudW, kHudH, 11, kHudH - 51, buf, 120, 255, 195, 255);
}

void VkHud::render_canvas(const WorldSim& sim, const RadarMaps& radar, float alpha, bool vr_mode,
                          const HudExtraState* extra) {
    // VR wrist tablet gets a translucent dark cyber-glass backdrop; desktop overlay stays transparent!
    if (vr_mode) {
        clear_canvas(4, 10, 20, 210);
        stroke_rect(0, 0, kHudW, kHudH, 50, 210, 245, 240);
        stroke_rect(2, 2, kHudW - 4, kHudH - 4, 24, 90, 120, 180);
    } else {
        clear_canvas(0, 0, 0, 0);
    }

    const SaveState& save = sim.save();
    const CombatSystem& combat = sim.combat();

    // Screen flashes (desktop only; VR visor handles flashes separately)
    if (!vr_mode) {
        float nf = combat.nuke_flash_alpha();
        if (nf > 0.01f) {
            fill_rect(0, 0, kHudW, kHudH, 255, 235, 190, static_cast<uint8_t>(std::min(190.0f, nf * 190.0f)));
        }
        float df = combat.damage_flash_alpha();
        if (df > 0.01f) {
            fill_rect(0, 0, kHudW, kHudH, 230, 25, 25, static_cast<uint8_t>(std::min(130.0f, df * 130.0f)));
        }
    }

    const ImmerFont& f_sm = fonts_.mon8.is_loaded() ? fonts_.mon8 : fonts_.mon6;
    const ImmerFont& f_num = fonts_.led12.is_loaded() ? fonts_.led12 : f_sm;
    const ImmerFont& f_msg = fonts_.message.is_loaded() ? fonts_.message : f_sm;

    // 1. Top-Left: D / O / A Gauges + Rank & Tier
    fill_rect(6, 6, 118, 66, 6, 14, 26, 195);
    stroke_rect(6, 6, 118, 66, 48, 175, 215, 225);

    auto draw_bar = [&](int y, const char* label, float cur, float earned,
                        uint8_t r, uint8_t g, uint8_t b) {
        f_sm.draw_text(canvas_.data(), kHudW, kHudH, 10, y, label, 200, 235, 250);
        int bx = 22, bw = 66, bh = 8;
        fill_rect(bx, y + 1, bw, bh, 14, 24, 38, 220);
        int max_px = std::clamp(static_cast<int>((earned / 128.0f) * bw), 1, bw);
        int cur_px = std::clamp(static_cast<int>((cur / 128.0f) * bw), 0, bw);
        fill_rect(bx, y + 1, max_px, bh, r / 3, g / 3, b / 3, 210);
        if (cur_px > 0) fill_rect(bx, y + 1, cur_px, bh, r, g, b, 245);
        stroke_rect(bx, y + 1, bw, bh, 60, 120, 150, 220);
        char val[16];
        std::snprintf(val, sizeof(val), "%3.0f", cur);
        f_sm.draw_text(canvas_.data(), kHudW, kHudH, bx + bw + 4, y, val, 230, 248, 255);
    };

    bool low_d = (save.d <= (save.dmax >> 2));
    draw_bar(10, "D", save.d_float(), save.dmax_float(), low_d ? 255 : 40, low_d ? 60 : 210, low_d ? 60 : 255);
    draw_bar(22, "O", save.o_float(), save.omax_float(), 255, 165, 45);
    draw_bar(34, "A", save.a_float(), save.amax_float(), 75, 245, 130);

    char rank_buf[40];
    std::snprintf(rank_buf, sizeof(rank_buf), "RANK %3u  T%d",
                  static_cast<unsigned>(save.rank()), save.player_tier());
    f_sm.draw_text(canvas_.data(), kHudW, kHudH, 10, 48, rank_buf, 110, 240, 255);

    char stat_buf[40];
    std::snprintf(stat_buf, sizeof(stat_buf), "HUF %u  CR %d",
                  static_cast<unsigned>(save.stats_jump.huffmans),
                  static_cast<int>(save.stats_jump.lower_crashes + save.stats_jump.higher_crashes));
    f_sm.draw_text(canvas_.data(), kHudW, kHudH, 10, 59, stat_buf, 170, 225, 240);

    const auto& loc = Localization::instance();
    if (combat.is_chaff_active(sim.tick_count())) {
        fill_rect(6, 75, 96, 13, 20, 90, 120, 215);
        stroke_rect(6, 75, 96, 13, 95, 245, 255, 255);
        f_sm.draw_text(canvas_.data(), kHudW, kHudH, 12, 77,
                       loc.resolve("hud.chaff", "CHAFF ACTIVE"), 220, 255, 255);
    }

    // 1b. Boss / Perfect One Health & Phase Bar (Top-Center during Lieutenant & Final Encounters)
    if (sim.in_encounter() || sim.is_final_encounter()) {
        const MoverState* boss = nullptr;
        for (const auto& m : sim.movers()) {
            if (m.crashed) continue;
            if ((m.cid >= 6 && m.cid <= 14) || (m.cid >= 16 && m.cid <= 18)) {
                boss = &m;
                break;
            }
        }
        if (boss) {
            static constexpr const char* kBossNames[19] = {
                "GONER", "DAVID", "VENUS", "KILROY", "TORK", "PICASSO",
                "MEDUSA", "TESLA", "BALKAN", "SILVA", "FLY", "RIBERTO",
                "CHAMELEON", "CHANCE", "LOKI", "RAVEN",
                "PERFECT MALE", "PERFECT FEMALE", "PERFECT ROBOT",
            };
            const char* bname_en = (boss->cid >= 0 && boss->cid < 19) ? kBossNames[boss->cid] : "BOSS";
            const char* bname = loc.character_name(boss->cid, bname_en);
            const int bx = 128, by = 6, bw = 104, bh = 24;
            fill_rect(bx, by, bw, bh, 22, 8, 14, 210);
            stroke_rect(bx, by, bw, bh, 240, 85, 70, 240);
            f_sm.draw_text(canvas_.data(), kHudW, kHudH, bx + 4, by + 2, bname, 255, 210, 140);
            if (boss->invulnerable) {
                f_sm.draw_text(canvas_.data(), kHudW, kHudH, bx + bw - 34, by + 2,
                               loc.resolve("hud.shld", "SHLD"), 110, 235, 255);
            } else if (boss->cloaked) {
                f_sm.draw_text(canvas_.data(), kHudW, kHudH, bx + bw - 34, by + 2,
                               loc.resolve("hud.clk", "CLK"), 180, 160, 255);
            }
            float frac = (boss->dmax > 0)
                             ? std::clamp(static_cast<float>(boss->d) / static_cast<float>(boss->dmax), 0.0f, 1.0f)
                             : 0.0f;
            int bar_w = bw - 8;
            int fill_w = static_cast<int>(std::round(frac * static_cast<float>(bar_w)));
            fill_rect(bx + 4, by + 13, bar_w, 7, 45, 14, 18, 230);
            if (fill_w > 0) {
                uint8_t br = boss->invulnerable ? 80 : 245;
                uint8_t bg = boss->invulnerable ? 210 : static_cast<uint8_t>(45 + frac * 90);
                uint8_t bb = boss->invulnerable ? 255 : 40;
                fill_rect(bx + 4, by + 13, fill_w, 7, br, bg, bb, 245);
            }
            stroke_rect(bx + 4, by + 13, bar_w, 7, 190, 90, 80, 220);
        }
    }

    // 2. Top-Right (or Enlarged Center): Rotating Near+Far Radar
    if (sim.map_large_mode()) {
        draw_radar(sim, radar, alpha, kHudW / 2, kHudH / 2, 78, 3.5f);
    } else {
        draw_radar(sim, radar, alpha, kHudW - 44, 44, 38, 3.0f);
    }

    // 3. Bottom Weapon Bar: 3 HUD slots (slot1, slot2, slot3)
    const int slot_w = 96;
    const int slot_h = 34;
    const int base_x = (kHudW - (slot_w * 3 + 8)) / 2;
    const int base_y = kHudH - slot_h - 6;

    for (int s = 0; s < 3; ++s) {
        int sx = base_x + s * (slot_w + 4);
        int wid = save.slot_weapon(s);
        bool active = (sim.active_weapon_slot() == s);
        fill_rect(sx, base_y, slot_w, slot_h, active ? 18 : 8, active ? 44 : 16, active ? 68 : 28, 210);
        stroke_rect(sx, base_y, slot_w, slot_h,
                    active ? 90 : 45, active ? 245 : 135, active ? 255 : 165, active ? 255 : 200);

        // Blit decoded 3DO weapon icon if available
        if (wid >= 1 && wid <= 12 && static_cast<size_t>(wid - 1) < weapon_icons_.size()) {
            blit_image(weapon_icons_[static_cast<size_t>(wid - 1)], sx + 3, base_y + 4, 24, 24);
        } else {
            // Simple laser icon fallback
            fill_rect(sx + 6, base_y + 14, 18, 4, 60, 240, 255, 240);
        }

        f_sm.draw_text(canvas_.data(), kHudW, kHudH, sx + 30, base_y + 5,
                       loc.weapon_name(wid, SaveState::weapon_name(wid)),
                       active ? 255 : 185, active ? 255 : 215, 235);

        char ammo_buf[24];
        if (wid == WPN_STANDARD || wid == WPN_DEFAULT13) {
            std::snprintf(ammo_buf, sizeof(ammo_buf), "%s", loc.resolve("hud.inf", "INF"));
        } else {
            std::snprintf(ammo_buf, sizeof(ammo_buf), "x%u", static_cast<unsigned>(save.have_ammo(wid)));
        }
        (loc.is_japanese() && (wid == WPN_STANDARD || wid == WPN_DEFAULT13) ? f_sm : f_num)
            .draw_text(canvas_.data(), kHudW, kHudH, sx + 30, base_y + 17, ammo_buf,
                       active ? 110 : 140, active ? 255 : 210, active ? 210 : 220);
    }

    // 4. Desktop center reticle + hit marker (in VR the 6DoF hand laser is the sight!)
    if (!vr_mode && !sim.is_paused() && !sim.map_large_mode()) {
        int cx = kHudW / 2, cy = kHudH / 2;
        uint8_t cr = 90, cg = 240, cb = 255;
        if (combat.hit_marker_alpha() > 0.01f) {
            cr = 255; cg = 95; cb = 65;
            // Diagonal hit-confirm ticks
            for (int d = 3; d <= 7; ++d) {
                set_px(cx - d, cy - d, cr, cg, cb, 255);
                set_px(cx + d, cy - d, cr, cg, cb, 255);
                set_px(cx - d, cy + d, cr, cg, cb, 255);
                set_px(cx + d, cy + d, cr, cg, cb, 255);
            }
        }
        fill_rect(cx - 6, cy, 4, 1, cr, cg, cb, 220);
        fill_rect(cx + 3, cy, 4, 1, cr, cg, cb, 220);
        fill_rect(cx, cy - 6, 1, 4, cr, cg, cb, 220);
        fill_rect(cx, cy + 3, 1, 4, cr, cg, cb, 220);
    }

    // 5. Active HUD Banner (weapon pickup, rank promotion, Huffman, critical warning)
    if (const HudBanner* b = combat.active_banner(sim.tick_count())) {
        std::string btext = loc.translate_banner(b->text);
        int tw = f_msg.measure_text(btext.c_str());
        int bw = std::min(kHudW - 16, tw + 16);
        int bx = (kHudW - bw) / 2;
        int by = 92;
        fill_rect(bx, by, bw, 18, b->is_warning ? 95 : 10, b->is_warning ? 16 : 34, b->is_warning ? 16 : 58, 225);
        stroke_rect(bx, by, bw, 18, b->is_warning ? 255 : 85, b->is_warning ? 85 : 235, b->is_warning ? 65 : 255, 255);
        f_msg.draw_text(canvas_.data(), kHudW, kHudH, bx + 8, by + 4, btext.c_str(),
                        b->is_warning ? 255 : 215, b->is_warning ? 220 : 255, b->is_warning ? 120 : 255);
    }

    // 5b. 3D Positional Damage Indicator Arc (points toward attacker relative to player yaw)
    if (combat.damage_dir_alpha() > 0.02f) {
        float dx = combat.damage_src_x() - sim.interp_x(alpha);
        float dy = combat.damage_src_y() - sim.interp_y(alpha);
        if (dx * dx + dy * dy > 1.0f) {
            float hit_ang = std::atan2(dy, dx);
            float ply_ang = sim.yaw_deg() * (3.14159265f / 180.0f);
            // Relative angle: 0 = straight ahead (top of screen), +pi/2 = left, -pi/2 = right
            float rel = hit_ang - ply_ang;
            float cx = static_cast<float>(kHudW / 2);
            float cy = static_cast<float>(kHudH / 2);
            float rad = 42.0f;
            uint8_t da = static_cast<uint8_t>(std::clamp(combat.damage_dir_alpha(), 0.0f, 1.0f) * 245.0f);
            for (int k = -8; k <= 8; ++k) {
                float a = rel + static_cast<float>(k) * 0.055f;
                int px = static_cast<int>(cx - std::sin(a) * rad);
                int py = static_cast<int>(cy - std::cos(a) * rad);
                fill_rect(px - 1, py - 1, 3, 3, 255, 45, 35, da);
            }
        }
    }

    // 5c. Cinematic Boss Intro Title Card & Optional Performance HUD Overlay
    boss_intro_active_ = (extra && extra->boss_intro_cid >= 6 && extra->boss_intro_timer > 0.0f);
    if (boss_intro_active_) {
        draw_boss_intro_card(extra->boss_intro_cid, extra->boss_intro_timer);
    }
    if (extra && extra->show_perf_hud) {
        draw_perf_overlay(*extra);
    }

    // 6. Pause Menu overlay (DrawPauseRow 0x024adc)
    if (sim.is_paused()) {
        draw_pause_menu(sim);
    }
}

void VkHud::update_and_upload(VkContext& vk, const WorldSim& sim, const RadarMaps& radar,
                              float alpha, bool vr_mode, const HudExtraState* extra) {
    if (!gpu_ready_) return;
    render_canvas(sim, radar, alpha, vr_mode, extra);

    std::memcpy(staging_mapped_, canvas_.data(), canvas_.size());
    vk.submit_oneshot([&](VkCommandBuffer cb) {
        VkImageMemoryBarrier to_dst{};
        to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.image = tex_image_;
        to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_dst);

        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {kHudW, kHudH, 1};
        vkCmdCopyBufferToImage(cb, staging_buf_, tex_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

        VkImageMemoryBarrier to_shader{};
        to_shader.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_shader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_shader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to_shader.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_shader.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_shader.image = tex_image_;
        to_shader.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        to_shader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_shader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_shader);
    });
}

void VkHud::record_draw_2d(VkCommandBuffer cb, VkExtent2D extent) const {
    if (!gpu_ready_ || pipeline_2d_ == VK_NULL_HANDLE) return;

    VkViewport vp{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D sc{{0, 0}, extent};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_2d_);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                            0, 1, &desc_set_, 0, nullptr);

    // Map [-0.5..0.5] quad -> full NDC [-1..1] (with Vulkan Y flipped so top is UV.y=0)
    glm::mat4 mvp(1.0f);
    mvp[0][0] = 2.0f;
    mvp[1][1] = -2.0f;
    HudPush pc{mvp};
    vkCmdPushConstants(cb, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);

    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &quad_vb_, &off);
    vkCmdDraw(cb, 6, 1, 0, 0);
}

void VkHud::record_draw_vr_wrist(VkCommandBuffer cb, VkExtent2D extent,
                                 const glm::mat4& view_proj,
                                 const glm::vec3& wrist_hand_pos_m,
                                 const glm::quat& wrist_hand_rot,
                                 bool left_handed) const {
    if (!gpu_ready_ || pipeline_3d_ == VK_NULL_HANDLE) return;

    VkViewport vp{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D sc{{0, 0}, extent};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_3d_);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                            0, 1, &desc_set_, 0, nullptr);

    // Mount 22cm x 16.5cm diegetic cyber-display above off-hand wrist, mirrored cleanly for left-handed mode
    float side = left_handed ? -1.0f : 1.0f;
    glm::vec3 offset_local(0.05f * side, 0.085f, 0.02f);
    glm::quat tilt = glm::angleAxis(glm::radians(-40.0f), glm::vec3(1.0f, 0.0f, 0.0f)) *
                     glm::angleAxis(glm::radians(20.0f * side), glm::vec3(0.0f, 1.0f, 0.0f));
    glm::mat4 model = glm::translate(glm::mat4(1.0f), wrist_hand_pos_m + wrist_hand_rot * offset_local) *
                      glm::mat4_cast(wrist_hand_rot * tilt) *
                      glm::scale(glm::mat4(1.0f), glm::vec3(0.22f, 0.165f, 1.0f));

    HudPush pc{view_proj * model};
    vkCmdPushConstants(cb, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);

    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &quad_vb_, &off);
    vkCmdDraw(cb, 6, 1, 0, 0);
}

void VkHud::record_draw_eye_effects(VkCommandBuffer cb, VkExtent2D extent,
                                    const WorldSim& sim, float vignette_alpha, float time_sec) const {
    if (!gpu_ready_ || pipeline_2d_ == VK_NULL_HANDLE || !fx_quad_mapped_ || fx_desc_set_ == VK_NULL_HANDLE) return;

    const float dmg_a = std::clamp(sim.combat().damage_flash_alpha(), 0.0f, 1.0f);
    const float nuke_a = std::clamp(sim.combat().nuke_flash_alpha(), 0.0f, 1.0f);
    const bool low_d = (sim.save().d > 0 && sim.save().d <= (sim.save().dmax >> 2));
    const float low_pulse = low_d ? (0.16f + 0.16f * std::sin(time_sec * 6.5f)) : 0.0f;
    const float vig_a = std::clamp(vignette_alpha, 0.0f, 1.0f);

    // Pick strongest active peripheral tint (Nuke > Damage > Low-D > Motion Comfort Vignette)
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
    if (nuke_a > 0.02f) {
        r = 1.0f; g = 0.92f; b = 0.72f; a = nuke_a * 0.65f;
    } else if (dmg_a > 0.02f || low_pulse > 0.02f) {
        r = 0.92f; g = 0.08f; b = 0.08f;
        a = std::max(dmg_a * 0.68f, low_pulse);
    } else if (vig_a > 0.02f) {
        r = 0.0f; g = 0.0f; b = 0.0f; a = vig_a * 0.72f;
    } else {
        return;
    }

    const HudVertex quad[6] = {
        {{-0.5f,  0.5f, 0.0f}, {0.0f, 0.0f}, {r, g, b, a}},
        {{ 0.5f,  0.5f, 0.0f}, {1.0f, 0.0f}, {r, g, b, a}},
        {{ 0.5f, -0.5f, 0.0f}, {1.0f, 1.0f}, {r, g, b, a}},
        {{-0.5f,  0.5f, 0.0f}, {0.0f, 0.0f}, {r, g, b, a}},
        {{ 0.5f, -0.5f, 0.0f}, {1.0f, 1.0f}, {r, g, b, a}},
        {{-0.5f, -0.5f, 0.0f}, {0.0f, 1.0f}, {r, g, b, a}},
    };
    std::memcpy(fx_quad_mapped_, quad, sizeof(quad));

    VkViewport vp{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D sc{{0, 0}, extent};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_2d_);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                            0, 1, &fx_desc_set_, 0, nullptr);

    glm::mat4 mvp(1.0f);
    mvp[0][0] = 2.0f;
    mvp[1][1] = -2.0f;
    HudPush pc{mvp};
    vkCmdPushConstants(cb, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);

    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &fx_quad_vb_, &off);
    vkCmdDraw(cb, 6, 1, 0, 0);
}

void VkHud::record_draw_vr_visor(VkCommandBuffer cb, VkExtent2D extent,
                                 const glm::mat4& view_proj,
                                 const glm::vec3& eye_pos_m,
                                 const glm::quat& eye_rot,
                                 const WorldSim& sim) const {
    if (!gpu_ready_ || pipeline_3d_ == VK_NULL_HANDLE || (!sim.is_paused() && !boss_intro_active_)) return;

    VkViewport vp{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D sc{{0, 0}, extent};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_3d_);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                            0, 1, &desc_set_, 0, nullptr);

    // Floating pause menu visor 1.35 m ahead of the player's eyes
    glm::vec3 fwd = eye_rot * glm::vec3(0.0f, 0.0f, -1.0f);
    glm::mat4 model = glm::translate(glm::mat4(1.0f), eye_pos_m + fwd * 1.35f) *
                      glm::mat4_cast(eye_rot) *
                      glm::scale(glm::mat4(1.0f), glm::vec3(0.88f, 0.66f, 1.0f));
    HudPush pc{view_proj * model};
    vkCmdPushConstants(cb, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);

    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &quad_vb_, &off);
    vkCmdDraw(cb, 6, 1, 0, 0);
}

}  // namespace im
