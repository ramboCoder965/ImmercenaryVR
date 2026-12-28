#include "assets/font_loader.h"
#include "core/log.h"

#include <algorithm>
#include <cstring>
#include <set>

namespace im {

namespace {

inline uint32_t rd_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

constexpr uint8_t kAlphaRamp[8] = {0, 36, 73, 109, 146, 182, 219, 255};

}  // namespace

DecodedGlyph ImmerFont::decode_glyph(const uint8_t* data, size_t data_len, size_t offset, int w, int h) {
    DecodedGlyph out{};
    out.width = w;
    out.height = h;
    if (w <= 0 || h <= 0) return out;
    out.coverage.assign(static_cast<size_t>(w * h), 0);

    int x = 0;
    int y = 0;
    size_t pos = offset;

    auto put = [&](uint8_t v) {
        if (y >= 0 && y < h && x >= 0 && x < w) {
            out.coverage[static_cast<size_t>(y * w + x)] = v;
        }
        ++x;
    };

    auto endrow = [&]() -> bool {
        ++y;
        x = 0;
        return y >= h;
    };

    auto tail = [&](uint32_t tok) -> bool {
        if (tok & 0x800u) {
            y += static_cast<int>(tok & 0xffu);
            x = 0;
            return y >= h;
        }
        if (tok & 0x80u) {
            int n = static_cast<int>((tok >> 2) & 0x1fu);
            int back = static_cast<int>((tok & 3u) + 1u);
            for (int i = 0; i < n; ++i) {
                int src = y - back;
                uint8_t v = (src >= 0 && src < h && x >= 0 && x < w)
                                ? out.coverage[static_cast<size_t>(src * w + x)]
                                : 0;
                put(v);
            }
            return (x >= w) ? endrow() : false;
        }
        if ((tok & 0x7fu) == 0u) {
            return endrow();
        }
        int n = static_cast<int>((tok >> 3) & 0xfu);
        uint8_t v = static_cast<uint8_t>(tok & 7u);
        for (int i = 0; i < n; ++i) {
            put(v);
        }
        return (x >= w) ? endrow() : false;
    };

    while (pos + 4 <= data_len) {
        uint32_t word = rd_be32(data + pos);
        pos += 4;
        bool done = false;
        const uint32_t halves[2] = {word >> 16, word & 0xffffu};
        for (uint32_t tok : halves) {
            if (tok & 0x8000u) {
                put(static_cast<uint8_t>((tok >> 12) & 7u));
                put(static_cast<uint8_t>((tok >> 9) & 7u));
                put(static_cast<uint8_t>((tok >> 6) & 7u));
                put(static_cast<uint8_t>((tok >> 3) & 7u));
                put(static_cast<uint8_t>(tok & 7u));
                if (x >= w && endrow()) done = true;
            } else if (tok & 0x4000u) {
                put(static_cast<uint8_t>((tok >> 11) & 7u));
                put(static_cast<uint8_t>((tok >> 8) & 7u));
                done = tail(tok & 0xffu);
            } else if (tok & 0x2000u) {
                put(static_cast<uint8_t>((tok >> 8) & 7u));
                done = tail(tok & 0xffu);
            } else if (tok & 0x1000u) {
                done = tail(tok & 0xfffu);
            } else {
                put(static_cast<uint8_t>((tok >> 9) & 7u));
                put(static_cast<uint8_t>((tok >> 6) & 7u));
                put(static_cast<uint8_t>((tok >> 3) & 7u));
                put(static_cast<uint8_t>(tok & 7u));
                if (x >= w && endrow()) done = true;
            }
            if (done) break;
        }
        if (done) break;
    }

    out.bytes_consumed = static_cast<int>(pos - offset);
    return out;
}

bool ImmerFont::load_from_memory(const std::vector<uint8_t>& d) {
    loaded_ = false;
    table_.clear();
    glyphs_.clear();
    if (d.size() < 0x54 || std::memcmp(d.data(), "FONT", 4) != 0) return false;

    height_ = static_cast<int>(rd_be32(d.data() + 0x10));
    max_width_ = static_cast<int>(rd_be32(d.data() + 0x14));
    uint32_t bpp = rd_be32(d.data() + 0x18);
    first_char_ = rd_be32(d.data() + 0x1c);
    last_char_ = rd_be32(d.data() + 0x20);
    leading_ = static_cast<int>(rd_be32(d.data() + 0x28));
    descent_ = static_cast<int>(rd_be32(d.data() + 0x2c));
    uint32_t tbl_off = rd_be32(d.data() + 0x34);
    uint32_t tbl_len = rd_be32(d.data() + 0x38);
    uint32_t dat_off = rd_be32(d.data() + 0x3c);
    data_len_ = rd_be32(d.data() + 0x40);
    fixed_advance_ = static_cast<int>(rd_be32(d.data() + 0x44));

    if (bpp != 3 || height_ <= 0 || height_ > 256 || last_char_ < first_char_) return false;
    uint64_t count64 = static_cast<uint64_t>(last_char_) - static_cast<uint64_t>(first_char_) + 1ull;
    if (count64 == 0 || count64 > 65536ull) return false;
    uint32_t count = static_cast<uint32_t>(count64);
    if (static_cast<uint64_t>(tbl_len) != count64 * 4ull ||
        static_cast<uint64_t>(tbl_off) + static_cast<uint64_t>(tbl_len) > d.size() ||
        static_cast<uint64_t>(dat_off) + static_cast<uint64_t>(data_len_) > d.size()) {
        return false;
    }

    table_.resize(count);
    glyphs_.resize(count);
    const uint8_t* gdata = d.data() + dat_off;

    for (uint32_t i = 0; i < count; ++i) {
        uint32_t entry = rd_be32(d.data() + tbl_off + i * 4);
        table_[i] = entry;
        int w = static_cast<int>(entry & 0xffu);
        size_t off = static_cast<size_t>(entry >> 10);
        if (w > 0 && off < data_len_) {
            glyphs_[i] = decode_glyph(gdata, data_len_, off, w, height_);
        }
    }
    loaded_ = true;
    return true;
}

bool ImmerFont::load(const OperaVfs& vfs, const std::string& path) {
    std::vector<uint8_t> bytes;
    if (!vfs.read_file(path, bytes)) {
        IM_LOGW("ImmerFont: failed to read %s", path.c_str());
        return false;
    }
    if (!load_from_memory(bytes)) {
        IM_LOGW("ImmerFont: failed to parse %s", path.c_str());
        return false;
    }
    return true;
}

int ImmerFont::char_width(uint32_t code) const {
    if (!loaded_ || code < first_char_ || code > last_char_) return 0;
    return static_cast<int>(table_[code - first_char_] & 0xffu);
}

const DecodedGlyph* ImmerFont::glyph(uint32_t code) const {
    if (!loaded_ || code < first_char_ || code > last_char_) return nullptr;
    const auto& g = glyphs_[code - first_char_];
    return (g.width > 0 && !g.coverage.empty()) ? &g : nullptr;
}

int ImmerFont::measure_text(const char* text) const {
    if (!loaded_ || !text) return 0;
    int total = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
        uint32_t ch = *p;
        int w = char_width(ch);
        if (w == 0 && ch >= 'a' && ch <= 'z') w = char_width(ch - 32);
        if (fixed_advance_ > 0) total += fixed_advance_;
        else total += (w > 0 ? w + 1 : (max_width_ > 0 ? max_width_ / 2 : 4));
    }
    return total;
}

bool ImmerFont::verify_all_glyphs(int* out_glyph_count) const {
    if (!loaded_) return false;
    std::set<size_t> offsets;
    int count = 0;
    for (size_t i = 0; i < table_.size(); ++i) {
        if ((table_[i] & 0xffu) > 0) {
            offsets.insert(static_cast<size_t>(table_[i] >> 10));
            ++count;
        }
    }
    if (out_glyph_count) *out_glyph_count = count;

    for (size_t i = 0; i < table_.size(); ++i) {
        if ((table_[i] & 0xffu) == 0) continue;
        size_t off = static_cast<size_t>(table_[i] >> 10);
        auto it = offsets.upper_bound(off);
        size_t nxt = (it != offsets.end()) ? *it : static_cast<size_t>(data_len_);
        if (off + static_cast<size_t>(glyphs_[i].bytes_consumed) != nxt) {
            return false;
        }
    }
    return true;
}

void ImmerFont::draw_text(uint8_t* rgba, int buf_w, int buf_h, int x, int y,
                          const char* text, uint8_t r, uint8_t g, uint8_t b, uint8_t a) const {
    if (!loaded_ || !rgba || !text) return;
    int cx = x;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
        uint32_t ch = *p;
        const DecodedGlyph* gl = glyph(ch);
        if (!gl && ch >= 'a' && ch <= 'z') gl = glyph(ch - 32);
        if (gl) {
            for (int gy = 0; gy < gl->height; ++gy) {
                int dy = y + gy;
                if (dy < 0 || dy >= buf_h) continue;
                for (int gx = 0; gx < gl->width; ++gx) {
                    int dx = cx + gx;
                    if (dx < 0 || dx >= buf_w) continue;
                    uint8_t cov = gl->coverage[static_cast<size_t>(gy * gl->width + gx)];
                    if (cov == 0) continue;
                    uint32_t sa = (static_cast<uint32_t>(kAlphaRamp[cov & 7]) * a) / 255u;
                    if (sa == 0) continue;
                    uint8_t* dst = rgba + static_cast<size_t>((dy * buf_w + dx) * 4);
                    uint32_t inv = 255u - sa;
                    dst[0] = static_cast<uint8_t>((r * sa + dst[0] * inv) / 255u);
                    dst[1] = static_cast<uint8_t>((g * sa + dst[1] * inv) / 255u);
                    dst[2] = static_cast<uint8_t>((b * sa + dst[2] * inv) / 255u);
                    dst[3] = static_cast<uint8_t>(std::min<uint32_t>(255u, sa + (dst[3] * inv) / 255u));
                }
            }
            cx += (fixed_advance_ > 0) ? fixed_advance_ : (gl->width + 1);
        } else {
            cx += (fixed_advance_ > 0) ? fixed_advance_ : std::max(3, max_width_ / 2);
        }
    }
}

bool FontBank::load_all(const OperaVfs& vfs) {
    bool ok = true;
    ok &= led12.load(vfs, "Perfect/HUD/LED12.font");
    ok &= message.load(vfs, "Perfect/HUD/Message.font");
    ok &= mon6.load(vfs, "Perfect/HUD/Mon6.font");
    ok &= mon8.load(vfs, "Perfect/HUD/Mon8.font");
    ok &= micr.load(vfs, "Perfect/HUD/MICR.font");
    ok &= menu.load(vfs, "Perfect/menu.font");
    ok &= menu2.load(vfs, "Perfect/Menu2.font");
    ok &= narration.load(vfs, "Perfect/Display/Narration.font");
    ok &= stats12.load(vfs, "Perfect/Film/Stats12.font");
    ok &= stats14.load(vfs, "Perfect/Film/Stats14.font");
    IM_LOGI("FontBank: loaded %d/10 native 3DO anti-aliased .font files", loaded_count());
    return ok;
}

int FontBank::loaded_count() const {
    int n = 0;
    if (led12.is_loaded()) ++n;
    if (message.is_loaded()) ++n;
    if (mon6.is_loaded()) ++n;
    if (mon8.is_loaded()) ++n;
    if (micr.is_loaded()) ++n;
    if (menu.is_loaded()) ++n;
    if (menu2.is_loaded()) ++n;
    if (narration.is_loaded()) ++n;
    if (stats12.is_loaded()) ++n;
    if (stats14.is_loaded()) ++n;
    return n;
}

}  // namespace im
