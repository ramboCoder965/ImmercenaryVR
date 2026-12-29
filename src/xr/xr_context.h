#pragma once

#ifdef IM_ENABLE_VR

#ifdef __ANDROID__
#include <jni.h>
#define XR_USE_PLATFORM_ANDROID
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <unknwn.h>
#define XR_USE_PLATFORM_WIN32
#else
#define XR_USE_PLATFORM_XLIB
#endif

#define XR_USE_GRAPHICS_API_VULKAN
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/radar_maps.h"
#include "core/settings.h"
#include "game/world_sim.h"
#include "render/vk_context.h"
#include "render/vk_frontend.h"
#include "render/vk_hud.h"
#include "render/vk_world_renderer.h"

#include <cstdint>
#include <vector>

namespace im {

struct XrSwapchainData {
    XrSwapchain handle = XR_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<XrSwapchainImageVulkan2KHR> images;
    std::vector<VkImageView> views;
};

class XrContext {
public:
    XrContext() = default;
    ~XrContext();

    XrContext(const XrContext&) = delete;
    XrContext& operator=(const XrContext&) = delete;

#ifdef __ANDROID__
    bool init_loader(JavaVM* vm, jobject activity);
#endif

    bool init(VkContext& vk_ctx);
    bool poll_events();

    // Sync OpenXR controller actions + 6DoF hand aim ray -> PlayerInput (respecting VR comfort settings).
    void poll_input(PlayerInput& out, const WorldSim* sim = nullptr, const UserSettings* settings = nullptr);

    // Trigger haptic vibration on dominant / off-hand controller (honors settings.haptics_enabled).
    void apply_haptics(const std::vector<HapticPulse>& pulses, const UserSettings* settings = nullptr);
    void trigger_haptic(bool left_hand, bool right_hand, float amplitude, float duration_sec, float freq_hz = 0.0f);

    // Render one stereoscopic 6DoF VR frame of the 3D overworld, floating VR theater, or missing-disc panel.
    bool render_world_frame(VkContext& vk_ctx,
                            VkWorldRenderer* renderer,
                            VkHud* hud,
                            VkFrontend* frontend,
                            const GameShell* shell,
                            const CinepakPlayer* film,
                            const DoasysEngine* doasys,
                            const WorldB3D* world,
                            const FloorAssets* floor,
                            const RadarMaps* radar,
                            const WorldSim* sim,
                            float alpha,
                            float time_sec,
                            const UserSettings* settings = nullptr,
                            const char* missing_disc_path = nullptr,
                            const WorldRenderOptions* render_opts = nullptr,
                            const HudExtraState* hud_extra = nullptr);

    bool is_session_running() const { return session_running_; }
    bool is_focused() const { return session_state_ == XR_SESSION_STATE_FOCUSED; }
    bool should_exit() const { return exit_requested_; }
    const char* system_name() const { return system_props_.systemName; }

    // Phase 5 Steam Frame / Quest 3 advanced OpenXR capability status
    bool has_foveation() const { return ext_foveation_ && foveation_applied_; }
    bool has_eye_gaze() const { return ext_eye_gaze_ && eye_gaze_supported_; }
    bool is_eye_gaze_valid() const { return eye_gaze_valid_; }
    glm::vec3 eye_gaze_origin_m() const { return eye_gaze_origin_m_; }
    glm::vec3 eye_gaze_dir() const { return eye_gaze_dir_; }
    float refresh_rate_hz() const { return refresh_rate_hz_; }
    bool target_120hz() const { return target_120hz_; }
    void set_target_120hz(bool enable);

    void shutdown(VkContext& vk_ctx);

private:
    bool create_instance();
    bool create_vulkan_and_session(VkContext& vk_ctx);
    bool create_swapchains(VkContext& vk_ctx);
    bool create_actions();
    void configure_display_refresh_rate();
    void apply_foveation_to_swapchains();
    void locate_hand_poses(XrTime display_time, const glm::vec3& rig_pos, const glm::quat& rig_rot,
                           VrHandVisual& out_hands);

#ifdef __ANDROID__
    JavaVM* android_vm_ = nullptr;
    jobject android_activity_ = nullptr;
#endif
    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId system_id_ = XR_NULL_SYSTEM_ID;
    XrSystemProperties system_props_{XR_TYPE_SYSTEM_PROPERTIES};
    XrSession session_ = XR_NULL_HANDLE;
    XrSpace app_space_ = XR_NULL_HANDLE;
    XrSessionState session_state_ = XR_SESSION_STATE_UNKNOWN;
    bool session_running_ = false;
    bool exit_requested_ = false;

    // Input action set (Quest 3 Touch, Valve Index / Steam Frame, KHR Simple)
    XrActionSet action_set_ = XR_NULL_HANDLE;
    XrAction move_action_ = XR_NULL_HANDLE;
    XrAction turn_action_ = XR_NULL_HANDLE;
    XrAction sprint_action_ = XR_NULL_HANDLE;
    XrAction fire_action_ = XR_NULL_HANDLE;
    XrAction left_fire_action_ = XR_NULL_HANDLE;
    XrAction cycle_weapon_action_ = XR_NULL_HANDLE;
    XrAction toggle_map_action_ = XR_NULL_HANDLE;
    XrAction pause_action_ = XR_NULL_HANDLE;
    XrAction right_aim_pose_action_ = XR_NULL_HANDLE;
    XrAction left_aim_pose_action_ = XR_NULL_HANDLE;
    XrAction eye_gaze_pose_action_ = XR_NULL_HANDLE;
    XrAction right_haptic_action_ = XR_NULL_HANDLE;
    XrAction left_haptic_action_ = XR_NULL_HANDLE;
    XrSpace right_aim_space_ = XR_NULL_HANDLE;
    XrSpace left_aim_space_ = XR_NULL_HANDLE;
    XrSpace eye_gaze_space_ = XR_NULL_HANDLE;

    // Optional OpenXR extension flags (Quest 3 + Valve Steam Frame)
    bool ext_foveation_ = false;
    bool ext_foveation_vk_ = false;
    bool ext_eye_gaze_ = false;
    bool ext_refresh_rate_ = false;
    bool eye_gaze_supported_ = false;
    bool foveation_applied_ = false;
    bool target_120hz_ = false;
    float refresh_rate_hz_ = 0.0f;

    bool eye_gaze_valid_ = false;
    glm::vec3 eye_gaze_origin_m_{0.0f};
    glm::vec3 eye_gaze_dir_{0.0f, 0.0f, -1.0f};

    bool snap_turn_latched_ = false;
    bool menu_vert_latched_ = false;
    bool prev_fire_ = false;
    bool prev_cycle_ = false;
    bool prev_map_ = false;
    bool prev_pause_ = false;

    XrTime last_display_time_ = 0;
    VrHandVisual last_hands_{};
    glm::vec3 last_hmd_local_pos_{0.0f, 1.55f, 0.0f};
    bool weapon_wheel_open_ = false;
    int weapon_wheel_hover_ = 0;
    float motion_vignette_alpha_ = 0.0f;

    std::vector<XrViewConfigurationView> config_views_;
    std::vector<XrSwapchainData> swapchains_;
    VkFormat swapchain_format_ = VK_FORMAT_R8G8B8A8_SRGB;
};

}  // namespace im

#endif  // IM_ENABLE_VR
