#include "game/overworld_app.h"
#include "core/localization.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>

namespace im {

bool OverworldApp::load_assets(const OperaVfs& vfs, bool start_in_overworld) {
    vfs_ = &vfs;
    if (!world_.load(vfs)) return false;
    if (!movers_b3d_.load(vfs)) return false;
    if (!cel_bank_.load(vfs)) return false;
    if (!floor_.load(vfs)) return false;
    if (!sprites_.load(vfs)) return false;
    if (!radar_.load(vfs, world_.min_x, world_.max_x, world_.min_y, world_.max_y)) return false;

    if (!hud_.load_assets(vfs)) {
        IM_LOGW("OverworldApp: HUD fonts loaded partially");
    }
    frontend_.load_assets(vfs);
    doasys_.load_assets(vfs);
    audio_.load_sfx_bank(vfs);

    sim_.set_audio(&audio_);
    sim_.init(world_, movers_b3d_, floor_, radar_, 1);
    shell_.refresh_save_slots();
    shell_.set_mode(start_in_overworld ? ShellMode::Overworld : ShellMode::TitleMenu);
    shell_.set_in_active_game(start_in_overworld);

    sim_accum_ = 0.0;
    assets_loaded_ = true;
    IM_LOGI("OverworldApp: all Phase 1-3 disc assets loaded cleanly.");
    return true;
}

bool OverworldApp::init_gpu(VkContext& vk) {
    if (!assets_loaded_) return false;
    if (!renderer_.init(vk, world_, cel_bank_, floor_, sprites_)) return false;
    if (!hud_.init_gpu(vk)) return false;
    if (!frontend_.init_gpu(vk)) return false;
    gpu_ready_ = true;
    return true;
}

void OverworldApp::shutdown_gpu(VkContext& vk) {
    audio_.stop_device();
    if (gpu_ready_) {
        frontend_.shutdown_gpu(vk);
        hud_.shutdown_gpu(vk);
        renderer_.shutdown(vk);
        gpu_ready_ = false;
    }
}

void OverworldApp::start_new_jump(int mode, bool play_opening_film) {
    sim_.init(world_, movers_b3d_, floor_, radar_, static_cast<uint32_t>(sim_.tick_count() + 1), mode);
    GameShell::begin_jump(sim_.save());
    shell_.set_in_active_game(true);
    if (play_opening_film && vfs_) {
        play_film(GameShell::film_vfs_path(1), -1, ShellMode::Overworld);  // Opening.strm
    } else {
        shell_.set_mode(ShellMode::Overworld);
    }
}

void OverworldApp::enter_doasys_spire() {
    doasys_.enter_spire(sim_.save(), sim_.rng());
    shell_.set_mode(ShellMode::DoasysSpire);
    audio_.set_spire_synth(SpireSynthKind::HealingSpire, 0.45f);
    audio_.play_sfx(SFX_TUBE_RING, 0.8f);
}

void OverworldApp::play_film(const std::string& vfs_path, int64_t seek_marker, ShellMode return_mode) {
    if (!vfs_) return;
    film_return_mode_ = return_mode;
    audio_.stop_music();
    audio_.clear_stream_queue();
    audio_.set_spire_synth(SpireSynthKind::None, 0.0f);
    if (film_.open(*vfs_, vfs_path, seek_marker, false)) {
        shell_.set_mode(ShellMode::FilmTheater);
    } else {
        shell_.set_mode(return_mode);
    }
}

void OverworldApp::handle_frontend_input(const FrontendInput& fe) {
    ShellMode m = shell_.mode();

    if (m == ShellMode::FilmTheater) {
        if (fe.confirm || fe.back) {
            film_.close();
            audio_.clear_stream_queue();
            shell_.set_mode(film_return_mode_);
        }
        return;
    }

    if (m == ShellMode::TitleMenu) {
        if (fe.watch_intro && vfs_) {
            play_film(GameShell::film_vfs_path(1), -1, ShellMode::TitleMenu);
            return;
        }
        if (fe.up) shell_.set_menu_cursor((shell_.menu_cursor() + 5) % 6);
        if (fe.down) shell_.set_menu_cursor((shell_.menu_cursor() + 1) % 6);
        if (fe.confirm) {
            switch (shell_.menu_cursor()) {
                case 0:  // New Jump
                    start_new_jump(0, false);
                    break;
                case 1:  // Resume
                    if (shell_.in_active_game()) {
                        sim_.save().enter_perfect(0);
                        shell_.set_mode(ShellMode::Overworld);
                    }
                    break;
                case 2:  // Save...
                    if (shell_.in_active_game()) {
                        shell_.refresh_save_slots();
                        shell_.set_save_browser_is_saving(true);
                        shell_.set_menu_cursor(0);
                        shell_.set_mode(ShellMode::SaveLoadMenu);
                    }
                    break;
                case 3:  // Load...
                    if (shell_.any_save_exists()) {
                        shell_.refresh_save_slots();
                        shell_.set_save_browser_is_saving(false);
                        shell_.set_menu_cursor(0);
                        shell_.set_mode(ShellMode::SaveLoadMenu);
                    }
                    break;
                case 4:  // Practice
                    if (shell_.practice_unlocked()) {
                        start_new_jump(2, false);
                    }
                    break;
                case 5:  // Language toggle (English / Original)
                    Localization::instance().toggle_language();
                    break;
                default:
                    break;
            }
        }
        return;
    }

    if (m == ShellMode::SaveLoadMenu) {
        if (fe.back) {
            shell_.set_menu_cursor(0);
            shell_.set_mode(ShellMode::TitleMenu);
            return;
        }
        if (fe.up) shell_.set_menu_cursor((shell_.menu_cursor() + GameShell::kSaveSlotCount - 1) % GameShell::kSaveSlotCount);
        if (fe.down) shell_.set_menu_cursor((shell_.menu_cursor() + 1) % GameShell::kSaveSlotCount);
        if (fe.confirm) {
            int slot = shell_.menu_cursor() + 1;
            if (shell_.save_browser_is_saving()) {
                shell_.save_to_slot(slot, sim_.save());
                shell_.set_menu_cursor(1);
                shell_.set_mode(ShellMode::TitleMenu);
            } else {
                SaveState loaded;
                if (shell_.load_from_slot(slot, loaded)) {
                    sim_.save() = loaded;
                    sim_.save().enter_perfect(0);
                    shell_.set_in_active_game(true);
                    shell_.set_mode(ShellMode::Overworld);
                }
            }
        }
        return;
    }

    if (m == ShellMode::StatsScreen) {
        if (fe.next_page || fe.up || fe.down) {
            shell_.set_stats_page(shell_.stats_page() ^ 1);
        } else if (fe.confirm || fe.back) {
            // Pick next story interlude via exact 0x12a0 chooser (if dead or returning from jump)
            int film_idx = GameShell::choose_next_interlude(sim_.save(), sim_.rng());
            if (vfs_ && GameShell::film_exists_on_retail_disc(film_idx)) {
                play_film(GameShell::film_vfs_path(film_idx), -1, ShellMode::TitleMenu);
            } else {
                shell_.set_menu_cursor(1);
                shell_.set_mode(ShellMode::TitleMenu);
            }
        }
        return;
    }

    if (m == ShellMode::DoasysSpire) {
        if (fe.back) {
            if (doasys_.in_conversation()) {
                doasys_.end_conversation();
                audio_.clear_stream_queue();
            } else {
                doasys_.exit_spire();
                audio_.set_spire_synth(SpireSynthKind::None, 0.0f);
                // Step slightly south of the central spire so we don't immediately re-trigger
                sim_.teleport_player(0.0f, -48.0f, 270.0f);
                shell_.set_mode(ShellMode::Overworld);
            }
            return;
        }
        if (!doasys_.in_conversation()) {
            if (vfs_ && fe.quick_num >= 1 && fe.quick_num <= 3) {
                int rank = 12 + fe.quick_num;  // 13=video, 14=crowdA, 15=crowdB
                int cid = doasys_.rank_to_character(rank);
                if (cid != 0xff) {
                    doasys_.start_conversation(*vfs_, cid, sim_.rng(), &audio_, true);
                }
            } else if (vfs_ && fe.confirm) {
                int cid = doasys_.rank_to_character(14);  // default to crowd A talking head
                if (cid != 0xff) doasys_.start_conversation(*vfs_, cid, sim_.rng(), &audio_, true);
            }
        } else {
            if (fe.up) doasys_.set_menu_cursor(doasys_.menu_cursor() - 1);
            if (fe.down) doasys_.set_menu_cursor(doasys_.menu_cursor() + 1);
            if (fe.confirm && vfs_) {
                std::string boss_film;
                uint32_t boss_seek = 0;
                doasys_.select_menu_entry(*vfs_, doasys_.menu_cursor(), &audio_, boss_film, boss_seek);
                if (!boss_film.empty()) {
                    play_film(boss_film, static_cast<int64_t>(boss_seek), ShellMode::DoasysSpire);
                }
            }
        }
    }
}

void OverworldApp::update_ambient_audio() {
    audio_.set_music_enabled(sim_.save().music_on());
    ShellMode m = shell_.mode();
    if (m == ShellMode::TitleMenu || m == ShellMode::SaveLoadMenu || m == ShellMode::StatsScreen) {
        audio_.set_spire_synth(SpireSynthKind::None, 0.0f);
        if (vfs_ && sim_.save().music_on()) {
            audio_.play_music(*vfs_, "Perfect/Music/Menu.music", true);
        }
    } else if (m == ShellMode::Overworld) {
        // Gentle procedural spire synth when approaching central DOAsys Spire (0, 0)
        float dist_spire = std::hypot(sim_.player_x(), sim_.player_y());
        if (dist_spire < 120.0f) {
            float intensity = std::clamp(1.0f - dist_spire / 120.0f, 0.0f, 1.0f) * 0.45f;
            audio_.set_spire_synth(SpireSynthKind::GoodSpire, intensity);
        } else {
            audio_.set_spire_synth(SpireSynthKind::None, 0.0f);
        }
    }
}

float OverworldApp::update(float dt_sec, const PlayerInput& input, const FrontendInput& fe_in) {
    if (!assets_loaded_) return 0.0f;
    dt_sec = std::clamp(dt_sec, 0.0f, 0.1f);
    audio_.pump_device();
    update_ambient_audio();

    if (shell_.mode() != ShellMode::Overworld) {
        handle_frontend_input(fe_in);
        if (shell_.mode() == ShellMode::FilmTheater) {
            film_.update(dt_sec, &audio_);
            if (film_.is_finished()) {
                film_.close();
                audio_.clear_stream_queue();
                shell_.set_mode(film_return_mode_);
            }
        } else if (shell_.mode() == ShellMode::DoasysSpire) {
            doasys_.tick_spire(sim_.save(), dt_sec, sim_.rng());
        }
        return 0.0f;
    }

    // Overworld mode: step fixed-60 Hz simulation
    sim_accum_ += static_cast<double>(dt_sec);
    PlayerInput step_in = input;
    int steps = 0;
    while (sim_accum_ >= static_cast<double>(WorldSim::kTickDt) && steps < 6) {
        sim_.step_tick(step_in, floor_, radar_);
        step_in.snap_yaw_deg = 0.0f;
        step_in.fire_pressed = false;
        step_in.cycle_weapon_next = false;
        step_in.cycle_weapon_prev = false;
        step_in.select_slot = -1;
        step_in.toggle_map = false;
        step_in.toggle_pause = false;
        step_in.menu_up = false;
        step_in.menu_down = false;
        step_in.menu_select = false;
        sim_accum_ -= static_cast<double>(WorldSim::kTickDt);
        ++steps;
    }

    // Check DOAsys Spire central entry (|x| < 18 && |y| < 18)
    if (std::abs(sim_.player_x()) < 18.0f && std::abs(sim_.player_y()) < 18.0f) {
        enter_doasys_spire();
        return 0.0f;
    }

    // Check Return to Lab or Crash / Game Over -> Shell end_jump -> StatsScreen
    if (sim_.return_to_lab_requested() || sim_.is_game_over()) {
        uint32_t mask = sim_.is_game_over() ? sim_.rng().bits(6) : 0u;
        GameShell::end_jump(sim_.save(), mask, sim_.rng());
        sim_.clear_transition_flags();
        shell_.set_stats_page(0);
        shell_.set_mode(ShellMode::StatsScreen);
        return 0.0f;
    }

    return static_cast<float>(std::clamp(sim_accum_ / static_cast<double>(WorldSim::kTickDt), 0.0, 1.0));
}

}  // namespace im
