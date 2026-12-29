#include "assets/char_model.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace im {

namespace {

inline uint32_t rd_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline float rd_f32_le(const uint8_t* p) {
    uint32_t u = rd_u32_le(p);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(float));
    return std::isfinite(f) ? f : 0.0f;
}

}  // namespace

void CharacterModel::eval_pose(uint32_t clip_idx, float anim_t_01,
                               std::array<glm::mat4, kMaxBones>& out_bones) const {
    const uint32_t nb = std::min(num_bones, kMaxBones);
    for (uint32_t b = 0; b < nb; ++b) {
        out_bones[b] = glm::mat4(1.0f);
    }
    if (!valid || nb == 0 || num_clips == 0 || frames_per_clip == 0) return;

    const uint32_t c = std::min(clip_idx, num_clips - 1u);
    float wrapped = anim_t_01 - std::floor(anim_t_01);
    float fpos = wrapped * static_cast<float>(frames_per_clip);
    uint32_t f0 = static_cast<uint32_t>(fpos) % frames_per_clip;
    uint32_t f1 = (f0 + 1u) % frames_per_clip;
    float frac = fpos - std::floor(fpos);

    const size_t base0 = (static_cast<size_t>(c) * frames_per_clip + f0) * num_bones;
    const size_t base1 = (static_cast<size_t>(c) * frames_per_clip + f1) * num_bones;
    if (base0 + nb > skin_frames.size() || base1 + nb > skin_frames.size()) return;

    for (uint32_t b = 0; b < nb; ++b) {
        const glm::mat4& m0 = skin_frames[base0 + b];
        const glm::mat4& m1 = skin_frames[base1 + b];
        out_bones[b] = m0 * (1.0f - frac) + m1 * frac;
    }
}

bool CharacterModelBank::load_im3d_bytes(const uint8_t* data, size_t size, CharacterModel& out) {
    out = CharacterModel{};
    if (!data || size < 36) return false;
    if (std::memcmp(data, "IM3D", 4) != 0) return false;

    const uint32_t version = rd_u32_le(data + 4);
    const uint32_t num_verts = rd_u32_le(data + 8);
    const uint32_t num_indices = rd_u32_le(data + 12);
    const uint32_t num_bones = rd_u32_le(data + 16);
    const uint32_t num_clips = rd_u32_le(data + 20);
    const uint32_t frames_per_clip = rd_u32_le(data + 24);
    const uint32_t tex_w = rd_u32_le(data + 28);
    const uint32_t tex_h = rd_u32_le(data + 32);

    if (version != 1) return false;
    if (num_verts == 0 || num_verts > 65536) return false;
    if (num_indices == 0 || num_indices > 196608 || (num_indices % 3) != 0) return false;
    if (num_bones == 0 || num_bones > CharacterModel::kMaxBones) return false;
    if (num_clips == 0 || num_clips > CharacterModel::kMaxClips) return false;
    if (frames_per_clip == 0 || frames_per_clip > 64) return false;
    if (tex_w == 0 || tex_h == 0 || tex_w > 1024 || tex_h > 1024) return false;

    const uint64_t vert_bytes = static_cast<uint64_t>(num_verts) * 40ull;
    const uint64_t idx_bytes = static_cast<uint64_t>(num_indices) * 4ull;
    const uint64_t skin_mats = static_cast<uint64_t>(num_clips) * frames_per_clip * num_bones;
    const uint64_t skin_bytes = skin_mats * 64ull;
    const uint64_t tex_bytes = static_cast<uint64_t>(tex_w) * tex_h * 4ull;
    const uint64_t total_needed = 36ull + vert_bytes + idx_bytes + skin_bytes + tex_bytes;
    if (total_needed > static_cast<uint64_t>(size)) return false;

    size_t off = 36;
    out.vertices.resize(num_verts);
    for (uint32_t i = 0; i < num_verts; ++i) {
        const uint8_t* p = data + off + static_cast<size_t>(i) * 40u;
        Char3DVertex& v = out.vertices[i];
        v.pos[0] = rd_f32_le(p + 0);
        v.pos[1] = rd_f32_le(p + 4);
        v.pos[2] = rd_f32_le(p + 8);
        v.norm[0] = rd_f32_le(p + 12);
        v.norm[1] = rd_f32_le(p + 16);
        v.norm[2] = rd_f32_le(p + 20);
        v.uv[0] = rd_f32_le(p + 24);
        v.uv[1] = rd_f32_le(p + 28);
        for (int k = 0; k < 4; ++k) {
            v.joints[k] = static_cast<uint8_t>(std::min<uint32_t>(p[32 + k], num_bones - 1u));
            v.weights[k] = p[36 + k];
        }
    }
    off += static_cast<size_t>(vert_bytes);

    out.indices.resize(num_indices);
    for (uint32_t i = 0; i < num_indices; ++i) {
        uint32_t idx = rd_u32_le(data + off + static_cast<size_t>(i) * 4u);
        if (idx >= num_verts) return false;
        out.indices[i] = idx;
    }
    off += static_cast<size_t>(idx_bytes);

    out.skin_frames.resize(static_cast<size_t>(skin_mats));
    for (uint64_t m = 0; m < skin_mats; ++m) {
        const uint8_t* p = data + off + static_cast<size_t>(m) * 64u;
        glm::mat4 mat(1.0f);
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                mat[col][row] = rd_f32_le(p + static_cast<size_t>(col * 4 + row) * 4u);
            }
        }
        out.skin_frames[static_cast<size_t>(m)] = mat;
    }
    off += static_cast<size_t>(skin_bytes);

    out.texture.w = static_cast<int>(tex_w);
    out.texture.h = static_cast<int>(tex_h);
    out.texture.rgba.assign(data + off, data + off + static_cast<size_t>(tex_bytes));

    out.num_bones = num_bones;
    out.num_clips = num_clips;
    out.frames_per_clip = frames_per_clip;
    out.valid = true;
    return true;
}

int CharacterModelBank::load_from_directory(const std::filesystem::path& models_dir) {
    loaded_count_ = 0;
    for (auto& m : models_) m = CharacterModel{};
    if (models_dir.empty()) return 0;

    std::error_code ec;
    if (!std::filesystem::exists(models_dir, ec)) return 0;

    for (int cid = 0; cid < kNumChars; ++cid) {
        char fname[32];
        std::snprintf(fname, sizeof(fname), "char_%02d.im3d", cid);
        std::filesystem::path p = models_dir / fname;
        if (!std::filesystem::is_regular_file(p, ec)) continue;

        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if (!f) continue;
        std::streamsize sz = f.tellg();
        if (sz <= 36 || sz > 32 * 1024 * 1024) continue;
        f.seekg(0, std::ios::beg);
        std::vector<uint8_t> buf(static_cast<size_t>(sz));
        if (!f.read(reinterpret_cast<char*>(buf.data()), sz)) continue;

        if (load_im3d_bytes(buf.data(), buf.size(), models_[static_cast<size_t>(cid)])) {
            ++loaded_count_;
        }
    }
    if (loaded_count_ > 0) {
        IM_LOGI("CharacterModelBank: loaded %d/%d rigged 3D character models from %s",
                loaded_count_, kNumChars, models_dir.string().c_str());
    }
    return loaded_count_;
}

}  // namespace im
