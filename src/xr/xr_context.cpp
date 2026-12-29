#ifdef IM_ENABLE_VR

#include "xr/xr_context.h"
#include "core/log.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace im {

namespace {

bool xr_ok(XrResult r, const char* what) {
    if (XR_SUCCEEDED(r)) return true;
    IM_LOGE("OpenXR call failed (%s): result=%d", what, static_cast<int>(r));
    return false;
}

// Build Vulkan right-handed [0, 1] depth asymmetric projection matrix (with Y flipped for Vulkan NDC).
glm::mat4 xr_fov_to_vulkan_proj(const XrFovf& fov, float near_z, float far_z) {
    float tan_l = std::tan(fov.angleLeft);
    float tan_r = std::tan(fov.angleRight);
    float tan_u = std::tan(fov.angleUp);
    float tan_d = std::tan(fov.angleDown);
    float tan_w = tan_r - tan_l;
    float tan_h = tan_u - tan_d;
    if (std::abs(tan_w) < 1e-5f) tan_w = 1.0f;
    if (std::abs(tan_h) < 1e-5f) tan_h = 1.0f;
    if (far_z <= near_z + 1e-4f) far_z = near_z + 100.0f;

    glm::mat4 m(0.0f);
    m[0][0] = 2.0f / tan_w;
    m[2][0] = (tan_r + tan_l) / tan_w;
    m[1][1] = -2.0f / tan_h;
    m[2][1] = -(tan_u + tan_d) / tan_h;
    m[2][2] = -far_z / (far_z - near_z);
    m[3][2] = -(far_z * near_z) / (far_z - near_z);
    m[2][3] = -1.0f;
    return m;
}

}  // namespace

XrContext::~XrContext() = default;

#ifdef __ANDROID__
bool XrContext::init_loader(JavaVM* vm, jobject activity) {
    android_vm_ = vm;
    android_activity_ = activity;
    PFN_xrInitializeLoaderKHR fn = nullptr;
    XrResult r = xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                       reinterpret_cast<PFN_xrVoidFunction*>(&fn));
    if (!XR_SUCCEEDED(r) || !fn) {
        IM_LOGW("xrInitializeLoaderKHR not exported (result=%d)", static_cast<int>(r));
        return true;
    }
    XrLoaderInitInfoAndroidKHR info{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    info.applicationVM = vm;
    info.applicationContext = activity;
    return xr_ok(fn(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&info)), "xrInitializeLoaderKHR");
}
#endif

bool XrContext::init(VkContext& vk_ctx) {
    if (!create_instance()) return false;
    if (!create_vulkan_and_session(vk_ctx)) return false;
    configure_display_refresh_rate();
    if (!create_swapchains(vk_ctx)) return false;
    apply_foveation_to_swapchains();
    if (!create_actions()) {
        IM_LOGW("OpenXR actions failed to initialize; continuing with HMD tracking only");
    }
    IM_LOGI("OpenXR initialized cleanly on system '%s' (%zu views, foveation=%s, eye_gaze=%s, hz=%.0f)",
            system_props_.systemName, swapchains_.size(),
            has_foveation() ? "ON" : "off",
            has_eye_gaze() ? "ON" : "off",
            refresh_rate_hz_);
    return true;
}

bool XrContext::create_instance() {
    uint32_t ext_count = 0;
    if (!xr_ok(xrEnumerateInstanceExtensionProperties(nullptr, 0, &ext_count, nullptr),
               "xrEnumerateInstanceExtensionProperties(count)")) {
        return false;
    }
    std::vector<XrExtensionProperties> avail(ext_count, {XR_TYPE_EXTENSION_PROPERTIES});
    if (!xr_ok(xrEnumerateInstanceExtensionProperties(nullptr, ext_count, &ext_count, avail.data()),
               "xrEnumerateInstanceExtensionProperties")) {
        return false;
    }

    auto has_ext = [&](const char* name) {
        for (const auto& e : avail) {
            if (std::strcmp(e.extensionName, name) == 0) return true;
        }
        return false;
    };

    std::vector<const char*> enabled_exts;
    if (!has_ext(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME)) {
        IM_LOGE("OpenXR runtime does not support %s", XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
        return false;
    }
    enabled_exts.push_back(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);

    // Optional Quest 3 & Valve Steam Frame extensions
#if defined(XR_FB_foveation) && defined(XR_FB_foveation_configuration) && defined(XR_FB_swapchain_update_state)
    if (has_ext(XR_FB_FOVEATION_EXTENSION_NAME) &&
        has_ext(XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME) &&
        has_ext(XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME)) {
        enabled_exts.push_back(XR_FB_FOVEATION_EXTENSION_NAME);
        enabled_exts.push_back(XR_FB_FOVEATION_CONFIGURATION_EXTENSION_NAME);
        enabled_exts.push_back(XR_FB_SWAPCHAIN_UPDATE_STATE_EXTENSION_NAME);
        ext_foveation_ = true;
#ifdef XR_FB_foveation_vulkan
        if (has_ext(XR_FB_FOVEATION_VULKAN_EXTENSION_NAME)) {
            enabled_exts.push_back(XR_FB_FOVEATION_VULKAN_EXTENSION_NAME);
            ext_foveation_vk_ = true;
        }
#endif
    }
#endif

#ifdef XR_EXT_eye_gaze_interaction
    if (has_ext(XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME)) {
        enabled_exts.push_back(XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME);
        ext_eye_gaze_ = true;
    }
#endif

#ifdef XR_FB_display_refresh_rate
    if (has_ext(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)) {
        enabled_exts.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
        ext_refresh_rate_ = true;
    }
#endif

#ifdef __ANDROID__
    XrInstanceCreateInfoAndroidKHR android_ici{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    bool use_android_ext = has_ext(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
    if (use_android_ext) {
        enabled_exts.push_back(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
        android_ici.applicationVM = android_vm_;
        android_ici.applicationActivity = android_activity_;
    }
#endif

    XrInstanceCreateInfo ici{XR_TYPE_INSTANCE_CREATE_INFO};
#ifdef __ANDROID__
    if (use_android_ext) {
        ici.next = &android_ici;
    }
#endif
    std::strncpy(ici.applicationInfo.applicationName, "ImmercenaryVR", XR_MAX_APPLICATION_NAME_SIZE - 1);
    ici.applicationInfo.applicationVersion = 2;
    std::strncpy(ici.applicationInfo.engineName, "ImmercenaryDecomp", XR_MAX_ENGINE_NAME_SIZE - 1);
    ici.applicationInfo.engineVersion = 2;
    ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ici.enabledExtensionCount = static_cast<uint32_t>(enabled_exts.size());
    ici.enabledExtensionNames = enabled_exts.data();

    if (!xr_ok(xrCreateInstance(&ici, &instance_), "xrCreateInstance")) return false;

    XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!xr_ok(xrGetSystem(instance_, &sgi, &system_id_), "xrGetSystem")) return false;

    system_props_ = {XR_TYPE_SYSTEM_PROPERTIES};
#ifdef XR_EXT_eye_gaze_interaction
    XrSystemEyeGazeInteractionPropertiesEXT gaze_props{XR_TYPE_SYSTEM_EYE_GAZE_INTERACTION_PROPERTIES_EXT};
    if (ext_eye_gaze_) {
        system_props_.next = &gaze_props;
    }
#endif
    xrGetSystemProperties(instance_, system_id_, &system_props_);
#ifdef XR_EXT_eye_gaze_interaction
    if (ext_eye_gaze_) {
        eye_gaze_supported_ = (gaze_props.supportsEyeGazeInteraction == XR_TRUE);
    }
#endif
    return true;
}

void XrContext::set_target_120hz(bool enable) {
    if (target_120hz_ == enable && refresh_rate_hz_ > 0.0f) return;
    target_120hz_ = enable;
    configure_display_refresh_rate();
}

void XrContext::configure_display_refresh_rate() {
#ifdef XR_FB_display_refresh_rate
    if (!ext_refresh_rate_ || session_ == XR_NULL_HANDLE) return;
    PFN_xrEnumerateDisplayRefreshRatesFB pfn_enum = nullptr;
    PFN_xrRequestDisplayRefreshRateFB pfn_req = nullptr;
    xrGetInstanceProcAddr(instance_, "xrEnumerateDisplayRefreshRatesFB",
                          reinterpret_cast<PFN_xrVoidFunction*>(&pfn_enum));
    xrGetInstanceProcAddr(instance_, "xrRequestDisplayRefreshRateFB",
                          reinterpret_cast<PFN_xrVoidFunction*>(&pfn_req));
    if (!pfn_enum || !pfn_req) return;

    uint32_t count = 0;
    if (!XR_SUCCEEDED(pfn_enum(session_, 0, &count, nullptr)) || count == 0) return;
    std::vector<float> rates(count, 0.0f);
    if (!XR_SUCCEEDED(pfn_enum(session_, count, &count, rates.data()))) return;

    const float desired = target_120hz_ ? 120.0f : 90.0f;
    float best = rates[0];
    float best_diff = std::abs(best - desired);
    for (float r : rates) {
        float d = std::abs(r - desired);
        if (d < best_diff) {
            best = r;
            best_diff = d;
        }
    }
    if (XR_SUCCEEDED(pfn_req(session_, best))) {
        refresh_rate_hz_ = best;
        IM_LOGI("OpenXR: display refresh rate set to %.1f Hz (120Hz mode=%s)",
                best, target_120hz_ ? "ON" : "OFF");
    }
#endif
}

void XrContext::apply_foveation_to_swapchains() {
#if defined(XR_FB_foveation) && defined(XR_FB_foveation_configuration) && defined(XR_FB_swapchain_update_state)
    if (!ext_foveation_ || session_ == XR_NULL_HANDLE || swapchains_.empty()) return;
    PFN_xrCreateFoveationProfileFB pfn_create = nullptr;
    PFN_xrDestroyFoveationProfileFB pfn_destroy = nullptr;
    PFN_xrUpdateSwapchainFB pfn_update = nullptr;
    xrGetInstanceProcAddr(instance_, "xrCreateFoveationProfileFB",
                          reinterpret_cast<PFN_xrVoidFunction*>(&pfn_create));
    xrGetInstanceProcAddr(instance_, "xrDestroyFoveationProfileFB",
                          reinterpret_cast<PFN_xrVoidFunction*>(&pfn_destroy));
    xrGetInstanceProcAddr(instance_, "xrUpdateSwapchainFB",
                          reinterpret_cast<PFN_xrVoidFunction*>(&pfn_update));
    if (!pfn_create || !pfn_destroy || !pfn_update) return;

    XrFoveationLevelProfileCreateInfoFB level_ci{XR_TYPE_FOVEATION_LEVEL_PROFILE_CREATE_INFO_FB};
    level_ci.level = XR_FOVEATION_LEVEL_MEDIUM_FB;
    level_ci.verticalOffset = 0.0f;
    level_ci.dynamic = XR_FOVEATION_DYNAMIC_LEVEL_ENABLED_FB;

    XrFoveationProfileCreateInfoFB prof_ci{XR_TYPE_FOVEATION_PROFILE_CREATE_INFO_FB};
    prof_ci.next = &level_ci;

    XrFoveationProfileFB profile = XR_NULL_HANDLE;
    if (!XR_SUCCEEDED(pfn_create(session_, &prof_ci, &profile)) || profile == XR_NULL_HANDLE) {
        IM_LOGW("OpenXR: xrCreateFoveationProfileFB unavailable on this runtime");
        return;
    }

    XrSwapchainStateFoveationFB fov_state{XR_TYPE_SWAPCHAIN_STATE_FOVEATION_FB};
    fov_state.profile = profile;

    bool all_ok = true;
    for (auto& sc : swapchains_) {
        XrResult ur = pfn_update(sc.handle, reinterpret_cast<const XrSwapchainStateBaseHeaderFB*>(&fov_state));
        if (!XR_SUCCEEDED(ur)) all_ok = false;
    }
    pfn_destroy(profile);
    foveation_applied_ = all_ok;
    if (all_ok) {
        IM_LOGI("OpenXR: applied XR_FB_foveation (MEDIUM + DYNAMIC) to %zu eye swapchains", swapchains_.size());
    }
#endif
}

bool XrContext::create_vulkan_and_session(VkContext& vk_ctx) {
    PFN_xrGetVulkanGraphicsRequirements2KHR pfn_reqs = nullptr;
    PFN_xrCreateVulkanInstanceKHR pfn_create_inst = nullptr;
    PFN_xrGetVulkanGraphicsDevice2KHR pfn_get_gpu = nullptr;
    PFN_xrCreateVulkanDeviceKHR pfn_create_dev = nullptr;

    xrGetInstanceProcAddr(instance_, "xrGetVulkanGraphicsRequirements2KHR", reinterpret_cast<PFN_xrVoidFunction*>(&pfn_reqs));
    xrGetInstanceProcAddr(instance_, "xrCreateVulkanInstanceKHR", reinterpret_cast<PFN_xrVoidFunction*>(&pfn_create_inst));
    xrGetInstanceProcAddr(instance_, "xrGetVulkanGraphicsDevice2KHR", reinterpret_cast<PFN_xrVoidFunction*>(&pfn_get_gpu));
    xrGetInstanceProcAddr(instance_, "xrCreateVulkanDeviceKHR", reinterpret_cast<PFN_xrVoidFunction*>(&pfn_create_dev));
    if (!pfn_reqs || !pfn_create_inst || !pfn_get_gpu || !pfn_create_dev) {
        IM_LOGE("Missing XR_KHR_vulkan_enable2 function pointers");
        return false;
    }

    XrGraphicsRequirementsVulkan2KHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    if (!xr_ok(pfn_reqs(instance_, system_id_, &reqs), "xrGetVulkanGraphicsRequirements2KHR")) return false;

    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "ImmercenaryVR";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 2, 0);
    app_info.pEngineName = "ImmercenaryDecomp";
    app_info.engineVersion = VK_MAKE_VERSION(0, 2, 0);
    app_info.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo vk_ici{};
    vk_ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    vk_ici.pApplicationInfo = &app_info;

    XrVulkanInstanceCreateInfoKHR xr_vk_ici{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    xr_vk_ici.systemId = system_id_;
    xr_vk_ici.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    xr_vk_ici.vulkanCreateInfo = &vk_ici;

    VkInstance vk_inst = VK_NULL_HANDLE;
    VkResult vk_res = VK_SUCCESS;
    if (!xr_ok(pfn_create_inst(instance_, &xr_vk_ici, &vk_inst, &vk_res), "xrCreateVulkanInstanceKHR") ||
        vk_res != VK_SUCCESS) {
        IM_LOGE("xrCreateVulkanInstanceKHR vkResult=%d", static_cast<int>(vk_res));
        return false;
    }

    XrVulkanGraphicsDeviceGetInfoKHR gdgi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    gdgi.systemId = system_id_;
    gdgi.vulkanInstance = vk_inst;
    VkPhysicalDevice vk_gpu = VK_NULL_HANDLE;
    if (!xr_ok(pfn_get_gpu(instance_, &gdgi, &vk_gpu), "xrGetVulkanGraphicsDevice2KHR")) return false;

    uint32_t qf_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(vk_gpu, &qf_count, nullptr);
    std::vector<VkQueueFamilyProperties> qfs(qf_count);
    vkGetPhysicalDeviceQueueFamilyProperties(vk_gpu, &qf_count, qfs.data());
    uint32_t gfx_qf = 0;
    bool found_qf = false;
    for (uint32_t i = 0; i < qf_count; ++i) {
        if (qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            gfx_qf = i;
            found_qf = true;
            break;
        }
    }
    if (!found_qf) {
        IM_LOGE("No Vulkan graphics queue family on XR GPU");
        return false;
    }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = gfx_qf;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;

    VkDeviceCreateInfo vk_dci{};
    vk_dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    vk_dci.queueCreateInfoCount = 1;
    vk_dci.pQueueCreateInfos = &qci;

    XrVulkanDeviceCreateInfoKHR xr_vk_dci{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    xr_vk_dci.systemId = system_id_;
    xr_vk_dci.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    xr_vk_dci.vulkanPhysicalDevice = vk_gpu;
    xr_vk_dci.vulkanCreateInfo = &vk_dci;

    VkDevice vk_dev = VK_NULL_HANDLE;
    if (!xr_ok(pfn_create_dev(instance_, &xr_vk_dci, &vk_dev, &vk_res), "xrCreateVulkanDeviceKHR") ||
        vk_res != VK_SUCCESS) {
        IM_LOGE("xrCreateVulkanDeviceKHR vkResult=%d", static_cast<int>(vk_res));
        return false;
    }

    if (!vk_ctx.init_from_xr(vk_inst, vk_gpu, vk_dev, gfx_qf, 0, swapchain_format_, true)) {
        return false;
    }

    XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = vk_inst;
    binding.physicalDevice = vk_gpu;
    binding.device = vk_dev;
    binding.queueFamilyIndex = gfx_qf;
    binding.queueIndex = 0;

    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = system_id_;
    if (!xr_ok(xrCreateSession(instance_, &sci, &session_), "xrCreateSession")) return false;

    XrReferenceSpaceCreateInfo rsci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsci.poseInReferenceSpace.orientation.w = 1.0f;
    if (!xr_ok(xrCreateReferenceSpace(session_, &rsci, &app_space_), "xrCreateReferenceSpace")) return false;

    return true;
}

bool XrContext::create_swapchains(VkContext& vk_ctx) {
    uint32_t view_count = 0;
    if (!xr_ok(xrEnumerateViewConfigurationViews(instance_, system_id_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                 0, &view_count, nullptr),
               "xrEnumerateViewConfigurationViews(count)")) {
        return false;
    }
    config_views_.assign(view_count, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    if (!xr_ok(xrEnumerateViewConfigurationViews(instance_, system_id_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                 view_count, &view_count, config_views_.data()),
               "xrEnumerateViewConfigurationViews")) {
        return false;
    }

    uint32_t fmt_count = 0;
    xrEnumerateSwapchainFormats(session_, 0, &fmt_count, nullptr);
    std::vector<int64_t> fmts(fmt_count);
    xrEnumerateSwapchainFormats(session_, fmt_count, &fmt_count, fmts.data());
    swapchain_format_ = VK_FORMAT_R8G8B8A8_SRGB;
    bool chosen = false;
    const VkFormat preferred[] = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM};
    for (VkFormat p : preferred) {
        for (int64_t f : fmts) {
            if (static_cast<VkFormat>(f) == p) {
                swapchain_format_ = p;
                chosen = true;
                break;
            }
        }
        if (chosen) break;
    }
    if (!chosen && !fmts.empty()) {
        swapchain_format_ = static_cast<VkFormat>(fmts[0]);
    }

    swapchains_.resize(view_count);
    for (uint32_t i = 0; i < view_count; ++i) {
        auto& sc = swapchains_[i];
        sc.width = config_views_[i].recommendedImageRectWidth;
        sc.height = config_views_[i].recommendedImageRectHeight;

        XrSwapchainCreateInfo scci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
#ifdef XR_FB_foveation
        XrSwapchainCreateInfoFoveationFB fov_scci{XR_TYPE_SWAPCHAIN_CREATE_INFO_FOVEATION_FB};
        if (ext_foveation_) {
            fov_scci.flags = XR_SWAPCHAIN_CREATE_FOVEATION_SCALED_BIN_BIT_FB;
            scci.next = &fov_scci;
        }
#endif
        scci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        scci.format = static_cast<int64_t>(swapchain_format_);
        scci.sampleCount = 1;
        scci.width = sc.width;
        scci.height = sc.height;
        scci.faceCount = 1;
        scci.arraySize = 1;
        scci.mipCount = 1;
        if (!xr_ok(xrCreateSwapchain(session_, &scci, &sc.handle), "xrCreateSwapchain")) return false;

        uint32_t img_count = 0;
        xrEnumerateSwapchainImages(sc.handle, 0, &img_count, nullptr);
        sc.images.assign(img_count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        xrEnumerateSwapchainImages(sc.handle, img_count, &img_count,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(sc.images.data()));

        sc.views.resize(img_count, VK_NULL_HANDLE);
        for (uint32_t j = 0; j < img_count; ++j) {
            VkImageViewCreateInfo ivci{};
            ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ivci.image = sc.images[j].image;
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = swapchain_format_;
            ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ivci.subresourceRange.levelCount = 1;
            ivci.subresourceRange.layerCount = 1;
            if (vkCreateImageView(vk_ctx.device(), &ivci, nullptr, &sc.views[j]) != VK_SUCCESS) {
                IM_LOGE("Failed to create OpenXR swapchain VkImageView");
                return false;
            }
        }
        IM_LOGI("Created XR eye %u swapchain: %ux%u (%u images, fmt=%d)",
                i, sc.width, sc.height, img_count, static_cast<int>(swapchain_format_));
    }
    return true;
}

bool XrContext::create_actions() {
    XrActionSetCreateInfo asci{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strncpy(asci.actionSetName, "gameplay", XR_MAX_ACTION_SET_NAME_SIZE - 1);
    std::strncpy(asci.localizedActionSetName, "Gameplay", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    if (!xr_ok(xrCreateActionSet(instance_, &asci, &action_set_), "xrCreateActionSet")) return false;

    auto mk_action = [&](const char* name, const char* loc, XrActionType ty, XrAction& out) {
        XrActionCreateInfo aci{XR_TYPE_ACTION_CREATE_INFO};
        aci.actionType = ty;
        std::strncpy(aci.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
        std::strncpy(aci.localizedActionName, loc, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
        return xr_ok(xrCreateAction(action_set_, &aci, &out), name);
    };

    if (!mk_action("move", "Move", XR_ACTION_TYPE_VECTOR2F_INPUT, move_action_)) return false;
    if (!mk_action("turn", "Turn", XR_ACTION_TYPE_VECTOR2F_INPUT, turn_action_)) return false;
    if (!mk_action("sprint", "Sprint", XR_ACTION_TYPE_FLOAT_INPUT, sprint_action_)) return false;
    if (!mk_action("fire", "Fire", XR_ACTION_TYPE_FLOAT_INPUT, fire_action_)) return false;
    if (!mk_action("left_fire", "Left Fire", XR_ACTION_TYPE_FLOAT_INPUT, left_fire_action_)) return false;
    if (!mk_action("cycle_weapon", "Cycle Weapon", XR_ACTION_TYPE_BOOLEAN_INPUT, cycle_weapon_action_)) return false;
    if (!mk_action("toggle_map", "Toggle Map", XR_ACTION_TYPE_BOOLEAN_INPUT, toggle_map_action_)) return false;
    if (!mk_action("pause", "Pause", XR_ACTION_TYPE_BOOLEAN_INPUT, pause_action_)) return false;
    if (!mk_action("right_aim_pose", "Right Hand Aim", XR_ACTION_TYPE_POSE_INPUT, right_aim_pose_action_)) return false;
    if (!mk_action("left_aim_pose", "Left Hand Aim", XR_ACTION_TYPE_POSE_INPUT, left_aim_pose_action_)) return false;
    mk_action("right_haptic", "Right Haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT, right_haptic_action_);
    mk_action("left_haptic", "Left Haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT, left_haptic_action_);
    if (ext_eye_gaze_ && eye_gaze_supported_) {
        mk_action("eye_gaze_pose", "Eye Gaze", XR_ACTION_TYPE_POSE_INPUT, eye_gaze_pose_action_);
    }

    auto to_path = [&](const char* s) {
        XrPath p = XR_NULL_PATH;
        xrStringToPath(instance_, s, &p);
        return p;
    };

    auto suggest = [&](const char* profile, const std::vector<std::pair<XrAction, const char*>>& pairs) {
        std::vector<XrActionSuggestedBinding> bindings;
        bindings.reserve(pairs.size());
        for (const auto& [act, path_str] : pairs) {
            if (act == XR_NULL_HANDLE) continue;
            XrPath p = to_path(path_str);
            if (p != XR_NULL_PATH) bindings.push_back({act, p});
        }
        if (bindings.empty()) return;
        XrPath prof = to_path(profile);
        if (prof == XR_NULL_PATH) return;
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile = prof;
        sb.suggestedBindings = bindings.data();
        sb.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
        xrSuggestInteractionProfileBindings(instance_, &sb);
    };

    // Meta Quest 3 (Oculus Touch) — full 6DoF hand aiming + combat + haptics + HUD actions
    suggest("/interaction_profiles/oculus/touch_controller", {
        {move_action_,           "/user/hand/left/input/thumbstick"},
        {turn_action_,           "/user/hand/right/input/thumbstick"},
        {sprint_action_,         "/user/hand/left/input/squeeze/value"},
        {fire_action_,           "/user/hand/right/input/trigger/value"},
        {left_fire_action_,      "/user/hand/left/input/trigger/value"},
        {cycle_weapon_action_,   "/user/hand/right/input/a/click"},
        {toggle_map_action_,     "/user/hand/right/input/b/click"},
        {pause_action_,          "/user/hand/left/input/menu/click"},
        {right_aim_pose_action_, "/user/hand/right/input/aim/pose"},
        {left_aim_pose_action_,  "/user/hand/left/input/aim/pose"},
        {right_haptic_action_,   "/user/hand/right/output/haptic"},
        {left_haptic_action_,    "/user/hand/left/output/haptic"},
    });

    // Valve Steam Frame (Roy controllers) — full split-gamepad + 6DoF aim + haptics
    suggest("/interaction_profiles/valve/steam_frame_controller", {
        {move_action_,           "/user/hand/left/input/thumbstick"},
        {turn_action_,           "/user/hand/right/input/thumbstick"},
        {sprint_action_,         "/user/hand/left/input/squeeze/value"},
        {fire_action_,           "/user/hand/right/input/trigger/value"},
        {left_fire_action_,      "/user/hand/left/input/trigger/value"},
        {cycle_weapon_action_,   "/user/hand/right/input/a/click"},
        {toggle_map_action_,     "/user/hand/right/input/b/click"},
        {pause_action_,          "/user/hand/left/input/menu/click"},
        {right_aim_pose_action_, "/user/hand/right/input/aim/pose"},
        {left_aim_pose_action_,  "/user/hand/left/input/aim/pose"},
        {right_haptic_action_,   "/user/hand/right/output/haptic"},
        {left_haptic_action_,    "/user/hand/left/output/haptic"},
    });

    // Valve Index / SteamVR / Steam Frame fallback
    suggest("/interaction_profiles/valve/index_controller", {
        {move_action_,           "/user/hand/left/input/thumbstick"},
        {turn_action_,           "/user/hand/right/input/thumbstick"},
        {sprint_action_,         "/user/hand/left/input/squeeze/value"},
        {fire_action_,           "/user/hand/right/input/trigger/value"},
        {left_fire_action_,      "/user/hand/left/input/trigger/value"},
        {cycle_weapon_action_,   "/user/hand/right/input/a/click"},
        {toggle_map_action_,     "/user/hand/right/input/b/click"},
        {pause_action_,          "/user/hand/left/input/b/click"},
        {right_aim_pose_action_, "/user/hand/right/input/aim/pose"},
        {left_aim_pose_action_,  "/user/hand/left/input/aim/pose"},
        {right_haptic_action_,   "/user/hand/right/output/haptic"},
        {left_haptic_action_,    "/user/hand/left/output/haptic"},
    });

    // Khronos Simple Controller baseline fallback
    suggest("/interaction_profiles/khr/simple_controller", {
        {fire_action_,           "/user/hand/right/input/select/click"},
        {left_fire_action_,      "/user/hand/left/input/select/click"},
        {pause_action_,          "/user/hand/left/input/menu/click"},
        {right_aim_pose_action_, "/user/hand/right/input/aim/pose"},
        {left_aim_pose_action_,  "/user/hand/left/input/aim/pose"},
        {right_haptic_action_,   "/user/hand/right/output/haptic"},
        {left_haptic_action_,    "/user/hand/left/output/haptic"},
    });

    // Eye Gaze Interaction (Steam Frame / eye-tracked headsets)
    if (eye_gaze_pose_action_ != XR_NULL_HANDLE) {
        suggest("/interaction_profiles/ext/eye_gaze_interaction", {
            {eye_gaze_pose_action_, "/user/eyes_ext/input/gaze_ext/pose"},
        });
    }

    // Create 6DoF aim & eye-gaze action spaces
    auto mk_space = [&](XrAction act, XrSpace& out) {
        if (act == XR_NULL_HANDLE) return false;
        XrActionSpaceCreateInfo asci_sp{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        asci_sp.action = act;
        asci_sp.poseInActionSpace.orientation.w = 1.0f;
        return xr_ok(xrCreateActionSpace(session_, &asci_sp, &out), "xrCreateActionSpace");
    };
    mk_space(right_aim_pose_action_, right_aim_space_);
    mk_space(left_aim_pose_action_, left_aim_space_);
    if (eye_gaze_pose_action_ != XR_NULL_HANDLE) {
        mk_space(eye_gaze_pose_action_, eye_gaze_space_);
    }

    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &action_set_;
    return xr_ok(xrAttachSessionActionSets(session_, &attach), "xrAttachSessionActionSets");
}

void XrContext::locate_hand_poses(XrTime display_time, const glm::vec3& rig_pos, const glm::quat& rig_rot,
                                  VrHandVisual& out_hands) {
    out_hands = {};
    if (display_time == 0) return;

    auto locate_one = [&](XrSpace sp, bool& valid, glm::vec3& pos_m, glm::quat& rot) {
        if (sp == XR_NULL_HANDLE) return;
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xrLocateSpace(sp, app_space_, display_time, &loc))) {
            constexpr XrSpaceLocationFlags kNeed =
                XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            if ((loc.locationFlags & kNeed) == kNeed) {
                glm::vec3 lp(loc.pose.position.x, loc.pose.position.y, loc.pose.position.z);
                glm::quat lq(loc.pose.orientation.w, loc.pose.orientation.x,
                             loc.pose.orientation.y, loc.pose.orientation.z);
                pos_m = rig_pos + rig_rot * lp;
                rot = rig_rot * lq;
                valid = true;
            }
        }
    };

    locate_one(right_aim_space_, out_hands.right_valid, out_hands.right_pos_m, out_hands.right_rot);
    locate_one(left_aim_space_, out_hands.left_valid, out_hands.left_pos_m, out_hands.left_rot);

    // Optional Steam Frame eye gaze pose tracking (XR_EXT_eye_gaze_interaction)
    eye_gaze_valid_ = false;
    if (eye_gaze_space_ != XR_NULL_HANDLE) {
        glm::vec3 gp(0.0f);
        glm::quat gq(1.0f, 0.0f, 0.0f, 0.0f);
        bool gvalid = false;
        locate_one(eye_gaze_space_, gvalid, gp, gq);
        if (gvalid) {
            eye_gaze_valid_ = true;
            eye_gaze_origin_m_ = gp;
            eye_gaze_dir_ = gq * glm::vec3(0.0f, 0.0f, -1.0f);
        }
    }
}

void XrContext::trigger_haptic(bool left_hand, bool right_hand, float amplitude, float duration_sec, float freq_hz) {
    if (!session_running_ || session_ == XR_NULL_HANDLE) return;
    XrHapticVibration vib{XR_TYPE_HAPTIC_VIBRATION};
    vib.amplitude = std::clamp(amplitude, 0.0f, 1.0f);
    vib.duration = static_cast<XrDuration>(std::clamp(duration_sec, 0.01f, 0.5f) * 1e9);
    vib.frequency = (freq_hz > 0.0f) ? freq_hz : XR_FREQUENCY_UNSPECIFIED;

    auto send = [&](XrAction act) {
        if (act == XR_NULL_HANDLE) return;
        XrHapticActionInfo hai{XR_TYPE_HAPTIC_ACTION_INFO};
        hai.action = act;
        xrApplyHapticFeedback(session_, &hai, reinterpret_cast<const XrHapticBaseHeader*>(&vib));
    };
    if (left_hand) send(left_haptic_action_);
    if (right_hand) send(right_haptic_action_);
}

void XrContext::apply_haptics(const std::vector<HapticPulse>& pulses, const UserSettings* settings) {
    if (pulses.empty()) return;
    if (settings && !settings->haptics_enabled) return;
    const bool left_handed = (settings && settings->left_handed);
    for (const auto& p : pulses) {
        bool do_left = left_handed ? p.dominant_hand : p.off_hand;
        bool do_right = left_handed ? p.off_hand : p.dominant_hand;
        trigger_haptic(do_left, do_right, p.amplitude, p.duration_sec, p.frequency_hz);
    }
}

void XrContext::poll_input(PlayerInput& out, const WorldSim* sim, const UserSettings* settings) {
    out = {};
    if (!session_running_ || action_set_ == XR_NULL_HANDLE) return;

    const bool left_handed = (settings && settings->left_handed);
    const bool smooth_turn = (settings && settings->smooth_turn);
    const float snap_deg = settings ? static_cast<float>(settings->snap_turn_deg) : 30.0f;
    const float smooth_dps = settings ? settings->smooth_turn_dps : 95.0f;
    const bool use_vignette = (!settings || settings->comfort_vignette);

    XrActiveActionSet aas{action_set_, XR_NULL_PATH};
    XrActionsSyncInfo asi{XR_TYPE_ACTIONS_SYNC_INFO};
    asi.countActiveActionSets = 1;
    asi.activeActionSets = &aas;
    if (!XR_SUCCEEDED(xrSyncActions(session_, &asi))) return;

    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};

    XrActionStateVector2f move_st{XR_TYPE_ACTION_STATE_VECTOR2F};
    gi.action = move_action_;
    if (XR_SUCCEEDED(xrGetActionStateVector2f(session_, &gi, &move_st)) && move_st.isActive) {
        float sx = std::abs(move_st.currentState.x) > 0.15f ? move_st.currentState.x : 0.0f;
        float sy = std::abs(move_st.currentState.y) > 0.15f ? move_st.currentState.y : 0.0f;
        out.move_right = sx;
        out.move_forward = sy;
        // Left stick vertical navigates pause / title / settings menus
        if (!menu_vert_latched_ && std::abs(sy) > 0.65f) {
            if (sy > 0.0f) out.menu_up = true;
            else out.menu_down = true;
            menu_vert_latched_ = true;
        } else if (std::abs(sy) < 0.25f) {
            menu_vert_latched_ = false;
        }
    }

    XrActionStateVector2f turn_st{XR_TYPE_ACTION_STATE_VECTOR2F};
    gi.action = turn_action_;
    float turn_mag = 0.0f;
    if (XR_SUCCEEDED(xrGetActionStateVector2f(session_, &gi, &turn_st)) && turn_st.isActive) {
        float tx = turn_st.currentState.x;
        if (smooth_turn) {
            if (std::abs(tx) > 0.18f) {
                out.turn_yaw = -tx * smooth_dps;
                turn_mag = std::abs(tx);
            }
            snap_turn_latched_ = false;
        } else {
            if (!snap_turn_latched_ && std::abs(tx) > 0.65f) {
                out.snap_yaw_deg = (tx > 0.0f) ? -snap_deg : snap_deg;
                snap_turn_latched_ = true;
                turn_mag = 0.6f;
            } else if (std::abs(tx) < 0.25f) {
                snap_turn_latched_ = false;
            }
        }
    }

    // Smoothly ramp peripheral comfort vignette during VR locomotion / turning
    float move_mag = std::min(1.0f, std::hypot(out.move_forward, out.move_right));
    float target_vig = use_vignette ? std::min(1.0f, std::max(move_mag * 0.75f, turn_mag * 0.85f)) : 0.0f;
    motion_vignette_alpha_ = motion_vignette_alpha_ * 0.84f + target_vig * 0.16f;
    if (motion_vignette_alpha_ < 0.01f) motion_vignette_alpha_ = 0.0f;

    XrActionStateFloat sprint_st{XR_TYPE_ACTION_STATE_FLOAT};
    gi.action = sprint_action_;
    if (XR_SUCCEEDED(xrGetActionStateFloat(session_, &gi, &sprint_st)) && sprint_st.isActive) {
        out.sprint = sprint_st.currentState > 0.5f;
    }
    if (settings) out.authentic_momentum = settings->authentic_momentum;

    XrActionStateFloat fire_st{XR_TYPE_ACTION_STATE_FLOAT};
    gi.action = left_handed ? left_fire_action_ : fire_action_;
    bool fire_now = false;
    if (XR_SUCCEEDED(xrGetActionStateFloat(session_, &gi, &fire_st)) && fire_st.isActive) {
        fire_now = fire_st.currentState > 0.55f;
    }
    out.fire = fire_now;
    out.fire_pressed = (fire_now && !prev_fire_);
    if (sim && sim->is_paused() && out.fire_pressed) {
        out.menu_select = true;
    }
    prev_fire_ = fire_now;

    XrActionStateBoolean cyc_st{XR_TYPE_ACTION_STATE_BOOLEAN};
    gi.action = cycle_weapon_action_;
    bool cyc_now = false;
    if (XR_SUCCEEDED(xrGetActionStateBoolean(session_, &gi, &cyc_st)) && cyc_st.isActive) {
        cyc_now = (cyc_st.currentState == XR_TRUE);
    }
    if (cyc_now && !prev_cycle_) {
        if (sim && sim->is_paused()) out.menu_select = true;
        else out.cycle_weapon_next = true;
    }
    prev_cycle_ = cyc_now;

    XrActionStateBoolean map_st{XR_TYPE_ACTION_STATE_BOOLEAN};
    gi.action = toggle_map_action_;
    bool map_now = false;
    if (XR_SUCCEEDED(xrGetActionStateBoolean(session_, &gi, &map_st)) && map_st.isActive) {
        map_now = (map_st.currentState == XR_TRUE);
    }
    out.toggle_map = (map_now && !prev_map_);
    prev_map_ = map_now;

    XrActionStateBoolean pause_st{XR_TYPE_ACTION_STATE_BOOLEAN};
    gi.action = pause_action_;
    bool pause_now = false;
    if (XR_SUCCEEDED(xrGetActionStateBoolean(session_, &gi, &pause_st)) && pause_st.isActive) {
        pause_now = (pause_st.currentState == XR_TRUE);
    }
    out.toggle_pause = (pause_now && !prev_pause_);
    prev_pause_ = pause_now;

    // Physical VR Radial Weapon Wheel: hold off-hand trigger to open, push turn stick to pick, release to equip!
    XrActionStateFloat off_trig{XR_TYPE_ACTION_STATE_FLOAT};
    gi.action = left_handed ? fire_action_ : left_fire_action_;
    bool wheel_held = false;
    if (sim && !sim->is_paused() && XR_SUCCEEDED(xrGetActionStateFloat(session_, &gi, &off_trig)) && off_trig.isActive) {
        wheel_held = off_trig.currentState > 0.55f;
    }
    if (wheel_held) {
        weapon_wheel_open_ = true;
        XrActionStateVector2f stick_st{XR_TYPE_ACTION_STATE_VECTOR2F};
        gi.action = turn_action_;
        if (XR_SUCCEEDED(xrGetActionStateVector2f(session_, &gi, &stick_st)) && stick_st.isActive) {
            float sx = stick_st.currentState.x, sy = stick_st.currentState.y;
            if (sx * sx + sy * sy > 0.16f) {
                float ang = std::atan2(sy, sx);
                if (ang < 0.0f) ang += 6.28318530718f;
                weapon_wheel_hover_ = static_cast<int>(std::round(ang / (6.28318530718f / 8.0f))) & 7;
            }
        }
    } else if (weapon_wheel_open_) {
        weapon_wheel_open_ = false;
        if (sim) {
            static constexpr int kWheelWeapons[8] = {
                WPN_STANDARD, WPN_BOOMERANG, WPN_HEX, WPN_NUKE,
                WPN_STUNYA, WPN_PUSHYA, WPN_ICE, WPN_SWITCHYA
            };
            int wid = kWheelWeapons[weapon_wheel_hover_ & 7];
            if (wid == WPN_STANDARD || sim->infinite_ammo() || sim->save().have_ammo(wid) > 0) {
                out.equip_weapon_id = wid;
            }
        }
    }

    // Physical 6DoF Roomscale Lean & Ducking Dodge offsets
    if (sim) {
        float yaw_rad = glm::radians(sim->yaw_deg() - 90.0f);
        glm::quat rig_rot = glm::angleAxis(yaw_rad, glm::vec3(0.0f, 1.0f, 0.0f));
        glm::vec3 lean_vk = rig_rot * glm::vec3(last_hmd_local_pos_.x, 0.0f, last_hmd_local_pos_.z);
        glm::vec3 lean_w = VkWorldRenderer::vk_to_world(lean_vk);
        out.hmd_lean_wx = lean_w.x;
        out.hmd_lean_wy = lean_w.y;
        out.hmd_ducking = (last_hmd_local_pos_.y > 0.25f && last_hmd_local_pos_.y < 1.15f);
    }

    // Feed 6DoF dominant-hand aim ray (or eye-gaze fallback on Steam Frame if controller aim unavailable) into FireShot!
    const bool dom_valid = left_handed ? last_hands_.left_valid : last_hands_.right_valid;
    const glm::vec3 dom_pos = left_handed ? last_hands_.left_pos_m : last_hands_.right_pos_m;
    const glm::quat dom_rot = left_handed ? last_hands_.left_rot : last_hands_.right_rot;

    if (dom_valid) {
        glm::vec3 fwd_vk = dom_rot * glm::vec3(0.0f, 0.0f, -1.0f);
        glm::vec3 muzzle_vk = dom_pos + fwd_vk * 0.14f;
        glm::vec3 orig_w = VkWorldRenderer::vk_to_world(muzzle_vk);
        glm::vec3 dir_w = VkWorldRenderer::vk_dir_to_world(fwd_vk);
        out.use_aim_ray = true;
        out.aim_origin_wx = orig_w.x;
        out.aim_origin_wy = orig_w.y;
        out.aim_origin_wz = orig_w.z;
        out.aim_dir_wx = dir_w.x;
        out.aim_dir_wy = dir_w.y;
        out.aim_dir_wz = dir_w.z;
    } else if (eye_gaze_valid_) {
        glm::vec3 orig_w = VkWorldRenderer::vk_to_world(eye_gaze_origin_m_);
        glm::vec3 dir_w = VkWorldRenderer::vk_dir_to_world(eye_gaze_dir_);
        out.use_aim_ray = true;
        out.aim_origin_wx = orig_w.x;
        out.aim_origin_wy = orig_w.y;
        out.aim_origin_wz = orig_w.z;
        out.aim_dir_wx = dir_w.x;
        out.aim_dir_wy = dir_w.y;
        out.aim_dir_wz = dir_w.z;
    }
}

bool XrContext::poll_events() {
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(instance_, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto* st = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
            session_state_ = st->state;
            IM_LOGI("OpenXR session state -> %d", static_cast<int>(session_state_));
            if (session_state_ == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo sbi{XR_TYPE_SESSION_BEGIN_INFO};
                sbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (xr_ok(xrBeginSession(session_, &sbi), "xrBeginSession")) {
                    session_running_ = true;
                }
            } else if (session_state_ == XR_SESSION_STATE_STOPPING) {
                session_running_ = false;
                xrEndSession(session_);
            } else if (session_state_ == XR_SESSION_STATE_EXITING ||
                       session_state_ == XR_SESSION_STATE_LOSS_PENDING) {
                exit_requested_ = true;
            }
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
    return !exit_requested_;
}

bool XrContext::render_world_frame(VkContext& vk_ctx,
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
                                   const UserSettings* settings,
                                   const char* missing_disc_path,
                                   const WorldRenderOptions* render_opts,
                                   const HudExtraState* hud_extra) {
    if (!session_running_) return true;

    XrFrameWaitInfo fwi{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    if (!xr_ok(xrWaitFrame(session_, &fwi, &fs), "xrWaitFrame")) return false;
    last_display_time_ = fs.predictedDisplayTime;

    XrFrameBeginInfo fbi{XR_TYPE_FRAME_BEGIN_INFO};
    if (!xr_ok(xrBeginFrame(session_, &fbi), "xrBeginFrame")) return false;

    std::vector<XrCompositionLayerBaseHeader*> layers;
    XrCompositionLayerProjection proj_layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    std::vector<XrCompositionLayerProjectionView> proj_views;

    if (fs.shouldRender) {
        XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
        vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        vli.displayTime = fs.predictedDisplayTime;
        vli.space = app_space_;

        XrViewState vs{XR_TYPE_VIEW_STATE};
        uint32_t view_count = static_cast<uint32_t>(swapchains_.size());
        std::vector<XrView> views(view_count, {XR_TYPE_VIEW});
        if (XR_SUCCEEDED(xrLocateViews(session_, &vli, &vs, view_count, &view_count, views.data()))) {
            proj_views.resize(view_count);

            const bool left_handed = (settings && settings->left_handed);
            const float seated_off_m = settings ? settings->seated_height_offset_m : 0.0f;
            const bool missing_disc = (missing_disc_path && frontend && !world);
            const bool in_theater = (missing_disc ||
                                     (shell && !is_3d_gameplay_mode(shell->mode()) && frontend && sim && hud && film && doasys));
            const bool have_world = (!in_theater && renderer && world && floor && sim);
            glm::vec3 rig_pos(0.0f);
            glm::quat rig_rot(1.0f, 0.0f, 0.0f, 0.0f);
            if (missing_disc) {
                frontend->update_missing_disc(vk_ctx, missing_disc_path);
            } else if (in_theater) {
                frontend->update_and_upload(vk_ctx, *shell, sim->save(), hud->fonts(), *film, *doasys);
            } else if (have_world) {
                rig_pos = VkWorldRenderer::world_to_vk(sim->interp_x(alpha), sim->interp_y(alpha),
                                                       sim->interp_eye_z(alpha));
                rig_pos.y += seated_off_m;
                float yaw_rad = glm::radians(sim->yaw_deg() - 90.0f);
                rig_rot = glm::angleAxis(yaw_rad, glm::vec3(0.0f, 1.0f, 0.0f));

                locate_hand_poses(fs.predictedDisplayTime, rig_pos, rig_rot, last_hands_);
                last_hands_.left_handed = left_handed;

                glm::quat hmd_q(views[0].pose.orientation.w, views[0].pose.orientation.x,
                                views[0].pose.orientation.y, views[0].pose.orientation.z);
                glm::quat world_q = rig_rot * hmd_q;
                glm::vec3 cam_right = world_q * glm::vec3(1.0f, 0.0f, 0.0f);
                glm::vec3 cam_fwd = world_q * glm::vec3(0.0f, 0.0f, -1.0f);
                glm::vec3 cam_up = world_q * glm::vec3(0.0f, 1.0f, 0.0f);
                glm::vec3 hmd_p(views[0].pose.position.x, views[0].pose.position.y, views[0].pose.position.z);
                last_hmd_local_pos_ = hmd_p;
                glm::vec3 eye_world = rig_pos + rig_rot * hmd_p;

                // Feed live 6DoF HMD head orientation into 3D Binaural AudioEngine!
                if (sim->audio()) {
                    glm::vec3 lw = VkWorldRenderer::vk_to_world(eye_world);
                    glm::vec3 fw = VkWorldRenderer::vk_dir_to_world(cam_fwd);
                    glm::vec3 rw = VkWorldRenderer::vk_dir_to_world(cam_right);
                    glm::vec3 uw = VkWorldRenderer::vk_dir_to_world(cam_up);
                    sim->audio()->set_listener_pose(lw.x, lw.y, lw.z, fw.x, fw.y, fw.z,
                                                    rw.x, rw.y, rw.z, uw.x, uw.y, uw.z);
                }

                WorldRenderOptions opts{};
                if (render_opts) {
                    opts = *render_opts;
                } else if (settings) {
                    opts.visual_style = settings->visual_style;
                    opts.dynamic_lighting = settings->dynamic_lighting;
                    opts.wrist_flashlight = settings->wrist_flashlight;
                    opts.ambient_particles = settings->ambient_particles;
                    opts.crisp_textures = settings->crisp_textures;
                    opts.sky_time_mode = settings->sky_time_mode;
                    opts.damage_popups = settings->damage_popups;
                }
                opts.cam_forward_m = cam_fwd;
                opts.weapon_wheel_open = weapon_wheel_open_;
                opts.weapon_wheel_hover = weapon_wheel_hover_;

                renderer->prepare_frame(*world, *floor, *sim, alpha, eye_world, cam_right, &last_hands_, &opts);
                if (hud && radar) {
                    hud->update_and_upload(vk_ctx, *sim, *radar, alpha, true, hud_extra);
                }
            }

            float pulse = 0.5f + 0.5f * std::sin(time_sec * 2.0f);
            const float clear_world[4] = {0.02f, 0.03f, 0.07f, 1.0f};
            const float clear_missing[4] = {0.04f + 0.02f * pulse, 0.07f + 0.03f * pulse, 0.14f, 1.0f};

            for (uint32_t i = 0; i < view_count; ++i) {
                auto& sc = swapchains_[i];
                uint32_t img_idx = 0;
                XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                if (!xr_ok(xrAcquireSwapchainImage(sc.handle, &ai, &img_idx), "xrAcquireSwapchainImage")) continue;

                XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wi.timeout = XR_INFINITE_DURATION;
                xrWaitSwapchainImage(sc.handle, &wi);

                if (in_theater) {
                    glm::quat eye_q(views[i].pose.orientation.w, views[i].pose.orientation.x,
                                    views[i].pose.orientation.y, views[i].pose.orientation.z);
                    glm::vec3 eye_p(views[i].pose.position.x, views[i].pose.position.y, views[i].pose.position.z);
                    glm::mat4 view_mat = glm::inverse(glm::translate(glm::mat4(1.0f), eye_p) * glm::mat4_cast(eye_q));
                    glm::mat4 proj_mat = xr_fov_to_vulkan_proj(views[i].fov, 0.08f, 100.0f);
                    glm::mat4 vp = proj_mat * view_mat;
                    vk_ctx.render_xr_eye(sc.views[img_idx], {sc.width, sc.height}, swapchain_format_, clear_world,
                                         [&](VkCommandBuffer cb, VkExtent2D ext) {
                                             frontend->record_draw_vr_theater(cb, ext, vp);
                                         });
                } else if (have_world) {
                    glm::quat eye_q(views[i].pose.orientation.w, views[i].pose.orientation.x,
                                    views[i].pose.orientation.y, views[i].pose.orientation.z);
                    glm::vec3 eye_local_p(views[i].pose.position.x, views[i].pose.position.y, views[i].pose.position.z);
                    glm::quat world_q = rig_rot * eye_q;
                    glm::vec3 eye_world_p = rig_pos + rig_rot * eye_local_p;

                    glm::mat4 eye_to_world = glm::translate(glm::mat4(1.0f), eye_world_p) * glm::mat4_cast(world_q);
                    glm::mat4 view_mat = glm::inverse(eye_to_world);
                    glm::mat4 proj_mat = xr_fov_to_vulkan_proj(views[i].fov, 0.08f, 200.0f);
                    glm::mat4 vp = proj_mat * view_mat;

                    vk_ctx.render_xr_eye(sc.views[img_idx], {sc.width, sc.height}, swapchain_format_, clear_world,
                                         [&](VkCommandBuffer cb, VkExtent2D ext) {
                                             renderer->record_draw(cb, ext, vp, eye_world_p, *sim);
                                             if (hud) {
                                                 const bool wrist_valid = left_handed ? last_hands_.right_valid : last_hands_.left_valid;
                                                 const glm::vec3 wrist_pos = left_handed ? last_hands_.right_pos_m : last_hands_.left_pos_m;
                                                 const glm::quat wrist_rot = left_handed ? last_hands_.right_rot : last_hands_.left_rot;
                                                 if (wrist_valid) {
                                                     hud->record_draw_vr_wrist(cb, ext, vp, wrist_pos, wrist_rot, left_handed);
                                                 }
                                                 hud->record_draw_vr_visor(cb, ext, vp, eye_world_p, world_q, *sim);
                                                 hud->record_draw_eye_effects(cb, ext, *sim, motion_vignette_alpha_, time_sec);
                                             }
                                         });
                } else {
                    vk_ctx.render_xr_eye(sc.views[img_idx], {sc.width, sc.height}, swapchain_format_, clear_missing, {});
                }

                XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(sc.handle, &ri);

                proj_views[i] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
                proj_views[i].pose = views[i].pose;
                proj_views[i].fov = views[i].fov;
                proj_views[i].subImage.swapchain = sc.handle;
                proj_views[i].subImage.imageRect.offset = {0, 0};
                proj_views[i].subImage.imageRect.extent = {static_cast<int32_t>(sc.width),
                                                           static_cast<int32_t>(sc.height)};
            }
            proj_layer.space = app_space_;
            proj_layer.viewCount = static_cast<uint32_t>(proj_views.size());
            proj_layer.views = proj_views.data();
            layers.push_back(reinterpret_cast<XrCompositionLayerBaseHeader*>(&proj_layer));
        }
    }

    XrFrameEndInfo fei{XR_TYPE_FRAME_END_INFO};
    fei.displayTime = fs.predictedDisplayTime;
    fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    fei.layerCount = static_cast<uint32_t>(layers.size());
    fei.layers = layers.data();
    return xr_ok(xrEndFrame(session_, &fei), "xrEndFrame");
}

void XrContext::shutdown(VkContext& vk_ctx) {
    if (vk_ctx.device() != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(vk_ctx.device());
    }
    for (auto& sc : swapchains_) {
        for (VkImageView v : sc.views) {
            if (v != VK_NULL_HANDLE && vk_ctx.device() != VK_NULL_HANDLE) {
                vkDestroyImageView(vk_ctx.device(), v, nullptr);
            }
        }
        sc.views.clear();
        if (sc.handle != XR_NULL_HANDLE) {
            xrDestroySwapchain(sc.handle);
            sc.handle = XR_NULL_HANDLE;
        }
    }
    swapchains_.clear();

    if (right_aim_space_ != XR_NULL_HANDLE) {
        xrDestroySpace(right_aim_space_);
        right_aim_space_ = XR_NULL_HANDLE;
    }
    if (left_aim_space_ != XR_NULL_HANDLE) {
        xrDestroySpace(left_aim_space_);
        left_aim_space_ = XR_NULL_HANDLE;
    }
    if (eye_gaze_space_ != XR_NULL_HANDLE) {
        xrDestroySpace(eye_gaze_space_);
        eye_gaze_space_ = XR_NULL_HANDLE;
    }
    if (action_set_ != XR_NULL_HANDLE) {
        xrDestroyActionSet(action_set_);
        action_set_ = XR_NULL_HANDLE;
    }
    if (app_space_ != XR_NULL_HANDLE) {
        xrDestroySpace(app_space_);
        app_space_ = XR_NULL_HANDLE;
    }
    if (session_ != XR_NULL_HANDLE) {
        xrDestroySession(session_);
        session_ = XR_NULL_HANDLE;
    }
    vk_ctx.shutdown();
    if (instance_ != XR_NULL_HANDLE) {
        xrDestroyInstance(instance_);
        instance_ = XR_NULL_HANDLE;
    }
    session_running_ = false;
    exit_requested_ = false;
}

}  // namespace im

#endif  // IM_ENABLE_VR
