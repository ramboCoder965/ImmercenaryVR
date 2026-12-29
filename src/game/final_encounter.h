#pragma once

#include "assets/b3d_loader.h"
#include "assets/opera_vfs.h"
#include "assets/radar_maps.h"
#include "game/save_state.h"
#include "game/world_sim.h"

#include <cstdint>
#include <string>

namespace im {

enum class FinalEncounterOutcome : int {
    Active = 0,
    Victory = 2,     // Perfect One defeated! ending_id written to SaveState (+0x8c bits 0..6)
    PlayerDied = 1,  // Player D <= 0 -> DeathScene
    Retreated = 3,   // Player exited via pause menu
};

enum class PerfectOneStage : int {
    Approach = 0,    // Waiting at central Spire (0, 0) until player enters <= 128u (fn_01b9d8)
    Battle = 1,      // Active fight against PerfectMale / PerfectFemale / PerfectRobot
    Defeated = 2,    // Victory beat before triggering ending film chain
};

// Native C++20 port of `p1e` (the Final Encounter executable):
//  - Loads Perfect/P1EncWorld.B3D + P1ENearHUD.Maps / P1EFarHUD.Maps + StartPositions.dat
//  - Exact 0x0052a4 form chooser (earned D -> Female 17, O -> Male 16, A -> Robot 18)
//  - Exact 0x01b9d8 approach/relocation script (Female -> (500, 425), Robot -> (500, -600))
//  - Form-specific AI (Male crab-rush, Female melt invulnerability, Robot flip parabola)
//  - Exact 0x0161b4 ending code writer -> P1{Male,Female,Robot}Death.strm + GameWin.strm!
class FinalEncounter {
public:
    static constexpr int kCidMale = 16;    // 0x10 -> ending 0
    static constexpr int kCidFemale = 17;  // 0x11 -> ending 1
    static constexpr int kCidRobot = 18;   // 0x12 -> ending 2

    // Exact port of p1e's 0x0052a4 form selector from SaveState::dmax, omax, amax.
    static int choose_perfect_one_form(const SaveState& save, Rand3DO& rng);

    // Exact mapping from form cid (16/17/18) to ending id (0/1/2) from 0x0161b4.
    static uint8_t ending_id_for_form(int cid);

    // Exact CinepakSubroutine 0x00000e9c death film path for ending_id (0, 1, 2).
    static std::string death_film_vfs_path(uint8_t ending_id);
    static const char* form_name(int cid);

    // Load P1EncWorld.B3D, switch RadarMaps to P1E maps, choose Perfect One form, and start battle.
    // Pass forced_form_cid (16=Male, 17=Female, 18=Robot) for Boss Rush practice, or -1 for exact 0x0052a4 selection.
    bool start(const OperaVfs& vfs, WorldSim& sim, RadarMaps& radar,
               bool use_random_start_pos = true, int forced_form_cid = -1);

    // Step Perfect One script & form-specific AI once per 60 Hz tick.
    FinalEncounterOutcome step_tick(WorldSim& sim, RadarMaps& radar);

    // Finalize P1E: write ending_id on Victory, restore overworld flags/radar cleanly.
    void finish(FinalEncounterOutcome outcome, WorldSim& sim, RadarMaps& radar,
                const WorldB3D& overworld_b3d, const MoversB3D& movers_b3d);

    bool is_active() const { return active_; }
    int form_cid() const { return form_cid_; }
    uint8_t ending_id() const { return ending_id_for_form(form_cid_); }
    PerfectOneStage stage() const { return stage_; }
    int boss_mover_index() const { return boss_mover_idx_; }
    const WorldB3D& p1e_world() const { return p1e_world_; }

private:
    void step_form_ai(MoverState& boss, WorldSim& sim);

    bool active_ = false;
    int form_cid_ = kCidMale;
    PerfectOneStage stage_ = PerfectOneStage::Approach;
    WorldB3D p1e_world_{};
    bool p1e_world_loaded_ = false;

    int boss_mover_idx_ = -1;
    uint64_t start_tick_ = 0;
    uint64_t victory_delay_ticks_ = 0;

    // Female liquid-metal melt state (DAT_0001a038 + 0x14: 0=normal, 1=melting, 2=puddle, 3=reforming)
    int female_melt_state_ = 0;
    uint64_t female_melt_timer_ = 0;

    // Robot flip-jump animation tick counter (fn_01aa40 lines 21484-21498)
    int robot_flip_tick_ = -1;
};

}  // namespace im
