#pragma once

#include "assets/cel_assets.h"

#include <cstdint>
#include <vector>

namespace im {

struct AtlasRect {
    float u0 = 0.0f, v0 = 0.0f;
    float u1 = 0.0f, v1 = 0.0f;
    int w = 0, h = 0;
    bool valid = false;
};

// Simple, fast shelf-packing RGBA8 texture atlas with 1px duplicated border padding
// to prevent texture bleeding at UV edges.
class TextureAtlas {
public:
    explicit TextureAtlas(int width = 2048, int height = 2048);

    // Pack an RGBA image; returns AtlasRect (valid=false if atlas is full).
    AtlasRect add(const RgbaImage& img);

    // Pack a solid 2x2 fallback color tile.
    AtlasRect add_solid(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255);

    int width() const { return width_; }
    int height() const { return height_; }
    const std::vector<uint8_t>& pixels() const { return pixels_; }

private:
    int width_ = 0;
    int height_ = 0;
    int cursor_x_ = 0;
    int cursor_y_ = 0;
    int shelf_h_ = 0;
    std::vector<uint8_t> pixels_;
};

}  // namespace im
