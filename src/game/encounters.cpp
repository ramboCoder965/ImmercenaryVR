#include "game/encounters.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace im {

namespace {

constexpr std::array<LieutenantSpec, EncounterManager::kLieutenantCount> kSpecs = {{
    // cid=6, bit 3 (0x008): Medusa — Pyramid arena (b3d2 medusa variant)
    {6, 0x008u, 11, "Medusa",
     "Perfect/Medusa/MedusaEncounter.B3D", "Perfect/Medusa/MedusaWallCels.Cels",
     "Perfect/Medusa/pyrfloorDetail.bcel", "Perfect/Medusa/waterfall.anim", 1,
     ArenaB3DFormat::B3D2Medusa,
     -124, 124, -124, 124,
     0.0f, -88.0f, 90.0f,
     0.0f, 44.0f, 0.0f,
     525.0f, 180.0f, 270.0f},

    // cid=7, bit 4 (0x010): Tesla — Power Plant arena (b3d1, 24 wall cels = 8x3 mips)
    {7, 0x010u, 10, "Tesla",
     "Perfect/Tesla/TeslaEncounter.B3D", "Perfect/Tesla/TeslaWallCels.Cels",
     "Perfect/Tesla/FloorFar.cel", "Perfect/Tesla/plasma.anim", 3,
     ArenaB3DFormat::B3D1Standard,
     -1420, -1136, 1924, 2048,
     -1370.0f, 1986.0f, 0.0f,
     -1200.0f, 1986.0f, 0.0f,
     -1455.0f, 1975.0f, 270.0f},

    // cid=8, bit 5 (0x020): Balkan — Scrapyard basketball court (b3d1 props + perimeter walls)
    {8, 0x020u, 9, "Balkan",
     "Perfect/Balkan/balkanencounter.B3D", "Perfect/Balkan/BalkanCels.Cels",
     "Perfect/Balkan/BalkanCels.Cels", "Perfect/Balkan/torch4.anim", 1,
     ArenaB3DFormat::B3D1WithPerimeter,
     -124, 124, -124, 124,
     0.0f, -92.0f, 90.0f,
     0.0f, 56.0f, 0.0f,
     1830.0f, 2385.0f, 270.0f},

    // cid=9, bit 6 (0x040): Silva — Overworld ambush in her patrol territory (no instanced B3D!)
    {9, 0x040u, 8, "Silva",
     "", "", "", "", 1,
     ArenaB3DFormat::OverworldInPlace,
     -1948, 2146, -1483, 2611,
     -126.0f, 860.0f, 90.0f,
     -126.0f, 910.0f, 0.0f,
     -126.0f, 820.0f, 270.0f},

    // cid=10, bit 7 (0x080): Fly — Aerial torus arena (b3d1, +4.0 ground offset)
    {10, 0x080u, 7, "Fly",
     "Perfect/Fly/flyencounter.B3D", "Perfect/Fly/FlyWallCels.Cels",
     "Perfect/Fly/Torus1aNear.bcel", "", 1,
     ArenaB3DFormat::B3D1Standard,
     -1356, -1068, -1048, -794,
     -1295.0f, -920.0f, 0.0f,
     -1140.0f, -920.0f, 4.0f,
     -1212.0f, -830.0f, 270.0f},

    // cid=11, bit 8 (0x100): Riberto — Clockwork funhouse (b3d2)
    {11, 0x100u, 6, "Riberto",
     "Perfect/Riberto/RibertoEncounter.B3D", "Perfect/Riberto/RibertoWallCels.Cels",
     "Perfect/Riberto/floorNear.cel", "Perfect/Riberto/gears.anim", 1,
     ArenaB3DFormat::B3D2Standard,
     -124, 124, -124, 124,
     0.0f, -90.0f, 90.0f,
     0.0f, 50.0f, 0.0f,
     -30.0f, -915.0f, 90.0f},

    // cid=12, bit 9 (0x200): Chameleon — Mansion stealth arena (b3d2)
    {12, 0x200u, 5, "Chameleon",
     "Perfect/Chameleon/ChameleonEncounter.B3D", "Perfect/Chameleon/ChameleonWallCels.cels",
     "Perfect/Chameleon/FloorNear.cel", "Perfect/Chameleon/fireplace.anim", 1,
     ArenaB3DFormat::B3D2Standard,
     -124, 124, -124, 124,
     0.0f, -90.0f, 90.0f,
     0.0f, 52.0f, 0.0f,
     1700.0f, 480.0f, 180.0f},

    // cid=13, bit 10 (0x400): Chance — Cathedral arena (b3d1)
    {13, 0x400u, 4, "Chance",
     "Perfect/Chance/chanceencounter.B3D", "Perfect/Chance/ChanceWallCels.Cels",
     "Perfect/Chance/ChmainNear.bcel", "Perfect/Chance/potflame.anim", 1,
     ArenaB3DFormat::B3D1Standard,
     -822, -435, -94, 232,
     -740.0f, 70.0f, 0.0f,
     -520.0f, 70.0f, 0.0f,
     -610.0f, 75.0f, 90.0f},

    // cid=14, bit 11 (0x800): Loki — Stadium hub (b3d1, unlocked after all 8 lieutenants defeated)
    {14, 0x800u, 3, "Loki",
     "Perfect/Loki/LokiEncounter.B3D", "Perfect/Loki/LokiWallCels.Cels",
     "Perfect/Loki/AllFloorPatterns.1", "Perfect/Loki/flag.anim", 1,
     ArenaB3DFormat::B3D1Standard,
     -208, 204, -196, 194,
     0.0f, -150.0f, 90.0f,
     0.0f, 90.0f, 0.0f,
     -592.0f, 860.0f, 270.0f},
}};

float oct_dist_f(float ax, float ay, float bx, float by) {
    float dx = std::abs(ax - bx);
    float dy = std::abs(ay - by);
    return (dx < dy) ? (dy + dx * 0.5f) : (dx + dy * 0.5f);
}

}  // namespace

const std::array<LieutenantSpec, EncounterManager::kLieutenantCount>& EncounterManager::specs() {
    return kSpecs;
}

const LieutenantSpec* EncounterManager::spec_for_cid(int cid) {
    if (cid < 6 || cid > 14) return nullptr;
    return &kSpecs[static_cast<size_t>(cid - 6)];
}

bool EncounterManager::lieutenant_gone(int cid, uint32_t flags) {
    // Exact LieutenantGone (0x0003e7b0)
    if (cid < 6 || cid > 15) return false;
    return (flags & (1u << static_cast<unsigned>(cid - 3))) == 0;
}

bool EncounterManager::load_arena_assets(int cid, const OperaVfs& vfs, WorldB3D& out_b3d, WorldCelBank& out_cels,
                                         RgbaImage* out_floor, std::vector<RgbaImage>* out_prop) {
    if (out_floor) *out_floor = {};
    if (out_prop) out_prop->clear();
    const LieutenantSpec* sp = spec_for_cid(cid);
    if (!sp) return false;
    if (sp->format == ArenaB3DFormat::OverworldInPlace) {
        return true;  // Silva uses CondensedPerfectWorld directly
    }

    bool b3d_ok = false;
    switch (sp->format) {
        case ArenaB3DFormat::B3D1Standard:
            b3d_ok = out_b3d.load(vfs, sp->arena_b3d);
            break;
        case ArenaB3DFormat::B3D1WithPerimeter:
            b3d_ok = out_b3d.load(vfs, sp->arena_b3d);
            if (b3d_ok) {
                out_b3d.min_x = sp->arena_min_x;
                out_b3d.max_x = sp->arena_max_x;
                out_b3d.min_y = sp->arena_min_y;
                out_b3d.max_y = sp->arena_max_y;
                out_b3d.append_arena_perimeter(static_cast<float>(sp->arena_min_x - 4),
                                               static_cast<float>(sp->arena_max_x + 4),
                                               static_cast<float>(sp->arena_min_y - 4),
                                               static_cast<float>(sp->arena_max_y + 4),
                                               18.0f, 0, 8);
            }
            break;
        case ArenaB3DFormat::B3D2Standard:
            b3d_ok = out_b3d.load_encounter_b3d2(vfs, sp->arena_b3d, false);
            break;
        case ArenaB3DFormat::B3D2Medusa:
            b3d_ok = out_b3d.load_encounter_b3d2(vfs, sp->arena_b3d, true);
            break;
        default:
            break;
    }
    if (!b3d_ok) {
        IM_LOGE("EncounterManager: failed to load arena B3D for %s (%s)", sp->name, sp->arena_b3d);
        return false;
    }

    if (!out_cels.load_chunked_cels(vfs, sp->wall_cels, sp->wall_cel_stride)) {
        IM_LOGE("EncounterManager: failed to load wall cels for %s (%s)", sp->name, sp->wall_cels);
        return false;
    }

    // Load dedicated boss arena floor texture (optional per arena)
    if (out_floor && sp->floor_cel && sp->floor_cel[0]) {
        std::vector<uint8_t> raw;
        std::vector<RgbaImage> frames;
        if (vfs.read_file(sp->floor_cel, raw) && decode_cel_file(raw, frames) && !frames.empty()) {
            *out_floor = std::move(frames[0]);
        }
    }
    // Load signature boss arena animated prop (waterfall, plasma, torch, gears, fireplace, flame, flag)
    if (out_prop && sp->prop_anim && sp->prop_anim[0]) {
        std::vector<uint8_t> raw;
        if (vfs.read_file(sp->prop_anim, raw)) {
            decode_cel_file(raw, *out_prop);
        }
    }
    return true;
}

bool EncounterManager::start_encounter(int cid, const OperaVfs& vfs, WorldSim& sim, RadarMaps& radar,
                                       const WorldB3D& overworld_b3d) {
    const LieutenantSpec* sp = spec_for_cid(cid);
    if (!sp) return false;

    if (!load_arena_assets(cid, vfs, arena_b3d_, arena_cels_, &arena_floor_tex_, &arena_prop_frames_)) {
        return false;
    }

    spec_ = sp;
    active_ = true;
    boss_defeated_ = false;
    victory_delay_ticks_ = 0;
    start_tick_ = sim.tick_count();
    ally_mover_idx_ = -1;

    // Remember player's overworld pose before entering the arena
    saved_ow_x_ = sim.player_x();
    saved_ow_y_ = sim.player_y();
    saved_ow_yaw_ = sim.yaw_deg();

    sim.combat().reset();
    sim.set_in_encounter(true);
    sim.set_final_encounter(false);
    sim.movers().clear();

    if (sp->format == ArenaB3DFormat::OverworldInPlace) {
        // Silva (0x40): stays in the overworld right where triggered!
        radar.set_mode(RadarMapMode::Overworld);
        radar.set_lieutenant_flags(sim.save().flags);
        sim.set_world_bounds(overworld_b3d.min_x, overworld_b3d.max_x, overworld_b3d.min_y, overworld_b3d.max_y);
        // Spawn Silva slightly ahead of the player on an open tile
        float bx = sim.player_x() + 45.0f;
        float by = sim.player_y() + 45.0f;
        if (radar.probe_at(static_cast<int32_t>(bx), static_cast<int32_t>(by)) != PR_OPEN) {
            bx = sp->boss_start_x;
            by = sp->boss_start_y;
        }
        boss_mover_idx_ = sim.spawn_boss_mover(sp->cid, sp->rank, bx, by, 0.0f);
    } else {
        // Instanced boss arena: configure bounding box + interior wall collider
        radar.set_mode(RadarMapMode::ArenaBounds);
        // Use wall-segment collider for b3d2 interior-maze arenas; open perimeter for large arenas
        const WorldB3D* wall_col = (sp->format == ArenaB3DFormat::B3D2Standard ||
                                    sp->format == ArenaB3DFormat::B3D2Medusa)
                                       ? nullptr  // keep player/boss navigable across door thresholds
                                       : nullptr;
        radar.set_arena_collision(sp->arena_min_x, sp->arena_max_x, sp->arena_min_y, sp->arena_max_y,
                                  wall_col, 2.5f);
        sim.set_world_bounds(sp->arena_min_x, sp->arena_max_x, sp->arena_min_y, sp->arena_max_y);
        sim.teleport_player(sp->player_start_x, sp->player_start_y, sp->player_start_yaw);
        boss_mover_idx_ = sim.spawn_boss_mover(sp->cid, sp->rank,
                                               sp->boss_start_x, sp->boss_start_y, sp->boss_ground_offset);
        // Loki (cid 14): Raven (cid 15, rank 2) flanks inside the Stadium Hub!
        if (sp->cid == 14) {
            ally_mover_idx_ = sim.spawn_boss_mover(15, 2, -60.0f, 70.0f, 0.0f);
        }
    }

    char banner[96];
    std::snprintf(banner, sizeof(banner), "ENCOUNTER: %s (RANK %d)", sp->name, sp->rank);
    sim.combat().post_banner(sim.save(), banner, true, sim.tick_count(), 240);

    if (sim.audio()) {
        sim.audio()->play_sfx(SFX_LOCK_ON, 0.9f);
    }
    IM_LOGI("EncounterManager: entered %s encounter (cid=%d, bit=0x%x, quads=%zu, cels=%d)",
            sp->name, sp->cid, sp->flag_bit, arena_b3d_.quads.size(), arena_cels_.slot_count());
    return true;
}

void EncounterManager::step_boss_gimmick(MoverState& boss, WorldSim& sim, const RadarMaps& radar) {
    if (!spec_ || boss.crashed || boss.stunned || boss.frozen) return;
    const uint64_t now = sim.tick_count();
    const uint64_t elapsed = now - start_tick_;
    float bx = static_cast<float>(boss.x) / 65536.0f;
    float by = static_cast<float>(boss.y) / 65536.0f;
    float px = sim.player_x();
    float py = sim.player_y();
    float pz = sim.player_eye_z();
    float dist = oct_dist_f(bx, by, px, py);

    // Keep boss actively pursuing / strafing the player
    boss.alarmed = true;
    boss.invulnerable = false;
    boss.cloaked = false;
    boss.special_anim_active = false;

    switch (spec_->cid) {
        case 6: {  // MEDUSA: pyramid doors & frost bolts
            if (now >= boss.boss_ability_tick) {
                boss.boss_ability_tick = now + 150;
                // Twin flanking ice volley
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px + 6.0f, py, pz);
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px - 6.0f, py, pz);
                if (sim.audio()) {
                    sim.audio()->play_sfx_3d(SFX_WPN_6, bx, by, 5.0f, px, py, pz, sim.yaw_deg(), 0.7f);
                }
            }
            break;
        }
        case 7: {  // TESLA: periodic shield recharge + 3-way spark burst
            uint64_t cycle = elapsed % 300;
            if (cycle >= 210 && cycle < 270) {
                boss.invulnerable = true;
                boss.special_anim_active = true;
                boss.gait = 0;
                // Slowly recharge slight Defense while shielded
                boss.d = std::min(boss.dmax, boss.d + 0x200);
            } else if (cycle == 270) {
                // Release 3-shot spark arc!
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px + 14.0f, py - 8.0f, pz);
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px - 14.0f, py + 8.0f, pz);
                if (sim.audio()) {
                    sim.audio()->play_sfx_3d(SFX_TESLA_SPARK, bx, by, 5.0f, px, py, pz, sim.yaw_deg(), 0.85f);
                }
            }
            break;
        }
        case 8: {  // BALKAN: aggressive rush + shockwave bounce + brief guard stance
            uint64_t cycle = elapsed % 240;
            if (cycle < 40) {
                boss.invulnerable = true;
                boss.gait = 1;
            } else {
                boss.gait = 3;  // full sprint charge!
                if (dist < 22.0f && now >= boss.boss_ability_tick) {
                    boss.boss_ability_tick = now + 90;
                    float dx = px - bx, dy = py - by;
                    float len = std::max(1.0f, std::hypot(dx, dy));
                    sim.apply_player_impulse((dx / len) * 14.0f, (dy / len) * 14.0f, radar);
                    sim.combat().push_haptic(true, true, 0.85f, 0.16f);
                    if (sim.audio()) sim.audio()->play_sfx(SFX_WPN_5, 0.9f);
                }
            }
            break;
        }
        case 9: {  // SILVA: high-agility overworld ambush & rapid melee/shot pressure
            boss.gait = 3;
            if (now >= boss.boss_ability_tick && dist < 160.0f) {
                boss.boss_ability_tick = now + 75;
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
            }
            break;
        }
        case 10: {  // FLY: aerial hover (+4.0 base + sinusoidal swoop) + buzzing strafe
            boss.ground_offset = 4.0f + 2.2f * std::sin(static_cast<float>(elapsed) * 0.08f);
            boss.gait = 3;
            if (now >= boss.boss_ability_tick) {
                boss.boss_ability_tick = now + 100;
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
                if (sim.audio()) {
                    sim.audio()->play_sfx_3d(SFX_FLY_BUZZ, bx, by, boss.ground_offset + 6.0f,
                                             px, py, pz, sim.yaw_deg(), 0.7f);
                }
            }
            break;
        }
        case 11: {  // RIBERTO: spring-loaded leaps + defensive stance
            uint64_t cycle = elapsed % 180;
            if (cycle < 45) {
                // Spring jump parabola
                float t = static_cast<float>(cycle) / 45.0f;
                boss.ground_offset = 12.0f * (4.0f * t * (1.0f - t));
                boss.gait = 3;
            } else {
                boss.ground_offset = 0.0f;
                if (cycle >= 145) {
                    boss.invulnerable = true;
                    boss.special_anim_active = true;
                }
            }
            break;
        }
        case 12: {  // CHAMELEON: periodic stealth cloak & flanking reposition
            uint64_t cycle = elapsed % 260;
            if (cycle >= 100 && cycle < 190) {
                boss.cloaked = true;
                boss.special_anim_active = true;
                boss.gait = 3;
            } else if (cycle == 190) {
                // Decloak ambush shot!
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px + 5.0f, py + 5.0f, pz);
            }
            break;
        }
        case 13: {  // CHANCE: "roll the dice" variable attack patterns
            if (now >= boss.boss_ability_tick) {
                boss.boss_ability_tick = now + 110;
                uint32_t roll = sim.rng().below(3);
                if (roll == 0) {
                    // 3-shot wide fan
                    for (int k = -1; k <= 1; ++k) {
                        sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px + k * 14.0f, py - k * 10.0f, pz);
                    }
                } else if (roll == 1) {
                    // Quick reposition inside cathedral
                    float nx = static_cast<float>(spec_->arena_min_x + 40 +
                                                  static_cast<int>(sim.rng().below(static_cast<uint32_t>(
                                                      spec_->arena_max_x - spec_->arena_min_x - 80))));
                    float ny = static_cast<float>(spec_->arena_min_y + 40 +
                                                  static_cast<int>(sim.rng().below(static_cast<uint32_t>(
                                                      spec_->arena_max_y - spec_->arena_min_y - 80))));
                    boss.x = boss.prev_x = static_cast<int32_t>(nx * 65536.0f);
                    boss.y = boss.prev_y = static_cast<int32_t>(ny * 65536.0f);
                } else {
                    // Rapid twin burst
                    sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
                    sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
                }
            }
            break;
        }
        case 14: {  // LOKI: stadium hub boss (rapid multi-shot barrage)
            boss.gait = 3;
            if (now >= boss.boss_ability_tick) {
                boss.boss_ability_tick = now + 85;
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px, py, pz);
                sim.combat().spawn_enemy_shot(sim, boss_mover_idx_, px + 10.0f, py - 10.0f, pz);
                if (ally_mover_idx_ >= 0 && static_cast<size_t>(ally_mover_idx_) < sim.movers().size()) {
                    auto& raven = sim.movers()[static_cast<size_t>(ally_mover_idx_)];
                    if (!raven.crashed) {
                        sim.combat().spawn_enemy_shot(sim, ally_mover_idx_, px, py, pz);
                    }
                }
            }
            break;
        }
        default:
            break;
    }
}

EncounterOutcome EncounterManager::step_tick(WorldSim& sim, RadarMaps& radar) {
    if (!active_ || !spec_) return EncounterOutcome::Active;

    if (sim.is_game_over() || sim.save().d <= 0) {
        return EncounterOutcome::PlayerDied;
    }
    if (sim.return_to_lab_requested()) {
        return EncounterOutcome::Retreated;
    }

    if (boss_mover_idx_ < 0 || static_cast<size_t>(boss_mover_idx_) >= sim.movers().size()) {
        return EncounterOutcome::Retreated;
    }

    MoverState& boss = sim.movers()[static_cast<size_t>(boss_mover_idx_)];
    if (!boss.crashed) {
        step_boss_gimmick(boss, sim, radar);
        return EncounterOutcome::Active;
    }

    // Boss crashed! Award victory after a short dramatic beat (or immediately if Huffman collected)
    if (!boss_defeated_) {
        boss_defeated_ = true;
        victory_delay_ticks_ = sim.tick_count() + 90;  // 1.5 sec victory beat
        char msg[96];
        std::snprintf(msg, sizeof(msg), "%s DEFEATED! TERRITORY CLEARED!", spec_->name);
        sim.combat().post_banner(sim.save(), msg, false, sim.tick_count(), 240);
        if (sim.audio()) {
            sim.audio()->play_sfx(SFX_HUFFMAN, 1.0f);
        }
    }

    if (!boss.huffman_available || sim.tick_count() >= victory_delay_ticks_) {
        return EncounterOutcome::Victory;
    }
    return EncounterOutcome::Active;
}

void EncounterManager::finish_encounter(EncounterOutcome outcome, WorldSim& sim, RadarMaps& radar,
                                        const WorldB3D& overworld_b3d, const MoversB3D& movers_b3d) {
    if (!active_ || !spec_) return;
    const LieutenantSpec* sp = spec_;

    if (outcome == EncounterOutcome::Victory) {
        // Exact RunEncounter (0x0003cc54): clear bit (cid - 3) in SaveState::flags!
        sim.save().clear_lieutenant_alive(sp->cid);
        // Ensure boss Huffman reward is credited if player didn't touch the drop before exit
        if (boss_mover_idx_ >= 0 && static_cast<size_t>(boss_mover_idx_) < sim.movers().size()) {
            const auto& boss = sim.movers()[static_cast<size_t>(boss_mover_idx_)];
            if (boss.huffman_available) {
                sim.save().collect_huffman(sp->cid, sp->rank, 0);
            }
        }
        IM_LOGI("EncounterManager: %s VICTORY! flags=0x%08x (remaining lts mask=0x%03x)",
                sp->name, sim.save().flags, sim.save().flags & 0xff8u);
    } else {
        IM_LOGI("EncounterManager: %s ended with outcome=%d", sp->name, static_cast<int>(outcome));
    }

    // Restore overworld bounds, radar mode (now reflecting cleared NoEncounter territory!), and movers
    sim.set_in_encounter(false);
    sim.set_world_bounds(overworld_b3d.min_x, overworld_b3d.max_x, overworld_b3d.min_y, overworld_b3d.max_y);
    radar.set_mode(RadarMapMode::Overworld);
    radar.set_lieutenant_flags(sim.save().flags);

    if (sp->format != ArenaB3DFormat::OverworldInPlace) {
        if (outcome == EncounterOutcome::Victory) {
            sim.teleport_player(sp->exit_overworld_x, sp->exit_overworld_y, sp->exit_overworld_yaw);
        } else {
            sim.teleport_player(saved_ow_x_, saved_ow_y_, saved_ow_yaw_);
        }
    }
    radar.look_from(static_cast<int32_t>(std::floor(sim.player_x())),
                    static_cast<int32_t>(std::floor(sim.player_y())));

    sim.combat().reset();
    sim.restore_overworld_movers(movers_b3d, radar);

    active_ = false;
    spec_ = nullptr;
    boss_mover_idx_ = -1;
    ally_mover_idx_ = -1;
    boss_defeated_ = false;
}

}  // namespace im
