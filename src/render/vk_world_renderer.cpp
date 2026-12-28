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

constexpr size_t kMaxFloorQuads = 41 * 41;   // 41x41 tile patch around player
constexpr size_t kMaxSpriteQuads = 2048;     // props + items + trees + movers

// 6 characters store 5 views (0..4) and mirror views 5,6,7 onto 3,2,1 (docs/24, docs/25).
bool char_mirrors_views(int cid) {
    return cid == 0 || cid == 1 || cid == 2 || cid == 3 || cid == 4 || cid == 5;
}

float wall_shade_from_angle(int8_t angle) {
    // Subtle directional lighting from wall facing angle so buildings have crisp 3D depth in VR.
    float rad = static_cast<float>(angle) * (3.14159265f / 128.0f);
    float d = 0.5f * std::cos(rad - 0.7f) + 0.5f;
    return 0.72f + 0.28f * d;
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

    VkDescriptorSetAllocateInfo dsai{};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = desc_pool_;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &desc_layout_;
    if (vkAllocateDescriptorSets(vk.device(), &dsai, &out.desc_set) != VK_SUCCESS) {
        destroy_texture(vk, out);
        return false;
    }

    VkDescriptorImageInfo dii{};
    dii.sampler = sampler_;
    dii.imageView = out.view;
    dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet wds{};
    wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wds.dstSet = out.desc_set;
    wds.dstBinding = 0;
    wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wds.pImageInfo = &dii;
    vkUpdateDescriptorSets(vk.device(), 1, &wds, 0, nullptr);
    return true;
}

void VkWorldRenderer::destroy_texture(VkContext& vk, GpuTexture& tex) {
    if (tex.view != VK_NULL_HANDLE) vkDestroyImageView(vk.device(), tex.view, nullptr);
    if (tex.image != VK_NULL_HANDLE) vkDestroyImage(vk.device(), tex.image, nullptr);
    if (tex.memory != VK_NULL_HANDLE) vkFreeMemory(vk.device(), tex.memory, nullptr);
    tex = {};
}

bool VkWorldRenderer::create_pipeline(VkContext& vk) {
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

    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
    VkDescriptorPoolCreateInfo dpci{};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = 4;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &pool_size;
    if (vkCreateDescriptorPool(vk.device(), &dpci, nullptr, &desc_pool_) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_NEAREST;   // Authentic crisp 3DO pixel art!
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(vk.device(), &sci, nullptr, &sampler_) != VK_SUCCESS) return false;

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
        IM_LOGE("vkCreateGraphicsPipelines failed: %d", static_cast<int>(res));
        return false;
    }
    return true;
}

void VkWorldRenderer::build_static_walls(VkContext& vk, const WorldB3D& world, const WorldCelBank& bank,
                                         const FloorAssets& floor, const OverworldSprites& sprites) {
    // 1. Pack Wall + Floor Atlas (4096x4096 easily fits all 876 4x wall textures + 19 floor tiles)
    TextureAtlas wf_atlas(4096, 4096);
    fallback_rect_ = wf_atlas.add_solid(120, 128, 145, 255);

    for (int i = 0; i < 15; ++i) {
        floor_rects_[static_cast<size_t>(i)] = wf_atlas.add(floor.near_tiles[static_cast<size_t>(i)]);
    }
    for (int i = 0; i < 4; ++i) {
        lake_rects_[static_cast<size_t>(i)] = wf_atlas.add(floor.lake_frames[static_cast<size_t>(i)]);
    }

    // Collect unique wall & bank-item texture IDs, decode, sort by descending height for tight packing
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

    // 2. Pack Sprite Atlas (AllStaticObjects + prop anims + character run sets, sorted by descending height)
    TextureAtlas sp_atlas(4096, 4096);
    static_obj_rects_.resize(sprites.static_near.size());
    for (size_t i = 0; i < 27; ++i) prop_anim_rects_[i].resize(sprites.prop_anims[i].frames.size());
    for (size_t cid = 0; cid < 19; ++cid) char_run_rects_[cid].resize(sprites.char_run[cid].frames.size());

    struct SpriteEntry {
        const RgbaImage* img;
        AtlasRect* dst;
    };
    std::vector<SpriteEntry> sp_list;
    for (size_t i = 0; i < sprites.static_near.size(); ++i) {
        sp_list.push_back({&sprites.static_near[i], &static_obj_rects_[i]});
    }
    for (size_t i = 0; i < 27; ++i) {
        const auto& frames = sprites.prop_anims[i].frames;
        for (size_t f = 0; f < frames.size(); ++f) {
            sp_list.push_back({&frames[f], &prop_anim_rects_[i][f]});
        }
    }
    for (size_t cid = 0; cid < 19; ++cid) {
        const auto& frames = sprites.char_run[cid].frames;
        for (size_t f = 0; f < frames.size(); ++f) {
            sp_list.push_back({&frames[f], &char_run_rects_[cid][f]});
        }
    }
    std::sort(sp_list.begin(), sp_list.end(),
              [](const SpriteEntry& a, const SpriteEntry& b) { return a.img->h > b.img->h; });
    int packed_sprites = 0;
    for (const auto& se : sp_list) {
        *se.dst = sp_atlas.add(*se.img);
        if (se.dst->valid) ++packed_sprites;
    }
    IM_LOGI("Packed %d/%zu sprite frames into 4096x4096 sprite atlas", packed_sprites, sp_list.size());
    upload_atlas(vk, sp_atlas, sprite_tex_);

    // 3. Build static GPU vertex/index buffers for ALL overworld wall quads
    std::vector<WorldVertex> verts;
    std::vector<uint32_t> inds;
    verts.reserve(world.quads.size() * 4);
    inds.reserve(world.quads.size() * 6);

    for (const auto& q : world.quads) {
        auto it = wall_rects_.find(q.tex_id);
        const AtlasRect& r = (it != wall_rects_.end() && it->second.valid) ? it->second : fallback_rect_;

        // UV_WALL from native/view.c: (far top, near top, near bottom, far bottom) -> {{1,0},{0,0},{0,1},{1,1}}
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
    IM_LOGI("VkWorldRenderer: built static city mesh (%zu verts, %u indices)", verts.size(), wall_index_count_);
}

bool VkWorldRenderer::init(VkContext& vk,
                           const WorldB3D& world,
                           const WorldCelBank& bank,
                           const FloorAssets& floor,
                           const OverworldSprites& sprites) {
    if (!create_pipeline(vk)) return false;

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

    floor_verts_cpu_.reserve(kMaxFloorQuads * 4);
    floor_inds_cpu_.reserve(kMaxFloorQuads * 6);
    sprite_verts_cpu_.reserve(kMaxSpriteQuads * 4);
    sprite_inds_cpu_.reserve(kMaxSpriteQuads * 6);
    return true;
}

void VkWorldRenderer::prepare_frame(const WorldB3D& world,
                                    const FloorAssets& floor,
                                    const WorldSim& sim,
                                    float alpha,
                                    const glm::vec3& /*eye_pos_m*/,
                                    const glm::vec3& cam_right_horiz) {
    float px = sim.interp_x(alpha);
    float py = sim.interp_y(alpha);
    double t_sec = sim.sim_time_sec();
    int lake_phase = sim.lake_phase();

    // 1. Rebuild 35x35 floor tile patch around player
    floor_verts_cpu_.clear();
    floor_inds_cpu_.clear();
    constexpr int kRadius = 17;  // 35x35 = 1225 tiles (~560 world units across)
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

            const AtlasRect& r = (tile == 9) ? lake_rects_[static_cast<size_t>(lake_phase & 3)]
                                             : floor_rects_[tile];
            if (!r.valid) continue;

            glm::vec3 p0 = world_to_vk(x0, y0, 0.0f);
            glm::vec3 p1 = world_to_vk(x1, y0, 0.0f);
            glm::vec3 p2 = world_to_vk(x1, y1, 0.0f);
            glm::vec3 p3 = world_to_vk(x0, y1, 0.0f);

            uint32_t base = static_cast<uint32_t>(floor_verts_cpu_.size());
            floor_verts_cpu_.push_back({{p0.x, p0.y, p0.z}, {r.u0, r.v0}, 1.0f, 0.0f});
            floor_verts_cpu_.push_back({{p1.x, p1.y, p1.z}, {r.u1, r.v0}, 1.0f, 0.0f});
            floor_verts_cpu_.push_back({{p2.x, p2.y, p2.z}, {r.u1, r.v1}, 1.0f, 0.0f});
            floor_verts_cpu_.push_back({{p3.x, p3.y, p3.z}, {r.u0, r.v1}, 1.0f, 0.0f});
            floor_inds_cpu_.push_back(base + 0);
            floor_inds_cpu_.push_back(base + 1);
            floor_inds_cpu_.push_back(base + 2);
            floor_inds_cpu_.push_back(base + 0);
            floor_inds_cpu_.push_back(base + 2);
            floor_inds_cpu_.push_back(base + 3);
        }
    }
    floor_index_count_ = static_cast<uint32_t>(floor_inds_cpu_.size());
    if (floor_index_count_ > 0) {
        std::memcpy(floor_vb_.mapped, floor_verts_cpu_.data(), floor_verts_cpu_.size() * sizeof(WorldVertex));
        std::memcpy(floor_ib_.mapped, floor_inds_cpu_.data(), floor_inds_cpu_.size() * sizeof(uint32_t));
    }

    // 2. Rebuild upright cylindrical billboards (props, trees/items, living movers)
    sprite_verts_cpu_.clear();
    sprite_inds_cpu_.clear();

    glm::vec3 right_dir = glm::normalize(glm::vec3(cam_right_horiz.x, 0.0f, cam_right_horiz.z));
    if (!std::isfinite(right_dir.x)) right_dir = {1.0f, 0.0f, 0.0f};
    const glm::vec3 up_dir = {0.0f, 1.0f, 0.0f};
    constexpr float s = WorldSim::kWorldToMeters;
    const float max_d2 = (sim.draw_distance() + 40.0f) * (sim.draw_distance() + 40.0f);

    auto emit_billboard = [&](float wx, float wy, float wz, float w_units, float h_units,
                              const AtlasRect& r, bool mirror_u, bool bright, float v_crop_bottom = 0.0f) {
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
        sprite_verts_cpu_.push_back({{tl.x, tl.y, tl.z}, {u_left, r.v0}, 1.0f, br_flag});
        sprite_verts_cpu_.push_back({{tr.x, tr.y, tr.z}, {u_right, r.v0}, 1.0f, br_flag});
        sprite_verts_cpu_.push_back({{br.x, br.y, br.z}, {u_right, v_bot}, 1.0f, br_flag});
        sprite_verts_cpu_.push_back({{bl.x, bl.y, bl.z}, {u_left, v_bot}, 1.0f, br_flag});
        sprite_inds_cpu_.push_back(base + 0);
        sprite_inds_cpu_.push_back(base + 1);
        sprite_inds_cpu_.push_back(base + 2);
        sprite_inds_cpu_.push_back(base + 0);
        sprite_inds_cpu_.push_back(base + 2);
        sprite_inds_cpu_.push_back(base + 3);
    };

    // 2a. Static object item spawns & procedural trees (from AllStaticObjects)
    for (const auto& it : world.items) {
        if (it.from_bank) continue;  // bank items drawn in wall atlas pass if needed later
        float dx = it.x - px, dy = it.y - py;
        if (dx * dx + dy * dy > max_d2) continue;
        if (it.oid >= 0 && static_cast<size_t>(it.oid) < static_obj_rects_.size()) {
            emit_billboard(it.x, it.y, it.z, it.w, it.h, static_obj_rects_[static_cast<size_t>(it.oid)], false, false);
        }
    }

    // 2b. Placed props (sub=3 turntable views, sub=6 clock anim)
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

    // 2c. Living movers (interpolated positions + 8-view turntable + walk phase + lake clip!)
    for (const auto& m : sim.movers()) {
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
        size_t fi = static_cast<size_t>(view * 8 + (m.phase & 7)) % frames.size();
        float crop = m.in_lake ? 0.45f : 0.0f;
        emit_billboard(mx, my, m.ground_offset, m.width, m.height, frames[fi], mirror, false, crop);
    }

    sprite_index_count_ = static_cast<uint32_t>(sprite_inds_cpu_.size());
    if (sprite_index_count_ > 0) {
        std::memcpy(sprite_vb_.mapped, sprite_verts_cpu_.data(), sprite_verts_cpu_.size() * sizeof(WorldVertex));
        std::memcpy(sprite_ib_.mapped, sprite_inds_cpu_.data(), sprite_inds_cpu_.size() * sizeof(uint32_t));
    }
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

    PushConstants pc{};
    pc.view_proj = view_proj;
    pc.eye_pos_fog_end = {eye_pos_m.x, eye_pos_m.y, eye_pos_m.z, sim.draw_distance() * WorldSim::kWorldToMeters};
    pc.fog_color_start = {0.02f, 0.03f, 0.07f, 130.0f * WorldSim::kWorldToMeters};
    pc.flags = {0.0f, 0.35f + 0.65f * (static_cast<float>(sim.city_power_level()) / 7.0f), 0.0f, 0.0f};

    VkDeviceSize zero_off = 0;

    // Pass 1: Static City Walls (opaque, wall_floor_tex_)
    if (wall_index_count_ > 0) {
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                                0, 1, &wall_floor_tex_.desc_set, 0, nullptr);
        vkCmdPushConstants(cb, pipeline_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(cb, 0, 1, &wall_vb_.buffer, &zero_off);
        vkCmdBindIndexBuffer(cb, wall_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, wall_index_count_, 1, 0, 0, 0);
    }

    // Pass 2: Dynamic Floor Patch + Animated Lake (opaque, wall_floor_tex_)
    if (floor_index_count_ > 0) {
        vkCmdBindVertexBuffers(cb, 0, 1, &floor_vb_.buffer, &zero_off);
        vkCmdBindIndexBuffer(cb, floor_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, floor_index_count_, 1, 0, 0, 0);
    }

    // Pass 3: Billboards — Props, Procedural Trees, Item Spawns, Living Movers (alpha cutout, sprite_tex_)
    if (sprite_index_count_ > 0) {
        pc.flags.x = 0.5f;  // alpha cutout for transparent CEL pixels
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_,
                                0, 1, &sprite_tex_.desc_set, 0, nullptr);
        vkCmdPushConstants(cb, pipeline_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(pc), &pc);
        vkCmdBindVertexBuffers(cb, 0, 1, &sprite_vb_.buffer, &zero_off);
        vkCmdBindIndexBuffer(cb, sprite_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cb, sprite_index_count_, 1, 0, 0, 0);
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
    destroy_texture(vk, wall_floor_tex_);
    destroy_texture(vk, sprite_tex_);
    if (pipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(vk.device(), pipeline_, nullptr);
    if (pipeline_layout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(vk.device(), pipeline_layout_, nullptr);
    if (sampler_ != VK_NULL_HANDLE) vkDestroySampler(vk.device(), sampler_, nullptr);
    if (desc_pool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(vk.device(), desc_pool_, nullptr);
    if (desc_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(vk.device(), desc_layout_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
    pipeline_layout_ = VK_NULL_HANDLE;
    sampler_ = VK_NULL_HANDLE;
    desc_pool_ = VK_NULL_HANDLE;
    desc_layout_ = VK_NULL_HANDLE;
}

}  // namespace im
