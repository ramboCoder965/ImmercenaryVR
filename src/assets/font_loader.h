#pragma once

#include "assets/opera_vfs.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace im {

struct DecodedGlyph {
    int width = 0;
    int height = 0;
    int bytes_consumed = 0;
    std::vector<uint8_t> coverage;  // width * height, values 0..7
};

// Native C++20 decoder for Immercenary's custom 3-bit anti-aliased `.font` format (0x0001b76c).
class ImmerFont {
public:
    bool load_from_memory(const std::vector<uint8_t>& file_bytes);
    bool load(const OperaVfs& vfs, const std::string& path);

    bool is_loaded() const { return loaded_; }
    int height() const { return height_; }
    int max_width() const { return max_width_; }
    int leading() const { return leading_; }
    int descent() const { return descent_; }
    int fixed_advance() const { return fixed_advance_; }
    uint32_t first_char() const { return first_char_; }
    uint32_t last_char() const { return last_char_; }

    int char_width(uint32_t code) const;
    int measure_text(const char* text) const;
    const DecodedGlyph* glyph(uint32_t code) const;

    // Verify every glyph consumes exact bytes up to next glyph's offset (matching tools/font.py --verify).
    bool verify_all_glyphs(int* out_glyph_count = nullptr) const;

    // Alpha-blend text into an RGBA8 canvas using the 3-bit anti-aliased coverage ramp.
    void draw_text(uint8_t* rgba, int buf_w, int buf_h, int x, int y,
                   const char* text, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) const;

private:
    static DecodedGlyph decode_glyph(const uint8_t* data, size_t data_len, size_t offset, int w, int h);

    bool loaded_ = false;
    int height_ = 0;
    int max_width_ = 0;
    int leading_ = 0;
    int descent_ = 0;
    int fixed_advance_ = 0;
    uint32_t first_char_ = 0;
    uint32_t last_char_ = 0;
    uint32_t data_len_ = 0;

    std::vector<uint32_t> table_;
    std::vector<DecodedGlyph> glyphs_;
};

// Loads all 10 retail Immercenary `.font` files from disc.
struct FontBank {
    ImmerFont led12;      // Perfect/HUD/LED12.font
    ImmerFont message;    // Perfect/HUD/Message.font
    ImmerFont mon6;       // Perfect/HUD/Mon6.font
    ImmerFont mon8;       // Perfect/HUD/Mon8.font
    ImmerFont micr;       // Perfect/HUD/MICR.font
    ImmerFont menu;       // Perfect/menu.font
    ImmerFont menu2;      // Perfect/Menu2.font
    ImmerFont narration;  // Perfect/Display/Narration.font
    ImmerFont stats12;    // Perfect/Film/Stats12.font
    ImmerFont stats14;    // Perfect/Film/Stats14.font

    bool load_all(const OperaVfs& vfs);
    int loaded_count() const;
};

}  // namespace im
