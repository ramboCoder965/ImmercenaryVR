#include "game/final_encounter.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace im {

namespace {

inline int32_t rd_i32_be(const uint8_t* p) {
    uint32_t u = (static_cast<uint32_t>(p[0]) << 24) |
                 (static_cast<uint32_t>(p[1]) << 16) |
                 (static_cast<uint32_t>(p[2]) << 8) |
                 static_cast<uint32_t>(p[3]);
    return static_cast<int32_t>(u);
}

float oct_dist_f(float ax, float ay, float bx, float by) {
    float dx = std::abs(ax - bx);
    float dy = std::abs(ay - by);
    return (dx < dy) ? (dy + dx * 0.5f) : (dx + dy * 0.5f);
}

}  // namespace

int FinalEncounter::choose_perfect_one_form(const SaveState& save, Rand3DO& rng) {
    // Exact port of p1e 0x000052a4 (docs/20 §6):
    //   iVar3 = [state + 0x0c] = earned Defense (dmax)  -> 0x11 (PerfectFemale)
    //   iVar2 = [state + 0x10] = earned Offense (omax)  -> 0x10 (PerfectMale)
    //   iVar4 = [state + 0x14] = earned Agility (amax)  -> 0x12 (PerfectRobot)
    const int32_t d = save.dmax;
    const int32_t o = save.omax;
    const int32_t a = save.amax;

    if (d > o && d > a) return kCidFemale;
    if (o > d && o > a) return kCidMale;
    if (a > d && a > o) return kCidRobot;

    // Three-way tie
    if (d == o && o == a) {
        return kCidMale + static_cast<int>(rng.below(3));
    }
    // Two-way ties matching exact 0x0052a4 coin flips
    if (d == o) {
        return (rng.below(2) == 0) ? kCidMale : kCidFemale;
    }
    if (o == a) {
        return (rng.below(2) != 0) ? kCidMale : kCidRobot;
    }
    // d == a
    return (rng.below(2) != 0) ? kCidFemale : kCidRobot;
}

uint8_t FinalEncounter::ending_id_for_form(int cid) {
    // Exact 0x0161b4 mapping
    if (cid == kCidMale) return 0;
    if (cid == kCidFemale) return 1;
    return 2;
}

std::string FinalEncounter::death_film_vfs_path(uint8_t ending_id) {
    // Exact CinepakSubroutine 0x00000e9c dispatch
    switch (ending_id & 0x7fu) {
        case 1:  return "Perfect/Film/P1FemaleDeath.strm";
        case 2:  return "Perfect/Film/P1RobotDeath.strm";
        case 0:
        default: return "Perfect/Film/P1MaleDeath.strm";
    }
}

const char* FinalEncounter::form_name(int cid) {
    switch (cid) {
        case kCidMale:   return "Perfect One (Male)";
        case kCidFemale: return "Perfect One (Female)";
        case kCidRobot:  return "Perfect One (Robot)";
        default:         return "Perfect One";
    }
}

bool FinalEncounter::start(const OperaVfs& vfs, WorldSim& sim, RadarMaps& radar,
                           bool use_random_start_pos, int forced_form_cid) {
    if (!p1e_world_loaded_) {
        if (!p1e_world_.load(vfs, "Perfect/P1EncWorld.B3D")) {
            IM_LOGE("FinalEncounter: failed to load Perfect/P1EncWorld.B3D");
            return false;
        }
        p1e_world_loaded_ = true;
    }

    // EnterPerfect (0x01c45c): restore current DOA to earned max before final battle (p1e main 0x1630c)
    sim.save().enter_perfect(0);

    // Choose Perfect One form from player's highest earned stat (0x0052a4), or forced form in Boss Rush
    if (forced_form_cid >= kCidMale && forced_form_cid <= kCidRobot) {
        form_cid_ = forced_form_cid;
    } else {
        form_cid_ = choose_perfect_one_form(sim.save(), sim.rng());
    }
    active_ = true;
    stage_ = PerfectOneStage::Approach;
    start_tick_ = sim.tick_count();
    victory_delay_ticks_ = 0;
    female_melt_state_ = 0;
    female_melt_timer_ = 0;
    robot_flip_tick_ = -1;

    // Switch collision/radar to P1ENearHUD.Maps + P1EFarHUD.Maps (no encounter sites!)
    radar.set_mode(RadarMapMode::FinalEncounterP1E);
    sim.set_world_bounds(p1e_world_.min_x, p1e_world_.max_x, p1e_world_.min_y, p1e_world_.max_y);
    sim.set_in_encounter(true);
    sim.set_final_encounter(true);
    sim.combat().reset();
    sim.movers().clear();

    // Pick player starting position from Perfect/StartPositions.dat (p1e 0x004c38: RandomBelow(16))
    float start_x = 0.0f;
    float start_y = -200.0f;
    float start_yaw = 90.0f;
    if (use_random_start_pos) {
        std::vector<uint8_t> sp_buf;
        if (vfs.read_file("Perfect/StartPositions.dat", sp_buf) && sp_buf.size() >= 16 * 8) {
            uint32_t idx = sim.rng().below(16);
            int32_t sx = rd_i32_be(sp_buf.data() + idx * 8);
            int32_t sy = rd_i32_be(sp_buf.data() + idx * 8 + 4);
            radar.look_from(sx, sy);
            if (radar.inside_world(sx, sy) && (radar.probe_at(sx, sy) & 1)) {
                start_x = static_cast<float>(sx);
                start_y = static_cast<float>(sy);
                start_yaw = static_cast<float>(sim.rng().below(4) * 90u);
            }
        }
    }
    sim.teleport_player(start_x, start_y, start_yaw);
    radar.look_from(static_cast<int32_t>(start_x), static_cast<int32_t>(start_y));

    // Spawn the Perfect One at (0, 0) (central spire plaza, rank 1, 128/128/128 DOA)
    boss_mover_idx_ = sim.spawn_boss_mover(form_cid_, 1, 0.0f, 0.0f, 0.0f);
    if (boss_mover_idx_ >= 0 && static_cast<size_t>(boss_mover_idx_) < sim.movers().size()) {
        auto& p1 = sim.movers()[static_cast<size_t>(boss_mover_idx_)];
        p1.d = p1.dmax = SaveState::kMaxStatF16;  // 128.0
        p1.o = p1.omax = SaveState::kMaxStatF16;  // 128.0
        p1.a = p1.amax = SaveState::kMaxStatF16;  // 128.0
        p1.gait = 0;  // waits at spire until player approaches within 128u (fn_01b9d8)
        p1.boss_phase = 0;
        p1.alarmed = false;
    }

    char msg[96];
    std::snprintf(msg, sizeof(msg), "FINAL ENCOUNTER: %s", form_name(form_cid_));
    sim.combat().post_banner(sim.save(), msg, true, sim.tick_count(), 300);

    if (sim.audio()) {
        sim.audio()->play_sfx(SFX_LOCK_ON, 1.0f);
        sim.audio()->set_spire_synth(SpireSynthKind::BadSpire, 0.45f);
    }

    IM_LOGI("FinalEncounter(p1e): started vs %s (cid=%d, ending=%u) player=(%.0f, %.0f)",
            form_name(form_cid_), form_cid_, static_cast<unsigned>(ending_id()), start_x, start_y);
    return true;
}

void FinalEncounter::step_form_ai(MoverState& boss, WorldSim& sim) {
    if (boss.crashed || boss.stunned || boss.frozen) return;
    const uint64_t now = sim.tick_count();
    float bx = static_cast<float>(boss.x) / 65536.0f;
    float by = static_cast<float>(boss.y) / 65536.0f;
    float px = sim.player_x();
    float py = sim.player_y();
    float pz = sim.player_eye_z();

    boss.alarmed = true;
    boss.invulnerable = false;
    boss.special_anim_active = false;
    boss.ground_offset = 0.0f;

    if (form_cid_ == kCidMale) {
        // PerfectMale (Offense form): relentless crab-rush & high-volume offensive volleys
        boss.gait = 3;
        boss.special_anim_active = ((now / 90) % 3 == 0);  // periodic pmale.crab rush
        if (now >= boss.boss_ability_tick) {
            boss.boss_ability_tick = now + 75;
            sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
            sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px + 8.0f, py - 8.0f, pz);
            sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px - 8.0f, py + 8.0f, pz);
        }
    } else if (form_cid_ == kCidFemale) {
        // PerfectFemale (Defense form): exact melt-puddle state machine from fn_0194b4/fn_01a1a4/fn_01aa40
        //   0 = standing/fighting -> enters melt (1->2) when cooldown expired
        //   2 = melted invulnerable puddle for 0xb4 (180) ticks (3 seconds)
        //   3 = reforming -> returns to 0 with 600-tick (10 sec) cooldown
        if (female_melt_state_ == 0 && now >= female_melt_timer_) {
            female_melt_state_ = 2;
            female_melt_timer_ = now + 180;  // 0xb4 ticks invulnerable puddle
            boss.invulnerable = true;
            boss.special_anim_active = true;
            boss.gait = 0;
        } else if (female_melt_state_ == 2) {
            boss.invulnerable = true;
            boss.special_anim_active = true;
            boss.gait = 0;
            // Regenerate a sliver of Defense while melted
            boss.d = std::min(boss.dmax, boss.d + 0x180);
            if (now >= female_melt_timer_) {
                female_melt_state_ = 0;
                female_melt_timer_ = now + 600;  // 10 sec cooldown (fn_01aa40 line 21456)
                // Fire counter-volley on reform!
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px + 10.0f, py + 10.0f, pz);
            }
        } else {
            boss.gait = 2;
            if (now >= boss.boss_ability_tick) {
                boss.boss_ability_tick = now + 95;
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
            }
        }
    } else {
        // PerfectRobot (Agility form): exact RandomBits(6)==0 flip-jump parabola from fn_01a1a4 & fn_01aa40!
        boss.gait = 3;
        if (robot_flip_tick_ < 0) {
            if (sim.rng().bits(6) == 0) {
                robot_flip_tick_ = 0;
            }
        } else {
            // Exact 14-frame height table from fn_01aa40 (lines 21484-21498):
            //   5/13 -> +2, 6/12 -> +5, 7/11 -> +10, 8/10 -> +15, 9 -> +20 (2 ticks per anim frame)
            int frame = robot_flip_tick_ / 2;
            static constexpr float kFlipHeights[16] = {
                0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                2.0f, 5.0f, 10.0f, 15.0f, 20.0f,
                15.0f, 10.0f, 5.0f, 2.0f, 0.0f, 0.0f
            };
            if (frame < 16) {
                boss.ground_offset = kFlipHeights[frame];
                boss.special_anim_active = true;
                ++robot_flip_tick_;
            } else {
                robot_flip_tick_ = -1;
                // Fire agile burst on landing!
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px - 10.0f, py + 6.0f, pz);
            }
        }
        if (now >= boss.boss_ability_tick) {
            boss.boss_ability_tick = now + 80;
            sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
        }
    }
    (void)bx;
    (void)by;
}

FinalEncounterOutcome FinalEncounter::step_tick(WorldSim& sim, RadarMaps& radar) {
    (void)radar;
    if (!active_) return FinalEncounterOutcome::Active;

    if (sim.is_game_over() || sim.save().d <= 0) {
        return FinalEncounterOutcome::PlayerDied;
    }
    if (sim.return_to_lab_requested()) {
        return FinalEncounterOutcome::Retreated;
    }

    if (boss_mover_idx_ < 0 || static_cast<size_t>(boss_mover_idx_) >= sim.movers().size()) {
        return FinalEncounterOutcome::Retreated;
    }

    MoverState& boss = sim.movers()[static_cast<size_t>(boss_mover_idx_)];

    // Stage 0: Approach script (exact fn_01b9d8)
    if (stage_ == PerfectOneStage::Approach) {
        float bx = static_cast<float>(boss.x) / 65536.0f;
        float by = static_cast<float>(boss.y) / 65536.0f;
        float dist = oct_dist_f(bx, by, sim.player_x(), sim.player_y());
        // Awaken if player approaches within 128u OR shoots the Perfect One
        if (dist <= 128.0f || boss.d < boss.dmax) {
            stage_ = PerfectOneStage::Battle;
            boss.boss_phase = 1;
            boss.alarmed = true;
            boss.gait = 3;
            female_melt_timer_ = sim.tick_count() + 240;

            // Exact fn_01b9d8 relocation: Female -> (500, 425), Robot -> (500, -600), Male stays!
            if (form_cid_ == kCidFemale) {
                boss.x = boss.prev_x = 500 << 16;
                boss.y = boss.prev_y = 425 << 16;
                boss.boss_phase = 2;
            } else if (form_cid_ == kCidRobot) {
                boss.x = boss.prev_x = 500 << 16;
                boss.y = boss.prev_y = -600 << 16;
                boss.boss_phase = 3;
            }
            sim.combat().post_banner(sim.save(), "THE PERFECT ONE AWAKENS!", true, sim.tick_count(), 240);
            if (sim.audio()) {
                sim.audio()->play_sfx(SFX_EXPLOSION, 0.9f);
            }
        }
        return FinalEncounterOutcome::Active;
    }

    // Stage 1: Battle
    if (stage_ == PerfectOneStage::Battle) {
        if (!boss.crashed) {
            step_form_ai(boss, sim);
            return FinalEncounterOutcome::Active;
        }
        stage_ = PerfectOneStage::Defeated;
        victory_delay_ticks_ = sim.tick_count() + 90;
        sim.combat().post_banner(sim.save(), "PERFECT ONE CRASHED! YOU ARE NUMBER ONE!", false,
                                 sim.tick_count(), 300);
        if (sim.audio()) {
            sim.audio()->play_sfx(SFX_HUFFMAN, 1.0f);
        }
    }

    // Stage 2: Defeated beat -> Victory
    if (stage_ == PerfectOneStage::Defeated) {
        if (sim.tick_count() >= victory_delay_ticks_) {
            return FinalEncounterOutcome::Victory;
        }
    }
    return FinalEncounterOutcome::Active;
}

void FinalEncounter::finish(FinalEncounterOutcome outcome, WorldSim& sim, RadarMaps& radar,
                            const WorldB3D& overworld_b3d, const MoversB3D& movers_b3d) {
    if (!active_) return;

    if (outcome == FinalEncounterOutcome::Victory) {
        // Exact p1e 0x0161b4: store ending_id (0=Male, 1=Female, 2=Robot) in SaveState::state low 7 bits!
        uint8_t eid = ending_id_for_form(form_cid_);
        sim.save().set_ending_id(eid);
        sim.save().set_rank(1);
        IM_LOGI("FinalEncounter(p1e): VICTORY! form=%s (cid=%d) -> ending_id=%u (%s)",
                form_name(form_cid_), form_cid_, static_cast<unsigned>(eid),
                death_film_vfs_path(eid).c_str());
    } else {
        IM_LOGI("FinalEncounter(p1e): ended with outcome=%d", static_cast<int>(outcome));
    }

    if (sim.audio()) {
        sim.audio()->set_spire_synth(SpireSynthKind::None, 0.0f);
    }

    sim.set_in_encounter(false);
    sim.set_final_encounter(false);
    sim.set_world_bounds(overworld_b3d.min_x, overworld_b3d.max_x, overworld_b3d.min_y, overworld_b3d.max_y);
    radar.set_mode(RadarMapMode::Overworld);
    radar.set_lieutenant_flags(sim.save().flags);
    sim.combat().reset();
    sim.restore_overworld_movers(movers_b3d, radar);

    active_ = false;
    boss_mover_idx_ = -1;
}

}  // namespace im
