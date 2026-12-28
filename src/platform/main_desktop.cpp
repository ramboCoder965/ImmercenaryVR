#include "assets/opera_vfs.h"
#include "core/log.h"
#include "game/overworld_app.h"
#include "render/vk_context.h"

#ifdef IM_ENABLE_VR
#include "xr/xr_context.h"
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

VkSurfaceKHR create_sdl_surface(VkInstance inst, void* user_data) {
    auto* win = static_cast<SDL_Window*>(user_data);
    VkSurfaceKHR surf = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(win, inst, nullptr, &surf)) {
        IM_LOGE("SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
        return VK_NULL_HANDLE;
    }
    return surf;
}

std::vector<fs::path> default_disc_candidates(const std::string& explicit_path) {
    std::vector<fs::path> list;
    if (!explicit_path.empty()) list.emplace_back(explicit_path);
    list.emplace_back("build/disc-eu-img/Immercenary (Europe).bin");
    list.emplace_back("build/disc-eu-img");
    list.emplace_back("extracted");
    list.emplace_back("build/disc-eu");
    list.emplace_back(".");
    return list;
}

}  // namespace

int main(int argc, char** argv) {
    std::string disc_arg;
    bool vr_mode = false;
    bool check_only = false;
    bool smoke_load = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--disc") == 0 && i + 1 < argc) {
            disc_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--vr") == 0) {
            vr_mode = true;
        } else if (std::strcmp(argv[i], "--flat") == 0) {
            vr_mode = false;
        } else if (std::strcmp(argv[i], "--check-disc") == 0) {
            check_only = true;
        } else if (std::strcmp(argv[i], "--smoke-load") == 0) {
            smoke_load = true;
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            IM_LOGI("Usage: immercenary [--disc PATH] [--flat | --vr] [--check-disc] [--smoke-load]");
            return 0;
        }
    }

    im::OperaVfs vfs;
    bool disc_ok = vfs.open_first_valid(default_disc_candidates(disc_arg));
    if (!disc_ok) {
        IM_LOGE("Disc not found: %s", vfs.last_error().c_str());
        return 1;
    }
    if (check_only) return 0;

    im::OverworldApp app;
    if (!app.load_assets(vfs)) {
        IM_LOGE("Failed to load overworld assets from disc.");
        return 1;
    }

    if (smoke_load) {
        im::PlayerInput in{};
        in.move_forward = 1.0f;
        for (int t = 0; t < 600; ++t) {
            app.sim().step_tick(in, app.floor(), app.radar());
        }
        IM_LOGI("Smoke test OK: 600 ticks -> player=(%.1f, %.1f, eye=%.1f), lakePhase=%d, movers=%zu",
                app.sim().interp_x(1.0f), app.sim().interp_y(1.0f), app.sim().interp_eye_z(1.0f),
                app.sim().lake_phase(), app.sim().movers().size());
        return 0;
    }

    using Clock = std::chrono::steady_clock;
    auto t0 = Clock::now();
    auto prev = t0;

#ifdef IM_ENABLE_VR
    if (vr_mode) {
        im::VkContext vk;
        im::XrContext xr;
        if (!xr.init(vk)) {
            IM_LOGE("Failed to initialize OpenXR VR session.");
            return 2;
        }
        if (!app.init_gpu(vk)) {
            IM_LOGE("Failed to initialize Vulkan world renderer for VR.");
            xr.shutdown(vk);
            return 2;
        }
        while (xr.poll_events()) {
            auto now = Clock::now();
            float dt = std::chrono::duration<float>(now - prev).count();
            prev = now;
            float elapsed = std::chrono::duration<float>(now - t0).count();

            im::PlayerInput in{};
            xr.poll_input(in);
            float alpha = xr.is_focused() ? app.update(dt, in) : 0.0f;
            if (!xr.render_world_frame(vk, &app.renderer(), &app.world(), &app.floor(),
                                       &app.sim(), alpha, elapsed)) {
                break;
            }
        }
        app.shutdown_gpu(vk);
        xr.shutdown(vk);
        return 0;
    }
#else
    if (vr_mode) {
        IM_LOGE("Built without OpenXR VR support (-DIM_ENABLE_VR=OFF).");
        return 2;
    }
#endif

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        IM_LOGE("SDL_Init failed: %s", SDL_GetError());
        return 2;
    }

    SDL_Window* window = SDL_CreateWindow("Immercenary (Native Decomp - Phase 1 Overworld)",
                                          1280, 720, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        IM_LOGE("SDL_CreateWindow failed: %s", SDL_GetError());
        SDL_Quit();
        return 2;
    }

    uint32_t ext_count = 0;
    const char* const* sdl_exts = SDL_Vulkan_GetInstanceExtensions(&ext_count);
    std::vector<const char*> exts(sdl_exts, sdl_exts + ext_count);

    im::VkContext vk;
    if (!vk.init_standalone(exts, create_sdl_surface, window, 1280, 720)) {
        IM_LOGE("Failed to initialize desktop Vulkan context");
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 2;
    }
    if (!app.init_gpu(vk)) {
        IM_LOGE("Failed to initialize Vulkan world renderer");
        vk.shutdown();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 2;
    }

    IM_LOGI("Controls: WASD move, Mouse/Arrows look (click window to capture mouse), Shift sprint, M toggle 3DO momentum, Esc quit");

    bool running = true;
    bool mouse_captured = false;
    bool authentic_momentum = false;
    float pitch_deg = 0.0f;
    SDL_Gamepad* pad = nullptr;

    while (running) {
        auto now = Clock::now();
        float dt = std::chrono::duration<float>(now - prev).count();
        prev = now;

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (e.type == SDL_EVENT_KEY_DOWN) {
                if (e.key.scancode == SDL_SCANCODE_ESCAPE) {
                    if (mouse_captured) {
                        mouse_captured = false;
                        SDL_SetWindowRelativeMouseMode(window, false);
                    } else {
                        running = false;
                    }
                } else if (e.key.scancode == SDL_SCANCODE_M) {
                    authentic_momentum = !authentic_momentum;
                    IM_LOGI("Movement mode: %s", authentic_momentum ? "Authentic 3DO Momentum" : "Direct Locomotion");
                }
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !mouse_captured) {
                mouse_captured = true;
                SDL_SetWindowRelativeMouseMode(window, true);
            } else if (e.type == SDL_EVENT_MOUSE_MOTION && mouse_captured) {
                app.sim().set_yaw_deg(app.sim().yaw_deg() - e.motion.xrel * 0.18f);
                pitch_deg = std::clamp(pitch_deg - e.motion.yrel * 0.18f, -75.0f, 75.0f);
            } else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                vk.recreate_swapchain(static_cast<uint32_t>(e.window.data1),
                                      static_cast<uint32_t>(e.window.data2));
            } else if (e.type == SDL_EVENT_GAMEPAD_ADDED && !pad) {
                pad = SDL_OpenGamepad(e.gdevice.which);
            } else if (e.type == SDL_EVENT_GAMEPAD_REMOVED && pad && SDL_GetGamepadID(pad) == e.gdevice.which) {
                SDL_CloseGamepad(pad);
                pad = nullptr;
            }
        }

        const bool* k = SDL_GetKeyboardState(nullptr);
        im::PlayerInput in{};
        in.authentic_momentum = authentic_momentum;
        if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP])    in.move_forward += 1.0f;
        if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN])  in.move_forward -= 1.0f;
        if (k[SDL_SCANCODE_D])                          in.move_right += 1.0f;
        if (k[SDL_SCANCODE_A])                          in.move_right -= 1.0f;
        if (k[SDL_SCANCODE_LEFT])                       in.turn_yaw += 120.0f;
        if (k[SDL_SCANCODE_RIGHT])                      in.turn_yaw -= 120.0f;
        in.sprint = k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT];

        if (pad) {
            float lx = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)) / 32767.0f;
            float ly = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)) / 32767.0f;
            float rx = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX)) / 32767.0f;
            if (std::abs(lx) > 0.15f) in.move_right += lx;
            if (std::abs(ly) > 0.15f) in.move_forward -= ly;
            if (std::abs(rx) > 0.15f) in.turn_yaw -= rx * 140.0f;
        }

        float alpha = app.update(dt, in);

        // Compute desktop 3D camera in Vulkan meters (x=East, y=Up, z=South)
        glm::vec3 eye_m = im::VkWorldRenderer::world_to_vk(app.sim().interp_x(alpha),
                                                           app.sim().interp_y(alpha),
                                                           app.sim().interp_eye_z(alpha));
        float yr = glm::radians(app.sim().yaw_deg());
        float pr = glm::radians(pitch_deg);
        glm::vec3 fwd(std::cos(yr) * std::cos(pr),
                      std::sin(pr),
                      -std::sin(yr) * std::cos(pr));
        glm::vec3 right_horiz(std::sin(yr), 0.0f, std::cos(yr));

        app.renderer().prepare_frame(app.world(), app.floor(), app.sim(), alpha, eye_m, right_horiz);

        VkExtent2D ext = vk.swapchain_extent();
        float aspect = (ext.height > 0) ? static_cast<float>(ext.width) / static_cast<float>(ext.height) : 16.0f / 9.0f;
        glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(70.0f), aspect, 0.1f, 200.0f);
        proj[1][1] *= -1.0f;  // Vulkan clip Y down
        glm::mat4 view = glm::lookAt(eye_m, eye_m + fwd, glm::vec3(0.0f, 1.0f, 0.0f));
        glm::mat4 vp = proj * view;

        const float clear_sky[4] = {0.02f, 0.03f, 0.07f, 1.0f};
        if (!vk.render_desktop_frame(clear_sky, [&](VkCommandBuffer cb, VkExtent2D e2) {
                app.renderer().record_draw(cb, e2, vp, eye_m, app.sim());
            })) {
            running = false;
        }
    }

    if (pad) SDL_CloseGamepad(pad);
    app.shutdown_gpu(vk);
    vk.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
