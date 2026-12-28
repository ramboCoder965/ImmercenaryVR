#pragma once

#include "assets/opera_vfs.h"
#include "audio/audio_engine.h"

extern "C" {
#include "tdk_stream.h"
}

#include <cstdint>
#include <string>
#include <vector>

namespace im {

struct StreamMarker {
    uint32_t time = 0;
    uint32_t byte_offset = 0;
};

// Native 3DO DataStream Cinepak Video + SDX2 Audio Player powered by 3dokit's C99 `tdk_stream.c`.
// Supports standalone `.strm` films, multi-film `*Files` containers with `DACQ`/`MTBL` marker
// seeking, and authentic 3DO RGB555 ordered dithering (or clean 8-bit truecolor).
class CinepakPlayer {
public:
    CinepakPlayer() = default;
    ~CinepakPlayer();

    CinepakPlayer(const CinepakPlayer&) = delete;
    CinepakPlayer& operator=(const CinepakPlayer&) = delete;

    // Open a DataStream file from OperaVfs (optionally seeking to a DACQ/MTBL marker time).
    bool open(const OperaVfs& vfs, const std::string& vfs_path,
              int64_t seek_marker_time = -1, bool authentic_3do_dither = false);
    void close();

    // Advance playback by dt_sec; decodes video frames at 15 fps and queues SDX2 audio into `audio`.
    // Returns true if a new video frame was decoded this call.
    bool update(float dt_sec, AudioEngine* audio = nullptr);

    // Decode the next single video frame immediately (useful for tests & scrubbing).
    bool step_frame(AudioEngine* audio = nullptr);

    bool is_open() const { return open_; }
    bool is_finished() const { return finished_; }
    int width() const { return width_; }
    int height() const { return height_; }
    int frames_decoded() const { return frames_decoded_; }
    int audio_sample_rate() const { return audio_rate_; }
    int audio_channels() const { return audio_channels_; }
    const std::vector<uint8_t>& frame_rgba() const { return rgba_; }
    const std::vector<StreamMarker>& markers() const { return markers_; }
    const std::string& path() const { return path_; }

    // Helper: extract one marker-bounded SDX2 audio segment from a stream (e.g., SpeechStream).
    static bool extract_sdx2_segment(const std::vector<uint8_t>& stream_bytes,
                                     uint32_t marker_time,
                                     std::vector<int16_t>& out_pcm,
                                     int& out_rate,
                                     int& out_channels);

    static std::vector<StreamMarker> parse_markers(const std::vector<uint8_t>& stream_bytes);

private:
    void parse_headers_and_seek(int64_t seek_marker_time);

    std::string path_;
    std::vector<uint8_t> data_;
    std::vector<StreamMarker> markers_;
    tdk_stream stream_{};
    tdk_cinepak* codec_ = nullptr;
    bool use_dither_ = false;

    int width_ = 0;
    int height_ = 0;
    int audio_rate_ = 22050;
    int audio_channels_ = 1;
    int32_t sdx2_state_[2] = {0, 0};

    std::vector<uint8_t> rgba_;  // width * height * 4
    float frame_accum_ = 0.0f;
    int frames_decoded_ = 0;
    bool open_ = false;
    bool finished_ = false;
};

}  // namespace im
