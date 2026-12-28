#include "assets/opera_vfs.h"
#include "audio/audio_engine.h"
#include "core/localization.h"
#include "game/doasys.h"
#include "game/overworld_app.h"
#include "game/shell.h"
#include "media/cinepak_player.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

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
    std::printf("=== Immercenary Native Decomp — Phase 3 Verification Suite ===\n");

    im::OperaVfs vfs;
    bool opened = vfs.open_first_valid({
        "build/disc-eu-img/Immercenary (Europe).bin",
        "extracted",
        "build/disc-eu",
    });
    check(opened, "Opened retail disc image or extracted tree");
    if (!opened) return 1;

    // -----------------------------------------------------------------------
    // 1. Optional Localization Toggle (Original vs English override)
    // -----------------------------------------------------------------------
    {
        auto& loc = im::Localization::instance();
        loc.register_english("test.jp_line", "WELCOME TO PERFECT");
        loc.set_language(im::Language::Original);
        check(std::string(loc.resolve("test.jp_line", "JP_ORIG")) == "JP_ORIG",
              "Localization::Original returns original disc string");
        loc.set_language(im::Language::English);
        check(std::string(loc.resolve("test.jp_line", "JP_ORIG")) == "WELCOME TO PERFECT",
              "Localization::English returns English translation override");
    }

    // -----------------------------------------------------------------------
    // 2. GameShell: Interlude Chooser, Effectiveness, 8-slot Save/Load
    // -----------------------------------------------------------------------
    {
        im::SaveState save{};
        im::Rand3DO rng(7);
        save.init_new_game(nullptr, rng);

        // Effectiveness formula (0x1c20)
        im::JumpStats st{};
        st.offense_spent = 10 << 16;
        st.damage_dealt = 30 << 16;
        st.damage_taken = 10 << 16;
        // 100 * (30 - 10) / (4 * 10) = 50
        check(im::GameShell::compute_effectiveness(st) == 50,
              "Effectiveness formula matches 100*(dealt-taken)/(4*spent) == 50");

        // Interlude chooser sequence (0x12a0)
        int i1 = im::GameShell::choose_next_interlude(save, rng);
        int i2 = im::GameShell::choose_next_interlude(save, rng);
        check(i1 == 2 && i2 == 3 && save.interludes[2] == 1 && save.interludes[3] == 1,
              "First two interludes are I01 (2) and I02 (3)");

        // Kill 7 lieutenants -> I23 (28) then I35 (35) (Raven trigger!)
        for (int lt = 6; lt <= 12; ++lt) save.clear_lieutenant_alive(lt);
        check(im::GameShell::count_dead_lieutenants(save.flags) == 7, "Counted 7 dead lieutenants");
        int i3 = im::GameShell::choose_next_interlude(save, rng);
        check(i3 == 28, "First lieutenant death triggers I23 (28)");

        // Verify chooser NEVER selects cut films 16..24 across 30 runs
        bool hit_cut = false;
        for (int k = 0; k < 30; ++k) {
            int idx = im::GameShell::choose_next_interlude(save, rng);
            if (!im::GameShell::film_exists_on_retail_disc(idx)) hit_cut = true;
        }
        check(!hit_cut, "Interlude chooser never selects cut films 16..24");
        check(save.interludes[35] >= 1, "Interlude chooser triggers I35 (35) when >6 lieutenants dead");

        // 8-slot save/load roundtrip on disk
        im::GameShell shell;
        std::filesystem::path tmp_dir = "build/test_saves_p3";
        std::error_code ec;
        std::filesystem::remove_all(tmp_dir, ec);
        shell.set_save_dir(tmp_dir);
        save.set_rank(142);
        check(shell.save_to_slot(2, save), "Saved 512-byte game state to slot 2");
        check(shell.save_slots()[1].occupied && shell.save_slots()[1].rank == 142 &&
              shell.save_slots()[1].label == "Mission 2 (142)",
              "Save slot 2 reports 'Mission 2 (142)'");
        im::SaveState loaded{};
        check(shell.load_from_slot(2, loaded) && loaded.rank() == 142 && loaded.interludes[2] == 1,
              "Loaded slot 2 restores rank and interlude ledger verbatim");
        std::filesystem::remove_all(tmp_dir, ec);
    }

    // -----------------------------------------------------------------------
    // 3. Native 44.1 kHz Audio Engine (AIFF SFX, Music, 3D Pan, 3 Spire Synths)
    // -----------------------------------------------------------------------
    im::AudioEngine audio;
    {
        check(audio.load_sfx_bank(vfs) && audio.loaded_sfx_count() == im::SFX_COUNT,
              "Loaded all 20 retail AIFF sound effects into 44.1 kHz bank");
        check(audio.play_music(vfs, "Perfect/Music/Menu.music", true),
              "Decoded and started streaming Perfect/Music/Menu.music");

        audio.play_sfx_3d(im::SFX_LASER, 30.0f, -180.0f, 5.0f, 0.0f, -200.0f, 6.0f, 90.0f, 0.9f);
        audio.set_spire_synth(im::SpireSynthKind::HealingSpire, 0.5f);

        std::vector<int16_t> mix_buf(2048 * 2, 0);
        audio.mix_stereo_i16(mix_buf.data(), 2048);
        int64_t energy = 0;
        for (int16_t s : mix_buf) energy += std::abs(s);
        check(energy > 100000, "44.1 kHz stereo mixer produces audible music + 3D SFX + HealingSpire synth");

        // Verify all 3 spire synths produce clean signal independently
        audio.stop_music();
        bool synths_ok = true;
        for (auto sk : {im::SpireSynthKind::GoodSpire, im::SpireSynthKind::BadSpire, im::SpireSynthKind::HealingSpire}) {
            audio.set_spire_synth(sk, 0.6f);
            std::fill(mix_buf.begin(), mix_buf.end(), 0);
            audio.mix_stereo_i16(mix_buf.data(), 1024);
            int64_t e = 0;
            for (int16_t s : mix_buf) e += std::abs(s);
            if (e < 10000) synths_ok = false;
        }
        check(synths_ok, "All 3 procedural Spire Synths (Good, Bad, Healing) generate audio");
        audio.set_spire_synth(im::SpireSynthKind::None, 0.0f);
    }

    // -----------------------------------------------------------------------
    // 4. Cinepak DataStream Video + SDX2 Audio + Marker Seeking
    // -----------------------------------------------------------------------
    {
        im::CinepakPlayer player;
        check(player.open(vfs, "Perfect/Film/Opening.strm", -1, false),
              "Opened standalone film Perfect/Film/Opening.strm");
        audio.clear_stream_queue();
        bool f1 = player.step_frame(&audio);
        bool f2 = player.step_frame(&audio);
        check(f1 && f2 && player.width() > 0 && player.height() > 0 && player.frames_decoded() == 2,
              "Decoded Cinepak video frames from Opening.strm");
        check(audio.queued_stream_frames() > 0, "Decoded & queued SDX2 audio from Opening.strm");

        // Authentic 3DO ordered dither decode
        check(player.open(vfs, "Perfect/Film/I01.strm", -1, true) && player.step_frame(nullptr),
              "Decoded I01.strm with authentic 3DO RGB555 ordered dithering");

        // Multi-film container with DACQ/MTBL marker seeking
        check(player.open(vfs, "Perfect/Film/BalkanFiles", 20000, false) &&
              !player.markers().empty() && player.step_frame(nullptr),
              "Parsed DACQ/MTBL markers and decoded frame at marker 20000 in BalkanFiles");

        // SpeechStream SDX2 audio extraction (Goner line 0 @ seek 1,000,000)
        std::vector<uint8_t> sp_raw;
        check(vfs.read_file("Perfect/Stream/SpeechStream", sp_raw), "Read Perfect/Stream/SpeechStream");
        std::vector<int16_t> sp_pcm;
        int sr = 0, ch = 0;
        check(im::CinepakPlayer::extract_sdx2_segment(sp_raw, im::DoasysEngine::speech_seek_time(0, 0),
                                                      sp_pcm, sr, ch) &&
              sp_pcm.size() > 10000 && sr == 22050,
              "Extracted 22 kHz SDX2 voice line from SpeechStream (Goner greeting)");
    }

    // -----------------------------------------------------------------------
    // 5. DOAsys Spire & Lip-Sync Conversation Engine (`SpeechSubroutine`)
    // -----------------------------------------------------------------------
    {
        im::DoasysEngine doasys;
        check(doasys.load_assets(vfs), "Loaded SpeechSubroutine tables & all 7 All<Name>Marks files");
        check(doasys.rule_count() == 323, "Loaded exact 323 letter-to-sound rules from SpeechSubroutine");
        check(doasys.total_marks_lines() == 331 && doasys.total_marks_words() == 3794,
              "Parsed exact 331 dialogue lines and 3,794 timed words across all 7 Marks files");

        // Verify text -> phonemes -> mouth shapes
        std::string ph = doasys.translate_phonemes("why did you come here");
        auto mouths = doasys.phonemes_to_mouth_positions(ph);
        bool has_active_mouth = false;
        for (int mp : mouths) {
            if (mp >= 0 && mp < 18) has_active_mouth = true;
        }
        check(!ph.empty() && has_active_mouth, "Letter-to-sound & viseme mapper produces live mouth shapes");

        // Verify Raven interlude-35 override + Medusa mask-out + Spire healing
        im::SaveState save{};
        im::Rand3DO rng(123);
        save.init_new_game(nullptr, rng);
        save.interludes[35] = 1;  // Played I35.strm once -> forces Raven (15) & sets byte to 2
        save.d = 0x20000;
        doasys.enter_spire(save, rng);
        check(doasys.video_char() == 15 && save.interludes[35] == 2,
              "Interlude 35 == 1 forces DOAsys video character to Raven (15) and sets ledger byte to 2");
        check(doasys.rank_to_character(13) == 15 && doasys.rank_to_character(99) == 0xff,
              "RankToCharacter maps rank 13 -> video_char and rejects non-talker ranks");

        // Spire heals +0.25 D/O/A per tick up to earned max
        int32_t d_before = save.d;
        doasys.tick_spire(save, 1.0f / 60.0f, rng);
        check(save.d > d_before, "DOAsys Spire heals player D/O/A toward earned max");

        // Start talking-head conversation with Goner (0) & decode AllGonerSpeech.aanim
        check(doasys.start_conversation(vfs, 0, rng, &audio, false) &&
              doasys.in_conversation() && doasys.active_face_frames().size() == 70,
              "Started Goner DOA conversation and decoded all 70 AllGonerSpeech.aanim cels");
        doasys.tick_spire(save, 0.35f, rng);
        check(doasys.current_face_frame() != nullptr && !doasys.current_subtitle().empty(),
              "Lip-sync selects live animated mouth frame & dialogue subtitle");

        // Verify boss conversation produces valid *Files Cinepak seek
        check(doasys.start_conversation(vfs, 8, rng, nullptr, false), "Started Balkan (8) video conversation");
        std::string boss_film;
        uint32_t boss_seek = 0;
        check(doasys.select_menu_entry(vfs, 0, nullptr, boss_film, boss_seek) &&
              boss_film == "Perfect/Film/BalkanFiles" && boss_seek >= 20000,
              "Boss DOA question resolves to BalkanFiles Cinepak marker seek");
    }

    // -----------------------------------------------------------------------
    // 6. Front-End CEL Artwork & OverworldApp Integration
    // -----------------------------------------------------------------------
    {
        im::OverworldApp app;
        check(app.load_assets(vfs, false), "OverworldApp loads full Phase 1-3 asset stack");
        check(app.shell().mode() == im::ShellMode::TitleMenu, "Starts cleanly at TitleMenu");
        check(app.frontend().has_title_art() && app.frontend().has_stats_art(),
              "Decoded TitleScreen.3cel, StatsPage1.cel, and StatsPage2.cel");
    }

    if (g_fails == 0) {
        std::printf("\nALL PHASE 3 CHECKS PASSED!\n");
        return 0;
    }
    std::printf("\n%d PHASE 3 CHECK(S) FAILED!\n", g_fails);
    return 1;
}
