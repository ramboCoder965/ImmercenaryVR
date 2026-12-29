#include "render/vk_frontend.h"
#include "core/localization.h"
#include "core/log.h"
#include "render/shaders_spv.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace im {

namespace {

struct FrontendPush {
    glm::mat4 mvp;
};

bool load_first_cel(const OperaVfs& vfs, const std::string& path, RgbaImage& out) {
    std::vector<uint8_t> raw;
    std::vector<RgbaImage> frames;
    if (!vfs.read_file(path, raw) || !decode_cel_file(raw, frames) || frames.empty()) return false;
    out = std::move(frames[0]);
    return true;
}

}  // namespace

bool VkFrontend::load_assets(const OperaVfs& vfs) {
    canvas_.assign(static_cast<size_t>(kW * kH * 4), 255);
    load_first_cel(vfs, "Perfect/Film/TitleScreen.3cel", title_screen_);
    load_first_cel(vfs, "Perfect/Film/StatsBG.cel", stats_bg_);
    load_first_cel(vfs, "Perfect/Film/StatsPage1.cel", stats_page1_);
    load_first_cel(vfs, "Perfect/Film/StatsPage2.cel", stats_page2_);
    load_first_cel(vfs, "Perfect/Film/LostWeapon.cel", lost_weapon_);

    std::vector<uint8_t> raw;
    if (vfs.read_file("Perfect/Weapons/AllWeaponIcons", raw)) decode_cel_file(raw, wpn_color_);
    if (vfs.read_file("Perfect/Weapons/AllBWWeaponIcons", raw)) decode_cel_file(raw, wpn_bw_);

    IM_LOGI("VkFrontend: loaded TitleScreen(%dx%d), StatsPage1(%dx%d), StatsPage2(%dx%d), Icons(%zu/%zu)",
            title_screen_.w, title_screen_.h, stats_page1_.w, stats_page1_.h,
            stats_page2_.w, stats_page2_.h, wpn_color_.size(), wpn_bw_.size());
    return true;
}

bool VkFrontend::create_pipelines(VkContext& vk) {
    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                         VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &binding};
    if (vkCreateDescriptorSetLayout(vk.device(), &dslci, nullptr, &desc_layout_) != VK_SUCCESS) return false;

    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, 1, &pool_size};
    if (vkCreateDescriptorPool(vk.device(), &dpci, nullptr, &desc_pool_) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(vk.device(), &sci, nullptr, &sampler_) != VK_SUCCESS) return false;

    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(FrontendPush)};
    VkPipelineLayoutCreateInfo plci{};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &desc_layout_;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(vk.device(), &plci, nullptr, &pipeline_layout_) != VK_SUCCESS) return false;

    auto mk_sh = [&](const uint32_t* code, size_t bytes) -> VkShaderModule {
        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, bytes, code};
        VkShaderModule m = VK_NULL_HANDLE;
        vkCreateShaderModule(vk.device(), &smci, nullptr, &m);
        return m;
    };
    VkShaderModule vert = mk_sh(kHudVertSpv, sizeof(kHudVertSpv));
    VkShaderModule frag = mk_sh(kHudFragSpv, sizeof(kHudFragSpv));
    if (!vert || !frag) return false;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr};

    VkVertexInputBindingDescription vbind{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 3> vattrs{{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pos)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, color)},
    }};

    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0,
                                            1, &vbind, static_cast<uint32_t>(vattrs.size()), vattrs.data()};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0,
                                              VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr};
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

    const VkDynamicState dyn_s[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dyn_s};

    VkPipelineDepthStencilStateCreateInfo ds2d{};
    ds2d.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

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

    VkResult r1 = vkCreateGraphicsPipelines(vk.device(), VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeline_2d_);

    VkPipelineDepthStencilStateCreateInfo ds3d{};
    ds3d.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds3d.depthTestEnable = VK_TRUE;
    ds3d.depthWriteEnable = VK_TRUE;
    ds3d.depthCompareOp = VK_COMPARE_OP_LESS;
    gpci.pDepthStencilState = &ds3d;
    VkResult r2 = vkCreateGraphicsPipelines(vk.device(), VK_NULL_HANDLE, 1, &gpci, nullptr, &pipeline_3d_);

    vkDestroyShaderModule(vk.device(), vert, nullptr);
    vkDestroyShaderModule(vk.device(), frag, nullptr);
    return (r1 == VK_SUCCESS && r2 == VK_SUCCESS);
}

bool VkFrontend::create_texture_and_buffers(VkContext& vk) {
    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_SRGB;
    ici.extent = {kW, kH, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateImage(vk.device(), &ici, nullptr, &tex_image_) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(vk.device(), tex_image_, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                             vk.find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &tex_memory_) != VK_SUCCESS) return false;
    vkBindImageMemory(vk.device(), tex_image_, tex_memory_, 0);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = tex_image_;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_SRGB;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(vk.device(), &ivci, nullptr, &tex_view_) != VK_SUCCESS) return false;

    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, desc_pool_, 1, &desc_layout_};
    if (vkAllocateDescriptorSets(vk.device(), &dsai, &desc_set_) != VK_SUCCESS) return false;

    VkDescriptorImageInfo dii{sampler_, tex_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wds{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, desc_set_, 0, 0, 1,
                             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &dii, nullptr, nullptr};
    vkUpdateDescriptorSets(vk.device(), 1, &wds, 0, nullptr);

    VkDeviceSize staging_sz = static_cast<VkDeviceSize>(kW * kH * 4);
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, staging_sz,
                           VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
    if (vkCreateBuffer(vk.device(), &bci, nullptr, &staging_buf_) != VK_SUCCESS) return false;
    vkGetBufferMemoryRequirements(vk.device(), staging_buf_, &req);
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = vk.find_memory_type(
        req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(vk.device(), &mai, nullptr, &staging_mem_) != VK_SUCCESS) return false;
    vkBindBufferMemory(vk.device(), staging_buf_, staging_mem_, 0);
    vkMapMemory(vk.device(), staging_mem_, 0, staging_sz, 0, &staging_mapped_);

    const Vertex quad[6] = {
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
    return true;
}

bool VkFrontend::init_gpu(VkContext& vk) {
    if (canvas_.size() != static_cast<size_t>(kW * kH * 4)) {
        canvas_.assign(static_cast<size_t>(kW * kH * 4), 255);
    }
    if (!create_pipelines(vk)) return false;
    if (!create_texture_and_buffers(vk)) return false;
    gpu_ready_ = true;
    return true;
}

void VkFrontend::shutdown_gpu(VkContext& vk) {
    if (!gpu_ready_ || vk.device() == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(vk.device());
    if (staging_mapped_ && staging_mem_ != VK_NULL_HANDLE) {
        vkUnmapMemory(vk.device(), staging_mem_);
        staging_mapped_ = nullptr;
    }
    if (quad_vb_) vkDestroyBuffer(vk.device(), quad_vb_, nullptr);
    if (quad_vb_mem_) vkFreeMemory(vk.device(), quad_vb_mem_, nullptr);
    if (staging_buf_) vkDestroyBuffer(vk.device(), staging_buf_, nullptr);
    if (staging_mem_) vkFreeMemory(vk.device(), staging_mem_, nullptr);
    if (tex_view_) vkDestroyImageView(vk.device(), tex_view_, nullptr);
    if (tex_image_) vkDestroyImage(vk.device(), tex_image_, nullptr);
    if (tex_memory_) vkFreeMemory(vk.device(), tex_memory_, nullptr);
    if (pipeline_2d_) vkDestroyPipeline(vk.device(), pipeline_2d_, nullptr);
    if (pipeline_3d_) vkDestroyPipeline(vk.device(), pipeline_3d_, nullptr);
    if (pipeline_layout_) vkDestroyPipelineLayout(vk.device(), pipeline_layout_, nullptr);
    if (sampler_) vkDestroySampler(vk.device(), sampler_, nullptr);
    if (desc_pool_) vkDestroyDescriptorPool(vk.device(), desc_pool_, nullptr);
    if (desc_layout_) vkDestroyDescriptorSetLayout(vk.device(), desc_layout_, nullptr);
    quad_vb_ = staging_buf_ = VK_NULL_HANDLE;
    quad_vb_mem_ = staging_mem_ = tex_memory_ = VK_NULL_HANDLE;
    tex_image_ = VK_NULL_HANDLE;
    tex_view_ = VK_NULL_HANDLE;
    pipeline_2d_ = pipeline_3d_ = VK_NULL_HANDLE;
    pipeline_layout_ = VK_NULL_HANDLE;
    sampler_ = VK_NULL_HANDLE;
    desc_pool_ = VK_NULL_HANDLE;
    desc_layout_ = VK_NULL_HANDLE;
    gpu_ready_ = false;
}

void VkFrontend::clear(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    for (size_t i = 0; i < canvas_.size(); i += 4) {
        canvas_[i + 0] = r; canvas_[i + 1] = g; canvas_[i + 2] = b; canvas_[i + 3] = a;
    }
}

void VkFrontend::set_px(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (x < 0 || x >= kW || y < 0 || y >= kH || a == 0) return;
    uint8_t* dst = canvas_.data() + static_cast<size_t>((y * kW + x) * 4);
    if (a == 255) {
        dst[0] = r; dst[1] = g; dst[2] = b; dst[3] = 255;
    } else {
        uint32_t inv = 255u - a;
        dst[0] = static_cast<uint8_t>((r * a + dst[0] * inv) / 255u);
        dst[1] = static_cast<uint8_t>((g * a + dst[1] * inv) / 255u);
        dst[2] = static_cast<uint8_t>((b * a + dst[2] * inv) / 255u);
        dst[3] = 255;
    }
}

void VkFrontend::fill_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    int x0 = std::max(0, x), y0 = std::max(0, y);
    int x1 = std::min(kW, x + w), y1 = std::min(kH, y + h);
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px)
            set_px(px, py, r, g, b, a);
}

void VkFrontend::stroke_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    fill_rect(x, y, w, 1, r, g, b, a);
    fill_rect(x, y + h - 1, w, 1, r, g, b, a);
    fill_rect(x, y, 1, h, r, g, b, a);
    fill_rect(x + w - 1, y, 1, h, r, g, b, a);
}

void VkFrontend::blit_scaled(const RgbaImage& img, int dx, int dy, int dw, int dh) {
    if (img.w <= 0 || img.h <= 0 || img.rgba.empty() || dw <= 0 || dh <= 0) return;
    for (int y = 0; y < dh; ++y) {
        int sy = (y * img.h) / dh;
        for (int x = 0; x < dw; ++x) {
            int sx = (x * img.w) / dw;
            const uint8_t* src = img.rgba.data() + static_cast<size_t>((sy * img.w + sx) * 4);
            if (src[3] > 8) set_px(dx + x, dy + y, src[0], src[1], src[2], src[3]);
        }
    }
}

void VkFrontend::render_title_menu(const GameShell& shell, const FontBank& fonts) {
    clear(6, 10, 18, 255);
    if (!title_screen_.rgba.empty()) {
        blit_scaled(title_screen_, 0, 0, kW, kH);
    }

    // Translucent right-hand menu panel matching 0x0037c0 coordinates (expanded cleanly for 7 items)
    fill_rect(150, 42, 164, 158, 6, 14, 26, 210);
    stroke_rect(150, 42, 164, 158, 65, 210, 245, 240);

    const ImmerFont& mf = fonts.menu2.is_loaded() ? fonts.menu2 : fonts.menu;
    const ImmerFont& sm = fonts.mon8.is_loaded() ? fonts.mon8 : fonts.mon6;
    const auto& loc = Localization::instance();

    // 7 items: 5 original + Settings submenu + Optional 120 FPS quick toggle
    const char* items[7] = {
        loc.resolve("menu.new_jump", "New Jump"),
        loc.resolve("menu.resume", "Resume"),
        loc.resolve("menu.save", "Save..."),
        loc.resolve("menu.load", "Load..."),
        loc.resolve("menu.practice", "Practice"),
        loc.resolve("menu.settings", "SETTINGS / VR..."),
        shell.high_refresh_120hz() ? "FPS MODE: 120 HZ" : "FPS MODE: 90/STD",
    };
    bool enabled[7] = {
        true,
        shell.in_active_game(),
        shell.in_active_game(),
        shell.any_save_exists(),
        shell.practice_unlocked(),
        true,
        true,
    };

    for (int i = 0; i < 7; ++i) {
        int y = 50 + i * 20;
        bool sel = (shell.menu_cursor() == i);
        if (sel) {
            fill_rect(156, y - 2, 152, 17, 24, 92, 130, 225);
            stroke_rect(156, y - 2, 152, 17, 105, 245, 255, 255);
        }
        uint8_t r = sel ? 255 : (enabled[i] ? 150 : 80);
        uint8_t g = sel ? 250 : (enabled[i] ? 225 : 100);
        uint8_t b = sel ? 190 : (enabled[i] ? 245 : 115);
        int x = enabled[i] ? 164 : 176;
        if (i >= 5) {
            sm.draw_text(canvas_.data(), kW, kH, 162, y + 2, items[i], r, g, b);
        } else {
            mf.draw_text(canvas_.data(), kW, kH, x, y, items[i], r, g, b);
        }
    }

    sm.draw_text(canvas_.data(), kW, kH, 10, 226, "UP/DOWN SELECT   ENTER/A CONFIRM   F WATCH INTRO", 160, 215, 235);
}

void VkFrontend::render_save_load(const GameShell& shell, const FontBank& fonts) {
    clear(6, 12, 22, 255);
    if (!title_screen_.rgba.empty()) blit_scaled(title_screen_, 0, 0, kW, kH);
    fill_rect(44, 24, 232, 192, 6, 14, 28, 228);
    stroke_rect(44, 24, 232, 192, 75, 220, 250, 255);

    const ImmerFont& mf = fonts.menu2.is_loaded() ? fonts.menu2 : fonts.menu;
    const ImmerFont& sm = fonts.mon8.is_loaded() ? fonts.mon8 : fonts.mon6;
    mf.draw_text(canvas_.data(), kW, kH, 68, 32,
                 shell.save_browser_is_saving() ? "SAVE MISSION SLOT" : "LOAD MISSION SLOT",
                 100, 245, 255);

    const auto& slots = shell.save_slots();
    for (int i = 0; i < GameShell::kSaveSlotCount; ++i) {
        int y = 54 + i * 18;
        bool sel = (shell.menu_cursor() == i);
        if (sel) {
            fill_rect(54, y - 2, 212, 16, 24, 95, 135, 220);
            stroke_rect(54, y - 2, 212, 16, 100, 245, 255, 255);
        }
        char line[64];
        std::snprintf(line, sizeof(line), "%d. %s", i + 1, slots[static_cast<size_t>(i)].label.c_str());
        sm.draw_text(canvas_.data(), kW, kH, 62, y + 2, line,
                     sel ? 255 : 185, sel ? 255 : 220, sel ? 180 : 240);
    }
    sm.draw_text(canvas_.data(), kW, kH, 62, 202, "ENTER CONFIRM   ESC BACK", 150, 205, 225);
}

void VkFrontend::draw_builtin_text(int x, int y, const char* text,
                                   uint8_t r, uint8_t g, uint8_t b, int scale) {
    // Compact zero-dependency 5x7 uppercase/ASCII bitmap font for Missing-Disc & fallback UI
    static constexpr uint8_t kGlyphs[][7] = {
        // Space (32)
        {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
        // ! " # $ % & ' ( ) * + , - . /
        {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, {0x0A,0x0A,0x00,0x00,0x00,0x00,0x00},
        {0x0A,0x1F,0x0A,0x1F,0x0A,0x00,0x00}, {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04},
        {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, {0x08,0x14,0x14,0x08,0x15,0x12,0x0D},
        {0x04,0x04,0x00,0x00,0x00,0x00,0x00}, {0x02,0x04,0x08,0x08,0x08,0x04,0x02},
        {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, {0x00,0x04,0x15,0x0E,0x15,0x04,0x00},
        {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, {0x00,0x00,0x00,0x00,0x00,0x04,0x08},
        {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C},
        {0x01,0x02,0x02,0x04,0x08,0x08,0x10},
        // 0..9 (48..57)
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
        {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E},
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
        // : ; < = > ? @ (58..64)
        {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}, {0x00,0x04,0x04,0x00,0x04,0x04,0x08},
        {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00},
        {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, {0x0E,0x11,0x02,0x04,0x04,0x00,0x04},
        {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E},
        // A..Z (65..90)
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
        {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
        {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
        {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
        {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
        {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
        {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
        {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
        {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
        {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x11,0x0A,0x0A,0x04},
        {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
        {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
        // [ \ ] ^ _ (91..95)
        {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, {0x10,0x08,0x08,0x04,0x02,0x02,0x01},
        {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, {0x04,0x0A,0x11,0x00,0x00,0x00,0x00},
        {0x00,0x00,0x00,0x00,0x00,0x00,0x1F},
    };
    if (!text) return;
    int cx = x;
    for (const char* p = text; *p; ++p) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 'a' + 'A');
        if (c >= 32 && c <= 95) {
            const uint8_t* rows = kGlyphs[c - 32];
            for (int ry = 0; ry < 7; ++ry) {
                for (int rx = 0; rx < 5; ++rx) {
                    if (rows[ry] & (1u << (4 - rx))) {
                        fill_rect(cx + rx * scale, y + ry * scale, scale, scale, r, g, b, 255);
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

void VkFrontend::render_settings(const GameShell& shell, const FontBank& fonts) {
    clear(6, 12, 22, 255);
    if (!title_screen_.rgba.empty()) blit_scaled(title_screen_, 0, 0, kW, kH);
    fill_rect(28, 14, 264, 212, 6, 14, 28, 232);
    stroke_rect(28, 14, 264, 212, 75, 220, 250, 255);

    const ImmerFont& mf = fonts.menu2.is_loaded() ? fonts.menu2 : fonts.menu;
    const ImmerFont& sm = fonts.mon8.is_loaded() ? fonts.mon8 : fonts.mon6;
    mf.draw_text(canvas_.data(), kW, kH, 68, 20, "VR & SYSTEM SETTINGS", 100, 245, 255);

    const auto& st = shell.settings();
    for (int i = 0; i < UserSettings::kRowCount; ++i) {
        int y = 40 + i * 17;
        bool sel = (shell.menu_cursor() == i);
        if (sel) {
            fill_rect(36, y - 2, 248, 15, 24, 95, 135, 225);
            stroke_rect(36, y - 2, 248, 15, 100, 245, 255, 255);
        }
        std::string label = st.format_row(i);
        sm.draw_text(canvas_.data(), kW, kH, 44, y + 1, label.c_str(),
                     sel ? 255 : 185, sel ? 255 : 220, sel ? 180 : 240);
    }
    sm.draw_text(canvas_.data(), kW, kH, 44, 212, "ENTER/A TOGGLE   ESC/B SAVE & BACK", 150, 205, 225);
}

void VkFrontend::render_film(const CinepakPlayer& film, const FontBank& fonts) {
    clear(0, 0, 0, 255);
    if (film.is_open() && film.width() > 0 && film.height() > 0 && !film.frame_rgba().empty()) {
        RgbaImage tmp{film.width(), film.height(), film.frame_rgba()};
        blit_scaled(tmp, 0, 0, kW, kH);
    }
    const ImmerFont& sm = fonts.mon6.is_loaded() ? fonts.mon6 : fonts.mon8;
    sm.draw_text(canvas_.data(), kW, kH, 8, 228, "SPACE / ESC SKIP", 180, 220, 235, 170);
}

void VkFrontend::render_stats(const GameShell& shell, const SaveState& save, const FontBank& fonts) {
    clear(6, 12, 24, 255);
    if (!stats_bg_.rgba.empty()) blit_scaled(stats_bg_, 0, 0, kW, kH);

    const ImmerFont& lg = fonts.stats14.is_loaded() ? fonts.stats14 : fonts.led12;
    const ImmerFont& sm = fonts.mon8.is_loaded() ? fonts.mon8 : fonts.mon6;

    fill_rect(10, 10, 300, 220, 6, 14, 26, 205);
    stroke_rect(10, 10, 300, 220, 65, 210, 245, 245);

    if (shell.stats_page() == 0) {
        if (!stats_page1_.rgba.empty()) blit_scaled(stats_page1_, 12, 12, 296, 190);
        char hdr[64];
        std::snprintf(hdr, sizeof(hdr), "JUMPS: %d    RANK: %u    TIER: %d",
                      save.stats_total.lost_or_jumps, static_cast<unsigned>(save.rank()), save.player_tier());
        sm.draw_text(canvas_.data(), kW, kH, 20, 18, hdr, 110, 245, 255);

        auto draw_vital = [&](int y, const char* name, int32_t cur_max, int32_t base_max) {
            int val = cur_max >> 16;
            int delta = (cur_max - base_max) >> 16;
            char row[64];
            std::snprintf(row, sizeof(row), "%-8s  %3d  (%+3d)", name, val, delta);
            sm.draw_text(canvas_.data(), kW, kH, 24, y, row, 225, 248, 255);
        };
        draw_vital(42, "DEFENSE", save.dmax, save.jump_base_d);
        draw_vital(58, "OFFENSE", save.omax, save.jump_base_o);
        draw_vital(74, "AGILITY", save.amax, save.jump_base_a);

        // 14 weapon icons (7 x 2), B&W when ammo == 0, LostWeapon X overlay on stats_jump.lost_or_jumps
        for (int i = 0; i < 14; ++i) {
            int ix = 24 + (i % 7) * 39;
            int iy = 104 + (i / 7) * 44;
            bool owned = (i == 0 || i == 13 || save.have_ammo(i) > 0);
            const auto& bank = owned ? wpn_color_ : wpn_bw_;
            if (static_cast<size_t>(i) < bank.size()) {
                blit_scaled(bank[static_cast<size_t>(i)], ix, iy, 32, 32);
            } else {
                stroke_rect(ix, iy, 32, 32, 50, 120, 150, 200);
            }
            if (save.stats_jump.lost_or_jumps == i && i > 0 && !lost_weapon_.rgba.empty()) {
                blit_scaled(lost_weapon_, ix, iy, 32, 32);
            }
        }
        sm.draw_text(canvas_.data(), kW, kH, 20, 214, "PAGE 1/2   TAB/SPACE NEXT PAGE   ENTER CONTINUE", 150, 215, 235);
    } else {
        if (!stats_page2_.rgba.empty()) blit_scaled(stats_page2_, 12, 12, 296, 190);
        sm.draw_text(canvas_.data(), kW, kH, 20, 18, "COMBAT STATS          LAST JUMP    TOTAL", 110, 245, 255);

        int eff_j = GameShell::compute_effectiveness(save.stats_jump);
        int eff_t = GameShell::compute_effectiveness(save.stats_total);
        int tot_cj = save.stats_jump.lower_crashes + save.stats_jump.higher_crashes;
        int tot_ct = save.stats_total.lower_crashes + save.stats_total.higher_crashes;

        auto row2 = [&](int y, const char* label, int v1, int v2) {
            char b[64];
            std::snprintf(b, sizeof(b), "%-18s %6d    %6d", label, v1, v2);
            sm.draw_text(canvas_.data(), kW, kH, 20, y, b, 225, 248, 255);
        };
        row2(38,  "EFFECTIVENESS %", eff_j, eff_t);
        row2(54,  "OFFENSE USED",    save.stats_jump.offense_spent >> 16, save.stats_total.offense_spent >> 16);
        row2(70,  "DAMAGE GIVEN",    save.stats_jump.damage_dealt >> 16,  save.stats_total.damage_dealt >> 16);
        row2(86,  "DAMAGE TAKEN",    save.stats_jump.damage_taken >> 16,  save.stats_total.damage_taken >> 16);
        row2(102, "LOWER CRASHES",   save.stats_jump.lower_crashes,       save.stats_total.lower_crashes);
        row2(118, "HIGHER CRASHES",  save.stats_jump.higher_crashes,      save.stats_total.higher_crashes);
        row2(134, "TOTAL CRASHES",   tot_cj,                              tot_ct);
        row2(150, "HUFFMANS",        save.stats_jump.huffmans,            save.stats_total.huffmans);

        int sec_j = save.stats_jump.ticks / 60;
        int sec_t = save.stats_total.ticks / 60;
        char tbuf[64];
        std::snprintf(tbuf, sizeof(tbuf), "TIME IN COMBAT      %02d:%02d   %02d:%02d:%02d",
                      sec_j / 60, sec_j % 60, sec_t / 3600, (sec_t / 60) % 60, sec_t % 60);
        sm.draw_text(canvas_.data(), kW, kH, 20, 170, tbuf, 120, 250, 210);
        (void)lg;
        sm.draw_text(canvas_.data(), kW, kH, 20, 214, "PAGE 2/2   TAB/SPACE PREV PAGE   ENTER CONTINUE", 150, 215, 235);
    }
}

void VkFrontend::render_doasys(const DoasysEngine& doasys, const SaveState& save, const FontBank& fonts) {
    clear(5, 10, 22, 255);
    stroke_rect(4, 4, kW - 8, kH - 8, 55, 220, 250, 240);

    const ImmerFont& sm = fonts.mon8.is_loaded() ? fonts.mon8 : fonts.mon6;
    const ImmerFont& md = fonts.message.is_loaded() ? fonts.message : sm;

    // Top bar: DOAsys Spire Healing Status
    char hdr[80];
    std::snprintf(hdr, sizeof(hdr), "DOASYS SPIRE   D:%3.0f/%3.0f  O:%3.0f/%3.0f  A:%3.0f/%3.0f",
                  save.d_float(), save.dmax_float(), save.o_float(), save.omax_float(),
                  save.a_float(), save.amax_float());
    fill_rect(8, 8, 304, 16, 12, 34, 54, 235);
    sm.draw_text(canvas_.data(), kW, kH, 12, 11, hdr, 100, 250, 220);

    // Left panel: Talking-head portrait with live lip-sync mouth frame!
    fill_rect(10, 30, 114, 118, 8, 16, 30, 235);
    stroke_rect(10, 30, 114, 118, 70, 210, 245, 240);
    if (const RgbaImage* face = doasys.current_face_frame()) {
        blit_scaled(*face, 14, 34, 106, 94);
    }
    const char* who = doasys.in_conversation() ? DoasysEngine::character_name(doasys.active_char_id())
                                               : "DOASYS LINK";
    md.draw_text(canvas_.data(), kW, kH, 14, 134, who, 120, 245, 255);

    // Right panel: DOA Question Menu or Speaker Selection
    fill_rect(130, 30, 180, 138, 8, 16, 30, 235);
    stroke_rect(130, 30, 180, 138, 70, 210, 245, 240);

    if (doasys.in_conversation()) {
        const auto& entries = doasys.menu_entries();
        int cur = doasys.menu_cursor();
        int visible = 8;
        int start = std::max(0, cur - visible / 2);
        if (start + visible > static_cast<int>(entries.size())) {
            start = std::max(0, static_cast<int>(entries.size()) - visible);
        }
        for (int i = 0; i < visible && start + i < static_cast<int>(entries.size()); ++i) {
            int idx = start + i;
            int ry = 36 + i * 16;
            bool sel = (idx == cur);
            if (sel) {
                fill_rect(134, ry - 2, 172, 14, 24, 92, 135, 225);
                stroke_rect(134, ry - 2, 172, 14, 105, 245, 255, 255);
            }
            sm.draw_text(canvas_.data(), kW, kH, 138, ry, entries[static_cast<size_t>(idx)].label.c_str(),
                         sel ? 255 : 185, sel ? 255 : 220, sel ? 180 : 240);
        }
    } else {
        sm.draw_text(canvas_.data(), kW, kH, 138, 40, "SELECT RITHM TO PLUG INTO:", 120, 245, 255);
        char b0[48], b1[48], b2[48];
        std::snprintf(b0, sizeof(b0), "1. %s (VIDEO)", DoasysEngine::character_name(doasys.video_char()));
        std::snprintf(b1, sizeof(b1), "2. %s (CROWD A)", DoasysEngine::character_name(doasys.crowd_a()));
        std::snprintf(b2, sizeof(b2), "3. %s (CROWD B)", DoasysEngine::character_name(doasys.crowd_b()));
        sm.draw_text(canvas_.data(), kW, kH, 142, 64, b0, 255, 240, 170);
        sm.draw_text(canvas_.data(), kW, kH, 142, 84, b1, 210, 240, 255);
        sm.draw_text(canvas_.data(), kW, kH, 142, 104, b2, 210, 240, 255);
        sm.draw_text(canvas_.data(), kW, kH, 142, 136, "ESC: EXIT SPIRE TO CITY", 140, 210, 225);
    }

    // Bottom subtitle box
    fill_rect(10, 174, 300, 54, 6, 14, 26, 235);
    stroke_rect(10, 174, 300, 54, 60, 170, 210, 225);
    const std::string& sub = doasys.current_subtitle();
    if (!sub.empty()) {
        // Simple 2-line wrap at ~46 chars
        std::string l1 = sub.substr(0, std::min<size_t>(46, sub.size()));
        sm.draw_text(canvas_.data(), kW, kH, 16, 182, l1.c_str(), 235, 250, 255);
        if (sub.size() > 46) {
            std::string l2 = sub.substr(46, std::min<size_t>(46, sub.size() - 46));
            sm.draw_text(canvas_.data(), kW, kH, 16, 198, l2.c_str(), 235, 250, 255);
        }
    } else {
        sm.draw_text(canvas_.data(), kW, kH, 16, 188, "DOASYS HEALING FIELD ACTIVE (+0.25 DOA/TICK)", 110, 245, 200);
    }
}

void VkFrontend::upload_canvas(VkContext& vk) {
    if (!gpu_ready_ || !staging_mapped_) return;
    std::memcpy(staging_mapped_, canvas_.data(), canvas_.size());
    vk.submit_oneshot([&](VkCommandBuffer cb) {
        VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, tex_image_,
                                    {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_dst);

        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {kW, kH, 1};
        vkCmdCopyBufferToImage(cb, staging_buf_, tex_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

        VkImageMemoryBarrier to_sh{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                                   VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                   VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, tex_image_,
                                   {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &to_sh);
    });
}

void VkFrontend::update_missing_disc(VkContext& vk, const std::string& expected_path, const std::string& detail) {
    if (!gpu_ready_) return;
    clear(8, 12, 22, 255);
    fill_rect(10, 12, 300, 216, 12, 20, 36, 245);
    stroke_rect(10, 12, 300, 216, 65, 215, 250, 255);
    fill_rect(12, 14, 296, 26, 20, 56, 86, 255);

    draw_builtin_text(28, 22, "IMMERCENARY VR - DISC REQUIRED", 120, 248, 255, 1);
    draw_builtin_text(20, 52, "NO COPYRIGHTED GAME DATA IS BUNDLED.", 255, 210, 120, 1);
    draw_builtin_text(20, 68, "SUPPLY YOUR OWN RETAIL 3DO DISC IMAGE", 200, 230, 245, 1);
    draw_builtin_text(20, 80, "(USA OR EUROPE .BIN / .IMG / .ISO):", 200, 230, 245, 1);

    fill_rect(18, 98, 284, 46, 6, 12, 22, 255);
    stroke_rect(18, 98, 284, 46, 95, 235, 255, 220);

    // Wrap expected_path across up to 3 lines of 44 chars
    const size_t max_cols = 44;
    for (int line = 0; line < 3; ++line) {
        size_t off = static_cast<size_t>(line) * max_cols;
        if (off >= expected_path.size()) break;
        std::string part = expected_path.substr(off, max_cols);
        draw_builtin_text(24, 106 + line * 12, part.c_str(), 120, 255, 195, 1);
    }

    if (!detail.empty()) {
        std::string d = detail.substr(0, max_cols);
        draw_builtin_text(20, 156, d.c_str(), 245, 165, 110, 1);
    }
    draw_builtin_text(20, 178, "AUTO-DETECTING DISC EVERY 2 SECONDS...", 140, 230, 255, 1);
    draw_builtin_text(20, 196, "PRESS ESC OR SYSTEM MENU TO EXIT.", 165, 195, 215, 1);

    upload_canvas(vk);
}

void VkFrontend::update_and_upload(VkContext& vk,
                                   const GameShell& shell,
                                   const SaveState& save,
                                   const FontBank& fonts,
                                   const CinepakPlayer& film,
                                   const DoasysEngine& doasys) {
    if (!gpu_ready_) return;

    switch (shell.mode()) {
        case ShellMode::TitleMenu:    render_title_menu(shell, fonts); break;
        case ShellMode::SaveLoadMenu: render_save_load(shell, fonts); break;
        case ShellMode::SettingsMenu: render_settings(shell, fonts); break;
        case ShellMode::FilmTheater:  render_film(film, fonts); break;
        case ShellMode::StatsScreen:  render_stats(shell, save, fonts); break;
        case ShellMode::DoasysSpire:  render_doasys(doasys, save, fonts); break;
        default:                      return;
    }
    upload_canvas(vk);
}

void VkFrontend::record_draw_2d(VkCommandBuffer cb, VkExtent2D extent) const {
    if (!gpu_ready_ || pipeline_2d_ == VK_NULL_HANDLE) return;

    VkViewport vp{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D sc{{0, 0}, extent};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_2d_);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &desc_set_, 0, nullptr);

    // Aspect-preserving 4:3 pillarbox on widescreen monitors
    float win_aspect = (extent.height > 0) ? (static_cast<float>(extent.width) / static_cast<float>(extent.height)) : 1.3333f;
    float target_aspect = 4.0f / 3.0f;
    float sx = (win_aspect > target_aspect) ? (2.0f * target_aspect / win_aspect) : 2.0f;
    float sy = (win_aspect > target_aspect) ? -2.0f : (-2.0f * win_aspect / target_aspect);
    glm::mat4 mvp(1.0f);
    mvp[0][0] = sx;
    mvp[1][1] = sy;
    FrontendPush pc{mvp};
    vkCmdPushConstants(cb, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);

    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &quad_vb_, &off);
    vkCmdDraw(cb, 6, 1, 0, 0);
}

void VkFrontend::record_draw_vr_theater(VkCommandBuffer cb, VkExtent2D extent,
                                        const glm::mat4& view_proj) const {
    if (!gpu_ready_ || pipeline_3d_ == VK_NULL_HANDLE) return;

    VkViewport vp{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D sc{{0, 0}, extent};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_3d_);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &desc_set_, 0, nullptr);

    // Floating 2.4m x 1.8m (4:3) VR Theater Screen 2.6m straight ahead at eye level
    glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -2.6f)) *
                      glm::scale(glm::mat4(1.0f), glm::vec3(2.4f, 1.8f, 1.0f));
    FrontendPush pc{view_proj * model};
    vkCmdPushConstants(cb, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);

    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &quad_vb_, &off);
    vkCmdDraw(cb, 6, 1, 0, 0);
}

}  // namespace im
