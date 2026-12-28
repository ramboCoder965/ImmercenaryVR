#include "render/texture_atlas.h"

#include <algorithm>
#include <cstring>

namespace im {

TextureAtlas::TextureAtlas(int width, int height)
    : width_(width), height_(height), pixels_(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0) {}

AtlasRect TextureAtlas::add(const RgbaImage& img) {
    AtlasRect out{};
    if (img.w <= 0 || img.h <= 0 || img.rgba.size() < static_cast<size_t>(img.w * img.h * 4)) {
        return out;
    }

    // 1px border on all 4 sides to prevent filtering bleed
    int pw = img.w + 2;
    int ph = img.h + 2;
    if (pw > width_ || ph > height_) return out;

    if (cursor_x_ + pw > width_) {
        cursor_x_ = 0;
        cursor_y_ += shelf_h_;
        shelf_h_ = 0;
    }
    if (cursor_y_ + ph > height_) {
        return out;
    }

    int ox = cursor_x_ + 1;
    int oy = cursor_y_ + 1;
    cursor_x_ += pw;
    shelf_h_ = std::max(shelf_h_, ph);

    auto put_px = [&](int dx, int dy, int sx, int sy) {
        sx = std::clamp(sx, 0, img.w - 1);
        sy = std::clamp(sy, 0, img.h - 1);
        const uint8_t* src = img.rgba.data() + static_cast<size_t>(sy * img.w + sx) * 4u;
        uint8_t* dst = pixels_.data() + static_cast<size_t>(dy * width_ + dx) * 4u;
        std::memcpy(dst, src, 4);
    };

    // Copy interior
    for (int y = 0; y < img.h; ++y) {
        const uint8_t* src = img.rgba.data() + static_cast<size_t>(y * img.w) * 4u;
        uint8_t* dst = pixels_.data() + static_cast<size_t>((oy + y) * width_ + ox) * 4u;
        std::memcpy(dst, src, static_cast<size_t>(img.w) * 4u);
    }
    // Duplicate 1px border edges & corners
    for (int x = -1; x <= img.w; ++x) {
        put_px(ox + x, oy - 1, x, 0);
        put_px(ox + x, oy + img.h, x, img.h - 1);
    }
    for (int y = 0; y < img.h; ++y) {
        put_px(ox - 1, oy + y, 0, y);
        put_px(ox + img.w, oy + y, img.w - 1, y);
    }

    // Half-texel inset keeps nearest/linear sampling cleanly inside the packed tile
    float inv_w = 1.0f / static_cast<float>(width_);
    float inv_h = 1.0f / static_cast<float>(height_);
    out.u0 = (static_cast<float>(ox) + 0.05f) * inv_w;
    out.v0 = (static_cast<float>(oy) + 0.05f) * inv_h;
    out.u1 = (static_cast<float>(ox + img.w) - 0.05f) * inv_w;
    out.v1 = (static_cast<float>(oy + img.h) - 0.05f) * inv_h;
    out.w = img.w;
    out.h = img.h;
    out.valid = true;
    return out;
}

AtlasRect TextureAtlas::add_solid(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    RgbaImage img;
    img.w = 2;
    img.h = 2;
    img.rgba = {r, g, b, a, r, g, b, a, r, g, b, a, r, g, b, a};
    return add(img);
}

}  // namespace im
