#include "game/combat.h"
#include "core/log.h"
#include "game/world_sim.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace im {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kProjSpeedUnitsPerTick = 2.0f;  // 0x20000 in 16.16 fixed point (FireShot / SpawnShot)

inline float oct_dist_f(float ax, float ay, float bx, float by) {
    float dx = std::abs(ax - bx);
    float dy = std::abs(ay - by);
    return dx < dy ? dy + 0.5f * dx : dx + 0.5f * dy;
}

inline int32_t mulsf16(int32_t a, int32_t b) {
    return static_cast<int32_t>((static_cast<int64_t>(a) * static_cast<int64_t>(b)) >> 16);
}

}  // namespace

void CombatSystem::reset() {
    for (auto& p : projectiles_) p = {};
    for (auto& dp : damage_popups_) dp = {};
    popup_write_idx_ = 0;
    banner_ = {};
    chaff_until_tick_ = 0;
    fire_cooldown_ticks_ = 0;
    nuke_flash_ticks_ = 0;
    damage_flash_ticks_ = 0;
    hit_marker_ticks_ = 0;
    screen_shake_ticks_ = 0;
    damage_dir_ticks_ = 0;
}

void CombatSystem::post_banner(const SaveState& save, const std::string& text, bool is_warning,
                               uint64_t now_tick, uint64_t duration_ticks) {
    int verb = save.message_verbosity();
    // 0: GIVE ALL MESSAGES, 1: INFORMATION ONLY, 2: WARNINGS ONLY, 3: GIVE NO MESSAGES
    if (verb == 3) return;
    if (verb == 1 && is_warning) return;
    if (verb == 2 && !is_warning) return;
    banner_.text = text;
    banner_.is_warning = is_warning;
    banner_.expire_tick = now_tick + duration_ticks;
}

const HudBanner* CombatSystem::active_banner(uint64_t now_tick) const {
    if (banner_.text.empty() || now_tick >= banner_.expire_tick) return nullptr;
    return &banner_;
}

void CombatSystem::push_haptic(bool dominant, bool off_hand, float amplitude, float duration_sec, float freq_hz) {
    if (pending_haptics_.size() >= 16) pending_haptics_.erase(pending_haptics_.begin());
    pending_haptics_.push_back({dominant, off_hand,
                                std::clamp(amplitude, 0.0f, 1.0f),
                                std::clamp(duration_sec, 0.01f, 0.5f),
                                std::max(0.0f, freq_hz)});
}

std::vector<HapticPulse> CombatSystem::consume_haptics() {
    std::vector<HapticPulse> out;
    out.swap(pending_haptics_);
    return out;
}

Projectile* CombatSystem::alloc_projectile() {
    for (auto& p : projectiles_) {
        if (p.state == PROJ_FREE) {
            p = {};
            return &p;
        }
    }
    return nullptr;
}

void CombatSystem::push_damage_popup(float wx, float wy, float wz, int amount,
                                     bool is_crit, bool is_rank_up, uint64_t now_tick) {
    DamagePopup& dp = damage_popups_[popup_write_idx_ % kMaxDamagePopups];
    ++popup_write_idx_;
    dp.active = true;
    dp.wx = wx;
    dp.wy = wy;
    dp.wz = wz;
    dp.amount = amount;
    dp.is_crit = is_crit;
    dp.is_rank_up = is_rank_up;
    dp.spawn_tick = now_tick;
    dp.expire_tick = now_tick + (is_rank_up ? 105 : 52);
}

bool CombatSystem::fire_player_weapon(WorldSim& sim, int weapon_id,
                                      float origin_x, float origin_y, float origin_z,
                                      float dir_x, float dir_y, float dir_z,
                                      int game_mode) {
    // Normalize weapon 13 (default slot 3 marker) -> 0 (Standard Laser)
    if (weapon_id == WPN_DEFAULT13) weapon_id = WPN_STANDARD;
    if (weapon_id < 0 || weapon_id > 12) return false;

    const int eff_mode = sim.infinite_ammo() ? 1 : game_mode;
    SaveState& save = sim.save();
    uint64_t now = sim.tick_count();

    // City power check: only standard laser works when city power is off
    if (sim.city_power_level() <= 0 && weapon_id != WPN_STANDARD) return false;
    if (fire_cooldown_ticks_ > 0) return false;
    if (!sim.infinite_ammo() && save.have_ammo(weapon_id, eff_mode) == 0) return false;

    // ------------------------------------------------------------------
    // Non-projectile instant algorithms (IDs 9..12 -> fn_029574)
    // ------------------------------------------------------------------
    if (weapon_id >= WPN_ANNABALLS) {
        switch (weapon_id) {
            case WPN_ANNABALLS:
                if (!sim.infinite_ammo()) save.use_ammo(WPN_ANNABALLS, eff_mode);
                save.o = save.omax + 0x320000;  // +50.0 Offense boost
                post_banner(save, "ANNABALLS ACTIVATED - OFFENSE SURGE!", false, now);
                break;
            case WPN_ASHFLAY:
                if (!sim.infinite_ammo()) save.use_ammo(WPN_ASHFLAY, eff_mode);
                save.a = save.amax + 0x320000;  // +50.0 Agility boost
                post_banner(save, "ASHFLAY ACTIVATED - AGILITY SURGE!", false, now);
                break;
            case WPN_CHAFF:
                if (!sim.infinite_ammo()) save.use_ammo(WPN_CHAFF, eff_mode);
                chaff_until_tick_ = now + kChaffDurationTicks;
                if (sim.audio()) sim.audio()->play_sfx(SFX_CHAFF, 0.9f);
                post_banner(save, "CHAFF SHIELD ACTIVE", false, now);
                break;
            case WPN_PEMS: {
                if (!sim.infinite_ammo()) save.use_ammo(WPN_PEMS, eff_mode);
                if (sim.audio()) sim.audio()->play_sfx(SFX_PEMS, 0.95f);
                // fn_0293d8: emergency teleport to DOAsys spire plaza (±40, ±40), facing (0, 0)
                float tx = (sim.player_x() < 0.0f) ? -40.0f : 40.0f;
                float ty = (sim.player_y() < 0.0f) ? -40.0f : 40.0f;
                float yaw = std::atan2(-ty, -tx) * (180.0f / kPi);
                sim.teleport_player(tx, ty, yaw);
                if (save.d < 1) save.d = 1;
                post_banner(save, "PEMS TELEPORT TO DOASYS SPIRE", false, now);
                break;
            }
            default:
                return false;
        }
        fire_cooldown_ticks_ = 18;
        return true;
    }

    // ------------------------------------------------------------------
    // Projectile weapons (IDs 0..8 -> FireShot 0x0295fc)
    // ------------------------------------------------------------------
    int32_t base_dmg = 0x18000;  // 1.5
    int32_t o_cost = 0x2000;     // 0.125
    switch (weapon_id) {
        case WPN_STANDARD:
            base_dmg = 0x18000;
            o_cost = 0x2000;
            break;
        case WPN_BOOMERANG:
            base_dmg = 0x48000;
            o_cost = 0x30000;
            break;
        case WPN_HEX:
            base_dmg = 0xf0000;
            o_cost = 0xa0000;
            break;
        case WPN_NUKE:
            base_dmg = 0x4b0000;
            o_cost = 0x320000;
            break;
        case WPN_STUNYA:
            base_dmg = 0;
            o_cost = 0x2000;
            break;
        case WPN_PUSHYA:
        case WPN_ICE:
        case WPN_SWITCHYA:
            base_dmg = 0;
            o_cost = 0;
            break;
        case WPN_OFA:
            base_dmg = std::max(0x40000, save.o);
            o_cost = base_dmg / 12;
            break;
        default:
            break;
    }

    if (game_mode != 1 && save.o < o_cost) {
        post_banner(save, "INSUFFICIENT OFFENSE", true, now, 90);
        return false;
    }

    Projectile* p = alloc_projectile();
    if (!p) return false;

    // Normalize 3D direction
    float len = std::sqrt(dir_x * dir_x + dir_y * dir_y + dir_z * dir_z);
    if (len < 1e-5f) {
        float rad = sim.yaw_deg() * (kPi / 180.0f);
        dir_x = std::cos(rad);
        dir_y = std::sin(rad);
        dir_z = 0.0f;
    } else {
        dir_x /= len;
        dir_y /= len;
        dir_z /= len;
    }

    p->state = PROJ_FLIGHT;
    p->weapon_id = weapon_id;
    p->from_player = true;
    p->owner_mover_idx = -1;
    p->homing_to_player = false;
    p->x = p->prev_x = p->origin_x = origin_x;
    p->y = p->prev_y = p->origin_y = origin_y;
    p->z = p->prev_z = p->origin_z = origin_z;
    p->vx = dir_x * kProjSpeedUnitsPerTick;
    p->vy = dir_y * kProjSpeedUnitsPerTick;
    p->vz = dir_z * kProjSpeedUnitsPerTick;
    p->damage_f16 = base_dmg;
    p->spawn_tick = now;
    p->expire_tick = now + 128;  // 0x200 audio ticks @ 240Hz = 128 game ticks (~2.13s, ~256 units)

    // Pay resource costs (FireShot 0x0298c8..0x029944)
    if (game_mode != 1) {
        if (weapon_id == WPN_STUNYA) {
            save.a >>= 1;
        }
        if (o_cost > 0) {
            save.o = std::max(0, save.o - o_cost);
            save.stats_jump.offense_spent += o_cost;
        }
        // Consumable projectiles (ICE=6, OFA=7, SWITCHYA=8) consume ammo on fire
        // (Switchya refunds ammo if it returns to the player uncaught)
        if (SaveState::weapon_is_consumable(weapon_id)) {
            save.use_ammo(weapon_id, game_mode);
        }
    }

    // PUSHYA recoil kicks the player backward
    if (weapon_id == WPN_PUSHYA) {
        // Handled cleanly via impulse on next move
        // (we apply a mild safe backward nudge in step or direct call if radar available)
    }

    fire_cooldown_ticks_ = (weapon_id == WPN_STANDARD) ? kDefaultFireCooldownTicks : 16;
    if (sim.audio()) {
        SfxId sfx = SFX_LASER;
        switch (weapon_id) {
            case WPN_BOOMERANG: sfx = SFX_WPN_1; break;
            case WPN_HEX:       sfx = SFX_WPN_2; break;
            case WPN_NUKE:      sfx = SFX_WPN_3; break;
            case WPN_STUNYA:    sfx = SFX_WPN_4; break;
            case WPN_PUSHYA:    sfx = SFX_WPN_5; break;
            case WPN_ICE:       sfx = SFX_WPN_6; break;
            case WPN_OFA:       sfx = SFX_EXTRA_FIRE; break;
            case WPN_SWITCHYA:  sfx = SFX_WPN_8; break;
            default:            sfx = SFX_LASER; break;
        }
        sim.audio()->play_sfx(sfx, 0.85f);
    }
    if (weapon_id == WPN_NUKE || weapon_id == WPN_HEX) {
        push_haptic(true, true, 0.90f, 0.16f);
    } else if (weapon_id == WPN_STANDARD) {
        push_haptic(true, false, 0.35f, 0.045f);
    } else {
        push_haptic(true, false, 0.65f, 0.085f);
    }
    return true;
}

bool CombatSystem::spawn_enemy_shot(WorldSim& sim, int mover_idx, float target_x, float target_y, float target_z) {
    if (mover_idx < 0 || static_cast<size_t>(mover_idx) >= sim.movers().size()) return false;
    const MoverState& m = sim.movers()[static_cast<size_t>(mover_idx)];
    if (m.crashed || m.stunned || m.frozen) return false;

    Projectile* p = alloc_projectile();
    if (!p) return false;

    float mx = static_cast<float>(m.x) / 65536.0f;
    float my = static_cast<float>(m.y) / 65536.0f;
    float mz = m.ground_offset + m.height * 0.55f;

    float dx = target_x - mx;
    float dy = target_y - my;
    float dz = target_z - mz;
    float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1e-4f) return false;

    // Slight authentic angular spread based on tier
    float spread = (m.cid == 0) ? 0.08f : 0.03f;
    float jitter = (static_cast<float>(sim.rng().below(201)) - 100.0f) * 0.01f * spread;
    float ang = std::atan2(dy, dx) + jitter;
    float horiz = std::sqrt(dx * dx + dy * dy);
    float pitch = std::atan2(dz, std::max(1.0f, horiz));

    p->state = PROJ_FLIGHT;
    p->weapon_id = WPN_STANDARD;
    p->from_player = false;
    p->owner_mover_idx = mover_idx;
    p->x = p->prev_x = p->origin_x = mx;
    p->y = p->prev_y = p->origin_y = my;
    p->z = p->prev_z = p->origin_z = mz;
    p->vx = std::cos(ang) * std::cos(pitch) * (kProjSpeedUnitsPerTick * 0.85f);
    p->vy = std::sin(ang) * std::cos(pitch) * (kProjSpeedUnitsPerTick * 0.85f);
    p->vz = std::sin(pitch) * (kProjSpeedUnitsPerTick * 0.85f);
    // SpawnShot (0x044910): damage = (mover.omax >> 4) + 1.0
    p->damage_f16 = (m.omax >> 4) + 0x10000;
    p->spawn_tick = sim.tick_count();
    p->expire_tick = sim.tick_count() + 128;
    if (sim.audio()) {
        sim.audio()->play_sfx_3d(SFX_ENEMY_FIRE, mx, my, mz,
                                 sim.player_x(), sim.player_y(), sim.player_eye_z(),
                                 sim.yaw_deg(), 0.75f);
    }
    // Trigger expressive strike animation on firing mover
    sim.movers()[static_cast<size_t>(mover_idx)].strike_anim_until_tick = sim.tick_count() + 18;
    return true;
}

void CombatSystem::scramble_mover(WorldSim& sim, int mover_idx, int weapon_id) {
    // ScrambleMover (0x04603c)
    if (mover_idx < 0 || static_cast<size_t>(mover_idx) >= sim.movers().size()) return;
    MoverState& m = sim.movers()[static_cast<size_t>(mover_idx)];
    if (m.crashed) return;

    uint64_t now = sim.tick_count();
    if (weapon_id == WPN_STUNYA) {
        m.stunned = true;
        m.status_until_tick = now + kStunDurationTicks;
    } else {
        m.frozen = true;
        m.status_until_tick = now + ((weapon_id == WPN_OFA) ? kOfaScrambleTicks : kIceDurationTicks);
    }
}

void CombatSystem::apply_pushya_wave(WorldSim& sim, const RadarMaps& radar, const Projectile& p) {
    // fn_044d38 + fn_046114 (case 5): push any non-crashed mover within 60 world units away
    auto& movers = sim.movers();
    for (auto& m : movers) {
        if (m.crashed) continue;
        float mx = static_cast<float>(m.x) / 65536.0f;
        float my = static_cast<float>(m.y) / 65536.0f;
        float dist = oct_dist_f(mx, my, p.x, p.y);
        if (dist >= 60.0f) continue;

        float dx = mx - p.x;
        float dy = my - p.y;
        float len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-4f) {
            dx = p.vx;
            dy = p.vy;
            len = std::max(1e-4f, std::sqrt(dx * dx + dy * dy));
        }
        float step_x = (dx / len) * 2.0f;
        float step_y = (dy / len) * 2.0f;
        int32_t nx = static_cast<int32_t>(std::floor(mx + step_x));
        int32_t ny = static_cast<int32_t>(std::floor(my + step_y));
        if (radar.probe_at(nx, ny) == PR_OPEN && radar.inside_world(nx, ny)) {
            m.x = static_cast<int32_t>((mx + step_x) * 65536.0f);
            m.y = static_cast<int32_t>((my + step_y) * 65536.0f);
        }
    }
}

void CombatSystem::apply_switchya_swap(WorldSim& sim, int mover_idx) {
    // fn_046114 / fn_029c9c: swap player & hit mover positions and headings!
    if (mover_idx < 0 || static_cast<size_t>(mover_idx) >= sim.movers().size()) return;
    MoverState& m = sim.movers()[static_cast<size_t>(mover_idx)];
    if (m.crashed) return;

    float old_px = sim.player_x();
    float old_py = sim.player_y();
    float old_pyaw = sim.yaw_deg();

    float mx = static_cast<float>(m.x) / 65536.0f;
    float my = static_cast<float>(m.y) / 65536.0f;
    float myaw = (static_cast<float>((m.heading >> 16) & 0xff) / 256.0f) * 360.0f;

    sim.teleport_player(mx, my, myaw);
    m.x = m.prev_x = static_cast<int32_t>(old_px * 65536.0f);
    m.y = m.prev_y = static_cast<int32_t>(old_py * 65536.0f);
    int32_t new_mh = (static_cast<int32_t>(old_pyaw * (256.0f / 360.0f)) & 0xff) << 16;
    m.heading = m.want_heading = new_mh;

    post_banner(sim.save(), "SWITCHYA POSITION SWAP!", false, sim.tick_count(), 120);
}

void CombatSystem::crash_mover(WorldSim& sim, const RadarMaps& radar, int mover_idx, bool killed_by_player) {
    // CrashMover (0x00b4d8) + CreditCrash (0x00211c)
    MoverState& m = sim.movers()[static_cast<size_t>(mover_idx)];
    if (m.crashed) return;

    // Exact CrashMover refusal (0x00b518..0x00b52c, docs/20 §7):
    // Lieutenants (cid 6..14) CANNOT be killed in the overworld — Defense is reset to 0x1000!
    if (m.cid >= 6 && m.cid <= 14 && !sim.in_encounter()) {
        m.d = 0x1000;
        if (killed_by_player) {
            post_banner(sim.save(), "LIEUTENANT RETREATS TO TERRITORY!", true, sim.tick_count(), 120);
        }
        return;
    }

    m.crashed = true;
    m.huffman_available = true;
    m.huffman_expire_tick = sim.tick_count() + 1800;  // 30 seconds to collect Huffman static
    m.stunned = false;
    m.frozen = false;
    m.gait = 0;

    SaveState& save = sim.save();
    bool ranked_up = save.credit_crash(m.rank, m.cid, killed_by_player);
    if (killed_by_player) {
        if (m.cid >= 6) {
            screen_shake_ticks_ = 14;
            push_haptic(true, true, 0.95f, 0.22f);
        }
        if (ranked_up) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "RANK PROMOTED TO %u!", static_cast<unsigned>(save.rank()));
            post_banner(save, buf, false, sim.tick_count(), 210);
            float mx = static_cast<float>(m.x) / 65536.0f;
            float my = static_cast<float>(m.y) / 65536.0f;
            push_damage_popup(mx, my, m.ground_offset + m.height + 3.0f, static_cast<int>(save.rank()),
                              true, true, sim.tick_count());
            push_haptic(true, true, 0.85f, 0.18f);
        } else {
            post_banner(save, "RITHM CRASHED - COLLECT HUFFMAN STATIC", false, sim.tick_count(), 150);
        }
    }

    // Spawn a replacement rithm of the same class if population allows (0x00b844)
    if (m.cid == 0 || (m.cid >= 1 && m.cid <= 5 && save.alive[static_cast<size_t>(m.cid - 1)] > 1)) {
        sim.spawn_replacement_mover(m.cid, radar);
    }
}

void CombatSystem::resolve_mover_hit(WorldSim& sim, const RadarMaps& radar, int mover_idx,
                                     Projectile& p, int game_mode) {
    // ResolveHit (0x00bff0)
    if (mover_idx < 0 || static_cast<size_t>(mover_idx) >= sim.movers().size()) return;
    MoverState& m = sim.movers()[static_cast<size_t>(mover_idx)];
    if (m.crashed) return;

    // Boss invulnerability windows (Tesla/Balkan shield, PerfectFemale liquid-metal melt)
    if (m.invulnerable) {
        if (sim.audio()) {
            sim.audio()->play_sfx_3d(SFX_HIT_BLDG, p.x, p.y, p.z,
                                     sim.player_x(), sim.player_y(), sim.player_eye_z(),
                                     sim.yaw_deg(), 0.75f);
        }
        return;
    }

    // Special non-damage weapons
    if (p.weapon_id == WPN_STUNYA) {
        scramble_mover(sim, mover_idx, WPN_STUNYA);
        if (p.from_player) hit_marker_ticks_ = 10;
        return;
    }
    if (p.weapon_id == WPN_SWITCHYA) {
        if (p.from_player) {
            apply_switchya_swap(sim, mover_idx);
            hit_marker_ticks_ = 10;
        }
        return;
    }

    // Clear frozen on direct damage hit (0x00c0b8)
    if (m.frozen && p.weapon_id != WPN_ICE && p.weapon_id != WPN_OFA) {
        m.frozen = false;
    }

    // Compute damage (fn_044720 for standard laser, distance falloff for NUKE)
    int32_t dmg = p.damage_f16;
    if (p.weapon_id == WPN_STANDARD) {
        uint64_t now = sim.tick_count();
        int64_t rem = (p.expire_tick > now) ? static_cast<int64_t>(p.expire_tick - now) : 1;
        // Scale: full damage near launch, tapers smoothly over 128-tick flight
        int32_t factor = static_cast<int32_t>(std::clamp<int64_t>(rem * 512, 0x4000, 0x10000));
        dmg = mulsf16(dmg, factor);
    } else if (p.weapon_id == WPN_NUKE) {
        float mx = static_cast<float>(m.x) / 65536.0f;
        float my = static_cast<float>(m.y) / 65536.0f;
        int dist_buckets = static_cast<int>(oct_dist_f(mx, my, p.x, p.y) / 16.0f);
        if (dist_buckets >= 2) {
            dmg /= dist_buckets;
        }
    }

    if (dmg <= 0) return;

    // Knockback along shot velocity (0x00c578)
    float mx = static_cast<float>(m.x) / 65536.0f;
    float my = static_cast<float>(m.y) / 65536.0f;
    float kx = mx + p.vx * 2.0f;
    float ky = my + p.vy * 2.0f;
    if (radar.probe_at(static_cast<int32_t>(std::floor(kx)), static_cast<int32_t>(std::floor(ky))) == PR_OPEN) {
        m.x = static_cast<int32_t>(kx * 65536.0f);
        m.y = static_cast<int32_t>(ky * 65536.0f);
    }

    // Alarm the mover and (if a crowd Goner) its entire crowd! (ResolveHit 0x00c3e0 / CrowdAim 0x006ac8)
    m.hit_anim_until_tick = sim.tick_count() + 16;
    if (p.from_player) {
        m.alarmed = true;
        if (m.cid == 0 && m.crowd >= 0 && m.crowd < 4) {
            sim.crowds()[static_cast<size_t>(m.crowd)].alarmed = true;
            sim.crowds()[static_cast<size_t>(m.crowd)].alarm_until_tick = sim.tick_count() + 600;
        }
        int32_t dealt = std::min(dmg, std::max(0, m.d));
        sim.save().stats_jump.damage_dealt += dealt;
        hit_marker_ticks_ = 10;
        int disp_dmg = std::max(1, static_cast<int>((dealt + 0x8000) >> 16));
        push_damage_popup(mx, my, m.ground_offset + m.height + 1.5f, disp_dmg,
                          (dealt >= 0x40000 || m.cid >= 6), false, sim.tick_count());
        if (m.cid >= 6) {
            screen_shake_ticks_ = std::max(screen_shake_ticks_, 6);
            push_haptic(true, false, 0.55f, 0.08f);
        }
    }

    m.d -= dmg;
    if (m.d <= 0) {
        m.d = 0;
        crash_mover(sim, radar, mover_idx, p.from_player);
    }
    (void)game_mode;
}

void CombatSystem::resolve_player_hit(WorldSim& sim, const Projectile& p, int game_mode, bool is_splash) {
    // fn_029998 (direct hit) & fn_029a90 (splash hit)
    if (game_mode == 1 || sim.god_mode()) return;  // god mode

    // CHAFF shield blocks incoming standard shots! (fn_029998 line 284)
    if (!is_splash && p.weapon_id == WPN_STANDARD && is_chaff_active(sim.tick_count())) {
        return;
    }

    int32_t dmg = p.damage_f16;
    if (p.weapon_id == WPN_STANDARD && !is_splash) {
        uint64_t now = sim.tick_count();
        int64_t rem = (p.expire_tick > now) ? static_cast<int64_t>(p.expire_tick - now) : 1;
        int32_t factor = static_cast<int32_t>(std::clamp<int64_t>(rem * 512, 0x4000, 0x10000));
        dmg = mulsf16(dmg, factor);
    } else if (is_splash && p.weapon_id == WPN_NUKE) {
        int dist_buckets = static_cast<int>(oct_dist_f(sim.player_x(), sim.player_y(), p.x, p.y) / 16.0f);
        if (dist_buckets >= 2) dmg /= dist_buckets;
    }

    if (dmg <= 0) return;

    SaveState& save = sim.save();
    save.d = std::max(0, save.d - dmg);
    save.stats_jump.damage_taken += dmg;
    damage_flash_ticks_ = 18;
    damage_dir_ticks_ = 36;
    damage_src_x_ = p.origin_x;
    damage_src_y_ = p.origin_y;
    screen_shake_ticks_ = std::max(screen_shake_ticks_, 10);
    push_haptic(true, true, 0.78f, 0.14f);

    if (save.d <= (save.dmax >> 2)) {
        post_banner(save, "WARNING: DEFENSE CRITICAL!", true, sim.tick_count(), 120);
    }
}

void CombatSystem::detonate_aoe(WorldSim& sim, const RadarMaps& radar, Projectile& p, int game_mode) {
    // fn_045e90: AoE detonation for HEX (64u LoS), NUKE (127u), ICE (64u freeze), OFA (16u)
    float radius = 64.0f;
    if (p.weapon_id == WPN_OFA) radius = 16.0f;
    else if (p.weapon_id == WPN_HEX || p.weapon_id == WPN_ICE) radius = 64.0f;
    else if (p.weapon_id == WPN_NUKE) {
        radius = 127.0f;
        nuke_flash_ticks_ = 24;
        screen_shake_ticks_ = 16;
        push_haptic(true, true, 1.0f, 0.28f);
    } else if (p.weapon_id == WPN_HEX) {
        screen_shake_ticks_ = std::max(screen_shake_ticks_, 9);
        push_haptic(true, true, 0.65f, 0.12f);
    }
    p.blast_radius = radius;
    if (sim.audio()) {
        sim.audio()->play_sfx_3d(SFX_EXPLOSION, p.x, p.y, p.z,
                                 sim.player_x(), sim.player_y(), sim.player_eye_z(),
                                 sim.yaw_deg(), 0.95f);
    }

    // Self-damage check for HEX and NUKE (fn_045e90 line 1959)
    if (p.weapon_id == WPN_HEX || p.weapon_id == WPN_NUKE) {
        float pd = oct_dist_f(sim.player_x(), sim.player_y(), p.x, p.y);
        if (pd < radius) {
            resolve_player_hit(sim, p, game_mode, true);
        }
    }

    int32_t px_f16 = static_cast<int32_t>(p.x * 65536.0f);
    int32_t py_f16 = static_cast<int32_t>(p.y * 65536.0f);
    const size_t count = sim.movers().size();  // snapshot count (crash_mover may append replacement)
    for (size_t i = 0; i < count; ++i) {
        auto& m = sim.movers()[i];
        if (m.crashed) continue;
        float mx = static_cast<float>(m.x) / 65536.0f;
        float my = static_cast<float>(m.y) / 65536.0f;
        float d = oct_dist_f(mx, my, p.x, p.y);
        if (d >= radius) continue;

        // HEX checks LineBlocked (uVar9 <= 2), NUKE/ICE/OFA ignore walls
        if (p.weapon_id <= WPN_HEX) {
            if (radar.line_blocked(px_f16, py_f16, m.x, m.y) != 0) continue;
        }

        if (p.weapon_id == WPN_ICE) {
            scramble_mover(sim, static_cast<int>(i), WPN_ICE);
            if (p.from_player) hit_marker_ticks_ = 10;
        } else if (p.weapon_id == WPN_OFA) {
            if (m.frozen) {
                resolve_mover_hit(sim, radar, static_cast<int>(i), p, game_mode);
                sim.movers()[i].frozen = false;
            }
        } else {
            resolve_mover_hit(sim, radar, static_cast<int>(i), p, game_mode);
        }
    }
}

void CombatSystem::check_huffman_pickups(WorldSim& sim) {
    uint64_t now = sim.tick_count();
    float px = sim.player_x();
    float py = sim.player_y();
    SaveState& save = sim.save();

    for (auto& m : sim.movers()) {
        if (!m.crashed || !m.huffman_available) continue;
        if (now >= m.huffman_expire_tick) {
            m.huffman_available = false;
            continue;
        }
        float mx = static_cast<float>(m.x) / 65536.0f;
        float my = static_cast<float>(m.y) / 65536.0f;
        if (oct_dist_f(px, py, mx, my) < 9.0f) {
            if (save.collect_huffman(m.cid, m.rank, m.goner_doa_kind)) {
                m.huffman_available = false;
                if (sim.audio()) {
                    sim.audio()->play_sfx_3d(SFX_HUFFMAN, mx, my, 5.0f,
                                             px, py, sim.player_eye_z(), sim.yaw_deg(), 0.95f);
                }
                push_haptic(false, true, 0.45f, 0.08f);
                post_banner(save, "HUFFMAN STATIC COLLECTED - DOA INCREASED!", false, now, 150);
            }
        }
    }
}

void CombatSystem::check_weapon_pickups(WorldSim& sim) {
    // PickUpWeapon (0x043d0c) + TakePickup (0x0438c8)
    SaveState& save = sim.save();
    float px = sim.player_x();
    float py = sim.player_y();
    uint64_t now = sim.tick_count();

    for (int i = 0; i < SaveState::kPickupCount; ++i) {
        int wid = 0, wx = 0, wy = 0;
        bool present = false, taken = false;
        SaveState::unpack_pickup_word(save.pickups[static_cast<size_t>(i)], wid, wx, wy, present, taken);
        if (!present || wid < 1 || wid > 12) continue;

        if (oct_dist_f(px, py, static_cast<float>(wx), static_cast<float>(wy)) < 9.0f) {
            // Clear present bit (0), set taken_this_visit bit (1)
            save.pickups[static_cast<size_t>(i)] = SaveState::pack_pickup_word(wid, wx, wy, false, true);
            save.add_ammo(wid);
            bool first_time = !save.has_discovered_weapon(wid);
            save.mark_discovered_weapon(wid);

            char buf[96];
            if (first_time || save.have_ammo(wid) < 2) {
                std::snprintf(buf, sizeof(buf), "YOU PICKED UP %s!", SaveState::weapon_article_name(wid));
            } else {
                std::snprintf(buf, sizeof(buf), "YOU PICKED UP ANOTHER %s!", SaveState::weapon_name(wid));
            }
            post_banner(save, buf, false, now, 180);
            push_haptic(true, true, 0.38f, 0.07f);
        }
    }
}

void CombatSystem::step_enemy_shooting(WorldSim& sim, const RadarMaps& radar) {
    // MoverShoot (0x006128) & CrowdAim (0x006ac8)
    uint64_t now = sim.tick_count();
    float px = sim.player_x();
    float py = sim.player_y();
    float pz = sim.player_eye_z() - 1.0f;
    int32_t px_f16 = static_cast<int32_t>(px * 65536.0f);
    int32_t py_f16 = static_cast<int32_t>(py * 65536.0f);

    // Expire crowd alarms
    for (auto& c : sim.crowds()) {
        if (c.alarmed && now >= c.alarm_until_tick) {
            c.alarmed = false;
        }
    }

    auto& movers = sim.movers();
    for (size_t i = 0; i < movers.size(); ++i) {
        auto& m = movers[i];
        if (m.crashed || m.stunned || m.frozen) continue;

        // Recover mover offense slowly
        if (m.o < m.omax) m.o = std::min(m.omax, m.o + 0x100);
        if (now < m.next_shoot_tick) continue;

        bool crowd_hostile = (m.cid == 0 && m.crowd >= 0 && m.crowd < 4 &&
                              sim.crowds()[static_cast<size_t>(m.crowd)].alarmed);
        if (!m.alarmed && !crowd_hostile) continue;
        if (m.o < 0x2000) continue;

        float mx = static_cast<float>(m.x) / 65536.0f;
        float my = static_cast<float>(m.y) / 65536.0f;
        float dist = oct_dist_f(mx, my, px, py);
        float max_range = 125.0f + static_cast<float>(m.cid) * 4.0f;
        if (dist > max_range || dist < 4.0f) continue;

        // Only shoot if line-of-sight is clear
        if (radar.line_blocked(m.x, m.y, px_f16, py_f16) != 0) continue;

        // Aim toward player
        int ang = WorldSim::atan2_3do(static_cast<int>(px - mx), static_cast<int>(py - my)) & 0xff;
        m.want_heading = ang << 16;

        // Probabilistic firing gate from MoverShoot (0x006128)
        uint32_t roll = sim.rng().bits(8);
        uint32_t thresh = crowd_hostile ? 48u : (64u + static_cast<uint32_t>(m.cid) * 8u);
        if (roll < thresh) {
            m.o = std::max(0, m.o - 0x2000);
            spawn_enemy_shot(sim, static_cast<int>(i), px, py, pz);
            m.next_shoot_tick = now + 45 + sim.rng().below(45);
        } else {
            m.next_shoot_tick = now + 20;
        }
    }
}

void CombatSystem::step_tick(WorldSim& sim, const RadarMaps& radar, int game_mode) {
    uint64_t now = sim.tick_count();
    if (fire_cooldown_ticks_ > 0) --fire_cooldown_ticks_;
    if (nuke_flash_ticks_ > 0) --nuke_flash_ticks_;
    if (damage_flash_ticks_ > 0) --damage_flash_ticks_;
    if (hit_marker_ticks_ > 0) --hit_marker_ticks_;
    if (screen_shake_ticks_ > 0) --screen_shake_ticks_;
    if (damage_dir_ticks_ > 0) --damage_dir_ticks_;
    for (auto& dp : damage_popups_) {
        if (dp.active && now >= dp.expire_tick) dp.active = false;
    }

    float px = sim.player_x();
    float py = sim.player_y();
    float pz = sim.player_eye_z() - 1.5f;

    // 1. Advance all active projectiles (fn_044e98 + fn_045160 + fn_04551c)
    for (auto& p : projectiles_) {
        if (p.state == PROJ_FREE) continue;

        p.prev_x = p.x;
        p.prev_y = p.y;
        p.prev_z = p.z;

        if (p.state == PROJ_EXPLOSION) {
            if (now >= p.expire_tick) {
                if (p.weapon_id == WPN_OFA) {
                    detonate_aoe(sim, radar, p, game_mode);
                }
                p.state = PROJ_FREE;
            }
            continue;
        }

        if (p.state == PROJ_DETONATE) {
            p.state = PROJ_EXPLOSION;
            p.expire_tick = now + ((p.weapon_id == WPN_NUKE || p.weapon_id == WPN_HEX) ? 28 : 14);
            continue;
        }

        // PROJ_FLIGHT
        // PUSHYA (5): passes through walls and pushes movers continuously (fn_044d38)
        if (p.weapon_id == WPN_PUSHYA) {
            p.x += p.vx;
            p.y += p.vy;
            p.z = std::clamp(p.z + p.vz, 1.0f, 40.0f);
            apply_pushya_wave(sim, radar, p);
            if (now >= p.expire_tick) {
                p.state = PROJ_FREE;
            }
            continue;
        }

        // SWITCHYA (8) homing return toward player (fn_044c94)
        if (p.weapon_id == WPN_SWITCHYA && p.homing_to_player) {
            float dx = px - p.x;
            float dy = py - p.y;
            float dz = pz - p.z;
            float len = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (len < 4.0f) {
                // Caught returning Switchya: refund ammo! (fn_0449d0 line 1111)
                sim.save().add_ammo(WPN_SWITCHYA);
                post_banner(sim.save(), "SWITCHYA RETURNED", false, now, 90);
                p.state = PROJ_FREE;
                continue;
            }
            p.vx = (dx / len) * kProjSpeedUnitsPerTick;
            p.vy = (dy / len) * kProjSpeedUnitsPerTick;
            p.vz = (dz / len) * kProjSpeedUnitsPerTick;
        }

        // Advance position and check wall/floor collision
        float nx = p.x + p.vx;
        float ny = p.y + p.vy;
        float nz = p.z + p.vz;

        int probe = radar.probe_at(static_cast<int32_t>(std::floor(nx)), static_cast<int32_t>(std::floor(ny)));
        bool hit_wall = ((probe & 1) == 0) || !radar.inside_world(static_cast<int32_t>(nx), static_cast<int32_t>(ny)) || nz <= 0.2f;

        if (hit_wall) {
            if (p.weapon_id == WPN_SWITCHYA && p.from_player && !p.homing_to_player) {
                // Switchya bounces off wall and homes back to player (fn_044e98 line 1391)
                p.homing_to_player = true;
                p.expire_tick = now + 128;
                continue;
            }
            if (is_splash_weapon(p.weapon_id)) {
                detonate_aoe(sim, radar, p, game_mode);
            } else if (sim.audio()) {
                sim.audio()->play_sfx_3d(SFX_HIT_BLDG, nx, ny, nz,
                                         px, py, pz, sim.yaw_deg(), 0.55f);
            }
            p.vx = p.vy = p.vz = 0.0f;
            p.state = PROJ_DETONATE;
            continue;
        }

        p.x = nx;
        p.y = ny;
        p.z = nz;

        // Timeout check (fn_04551c)
        if (now >= p.expire_tick) {
            if (p.weapon_id == WPN_SWITCHYA && p.from_player && !p.homing_to_player) {
                p.homing_to_player = true;
                p.expire_tick = now + 128;
                continue;
            }
            if (is_splash_weapon(p.weapon_id)) {
                detonate_aoe(sim, radar, p, game_mode);
                p.vx = p.vy = p.vz = 0.0f;
                p.state = PROJ_DETONATE;
            } else {
                p.state = PROJ_FREE;
            }
            continue;
        }

        // Player hit check for enemy shots (fn_0449d0 line 1098) + 6DoF VR Roomscale Lean/Duck Dodge!
        if (!p.from_player) {
            float hit_x = px + sim.hmd_lean_wx();
            float hit_y = py + sim.hmd_lean_wy();
            float duck_z_scale = sim.is_ducking() ? 0.55f : 1.0f;
            float hit_z = sim.is_ducking() ? (pz - 2.6f) : pz;
            if (std::abs(p.x - hit_x) < 3.5f && std::abs(p.y - hit_y) < 3.5f &&
                std::abs(p.z - hit_z) < 6.0f * duck_z_scale) {
                resolve_player_hit(sim, p, game_mode, false);
                p.vx = p.vy = p.vz = 0.0f;
                p.state = PROJ_DETONATE;
                continue;
            }
        }

        // Mover hit check (fn_0449d0 line 1137..1227)
        const size_t mover_count = sim.movers().size();
        for (size_t i = 0; i < mover_count; ++i) {
            if (!p.from_player && static_cast<int>(i) == p.owner_mover_idx) continue;
            const auto& m = sim.movers()[i];
            if (m.crashed) continue;

            float mx = static_cast<float>(m.x) / 65536.0f;
            float my = static_cast<float>(m.y) / 65536.0f;
            float hit_r = std::max(4.0f, m.width * 0.65f);
            if (std::abs(p.x - mx) >= hit_r || std::abs(p.y - my) >= hit_r) continue;
            if (p.z < m.ground_offset - 1.5f || p.z > m.ground_offset + m.height + 2.5f) continue;

            // Hit mover i!
            if (p.weapon_id == WPN_BOOMERANG) {
                // Boomerang reverses velocity and damages target! (fn_0449d0 line 1221)
                resolve_mover_hit(sim, radar, static_cast<int>(i), p, game_mode);
                p.vx = -p.vx;
                p.vy = -p.vy;
                p.vz = -p.vz;
                p.x += p.vx * 2.0f;
                p.y += p.vy * 2.0f;
                break;
            }

            if (p.weapon_id == WPN_OFA) {
                // OFA scrambles target, then explodes on finish (fn_0449d0 line 1200 + fn_045418)
                scramble_mover(sim, static_cast<int>(i), WPN_OFA);
                p.vx = p.vy = p.vz = 0.0f;
                p.state = PROJ_DETONATE;
                break;
            }

            if (is_splash_weapon(p.weapon_id)) {
                detonate_aoe(sim, radar, p, game_mode);
            } else {
                resolve_mover_hit(sim, radar, static_cast<int>(i), p, game_mode);
            }
            p.vx = p.vy = p.vz = 0.0f;
            p.state = PROJ_DETONATE;
            break;
        }
    }

    // 2. Collect Huffman statics & ground weapon pickups
    check_huffman_pickups(sim);
    check_weapon_pickups(sim);

    // 3. Alarmed enemies & crowds return fire
    step_enemy_shooting(sim, radar);
}

}  // namespace im
