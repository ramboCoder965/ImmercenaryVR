#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/opera_vfs.h"
#include "assets/radar_maps.h"
#include "core/log.h"
#include "game/encounters.h"
#include "game/final_encounter.h"
#include "game/overworld_app.h"
#include "game/save_state.h"
#include "game/shell.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <vector>

#define CHECK(cond, msg)                                                                  \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg);          \
            return 1;                                                                     \
        }                                                                                 \
    } while (0)

int main() {
    im::OperaVfs vfs;
    bool opened = vfs.open_first_valid({
        "build/disc-eu-img/Immercenary (Europe).bin",
        "extracted",
        "build/disc-eu",
    });
    CHECK(opened, "open retail Europe disc");

    // -------------------------------------------------------------------------
    // 1. Territory Detection (0x01ec44) & NoEncounter / P1E Radar Map Switching
    // -------------------------------------------------------------------------
    im::RadarMaps radar;
    CHECK(radar.load(vfs), "load Near/Far + NoEncounter + P1E radar maps");
    CHECK(radar.has_no_encounter_maps(), "NoEncounterNear/FarHUD.Maps loaded");
    CHECK(radar.has_p1e_maps(), "P1ENear/FarHUD.Maps loaded");

    // All 8 lieutenant territories use normal NearHUD when flags == 0xff8 (all alive)
    struct TerritoryCell { int cid; uint32_t bit; int cx; int cy; const char* name; };
    const TerritoryCell territories[8] = {
        {6,  0x008u,  5,  5, "Medusa"},
        {7,  0x010u, 13, 13, "Tesla"},
        {8,  0x020u,  1, 14, "Balkan"},
        {9,  0x040u,  8,  9, "Silva"},
        {10, 0x080u, 13,  2, "Fly"},
        {11, 0x100u,  8,  2, "Riberto"},
        {12, 0x200u,  1,  7, "Chameleon"},
        {13, 0x400u, 10,  5, "Chance"},
    };
    for (const auto& tc : territories) {
        CHECK(!im::RadarMaps::cell_uses_no_encounter(tc.cx, tc.cy, 0xff8u), "alive territory uses NearHUD");
        CHECK(im::RadarMaps::cell_uses_no_encounter(tc.cx, tc.cy, 0xff8u ^ tc.bit), "cleared territory uses NoEncounter");
    }
    // City power off forces NoEncounter everywhere
    CHECK(im::RadarMaps::cell_uses_no_encounter(0, 0, 0xff8u, true), "city power off forces NoEncounter");

    // Verify real disc pixel transitions when Medusa & Silva territories are cleared:
    //   Medusa (cx 4..7, cy 4..7):   PR_ENCOUNTER -> PR_OPEN  (raw 3 -> 1)
    //   Silva  (cx 7..10, cy 8..10): PR_ENCOUNTER -> PR_SOLID (raw 3 -> 0)
    auto count_territory_changes = [&](int cx0, int cx1, int cy0, int cy1, uint32_t clear_bit,
                                       int& enc_to_open, int& enc_to_solid) {
        enc_to_open = 0;
        enc_to_solid = 0;
        radar.set_mode(im::RadarMapMode::Overworld);
        for (int cy = cy0; cy <= cy1; ++cy) {
            for (int cx = cx0; cx <= cx1; ++cx) {
                int32_t base_wx = 2146 - (cx + 1) * 256;
                int32_t base_wy = -1483 + cy * 256;
                radar.look_from(base_wx + 128, base_wy + 128);
                for (int dy = 0; dy < 256; dy += 8) {
                    for (int dx = 0; dx < 256; dx += 8) {
                        int32_t wx = base_wx + dx;
                        int32_t wy = base_wy + dy;
                        radar.set_lieutenant_flags(0xff8u);
                        int before = radar.probe_at(wx, wy);
                        radar.set_lieutenant_flags(0xff8u ^ clear_bit);
                        int after = radar.probe_at(wx, wy);
                        if (before == im::PR_ENCOUNTER && after == im::PR_OPEN) ++enc_to_open;
                        if (before == im::PR_ENCOUNTER && after == im::PR_SOLID) ++enc_to_solid;
                    }
                }
            }
        }
    };
    int med_open = 0, med_solid = 0;
    count_territory_changes(4, 7, 4, 7, 0x008u, med_open, med_solid);
    CHECK(med_open > 50, "clearing Medusa turns PR_ENCOUNTER tiles to PR_OPEN");

    int silva_open = 0, silva_solid = 0;
    count_territory_changes(7, 10, 8, 10, 0x040u, silva_open, silva_solid);
    CHECK(silva_solid > 100, "clearing Silva turns PR_ENCOUNTER tiles to PR_SOLID (3->0)");

    // Verify P1ENearHUD.Maps has zero encounter sites
    radar.set_mode(im::RadarMapMode::FinalEncounterP1E);
    int p1e_enc_count = 0;
    for (int wy = -1200; wy <= 2200; wy += 64) {
        for (int wx = -1600; wx <= 1800; wx += 64) {
            radar.look_from(wx, wy);
            if (radar.probe_at(wx, wy) == im::PR_ENCOUNTER) ++p1e_enc_count;
        }
    }
    CHECK(p1e_enc_count == 0, "P1ENearHUD.Maps has zero PR_ENCOUNTER sites");
    std::printf("[PASS] 0x01ec44 territory switching: Medusa(enc->open=%d), Silva(enc->solid=%d), P1E(enc=0)\n",
                med_open, silva_solid);

    // -------------------------------------------------------------------------
    // 2. Exact SetHomeBoxes (0x0226f0) & Loki Unlock Guard (fn_0223ec)
    // -------------------------------------------------------------------------
    const auto& boxes = im::RadarMaps::home_boxes();
    for (int i = 0; i < 8; ++i) {
        float cx = 0.5f * static_cast<float>(boxes[static_cast<size_t>(i)].min_x + boxes[static_cast<size_t>(i)].max_x);
        float cy = 0.5f * static_cast<float>(boxes[static_cast<size_t>(i)].min_y + boxes[static_cast<size_t>(i)].max_y);
        CHECK(im::RadarMaps::check_encounter_trigger(cx, cy, 0xff8u) == boxes[static_cast<size_t>(i)].cid,
              "lieutenant home box triggers when alive");
        CHECK(im::RadarMaps::check_encounter_trigger(cx, cy, 0xff8u ^ boxes[static_cast<size_t>(i)].flag_bit) == -1,
              "lieutenant home box silent once defeated");
    }
    float loki_x = 0.5f * static_cast<float>(boxes[8].min_x + boxes[8].max_x);
    float loki_y = 0.5f * static_cast<float>(boxes[8].min_y + boxes[8].max_y);
    CHECK(im::RadarMaps::check_encounter_trigger(loki_x, loki_y, 0xff8u) == -1,
          "Loki locked while lieutenants alive");
    CHECK(im::RadarMaps::check_encounter_trigger(loki_x, loki_y, 0x808u) == -1,
          "Loki still locked with even 1 lieutenant (Medusa) alive");
    CHECK(im::RadarMaps::check_encounter_trigger(loki_x, loki_y, 0x800u) == 14,
          "Loki unlocks once all 8 lieutenants (0x7f8) defeated");
    std::printf("[PASS] SetHomeBoxes (0x0226f0) + Loki 0x7f8 unlock guard verified\n");

    // -------------------------------------------------------------------------
    // 3. All 9 Lieutenant Boss Arenas Load & Decode Cleanly from Retail Disc
    // -------------------------------------------------------------------------
    for (int cid = 6; cid <= 14; ++cid) {
        im::WorldB3D b3d;
        im::WorldCelBank cels;
        CHECK(im::EncounterManager::load_arena_assets(cid, vfs, b3d, cels), "load boss arena assets");
        const auto* sp = im::EncounterManager::spec_for_cid(cid);
        CHECK(sp != nullptr, "boss spec exists");
        if (sp->format != im::ArenaB3DFormat::OverworldInPlace) {
            CHECK(!b3d.quads.empty(), "instanced boss arena has 3D wall quads");
            CHECK(cels.slot_count() > 0, "instanced boss arena has decoded wall CELs");
            im::RgbaImage img;
            CHECK(cels.decode_wall_tex(0, img) && img.w > 0 && img.h > 0, "boss wall tex 0 decodes to RGBA");
        }
        std::printf("  [ARENA OK] cid=%2d %-10s quads=%3zu cels=%2d\n",
                    cid, sp->name, b3d.quads.size(), cels.slot_count());
    }

    // -------------------------------------------------------------------------
    // 4. Overworld Lieutenant Refusal (0x00b518) vs Full 9-Boss Progression
    // -------------------------------------------------------------------------
    im::OverworldApp app;
    CHECK(app.load_assets(vfs, true), "OverworldApp load_assets");

    // 4a. Test overworld refusal: spawn Medusa (cid 6) in overworld and hit with lethal damage -> d resets to 0x1000!
    CHECK(!app.sim().in_encounter(), "starts outside encounter");
    int ow_lt_idx = app.sim().spawn_boss_mover(6, 11, app.sim().player_x() + 10.0f, app.sim().player_y(), 0.0f);
    auto& ow_lt = app.sim().movers()[static_cast<size_t>(ow_lt_idx)];
    ow_lt.d = 0x1000;  // low HP
    // Fire standard laser straight at Medusa in the overworld
    im::PlayerInput fire_in{};
    fire_in.fire = true;
    fire_in.fire_pressed = true;
    fire_in.use_aim_ray = true;
    fire_in.aim_origin_wx = app.sim().player_x();
    fire_in.aim_origin_wy = app.sim().player_y();
    fire_in.aim_origin_wz = 5.0f;
    fire_in.aim_dir_wx = 1.0f;
    fire_in.aim_dir_wy = 0.0f;
    fire_in.aim_dir_wz = 0.0f;
    for (int t = 0; t < 25; ++t) {
        app.sim().step_tick(fire_in, app.floor(), app.radar());
        fire_in.fire_pressed = false;
    }
    CHECK(!app.sim().movers()[static_cast<size_t>(ow_lt_idx)].crashed,
          "overworld lieutenant refuses to die (0x00b518)");
    CHECK(app.sim().movers()[static_cast<size_t>(ow_lt_idx)].d == 0x1000,
          "overworld lieutenant Defense reset to 0x1000");
    std::printf("[PASS] CrashMover 0x00b518 overworld lieutenant refusal verified (d=0x1000)\n");

    // 4b. Defeat ALL 9 lieutenants in order (Medusa..Chance, then Loki -> auto-triggers p1e!)
    // Give player high earned DOA so we don't die during boss gimmick ticks
    app.sim().save().dmax = app.sim().save().d = 100 << 16;
    app.sim().save().omax = app.sim().save().o = 110 << 16;
    app.sim().save().amax = app.sim().save().a = 95 << 16;

    for (int cid = 6; cid <= 14; ++cid) {
        CHECK(app.sim().save().is_lieutenant_alive(cid), "lieutenant initially alive");
        CHECK(!im::EncounterManager::lieutenant_gone(cid, app.sim().save().flags), "LieutenantGone false");
        CHECK(app.enter_boss_encounter(cid), "enter boss encounter");
        CHECK(app.shell().mode() == im::ShellMode::BossEncounter, "shell mode is BossEncounter");
        CHECK(app.encounters().is_active() && app.encounters().active_cid() == cid, "encounter manager active");

        // Step 30 ticks of live boss AI & gimmicks (1/2 sec)
        im::PlayerInput idle{};
        for (int t = 0; t < 30; ++t) {
            app.update(im::WorldSim::kTickDt, idle);
        }
        CHECK(app.encounters().is_active(), "boss encounter still active after 30 ticks");

        // Check Fly's aerial offset and Loki's Raven ally
        int bidx = app.encounters().boss_mover_index();
        CHECK(bidx >= 0 && static_cast<size_t>(bidx) < app.sim().movers().size(), "valid boss mover index");
        if (cid == 10) {
            CHECK(app.sim().movers()[static_cast<size_t>(bidx)].ground_offset > 1.0f, "Fly hovers airborne");
        }
        if (cid == 14) {
            CHECK(app.encounters().ally_mover_index() >= 0, "Loki spawns with Raven ally");
        }

        // Defeat the boss directly via combat damage (clear invulnerability window if active)
        auto& boss = app.sim().movers()[static_cast<size_t>(bidx)];
        boss.invulnerable = false;
        boss.d = 0x4000;  // 0.25 HP
        float bx = static_cast<float>(boss.x) / 65536.0f;
        float by = static_cast<float>(boss.y) / 65536.0f;
        float bz = boss.ground_offset + boss.height * 0.5f;
        float dx = bx - app.sim().player_x();
        float dy = by - app.sim().player_y();
        float dz = bz - app.sim().player_eye_z();
        im::PlayerInput kill_in{};
        kill_in.fire = true;
        kill_in.fire_pressed = true;
        kill_in.use_aim_ray = true;
        kill_in.aim_origin_wx = app.sim().player_x();
        kill_in.aim_origin_wy = app.sim().player_y();
        kill_in.aim_origin_wz = app.sim().player_eye_z();
        kill_in.aim_dir_wx = dx;
        kill_in.aim_dir_wy = dy;
        kill_in.aim_dir_wz = dz;

        bool ended = false;
        for (int t = 0; t < 240; ++t) {
            app.update(im::WorldSim::kTickDt, kill_in);
            kill_in.fire_pressed = false;
            if (app.shell().mode() != im::ShellMode::BossEncounter) {
                ended = true;
                break;
            }
        }
        CHECK(ended, "boss encounter completed after boss crashed");
        CHECK(!app.sim().save().is_lieutenant_alive(cid), "defeated lieutenant bit cleared in flags");
        CHECK(im::EncounterManager::lieutenant_gone(cid, app.sim().save().flags), "LieutenantGone true after defeat");
        if (cid < 14) {
            CHECK(app.shell().mode() == im::ShellMode::Overworld, "returned to Overworld after lieutenant");
        } else {
            // Defeating Loki (bit 11) with all 8 lieutenants down auto-launches p1e!
            CHECK((app.sim().save().flags & 0xff8u) == 0, "all 9 lieutenant bits cleared");
            CHECK(app.shell().mode() == im::ShellMode::FinalEncounter, "Loki defeat auto-launches FinalEncounter (p1e)");
            CHECK(app.final_encounter().is_active(), "FinalEncounter active after Loki defeat");
        }
    }
    std::printf("[PASS] All 9 Lieutenant Encounters defeated -> Loki defeat transitioned straight into p1e!\n");

    // -------------------------------------------------------------------------
    // 5. Final Encounter (p1e): Form Chooser (0x0052a4) & All 3 Endings
    // -------------------------------------------------------------------------
    im::WorldB3D p1e_b3d;
    CHECK(p1e_b3d.load(vfs, "Perfect/P1EncWorld.B3D"), "load P1EncWorld.B3D");
    CHECK(p1e_b3d.quads.size() > 8000 && p1e_b3d.failed_ranges == 0, "P1EncWorld.B3D quad count & 0 failures");

    // Exact 0x0052a4 stat-to-form mapping + tie-breaking
    {
        im::SaveState st{};
        im::Rand3DO rng(42);
        st.dmax = 80 << 16; st.omax = 100 << 16; st.amax = 70 << 16;
        CHECK(im::FinalEncounter::choose_perfect_one_form(st, rng) == im::FinalEncounter::kCidMale,
              "highest Offense -> PerfectMale (16)");

        st.dmax = 110 << 16; st.omax = 90 << 16; st.amax = 80 << 16;
        CHECK(im::FinalEncounter::choose_perfect_one_form(st, rng) == im::FinalEncounter::kCidFemale,
              "highest Defense -> PerfectFemale (17)");

        st.dmax = 80 << 16; st.omax = 90 << 16; st.amax = 120 << 16;
        CHECK(im::FinalEncounter::choose_perfect_one_form(st, rng) == im::FinalEncounter::kCidRobot,
              "highest Agility -> PerfectRobot (18)");

        st.dmax = 100 << 16; st.omax = 100 << 16; st.amax = 100 << 16;
        std::set<int> seen;
        for (int i = 0; i < 60; ++i) seen.insert(im::FinalEncounter::choose_perfect_one_form(st, rng));
        CHECK(seen.size() == 3, "3-way tie selects across all 3 forms");
    }

    // Test defeating ALL 3 Perfect One forms end-to-end -> ending_id 0/1/2 -> P1*Death.strm -> GameWin.strm!
    struct EndingCase {
        int32_t d, o, a;
        int expect_cid;
        uint8_t expect_eid;
        float expect_reloc_x, expect_reloc_y;
        const char* expect_film;
    };
    const EndingCase cases[3] = {
        {80 << 16, 120 << 16, 70 << 16, 16, 0,   0.0f,    0.0f, "Perfect/Film/P1MaleDeath.strm"},
        {120 << 16, 80 << 16, 70 << 16, 17, 1, 500.0f,  425.0f, "Perfect/Film/P1FemaleDeath.strm"},
        {80 << 16, 70 << 16, 120 << 16, 18, 2, 500.0f, -600.0f, "Perfect/Film/P1RobotDeath.strm"},
    };

    for (const auto& ec : cases) {
        // Ensure death film exists on retail disc
        CHECK(vfs.exists(ec.expect_film), "ending death film exists on disc");
        CHECK(im::FinalEncounter::death_film_vfs_path(ec.expect_eid) == ec.expect_film, "death film path matches");

        im::OverworldApp p1_app;
        CHECK(p1_app.load_assets(vfs, true), "load OverworldApp for p1e case");
        p1_app.sim().save().dmax = ec.d;
        p1_app.sim().save().omax = ec.o;
        p1_app.sim().save().amax = ec.a;
        p1_app.sim().save().flags &= ~0xff8u;  // all 9 lieutenants dead

        CHECK(p1_app.enter_final_encounter(false), "enter FinalEncounter");
        CHECK(p1_app.shell().mode() == im::ShellMode::FinalEncounter, "mode is FinalEncounter");
        CHECK(p1_app.final_encounter().form_cid() == ec.expect_cid, "chosen Perfect One form matches stat");
        CHECK(p1_app.final_encounter().stage() == im::PerfectOneStage::Approach, "starts in Approach stage");
        CHECK(p1_app.radar().mode() == im::RadarMapMode::FinalEncounterP1E, "radar switched to P1E maps");

        int bidx = p1_app.final_encounter().boss_mover_index();
        CHECK(bidx >= 0, "Perfect One mover spawned");
        CHECK(p1_app.sim().movers()[static_cast<size_t>(bidx)].dmax == im::SaveState::kMaxStatF16,
              "Perfect One has 128.0 Dmax");

        // Approach within 128u of central Spire (0, 0) to trigger exact fn_01b9d8 awakening & relocation!
        p1_app.sim().teleport_player(0.0f, -80.0f, 90.0f);
        im::PlayerInput idle{};
        p1_app.update(im::WorldSim::kTickDt, idle);
        CHECK(p1_app.final_encounter().stage() == im::PerfectOneStage::Battle, "awakened into Battle stage");
        float reloc_x = static_cast<float>(p1_app.sim().movers()[static_cast<size_t>(bidx)].x) / 65536.0f;
        float reloc_y = static_cast<float>(p1_app.sim().movers()[static_cast<size_t>(bidx)].y) / 65536.0f;
        CHECK(std::abs(reloc_x - ec.expect_reloc_x) < 2.0f && std::abs(reloc_y - ec.expect_reloc_y) < 2.0f,
              "exact fn_01b9d8 form relocation coordinates");

        // Move close to Perfect One and track her/him dynamically with lethal shots
        p1_app.sim().teleport_player(reloc_x, reloc_y - 12.0f, 90.0f);
        auto& p1 = p1_app.sim().movers()[static_cast<size_t>(bidx)];
        p1.invulnerable = false;
        p1.d = 0x4000;

        bool won = false;
        for (int t = 0; t < 240; ++t) {
            im::PlayerInput kill_in{};
            if (static_cast<size_t>(bidx) < p1_app.sim().movers().size()) {
                auto& cur_p1 = p1_app.sim().movers()[static_cast<size_t>(bidx)];
                cur_p1.invulnerable = false;
                float bx = static_cast<float>(cur_p1.x) / 65536.0f;
                float by = static_cast<float>(cur_p1.y) / 65536.0f;
                float bz = cur_p1.ground_offset + cur_p1.height * 0.5f;
                kill_in.fire = true;
                kill_in.fire_pressed = (t % 12 == 0);
                kill_in.use_aim_ray = true;
                kill_in.aim_origin_wx = p1_app.sim().player_x();
                kill_in.aim_origin_wy = p1_app.sim().player_y();
                kill_in.aim_origin_wz = p1_app.sim().player_eye_z();
                kill_in.aim_dir_wx = bx - kill_in.aim_origin_wx;
                kill_in.aim_dir_wy = by - kill_in.aim_origin_wy;
                kill_in.aim_dir_wz = bz - kill_in.aim_origin_wz;
            }
            p1_app.update(im::WorldSim::kTickDt, kill_in);
            if (p1_app.shell().mode() == im::ShellMode::FilmTheater) {
                won = true;
                break;
            }
        }
        CHECK(won, "defeating Perfect One transitioned to FilmTheater");
        CHECK(p1_app.sim().save().ending_id() == ec.expect_eid, "SaveState::ending_id set to 0/1/2");
        CHECK(p1_app.sim().save().rank() == 1, "player promoted to Rank 1");
        CHECK(p1_app.film().is_open(), "P1*Death.strm opened in CinepakPlayer");

        // Advance past P1*Death.strm -> should chain automatically into GameWin.strm!
        im::FrontendInput skip{};
        skip.confirm = true;
        p1_app.update(im::WorldSim::kTickDt, idle, skip);
        CHECK(p1_app.shell().mode() == im::ShellMode::FilmTheater && p1_app.film().is_open(),
              "chained from P1*Death.strm straight into GameWin.strm");

        // Advance past GameWin.strm -> arrives at StatsScreen!
        p1_app.update(im::WorldSim::kTickDt, idle, skip);
        CHECK(p1_app.shell().mode() == im::ShellMode::StatsScreen, "returned to StatsScreen after GameWin.strm");

        std::printf("[PASS] p1e Ending %u (%s) -> reloc=(%.0f,%.0f) -> %s -> GameWin.strm -> StatsScreen\n",
                    static_cast<unsigned>(ec.expect_eid), im::FinalEncounter::form_name(ec.expect_cid),
                    reloc_x, reloc_y, ec.expect_film);
    }

    std::printf("\nALL PHASE 4 CHECKS PASSED!\n");
    return 0;
}
