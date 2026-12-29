#pragma once

#include "assets/cel_assets.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace im {

// Compact vertex for a custom-rigged .im3d character mesh (matches scripts/rig_3d_character_blender.py).
struct Char3DVertex {
    float pos[3];
    float norm[3];
    float uv[2];
    uint8_t joints[4];
    uint8_t weights[4];
};

// One loaded rigged & animated 3D character model (.im3d).
struct CharacterModel {
    static constexpr uint32_t kMaxBones = 24;
    static constexpr uint32_t kMaxClips = 8;

    bool valid = false;
    uint32_t num_bones = 0;
    uint32_t num_clips = 0;        // 0=Idle, 1=Run, 2=Strike, 3=Hit
    uint32_t frames_per_clip = 0;  // typically 12

    std::vector<Char3DVertex> vertices;
    std::vector<uint32_t> indices;
    // Flat array: [clip * frames_per_clip * num_bones + frame * num_bones + bone]
    std::vector<glm::mat4> skin_frames;
    RgbaImage texture;

    // Evaluate smoothly interpolated bone skinning palette for (clip_idx, anim_t_01 in [0..1]).
    void eval_pose(uint32_t clip_idx, float anim_t_01, std::array<glm::mat4, kMaxBones>& out_bones) const;
};

// Bank of up to 19 optional 3D character models (char_00.im3d .. char_18.im3d).
class CharacterModelBank {
public:
    static constexpr int kNumChars = 19;

    // Load any available char_00.im3d .. char_18.im3d files from models_dir.
    // Returns number of models successfully loaded (0 is valid; engine falls back to 2D/2.5D sprites).
    int load_from_directory(const std::filesystem::path& models_dir);

    // Load a single .im3d file from raw bytes (also used by unit/fuzz tests).
    static bool load_im3d_bytes(const uint8_t* data, size_t size, CharacterModel& out);

    bool has_model(int cid) const {
        return cid >= 0 && cid < kNumChars && models_[static_cast<size_t>(cid)].valid;
    }

    const CharacterModel& model(int cid) const {
        return models_[static_cast<size_t>(cid)];
    }

    int loaded_count() const { return loaded_count_; }

private:
    std::array<CharacterModel, kNumChars> models_{};
    int loaded_count_ = 0;
};

}  // namespace im
