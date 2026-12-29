#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>
#include <vector>

namespace im {

struct VkColorTarget {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
};

struct VkDepthTarget {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent = {0, 0};
};

// Vulkan 1.1 context with color + depth render pass, supporting BOTH:
//  1) OpenXR mode (instance/physicalDevice/device created via XR_KHR_vulkan_enable2), and
//  2) Desktop SDL3 flatscreen mode (standard VkInstance + VkSurfaceKHR + VkSwapchainKHR).
class VkContext {
public:
    VkContext() = default;
    ~VkContext();

    VkContext(const VkContext&) = delete;
    VkContext& operator=(const VkContext&) = delete;

    using RecordFn = std::function<void(VkCommandBuffer, VkExtent2D)>;

    bool init_from_xr(VkInstance instance,
                      VkPhysicalDevice physical_device,
                      VkDevice device,
                      uint32_t queue_family_index,
                      uint32_t queue_index,
                      VkFormat color_format,
                      bool owns_device = true);

    bool init_standalone(const std::vector<const char*>& required_instance_exts,
                         VkSurfaceKHR (*create_surface_cb)(VkInstance, void*),
                         void* user_data,
                         uint32_t width,
                         uint32_t height);

    bool recreate_swapchain(uint32_t width, uint32_t height);
    void set_high_refresh_mode(bool enable);
    bool high_refresh_mode() const { return high_refresh_mode_; }
    void shutdown();

    // Render a desktop swapchain frame with custom 3D draw commands.
    bool render_desktop_frame(const float clear_rgba[4], const RecordFn& record);

    // Render into an OpenXR swapchain eye image with depth buffer + custom 3D draw commands.
    bool render_xr_eye(VkImageView color_view,
                       VkExtent2D extent,
                       VkFormat format,
                       const float clear_rgba[4],
                       const RecordFn& record);

    // Helper: find Vulkan memory type matching filter & properties.
    uint32_t find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags props) const;

    // Helper: create a one-shot command buffer, run callback, submit & wait idle.
    bool submit_oneshot(const std::function<void(VkCommandBuffer)>& fn) const;

    VkInstance instance() const { return instance_; }
    VkPhysicalDevice physical_device() const { return physical_device_; }
    VkDevice device() const { return device_; }
    VkQueue graphics_queue() const { return queue_; }
    uint32_t queue_family_index() const { return queue_family_index_; }
    VkFormat color_format() const { return color_format_; }
    VkFormat depth_format() const { return depth_format_; }
    VkRenderPass render_pass() const { return render_pass_; }
    VkCommandPool command_pool() const { return cmd_pool_; }
    VkExtent2D swapchain_extent() const { return swapchain_extent_; }

private:
    bool create_command_resources();
    VkFormat pick_depth_format() const;
    bool create_render_pass(VkFormat color_fmt, VkImageLayout final_color_layout);
    bool create_depth_target(VkDepthTarget& dst, VkExtent2D extent);
    void destroy_depth_target(VkDepthTarget& dst);
    bool create_desktop_swapchain(uint32_t width, uint32_t height);
    void destroy_desktop_swapchain();
    void clear_xr_fb_cache();

    struct CachedXrFb {
        VkImageView color_view = VK_NULL_HANDLE;
        VkExtent2D extent = {0, 0};
        VkFramebuffer fb = VK_NULL_HANDLE;
    };

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queue_family_index_ = 0;
    bool owns_instance_ = false;
    bool owns_device_ = false;
    bool high_refresh_mode_ = false;

    VkFormat color_format_ = VK_FORMAT_B8G8R8A8_SRGB;
    VkFormat depth_format_ = VK_FORMAT_D32_SFLOAT;
    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_buf_ = VK_NULL_HANDLE;
    VkFence render_fence_ = VK_NULL_HANDLE;

    // Desktop swapchain + depth
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkExtent2D swapchain_extent_ = {0, 0};
    VkDepthTarget desktop_depth_{};
    std::vector<VkColorTarget> swapchain_targets_;
    VkSemaphore image_available_sem_ = VK_NULL_HANDLE;
    VkSemaphore render_finished_sem_ = VK_NULL_HANDLE;

    // XR reusable depth buffer + cached eye framebuffers (zero per-frame vkCreateFramebuffer churn!)
    VkDepthTarget xr_depth_{};
    std::vector<CachedXrFb> xr_fb_cache_;
};

}  // namespace im
