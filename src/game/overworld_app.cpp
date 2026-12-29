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
    shell_.load_settings();
    Localization::instance().set_language(static_cast<Language>(shell_.settings().language_mode));
    audio_.set_master_volume(shell_.settings().master_volume);

    // Load optional 3D rigged character models (char_00.im3d .. char_18.im3d) from local models directory
    {
        const std::filesystem::path candidates[] = {
            shell_.save_dir() / "models",
            shell_.save_dir().parent_path() / "models",
            std::filesystem::path("build/models"),
            std::filesystem::path("models"),
            std::filesystem::path("/sdcard/Android/data/org.immercenary.vr/files/models"),
        };
        for (const auto& dir : candidates) {
            if (char_models_.load_from_directory(dir) > 0) break;
        }
    }
    shell_.set_mode(start_in_overworld ? ShellMode::Overworld : ShellMode::TitleMenu);
    shell_.set_in_active_game(start_in_overworld);

    sim_accum_ = 0.0;
    assets_loaded_ = true;
    IM_LOGI("OverworldApp: all Phase 1-3 disc assets loaded cleanly.");
    return true;
}

bool OverworldApp::init_gpu(VkContext& vk) {
    if (!assets_loaded_) return false;
    if (!renderer_.init(vk, active_world(), active_cel_bank(), floor_, sprites_)) return false;
    renderer_.load_character_models(vk, char_models_);
    if (!hud_.init_gpu(vk)) return false;
    if (!frontend_.init_gpu(vk)) return false;
    gpu_ready_ = true;
    geometry_dirty_ = false;
    return true;
}

void OverworldApp::sync_gpu_world(VkContext& vk) {
    if (!gpu_ready_ || !geometry_dirty_) return;
    const RgbaImage* override_floor = encounters_.uses_instanced_arena() ? encounters_.arena_floor_tex() : nullptr;
    const std::vector<RgbaImage>* arena_props =
        (encounters_.uses_instanced_arena() && !encounters_.arena_prop_frames().empty())
            ? &encounters_.arena_prop_frames()
            : nullptr;
    const bool use_stadium_cloud = encounters_.is_loki_stadium();
    renderer_.reload_world_geometry(vk, active_world(), active_cel_bank(), floor_, override_floor,
                                    use_stadium_cloud, arena_props);
    geometry_dirty_ = false;
}

const WorldB3D& OverworldApp::active_world() const {
    if (encounters_.is_active() && encounters_.uses_instanced_arena()) {
        return encounters_.arena_b3d();
    }
    if (final_encounter_.is_active()) {
        return final_encounter_.p1e_world();
    }
    return world_;
}

const WorldCelBank& OverworldApp::active_cel_bank() const {
    if (encounters_.is_active() && encounters_.uses_instanced_arena()) {
        return encounters_.arena_cels();
    }
    return cel_bank_;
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

bool OverworldApp::enter_boss_encounter(int cid) {
    if (!vfs_) return false;
    if (!encounters_.start_encounter(cid, *vfs_, sim_, radar_, world_)) {
        return false;
    }
    shell_.set_mode(ShellMode::BossEncounter);
    boss_intro_cid_ = cid;
    boss_intro_timer_ = 3.6f;
    if (encounters_.uses_instanced_arena()) {
        geometry_dirty_ = true;
    }
    return true;
}

bool OverworldApp::enter_final_encounter(bool use_random_start_pos, int forced_form_cid) {
    if (!vfs_) return false;
    if (!final_encounter_.start(*vfs_, sim_, radar_, use_random_start_pos, forced_form_cid)) {
        return false;
    }
    shell_.set_mode(ShellMode::FinalEncounter);
    boss_intro_cid_ = final_encounter_.form_cid();
    boss_intro_timer_ = 3.6f;
    geometry_dirty_ = true;
    return true;
}

bool OverworldApp::start_boss_rush_entry(int index_0_to_11) {
    if (!vfs_ || index_0_to_11 < 0 || index_0_to_11 >= 12) return false;
    // Equip a balanced, fun arena combat loadout so players can jump right into any boss fight
    sim_.init(world_, movers_b3d_, floor_, radar_, static_cast<uint32_t>(sim_.tick_count() + 101), 0);
    auto& sv = sim_.save();
    sv.d = sv.dmax = 88 << 16;
    sv.o = sv.omax = 88 << 16;
    sv.a = sv.amax = 80 << 16;
    sv.set_rank(index_0_to_11 >= 9 ? 2 : 12);
    for (int w = 1; w <= 12; ++w) {
        sv.add_ammo(w);
        sv.add_ammo(w);
        sv.mark_discovered_weapon(w);
    }
    sv.set_slot_weapon(0, WPN_HEX);
    sv.set_slot_weapon(1, WPN_ICE);
    sv.set_slot_weapon(2, WPN_DEFAULT13);
    sim_.set_active_weapon_slot(2);
    GameShell::begin_jump(sv);
    shell_.set_in_active_game(true);

    if (index_0_to_11 < 9) {
        int cid = 6 + index_0_to_11;  // Medusa (6) .. Loki (14)
        return enter_boss_encounter(cid);
    }
    int p1_cid = FinalEncounter::kCidMale + (index_0_to_11 - 9);  // 16, 17, 18
    return enter_final_encounter(false, p1_cid);
}

void OverworldApp::play_film(const std::string& vfs_path, int64_t seek_marker, ShellMode return_mode) {
    if (!vfs_) return;
    queued_next_film_.clear();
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

void OverworldApp::play_film_chain(const std::string& first_vfs_path, const std::string& next_vfs_path,
                                   ShellMode final_return_mode) {
    if (!vfs_) return;
    queued_next_film_ = next_vfs_path;
    queued_return_mode_ = final_return_mode;
    film_return_mode_ = final_return_mode;
    audio_.stop_music();
    audio_.clear_stream_queue();
    audio_.set_spire_synth(SpireSynthKind::None, 0.0f);
    if (film_.open(*vfs_, first_vfs_path, -1, false)) {
        shell_.set_mode(ShellMode::FilmTheater);
    } else if (!next_vfs_path.empty() && film_.open(*vfs_, next_vfs_path, -1, false)) {
        queued_next_film_.clear();
        shell_.set_mode(ShellMode::FilmTheater);
    } else {
        queued_next_film_.clear();
        shell_.set_mode(final_return_mode);
    }
}

void OverworldApp::handle_frontend_input(const FrontendInput& fe) {
    ShellMode m = shell_.mode();

    if (m == ShellMode::FilmTheater) {
        if (fe.confirm || fe.back) {
            film_.close();
            audio_.clear_stream_queue();
            if (!queued_next_film_.empty() && vfs_) {
                std::string nxt = queued_next_film_;
                queued_next_film_.clear();
                play_film(nxt, -1, queued_return_mode_);
            } else {
                shell_.set_mode(film_return_mode_);
            }
        }
        return;
    }

    if (m == ShellMode::TitleMenu) {
        if (fe.watch_intro && vfs_) {
            play_film(GameShell::film_vfs_path(1), -1, ShellMode::TitleMenu);
            return;
        }
        if (fe.up) shell_.set_menu_cursor((shell_.menu_cursor() + 7) % 8);
        if (fe.down) shell_.set_menu_cursor((shell_.menu_cursor() + 1) % 8);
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
                case 5:  // Boss Rush / Arena Practice selector
                    shell_.set_menu_cursor(0);
                    shell_.set_mode(ShellMode::BossRushMenu);
                    break;
                case 6:  // VR & Visual Settings submenu
                    shell_.set_menu_cursor(0);
                    shell_.set_mode(ShellMode::SettingsMenu);
                    break;
                case 7:  // Optional 120 FPS High-Refresh Mode quick toggle
                    shell_.toggle_high_refresh_120hz();
                    break;
                default:
                    break;
            }
        }
        return;
    }

    if (m == ShellMode::BossRushMenu) {
        if (fe.back) {
            shell_.set_menu_cursor(5);
            shell_.set_mode(ShellMode::TitleMenu);
            return;
        }
        if (fe.up) shell_.set_menu_cursor((shell_.menu_cursor() + 11) % 12);
        if (fe.down) shell_.set_menu_cursor((shell_.menu_cursor() + 1) % 12);
        if (fe.confirm) {
            start_boss_rush_entry(shell_.menu_cursor());
        }
        return;
    }

    if (m == ShellMode::SettingsMenu) {
        if (fe.back) {
            shell_.save_settings();
            shell_.set_menu_cursor(6);
            shell_.set_mode(ShellMode::TitleMenu);
            return;
        }
        if (fe.up) {
            shell_.set_menu_cursor((shell_.menu_cursor() + UserSettings::kRowCount - 1) % UserSettings::kRowCount);
        }
        if (fe.down) {
            shell_.set_menu_cursor((shell_.menu_cursor() + 1) % UserSettings::kRowCount);
        }
        if (fe.confirm) {
            shell_.settings().cycle_row(shell_.menu_cursor(), 1);
            Localization::instance().set_language(static_cast<Language>(shell_.settings().language_mode));
            audio_.set_master_volume(shell_.settings().master_volume);
            shell_.save_settings();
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

WorldRenderOptions OverworldApp::build_render_options(const glm::vec3& cam_forward_m) const {
    WorldRenderOptions opts{};
    const auto& cfg = shell_.settings();
    opts.visual_style = cfg.visual_style;
    opts.dynamic_lighting = cfg.dynamic_lighting;
    opts.wrist_flashlight = cfg.wrist_flashlight;
    opts.ambient_particles = cfg.ambient_particles;
    opts.crisp_textures = cfg.crisp_textures;
    opts.sky_time_mode = cfg.sky_time_mode;
    opts.character_mode = cfg.character_mode;
    opts.damage_popups = cfg.damage_popups;
    opts.muzzle_flash_01 = muzzle_flash_01_;
    opts.recoil_01 = recoil_01_;
    opts.cam_forward_m = cam_forward_m;
    if (shell_.mode() == ShellMode::BossEncounter && encounters_.is_active()) {
        opts.active_boss_cid = encounters_.active_cid();
    } else if (shell_.mode() == ShellMode::FinalEncounter && final_encounter_.is_active()) {
        opts.active_boss_cid = final_encounter_.form_cid();
    } else {
        opts.active_boss_cid = -1;
    }
    return opts;
}

HudExtraState OverworldApp::build_hud_extra() const {
    HudExtraState ex{};
    const auto& cfg = shell_.settings();
    ex.boss_intro_cid = boss_intro_cid_;
    ex.boss_intro_timer = boss_intro_timer_;
    ex.show_perf_hud = cfg.perf_hud;
    ex.fps = smooth_fps_;
    ex.frame_ms = smooth_frame_ms_;
    ex.active_lights = renderer_.last_light_count();
    ex.visual_style = static_cast<int>(cfg.visual_style);
    ex.binaural_3d = cfg.binaural_3d_audio;
    return ex;
}

void OverworldApp::update_ambient_audio() {
    const auto& cfg = shell_.settings();
    audio_.set_music_enabled(sim_.save().music_on());
    audio_.set_master_volume(cfg.master_volume);
    audio_.set_binaural_3d_enabled(cfg.binaural_3d_audio);
    ShellMode m = shell_.mode();
    audio_.set_reverb_environment(m == ShellMode::BossEncounter || m == ShellMode::FinalEncounter);
    const bool proc_audio = cfg.procedural_world_audio;
    if (proc_audio && is_3d_gameplay_mode(m)) {
        audio_.set_world_ambience(0.42f, m != ShellMode::Overworld);
    } else {
        audio_.set_world_ambience(0.0f, false);
    }
    if (m == ShellMode::TitleMenu || m == ShellMode::SaveLoadMenu ||
        m == ShellMode::SettingsMenu || m == ShellMode::BossRushMenu || m == ShellMode::StatsScreen) {
        audio_.set_spire_synth(SpireSynthKind::None, 0.0f);
        if (vfs_ && sim_.save().music_on()) {
            audio_.play_music(*vfs_, "Perfect/Music/Menu.music", true);
        }
    } else if (m == ShellMode::BossEncounter || m == ShellMode::FinalEncounter) {
        // High-energy retail soundtrack during Lieutenant Boss & Perfect One battles
        if (vfs_ && sim_.save().music_on()) {
            audio_.play_music(*vfs_, "Perfect/Music/Intro.music", true);
        }
        if (m == ShellMode::FinalEncounter) {
            audio_.set_spire_synth(SpireSynthKind::BadSpire, 0.30f);
        } else {
            audio_.set_spire_synth(SpireSynthKind::None, 0.0f);
        }
    } else if (m == ShellMode::Overworld) {
        audio_.stop_music();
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
    if (dt_sec > 1e-4f) {
        float inst_ms = dt_sec * 1000.0f;
        smooth_frame_ms_ = smooth_frame_ms_ * 0.90f + inst_ms * 0.10f;
        smooth_fps_ = (smooth_frame_ms_ > 0.1f) ? (1000.0f / smooth_frame_ms_) : 60.0f;
    }
    if (boss_intro_timer_ > 0.0f) {
        boss_intro_timer_ = std::max(0.0f, boss_intro_timer_ - dt_sec);
    }
    sim_.set_practice_modifiers(shell_.settings().god_mode, shell_.settings().infinite_ammo);
    audio_.pump_device();
    update_ambient_audio();

    if (!is_3d_gameplay_mode(shell_.mode())) {
        handle_frontend_input(fe_in);
        if (shell_.mode() == ShellMode::FilmTheater) {
            film_.update(dt_sec, &audio_);
            if (film_.is_finished()) {
                film_.close();
                audio_.clear_stream_queue();
                if (!queued_next_film_.empty() && vfs_) {
                    std::string nxt = queued_next_film_;
                    queued_next_film_.clear();
                    play_film(nxt, -1, queued_return_mode_);
                } else {
                    shell_.set_mode(film_return_mode_);
                }
            }
        } else if (shell_.mode() == ShellMode::DoasysSpire) {
            doasys_.tick_spire(sim_.save(), dt_sec, sim_.rng());
        }
        return 0.0f;
    }

    // Decay visual muzzle flash & VR cyber-arm recoil smoothly
    muzzle_flash_01_ = std::max(0.0f, muzzle_flash_01_ - dt_sec * 9.5f);
    recoil_01_ = std::max(0.0f, recoil_01_ - dt_sec * 6.5f);
    if (input.fire_pressed) {
        muzzle_flash_01_ = 1.0f;
        recoil_01_ = 1.0f;
    }

    // 3D Gameplay mode (Overworld / BossEncounter / FinalEncounter): step fixed-60 Hz simulation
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

        // Per-tick boss or final encounter AI & outcome checks
        if (shell_.mode() == ShellMode::BossEncounter && encounters_.is_active()) {
            EncounterOutcome out = encounters_.step_tick(sim_, radar_);
            if (out != EncounterOutcome::Active) {
                const bool was_instanced = encounters_.uses_instanced_arena();
                const int defeated_cid = encounters_.active_cid();
                encounters_.finish_encounter(out, sim_, radar_, world_, movers_b3d_);
                if (was_instanced) geometry_dirty_ = true;

                if (out == EncounterOutcome::PlayerDied) {
                    uint32_t mask = sim_.rng().bits(6);
                    GameShell::end_jump(sim_.save(), mask, sim_.rng());
                    sim_.clear_transition_flags();
                    shell_.set_stats_page(0);
                    shell_.set_mode(ShellMode::StatsScreen);
                    return 0.0f;
                }
                // Exact launchme rule: defeating Loki (cid 14 -> (flags & 0xff8) == 0) launches p1e!
                if (out == EncounterOutcome::Victory &&
                    (defeated_cid == 14 || (sim_.save().flags & 0xff8u) == 0)) {
                    if (enter_final_encounter(true)) {
                        return 0.0f;
                    }
                }
                sim_.clear_transition_flags();
                shell_.set_mode(ShellMode::Overworld);
                return 0.0f;
            }
        } else if (shell_.mode() == ShellMode::FinalEncounter && final_encounter_.is_active()) {
            FinalEncounterOutcome out = final_encounter_.step_tick(sim_, radar_);
            if (out != FinalEncounterOutcome::Active) {
                const uint8_t eid = final_encounter_.ending_id();
                final_encounter_.finish(out, sim_, radar_, world_, movers_b3d_);
                geometry_dirty_ = true;
                sim_.clear_transition_flags();

                if (out == FinalEncounterOutcome::Victory) {
                    // Exact CinepakSubroutine 0x00000e9c ending chain:
                    //   P1{Male,Female,Robot}Death.strm -> GameWin.strm -> StatsScreen!
                    GameShell::end_jump(sim_.save(), 0u, sim_.rng());
                    play_film_chain(FinalEncounter::death_film_vfs_path(eid),
                                    GameShell::film_vfs_path(38),  // GameWin.strm
                                    ShellMode::StatsScreen);
                } else if (out == FinalEncounterOutcome::PlayerDied) {
                    GameShell::end_jump(sim_.save(), sim_.rng().bits(6), sim_.rng());
                    play_film(GameShell::film_vfs_path(39), -1, ShellMode::StatsScreen);  // DeathScene.strm
                } else {
                    shell_.set_mode(ShellMode::TitleMenu);
                }
                return 0.0f;
            }
        }
    }

    if (shell_.mode() == ShellMode::Overworld) {
        // Check DOAsys Spire central entry (|x| < 18 && |y| < 18)
        if (std::abs(sim_.player_x()) < 18.0f && std::abs(sim_.player_y()) < 18.0f) {
            enter_doasys_spire();
            return 0.0f;
        }

        // Check SetHomeBoxes (0x0226f0) / fn_0223ec overworld boss encounter trigger
        int trig_cid = RadarMaps::check_encounter_trigger(sim_.player_x(), sim_.player_y(), sim_.save().flags);
        if (trig_cid >= 6 && trig_cid <= 14) {
            if (enter_boss_encounter(trig_cid)) {
                return 0.0f;
            }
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
    }

    // Procedural pavement footsteps & lake wading splashes
    if (shell_.settings().procedural_world_audio) {
        float cx = sim_.player_x();
        float cy = sim_.player_y();
        if (!step_pos_init_) {
            prev_step_x_ = cx;
            prev_step_y_ = cy;
            step_pos_init_ = true;
        } else {
            float d = std::hypot(cx - prev_step_x_, cy - prev_step_y_);
            prev_step_x_ = cx;
            prev_step_y_ = cy;
            if (d < 40.0f) {  // ignore teleports
                step_dist_accum_ += d;
                const bool in_lake = (!sim_.in_encounter() && !sim_.is_final_encounter() &&
                                      floor_.tile_at_world(cx, cy) == 9);
                const float stride = in_lake ? 12.0f : 15.0f;
                if (step_dist_accum_ >= stride) {
                    step_dist_accum_ = std::fmod(step_dist_accum_, stride);
                    audio_.play_footstep(in_lake, next_left_foot_);
                    next_left_foot_ = !next_left_foot_;
                }
            }
        }
    }

    return static_cast<float>(std::clamp(sim_accum_ / static_cast<double>(WorldSim::kTickDt), 0.0, 1.0));
}

}  // namespace im
