#include "render/vk_context.h"
#include "core/log.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace im {

VkContext::~VkContext() {
    shutdown();
}

uint32_t VkContext::find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(physical_device_, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((type_filter & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    IM_LOGE("VkContext: no matching memory type (filter=0x%x props=0x%x)", type_filter, props);
    return 0;
}

VkFormat VkContext::pick_depth_format() const {
    const VkFormat candidates[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM,
    };
    for (VkFormat fmt : candidates) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physical_device_, fmt, &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            return fmt;
        }
    }
    return VK_FORMAT_D32_SFLOAT;
}

bool VkContext::create_depth_target(VkDepthTarget& dst, VkExtent2D extent) {
    destroy_depth_target(dst);
    if (extent.width == 0 || extent.height == 0) return false;

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = depth_format_;
    ici.extent = {extent.width, extent.height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(device_, &ici, nullptr, &dst.image) != VK_SUCCESS) {
        IM_LOGE("vkCreateImage(depth) failed");
        return false;
    }

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, dst.image, &req);

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    if (vkAllocateMemory(device_, &mai, nullptr, &dst.memory) != VK_SUCCESS) {
        IM_LOGE("vkAllocateMemory(depth) failed");
        destroy_depth_target(dst);
        return false;
    }
    vkBindImageMemory(device_, dst.image, dst.memory, 0);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = dst.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = depth_format_;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    ivci.subresourceRange.levelCount = 1;
    ivci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device_, &ivci, nullptr, &dst.view) != VK_SUCCESS) {
        IM_LOGE("vkCreateImageView(depth) failed");
        destroy_depth_target(dst);
        return false;
    }
    dst.extent = extent;
    return true;
}

void VkContext::destroy_depth_target(VkDepthTarget& dst) {
    if (device_ == VK_NULL_HANDLE) return;
    if (dst.view != VK_NULL_HANDLE) vkDestroyImageView(device_, dst.view, nullptr);
    if (dst.image != VK_NULL_HANDLE) vkDestroyImage(device_, dst.image, nullptr);
    if (dst.memory != VK_NULL_HANDLE) vkFreeMemory(device_, dst.memory, nullptr);
    dst = {};
}

bool VkContext::init_from_xr(VkInstance instance,
                             VkPhysicalDevice physical_device,
                             VkDevice device,
                             uint32_t queue_family_index,
                             uint32_t queue_index,
                             VkFormat color_format,
                             bool owns_device) {
    instance_ = instance;
    physical_device_ = physical_device;
    device_ = device;
    queue_family_index_ = queue_family_index;
    color_format_ = color_format;
    depth_format_ = pick_depth_format();
    owns_instance_ = owns_device;
    owns_device_ = owns_device;

    vkGetDeviceQueue(device_, queue_family_index_, queue_index, &queue_);
    if (!create_command_resources()) return false;
    if (!create_render_pass(color_format_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)) return false;

    IM_LOGI("VkContext initialized in OpenXR mode (colorFmt=%d, depthFmt=%d, queueFamily=%u)",
            static_cast<int>(color_format_), static_cast<int>(depth_format_), queue_family_index_);
    return true;
}

bool VkContext::init_standalone(const std::vector<const char*>& required_instance_exts,
                                VkSurfaceKHR (*create_surface_cb)(VkInstance, void*),
                                void* user_data,
                                uint32_t width,
                                uint32_t height) {
    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "Immercenary VR";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName = "ImmercenaryDecomp";
    app_info.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app_info;
    ici.enabledExtensionCount = static_cast<uint32_t>(required_instance_exts.size());
    ici.ppEnabledExtensionNames = required_instance_exts.data();

    VkResult res = vkCreateInstance(&ici, nullptr, &instance_);
    if (res != VK_SUCCESS) {
        IM_LOGE("vkCreateInstance failed: %d", static_cast<int>(res));
        return false;
    }
    owns_instance_ = true;

    surface_ = create_surface_cb ? create_surface_cb(instance_, user_data) : VK_NULL_HANDLE;
    if (surface_ == VK_NULL_HANDLE) {
        IM_LOGE("Failed to create Vulkan surface");
        return false;
    }

    uint32_t gpu_count = 0;
    vkEnumeratePhysicalDevices(instance_, &gpu_count, nullptr);
    if (gpu_count == 0) {
        IM_LOGE("No Vulkan physical devices found");
        return false;
    }
    std::vector<VkPhysicalDevice> gpus(gpu_count);
    vkEnumeratePhysicalDevices(instance_, &gpu_count, gpus.data());

    VkPhysicalDevice fallback_gpu = VK_NULL_HANDLE;
    uint32_t fallback_qf = 0;
    for (VkPhysicalDevice gpu : gpus) {
        uint32_t qf_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qf_count, nullptr);
        std::vector<VkQueueFamilyProperties> qfs(qf_count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &qf_count, qfs.data());

        for (uint32_t i = 0; i < qf_count; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface_, &present);
            if ((qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(gpu, &props);
                if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                    physical_device_ = gpu;
                    queue_family_index_ = i;
                    IM_LOGI("Selected discrete Vulkan GPU: %s", props.deviceName);
                    break;
                }
                if (fallback_gpu == VK_NULL_HANDLE) {
                    fallback_gpu = gpu;
                    fallback_qf = i;
                }
            }
        }
        if (physical_device_ != VK_NULL_HANDLE) break;
    }

    if (physical_device_ == VK_NULL_HANDLE) {
        if (fallback_gpu == VK_NULL_HANDLE) {
            IM_LOGE("No Vulkan GPU supports graphics + surface presentation");
            return false;
        }
        physical_device_ = fallback_gpu;
        queue_family_index_ = fallback_qf;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(physical_device_, &props);
        IM_LOGI("Selected Vulkan GPU: %s", props.deviceName);
    }

    depth_format_ = pick_depth_format();

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = queue_family_index_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;

    const char* dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = dev_exts;

    res = vkCreateDevice(physical_device_, &dci, nullptr, &device_);
    if (res != VK_SUCCESS) {
        IM_LOGE("vkCreateDevice failed: %d", static_cast<int>(res));
        return false;
    }
    owns_device_ = true;
    vkGetDeviceQueue(device_, queue_family_index_, 0, &queue_);

    if (!create_command_resources()) return false;

    VkSemaphoreCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (vkCreateSemaphore(device_, &sci, nullptr, &image_available_sem_) != VK_SUCCESS ||
        vkCreateSemaphore(device_, &sci, nullptr, &render_finished_sem_) != VK_SUCCESS) {
        IM_LOGE("Failed to create swapchain semaphores");
        return false;
    }

    return create_desktop_swapchain(width, height);
}

bool VkContext::create_command_resources() {
    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = queue_family_index_;
    if (vkCreateCommandPool(device_, &cpci, nullptr, &cmd_pool_) != VK_SUCCESS) {
        IM_LOGE("vkCreateCommandPool failed");
        return false;
    }

    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = cmd_pool_;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &cbai, &cmd_buf_) != VK_SUCCESS) {
        IM_LOGE("vkAllocateCommandBuffers failed");
        return false;
    }

    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device_, &fci, nullptr, &render_fence_) != VK_SUCCESS) {
        IM_LOGE("vkCreateFence failed");
        return false;
    }
    return true;
}

bool VkContext::create_render_pass(VkFormat color_fmt, VkImageLayout final_color_layout) {
    if (render_pass_ != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device_, render_pass_, nullptr);
        render_pass_ = VK_NULL_HANDLE;
    }

    std::array<VkAttachmentDescription, 2> atts{};
    // 0: Color
    atts[0].format = color_fmt;
    atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[0].finalLayout = final_color_layout;

    // 1: Depth
    atts[1].format = depth_format_;
    atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;
    subpass.pDepthStencilAttachment = &depth_ref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpci{};
    rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpci.attachmentCount = static_cast<uint32_t>(atts.size());
    rpci.pAttachments = atts.data();
    rpci.subpassCount = 1;
    rpci.pSubpasses = &subpass;
    rpci.dependencyCount = 1;
    rpci.pDependencies = &dep;

    if (vkCreateRenderPass(device_, &rpci, nullptr, &render_pass_) != VK_SUCCESS) {
        IM_LOGE("vkCreateRenderPass failed");
        return false;
    }
    return true;
}

bool VkContext::create_desktop_swapchain(uint32_t width, uint32_t height) {
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device_, surface_, &caps);

    uint32_t fmt_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &fmt_count, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(fmt_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &fmt_count, fmts.data());
    if (fmts.empty()) return false;

    VkSurfaceFormatKHR chosen = fmts[0];
    for (const auto& f : fmts) {
        if ((f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
    }
    color_format_ = chosen.format;

    if (caps.currentExtent.width != UINT32_MAX) {
        swapchain_extent_ = caps.currentExtent;
    } else {
        swapchain_extent_.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
        swapchain_extent_.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (swapchain_extent_.width == 0 || swapchain_extent_.height == 0) return false;

    uint32_t img_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) {
        img_count = caps.maxImageCount;
    }

    VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
    if (high_refresh_mode_) {
        uint32_t pm_count = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device_, surface_, &pm_count, nullptr);
        std::vector<VkPresentModeKHR> pms(pm_count);
        if (pm_count > 0) {
            vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device_, surface_, &pm_count, pms.data());
            for (VkPresentModeKHR pm : pms) {
                if (pm == VK_PRESENT_MODE_MAILBOX_KHR) {
                    present_mode = pm;
                    break;
                }
                if (pm == VK_PRESENT_MODE_IMMEDIATE_KHR && present_mode == VK_PRESENT_MODE_FIFO_KHR) {
                    present_mode = pm;
                }
            }
        }
    }

    VkSwapchainCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = surface_;
    sci.minImageCount = img_count;
    sci.imageFormat = chosen.format;
    sci.imageColorSpace = chosen.colorSpace;
    sci.imageExtent = swapchain_extent_;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = present_mode;
    sci.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(device_, &sci, nullptr, &swapchain_) != VK_SUCCESS) {
        IM_LOGE("vkCreateSwapchainKHR failed");
        return false;
    }

    if (!create_render_pass(color_format_, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)) return false;
    if (!create_depth_target(desktop_depth_, swapchain_extent_)) return false;

    uint32_t actual_count = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &actual_count, nullptr);
    std::vector<VkImage> imgs(actual_count);
    vkGetSwapchainImagesKHR(device_, swapchain_, &actual_count, imgs.data());

    swapchain_targets_.resize(actual_count);
    for (uint32_t i = 0; i < actual_count; ++i) {
        swapchain_targets_[i].image = imgs[i];

        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = imgs[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = color_format_;
        ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivci.subresourceRange.levelCount = 1;
        ivci.subresourceRange.layerCount = 1;
        if (vkCreateImageView(device_, &ivci, nullptr, &swapchain_targets_[i].view) != VK_SUCCESS) {
            IM_LOGE("vkCreateImageView failed");
            return false;
        }

        std::array<VkImageView, 2> fb_atts = {swapchain_targets_[i].view, desktop_depth_.view};
        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = render_pass_;
        fbci.attachmentCount = static_cast<uint32_t>(fb_atts.size());
        fbci.pAttachments = fb_atts.data();
        fbci.width = swapchain_extent_.width;
        fbci.height = swapchain_extent_.height;
        fbci.layers = 1;
        if (vkCreateFramebuffer(device_, &fbci, nullptr, &swapchain_targets_[i].framebuffer) != VK_SUCCESS) {
            IM_LOGE("vkCreateFramebuffer failed");
            return false;
        }
    }
    return true;
}

void VkContext::destroy_desktop_swapchain() {
    if (device_ == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(device_);
    for (auto& t : swapchain_targets_) {
        if (t.framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, t.framebuffer, nullptr);
        if (t.view != VK_NULL_HANDLE) vkDestroyImageView(device_, t.view, nullptr);
    }
    swapchain_targets_.clear();
    destroy_depth_target(desktop_depth_);
    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

bool VkContext::recreate_swapchain(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return true;
    destroy_desktop_swapchain();
    return create_desktop_swapchain(width, height);
}

void VkContext::set_high_refresh_mode(bool enable) {
    if (high_refresh_mode_ == enable) return;
    high_refresh_mode_ = enable;
    if (swapchain_ != VK_NULL_HANDLE && swapchain_extent_.width > 0 && swapchain_extent_.height > 0) {
        recreate_swapchain(swapchain_extent_.width, swapchain_extent_.height);
        IM_LOGI("VkContext: desktop 120 FPS high-refresh mode -> %s", enable ? "ON (Mailbox/Immediate)" : "OFF (FIFO VSync)");
    }
}

bool VkContext::submit_oneshot(const std::function<void(VkCommandBuffer)>& fn) const {
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = cmd_pool_;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device_, &cbai, &cb) != VK_SUCCESS) return false;

    VkCommandBufferBeginInfo cbbi{};
    cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &cbbi);
    fn(cb);
    vkEndCommandBuffer(cb);

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    bool ok = (vkQueueSubmit(queue_, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS);
    vkQueueWaitIdle(queue_);
    vkFreeCommandBuffers(device_, cmd_pool_, 1, &cb);
    return ok;
}

bool VkContext::render_desktop_frame(const float clear_rgba[4], const RecordFn& record) {
    if (device_ == VK_NULL_HANDLE || swapchain_ == VK_NULL_HANDLE) return false;
    if (swapchain_extent_.width == 0 || swapchain_extent_.height == 0 || swapchain_targets_.empty()) {
        return true;  // Window minimized; skip frame cleanly
    }
    vkWaitForFences(device_, 1, &render_fence_, VK_TRUE, UINT64_MAX);

    uint32_t img_idx = 0;
    VkResult acq = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, image_available_sem_, VK_NULL_HANDLE, &img_idx);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        recreate_swapchain(swapchain_extent_.width, swapchain_extent_.height);
        return true;
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) return false;
    if (img_idx >= swapchain_targets_.size()) return false;

    vkResetFences(device_, 1, &render_fence_);
    vkResetCommandBuffer(cmd_buf_, 0);

    VkCommandBufferBeginInfo cbbi{};
    cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(cmd_buf_, &cbbi);

    std::array<VkClearValue, 2> clears{};
    std::memcpy(clears[0].color.float32, clear_rgba, 4 * sizeof(float));
    clears[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rpbi{};
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = render_pass_;
    rpbi.framebuffer = swapchain_targets_[img_idx].framebuffer;
    rpbi.renderArea.extent = swapchain_extent_;
    rpbi.clearValueCount = static_cast<uint32_t>(clears.size());
    rpbi.pClearValues = clears.data();

    vkCmdBeginRenderPass(cmd_buf_, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    if (record) record(cmd_buf_, swapchain_extent_);
    vkCmdEndRenderPass(cmd_buf_);
    vkEndCommandBuffer(cmd_buf_);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &image_available_sem_;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_buf_;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &render_finished_sem_;

    if (vkQueueSubmit(queue_, 1, &si, render_fence_) != VK_SUCCESS) return false;

    VkPresentInfoKHR pi{};
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &render_finished_sem_;
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &img_idx;

    VkResult pres = vkQueuePresentKHR(queue_, &pi);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
        recreate_swapchain(swapchain_extent_.width, swapchain_extent_.height);
        return true;
    }
    return pres == VK_SUCCESS;
}

void VkContext::clear_xr_fb_cache() {
    if (device_ == VK_NULL_HANDLE) return;
    for (auto& c : xr_fb_cache_) {
        if (c.fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, c.fb, nullptr);
    }
    xr_fb_cache_.clear();
}

bool VkContext::render_xr_eye(VkImageView color_view,
                              VkExtent2D extent,
                              VkFormat format,
                              const float clear_rgba[4],
                              const RecordFn& record) {
    if (device_ == VK_NULL_HANDLE || color_view == VK_NULL_HANDLE || extent.width == 0 || extent.height == 0) {
        return false;
    }
    if (format != color_format_) {
        vkDeviceWaitIdle(device_);
        clear_xr_fb_cache();
        color_format_ = format;
        if (!create_render_pass(color_format_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)) return false;
    }
    if (xr_depth_.view == VK_NULL_HANDLE ||
        xr_depth_.extent.width != extent.width || xr_depth_.extent.height != extent.height) {
        vkDeviceWaitIdle(device_);
        clear_xr_fb_cache();
        if (!create_depth_target(xr_depth_, extent)) return false;
    }

    VkFramebuffer fb = VK_NULL_HANDLE;
    for (const auto& c : xr_fb_cache_) {
        if (c.color_view == color_view && c.extent.width == extent.width && c.extent.height == extent.height) {
            fb = c.fb;
            break;
        }
    }
    if (fb == VK_NULL_HANDLE) {
        std::array<VkImageView, 2> fb_atts = {color_view, xr_depth_.view};
        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = render_pass_;
        fbci.attachmentCount = static_cast<uint32_t>(fb_atts.size());
        fbci.pAttachments = fb_atts.data();
        fbci.width = extent.width;
        fbci.height = extent.height;
        fbci.layers = 1;
        if (vkCreateFramebuffer(device_, &fbci, nullptr, &fb) != VK_SUCCESS) return false;
        xr_fb_cache_.push_back({color_view, extent, fb});
    }

    vkWaitForFences(device_, 1, &render_fence_, VK_TRUE, UINT64_MAX);
    vkResetFences(device_, 1, &render_fence_);
    vkResetCommandBuffer(cmd_buf_, 0);

    VkCommandBufferBeginInfo cbbi{};
    cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(cmd_buf_, &cbbi);

    std::array<VkClearValue, 2> clears{};
    std::memcpy(clears[0].color.float32, clear_rgba, 4 * sizeof(float));
    clears[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rpbi{};
    rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpbi.renderPass = render_pass_;
    rpbi.framebuffer = fb;
    rpbi.renderArea.extent = extent;
    rpbi.clearValueCount = static_cast<uint32_t>(clears.size());
    rpbi.pClearValues = clears.data();

    vkCmdBeginRenderPass(cmd_buf_, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    if (record) record(cmd_buf_, extent);
    vkCmdEndRenderPass(cmd_buf_);
    vkEndCommandBuffer(cmd_buf_);

    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_buf_;

    bool ok = (vkQueueSubmit(queue_, 1, &si, render_fence_) == VK_SUCCESS);
    if (ok) {
        vkWaitForFences(device_, 1, &render_fence_, VK_TRUE, UINT64_MAX);
    }
    return ok;
}

void VkContext::shutdown() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        destroy_desktop_swapchain();
        clear_xr_fb_cache();
        destroy_depth_target(xr_depth_);
        if (image_available_sem_ != VK_NULL_HANDLE) vkDestroySemaphore(device_, image_available_sem_, nullptr);
        if (render_finished_sem_ != VK_NULL_HANDLE) vkDestroySemaphore(device_, render_finished_sem_, nullptr);
        if (render_fence_ != VK_NULL_HANDLE) vkDestroyFence(device_, render_fence_, nullptr);
        if (cmd_pool_ != VK_NULL_HANDLE) vkDestroyCommandPool(device_, cmd_pool_, nullptr);
        if (render_pass_ != VK_NULL_HANDLE) vkDestroyRenderPass(device_, render_pass_, nullptr);
        image_available_sem_ = VK_NULL_HANDLE;
        render_finished_sem_ = VK_NULL_HANDLE;
        render_fence_ = VK_NULL_HANDLE;
        cmd_pool_ = VK_NULL_HANDLE;
        render_pass_ = VK_NULL_HANDLE;
        if (owns_device_) vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        if (surface_ != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(instance_, surface_, nullptr);
            surface_ = VK_NULL_HANDLE;
        }
        if (owns_instance_) vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    physical_device_ = VK_NULL_HANDLE;
    queue_ = VK_NULL_HANDLE;
    owns_instance_ = false;
    owns_device_ = false;
}

}  // namespace im
