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

    bool disc_ok = vfs.open_first_valid(android_disc_candidates(app));
    if (disc_ok) {
        disc_ok = world_app.load_assets(vfs, false);  // Start at Title Menu in VR Theater!
        if (disc_ok) world_app.audio().start_device();
    } else {
        IM_LOGW("Android disc not found (%s). Push disc image to %s",
                vfs.last_error().c_str(),
                (app->activity && app->activity->externalDataPath) ? app->activity->externalDataPath : "externalDataPath");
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
    if (disc_ok && !gpu_ok) {
        IM_LOGE("Failed to initialize Vulkan renderer on Android");
    }

    using Clock = std::chrono::steady_clock;
    auto t0 = Clock::now();
    auto prev = t0;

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

            im::PlayerInput in{};
            xr.poll_input(in, gpu_ok ? &world_app.sim() : nullptr);
            im::FrontendInput fe{};
            fe.up = in.menu_up;
            fe.down = in.menu_down;
            fe.confirm = in.fire_pressed || in.cycle_weapon_next;
            fe.back = in.toggle_pause;
            fe.next_page = in.toggle_map;

            float alpha = (gpu_ok && xr.is_focused()) ? world_app.update(dt, in, fe) : 0.0f;
            if (gpu_ok) {
                xr.set_target_120hz(world_app.shell().high_refresh_120hz());
                world_app.sync_gpu_world(vk);
            }

            if (!xr.render_world_frame(vk,
                                       gpu_ok ? &world_app.renderer() : nullptr,
                                       gpu_ok ? &world_app.hud() : nullptr,
                                       gpu_ok ? &world_app.frontend() : nullptr,
                                       gpu_ok ? &world_app.shell() : nullptr,
                                       gpu_ok ? &world_app.film() : nullptr,
                                       gpu_ok ? &world_app.doasys() : nullptr,
                                       gpu_ok ? &world_app.active_world() : nullptr,
                                       gpu_ok ? &world_app.floor() : nullptr,
                                       gpu_ok ? &world_app.radar() : nullptr,
                                       gpu_ok ? &world_app.sim() : nullptr,
                                       alpha, elapsed)) {
                break;
            }
        }
    }

    world_app.shutdown_gpu(vk);
    xr.shutdown(vk);
    IM_LOGI("Immercenary VR exiting cleanly.");
}

#endif  // __ANDROID__
