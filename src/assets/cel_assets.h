#pragma once

#include "assets/opera_vfs.h"

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace im {

struct RgbaImage {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> rgba;  // w * h * 4, premultiplied/straight RGBA8
};

// Decode all frames of a standard chunked 3DO CEL/ANIM/IMAG file using 3dokit's tdk_cel.
bool decode_cel_file(const std::vector<uint8_t>& data,
                     std::vector<RgbaImage>& out_frames,
                     const uint8_t* override_plut = nullptr,
                     uint32_t override_plut_entries = 0);

// Extract PLUT chunks from a .plut or palette file (e.g., AllLakePals or Goner.2.plut).
bool parse_plut_chunks(const std::vector<uint8_t>& data,
                       std::vector<std::vector<uint8_t>>& out_pluts);

// Packed wall/object CEL bank (PerfectWorld.CELS: 3,603 offset-indexed bare CCBs in 3 mip blocks)
// OR a chunked CCB encounter wall cel bank (e.g. TeslaWallCels.Cels, MedusaWallCels.Cels).
class WorldCelBank {
public:
    bool load(const OperaVfs& vfs, const std::string& path = "Perfect/PerfectWorld.CELS");

    // Load a chunked CCB/OFST boss arena wall CEL file (e.g. MedusaWallCels.Cels, TeslaWallCels.Cels).
    // mip_stride = 3 for banks storing 3 mip levels consecutively per texture id (e.g. TeslaWallCels).
    bool load_chunked_cels(const OperaVfs& vfs, const std::string& path, int mip_stride = 1);

    // Decode texture id, preferring 4x high-detail mip for offset banks or indexed frame for chunked banks.
    bool decode_wall_tex(int id, RgbaImage& out) const;

    // Decode exact raw slot index (0..slot_count-1).
    bool decode_slot(int slot, RgbaImage& out) const;

    int slot_count() const {
        return chunked_mode_ ? static_cast<int>(chunked_frames_.size())
                             : static_cast<int>(offsets_.size());
    }
    bool is_chunked() const { return chunked_mode_; }

private:
    std::vector<uint8_t> data_;
    std::vector<uint32_t> offsets_;
    bool chunked_mode_ = false;
    int chunked_mip_stride_ = 1;
    std::vector<RgbaImage> chunked_frames_;
};

// Floor tile art (15 near 32x32 + 15 far 16x16), 4 animated lake palettes, 256x256 tile map,
// plus 360-degree VR sky cloud panoramas (LongCloud.cel & Loki StadiumCloud.cel).
struct FloorAssets {
    std::array<RgbaImage, 15> near_tiles;
    std::array<RgbaImage, 4> lake_frames;  // tile 9 with each of the 4 AllLakePals palettes
    std::array<uint8_t, 256 * 256> tile_map{};
    RgbaImage long_cloud;                  // Perfect/Clouds/LongCloud.cel
    RgbaImage stadium_cloud;               // Perfect/Loki/StadiumCloud.cel

    static constexpr int kTileSize = 16;
    static constexpr int kColBias = 122;
    static constexpr int kRowBias = 162;

    bool load(const OperaVfs& vfs);

    uint8_t tile_at_world(float wx, float wy) const;
};

// Prop / StaticObject / Character sprite animations.
struct SpriteAnim {
    std::vector<RgbaImage> frames;
};

struct OverworldSprites {
    // 28 near/far pairs from Objects/AllStaticObjects (trees, signs, barrels, spires...)
    std::vector<RgbaImage> static_near;
    // 27 prop/weapon anims indexed by ObjectAnimById (0..26)
    std::array<SpriteAnim, 27> prop_anims;
    // Character animations for all 19 characters (run, stand, hit, strike, special)
    std::array<SpriteAnim, 19> char_run;
    std::array<SpriteAnim, 19> char_stand;
    std::array<SpriteAnim, 19> char_hit;
    std::array<SpriteAnim, 19> char_strike;
    std::array<SpriteAnim, 19> char_special;

    bool load(const OperaVfs& vfs);
};

}  // namespace im
