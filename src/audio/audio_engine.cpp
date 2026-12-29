#include "audio/audio_engine.h"
#include "core/log.h"

extern "C" {
#include "tdk_stream.h"
}

#ifdef __ANDROID__
#include <aaudio/AAudio.h>
#elif defined(IM_HAS_SDL3_AUDIO)
#include <SDL3/SDL_audio.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

namespace im {

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

inline uint16_t rd_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint32_t rd_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

// Decode 80-bit IEEE 754 big-endian extended float (AIFF sample rate)
double decode_ieee_extended80(const uint8_t p[10]) {
    int exp = ((p[0] & 0x7f) << 8) | p[1];
    uint64_t mant = 0;
    for (int i = 2; i < 10; ++i) mant = (mant << 8) | p[i];
    if (exp == 0 && mant == 0) return 0.0;
    double val = std::ldexp(static_cast<double>(mant), exp - 16383 - 63);
    return (p[0] & 0x80) ? -val : val;
}

inline int16_t clamp_i16(float x) {
    if (x > 32767.0f) return 32767;
    if (x < -32768.0f) return -32768;
    return static_cast<int16_t>(x);
}

void resample_linear(const std::vector<int16_t>& src, int src_rate, int channels,
                     std::vector<int16_t>& dst, int dst_rate) {
    if (src.empty() || src_rate <= 0 || channels <= 0) {
        dst.clear();
        return;
    }
    if (src_rate == dst_rate) {
        dst = src;
        return;
    }
    size_t src_frames = src.size() / static_cast<size_t>(channels);
    if (src_frames < 2) {
        dst = src;
        return;
    }
    double ratio = static_cast<double>(src_rate) / static_cast<double>(dst_rate);
    size_t dst_frames = static_cast<size_t>(std::ceil(static_cast<double>(src_frames) / ratio));
    dst.resize(dst_frames * static_cast<size_t>(channels));
    for (size_t i = 0; i < dst_frames; ++i) {
        double pos = static_cast<double>(i) * ratio;
        size_t idx0 = std::min(src_frames - 1, static_cast<size_t>(pos));
        size_t idx1 = std::min(src_frames - 1, idx0 + 1);
        double frac = pos - static_cast<double>(idx0);
        for (int c = 0; c < channels; ++c) {
            float s0 = static_cast<float>(src[idx0 * static_cast<size_t>(channels) + static_cast<size_t>(c)]);
            float s1 = static_cast<float>(src[idx1 * static_cast<size_t>(channels) + static_cast<size_t>(c)]);
            dst[i * static_cast<size_t>(channels) + static_cast<size_t>(c)] =
                clamp_i16(s0 + (s1 - s0) * static_cast<float>(frac));
        }
    }
}

#ifdef __ANDROID__
aaudio_data_callback_result_t aaudio_callback(AAudioStream* /*stream*/, void* user_data,
                                              void* audio_data, int32_t num_frames) {
    auto* eng = static_cast<AudioEngine*>(user_data);
    eng->mix_stereo_i16(static_cast<int16_t*>(audio_data), static_cast<size_t>(num_frames));
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
#endif

}  // namespace

AudioEngine::~AudioEngine() {
    stop_device();
}

bool AudioEngine::decode_aiff_memory(const std::vector<uint8_t>& data, AudioClip& out) {
    out = {};
    if (data.size() < 12 || std::memcmp(data.data(), "FORM", 4) != 0) return false;
    bool is_aiff = (std::memcmp(data.data() + 8, "AIFF", 4) == 0);
    bool is_aifc = (std::memcmp(data.data() + 8, "AIFC", 4) == 0);
    if (!is_aiff && !is_aifc) return false;

    int channels = 0;
    uint32_t num_frames = 0;
    int bits = 0;
    int src_rate = 22050;
    char comp[5] = "NONE";
    const uint8_t* ssnd_data = nullptr;
    size_t ssnd_bytes = 0;

    size_t off = 12;
    while (off + 8 <= data.size()) {
        const uint8_t* hdr = data.data() + off;
        uint32_t sz = rd_be32(hdr + 4);
        size_t payload_off = off + 8;
        if (sz > data.size() - payload_off) sz = static_cast<uint32_t>(data.size() - payload_off);

        if (std::memcmp(hdr, "COMM", 4) == 0 && sz >= 18) {
            channels = static_cast<int>(rd_be16(data.data() + payload_off));
            num_frames = rd_be32(data.data() + payload_off + 2);
            bits = static_cast<int>(rd_be16(data.data() + payload_off + 6));
            double sr = decode_ieee_extended80(data.data() + payload_off + 8);
            if (!std::isfinite(sr) || sr < 4000.0 || sr > 96000.0) sr = 22050.0;
            src_rate = std::clamp(static_cast<int>(std::llround(sr)), 4000, 96000);
            if (is_aifc && sz >= 22) {
                std::memcpy(comp, data.data() + payload_off + 18, 4);
                comp[4] = '\0';
            }
        } else if (std::memcmp(hdr, "SSND", 4) == 0 && sz >= 8) {
            uint32_t data_offset = rd_be32(data.data() + payload_off);
            if (data_offset <= sz - 8) {
                ssnd_data = data.data() + payload_off + 8 + data_offset;
                ssnd_bytes = sz - 8 - data_offset;
            }
        }

        size_t step = static_cast<size_t>(sz) + (sz & 1u);
        if (step > data.size() - payload_off) break;
        off = payload_off + step;
    }

    if (!ssnd_data || ssnd_bytes == 0 || channels < 1 || channels > 2) return false;

    std::vector<int16_t> decoded;
    if (std::memcmp(comp, "SDX2", 4) == 0) {
        int32_t st[2] = {0, 0};
        decoded.resize(ssnd_bytes);
        tdk_sdx2(ssnd_data, static_cast<uint32_t>(ssnd_bytes), channels, st, decoded.data());
    } else if (bits == 8) {
        size_t total = std::min(ssnd_bytes, static_cast<size_t>(num_frames) * static_cast<size_t>(channels));
        if (total == 0) total = ssnd_bytes;
        decoded.resize(total);
        for (size_t i = 0; i < total; ++i) {
            decoded[i] = static_cast<int16_t>(static_cast<int8_t>(ssnd_data[i])) * 256;
        }
    } else if (bits == 16) {
        size_t max_samps = ssnd_bytes / 2;
        size_t total = std::min(max_samps, static_cast<size_t>(num_frames) * static_cast<size_t>(channels));
        if (total == 0) total = max_samps;
        decoded.resize(total);
        for (size_t i = 0; i < total; ++i) {
            decoded[i] = static_cast<int16_t>(rd_be16(ssnd_data + i * 2));
        }
    } else {
        return false;
    }

    out.channels = channels;
    out.sample_rate = kOutRate;
    resample_linear(decoded, src_rate, channels, out.pcm, kOutRate);
    return !out.pcm.empty();
}

bool AudioEngine::load_sfx_bank(const OperaVfs& vfs) {
    static const std::pair<SfxId, const char*> kSfxPaths[] = {
        {SFX_LASER,      "Perfect/Sound/laser.aif"},
        {SFX_ENEMY_FIRE, "Perfect/Sound/rtnfire.aif"},
        {SFX_EXPLOSION,  "Perfect/Sound/explosion.aif"},
        {SFX_HIT_BLDG,   "Perfect/Sound/HitBldg.aiff"},
        {SFX_HUFFMAN,    "Perfect/Sound/Huffman.aiff"},
        {SFX_PEMS,       "Perfect/Sound/PEMS.aiff"},
        {SFX_CHAFF,      "Perfect/Sound/Chaff.aiff"},
        {SFX_EXTRA_FIRE, "Perfect/Sound/ExtraFire.aiff"},
        {SFX_STEP,       "Perfect/Sound/stepleft.aif"},
        {SFX_LOCK_ON,    "Perfect/Sound/LOCK_ON.AIF"},
        {SFX_WPN_1,      "Perfect/Sound/WeaponSFX.aiff1"},
        {SFX_WPN_2,      "Perfect/Sound/WeaponSFX.aiff2"},
        {SFX_WPN_3,      "Perfect/Sound/WeaponSFX.aiff3"},
        {SFX_WPN_4,      "Perfect/Sound/WeaponSFX.aiff4"},
        {SFX_WPN_5,      "Perfect/Sound/WeaponSFX.aiff5"},
        {SFX_WPN_6,      "Perfect/Sound/WeaponSFX.aiff6"},
        {SFX_WPN_8,      "Perfect/Sound/WeaponSFX.aiff8"},
        {SFX_TUBE_ZAP,     "Perfect/Film/TubeZap.aiff"},
        {SFX_TUBE_RING,    "Perfect/Film/TubeRing.aiff"},
        {SFX_TUBE_HEART,   "Perfect/Film/TubeHeart.aiff"},
        {SFX_FLY_BUZZ,     "Perfect/Sound/FlyBuzz.aiff"},
        {SFX_MEDUSA_DOORS, "Perfect/Medusa/MedusaDoorsMoving.aiff"},
        {SFX_TESLA_SPARK,  "Perfect/Tesla/SPARK.aiff"},
    };

    std::lock_guard<std::mutex> lock(mtx_);
    int ok_count = 0;
    for (const auto& [id, path] : kSfxPaths) {
        std::vector<uint8_t> raw;
        if (vfs.read_file(path, raw) && decode_aiff_memory(raw, sfx_[id])) {
            ++ok_count;
        }
    }
    IM_LOGI("AudioEngine: loaded %d/%d native 44.1 kHz AIFF SFX clips", ok_count, static_cast<int>(SFX_COUNT));
    return ok_count > 0;
}

int AudioEngine::loaded_sfx_count() const {
    int n = 0;
    for (const auto& c : sfx_) {
        if (!c.pcm.empty()) ++n;
    }
    return n;
}

bool AudioEngine::start_device() {
    if (device_running_) return true;
#ifdef __ANDROID__
    AAudioStreamBuilder* builder = nullptr;
    if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK || !builder) return false;
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setSampleRate(builder, kOutRate);
    AAudioStreamBuilder_setChannelCount(builder, 2);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(builder, aaudio_callback, this);
    AAudioStream* stream = nullptr;
    aaudio_result_t r = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (r != AAUDIO_OK || !stream) {
        IM_LOGW("AudioEngine: AAudio openStream failed (%d)", static_cast<int>(r));
        return false;
    }
    if (AAudioStream_requestStart(stream) != AAUDIO_OK) {
        AAudioStream_close(stream);
        return false;
    }
    backend_handle_ = stream;
    device_running_ = true;
    IM_LOGI("AudioEngine: started Android AAudio 44.1 kHz stereo low-latency stream");
    return true;
#elif defined(IM_HAS_SDL3_AUDIO)
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;
    spec.channels = 2;
    spec.freq = kOutRate;
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!stream) {
        IM_LOGW("AudioEngine: SDL3 audio open failed (%s); running muted", SDL_GetError());
        return false;
    }
    SDL_ResumeAudioStreamDevice(stream);
    backend_handle_ = stream;
    device_running_ = true;
    IM_LOGI("AudioEngine: started SDL3 44.1 kHz stereo audio stream");
    return true;
#else
    return false;
#endif
}

void AudioEngine::stop_device() {
    if (!device_running_) return;
#ifdef __ANDROID__
    if (backend_handle_) {
        auto* stream = static_cast<AAudioStream*>(backend_handle_);
        AAudioStream_requestStop(stream);
        AAudioStream_close(stream);
    }
#elif defined(IM_HAS_SDL3_AUDIO)
    if (backend_handle_) {
        SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(backend_handle_));
    }
#endif
    backend_handle_ = nullptr;
    device_running_ = false;
}

void AudioEngine::pump_device() {
#if !defined(__ANDROID__) && defined(IM_HAS_SDL3_AUDIO)
    if (!device_running_ || !backend_handle_) return;
    auto* stream = static_cast<SDL_AudioStream*>(backend_handle_);
    // Keep ~45 ms (2048 frames) buffered in SDL3 AudioStream
    constexpr int kTargetBytes = 2048 * 2 * sizeof(int16_t);
    int queued = SDL_GetAudioStreamQueued(stream);
    if (queued < kTargetBytes) {
        int16_t buf[1024 * 2];
        mix_stereo_i16(buf, 1024);
        SDL_PutAudioStreamData(stream, buf, sizeof(buf));
    }
#endif
}

void AudioEngine::set_listener_pose(float wx, float wy, float wz,
                                    float fwd_x, float fwd_y, float fwd_z,
                                    float right_x, float right_y, float right_z,
                                    float up_x, float up_y, float up_z) {
    std::lock_guard<std::mutex> lock(mtx_);
    listener_pose_valid_ = true;
    lis_x_ = wx; lis_y_ = wy; lis_z_ = wz;
    lis_fx_ = fwd_x; lis_fy_ = fwd_y; lis_fz_ = fwd_z;
    lis_rx_ = right_x; lis_ry_ = right_y; lis_rz_ = right_z;
    lis_ux_ = up_x; lis_uy_ = up_y; lis_uz_ = up_z;
}

void AudioEngine::set_reverb_environment(bool in_arena) {
    std::lock_guard<std::mutex> lock(mtx_);
    reverb_in_arena_ = in_arena;
}

void AudioEngine::update_voice_3d_params(Voice& v) const {
    float dx = v.src_x - lis_x_;
    float dy = v.src_y - lis_y_;
    float dz = v.src_z - lis_z_;
    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    float atten = 1.0f / (1.0f + dist * 0.016f);

    float inv_d = (dist > 1e-3f) ? (1.0f / dist) : 0.0f;
    float nx = dx * inv_d, ny = dy * inv_d, nz = dz * inv_d;

    float dot_r = std::clamp(nx * lis_rx_ + ny * lis_ry_ + nz * lis_rz_, -1.0f, 1.0f);
    float dot_f = std::clamp(nx * lis_fx_ + ny * lis_fy_ + nz * lis_fz_, -1.0f, 1.0f);
    float dot_u = std::clamp(nx * lis_ux_ + ny * lis_uy_ + nz * lis_uz_, -1.0f, 1.0f);

    float ang = (dot_r + 1.0f) * 0.25f * 3.14159265f;
    float vol = v.base_vol * atten;

    if (binaural_3d_.load()) {
        // Front/back pinna attenuation (sounds behind head are slightly quieter & warmer)
        float back_mul = (dot_f < 0.0f) ? (1.0f + 0.16f * dot_f) : 1.0f;
        // Head-shadow ILD + pinna brightness cue
        float air = std::clamp(1.0f - dist * 0.0022f, 0.42f, 1.0f);
        float back_lp = (dot_f < 0.0f) ? (1.0f + 0.42f * dot_f) : 1.0f;
        float elev_boost = (dot_u > 0.0f) ? (1.0f + 0.08f * dot_u) : (1.0f + 0.12f * dot_u);

        float shadow_l = (dot_r > 0.0f) ? (1.0f - 0.68f * dot_r) : 1.0f;
        float shadow_r = (dot_r < 0.0f) ? (1.0f + 0.68f * dot_r) : 1.0f;

        v.gain_l = vol * back_mul * std::cos(ang) * (0.85f + 0.15f * shadow_l);
        v.gain_r = vol * back_mul * std::sin(ang) * (0.85f + 0.15f * shadow_r);
        v.lp_alpha_l = std::clamp(shadow_l * back_lp * air * elev_boost, 0.16f, 1.0f);
        v.lp_alpha_r = std::clamp(shadow_r * back_lp * air * elev_boost, 0.16f, 1.0f);

        // Woodworth spherical-head ITD micro-delay (~0.63 ms max = 28 samples @ 44.1 kHz)
        int itd = static_cast<int>(std::abs(dot_r) * 28.0f);
        v.delay_l = (dot_r > 0.0f) ? itd : 0;
        v.delay_r = (dot_r < 0.0f) ? itd : 0;
    } else {
        v.gain_l = vol * std::cos(ang);
        v.gain_r = vol * std::sin(ang);
        v.lp_alpha_l = 1.0f;
        v.lp_alpha_r = 1.0f;
        v.delay_l = 0;
        v.delay_r = 0;
    }
}

void AudioEngine::process_reverb_sample(float in_l, float in_r, float& out_l, float& out_r) {
    if (!binaural_3d_.load()) {
        out_l = out_r = 0.0f;
        return;
    }
    const float decay = reverb_in_arena_ ? 0.54f : 0.30f;
    const float wet = reverb_in_arena_ ? 0.28f : 0.13f;

    float d_l1 = rev_l1_[rev_idx_l1_];
    float d_r1 = rev_r1_[rev_idx_r1_];
    float d_l2 = rev_l2_[rev_idx_l2_];
    float d_r2 = rev_r2_[rev_idx_r2_];

    rev_damp_l_ += (d_l1 * 0.55f + d_r2 * 0.45f - rev_damp_l_) * 0.45f;
    rev_damp_r_ += (d_r1 * 0.55f + d_l2 * 0.45f - rev_damp_r_) * 0.45f;

    rev_l1_[rev_idx_l1_] = in_l + rev_damp_r_ * decay;
    rev_r1_[rev_idx_r1_] = in_r + rev_damp_l_ * decay;
    rev_l2_[rev_idx_l2_] = in_l * 0.7f + rev_damp_l_ * (decay * 0.85f);
    rev_r2_[rev_idx_r2_] = in_r * 0.7f + rev_damp_r_ * (decay * 0.85f);

    rev_idx_l1_ = (rev_idx_l1_ + 1) % kRevLenL1;
    rev_idx_r1_ = (rev_idx_r1_ + 1) % kRevLenR1;
    rev_idx_l2_ = (rev_idx_l2_ + 1) % kRevLenL2;
    rev_idx_r2_ = (rev_idx_r2_ + 1) % kRevLenR2;

    out_l = (d_l1 + d_l2 * 0.65f) * wet;
    out_r = (d_r1 + d_r2 * 0.65f) * wet;
}

void AudioEngine::play_sfx(SfxId id, float volume, float pan) {
    if (id < 0 || id >= SFX_COUNT) return;
    std::lock_guard<std::mutex> lock(mtx_);
    const AudioClip& clip = sfx_[id];
    if (clip.pcm.empty()) return;

    pan = std::clamp(pan, -1.0f, 1.0f);
    float ang = (pan + 1.0f) * 0.25f * 3.14159265f;
    float gl = volume * std::cos(ang);
    float gr = volume * std::sin(ang);

    int dl = 0, dr = 0;
    if (binaural_3d_.load() && hrtf_itd_.load()) {
        int itd = static_cast<int>(std::abs(pan) * 20.0f);
        if (pan > 0.0f) dl = itd;
        else if (pan < 0.0f) dr = itd;
    }

    Voice nv{};
    nv.active = true;
    nv.clip = &clip;
    nv.gain_l = gl;
    nv.gain_r = gr;
    nv.delay_l = dl;
    nv.delay_r = dr;
    nv.spatial = false;

    for (auto& v : voices_) {
        if (!v.active) {
            v = nv;
            return;
        }
    }
    voices_[0] = nv;
}

void AudioEngine::play_sfx_3d(SfxId id, float wx, float wy, float wz,
                              float listener_x, float listener_y, float listener_z,
                              float listener_yaw_deg, float base_volume) {
    if (id < 0 || id >= SFX_COUNT) return;
    std::lock_guard<std::mutex> lock(mtx_);
    const AudioClip& clip = sfx_[id];
    if (clip.pcm.empty()) return;

    if (!listener_pose_valid_) {
        float rad = listener_yaw_deg * (3.14159265f / 180.0f);
        lis_x_ = listener_x; lis_y_ = listener_y; lis_z_ = listener_z;
        lis_fx_ = std::cos(rad); lis_fy_ = std::sin(rad); lis_fz_ = 0.0f;
        lis_rx_ = std::sin(rad); lis_ry_ = -std::cos(rad); lis_rz_ = 0.0f;
        lis_ux_ = 0.0f; lis_uy_ = 0.0f; lis_uz_ = 1.0f;
    }

    Voice nv{};
    nv.active = true;
    nv.clip = &clip;
    nv.spatial = true;
    nv.src_x = wx;
    nv.src_y = wy;
    nv.src_z = wz;
    nv.base_vol = base_volume;
    update_voice_3d_params(nv);
    if (nv.gain_l + nv.gain_r < 0.02f) return;

    for (auto& v : voices_) {
        if (!v.active) {
            v = nv;
            return;
        }
    }
    voices_[0] = nv;
}

bool AudioEngine::play_music(const OperaVfs& vfs, const std::string& vfs_path, bool loop) {
    if (vfs_path == current_music_path_ && music_playing_) return true;
    std::vector<uint8_t> raw;
    if (!vfs.read_file(vfs_path, raw)) return false;
    AudioClip clip;
    if (!decode_aiff_memory(raw, clip)) return false;

    std::lock_guard<std::mutex> lock(mtx_);
    music_ = std::move(clip);
    music_cursor_ = 0;
    music_loop_ = loop;
    music_playing_ = true;
    current_music_path_ = vfs_path;
    IM_LOGI("AudioEngine: streaming music '%s' (%.1f sec)",
            vfs_path.c_str(),
            static_cast<double>(music_.pcm.size()) / static_cast<double>(kOutRate * std::max(1, music_.channels)));
    return true;
}

void AudioEngine::stop_music() {
    std::lock_guard<std::mutex> lock(mtx_);
    music_playing_ = false;
    music_cursor_ = 0;
    current_music_path_.clear();
}

void AudioEngine::clear_stream_queue() {
    std::lock_guard<std::mutex> lock(mtx_);
    stream_fifo_.clear();
}

void AudioEngine::queue_stream_pcm(const int16_t* samples, size_t frame_count, int sample_rate, int channels) {
    if (!samples || frame_count == 0 || sample_rate <= 0 || channels < 1 || channels > 2) return;

    std::vector<int16_t> in_vec(samples, samples + frame_count * static_cast<size_t>(channels));
    std::vector<int16_t> resampled;
    resample_linear(in_vec, sample_rate, channels, resampled, kOutRate);

    std::lock_guard<std::mutex> lock(mtx_);
    // Cap queue at ~4 seconds to avoid unbounded growth
    constexpr size_t kMaxSamples = kOutRate * 4 * 2;
    if (stream_fifo_.size() > kMaxSamples) {
        stream_fifo_.erase(stream_fifo_.begin(), stream_fifo_.begin() + (stream_fifo_.size() - kMaxSamples / 2));
    }
    if (channels == 1) {
        for (int16_t s : resampled) {
            stream_fifo_.push_back(s);
            stream_fifo_.push_back(s);
        }
    } else {
        for (int16_t s : resampled) {
            stream_fifo_.push_back(s);
        }
    }
}

size_t AudioEngine::queued_stream_frames() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return stream_fifo_.size() / 2;
}

void AudioEngine::ensure_procedural_clips() {
    if (!proc_step_pavement_.pcm.empty() && !proc_step_splash_.pcm.empty()) return;

    auto next_noise = [](uint32_t& s) -> float {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return static_cast<float>(static_cast<int32_t>(s & 0xffffu) - 32768) / 32768.0f;
    };

    // 1. Soft cyberpunk boot footstep on pavement (~70 ms)
    {
        constexpr size_t kN = static_cast<size_t>(kOutRate * 0.070);
        proc_step_pavement_.sample_rate = kOutRate;
        proc_step_pavement_.channels = 1;
        proc_step_pavement_.pcm.resize(kN);
        uint32_t rng = 0x12345678u;
        float lp = 0.0f;
        for (size_t i = 0; i < kN; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(kOutRate);
            float env = std::exp(-t * 52.0f);
            float thud = std::sin(kTwoPi * (95.0f - t * 420.0f) * t) * 0.65f;
            float n = next_noise(rng);
            lp += (n - lp) * 0.22f;
            float s = (thud + lp * 0.55f) * env * 9500.0f;
            proc_step_pavement_.pcm[i] = clamp_i16(s);
        }
    }

    // 2. Water wading splash in lakes (~155 ms)
    {
        constexpr size_t kN = static_cast<size_t>(kOutRate * 0.155);
        proc_step_splash_.sample_rate = kOutRate;
        proc_step_splash_.channels = 1;
        proc_step_splash_.pcm.resize(kN);
        uint32_t rng = 0x87654321u;
        float lp1 = 0.0f, lp2 = 0.0f;
        for (size_t i = 0; i < kN; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(kOutRate);
            float attack = std::min(1.0f, t / 0.014f);
            float env = attack * std::exp(-t * 21.0f);
            float n = next_noise(rng);
            lp1 += (n - lp1) * 0.35f;
            lp2 += (lp1 - lp2) * 0.08f;
            float band = lp1 - lp2;  // band-pass water hiss
            float bloop = std::sin(kTwoPi * (260.0f + t * 900.0f) * t) * std::exp(-t * 38.0f) * 0.28f;
            float s = (band * 0.95f + bloop) * env * 12000.0f;
            proc_step_splash_.pcm[i] = clamp_i16(s);
        }
    }
}

void AudioEngine::play_footstep(bool in_lake, bool left_foot) {
    std::lock_guard<std::mutex> lock(mtx_);
    ensure_procedural_clips();
    const AudioClip& clip = in_lake ? proc_step_splash_ : proc_step_pavement_;
    if (clip.pcm.empty()) return;

    float vol = in_lake ? 0.55f : 0.38f;
    float pan = left_foot ? -0.18f : 0.18f;
    float ang = (pan + 1.0f) * 0.25f * 3.14159265f;
    float gl = vol * std::cos(ang);
    float gr = vol * std::sin(ang);

    for (auto& v : voices_) {
        if (!v.active) {
            v = {true, &clip, 0, gl, gr, 0, 0};
            return;
        }
    }
    voices_[kMaxVoices - 1] = {true, &clip, 0, gl, gr, 0, 0};
}

void AudioEngine::set_world_ambience(float intensity, bool in_arena) {
    std::lock_guard<std::mutex> lock(mtx_);
    ambience_intensity_ = std::clamp(intensity, 0.0f, 1.0f);
    ambience_arena_ = in_arena;
}

void AudioEngine::synth_ambience_sample(float& out_l, float& out_r) {
    if (ambience_intensity_ <= 0.001f) {
        out_l = out_r = 0.0f;
        return;
    }
    // Filtered pink-ish wind noise + subtle cyberpunk power-grid sub-hum
    amb_rng_ ^= amb_rng_ << 13;
    amb_rng_ ^= amb_rng_ >> 17;
    amb_rng_ ^= amb_rng_ << 5;
    float n1 = static_cast<float>(static_cast<int32_t>(amb_rng_ & 0xffffu) - 32768) / 32768.0f;
    float n2 = static_cast<float>(static_cast<int32_t>((amb_rng_ >> 16) & 0xffffu) - 32768) / 32768.0f;

    float cutoff = ambience_arena_ ? 0.012f : 0.024f;
    amb_lp_l_ += (n1 - amb_lp_l_) * cutoff;
    amb_lp_r_ += (n2 - amb_lp_r_) * cutoff;

    amb_lfo_ = std::fmod(amb_lfo_ + kTwoPi * 0.14 / kOutRate, kTwoPi);
    double hum_hz = ambience_arena_ ? 48.0 : 58.0;
    amb_hum_phase_ = std::fmod(amb_hum_phase_ + kTwoPi * hum_hz / kOutRate, kTwoPi);

    float sway = 0.72f + 0.28f * static_cast<float>(std::sin(amb_lfo_));
    float hum = static_cast<float>(std::sin(amb_hum_phase_)) * 0.18f;
    float amp = ambience_intensity_ * 1250.0f;
    out_l = (amb_lp_l_ * sway + hum) * amp;
    out_r = (amb_lp_r_ * (1.44f - sway) + hum) * amp;
}

void AudioEngine::set_spire_synth(SpireSynthKind kind, float intensity) {
    std::lock_guard<std::mutex> lock(mtx_);
    spire_kind_ = kind;
    spire_intensity_ = std::clamp(intensity, 0.0f, 1.0f);
}

void AudioEngine::synth_spire_sample(float& out_l, float& out_r) {
    if (spire_kind_ == SpireSynthKind::None || spire_intensity_ <= 0.001f) {
        out_l = out_r = 0.0f;
        return;
    }
    double f1 = 110.0, f2 = 165.0, f3 = 220.0, lfo_hz = 0.6;
    if (spire_kind_ == SpireSynthKind::GoodSpire) {
        f1 = 130.81; f2 = 196.00; f3 = 261.63; lfo_hz = 0.8;  // C3 + G3 + C4 warm harmonic triad
    } else if (spire_kind_ == SpireSynthKind::BadSpire) {
        f1 = 73.42; f2 = 77.78; f3 = 110.0; lfo_hz = 2.4;     // dark dissonant minor-second drone
    } else if (spire_kind_ == SpireSynthKind::HealingSpire) {
        f1 = 220.0; f2 = 329.63; f3 = 440.0; lfo_hz = 1.6;    // uplifting A3-E4-A4 healing resonance
    }

    spire_phase1_ = std::fmod(spire_phase1_ + kTwoPi * f1 / kOutRate, kTwoPi);
    spire_phase2_ = std::fmod(spire_phase2_ + kTwoPi * f2 / kOutRate, kTwoPi);
    spire_phase3_ = std::fmod(spire_phase3_ + kTwoPi * f3 / kOutRate, kTwoPi);
    spire_lfo_ = std::fmod(spire_lfo_ + kTwoPi * lfo_hz / kOutRate, kTwoPi);

    float env = 0.65f + 0.35f * static_cast<float>(std::sin(spire_lfo_));
    float s1 = static_cast<float>(std::sin(spire_phase1_));
    float s2 = static_cast<float>(std::sin(spire_phase2_));
    float s3 = static_cast<float>(std::sin(spire_phase3_));
    float amp = spire_intensity_ * 2800.0f * env;
    out_l = (s1 * 0.50f + s2 * 0.32f + s3 * 0.18f) * amp;
    out_r = (s1 * 0.50f + s2 * 0.18f + s3 * 0.32f) * amp;
}

void AudioEngine::mix_stereo_i16(int16_t* out_lr, size_t frames) {
    if (!out_lr || frames == 0) return;
    std::lock_guard<std::mutex> lock(mtx_);

    const float master = master_vol_.load();
    const bool mus_on = music_enabled_.load() && music_playing_ && !music_.pcm.empty();
    const size_t mus_ch = static_cast<size_t>(std::max(1, music_.channels));
    const size_t mus_frames = music_.pcm.size() / mus_ch;

    // Re-spatialize active 3D voices against the live 6DoF HMD head orientation once per block
    for (auto& v : voices_) {
        if (v.active && v.spatial) {
            update_voice_3d_params(v);
        }
    }

    // Spatialize central DOAsys Spire hum toward (0, 0, 15) when 3D binaural is active
    float spire_gl = 1.0f, spire_gr = 1.0f;
    if (binaural_3d_.load() && listener_pose_valid_ && spire_kind_ != SpireSynthKind::None) {
        float dx = -lis_x_, dy = -lis_y_, dz = 15.0f - lis_z_;
        float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > 1.0f) {
            float pan = std::clamp((dx * lis_rx_ + dy * lis_ry_ + dz * lis_rz_) / d, -1.0f, 1.0f);
            float ang = (pan + 1.0f) * 0.25f * 3.14159265f;
            spire_gl = std::cos(ang) * 1.414f;
            spire_gr = std::sin(ang) * 1.414f;
        }
    }

    for (size_t f = 0; f < frames; ++f) {
        float acc_l = 0.0f;
        float acc_r = 0.0f;
        float rev_in_l = 0.0f;
        float rev_in_r = 0.0f;

        // 1. Streaming music
        if (mus_on && mus_frames > 0) {
            if (music_cursor_ >= mus_frames) {
                if (music_loop_) music_cursor_ = 0;
                else music_playing_ = false;
            }
            if (music_playing_) {
                if (mus_ch == 1) {
                    float s = static_cast<float>(music_.pcm[music_cursor_]) * 0.32f;
                    acc_l += s;
                    acc_r += s;
                } else {
                    acc_l += static_cast<float>(music_.pcm[music_cursor_ * 2 + 0]) * 0.32f;
                    acc_r += static_cast<float>(music_.pcm[music_cursor_ * 2 + 1]) * 0.32f;
                }
                ++music_cursor_;
            }
        }

        // 2. Synchronized Film / Speech stream FIFO
        if (stream_fifo_.size() >= 2) {
            acc_l += static_cast<float>(stream_fifo_[0]) * 0.85f;
            acc_r += static_cast<float>(stream_fifo_[1]) * 0.85f;
            stream_fifo_.pop_front();
            stream_fifo_.pop_front();
        }

        // 3. Active SFX voices (with per-ear binaural head-shadow LP filter & ITD)
        for (auto& v : voices_) {
            if (!v.active || !v.clip) continue;
            const auto& pcm = v.clip->pcm;
            size_t ch = static_cast<size_t>(std::max(1, v.clip->channels));
            size_t total_f = pcm.size() / ch;
            if (v.cursor >= total_f + 32) {
                v.active = false;
                continue;
            }
            auto sample_at = [&](size_t idx, size_t c) -> float {
                if (idx >= total_f) return 0.0f;
                return static_cast<float>(pcm[idx * ch + std::min(c, ch - 1)]);
            };
            size_t idx_l = (v.cursor >= static_cast<size_t>(v.delay_l)) ? (v.cursor - static_cast<size_t>(v.delay_l)) : total_f;
            size_t idx_r = (v.cursor >= static_cast<size_t>(v.delay_r)) ? (v.cursor - static_cast<size_t>(v.delay_r)) : total_f;
            float sl = sample_at(idx_l, 0);
            float sr = sample_at(idx_r, 1);
            if (v.spatial) {
                v.lp_l += (sl - v.lp_l) * v.lp_alpha_l;
                v.lp_r += (sr - v.lp_r) * v.lp_alpha_r;
                float vl = v.lp_l * v.gain_l;
                float vr = v.lp_r * v.gain_r;
                acc_l += vl;
                acc_r += vr;
                rev_in_l += vl;
                rev_in_r += vr;
            } else {
                acc_l += sl * v.gain_l;
                acc_r += sr * v.gain_r;
            }
            ++v.cursor;
        }

        // 3b. Acoustic environment reverb (open city vs enclosed boss arena)
        float rv_l = 0.0f, rv_r = 0.0f;
        process_reverb_sample(rev_in_l, rev_in_r, rv_l, rv_r);
        acc_l += rv_l;
        acc_r += rv_r;

        // 4. Native procedural Spire Synth (spatialized toward central spire)
        float sp_l = 0.0f, sp_r = 0.0f;
        synth_spire_sample(sp_l, sp_r);
        acc_l += sp_l * spire_gl;
        acc_r += sp_r * spire_gr;

        // 5. Optional procedural cyberpunk city wind / arena ambience bed
        float am_l = 0.0f, am_r = 0.0f;
        synth_ambience_sample(am_l, am_r);
        acc_l += am_l;
        acc_r += am_r;

        out_lr[f * 2 + 0] = clamp_i16(acc_l * master);
        out_lr[f * 2 + 1] = clamp_i16(acc_r * master);
    }
}

}  // namespace im
