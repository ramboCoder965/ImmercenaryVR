#include "game/doasys.h"
#include "core/localization.h"
#include "core/log.h"
#include "media/cinepak_player.h"

#include <algorithm>
#include <cstring>

namespace im {

namespace {

inline uint32_t rd_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

constexpr const char* kCharNames[19] = {
    "Goner", "Picasso", "Tork", "Kilroy", "Venus", "David",
    "Medusa", "Tesla", "Balkan", "Silva", "Fly", "Riberto",
    "Chameleon", "Chance", "Loki", "Raven",
    "PerfectMale", "PerfectFemale", "PerfectRobot",
};

constexpr const char* kSpeakerNames[7] = {
    "Goner", "Picasso", "Tork", "Kilroy", "Venus", "David", "Riberto",
};

constexpr const char* kBossFilmNames[10] = {
    "", "TeslaFiles", "BalkanFiles", "SilvaFiles", "FlyFiles",
    "", "ChameleonFiles", "ChanceFiles", "LokiFiles", "RavenFiles",
};

int shape_of_token(const std::string& tok) {
    if (tok.empty()) return -1;
    // Exact 0x10b0 switch from SpeechSubroutine (docs/16-speech-and-doa.md)
    if (tok == "Ch") return 0x00;
    if (tok == "Sh") return 0x04;
    if (tok == "Th") return 0x05;
    if (tok == "Wh") return 0x06;
    if (tok == "Ae") return 0x0f;
    if (tok == "Ah") return 0x10;
    if (tok == "Aw") return 0x11;
    if (tok == "Ee") return 0x12;
    if (tok == "Eh") return 0x13;
    if (tok == "Ih") return 0x15;
    if (tok == "Oo") return 0x17;
    if (tok == "Ow") return 0x18;
    if (tok == "Oy") return 0x19;
    if (tok == "Ue") return 0x1b;
    if (tok == "Uh") return 0x1c;
    if (tok == "Er" || tok == "Ur") return 0x1d;
    if (tok == "Dh") return 0x1e;
    if (tok == "Ng") return 0x23;
    if (tok == "Nk") return 0x24;
    if (tok == "Zh") return 0x2a;

    switch (tok[0]) {
        case 'F': return 0x01;
        case 'H': return 0x02;
        case 'S': return 0x03;
        case 'B': return 0x07;
        case 'D': return 0x08;
        case 'G': return 0x09;
        case 'C': case 'K': return 0x0a;
        case 'P': return 0x0b;
        case 'Q': return 0x0c;
        case 'T': return 0x0d;
        case 'A': return 0x0e;
        case 'E': return 0x12;
        case 'I': return 0x14;
        case 'O': return 0x16;
        case 'U': return 0x1a;
        case 'J': return 0x1f;
        case 'L': return 0x20;
        case 'M': return 0x21;
        case 'N': return 0x22;
        case 'R': return 0x25;
        case 'V': return 0x26;
        case 'W': return 0x27;
        case 'Z': return 0x29;
        default:  return -1;
    }
}

}  // namespace

const char* DoasysEngine::character_name(int char_id) {
    if (char_id < 0 || char_id >= 19) return "Unknown";
    return kCharNames[char_id];
}

const char* DoasysEngine::speaker_name(int speaker_idx) {
    if (speaker_idx < 0 || speaker_idx >= kSpeakerCount) return "Goner";
    return kSpeakerNames[speaker_idx];
}

std::string DoasysEngine::boss_film_vfs_path(int char_id) {
    if (char_id < 6 || char_id > 15) return {};
    const char* fn = kBossFilmNames[char_id - 6];
    if (!fn || !fn[0]) return {};
    return std::string("Perfect/Film/") + fn;
}

bool DoasysEngine::parse_speech_subroutine(const std::vector<uint8_t>& bin) {
    if (bin.size() < 0x9998 + 64) return false;
    uint64_t ro = rd_be32(bin.data() + 0x14);
    uint64_t rw = rd_be32(bin.data() + 0x18);
    uint64_t ro_end64 = 0x80ull + ro;
    uint64_t rw_end64 = ro_end64 + rw;
    if (rw_end64 > bin.size() || ro_end64 > bin.size()) return false;
    uint32_t ro_end = static_cast<uint32_t>(ro_end64);
    uint32_t rw_end = static_cast<uint32_t>(rw_end64);

    auto read_cstr = [&](uint32_t addr) -> std::string {
        if (addr >= bin.size()) return {};
        size_t end = addr;
        while (end < bin.size() && bin[end] != 0) ++end;
        return std::string(reinterpret_cast<const char*>(bin.data() + addr), end - addr);
    };

    // 1. Mouth table at 0x9090 (44 u32s)
    for (int i = 0; i < 44; ++i) {
        mouth_table_[static_cast<size_t>(i)] = rd_be32(bin.data() + 0x9090 + static_cast<size_t>(i) * 4);
    }

    // 2. Questions at 0x93d4, variant bases at 0x93e0, subjects at 0x941c, answers at 0x9480
    for (int i = 0; i < 3; ++i) {
        questions_[static_cast<size_t>(i)] = read_cstr(rd_be32(bin.data() + 0x93d4 + static_cast<size_t>(i) * 4));
    }
    std::memcpy(variant_base_.data(), bin.data() + 0x93e0, 6);
    for (int i = 0; i < kSubjectCount; ++i) {
        subjects_[static_cast<size_t>(i)] = read_cstr(rd_be32(bin.data() + 0x941c + static_cast<size_t>(i) * 4));
    }
    std::memcpy(answers_.data(), bin.data() + 0x9480, answers_.size());

    // 3. Find longest run of (ro_ptr, ro_ptr) pairs in RW section = the 323 LTS rules!
    uint32_t best_start = 0, best_len = 0;
    for (uint32_t a = ro_end; a + 4 <= rw_end;) {
        uint32_t w = rd_be32(bin.data() + a);
        if (w < 0x80 || w >= ro_end) {
            a += 4;
            continue;
        }
        uint32_t s = a;
        while (a + 4 <= rw_end) {
            uint32_t ww = rd_be32(bin.data() + a);
            if (ww < 0x80 || ww >= ro_end) break;
            a += 4;
        }
        if (a - s > best_len) {
            best_start = s;
            best_len = a - s;
        }
    }

    if (best_len == 0 || (best_len % 8) != 0) return false;
    size_t count = best_len / 8;
    rules_.clear();
    rules_.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        uint32_t m_ptr = rd_be32(bin.data() + best_start + i * 8);
        uint32_t p_ptr = rd_be32(bin.data() + best_start + i * 8 + 4);
        rules_.push_back({read_cstr(m_ptr), read_cstr(p_ptr)});
    }
    return !rules_.empty();
}

bool DoasysEngine::load_marks_file(const OperaVfs& vfs, int speaker_idx) {
    if (speaker_idx < 0 || speaker_idx >= kSpeakerCount) return false;
    std::string path = std::string("Perfect/DOASys/All") + kSpeakerNames[speaker_idx] + "Marks";
    std::vector<uint8_t> d;
    if (!vfs.read_file(path, d)) return false;

    auto& lines = marks_[static_cast<size_t>(speaker_idx)];
    lines.clear();

    size_t off = 0;
    while (off + 8 <= d.size()) {
        if (std::memcmp(d.data() + off, "MARK", 4) != 0) break;
        uint32_t size = rd_be32(d.data() + off + 4);
        if (size < 4 || static_cast<uint64_t>(size) > d.size() - off - 8) break;

        uint32_t n = rd_be32(d.data() + off + 8);
        size_t p = off + 12;
        size_t chunk_end = off + 8 + size;
        SpeechLine sl{};
        for (uint32_t i = 0; i < n && p + 8 <= chunk_end; ++i) {
            uint32_t rs = rd_be32(d.data() + p);
            uint32_t t = rd_be32(d.data() + p + 4);
            if (rs < 8 || static_cast<uint64_t>(rs) > chunk_end - p) break;
            size_t wlen = 0;
            while (8 + wlen < rs && d[p + 8 + wlen] != 0) ++wlen;
            std::string word(reinterpret_cast<const char*>(d.data() + p + 8), wlen);
            if (!sl.full_text.empty() && !word.empty()) sl.full_text += ' ';
            sl.full_text += word;
            sl.words.push_back({t, std::move(word)});
            p += rs;
        }
        lines.push_back(std::move(sl));
        off = chunk_end;
    }
    return !lines.empty();
}

bool DoasysEngine::load_assets(const OperaVfs& vfs) {
    loaded_ = false;
    std::vector<uint8_t> sub_bin;
    if (!vfs.read_file("Perfect/DOASys/SpeechSubroutine", sub_bin)) {
        IM_LOGE("DoasysEngine: failed to read Perfect/DOASys/SpeechSubroutine");
        return false;
    }
    if (!parse_speech_subroutine(sub_bin)) {
        IM_LOGE("DoasysEngine: failed to parse SpeechSubroutine tables");
        return false;
    }

    int ok_marks = 0;
    for (int i = 0; i < kSpeakerCount; ++i) {
        if (load_marks_file(vfs, i)) ++ok_marks;
    }
    loaded_ = (ok_marks == kSpeakerCount);
    IM_LOGI("DoasysEngine: loaded %zu LTS rules, %d/%d Marks files (%d lines, %d words)",
            rules_.size(), ok_marks, kSpeakerCount, total_marks_lines(), total_marks_words());
    return loaded_;
}

int DoasysEngine::total_marks_lines() const {
    int n = 0;
    for (const auto& s : marks_) n += static_cast<int>(s.size());
    return n;
}

int DoasysEngine::total_marks_words() const {
    int n = 0;
    for (const auto& s : marks_) {
        for (const auto& l : s) n += static_cast<int>(l.words.size());
    }
    return n;
}

const SpeechLine* DoasysEngine::marks_line(int speaker_idx, int line_idx) const {
    if (speaker_idx < 0 || speaker_idx >= kSpeakerCount) return nullptr;
    const auto& s = marks_[static_cast<size_t>(speaker_idx)];
    if (line_idx < 0 || static_cast<size_t>(line_idx) >= s.size()) return nullptr;
    return &s[static_cast<size_t>(line_idx)];
}

std::string DoasysEngine::normalise_text(const std::string& text) {
    // 0x3434 first half: uppercase, strip apostrophes, flatten non-letters to space, pad ends
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back(' ');
    for (char c : text) {
        if (out.size() >= 199) break;
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (c == '\'') continue;
        if (c < 'A' || c > 'Z') c = ' ';
        out.push_back(c);
    }
    out.push_back(' ');
    return out;
}

std::string DoasysEngine::translate_phonemes(const std::string& text) const {
    // 0x3434 longest-match-first letter-to-sound
    std::string src = normalise_text(text);
    std::string out;
    size_t i = 0;
    while (out.size() < 200 && i < src.size()) {
        bool matched = false;
        for (const auto& rule : rules_) {
            size_t mlen = rule.match.size();
            if (mlen == 0 || i + mlen > src.size()) continue;
            if (src.compare(i, mlen, rule.match) == 0) {
                if (out.size() + rule.phonemes.size() > 200) return out;
                out += rule.phonemes;
                i += mlen;
                if (i > 0 && src[i - 1] == ' ') --i;
                matched = true;
                break;
            }
        }
        if (!matched) {
            out.push_back(src[i]);
            ++i;
        }
    }
    return out;
}

int DoasysEngine::shape_to_mouth_pos(int shape) const {
    if (shape < 0 || shape >= 44) return kRestMouthPos;
    return static_cast<int>(mouth_table_[static_cast<size_t>(shape)]);
}

std::vector<int> DoasysEngine::phonemes_to_mouth_positions(const std::string& phonemes) const {
    std::vector<int> out;
    size_t i = 0;
    int last_pos = kRestMouthPos;
    while (i < phonemes.size()) {
        std::string tok;
        tok.push_back(phonemes[i++]);
        if (i < phonemes.size() && phonemes[i] >= 'a' && phonemes[i] <= 'z') {
            tok.push_back(phonemes[i++]);
        }
        if (tok[0] == '^') continue;  // stress marker
        if (tok[0] == ' ') {
            last_pos = kRestMouthPos;
            out.push_back(kRestMouthPos);
            continue;
        }
        int sh = shape_of_token(tok);
        if (sh >= 0) {
            last_pos = shape_to_mouth_pos(sh);
        }
        out.push_back(last_pos);
    }
    return out;
}

void DoasysEngine::enter_spire(SaveState& save, Rand3DO& rng) {
    // LoadDOAsys (0x00d754)
    in_spire_ = true;
    end_conversation();

    // Pick random living lieutenant in 7..14 (Tesla..Loki; Medusa 6 excluded)
    std::vector<int> living;
    for (int id = 7; id <= 14; ++id) {
        if (save.is_lieutenant_alive(id)) living.push_back(id);
    }
    if (!living.empty()) {
        video_char_ = living[static_cast<size_t>(rng.below(static_cast<uint32_t>(living.size())))];
    } else {
        video_char_ = 0;  // Goner fallback
    }

    // Raven one-shot override from interlude 35 (I35.strm, save +0x7f == 1 -> cid 15, byte becomes 2!)
    if (save.interludes[35] == 1) {
        video_char_ = 15;  // Raven
        save.interludes[35] = 2;
    }

    // Pick two distinct crowd IDs from 0..5, sorted A <= B
    int pool[6] = {0, 1, 2, 3, 4, 5};
    int i0 = static_cast<int>(rng.below(6));
    int a = pool[i0];
    pool[i0] = pool[5];
    int b = pool[static_cast<int>(rng.below(5))];
    if (a > b) std::swap(a, b);
    crowd_a_ = a;
    crowd_b_ = b;

    IM_LOGI("DoasysEngine: entered DOAsys Spire (video=%s[%d], crowdA=%s[%d], crowdB=%s[%d])",
            character_name(video_char_), video_char_,
            character_name(crowd_a_), crowd_a_,
            character_name(crowd_b_), crowd_b_);
}

void DoasysEngine::exit_spire() {
    in_spire_ = false;
    end_conversation();
}

int DoasysEngine::rank_to_character(int rank) const {
    // RankToCharacter (0x00f42c) + FindTalker Medusa mask-out (0x00f3e8)
    int id = 0xff;
    if (rank == 13) id = video_char_;
    else if (rank == 14) id = crowd_a_;
    else if (rank == 15) id = crowd_b_;
    if (id < 0 || id >= 16 || id == 6) return 0xff;  // Medusa (6) masked out by name
    return id;
}

std::vector<DoaMenuEntry> DoasysEngine::build_menu(int char_id, int variant, Rand3DO* rng_for_50pct) const {
    // BuildMenu (0x21cc)
    std::vector<DoaMenuEntry> out;
    if (!loaded_ || char_id < 0 || char_id >= 16 || char_id == 6) return out;

    int row = (char_id < 6) ? (variant + 2 * char_id) : (char_id + 6);
    int base = (char_id < 6 && variant == 1) ? static_cast<int>(variant_base_[static_cast<size_t>(char_id)]) : 0;
    const auto& loc = Localization::instance();

    for (int s = 0; s < kSubjectCount; ++s) {
        uint8_t ans = answers_[static_cast<size_t>(row * 50 + s * 2)];
        if (ans == kNoAnswer) continue;
        if (rng_for_50pct && rng_for_50pct->below(100) < 50) continue;

        for (int q = 0; q < 2; ++q) {
            const char* qstr = loc.resolve(q == 0 ? "doa.q0" : "doa.q1", questions_[static_cast<size_t>(q)].c_str());
            DoaMenuEntry e{};
            e.question_idx = q;
            e.subject_idx = s;
            e.line_index = (char_id < 6) ? (static_cast<int>(ans) + base + variant + q)
                                         : (static_cast<int>(ans) + q);
            e.label = std::string(qstr) + " " + loc.translate_subject(subjects_[static_cast<size_t>(s)]);
            out.push_back(std::move(e));
        }
    }

    out.push_back({-1, -1, -1, loc.resolve("doa.never_mind", "* NEVER MIND")});
    out.push_back({-2, -1, -1, loc.resolve("doa.goodbye", "* GOODBYE")});
    return out;
}

void DoasysEngine::speak_line(const OperaVfs& vfs, int speaker_idx, int line_idx, AudioEngine* audio) {
    active_line_idx_ = line_idx;
    speak_elapsed_sec_ = 0.0f;
    current_mouth_pos_ = kRestMouthPos;

    const SpeechLine* sl = marks_line(speaker_idx, line_idx);
    if (!sl) {
        speaking_ = false;
        current_subtitle_.clear();
        return;
    }

    current_subtitle_ = sl->full_text;
    speaking_ = true;
    uint32_t last_tick = sl->words.empty() ? 240u : (sl->words.back().time_ticks + 160u);
    speak_duration_sec_ = std::max(1.0f, static_cast<float>(last_tick) / 240.0f);

    // Lazily load SpeechStream & queue decoded 22 kHz SDX2 audio for this exact line!
    if (audio) {
        if (speech_stream_cache_.empty()) {
            vfs.read_file("Perfect/Stream/SpeechStream", speech_stream_cache_);
        }
        if (!speech_stream_cache_.empty()) {
            std::vector<int16_t> pcm;
            int sr = 22050, ch = 1;
            if (CinepakPlayer::extract_sdx2_segment(speech_stream_cache_,
                                                    speech_seek_time(speaker_idx, line_idx),
                                                    pcm, sr, ch)) {
                audio->clear_stream_queue();
                audio->queue_stream_pcm(pcm.data(), pcm.size() / static_cast<size_t>(std::max(1, ch)), sr, ch);
                speak_duration_sec_ = std::max(speak_duration_sec_,
                    static_cast<float>(pcm.size()) / static_cast<float>(sr * std::max(1, ch)));
            }
        }
    }
}

bool DoasysEngine::start_conversation(const OperaVfs& vfs, int char_id, Rand3DO& rng,
                                      AudioEngine* audio, bool random_filter) {
    if (!loaded_ || char_id < 0 || char_id >= 16 || char_id == 6) return false;
    active_char_id_ = char_id;
    active_variant_ = (char_id < 6) ? static_cast<int>(rng.bits(1)) : 0;
    // Reconcile char_id <-> speaker_idx (0..5 directly, 11 Riberto -> speaker 6!)
    active_speaker_idx_ = (char_id < 6) ? char_id : ((char_id == 11) ? 6 : -1);

    menu_entries_ = build_menu(char_id, active_variant_, random_filter ? &rng : nullptr);
    if (menu_entries_.size() <= 2 && random_filter) {
        // Ensure at least some subjects show up
        menu_entries_ = build_menu(char_id, active_variant_, nullptr);
    }
    menu_cursor_ = 0;

    // Decode talking-head mouth animation frames (`All<Name>Speech.aanim`)
    active_face_frames_.clear();
    if (active_speaker_idx_ >= 0) {
        std::string anim_path = std::string("Perfect/DOASys/All") +
                                kSpeakerNames[active_speaker_idx_] + "Speech.aanim";
        std::vector<uint8_t> raw;
        if (vfs.read_file(anim_path, raw)) {
            decode_cel_file(raw, active_face_frames_);
        }
        int greeting_line = (active_speaker_idx_ < 6 && active_variant_ == 1)
                                ? (static_cast<int>(variant_base_[static_cast<size_t>(active_speaker_idx_)]) + 1)
                                : 0;
        speak_line(vfs, active_speaker_idx_, greeting_line, audio);
    } else {
        // Boss video character (Tesla, Balkan, Silva, Fly, Chameleon, Chance, Loki, Raven)
        speaking_ = false;
        current_subtitle_ = std::string("CONNECTED TO ") + character_name(char_id) + " VIDEO CHANNEL";
    }
    return true;
}

void DoasysEngine::end_conversation() {
    active_char_id_ = -1;
    active_speaker_idx_ = -1;
    active_line_idx_ = -1;
    menu_entries_.clear();
    menu_cursor_ = 0;
    speaking_ = false;
    current_mouth_pos_ = kRestMouthPos;
    current_subtitle_.clear();
}

void DoasysEngine::set_menu_cursor(int c) {
    if (menu_entries_.empty()) {
        menu_cursor_ = 0;
        return;
    }
    int n = static_cast<int>(menu_entries_.size());
    menu_cursor_ = ((c % n) + n) % n;
}

bool DoasysEngine::select_menu_entry(const OperaVfs& vfs, int entry_idx, AudioEngine* audio,
                                     std::string& out_boss_film_path, uint32_t& out_boss_seek_time) {
    out_boss_film_path.clear();
    out_boss_seek_time = 0;
    if (entry_idx < 0 || static_cast<size_t>(entry_idx) >= menu_entries_.size()) return false;

    const auto& e = menu_entries_[static_cast<size_t>(entry_idx)];
    if (e.question_idx == -2) {
        end_conversation();
        return true;
    }
    if (e.question_idx == -1) {
        menu_cursor_ = 0;
        return true;
    }

    if (active_speaker_idx_ >= 0) {
        speak_line(vfs, active_speaker_idx_, e.line_index, audio);
        return true;
    }

    // Boss character -> play Cinepak segment from `*Files` at `20000 + 10000 * n`
    std::string film = boss_film_vfs_path(active_char_id_);
    if (!film.empty()) {
        out_boss_film_path = film;
        out_boss_seek_time = boss_film_seek_time(e.line_index - e.question_idx, e.question_idx);
        return true;
    }
    return false;
}

void DoasysEngine::tick_spire(SaveState& save, float dt_sec, Rand3DO& /*rng*/) {
    if (!in_spire_) return;

    // Heal +0.25 D/O/A per 60 Hz tick while standing inside the DOAsys Spire (0x00d110)
    int32_t heal = static_cast<int32_t>(std::max(1.0f, dt_sec * 60.0f) * 0x4000);
    if (save.d < save.dmax) save.d = std::min(save.dmax, save.d + heal);
    if (save.o < save.omax) save.o = std::min(save.omax, save.o + heal);
    if (save.a < save.amax) save.a = std::min(save.amax, save.a + heal);

    // Drive real-time phoneme lip-sync for active spoken line
    if (speaking_ && active_speaker_idx_ >= 0) {
        speak_elapsed_sec_ += dt_sec;
        if (speak_elapsed_sec_ >= speak_duration_sec_) {
            speaking_ = false;
            current_mouth_pos_ = kRestMouthPos;
            return;
        }
        const SpeechLine* sl = marks_line(active_speaker_idx_, active_line_idx_);
        if (sl && !sl->words.empty()) {
            uint32_t cur_ticks = static_cast<uint32_t>(speak_elapsed_sec_ * 240.0f);
            // Find the current word whose timestamp <= cur_ticks + 0x14
            size_t wi = 0;
            for (size_t i = 0; i < sl->words.size(); ++i) {
                if (cur_ticks + 0x14u >= sl->words[i].time_ticks) wi = i;
                else break;
            }
            const auto& w = sl->words[wi];
            uint32_t next_t = (wi + 1 < sl->words.size()) ? sl->words[wi + 1].time_ticks : (w.time_ticks + 120u);
            uint32_t span = std::max<uint32_t>(20u, next_t - w.time_ticks);
            if (cur_ticks < w.time_ticks) {
                current_mouth_pos_ = kRestMouthPos;  // anticipation / idle
            } else {
                std::string ph = translate_phonemes(w.word);
                auto positions = phonemes_to_mouth_positions(ph);
                if (!positions.empty()) {
                    float frac = std::clamp(static_cast<float>(cur_ticks - w.time_ticks) / static_cast<float>(span),
                                            0.0f, 0.999f);
                    size_t pi = static_cast<size_t>(frac * static_cast<float>(positions.size()));
                    current_mouth_pos_ = positions[std::min(pi, positions.size() - 1)];
                } else {
                    current_mouth_pos_ = kRestMouthPos;
                }
            }
        }
    }
}

const RgbaImage* DoasysEngine::current_face_frame() const {
    if (active_face_frames_.empty()) return nullptr;
    // Two cels per mouth position (docs/16-speech-and-doa.md: `lsl r0, #1`)
    size_t cel_idx = static_cast<size_t>(std::max(0, current_mouth_pos_)) * 2u;
    if (cel_idx >= active_face_frames_.size()) {
        cel_idx = active_face_frames_.size() - 1;
    }
    return &active_face_frames_[cel_idx];
}

}  // namespace im
