#pragma once

#include "assets/opera_vfs.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace im {

enum SfxId : int {
    SFX_LASER = 0,
    SFX_ENEMY_FIRE,
    SFX_EXPLOSION,
    SFX_HIT_BLDG,
    SFX_HUFFMAN,
    SFX_PEMS,
    SFX_CHAFF,
    SFX_EXTRA_FIRE,
    SFX_STEP,
    SFX_LOCK_ON,
    SFX_WPN_1,
    SFX_WPN_2,
    SFX_WPN_3,
    SFX_WPN_4,
    SFX_WPN_5,
    SFX_WPN_6,
    SFX_WPN_8,
    SFX_TUBE_ZAP,
    SFX_TUBE_RING,
    SFX_TUBE_HEART,
    SFX_FLY_BUZZ,
    SFX_MEDUSA_DOORS,
    SFX_TESLA_SPARK,
    SFX_COUNT
};

enum class SpireSynthKind : int {
    None = 0,
    GoodSpire = 1,
    BadSpire = 2,
    HealingSpire = 3,
};

struct AudioClip {
    int sample_rate = 44100;
    int channels = 1;
    std::vector<int16_t> pcm;  // resampled to 44.1 kHz mono or interleaved stereo
};

// Native 44.1 kHz stereo audio engine:
//  - Decodes retail AIFF / AIFC (8-bit PCM, 16-bit BE PCM, SDX2 via tdk_sdx2)
//  - 16-voice SFX mixer with 3D spatial panning, distance falloff, and subtle VR ITD
//  - Streaming music track (`Intro.music`, `Menu.music`)
//  - Synchronized PCM queue for Cinepak films & SpeechStream dialogue
//  - 3 native procedural Spire Synths (GoodSpire, BadSpire, HealingSpire)
//  - Backed by SDL3 AudioStream (Desktop/Steam Frame) or AAudio (Android/Quest 3)
class AudioEngine {
public:
    static constexpr int kOutRate = 44100;
    static constexpr size_t kMaxVoices = 16;

    AudioEngine() = default;
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Decode a FORM AIFF / AIFC buffer into a 44.1 kHz AudioClip.
    static bool decode_aiff_memory(const std::vector<uint8_t>& data, AudioClip& out);

    // Load all overworld sound effects from OperaVfs.
    bool load_sfx_bank(const OperaVfs& vfs);
    int loaded_sfx_count() const;

    // Start / stop native OS audio output backend (optional for headless tests).
    bool start_device();
    void stop_device();
    bool is_device_running() const { return device_running_; }

    // SFX playback (2D or 3D spatialized in Immercenary world coordinates)
    void play_sfx(SfxId id, float volume = 0.85f, float pan = 0.0f);
    void play_sfx_3d(SfxId id, float wx, float wy, float wz,
                     float listener_x, float listener_y, float listener_z,
                     float listener_yaw_deg, float base_volume = 0.9f);

    // Music playback (`Perfect/Music/Menu.music`, `Perfect/Music/Intro.music`)
    bool play_music(const OperaVfs& vfs, const std::string& vfs_path, bool loop = true);
    void stop_music();
    void set_music_enabled(bool enabled) { music_enabled_.store(enabled); }
    bool is_music_enabled() const { return music_enabled_.load(); }

    // Streaming audio queue (for Cinepak film SDX2 & SpeechStream 22 kHz SDX2 dialogue)
    void clear_stream_queue();
    void queue_stream_pcm(const int16_t* samples, size_t frame_count, int sample_rate, int channels);
    size_t queued_stream_frames() const;

    // Procedural Spire Synth control (GoodSpire / BadSpire / HealingSpire)
    void set_spire_synth(SpireSynthKind kind, float intensity = 0.45f);

    // Optional procedural world audio: pavement footsteps, lake wading splashes, & subtle city wind/hum bed
    void play_footstep(bool in_lake, bool left_foot);
    void set_world_ambience(float intensity, bool in_arena = false);

    // Mix `frames` stereo 44.1 kHz int16 samples into `out_lr` (length = frames * 2).
    // Thread-safe; called by SDL3/AAudio callback or directly by unit tests.
    void mix_stereo_i16(int16_t* out_lr, size_t frames);

    // Pump SDL3 audio stream if using push-stream mode (safe no-op on AAudio/headless).
    void pump_device();

    void set_master_volume(float vol) { master_vol_.store(vol); }
    void set_hrtf_itd_enabled(bool en) { hrtf_itd_.store(en); }
    void set_binaural_3d_enabled(bool en) { binaural_3d_.store(en); hrtf_itd_.store(en); }
    bool is_binaural_3d_enabled() const { return binaural_3d_.load(); }
    void set_reverb_environment(bool in_arena);

    // Live 6DoF listener pose in Immercenary world coordinates (x=East, y=North, z=Up).
    // Called every frame from OpenXR HMD pose or Desktop camera so active 3D voices rotate smoothly with your head.
    void set_listener_pose(float wx, float wy, float wz,
                           float fwd_x, float fwd_y, float fwd_z,
                           float right_x, float right_y, float right_z,
                           float up_x, float up_y, float up_z);

private:
    struct Voice {
        bool active = false;
        const AudioClip* clip = nullptr;
        size_t cursor = 0;
        float gain_l = 1.0f;
        float gain_r = 1.0f;
        int delay_l = 0;
        int delay_r = 0;
        bool spatial = false;
        float src_x = 0.0f;
        float src_y = 0.0f;
        float src_z = 0.0f;
        float base_vol = 1.0f;
        float lp_l = 0.0f;
        float lp_r = 0.0f;
        float lp_alpha_l = 1.0f;
        float lp_alpha_r = 1.0f;
    };

    void update_voice_3d_params(Voice& v) const;
    void ensure_procedural_clips();
    void synth_spire_sample(float& out_l, float& out_r);
    void synth_ambience_sample(float& out_l, float& out_r);
    void process_reverb_sample(float in_l, float in_r, float& out_l, float& out_r);

    std::array<AudioClip, SFX_COUNT> sfx_{};
    AudioClip proc_step_pavement_{};
    AudioClip proc_step_splash_{};
    AudioClip music_{};
    size_t music_cursor_ = 0;
    bool music_playing_ = false;
    bool music_loop_ = true;
    std::string current_music_path_;

    std::array<Voice, kMaxVoices> voices_{};
    std::deque<int16_t> stream_fifo_;  // interleaved stereo 44.1 kHz

    // Live 6DoF listener pose (world coords: x=East, y=North, z=Up)
    bool listener_pose_valid_ = false;
    float lis_x_ = 0.0f, lis_y_ = -200.0f, lis_z_ = 10.0f;
    float lis_fx_ = 0.0f, lis_fy_ = 1.0f, lis_fz_ = 0.0f;
    float lis_rx_ = 1.0f, lis_ry_ = 0.0f, lis_rz_ = 0.0f;
    float lis_ux_ = 0.0f, lis_uy_ = 0.0f, lis_uz_ = 1.0f;

    // Compact stereo Schroeder/early-reflection acoustic reverb tank
    static constexpr size_t kRevLenL1 = 1559;
    static constexpr size_t kRevLenR1 = 1627;
    static constexpr size_t kRevLenL2 = 2287;
    static constexpr size_t kRevLenR2 = 2411;
    std::array<float, kRevLenL1> rev_l1_{};
    std::array<float, kRevLenR1> rev_r1_{};
    std::array<float, kRevLenL2> rev_l2_{};
    std::array<float, kRevLenR2> rev_r2_{};
    size_t rev_idx_l1_ = 0, rev_idx_r1_ = 0, rev_idx_l2_ = 0, rev_idx_r2_ = 0;
    float rev_damp_l_ = 0.0f, rev_damp_r_ = 0.0f;
    bool reverb_in_arena_ = false;

    SpireSynthKind spire_kind_ = SpireSynthKind::None;
    float spire_intensity_ = 0.0f;
    double spire_phase1_ = 0.0;
    double spire_phase2_ = 0.0;
    double spire_phase3_ = 0.0;
    double spire_lfo_ = 0.0;

    float ambience_intensity_ = 0.0f;
    bool ambience_arena_ = false;
    uint32_t amb_rng_ = 0x9e3779b9u;
    float amb_lp_l_ = 0.0f;
    float amb_lp_r_ = 0.0f;
    double amb_lfo_ = 0.0;
    double amb_hum_phase_ = 0.0;

    std::atomic<bool> music_enabled_{true};
    std::atomic<float> master_vol_{0.85f};
    std::atomic<bool> hrtf_itd_{true};
    std::atomic<bool> binaural_3d_{true};

    mutable std::mutex mtx_;
    bool device_running_ = false;
    void* backend_handle_ = nullptr;
};

}  // namespace im
