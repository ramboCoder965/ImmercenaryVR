#pragma once

#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/opera_vfs.h"
#include "audio/audio_engine.h"
#include "game/save_state.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace im {

struct TimedWord {
    uint32_t time_ticks = 0;  // 240 Hz stream ticks
    std::string word;
};

struct SpeechLine {
    std::vector<TimedWord> words;
    std::string full_text;
};

struct LtsRule {
    std::string match;
    std::string phonemes;
};

struct DoaMenuEntry {
    int question_idx = 0;   // 0 = WHAT/WHO IS, 1 = WHERE IS, -1 = NEVER MIND, -2 = GOODBYE
    int subject_idx = -1;   // 0..24
    int line_index = -1;    // Marks line index (for speakers) or film slot n (for bosses)
    std::string label;
};

// Native C++20 port of `SpeechSubroutine` (DOA menu, 323 letter-to-sound rules, 44-entry
// mouth-shape map, All<Name>Marks, All<Name>Speech.aanim, SpeechStream SDX2 seeking) and
// `p`'s DOAsys Spire (LoadDOAsys 0x00d754, DOAsysFrame 0x00f1f8, RankToCharacter 0x00f42c).
class DoasysEngine {
public:
    static constexpr int kSpeakerCount = 7;   // Goner, Picasso, Tork, Kilroy, Venus, David, Riberto
    static constexpr int kSubjectCount = 25;
    static constexpr int kAnswerRows = 22;
    static constexpr uint8_t kNoAnswer = 0x63;
    static constexpr int kRestMouthPos = 18;  // cel 36 -> position 18

    static const char* character_name(int char_id);
    static const char* speaker_name(int speaker_idx);
    static uint32_t speech_seek_time(int speaker_idx, int line_idx) {
        return 1000000u * static_cast<uint32_t>(speaker_idx + 1) + 10000u * static_cast<uint32_t>(line_idx);
    }
    static uint32_t boss_film_seek_time(int answer_byte, int question_idx) {
        int n = std::max(0, answer_byte + question_idx - 1);
        return 20000u + 10000u * static_cast<uint32_t>(n);
    }
    static std::string boss_film_vfs_path(int char_id);

    // Load SpeechSubroutine tables (323 LTS rules, 44 mouth shapes, 22x50 DOA answers)
    // and all 7 All<Name>Marks files directly from OperaVfs.
    bool load_assets(const OperaVfs& vfs);
    bool is_loaded() const { return loaded_; }

    // Text -> Phonemes -> Mouth Position (0x3434, 0x10b0, 0x9090)
    static std::string normalise_text(const std::string& text);
    std::string translate_phonemes(const std::string& text) const;
    std::vector<int> phonemes_to_mouth_positions(const std::string& phonemes) const;
    int shape_to_mouth_pos(int shape) const;

    // Spire session setup (LoadDOAsys 0x00d754)
    void enter_spire(SaveState& save, Rand3DO& rng);
    // Heal +0.25 D/O/A per tick while inside DOAsys Spire (0x00d110)
    void tick_spire(SaveState& save, float dt_sec, Rand3DO& rng);
    void exit_spire();

    // RankToCharacter (0x00f42c): rank 13 -> video_char, 14 -> crowd_a, 15 -> crowd_b, else 255.
    // Also enforces Medusa (id 6) mask-out (0x00f3e8).
    int rank_to_character(int rank) const;

    // Start a DOA conversation with character id (0..5, 7..15).
    // Loads the speaker's face animation & speaks their greeting!
    bool start_conversation(const OperaVfs& vfs, int char_id, Rand3DO& rng,
                            AudioEngine* audio = nullptr, bool random_filter = true);
    void end_conversation();

    // Select a menu entry in the active conversation.
    // If a boss film should play, sets `out_boss_film_path` & `out_boss_seek_time`.
    bool select_menu_entry(const OperaVfs& vfs, int entry_idx, AudioEngine* audio,
                           std::string& out_boss_film_path, uint32_t& out_boss_seek_time);

    // Accessors
    int rule_count() const { return static_cast<int>(rules_.size()); }
    int total_marks_lines() const;
    int total_marks_words() const;
    const SpeechLine* marks_line(int speaker_idx, int line_idx) const;

    int video_char() const { return video_char_; }
    int crowd_a() const { return crowd_a_; }
    int crowd_b() const { return crowd_b_; }
    int active_char_id() const { return active_char_id_; }
    int active_speaker_idx() const { return active_speaker_idx_; }
    bool in_conversation() const { return active_char_id_ >= 0; }
    bool is_speaking() const { return speaking_; }
    int current_mouth_pos() const { return current_mouth_pos_; }
    const std::string& current_subtitle() const { return current_subtitle_; }
    const std::vector<DoaMenuEntry>& menu_entries() const { return menu_entries_; }
    int menu_cursor() const { return menu_cursor_; }
    void set_menu_cursor(int c);
    const std::vector<RgbaImage>& active_face_frames() const { return active_face_frames_; }
    const RgbaImage* current_face_frame() const;

    // Build full DOA menu entries for a character/variant (exposed for deterministic testing)
    std::vector<DoaMenuEntry> build_menu(int char_id, int variant, Rand3DO* rng_for_50pct = nullptr) const;

private:
    bool parse_speech_subroutine(const std::vector<uint8_t>& bin);
    bool load_marks_file(const OperaVfs& vfs, int speaker_idx);
    void speak_line(const OperaVfs& vfs, int speaker_idx, int line_idx, AudioEngine* audio);

    bool loaded_ = false;
    std::vector<LtsRule> rules_;
    std::array<uint32_t, 44> mouth_table_{};
    std::array<uint8_t, 6> variant_base_{};
    std::array<std::string, 3> questions_{};
    std::array<std::string, kSubjectCount> subjects_{};
    std::array<uint8_t, kAnswerRows * kSubjectCount * 2> answers_{};
    std::array<std::vector<SpeechLine>, kSpeakerCount> marks_{};

    // Cached SpeechStream raw bytes (loaded lazily on first spoken line)
    std::vector<uint8_t> speech_stream_cache_;

    // Live DOAsys spire cast
    int video_char_ = 7;
    int crowd_a_ = 0;
    int crowd_b_ = 1;
    bool in_spire_ = false;

    // Live conversation state
    int active_char_id_ = -1;
    int active_speaker_idx_ = -1;
    int active_variant_ = 0;
    int active_line_idx_ = -1;
    std::vector<DoaMenuEntry> menu_entries_;
    int menu_cursor_ = 0;

    std::vector<RgbaImage> active_face_frames_;
    bool speaking_ = false;
    float speak_elapsed_sec_ = 0.0f;
    float speak_duration_sec_ = 0.0f;
    int current_mouth_pos_ = kRestMouthPos;
    std::string current_subtitle_;
};

}  // namespace im
