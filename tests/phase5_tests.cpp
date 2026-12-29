#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/font_loader.h"
#include "assets/opera_vfs.h"
#include "assets/radar_maps.h"
#include "audio/audio_engine.h"
#include "core/localization.h"
#include "core/log.h"
#include "game/doasys.h"
#include "game/encounters.h"
#include "game/final_encounter.h"
#include "game/overworld_app.h"
#include "game/save_state.h"
#include "game/shell.h"
#include "media/cinepak_player.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>

#define CHECK(cond, msg)                                                                  \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);          \
            return 1;                                                                     \
        }                                                                                 \
    } while (0)

int main() {
    std::printf("=== Immercenary Native Decomp — Phase 5 Robustness, Fuzz & Stress Suite ===\n");

    // -------------------------------------------------------------------------
    // 1. Malformed / Truncated / Overflow Fuzzing of ALL Binary Parsers
    // -------------------------------------------------------------------------
    im::Rand3DO rng(0x5eed5005u);
    {
        // 1a. ImmerFont::load_from_memory fuzzing (empty, truncated, overflow counts, bad height, random bytes)
        im::ImmerFont font;
        CHECK(!font.load_from_memory({}), "reject empty font");
        std::vector<uint8_t> bad_font(0x60, 0xff);
        std::memcpy(bad_font.data(), "FONT", 4);
        CHECK(!font.load_from_memory(bad_font), "reject overflow FONT header");
        for (int iter = 0; iter < 64; ++iter) {
            size_t len = rng.below(256);
            std::vector<uint8_t> junk(len);
            for (size_t i = 0; i < len; ++i) junk[i] = static_cast<uint8_t>(rng.bits(8));
            if (len >= 4) std::memcpy(junk.data(), "FONT", 4);
            (void)font.load_from_memory(junk);  // Must never crash / UB / OOM!
        }

        // 1b. AudioEngine::decode_aiff_memory fuzzing (NaN sample rate, huge chunk sizes, huge SSND offset)
        im::AudioClip clip;
        CHECK(!im::AudioEngine::decode_aiff_memory({}, clip), "reject empty AIFF");
        std::vector<uint8_t> bad_aiff(64, 0xff);
        std::memcpy(bad_aiff.data(), "FORM", 4);
        std::memcpy(bad_aiff.data() + 8, "AIFC", 4);
        std::memcpy(bad_aiff.data() + 12, "COMM", 4);
        bad_aiff[16] = 0; bad_aiff[17] = 0; bad_aiff[18] = 0; bad_aiff[19] = 22;
        CHECK(!im::AudioEngine::decode_aiff_memory(bad_aiff, clip), "reject corrupt AIFF with NaN extended80");
        for (int iter = 0; iter < 64; ++iter) {
            size_t len = rng.below(512);
            std::vector<uint8_t> junk(len);
            for (size_t i = 0; i < len; ++i) junk[i] = static_cast<uint8_t>(rng.bits(8));
            if (len >= 12) {
                std::memcpy(junk.data(), "FORM", 4);
                std::memcpy(junk.data() + 8, (iter & 1) ? "AIFF" : "AIFC", 4);
            }
            (void)im::AudioEngine::decode_aiff_memory(junk, clip);
        }

        // 1c. decode_cel_file & parse_plut_chunks fuzzing
        std::vector<im::RgbaImage> frames;
        std::vector<std::vector<uint8_t>> pluts;
        CHECK(!im::decode_cel_file({}, frames), "reject empty CEL");
        CHECK(!im::parse_plut_chunks({}, pluts), "reject empty PLUT");
        for (int iter = 0; iter < 64; ++iter) {
            size_t len = rng.below(256);
            std::vector<uint8_t> junk(len);
            for (size_t i = 0; i < len; ++i) junk[i] = static_cast<uint8_t>(rng.bits(8));
            (void)im::decode_cel_file(junk, frames);
            (void)im::parse_plut_chunks(junk, pluts);
        }

        // 1d. CinepakPlayer::parse_markers & extract_sdx2_segment fuzzing
        for (int iter = 0; iter < 32; ++iter) {
            size_t len = rng.below(256);
            std::vector<uint8_t> junk(len);
            for (size_t i = 0; i < len; ++i) junk[i] = static_cast<uint8_t>(rng.bits(8));
            auto mks = im::CinepakPlayer::parse_markers(junk);
            (void)mks;
            std::vector<int16_t> pcm;
            int sr = 0, ch = 0;
            (void)im::CinepakPlayer::extract_sdx2_segment(junk, 0, pcm, sr, ch);
        }

        // 1e. SaveState deserialize fuzzing & serialize idempotence on arbitrary 512 bytes
        for (int iter = 0; iter < 32; ++iter) {
            uint8_t raw[512];
            for (size_t i = 0; i < 512; ++i) raw[i] = static_cast<uint8_t>(rng.bits(8));
            im::SaveState st1, st2;
            st1.deserialize(raw);
            uint8_t rt1[512], rt2[512];
            st1.serialize(rt1);
            st2.deserialize(rt1);
            st2.serialize(rt2);
            CHECK(std::memcmp(rt1, rt2, 512) == 0, "SaveState serialize/deserialize idempotent on arbitrary 512B");
        }

        // 1f. OperaVfs invalid path handling
        im::OperaVfs bad_vfs;
        CHECK(!bad_vfs.open("/nonexistent/immercenary_does_not_exist.bin"), "reject missing disc path");
        CHECK(!bad_vfs.is_open(), "VFS remains closed on failure");
        std::vector<uint8_t> out_bytes;
        CHECK(!bad_vfs.read_file("Perfect/CondensedPerfectWorld.B3D", out_bytes), "read_file fails on closed VFS");

        // 1g. Corrupt / truncated save file rejection & atomic save write
        std::filesystem::path tmp_saves = "build/test_saves_p5";
        std::error_code ec;
        std::filesystem::remove_all(tmp_saves, ec);
        std::filesystem::create_directories(tmp_saves, ec);
        {
            std::ofstream f(tmp_saves / "Immerce  1 (200)", std::ios::binary);
            f.write("CORRUPT_SHORT", 13);
        }
        im::GameShell sh;
        sh.set_save_dir(tmp_saves);
        im::SaveState loaded;
        CHECK(!sh.load_from_slot(1, loaded), "reject truncated 13-byte save file cleanly");
        im::SaveState good;
        good.set_rank(77);
        CHECK(sh.save_to_slot(1, good), "atomic save_to_slot overwrites slot cleanly");
        CHECK(sh.load_from_slot(1, loaded) && loaded.rank() == 77, "atomic saved slot reloads verbatim");
        CHECK(!std::filesystem::exists(tmp_saves / "Immerce  1 (77).tmp"), "no lingering .tmp save file");
        std::filesystem::remove_all(tmp_saves, ec);
    }
    std::printf("[PASS] Malformed/fuzz input & atomic save hardening checks passed\n");

    // -------------------------------------------------------------------------
    // 2. Open Retail Disc & Run Long-Duration Stress + NaN Injection Tests
    // -------------------------------------------------------------------------
    im::OperaVfs vfs;
    bool opened = vfs.open_first_valid({
        "build/disc-eu-img/Immercenary (Europe).bin",
        "extracted",
        "build/disc-eu",
    });
    CHECK(opened, "open retail Europe disc");

    im::OverworldApp app;
    CHECK(app.load_assets(vfs, true), "load full OverworldApp asset stack");

    // 2a. NaN / Inf PlayerInput injection resilience
    {
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        const float pinf = std::numeric_limits<float>::infinity();
        im::PlayerInput poison{};
        poison.move_forward = qnan;
        poison.move_right = pinf;
        poison.turn_yaw = -pinf;
        poison.snap_yaw_deg = qnan;
        poison.fire = true;
        poison.fire_pressed = true;
        poison.use_aim_ray = true;
        poison.aim_origin_wx = qnan;
        poison.aim_origin_wy = pinf;
        poison.aim_origin_wz = qnan;
        poison.aim_dir_wx = qnan;
        poison.aim_dir_wy = -pinf;
        poison.aim_dir_wz = qnan;
        for (int t = 0; t < 30; ++t) {
            app.update(im::WorldSim::kTickDt, poison);
        }
        CHECK(std::isfinite(app.sim().player_x()) && std::isfinite(app.sim().player_y()),
              "player XY stays finite under NaN/Inf input");
        CHECK(std::isfinite(app.sim().yaw_deg()) && std::isfinite(app.sim().player_eye_z()),
              "player yaw & eye_z stay finite under NaN/Inf input");
    }
    std::printf("[PASS] NaN/Inf hardware input sanitization verified\n");

    // 2b. 1,800-tick (30-second) high-intensity combat, all 12 weapons, audio mixer & DOAsys stress test
    app.start_new_jump(1, false);  // god mode so we can fire every weapon continuously
    app.sim().save().dmax = app.sim().save().d = 100 << 16;
    app.sim().save().omax = app.sim().save().o = 100 << 16;
    app.sim().save().amax = app.sim().save().a = 100 << 16;
    for (int w = 1; w <= 12; ++w) {
        app.sim().save().ammo[static_cast<size_t>(w - 1)] = 10;
    }

    int16_t mix_buf[512 * 2];
    for (int t = 0; t < 1800; ++t) {
        im::PlayerInput in{};
        in.move_forward = std::sin(static_cast<float>(t) * 0.03f);
        in.move_right = std::cos(static_cast<float>(t) * 0.05f);
        in.turn_yaw = 45.0f * std::sin(static_cast<float>(t) * 0.02f);
        in.sprint = ((t / 60) % 2) == 0;
        in.authentic_momentum = ((t / 300) % 2) == 1;
        if (t % 90 == 0) in.cycle_weapon_next = true;
        if (t % 15 == 0) {
            in.fire = true;
            in.fire_pressed = true;
        }
        if (t % 240 == 0) in.toggle_map = true;
        app.update(im::WorldSim::kTickDt, in);

        // If we wandered into DOAsys Spire or a boss encounter, exit/continue smoothly
        if (app.shell().mode() == im::ShellMode::DoasysSpire) {
            im::FrontendInput fe{};
            fe.back = true;
            app.update(im::WorldSim::kTickDt, {}, fe);
        }

        // Pump 44.1 kHz stereo audio mixer periodically to stress voice & synth mixing under ASan/UBSan
        if (t % 30 == 0) {
            app.audio().mix_stereo_i16(mix_buf, 512);
        }

        CHECK(std::isfinite(app.sim().player_x()) && std::isfinite(app.sim().player_y()),
              "player position remains finite during 1800-tick stress");
        CHECK(app.radar().inside_world(static_cast<int32_t>(std::floor(app.sim().player_x())),
                                       static_cast<int32_t>(std::floor(app.sim().player_y()))),
              "player remains inside world bounds during 1800-tick stress");
    }
    std::printf("[PASS] 1,800-tick combat + 12-weapon + momentum + audio mixer stress test passed\n");

    // 2c. Rapid mode cycling stress: Overworld <-> Boss Arenas (all 9) <-> P1E <-> FilmTheater <-> TitleMenu
    for (int cid = 6; cid <= 14; ++cid) {
        CHECK(app.enter_boss_encounter(cid), "rapid enter boss encounter");
        if (cid != 9) {  // all 8 instanced boss arenas have dedicated floor textures
            CHECK(app.encounters().arena_floor_tex() != nullptr, "instanced boss arena loads dedicated floor tex");
        }
        if (cid != 9 && cid != 10) {  // all instanced bosses except Fly have dedicated animated props
            CHECK(!app.encounters().arena_prop_frames().empty(), "boss arena loads signature animated prop frames");
        }
        for (int t = 0; t < 10; ++t) app.update(im::WorldSim::kTickDt, {});
        app.encounters().finish_encounter(im::EncounterOutcome::Retreated, app.sim(), app.radar(),
                                          app.world(), app.movers_b3d());
        app.shell().set_mode(im::ShellMode::Overworld);
    }
    CHECK(app.enter_final_encounter(true), "rapid enter p1e");
    for (int t = 0; t < 20; ++t) app.update(im::WorldSim::kTickDt, {});
    app.final_encounter().finish(im::FinalEncounterOutcome::Retreated, app.sim(), app.radar(),
                                 app.world(), app.movers_b3d());
    app.shell().set_mode(im::ShellMode::Overworld);
    std::printf("[PASS] Rapid Overworld <-> All 9 Boss Arenas (floors & props) <-> P1E transition stress passed\n");

    // 2d. Optional 120 FPS mode toggle, 360-deg VR clouds, & expressive character combat animations
    {
        app.shell().set_high_refresh_120hz(false);
        CHECK(!app.shell().high_refresh_120hz(), "120Hz mode starts off");
        app.shell().set_mode(im::ShellMode::TitleMenu);
        app.shell().set_menu_cursor(7);
        im::FrontendInput fe{};
        fe.confirm = true;
        app.update(im::WorldSim::kTickDt, {}, fe);
        CHECK(app.shell().high_refresh_120hz(), "Title Menu cursor 7 toggles 120Hz mode ON");
        app.update(im::WorldSim::kTickDt, {}, fe);
        CHECK(!app.shell().high_refresh_120hz(), "Title Menu cursor 7 toggles 120Hz mode OFF");
        app.shell().set_mode(im::ShellMode::Overworld);

        CHECK(app.floor().long_cloud.w > 0 && app.floor().long_cloud.h > 0, "LongCloud.cel decoded");
        CHECK(app.floor().stadium_cloud.w > 0 && app.floor().stadium_cloud.h > 0, "StadiumCloud.cel decoded");

        CHECK(!app.sprites().char_hit[6].frames.empty(), "Medusa hit anim loaded");
        CHECK(!app.sprites().char_strike[7].frames.empty(), "Tesla strike anim loaded");
        CHECK(!app.sprites().char_strike[12].frames.empty(), "Chameleon strike anim loaded");
        CHECK(!app.sprites().char_special[7].frames.empty(), "Tesla defend special anim loaded");
        CHECK(!app.sprites().char_special[12].frames.empty(), "Chameleon stealth special anim loaded");
        CHECK(!app.sprites().char_special[16].frames.empty(), "PerfectMale crab special anim loaded");
        CHECK(!app.sprites().char_special[17].frames.empty(), "PerfectFemale melt special anim loaded");
        CHECK(!app.sprites().char_special[18].frames.empty(), "PerfectRobot flip special anim loaded");
    }
    std::printf("[PASS] 120 FPS toggle, 360-deg VR clouds, & expressive character combat animations verified\n");

    // 2e. Persistent UserSettings (settings.ini atomic save/load, corrupt resilience, SettingsMenu UI, Haptics queue)
    {
        std::filesystem::path tmp_dir = "build/test_settings_p5";
        std::error_code ec;
        std::filesystem::remove_all(tmp_dir, ec);
        std::filesystem::create_directories(tmp_dir, ec);
        std::filesystem::path cfg_path = tmp_dir / "settings.ini";

        im::UserSettings s1{};
        s1.high_refresh_120hz = true;
        s1.left_handed = true;
        s1.smooth_turn = true;
        s1.snap_turn_deg = 45;
        s1.comfort_vignette = false;
        s1.haptics_enabled = false;
        s1.seated_height_offset_m = 0.25f;
        s1.master_volume = 0.5f;
        s1.language_mode = 2;  // Japanese
        s1.visual_style = im::VisualStyle::Retro3DO;
        s1.dynamic_lighting = false;
        s1.wrist_flashlight = false;
        s1.ambient_particles = false;
        s1.crisp_textures = true;
        s1.procedural_world_audio = false;
        s1.authentic_momentum = true;
        CHECK(s1.save_to_file(cfg_path), "atomic settings.ini save");
        CHECK(!std::filesystem::exists(tmp_dir / "settings.ini.tmp"), "no lingering settings .tmp file");

        im::UserSettings s2{};
        CHECK(s2.load_from_file(cfg_path), "reload settings.ini");
        CHECK(s2.high_refresh_120hz && s2.left_handed && s2.smooth_turn && s2.snap_turn_deg == 45,
              "settings.ini roundtrip VR comfort flags");
        CHECK(!s2.comfort_vignette && !s2.haptics_enabled && s2.authentic_momentum,
              "settings.ini roundtrip vignette/haptics/momentum");
        CHECK(s2.language_mode == 2 && s2.visual_style == im::VisualStyle::Retro3DO &&
              !s2.dynamic_lighting && !s2.wrist_flashlight && !s2.ambient_particles &&
              s2.crisp_textures && !s2.procedural_world_audio,
              "settings.ini roundtrip Japanese + visual/audio enhancements");
        CHECK(std::abs(s2.seated_height_offset_m - 0.25f) < 1e-4f && std::abs(s2.master_volume - 0.5f) < 1e-4f,
              "settings.ini roundtrip floats");

        // Corrupt / malformed settings file must never crash or produce NaN/out-of-range values
        {
            std::ofstream bad(cfg_path, std::ios::trunc);
            bad << "master_volume=NaN\nseated_height_offset_m=99999\nsnap_turn_deg=999\n=garbage\n";
        }
        im::UserSettings s3{};
        CHECK(s3.load_from_file(cfg_path), "load corrupt settings.ini without crashing");
        CHECK(std::isfinite(s3.master_volume) && s3.master_volume >= 0.0f && s3.master_volume <= 1.0f,
              "corrupt master_volume clamped/sanitized");
        CHECK(s3.snap_turn_deg == 30 && s3.seated_height_offset_m <= 0.8f,
              "corrupt snap angle & height clamped/sanitized");

        // SettingsMenu UI cycling all rows (now at cursor 6)
        app.shell().set_save_dir(tmp_dir);
        app.shell().set_mode(im::ShellMode::TitleMenu);
        app.shell().set_menu_cursor(6);  // SETTINGS / VR...
        im::FrontendInput fe{};
        fe.confirm = true;
        app.update(im::WorldSim::kTickDt, {}, fe);
        CHECK(app.shell().mode() == im::ShellMode::SettingsMenu, "TitleMenu cursor 6 opens SettingsMenu");
        for (int row = 0; row < im::UserSettings::kRowCount; ++row) {
            app.shell().set_menu_cursor(row);
            CHECK(!app.shell().settings().format_row(row).empty(), "SettingsMenu row label non-empty");
            app.update(im::WorldSim::kTickDt, {}, fe);
        }
        fe.confirm = false;
        fe.back = true;
        app.update(im::WorldSim::kTickDt, {}, fe);
        CHECK(app.shell().mode() == im::ShellMode::TitleMenu, "SettingsMenu back returns to TitleMenu");

        // 2f. Japanese UTF-8 localization & glyph rendering + Boss Rush + Procedural World Audio
        {
            auto& loc = im::Localization::instance();
            loc.set_language(im::Language::Japanese);
            std::string jp_title = loc.resolve("menu.boss_rush", "BOSS RUSH / ARENA...");
            CHECK(!jp_title.empty() && jp_title != "BOSS RUSH / ARENA...", "Japanese UI translation active");

            std::vector<uint8_t> fb(256 * 32 * 4, 0);
            app.hud().fonts().menu.draw_text(fb.data(), 256, 32, 4, 4, jp_title.c_str(),
                                             255, 255, 255, 255);
            int lit_px = 0;
            for (size_t p = 3; p < fb.size(); p += 4) {
                if (fb[p] > 0) ++lit_px;
            }
            CHECK(lit_px > 20, "UTF-8 Japanese glyph bitmap renders visible pixels");
            loc.set_language(im::Language::English);

            // Boss Rush menu & forced Perfect One form launch
            app.shell().set_mode(im::ShellMode::TitleMenu);
            app.shell().set_menu_cursor(5);
            im::FrontendInput br_in{};
            br_in.confirm = true;
            app.update(im::WorldSim::kTickDt, {}, br_in);
            CHECK(app.shell().mode() == im::ShellMode::BossRushMenu, "TitleMenu cursor 5 opens BossRushMenu");
            CHECK(app.start_boss_rush_entry(0), "Boss Rush launches Medusa arena");
            CHECK(app.shell().mode() == im::ShellMode::BossEncounter, "Boss Rush enters BossEncounter");
            CHECK(app.start_boss_rush_entry(11), "Boss Rush launches Perfect One (Robot)");
            CHECK(app.shell().mode() == im::ShellMode::FinalEncounter &&
                  app.final_encounter().form_cid() == im::FinalEncounter::kCidRobot,
                  "Boss Rush forces Perfect One Robot form");

            // Procedural footsteps, lake splash, & 3D binaural + arena reverb mixer check
            app.audio().set_master_volume(1.0f);
            app.audio().set_binaural_3d_enabled(true);
            app.audio().set_reverb_environment(true);
            app.audio().set_listener_pose(0.0f, -200.0f, 10.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
            app.audio().play_sfx_3d(im::SFX_EXPLOSION, 30.0f, -180.0f, 12.0f, 0.0f, -200.0f, 10.0f, 90.0f, 0.9f);
            app.audio().play_footstep(false, true);
            app.audio().play_footstep(true, false);
            app.audio().set_world_ambience(0.5f, true);
            int16_t pcm[1024 * 2]{};
            app.audio().mix_stereo_i16(pcm, 1024);
            int non_zero = 0;
            for (int16_t s : pcm) if (s != 0) ++non_zero;
            CHECK(non_zero > 400, "3D binaural + reverb + procedural audio mix non-zero PCM");
            app.audio().set_world_ambience(0.0f, false);

            // Boss Intro Title Card & HUD extra state check
            auto hex = app.build_hud_extra();
            CHECK(hex.boss_intro_cid == im::FinalEncounter::kCidRobot && hex.boss_intro_timer > 3.0f,
                  "Boss Intro Title Card active after launching Perfect One");
            CHECK(std::strlen(loc.boss_subtitle(6)) > 0 && std::strlen(loc.boss_subtitle(18)) > 0,
                  "Boss subtitles populated");

            // Practice modifiers (God Mode / Infinite Ammo) & 6DoF roomscale ducking input
            app.sim().set_practice_modifiers(true, true);
            im::PlayerInput duck_in{};
            duck_in.hmd_ducking = true;
            duck_in.hmd_lean_wx = 3.0f;
            app.sim().step_tick(duck_in, app.floor(), app.radar());
            CHECK(app.sim().is_ducking() && std::abs(app.sim().hmd_lean_wx() - 3.0f) < 1e-3f,
                  "6DoF roomscale duck/lean dodge state tracked in WorldSim");
            app.sim().set_practice_modifiers(false, false);
        }
        app.shell().set_mode(im::ShellMode::Overworld);

        // Haptic feedback pulse generation on weapon fire & consumption
        (void)app.sim().combat().consume_haptics();
        app.sim().combat().push_haptic(true, false, 0.5f, 0.06f);
        auto pulses = app.sim().combat().consume_haptics();
        CHECK(pulses.size() == 1 && pulses[0].dominant_hand && !pulses[0].off_hand,
              "haptic pulse queued and consumed cleanly");
        CHECK(app.sim().combat().consume_haptics().empty(), "haptic queue empty after consume");

        std::filesystem::remove_all(tmp_dir, ec);
    }
    std::printf("[PASS] Persistent UserSettings, SettingsMenu UI, & OpenXR haptic queue verified\n");

    std::printf("\nALL PHASE 5 ROBUSTNESS & STRESS CHECKS PASSED!\n");
    return 0;
}
