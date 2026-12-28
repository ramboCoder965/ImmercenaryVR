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

void AudioEngine::play_sfx(SfxId id, float volume, float pan) {
    if (id < 0 || id >= SFX_COUNT) return;
    std::lock_guard<std::mutex> lock(mtx_);
    const AudioClip& clip = sfx_[id];
    if (clip.pcm.empty()) return;

    pan = std::clamp(pan, -1.0f, 1.0f);
    float ang = (pan + 1.0f) * 0.25f * 3.14159265f;
    float gl = volume * std::cos(ang);
    float gr = volume * std::sin(ang);

    // Subtle ITD micro-delay (~0.45 ms max = ~20 samples @ 44.1 kHz) for VR spatial immersion
    int dl = 0, dr = 0;
    if (hrtf_itd_.load()) {
        int itd = static_cast<int>(std::abs(pan) * 20.0f);
        if (pan > 0.0f) dl = itd;
        else if (pan < 0.0f) dr = itd;
    }

    for (auto& v : voices_) {
        if (!v.active) {
            v = {true, &clip, 0, gl, gr, dl, dr};
            return;
        }
    }
    // Steal voice 0 if full
    voices_[0] = {true, &clip, 0, gl, gr, dl, dr};
}

void AudioEngine::play_sfx_3d(SfxId id, float wx, float wy, float wz,
                              float listener_x, float listener_y, float listener_z,
                              float listener_yaw_deg, float base_volume) {
    float dx = wx - listener_x;
    float dy = wy - listener_y;
    float dz = wz - listener_z;
    float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    float atten = 1.0f / (1.0f + dist * 0.018f);
    if (atten < 0.03f) return;

    float rad = listener_yaw_deg * (3.14159265f / 180.0f);
    float right_x = std::sin(rad);
    float right_y = -std::cos(rad);
    float pan = (dist > 1e-3f) ? std::clamp((dx * right_x + dy * right_y) / dist, -1.0f, 1.0f) : 0.0f;
    play_sfx(id, base_volume * atten, pan);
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

    for (size_t f = 0; f < frames; ++f) {
        float acc_l = 0.0f;
        float acc_r = 0.0f;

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

        // 3. Active SFX voices
        for (auto& v : voices_) {
            if (!v.active || !v.clip) continue;
            const auto& pcm = v.clip->pcm;
            size_t ch = static_cast<size_t>(std::max(1, v.clip->channels));
            size_t total_f = pcm.size() / ch;
            if (v.cursor >= total_f + 24) {
                v.active = false;
                continue;
            }
            auto sample_at = [&](size_t idx, size_t c) -> float {
                if (idx >= total_f) return 0.0f;
                return static_cast<float>(pcm[idx * ch + std::min(c, ch - 1)]);
            };
            size_t idx_l = (v.cursor >= static_cast<size_t>(v.delay_l)) ? (v.cursor - static_cast<size_t>(v.delay_l)) : total_f;
            size_t idx_r = (v.cursor >= static_cast<size_t>(v.delay_r)) ? (v.cursor - static_cast<size_t>(v.delay_r)) : total_f;
            acc_l += sample_at(idx_l, 0) * v.gain_l;
            acc_r += sample_at(idx_r, 1) * v.gain_r;
            ++v.cursor;
        }

        // 4. Native procedural Spire Synth
        float sp_l = 0.0f, sp_r = 0.0f;
        synth_spire_sample(sp_l, sp_r);
        acc_l += sp_l;
        acc_r += sp_r;

        out_lr[f * 2 + 0] = clamp_i16(acc_l * master);
        out_lr[f * 2 + 1] = clamp_i16(acc_r * master);
    }
}

}  // namespace im
