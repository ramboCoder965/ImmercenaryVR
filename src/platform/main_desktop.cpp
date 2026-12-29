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
    bool start_direct = false;
    bool mode_120hz = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--disc") == 0 && i + 1 < argc) {
            disc_arg = argv[++i];
        } else if (std::strcmp(argv[i], "--vr") == 0) {
            vr_mode = true;
        } else if (std::strcmp(argv[i], "--flat") == 0) {
            vr_mode = false;
        } else if (std::strcmp(argv[i], "--direct") == 0) {
            start_direct = true;
        } else if (std::strcmp(argv[i], "--120hz") == 0) {
            mode_120hz = true;
        } else if (std::strcmp(argv[i], "--check-disc") == 0) {
            check_only = true;
        } else if (std::strcmp(argv[i], "--smoke-load") == 0) {
            smoke_load = true;
        } else if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
            IM_LOGI("Usage: immercenary [--disc PATH] [--flat | --vr] [--direct] [--120hz] [--check-disc] [--smoke-load]");
            return 0;
        }
    }

    im::OperaVfs vfs;
    im::OverworldApp app;
    bool disc_ok = vfs.open_first_valid(default_disc_candidates(disc_arg));
    if (check_only) return disc_ok ? 0 : 1;
    if (smoke_load) {
        if (!disc_ok) {
            IM_LOGE("Disc not found: %s", vfs.last_error().c_str());
            return 1;
        }
        if (!app.load_assets(vfs, true)) {
            IM_LOGE("Failed to load overworld assets from disc.");
            return 1;
        }
        if (mode_120hz) app.shell().set_high_refresh_120hz(true);
        im::PlayerInput in{};
        in.move_forward = 1.0f;
        in.fire = true;
        in.fire_pressed = true;
        for (int t = 0; t < 600; ++t) {
            app.sim().step_tick(in, app.floor(), app.radar());
            in.fire_pressed = false;
        }
        IM_LOGI("Smoke test OK: 600 ticks -> player=(%.1f, %.1f, eye=%.1f), rank=%u, DOA=(%.1f/%.1f/%.1f), fonts=%d, sfx=%d, lts=%d",
                app.sim().interp_x(1.0f), app.sim().interp_y(1.0f), app.sim().interp_eye_z(1.0f),
                static_cast<unsigned>(app.sim().save().rank()),
                app.sim().save().d_float(), app.sim().save().o_float(), app.sim().save().a_float(),
                app.hud().fonts().loaded_count(), app.audio().loaded_sfx_count(), app.doasys().rule_count());
        return 0;
    }

    if (disc_ok) {
        disc_ok = app.load_assets(vfs, start_direct);
        if (disc_ok && mode_120hz) app.shell().set_high_refresh_120hz(true);
    } else {
        IM_LOGW("Disc not found (%s). Launching Missing-Disc setup screen (place retail disc or pass --disc PATH).",
                vfs.last_error().c_str());
    }
    const std::string desktop_disc_hint =
        !disc_arg.empty() ? disc_arg : "immercenary --disc /path/to/Immercenary.bin (or ./extracted)";

    using Clock = std::chrono::steady_clock;
    auto t0 = Clock::now();
    auto prev = t0;

#ifdef IM_ENABLE_VR
    if (vr_mode) {
        SDL_Init(SDL_INIT_AUDIO);
        if (disc_ok) app.audio().start_device();
        im::VkContext vk;
        im::XrContext xr;
        if (!xr.init(vk)) {
            IM_LOGE("Failed to initialize OpenXR VR session.");
            SDL_Quit();
            return 2;
        }
        bool gpu_ok = disc_ok && app.init_gpu(vk);
        bool missing_ui_ready = false;
        if (!gpu_ok) missing_ui_ready = app.frontend().init_gpu(vk);
        auto last_disc_poll = t0;
        while (xr.poll_events()) {
            auto now = Clock::now();
            float dt = std::chrono::duration<float>(now - prev).count();
            prev = now;
            float elapsed = std::chrono::duration<float>(now - t0).count();

            if (!disc_ok && std::chrono::duration<float>(now - last_disc_poll).count() >= 2.0f) {
                last_disc_poll = now;
                if (vfs.open_first_valid(default_disc_candidates(disc_arg)) && app.load_assets(vfs, start_direct)) {
                    if (missing_ui_ready) { app.frontend().shutdown_gpu(vk); missing_ui_ready = false; }
                    if (mode_120hz) app.shell().set_high_refresh_120hz(true);
                    app.audio().start_device();
                    disc_ok = true;
                    gpu_ok = app.init_gpu(vk);
                }
            }

            im::PlayerInput in{};
            const im::UserSettings* cfg = &app.shell().settings();
            xr.poll_input(in, gpu_ok ? &app.sim() : nullptr, cfg);
            im::FrontendInput fe{};
            fe.up = in.menu_up;
            fe.down = in.menu_down;
            fe.confirm = in.fire_pressed || in.cycle_weapon_next;
            fe.back = in.toggle_pause;
            fe.next_page = in.toggle_map;

            float alpha = (gpu_ok && xr.is_focused()) ? app.update(dt, in, fe) : 0.0f;
            if (gpu_ok) {
                xr.set_target_120hz(app.shell().high_refresh_120hz());
                xr.apply_haptics(app.sim().combat().consume_haptics(), cfg);
                app.sync_gpu_world(vk);
            }
            im::WorldRenderOptions vr_ropts = gpu_ok ? app.build_render_options() : im::WorldRenderOptions{};
            im::HudExtraState vr_hextra = gpu_ok ? app.build_hud_extra() : im::HudExtraState{};
            if (!xr.render_world_frame(vk,
                                       gpu_ok ? &app.renderer() : nullptr,
                                       gpu_ok ? &app.hud() : nullptr,
                                       (gpu_ok || missing_ui_ready) ? &app.frontend() : nullptr,
                                       gpu_ok ? &app.shell() : nullptr,
                                       gpu_ok ? &app.film() : nullptr,
                                       gpu_ok ? &app.doasys() : nullptr,
                                       gpu_ok ? &app.active_world() : nullptr,
                                       gpu_ok ? &app.floor() : nullptr,
                                       gpu_ok ? &app.radar() : nullptr,
                                       gpu_ok ? &app.sim() : nullptr,
                                       alpha, elapsed, cfg,
                                       gpu_ok ? nullptr : desktop_disc_hint.c_str(),
                                       gpu_ok ? &vr_ropts : nullptr,
                                       gpu_ok ? &vr_hextra : nullptr)) {
                break;
            }
        }
        if (gpu_ok) app.shutdown_gpu(vk);
        else if (missing_ui_ready) app.frontend().shutdown_gpu(vk);
        xr.shutdown(vk);
        SDL_Quit();
        return 0;
    }
#else
    if (vr_mode) {
        IM_LOGE("Built without OpenXR VR support (-DIM_ENABLE_VR=OFF).");
        return 2;
    }
#endif

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
        IM_LOGE("SDL_Init failed: %s", SDL_GetError());
        return 2;
    }
    if (disc_ok) app.audio().start_device();

    SDL_Window* window = SDL_CreateWindow("ImmercenaryVR (Native C++20 Decompilation)",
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
    bool gpu_ok = disc_ok && app.init_gpu(vk);
    bool missing_ui_ready = false;
    if (!gpu_ok) {
        missing_ui_ready = app.frontend().init_gpu(vk);
    }

    IM_LOGI("Controls: WASD move, Mouse look, LMB/Space fire, 1/2/3 slots, Q/E/Wheel cycle weapon, Tab map, P pause, T DOAsys Spire, F12 120Hz, Esc back/quit");

    bool running = true;
    bool mouse_captured = false;
    float pitch_deg = 0.0f;
    SDL_Gamepad* pad = nullptr;
    bool lmb_down = false;
    auto last_disc_poll = t0;

    while (running) {
        auto now = Clock::now();
        float dt = std::chrono::duration<float>(now - prev).count();
        prev = now;
        float elapsed = std::chrono::duration<float>(now - t0).count();

        if (!disc_ok && std::chrono::duration<float>(now - last_disc_poll).count() >= 2.0f) {
            last_disc_poll = now;
            if (vfs.open_first_valid(default_disc_candidates(disc_arg)) && app.load_assets(vfs, start_direct)) {
                if (missing_ui_ready) { app.frontend().shutdown_gpu(vk); missing_ui_ready = false; }
                if (mode_120hz) app.shell().set_high_refresh_120hz(true);
                app.audio().start_device();
                disc_ok = true;
                gpu_ok = app.init_gpu(vk);
            }
        }

        im::PlayerInput in{};
        im::FrontendInput fe{};
        in.authentic_momentum = app.shell().settings().authentic_momentum;
        const bool in_overworld = gpu_ok && im::is_3d_gameplay_mode(app.shell().mode());

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                if (!in_overworld) {
                    switch (e.key.scancode) {
                        case SDL_SCANCODE_UP: case SDL_SCANCODE_W: fe.up = true; break;
                        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: fe.down = true; break;
                        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_SPACE: fe.confirm = true; break;
                        case SDL_SCANCODE_TAB: fe.next_page = true; break;
                        case SDL_SCANCODE_F: fe.watch_intro = true; break;
                        case SDL_SCANCODE_1: fe.quick_num = 1; break;
                        case SDL_SCANCODE_2: fe.quick_num = 2; break;
                        case SDL_SCANCODE_3: fe.quick_num = 3; break;
                        case SDL_SCANCODE_ESCAPE:
                            if (app.shell().mode() == im::ShellMode::TitleMenu) running = false;
                            else fe.back = true;
                            break;
                        default: break;
                    }
                } else {
                    switch (e.key.scancode) {
                        case SDL_SCANCODE_ESCAPE:
                            if (app.sim().is_paused()) {
                                in.toggle_pause = true;
                            } else if (mouse_captured) {
                                mouse_captured = false;
                                SDL_SetWindowRelativeMouseMode(window, false);
                            } else {
                                app.shell().set_mode(im::ShellMode::TitleMenu);
                                app.shell().set_menu_cursor(1);
                            }
                            break;
                        case SDL_SCANCODE_P: in.toggle_pause = true; break;
                        case SDL_SCANCODE_TAB: in.toggle_map = true; break;
                        case SDL_SCANCODE_T: app.enter_doasys_spire(); break;
                        case SDL_SCANCODE_F12:
                            app.shell().toggle_high_refresh_120hz();
                            IM_LOGI("120 FPS Mode: %s", app.shell().high_refresh_120hz() ? "ON" : "OFF");
                            break;
                        case SDL_SCANCODE_M:
                            app.shell().settings().authentic_momentum = !app.shell().settings().authentic_momentum;
                            app.shell().save_settings();
                            IM_LOGI("Movement mode: %s",
                                    app.shell().settings().authentic_momentum ? "Authentic 3DO Momentum" : "Direct Locomotion");
                            break;
                        case SDL_SCANCODE_Q: in.cycle_weapon_prev = true; break;
                        case SDL_SCANCODE_E: in.cycle_weapon_next = true; break;
                        case SDL_SCANCODE_1: in.select_slot = 0; break;
                        case SDL_SCANCODE_2: in.select_slot = 1; break;
                        case SDL_SCANCODE_3: in.select_slot = 2; break;
                        case SDL_SCANCODE_SPACE:
                            if (app.sim().is_paused()) in.menu_select = true;
                            else in.fire_pressed = true;
                            break;
                        case SDL_SCANCODE_RETURN:
                            if (app.sim().is_paused()) in.menu_select = true;
                            break;
                        case SDL_SCANCODE_UP:
                        case SDL_SCANCODE_W:
                            if (app.sim().is_paused()) in.menu_up = true;
                            break;
                        case SDL_SCANCODE_DOWN:
                        case SDL_SCANCODE_S:
                            if (app.sim().is_paused()) in.menu_down = true;
                            break;
                        default:
                            break;
                    }
                }
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (in_overworld && e.button.button == SDL_BUTTON_LEFT) {
                    if (!mouse_captured) {
                        mouse_captured = true;
                        SDL_SetWindowRelativeMouseMode(window, true);
                    } else if (app.sim().is_paused()) {
                        in.menu_select = true;
                    } else {
                        lmb_down = true;
                        in.fire_pressed = true;
                    }
                } else if (in_overworld && e.button.button == SDL_BUTTON_RIGHT) {
                    in.cycle_weapon_next = true;
                }
            } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                if (e.button.button == SDL_BUTTON_LEFT) lmb_down = false;
            } else if (e.type == SDL_EVENT_MOUSE_WHEEL && in_overworld) {
                if (e.wheel.y > 0) in.cycle_weapon_next = true;
                else if (e.wheel.y < 0) in.cycle_weapon_prev = true;
            } else if (e.type == SDL_EVENT_MOUSE_MOTION && in_overworld && mouse_captured && !app.sim().is_paused()) {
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

        if (!in_overworld && mouse_captured) {
            mouse_captured = false;
            SDL_SetWindowRelativeMouseMode(window, false);
        }

        if (in_overworld) {
            const bool* k = SDL_GetKeyboardState(nullptr);
            if (k[SDL_SCANCODE_W] || k[SDL_SCANCODE_UP])    in.move_forward += 1.0f;
            if (k[SDL_SCANCODE_S] || k[SDL_SCANCODE_DOWN])  in.move_forward -= 1.0f;
            if (k[SDL_SCANCODE_D])                          in.move_right += 1.0f;
            if (k[SDL_SCANCODE_A])                          in.move_right -= 1.0f;
            if (k[SDL_SCANCODE_LEFT])                       in.turn_yaw += 120.0f;
            if (k[SDL_SCANCODE_RIGHT])                      in.turn_yaw -= 120.0f;
            in.sprint = k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT];
            in.fire = lmb_down || k[SDL_SCANCODE_SPACE];

            float yr_aim = glm::radians(app.sim().yaw_deg());
            float pr_aim = glm::radians(pitch_deg);
            glm::vec3 aim_dir_vk(std::cos(yr_aim) * std::cos(pr_aim),
                                 std::sin(pr_aim),
                                 -std::sin(yr_aim) * std::cos(pr_aim));
            glm::vec3 aim_dir_w = im::VkWorldRenderer::vk_dir_to_world(aim_dir_vk);
            in.use_aim_ray = true;
            in.aim_origin_wx = app.sim().player_x() + aim_dir_w.x * 1.5f;
            in.aim_origin_wy = app.sim().player_y() + aim_dir_w.y * 1.5f;
            in.aim_origin_wz = app.sim().player_eye_z() - 0.6f;
            in.aim_dir_wx = aim_dir_w.x;
            in.aim_dir_wy = aim_dir_w.y;
            in.aim_dir_wz = aim_dir_w.z;

            if (pad) {
                float lx = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)) / 32767.0f;
                float ly = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)) / 32767.0f;
                float rx = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX)) / 32767.0f;
                float rt = static_cast<float>(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) / 32767.0f;
                if (std::abs(lx) > 0.15f) in.move_right += lx;
                if (std::abs(ly) > 0.15f) in.move_forward -= ly;
                if (std::abs(rx) > 0.15f) in.turn_yaw -= rx * 140.0f;
                if (rt > 0.5f) in.fire = true;
            }
        }

        const float clear_sky[4] = {0.02f, 0.03f, 0.07f, 1.0f};
        if (!gpu_ok) {
            if (missing_ui_ready) {
                app.frontend().update_missing_disc(vk, desktop_disc_hint, vfs.last_error());
                if (!vk.render_desktop_frame(clear_sky, [&](VkCommandBuffer cb, VkExtent2D e2) {
                        app.frontend().record_draw_2d(cb, e2);
                    })) {
                    running = false;
                }
            }
            continue;
        }

        float alpha = app.update(dt, in, fe);
        (void)app.sim().combat().consume_haptics();
        vk.set_high_refresh_mode(app.shell().high_refresh_120hz());
        app.sync_gpu_world(vk);

        if (!im::is_3d_gameplay_mode(app.shell().mode())) {
            app.frontend().update_and_upload(vk, app.shell(), app.sim().save(),
                                             app.hud().fonts(), app.film(), app.doasys());
            if (!vk.render_desktop_frame(clear_sky, [&](VkCommandBuffer cb, VkExtent2D e2) {
                    app.frontend().record_draw_2d(cb, e2);
                })) {
                running = false;
            }
        } else {
            glm::vec3 eye_m = im::VkWorldRenderer::world_to_vk(app.sim().interp_x(alpha),
                                                               app.sim().interp_y(alpha),
                                                               app.sim().interp_eye_z(alpha));
            // Subtle Desktop-only micro screen-shake on explosions/boss hits (never used in VR!)
            float shake = app.sim().combat().screen_shake_01();
            float yr = glm::radians(app.sim().yaw_deg() + shake * 0.45f * std::sin(elapsed * 55.0f));
            float pr = glm::radians(pitch_deg + shake * 0.35f * std::cos(elapsed * 63.0f));
            glm::vec3 fwd(std::cos(yr) * std::cos(pr),
                          std::sin(pr),
                          -std::sin(yr) * std::cos(pr));
            glm::vec3 right_horiz(std::sin(yr), 0.0f, std::cos(yr));
            glm::vec3 cam_up = glm::normalize(glm::cross(right_horiz, fwd));

            // Feed live Desktop camera orientation into 3D Binaural AudioEngine
            {
                glm::vec3 lw = im::VkWorldRenderer::vk_to_world(eye_m);
                glm::vec3 fw = im::VkWorldRenderer::vk_dir_to_world(fwd);
                glm::vec3 rw = im::VkWorldRenderer::vk_dir_to_world(right_horiz);
                glm::vec3 uw = im::VkWorldRenderer::vk_dir_to_world(cam_up);
                app.audio().set_listener_pose(lw.x, lw.y, lw.z, fw.x, fw.y, fw.z,
                                              rw.x, rw.y, rw.z, uw.x, uw.y, uw.z);
            }

            im::WorldRenderOptions desk_ropts = app.build_render_options(fwd);
            im::HudExtraState desk_hextra = app.build_hud_extra();
            app.renderer().prepare_frame(app.active_world(), app.floor(), app.sim(), alpha,
                                         eye_m, right_horiz, nullptr, &desk_ropts);
            app.hud().update_and_upload(vk, app.sim(), app.radar(), alpha, false, &desk_hextra);

            VkExtent2D ext = vk.swapchain_extent();
            float aspect = (ext.height > 0) ? static_cast<float>(ext.width) / static_cast<float>(ext.height) : 16.0f / 9.0f;
            glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(70.0f), aspect, 0.1f, 200.0f);
            proj[1][1] *= -1.0f;
            glm::mat4 view = glm::lookAt(eye_m, eye_m + fwd, glm::vec3(0.0f, 1.0f, 0.0f));
            glm::mat4 vp = proj * view;

            if (!vk.render_desktop_frame(clear_sky, [&](VkCommandBuffer cb, VkExtent2D e2) {
                    app.renderer().record_draw(cb, e2, vp, eye_m, app.sim());
                    app.hud().record_draw_2d(cb, e2);
                    app.hud().record_draw_eye_effects(cb, e2, app.sim(), 0.0f, elapsed);
                })) {
                running = false;
            }
        }
    }

    if (pad) SDL_CloseGamepad(pad);
    if (gpu_ok) app.shutdown_gpu(vk);
    else if (missing_ui_ready) app.frontend().shutdown_gpu(vk);
    vk.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
