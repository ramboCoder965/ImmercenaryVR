#include "media/cinepak_player.h"
#include "core/log.h"

#include <algorithm>
#include <cstring>

namespace im {

namespace {

constexpr uint32_t kTagSHDR = 0x53484452u;  // 'SHDR'
constexpr uint32_t kTagFILM = 0x46494c4du;  // 'FILM'
constexpr uint32_t kTagFHDR = 0x46484452u;  // 'FHDR'
constexpr uint32_t kTagFRME = 0x46524d45u;  // 'FRME'
constexpr uint32_t kTagSNDS = 0x534e4453u;  // 'SNDS'
constexpr uint32_t kTagSSMP = 0x53534d50u;  // 'SSMP'
constexpr uint32_t kTagCTRL = 0x4354524cu;  // 'CTRL'
constexpr uint32_t kTagSTOP = 0x53544f50u;  // 'STOP'
constexpr uint32_t kTagDACQ = 0x44414351u;  // 'DACQ'
constexpr uint32_t kTagMTBL = 0x4d54424cu;  // 'MTBL'

inline uint32_t rd_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

// Immercenary's exact 3DO ordered RGB555 dither matrices (docs/12-datastream.md, raster order TL, TR, BL, BR)
constexpr tdk_dither kImmercenaryDither = {
    {
        {0, 7, 5, 2},  // red
        {1, 6, 4, 3},  // green
        {6, 1, 3, 4},  // blue
    },
    {0, 4, 6, 2},      // v4 luma
};

}  // namespace

CinepakPlayer::~CinepakPlayer() {
    close();
}

void CinepakPlayer::close() {
    if (codec_) {
        tdk_cinepak_free(codec_);
        codec_ = nullptr;
    }
    data_.clear();
    markers_.clear();
    rgba_.clear();
    path_.clear();
    width_ = height_ = 0;
    frames_decoded_ = 0;
    frame_accum_ = 0.0f;
    sdx2_state_[0] = sdx2_state_[1] = 0;
    open_ = false;
    finished_ = false;
}

std::vector<StreamMarker> CinepakPlayer::parse_markers(const std::vector<uint8_t>& stream_bytes) {
    std::vector<StreamMarker> out;
    if (stream_bytes.size() < 24) return out;

    tdk_stream s{};
    tdk_stream_init(&s, stream_bytes.data(), static_cast<uint32_t>(stream_bytes.size()));
    tdk_chunk c{};
    // Marker table sits near the front of the stream (first couple blocks)
    int inspected = 0;
    while (tdk_stream_next(&s, &c) && inspected < 64) {
        ++inspected;
        if (c.tag == kTagDACQ && c.sub == kTagMTBL && c.size > 0x14) {
            for (uint32_t off = 0x14; off + 8 <= c.size; off += 8) {
                uint32_t t = rd_be32(c.data + off);
                uint32_t bo = rd_be32(c.data + off + 4);
                out.push_back({t, bo});
            }
            break;
        }
    }
    return out;
}

void CinepakPlayer::parse_headers_and_seek(int64_t seek_marker_time) {
    markers_ = parse_markers(data_);

    // Inspect initial chunks to learn width/height & audio rate/channels
    tdk_stream probe{};
    tdk_stream_init(&probe, data_.data(), static_cast<uint32_t>(data_.size()));
    tdk_chunk c{};
    bool got_fhdr = false;
    bool got_snds = false;
    int scanned = 0;
    while (tdk_stream_next(&probe, &c) && scanned < 256) {
        ++scanned;
        if (c.tag == kTagFILM && c.sub == kTagFHDR && c.size >= 0x24) {
            uint32_t raw_h = rd_be32(c.data + 0x1c);
            uint32_t raw_w = rd_be32(c.data + 0x20);
            if (raw_w > 0 && raw_h > 0 && raw_w <= 2048 && raw_h <= 2048) {
                height_ = static_cast<int>(raw_h);
                width_ = static_cast<int>(raw_w);
                got_fhdr = true;
            }
        } else if (c.tag == kTagSNDS && c.sub == kTagSHDR && c.size >= 0x38) {
            audio_rate_ = static_cast<int>(rd_be32(c.data + 0x2c));
            audio_channels_ = static_cast<int>(rd_be32(c.data + 0x30));
            if (audio_rate_ <= 0) audio_rate_ = 22050;
            if (audio_channels_ < 1 || audio_channels_ > 2) audio_channels_ = 1;
            got_snds = true;
        }
        if (got_fhdr && got_snds) break;
    }

    // Re-init live stream cursor
    tdk_stream_init(&stream_, data_.data(), static_cast<uint32_t>(data_.size()));

    // Seek to marker byte offset if requested
    if (seek_marker_time >= 0 && !markers_.empty()) {
        uint32_t best_off = 0;
        bool found = false;
        for (const auto& mk : markers_) {
            if (mk.time == static_cast<uint32_t>(seek_marker_time)) {
                best_off = mk.byte_offset;
                found = true;
                break;
            }
        }
        if (found && best_off < data_.size()) {
            stream_.off = best_off;
        }
    }

    if (width_ > 0 && height_ > 0 && width_ <= 2048 && height_ <= 2048) {
        codec_ = tdk_cinepak_new(width_, height_, use_dither_ ? &kImmercenaryDither : nullptr);
        rgba_.assign(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4u, 255);
    }
}

bool CinepakPlayer::open(const OperaVfs& vfs, const std::string& vfs_path,
                         int64_t seek_marker_time, bool authentic_3do_dither) {
    close();
    if (!vfs.read_file(vfs_path, data_) || data_.size() < 32) {
        IM_LOGW("CinepakPlayer: failed to read %s", vfs_path.c_str());
        return false;
    }
    path_ = vfs_path;
    use_dither_ = authentic_3do_dither;
    parse_headers_and_seek(seek_marker_time);

    open_ = true;
    finished_ = false;
    IM_LOGI("CinepakPlayer: opened %s (%dx%d, audio=%dHz %dch, %zu markers)",
            vfs_path.c_str(), width_, height_, audio_rate_, audio_channels_, markers_.size());
    return true;
}

bool CinepakPlayer::step_frame(AudioEngine* audio) {
    if (!open_ || finished_) return false;

    tdk_chunk c{};
    while (tdk_stream_next(&stream_, &c)) {
        if (c.tag == kTagCTRL && c.sub == kTagSTOP) {
            finished_ = true;
            return false;
        }
        if (c.tag == kTagFILM && c.sub == kTagFHDR && c.size >= 0x24) {
            uint32_t raw_h = rd_be32(c.data + 0x1c);
            uint32_t raw_w = rd_be32(c.data + 0x20);
            if (raw_w > 0 && raw_h > 0 && raw_w <= 2048 && raw_h <= 2048) {
                int nw = static_cast<int>(raw_w);
                int nh = static_cast<int>(raw_h);
                if (nw != width_ || nh != height_ || !codec_) {
                    if (codec_) tdk_cinepak_free(codec_);
                    width_ = nw;
                    height_ = nh;
                    codec_ = tdk_cinepak_new(width_, height_, use_dither_ ? &kImmercenaryDither : nullptr);
                    rgba_.assign(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4u, 255);
                }
            }
        } else if (c.tag == kTagSNDS && c.sub == kTagSHDR && c.size >= 0x38) {
            audio_rate_ = static_cast<int>(rd_be32(c.data + 0x2c));
            audio_channels_ = static_cast<int>(rd_be32(c.data + 0x30));
            if (audio_rate_ < 4000 || audio_rate_ > 96000) audio_rate_ = 22050;
            if (audio_channels_ < 1 || audio_channels_ > 2) audio_channels_ = 1;
            sdx2_state_[0] = sdx2_state_[1] = 0;
        } else if (c.tag == kTagSNDS && c.sub == kTagSSMP && c.size > 0x18) {
            uint32_t nbytes = rd_be32(c.data + 0x14);
            if (nbytes > c.size - 0x18) nbytes = c.size - 0x18;
            if (nbytes > 0) {
                std::vector<int16_t> pcm(nbytes);
                tdk_sdx2(c.data + 0x18, nbytes, audio_channels_, sdx2_state_, pcm.data());
                if (audio) {
                    audio->queue_stream_pcm(pcm.data(), nbytes / static_cast<size_t>(audio_channels_),
                                            audio_rate_, audio_channels_);
                }
            }
        } else if (c.tag == kTagFILM && c.sub == kTagFRME && c.size > 0x1c && codec_) {
            uint32_t fsz = rd_be32(c.data + 0x18);
            if (fsz > c.size - 0x1c) fsz = c.size - 0x1c;
            if (tdk_cinepak_frame(codec_, c.data + 0x1c, fsz) == 0) {
                const uint8_t* rgb = tdk_cinepak_rgb(codec_);
                const size_t npix = static_cast<size_t>(width_ * height_);
                for (size_t i = 0; i < npix; ++i) {
                    rgba_[i * 4 + 0] = rgb[i * 3 + 0];
                    rgba_[i * 4 + 1] = rgb[i * 3 + 1];
                    rgba_[i * 4 + 2] = rgb[i * 3 + 2];
                    rgba_[i * 4 + 3] = 255;
                }
                ++frames_decoded_;
                return true;
            }
        }
    }

    finished_ = true;
    return false;
}

bool CinepakPlayer::update(float dt_sec, AudioEngine* audio) {
    if (!open_ || finished_) return false;
    // Retail disc Cinepak streams play at 15 fps (docs/12-datastream.md)
    constexpr float kFramePeriod = 1.0f / 15.0f;
    frame_accum_ += std::clamp(dt_sec, 0.0f, 0.25f);
    bool updated = false;
    if (frames_decoded_ == 0) {
        updated = step_frame(audio);
    } else {
        while (frame_accum_ >= kFramePeriod && !finished_) {
            frame_accum_ -= kFramePeriod;
            if (step_frame(audio)) updated = true;
        }
    }
    return updated;
}

bool CinepakPlayer::extract_sdx2_segment(const std::vector<uint8_t>& stream_bytes,
                                         uint32_t marker_time,
                                         std::vector<int16_t>& out_pcm,
                                         int& out_rate,
                                         int& out_channels) {
    out_pcm.clear();
    out_rate = 22050;
    out_channels = 1;
    auto markers = parse_markers(stream_bytes);
    if (markers.empty()) return false;

    uint32_t start_off = 0;
    uint32_t end_off = static_cast<uint32_t>(stream_bytes.size());
    bool found = false;
    for (size_t i = 0; i < markers.size(); ++i) {
        if (markers[i].time == marker_time) {
            start_off = markers[i].byte_offset;
            if (i + 1 < markers.size() && markers[i + 1].byte_offset > start_off) {
                end_off = markers[i + 1].byte_offset;
            }
            found = true;
            break;
        }
    }
    if (!found || start_off >= stream_bytes.size()) return false;

    tdk_stream s{};
    tdk_stream_init(&s, stream_bytes.data(), static_cast<uint32_t>(stream_bytes.size()));
    s.off = start_off;

    int32_t st[2] = {0, 0};
    tdk_chunk c{};
    while (tdk_stream_next(&s, &c)) {
        if (c.off >= end_off && !out_pcm.empty()) break;
        if (c.tag == kTagCTRL && c.sub == kTagSTOP && !out_pcm.empty()) break;
        if (c.tag == kTagSNDS && c.sub == kTagSHDR && c.size >= 0x38) {
            out_rate = static_cast<int>(rd_be32(c.data + 0x2c));
            out_channels = static_cast<int>(rd_be32(c.data + 0x30));
            if (out_rate <= 0) out_rate = 22050;
            if (out_channels < 1 || out_channels > 2) out_channels = 1;
            st[0] = st[1] = 0;
        } else if (c.tag == kTagSNDS && c.sub == kTagSSMP && c.size > 0x18) {
            uint32_t nbytes = rd_be32(c.data + 0x14);
            if (0x18 + nbytes > c.size) nbytes = c.size - 0x18;
            if (nbytes > 0) {
                size_t old_sz = out_pcm.size();
                out_pcm.resize(old_sz + nbytes);
                tdk_sdx2(c.data + 0x18, nbytes, out_channels, st, out_pcm.data() + old_sz);
            }
        }
    }
    return !out_pcm.empty();
}

}  // namespace im
