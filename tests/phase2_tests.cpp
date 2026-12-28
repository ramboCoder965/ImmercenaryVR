#include "assets/font_loader.h"
#include "assets/opera_vfs.h"
#include "core/log.h"
#include "game/overworld_app.h"
#include "game/save_state.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace {

int g_fails = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        std::printf("  [PASS] %s\n", msg);
    } else {
        std::printf("  [FAIL] %s\n", msg);
        ++g_fails;
    }
}

}  // namespace

int main() {
    std::printf("=== Immercenary Native Decomp — Phase 2 Verification Suite ===\n");

    im::OperaVfs vfs;
    bool opened = vfs.open_first_valid({
        "build/disc-eu-img/Immercenary (Europe).bin",
        "extracted",
        "build/disc-eu",
    });
    check(opened, "Opened retail Europe disc image or extracted tree");
    if (!opened) return 1;

    // -----------------------------------------------------------------------
    // 1. Native 3-bit anti-aliased .font decoder (all 10 retail fonts, 851 glyphs)
    // -----------------------------------------------------------------------
    im::FontBank fonts;
    check(fonts.load_all(vfs) && fonts.loaded_count() == 10, "Loaded all 10 retail .font files");
    const im::ImmerFont* all_fonts[10] = {
        &fonts.led12, &fonts.message, &fonts.mon6, &fonts.mon8, &fonts.micr,
        &fonts.menu, &fonts.menu2, &fonts.narration, &fonts.stats12, &fonts.stats14,
    };
    int total_glyphs = 0;
    bool all_glyphs_exact = true;
    for (const auto* f : all_fonts) {
        int n = 0;
        if (!f->verify_all_glyphs(&n)) all_glyphs_exact = false;
        total_glyphs += n;
    }
    check(all_glyphs_exact && total_glyphs == 851,
          "All 851 glyphs across all 10 .font files decode consuming exact byte gaps");

    // -----------------------------------------------------------------------
    // 2. 512-byte SaveState layout, rank ladder, PlayerTier, GameTick, EndOfJump
    // -----------------------------------------------------------------------
    im::OverworldApp app;
    check(app.load_assets(vfs), "OverworldApp loaded full world + HUD + weapon icons");
    check(app.hud().weapon_icons().size() >= 12, "Decoded AllWeaponIcons CEL frames (>= 12)");

    {
        im::SaveState s1 = app.sim().save();
        check(s1.rank() == 255, "NewGame starts at rank 255");
        check(s1.d == 0x80000 && s1.o == 0x80000 && s1.a == 0xc0000, "NewGame DOA starts at 8.0 / 8.0 / 12.0");
        check(s1.flags == 0xff8u, "NewGame flags word is 0xff8 (9 lieutenants alive)");
        check(s1.alive[0] == 123 && s1.alive[1] == 64 && s1.alive[2] == 32 &&
              s1.alive[3] == 16 && s1.alive[4] == 8, "NewGame rithm populations match 123/64/32/16/8");
        check(s1.have_ammo(im::WPN_STANDARD) == 1 && s1.have_ammo(im::WPN_ANNABALLS) == 1 &&
              s1.have_ammo(im::WPN_ASHFLAY) == 1 && s1.have_ammo(im::WPN_CHAFF) == 1,
              "NewGame starting ammo counts match (Laser + Annaballs/Ashflay/Chaff)");
        check(s1.player_tier() == 1, "NewGame starts at difficulty tier 1");

        // 512-byte big-endian roundtrip
        uint8_t raw[512];
        s1.serialize(raw);
        check(raw[0x8c] == 255, "Serialized state word top byte (+0x8c) holds rank 255");
        im::SaveState s2;
        s2.deserialize(raw);
        uint8_t raw2[512];
        s2.serialize(raw2);
        check(std::memcmp(raw, raw2, 512) == 0, "512-byte SaveState roundtrip is bit-exact");

        // Rank promotion + PlayerTier scaling
        int next_r = s1.alloc_rank(255);
        check(next_r == 254 && s1.is_rank_in_use(254), "AllocRank(255) promotes to 254 and marks inUse");
        s1.set_rank(25);
        s1.dmax = s1.omax = s1.amax = 0x500000;  // 240 total DOA
        check(s1.player_tier() >= 4, "PlayerTier rises to >= 4 at rank 25 / 240 DOA");

        // GameTick Agility drain & game over at D=0
        int32_t spd = 0x100000;  // 16.0
        s1.a = 0x10000;
        check(!s1.game_tick(spd, 1, 0), "GameTick alive while D > 0");
        s1.d = 0;
        check(s1.game_tick(spd, 1, 0), "GameTick returns game over when D == 0");

        // Shell end-of-jump fold + crash penalty
        im::Rand3DO rng(42);
        int32_t prev_dmax = s1.dmax;
        s1.fold_end_of_jump(0x01u, rng);  // bit 0: -1.0 Dmax
        check(s1.stats_total.lost_or_jumps == 1 && s1.dmax == prev_dmax - 0x10000,
              "fold_end_of_jump increments Total Jumps and applies crash penalty");
    }

    // -----------------------------------------------------------------------
    // 3. Combat: Standard Laser, Crash, Rank Promotion, Huffman Collection
    // -----------------------------------------------------------------------
    {
        auto& sim = app.sim();
        auto& radar = app.radar();
        // Place a tier-1 Picasso mover (rank < 255) directly 15 units North of player
        sim.teleport_player(0.0f, -200.0f, 90.0f);
        radar.look_from(0, -200);
        im::MoverState target{};
        target.x = target.prev_x = 0 << 16;
        target.y = target.prev_y = (-185) << 16;
        target.cid = 1;  // Picasso
        target.rank = 200;
        target.crowd = -1;
        target.d = target.dmax = 0x20000;  // 2.0 HP
        target.o = target.omax = 0x40000;
        target.a = target.amax = 0x20000;
        target.width = 6.0f;
        target.height = 14.0f;
        sim.movers().clear();
        sim.movers().push_back(target);

        uint8_t rank_before = sim.save().rank();
        int32_t o_before = sim.save().o;
        bool fired = sim.combat().fire_player_weapon(sim, im::WPN_STANDARD, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f);
        check(fired && sim.save().o < o_before, "FireShot(STANDARD) launches bolt and spends Offense");

        // Advance ticks until hit, fire a second shot to crash target
        im::PlayerInput idle{};
        for (int t = 0; t < 25; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.save().stats_jump.damage_dealt > 0, "Standard laser hits mover and records Damage Given");

        // Aim second shot directly at mover's current position to crash it
        float tx = static_cast<float>(sim.movers()[0].x) / 65536.0f;
        float ty = static_cast<float>(sim.movers()[0].y) / 65536.0f;
        sim.combat().fire_player_weapon(sim, im::WPN_STANDARD, 0.0f, -198.0f, 5.0f,
                                        tx - 0.0f, ty - (-198.0f), 0.0f);
        for (int t = 0; t < 25; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.movers()[0].crashed && sim.movers()[0].huffman_available,
              "Crashed mover drops collectable Huffman static");
        check(sim.save().rank() < rank_before && sim.save().stats_jump.higher_crashes >= 1,
              "Crashing higher-ranked rithm promotes player rank and increments Higher Crashes");

        // Walk player onto crashed mover to collect Huffman static
        int32_t dmax_before = sim.save().dmax;
        int32_t alive_before = sim.save().alive[0];
        float hx = static_cast<float>(sim.movers()[0].x) / 65536.0f;
        float hy = static_cast<float>(sim.movers()[0].y) / 65536.0f;
        sim.teleport_player(hx, hy, 90.0f);
        sim.step_tick(idle, app.floor(), radar);
        check(!sim.movers()[0].huffman_available && sim.save().stats_jump.huffmans == 1 &&
              sim.save().dmax > dmax_before && sim.save().alive[0] == alive_before - 1,
              "Walking over Huffman static collects it (+DOA, +Huffmans, -population)");
    }

    // -----------------------------------------------------------------------
    // 4. All 12 Weapons Verification
    // -----------------------------------------------------------------------
    {
        auto& sim = app.sim();
        auto& radar = app.radar();
        im::PlayerInput idle{};
        sim.teleport_player(0.0f, -200.0f, 90.0f);
        radar.look_from(0, -200);

        // Give full ammo & high earned stats for testing all 12 algorithms
        sim.save().d = sim.save().dmax = 0x700000;
        sim.save().o = sim.save().omax = 0x700000;
        sim.save().a = sim.save().amax = 0x700000;
        for (int w = 1; w <= 12; ++w) sim.save().add_ammo(w);

        auto spawn_dummy = [&](float wx, float wy, int32_t hp = 0x100000) -> size_t {
            im::MoverState m{};
            m.x = m.prev_x = static_cast<int32_t>(wx * 65536.0f);
            m.y = m.prev_y = static_cast<int32_t>(wy * 65536.0f);
            m.cid = 0;
            m.rank = 255;
            m.crowd = -1;
            m.d = m.dmax = hp;
            m.width = 6.0f;
            m.height = 14.0f;
            sim.movers().push_back(m);
            return sim.movers().size() - 1;
        };

        // WPN 1: BOOMERANG (damages and stays reusable)
        sim.movers().clear();
        size_t idx = spawn_dummy(0.0f, -188.0f);
        uint8_t boom_ammo = sim.save().have_ammo(im::WPN_BOOMERANG);
        sim.combat().reset();
        check(sim.combat().fire_player_weapon(sim, im::WPN_BOOMERANG, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f),
              "WPN 1 BOOMERANG fires");
        for (int t = 0; t < 15; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.movers()[idx].d < 0x100000 && sim.save().have_ammo(im::WPN_BOOMERANG) == boom_ammo,
              "WPN 1 BOOMERANG deals damage and is non-consumable");

        // WPN 2: HEX (AoE splash damage)
        sim.movers().clear();
        size_t h1 = spawn_dummy(0.0f, -180.0f);
        size_t h2 = spawn_dummy(18.0f, -180.0f);
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_HEX, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f);
        for (int t = 0; t < 20; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.movers()[h1].d < 0x100000 && sim.movers()[h2].d < 0x100000,
              "WPN 2 HEX damages multiple movers in AoE blast");

        // WPN 3: NUKE (massive AoE + flash)
        sim.movers().clear();
        size_t n1 = spawn_dummy(0.0f, -170.0f, 0x300000);
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_NUKE, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f);
        for (int t = 0; t < 20; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.movers()[n1].crashed && sim.combat().nuke_flash_alpha() > 0.0f,
              "WPN 3 NUKE crashes target and triggers flash");

        // WPN 4: STUNYA (stuns target)
        sim.movers().clear();
        size_t st1 = spawn_dummy(0.0f, -188.0f);
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_STUNYA, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f);
        for (int t = 0; t < 15; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.movers()[st1].stunned, "WPN 4 STUNYA stuns mover");

        // WPN 5: PUSHYA (pushes mover away)
        sim.movers().clear();
        size_t pu1 = spawn_dummy(0.0f, -184.0f);
        int32_t old_py = sim.movers()[pu1].y;
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_PUSHYA, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f);
        for (int t = 0; t < 15; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.movers()[pu1].y != old_py, "WPN 5 PUSHYA shoves mover away");

        // WPN 6: ICE (AoE freeze + consumable)
        sim.movers().clear();
        size_t ic1 = spawn_dummy(0.0f, -184.0f);
        uint8_t ice_before = sim.save().have_ammo(im::WPN_ICE);
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_ICE, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f);
        for (int t = 0; t < 15; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.movers()[ic1].frozen && sim.save().have_ammo(im::WPN_ICE) == ice_before - 1,
              "WPN 6 ICE freezes mover and consumes 1 ammo");

        // WPN 7: OFA (scrambles then explodes for high offense-scaled damage)
        sim.movers().clear();
        size_t of1 = spawn_dummy(0.0f, -186.0f, 0x200000);
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_OFA, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f);
        for (int t = 0; t < 35; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.movers()[of1].d < 0x200000, "WPN 7 OFA scrambles and deals finishing AoE damage");

        // WPN 8: SWITCHYA (swaps player & target positions!)
        sim.movers().clear();
        sim.teleport_player(0.0f, -200.0f, 90.0f);
        size_t sw1 = spawn_dummy(0.0f, -182.0f);
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_SWITCHYA, 0.0f, -198.0f, 5.0f, 0.0f, 1.0f, 0.0f);
        for (int t = 0; t < 20; ++t) sim.step_tick(idle, app.floor(), radar);
        check(std::abs(sim.player_y() - (-182.0f)) < 4.0f &&
              std::abs(static_cast<float>(sim.movers()[sw1].y) / 65536.0f - (-200.0f)) < 4.0f,
              "WPN 8 SWITCHYA swaps player and mover positions");

        // WPN 9: ANNABALLS (+50 Offense surge)
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_ANNABALLS, 0, 0, 5, 0, 1, 0);
        check(sim.save().o == sim.save().omax + 0x320000, "WPN 9 ANNABALLS overcharges Offense (+50.0)");

        // WPN 10: ASHFLAY (+50 Agility surge)
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_ASHFLAY, 0, 0, 5, 0, 1, 0);
        check(sim.save().a == sim.save().amax + 0x320000, "WPN 10 ASHFLAY overcharges Agility (+50.0)");

        // WPN 11: CHAFF (blocks enemy standard shots)
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_CHAFF, 0, 0, 5, 0, 1, 0);
        check(sim.combat().is_chaff_active(sim.tick_count()), "WPN 11 CHAFF activates defensive shield");
        sim.movers().clear();
        sim.teleport_player(0.0f, -200.0f, 90.0f);
        size_t shooter = spawn_dummy(0.0f, -188.0f);
        int32_t d_before = sim.save().d;
        sim.combat().spawn_enemy_shot(sim, static_cast<int>(shooter), 0.0f, -200.0f, 5.0f);
        for (int t = 0; t < 20; ++t) sim.step_tick(idle, app.floor(), radar);
        check(sim.save().d == d_before, "WPN 11 CHAFF blocks incoming enemy standard shot");

        // WPN 12: PEMS (emergency teleport to DOAsys spire plaza)
        sim.teleport_player(400.0f, -400.0f, 0.0f);
        sim.combat().reset();
        sim.combat().fire_player_weapon(sim, im::WPN_PEMS, 400.0f, -400.0f, 5.0f, 1.0f, 0.0f, 0.0f);
        check(std::abs(sim.player_x() - 40.0f) < 1.0f && std::abs(sim.player_y() - (-40.0f)) < 1.0f,
              "WPN 12 PEMS teleports player to DOAsys Spire plaza");
    }

    // -----------------------------------------------------------------------
    // 5. World Weapon Pickup Collection & Pause Menu State Toggles
    // -----------------------------------------------------------------------
    {
        auto& sim = app.sim();
        auto& radar = app.radar();
        im::PlayerInput idle{};

        // Place a Boomerang pickup directly at player position in slot 0
        sim.teleport_player(0.0f, -200.0f, 90.0f);
        sim.save().pickups[0] = im::SaveState::pack_pickup_word(im::WPN_BOOMERANG, 0, -200, true, false);
        uint8_t before_cnt = sim.save().have_ammo(im::WPN_BOOMERANG);
        sim.step_tick(idle, app.floor(), radar);
        int wid = 0, wx = 0, wy = 0;
        bool present = false, taken = false;
        im::SaveState::unpack_pickup_word(sim.save().pickups[0], wid, wx, wy, present, taken);
        check(!present && taken && sim.save().have_ammo(im::WPN_BOOMERANG) == before_cnt + 1 &&
              sim.save().has_discovered_weapon(im::WPN_BOOMERANG),
              "PickUpWeapon collects ground pickup, adds ammo, and sets discovery flag");

        // Pause menu controls (DrawPauseRow)
        im::PlayerInput p_in{};
        p_in.toggle_pause = true;
        sim.step_tick(p_in, app.floor(), radar);
        check(sim.is_paused(), "Pause menu activates cleanly");

        bool music_before = sim.save().music_on();
        im::PlayerInput nav{};
        nav.menu_down = true;
        sim.step_tick(nav, app.floor(), radar);  // row 1: messages
        int msg_before = sim.save().message_verbosity();
        nav = {};
        nav.menu_select = true;
        sim.step_tick(nav, app.floor(), radar);
        check(sim.save().message_verbosity() == ((msg_before + 1) & 3),
              "Pause menu Row 1 cycles message verbosity");

        nav = {};
        nav.menu_down = true;
        sim.step_tick(nav, app.floor(), radar);  // row 2: music
        nav = {};
        nav.menu_select = true;
        sim.step_tick(nav, app.floor(), radar);
        check(sim.save().music_on() == !music_before, "Pause menu Row 2 toggles music bit");
    }

    if (g_fails == 0) {
        std::printf("\nALL PHASE 2 CHECKS PASSED!\n");
        return 0;
    }
    std::printf("\n%d PHASE 2 CHECK(S) FAILED!\n", g_fails);
    return 1;
}
