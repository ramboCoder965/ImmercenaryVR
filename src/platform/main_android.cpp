#ifdef __ANDROID__

#include "assets/opera_vfs.h"
#include "core/log.h"
#include "game/overworld_app.h"
#include "render/vk_context.h"
#include "xr/xr_context.h"

#include <android_native_app_glue.h>

#include <chrono>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct AppState {
    bool resumed = false;
    ANativeWindow* window = nullptr;
};

void handle_app_cmd(android_app* app, int32_t cmd) {
    auto* st = static_cast<AppState*>(app->userData);
    switch (cmd) {
        case APP_CMD_RESUME:
            st->resumed = true;
            IM_LOGI("Android APP_CMD_RESUME");
            break;
        case APP_CMD_PAUSE:
            st->resumed = false;
            IM_LOGI("Android APP_CMD_PAUSE");
            break;
        case APP_CMD_INIT_WINDOW:
            st->window = app->window;
            IM_LOGI("Android APP_CMD_INIT_WINDOW");
            break;
        case APP_CMD_TERM_WINDOW:
            st->window = nullptr;
            IM_LOGI("Android APP_CMD_TERM_WINDOW");
            break;
        default:
            break;
    }
}

std::vector<fs::path> android_disc_candidates(android_app* app) {
    std::vector<fs::path> list;
    if (app && app->activity && app->activity->externalDataPath) {
        fs::path ext_dir(app->activity->externalDataPath);
        list.push_back(ext_dir / "Immercenary (Europe).bin");
        list.push_back(ext_dir / "Immercenary (USA).img");
        list.push_back(ext_dir / "immercenary.bin");
        list.push_back(ext_dir / "immercenary.img");
        list.push_back(ext_dir / "immercenary.iso");
        list.push_back(ext_dir / "disc");
        list.push_back(ext_dir);
    }
    list.emplace_back("/sdcard/Immercenary");
    return list;
}

}  // namespace

void android_main(struct android_app* app) {
    IM_LOGI("Immercenary VR (Android/Quest 3/Lepton - Phase 4 Boss Encounters & Final Encounter) starting...");

    AppState state{};
    app->userData = &state;
    app->onAppCmd = handle_app_cmd;

    im::OperaVfs vfs;
    im::OverworldApp world_app;
    if (app->activity && app->activity->externalDataPath) {
        world_app.shell().set_save_dir(fs::path(app->activity->externalDataPath) / "saves");
    }

    std::string expected_disc_path = "/sdcard/Android/data/org.immercenary.vr/files/immercenary.bin";
    if (app->activity && app->activity->externalDataPath) {
        expected_disc_path = (fs::path(app->activity->externalDataPath) / "immercenary.bin").string();
    }

    bool disc_ok = vfs.open_first_valid(android_disc_candidates(app));
    if (disc_ok) {
        disc_ok = world_app.load_assets(vfs, false);  // Start at Title Menu in VR Theater!
        if (disc_ok) world_app.audio().start_device();
    } else {
        IM_LOGW("Android disc not found (%s). Push disc image to %s",
                vfs.last_error().c_str(), expected_disc_path.c_str());
    }

    im::VkContext vk;
    im::XrContext xr;
    if (!xr.init_loader(app->activity->vm, app->activity->clazz)) {
        IM_LOGE("xr.init_loader failed");
        return;
    }
    if (!xr.init(vk)) {
        IM_LOGE("xr.init failed");
        return;
    }

    bool gpu_ok = disc_ok && world_app.init_gpu(vk);
    bool missing_ui_ready = false;
    if (!gpu_ok) {
        missing_ui_ready = world_app.frontend().init_gpu(vk);
        if (disc_ok) IM_LOGE("Failed to initialize Vulkan renderer on Android");
    }

    using Clock = std::chrono::steady_clock;
    auto t0 = Clock::now();
    auto prev = t0;
    auto last_disc_poll = t0;

    while (app->destroyRequested == 0) {
        int events = 0;
        android_poll_source* source = nullptr;
        int timeout_ms = (!state.resumed && !xr.is_session_running()) ? 50 : 0;
        while (ALooper_pollOnce(timeout_ms, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
            if (source) source->process(app, source);
            timeout_ms = 0;
            if (app->destroyRequested != 0) break;
        }

        if (!xr.poll_events()) break;

        if (xr.is_session_running()) {
            auto now = Clock::now();
            float dt = std::chrono::duration<float>(now - prev).count();
            prev = now;
            float elapsed = std::chrono::duration<float>(now - t0).count();

            // Auto-detect newly copied retail disc image every 2 seconds while Missing-Disc screen is shown
            if (!disc_ok && std::chrono::duration<float>(now - last_disc_poll).count() >= 2.0f) {
                last_disc_poll = now;
                if (vfs.open_first_valid(android_disc_candidates(app)) && world_app.load_assets(vfs, false)) {
                    if (missing_ui_ready) {
                        world_app.frontend().shutdown_gpu(vk);
                        missing_ui_ready = false;
                    }
                    world_app.audio().start_device();
                    disc_ok = true;
                    gpu_ok = world_app.init_gpu(vk);
                    IM_LOGI("Hot-loaded retail disc image cleanly!");
                }
            }

            im::PlayerInput in{};
            const im::UserSettings* cfg = &world_app.shell().settings();
            xr.poll_input(in, gpu_ok ? &world_app.sim() : nullptr, cfg);
            im::FrontendInput fe{};
            fe.up = in.menu_up;
            fe.down = in.menu_down;
            fe.confirm = in.fire_pressed || in.cycle_weapon_next;
            fe.back = in.toggle_pause;
            fe.next_page = in.toggle_map;

            float alpha = (gpu_ok && xr.is_focused()) ? world_app.update(dt, in, fe) : 0.0f;
            if (gpu_ok) {
                xr.set_target_120hz(world_app.shell().high_refresh_120hz());
                xr.apply_haptics(world_app.sim().combat().consume_haptics(), cfg);
                world_app.sync_gpu_world(vk);
            }

            im::WorldRenderOptions vr_ropts = gpu_ok ? world_app.build_render_options() : im::WorldRenderOptions{};
            im::HudExtraState vr_hextra = gpu_ok ? world_app.build_hud_extra() : im::HudExtraState{};
            if (!xr.render_world_frame(vk,
                                       gpu_ok ? &world_app.renderer() : nullptr,
                                       gpu_ok ? &world_app.hud() : nullptr,
                                       (gpu_ok || missing_ui_ready) ? &world_app.frontend() : nullptr,
                                       gpu_ok ? &world_app.shell() : nullptr,
                                       gpu_ok ? &world_app.film() : nullptr,
                                       gpu_ok ? &world_app.doasys() : nullptr,
                                       gpu_ok ? &world_app.active_world() : nullptr,
                                       gpu_ok ? &world_app.floor() : nullptr,
                                       gpu_ok ? &world_app.radar() : nullptr,
                                       gpu_ok ? &world_app.sim() : nullptr,
                                       alpha, elapsed, cfg,
                                       gpu_ok ? nullptr : expected_disc_path.c_str(),
                                       gpu_ok ? &vr_ropts : nullptr,
                                       gpu_ok ? &vr_hextra : nullptr)) {
                break;
            }
        }
    }

    if (gpu_ok) {
        world_app.shutdown_gpu(vk);
    } else if (missing_ui_ready) {
        world_app.frontend().shutdown_gpu(vk);
    }
    xr.shutdown(vk);
    IM_LOGI("Immercenary VR exiting cleanly.");
}

#endif  // __ANDROID__
