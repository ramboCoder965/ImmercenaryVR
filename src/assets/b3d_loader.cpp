#include "assets/b3d_loader.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace im {

namespace {

inline uint16_t rd_u16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}
inline int16_t rd_i16(const uint8_t* p) { return static_cast<int16_t>(rd_u16(p)); }
inline uint32_t rd_u32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}
inline int32_t rd_i32(const uint8_t* p) { return static_cast<int32_t>(rd_u32(p)); }

struct TemplateA {
    uint8_t nx = 0, ny = 0;
    uint16_t height = 0;
    std::vector<int16_t> xs;
    std::vector<int16_t> ys;
    uint32_t nfaces() const { return 2u * (nx + ny); }
};

struct TemplateB {
    uint8_t nv = 0, ne = 0, nf = 0;
    std::vector<std::array<int16_t, 2>> verts2d;
    std::vector<std::array<int16_t, 2>> verts3d;  // (footprint_idx, z)
    std::vector<std::array<uint8_t, 4>> faces;
    std::vector<int8_t> angles;
    uint32_t nfaces() const { return nf; }
};

// Static object sizes from LoadStaticObjects (0x015c04).
bool static_object_size(uint8_t oid, float& w, float& h, float& z) {
    switch (oid) {
        case 0: w = 26.0f; h = 26.0f; z = -2.0f; return true;
        case 1: w = 10.0f; h = 10.0f; z = 0.0f;  return true;
        case 2: w = 4.0f;  h = 5.0f;  z = 21.0f; return true;
        case 3: w = 25.0f; h = 50.0f; z = -4.0f; return true;
        default:
            if (oid >= 4 && oid < 20) {
                w = 6.0f; h = 6.0f; z = 0.0f;
                return true;
            }
            return false;
    }
}

void tree_roll(int16_t x, float& w, float& h, int16_t& oid) {
    Rand3DO rng(static_cast<uint32_t>(static_cast<int32_t>(x) << 18));
    h = h * 1.5f;
    uint32_t t = rng.below(50);
    int tier = (t > 0) + (t > 10) + (t > 25) + (t > 40);
    int h_shift = static_cast<int>(h * 65536.0f) >> 21;
    w = w * static_cast<float>(tier + h_shift + 3);
    uint32_t s = rng.below(8);
    if (s == 0) oid = 0;
    else if (s >= 4) oid = static_cast<int16_t>(s + 7);
    else oid = static_cast<int16_t>(s + 4);
}

}  // namespace

bool WorldB3D::load(const OperaVfs& vfs, const std::string& path) {
    std::vector<uint8_t> d;
    if (!vfs.read_file(path, d) || d.size() < 44) {
        IM_LOGE("WorldB3D: cannot read %s", path.c_str());
        return false;
    }

    min_x = rd_i32(d.data() + 0);
    max_y = rd_i32(d.data() + 4);
    max_x = rd_i32(d.data() + 8);
    min_y = rd_i32(d.data() + 12);
    cell_w = rd_i32(d.data() + 16);
    cell_h = rd_i32(d.data() + 20);
    uint32_t count_a = rd_u32(d.data() + 24);
    uint32_t count_b = rd_u32(d.data() + 28);
    uint32_t size_a = rd_u32(d.data() + 32);
    uint32_t size_b = rd_u32(d.data() + 36);
    uint32_t size_c = rd_u32(d.data() + 40);

    if (count_a > 65536u || count_b > 65536u) {
        IM_LOGE("WorldB3D: %s implausible template counts (%u, %u)", path.c_str(), count_a, count_b);
        return false;
    }
    uint64_t hdr_bytes = (11ull + count_a + count_b + 257ull) * 4ull;
    uint64_t total_payload = static_cast<uint64_t>(size_a) + static_cast<uint64_t>(size_b) + static_cast<uint64_t>(size_c);
    if (hdr_bytes + total_payload != d.size()) {
        IM_LOGE("WorldB3D: %s header/size mismatch (hdr=%llu payload=%u file=%zu)",
                path.c_str(), static_cast<unsigned long long>(hdr_bytes),
                size_a + size_b + size_c, d.size());
        return false;
    }

    std::vector<uint32_t> table_a(count_a);
    std::vector<uint32_t> table_b(count_b);
    std::vector<int32_t> grid(257);

    size_t pos = 44;
    for (uint32_t i = 0; i < count_a; ++i, pos += 4) table_a[i] = rd_u32(d.data() + pos);
    for (uint32_t i = 0; i < count_b; ++i, pos += 4) table_b[i] = rd_u32(d.data() + pos);
    for (int i = 0; i < 257; ++i, pos += 4) grid[i] = rd_i32(d.data() + pos);

    const uint8_t* sec_a = d.data() + hdr_bytes;
    const uint8_t* sec_b = sec_a + size_a;
    const uint8_t* sec_c = sec_b + size_b;

    // Parse Section A templates
    std::vector<TemplateA> templates_a(count_a);
    for (uint32_t i = 0; i < count_a; ++i) {
        uint32_t off = table_a[i];
        if (off + 6u > size_a) continue;
        const uint8_t* p = sec_a + off;
        TemplateA& t = templates_a[i];
        uint8_t nx = p[1];
        uint8_t ny = p[2];
        size_t need = 6u + (static_cast<size_t>(nx) + 1u) * 2u + (static_cast<size_t>(ny) + 1u) * 2u;
        if (off + need > size_a) continue;
        t.nx = nx;
        t.ny = ny;
        t.height = rd_u16(p + 4);
        t.xs.resize(t.nx + 1);
        t.ys.resize(t.ny + 1);
        size_t o = 6;
        for (int k = 0; k <= t.nx; ++k, o += 2) t.xs[k] = rd_i16(p + o);
        for (int k = 0; k <= t.ny; ++k, o += 2) t.ys[k] = rd_i16(p + o);
    }

    // Parse Section B templates
    std::vector<TemplateB> templates_b(count_b);
    for (uint32_t i = 0; i < count_b; ++i) {
        uint32_t off = table_b[i];
        if (off + 5u > size_b) continue;
        const uint8_t* p = sec_b + off;
        TemplateB& t = templates_b[i];
        uint8_t nv = p[1];
        uint8_t ne = p[2];
        uint8_t nf = p[3];
        size_t need = 5u + static_cast<size_t>(nv) * 4u + static_cast<size_t>(ne) * 4u + static_cast<size_t>(nf) * 5u;
        if (off + need > size_b) continue;
        t.nv = nv;
        t.ne = ne;
        t.nf = nf;
        size_t o = 5;
        t.verts2d.resize(t.nv);
        for (int k = 0; k < t.nv; ++k, o += 4) t.verts2d[k] = {rd_i16(p + o), rd_i16(p + o + 2)};
        t.verts3d.resize(t.ne);
        for (int k = 0; k < t.ne; ++k, o += 4) t.verts3d[k] = {rd_i16(p + o), rd_i16(p + o + 2)};
        t.faces.resize(t.nf);
        for (int k = 0; k < t.nf; ++k, o += 4) t.faces[k] = {p[o], p[o + 1], p[o + 2], p[o + 3]};
        t.angles.resize(t.nf);
        for (int k = 0; k < t.nf; ++k, ++o) t.angles[k] = static_cast<int8_t>(p[o]);
    }

    quads.clear();
    props.clear();
    items.clear();
    record_count = 0;
    failed_ranges = 0;

    auto record_length = [&](uint32_t off) -> int32_t {
        if (off + 8 > size_c) return -1;
        uint8_t sub = sec_c[off + 1];
        if (sub == 0) {
            if (off + 17 > size_c) return -1;
            uint8_t flags = sec_c[off + 12];
            uint32_t idx = rd_u32(sec_c + off + 13);
            if (flags & 1) {
                if (idx >= templates_b.size()) return -1;
                return static_cast<int32_t>(17 + 3 * templates_b[idx].nfaces());
            } else {
                if (idx >= templates_a.size()) return -1;
                return static_cast<int32_t>(17 + 3 * templates_a[idx].nfaces());
            }
        }
        if (sub == 2) {
            if (off + 16 > size_c) return -1;
            uint32_t nv = sec_c[off + 8];
            uint32_t ne = sec_c[off + 9];
            uint32_t nf = sec_c[off + 10];
            return static_cast<int32_t>(16 + 4 * nv + 4 * ne + 8 * nf);
        }
        switch (sub) {
            case 1:
            case 5: return 18;
            case 3: return 19;
            case 6: return 43;
            case 15: return 13;
            case 4: return 8;
            default: return rd_i16(sec_c + off + 2);
        }
    };

    // Walk all 256 grid cells (or whole sec_c if grid empty).
    struct Range { uint16_t cell; uint32_t a, b; };
    std::vector<Range> ranges;
    for (int i = 0; i < 256; ++i) {
        if (grid[i] >= 0 && grid[i + 1] > grid[i] && static_cast<uint32_t>(grid[i + 1]) <= size_c) {
            ranges.push_back({static_cast<uint16_t>(i),
                              static_cast<uint32_t>(grid[i]),
                              static_cast<uint32_t>(grid[i + 1])});
        }
    }
    if (ranges.empty() && size_c > 0) {
        ranges.push_back({0, 0, size_c});
    }

    for (const Range& rng : ranges) {
        uint32_t off = rng.a;
        while (off < rng.b) {
            int32_t len = record_length(off);
            if (len < 8 || off + static_cast<uint32_t>(len) > rng.b) {
                ++failed_ranges;
                break;
            }
            ++record_count;
            uint8_t type = sec_c[off];
            uint8_t sub = sec_c[off + 1];

            if (sub == 0) {
                int16_t rx = rd_i16(sec_c + off + 8);
                int16_t ry = rd_i16(sec_c + off + 10);
                uint8_t flags = sec_c[off + 12];
                uint32_t idx = rd_u32(sec_c + off + 13);
                uint32_t nf = static_cast<uint32_t>(len - 17) / 3;
                const uint8_t* tex_ptr = sec_c + off + 17;
                const uint8_t* flg_ptr = tex_ptr + 2 * nf;

                if (flags & 1) {
                    const TemplateB& tb = templates_b[idx];
                    float sx = (flags & 2) ? -1.0f : 1.0f;
                    float sy = (flags & 4) ? -1.0f : 1.0f;
                    for (uint32_t fi = 0; fi < tb.faces.size() && fi < nf; ++fi) {
                        WorldQuad q{};
                        bool valid = true;
                        for (int c = 0; c < 4; ++c) {
                            uint8_t vi = tb.faces[fi][c];
                            if (vi >= tb.verts3d.size()) { valid = false; break; }
                            int16_t fp = tb.verts3d[vi][0];
                            int16_t z = tb.verts3d[vi][1];
                            if (fp < 0 || static_cast<size_t>(fp) >= tb.verts2d.size()) { valid = false; break; }
                            q.v[c] = {sx * tb.verts2d[fp][0] + rx,
                                      sy * tb.verts2d[fp][1] + ry,
                                      static_cast<float>(z)};
                        }
                        if (!valid) continue;
                        int a = tb.angles[fi];
                        if (flags & 2) a = 0x80 - a;
                        if (flags & 4) a = -(a - 1);
                        q.angle = static_cast<int8_t>(a);
                        q.tex_id = rd_i16(tex_ptr + 2 * fi);
                        q.face_flags = flg_ptr[fi];
                        q.territory_type = type;
                        q.cell_index = rng.cell;
                        quads.push_back(q);
                    }
                } else {
                    const TemplateA& ta = templates_a[idx];
                    std::vector<float> xs, ys;
                    if (flags & 2) {
                        for (int16_t v : ta.xs) xs.push_back(static_cast<float>(v + rx));
                        for (int16_t v : ta.ys) ys.push_back(static_cast<float>(v + ry));
                    } else {
                        for (int16_t v : ta.ys) xs.push_back(static_cast<float>(v + rx));
                        for (int16_t v : ta.xs) ys.push_back(static_cast<float>(v + ry));
                    }
                    int nx = static_cast<int>(xs.size()) - 1;
                    int ny = static_cast<int>(ys.size()) - 1;
                    std::vector<std::array<float, 2>> ring;
                    ring.reserve(static_cast<size_t>(2 * (nx + ny)));
                    for (int i = 0; i <= nx; ++i) ring.push_back({xs[i], ys[ny]});
                    for (int i = ny - 1; i >= 0; --i) ring.push_back({xs[nx], ys[i]});
                    for (int i = nx - 1; i >= 0; --i) ring.push_back({xs[i], ys[0]});
                    for (int i = 1; i < ny; ++i) ring.push_back({xs[0], ys[i]});

                    std::vector<int8_t> angles;
                    for (int i = 0; i < nx; ++i) angles.push_back(64);
                    for (int i = 0; i < ny; ++i) angles.push_back(0);
                    for (int i = 0; i < nx; ++i) angles.push_back(-63);
                    for (int i = 0; i < ny; ++i) angles.push_back(-127);

                    float h = static_cast<float>(ta.height);
                    size_t n = ring.size();
                    for (size_t i = 0; i < n && i < nf; ++i) {
                        size_t j = (i + 1) % n;
                        WorldQuad q{};
                        q.v[0] = {ring[j][0], ring[j][1], h};
                        q.v[1] = {ring[i][0], ring[i][1], h};
                        q.v[2] = {ring[i][0], ring[i][1], 0.0f};
                        q.v[3] = {ring[j][0], ring[j][1], 0.0f};
                        q.angle = i < angles.size() ? angles[i] : 0;
                        q.tex_id = rd_i16(tex_ptr + 2 * i);
                        q.face_flags = flg_ptr[i];
                        q.territory_type = type;
                        q.cell_index = rng.cell;
                        quads.push_back(q);
                    }
                }
            } else if (sub == 2) {
                uint8_t nv = sec_c[off + 8];
                uint8_t ne = sec_c[off + 9];
                uint8_t nf = sec_c[off + 10];
                size_t o = off + 16;
                std::vector<std::array<int16_t, 2>> v2(nv);
                for (int k = 0; k < nv; ++k, o += 4) v2[k] = {rd_i16(sec_c + o), rd_i16(sec_c + o + 2)};
                std::vector<std::array<int16_t, 2>> v3(ne);
                for (int k = 0; k < ne; ++k, o += 4) v3[k] = {rd_i16(sec_c + o), rd_i16(sec_c + o + 2)};
                std::vector<std::array<uint8_t, 4>> faces(nf);
                for (int k = 0; k < nf; ++k, o += 4) faces[k] = {sec_c[o], sec_c[o + 1], sec_c[o + 2], sec_c[o + 3]};
                const uint8_t* ang_ptr = sec_c + o; o += nf;
                const uint8_t* tex_ptr = sec_c + o; o += 2 * nf;
                const uint8_t* flg_ptr = sec_c + o;
                for (int fi = 0; fi < nf; ++fi) {
                    WorldQuad q{};
                    bool valid = true;
                    for (int c = 0; c < 4; ++c) {
                        uint8_t vi = faces[fi][c];
                        if (vi >= ne) { valid = false; break; }
                        int16_t fp = v3[vi][0];
                        int16_t z = v3[vi][1];
                        if (fp < 0 || fp >= nv) { valid = false; break; }
                        q.v[c] = {static_cast<float>(v2[fp][0]),
                                  static_cast<float>(v2[fp][1]),
                                  static_cast<float>(z)};
                    }
                    if (!valid) continue;
                    q.angle = static_cast<int8_t>(ang_ptr[fi]);
                    q.tex_id = rd_i16(tex_ptr + 2 * fi);
                    q.face_flags = flg_ptr[fi];
                    q.territory_type = type;
                    q.cell_index = rng.cell;
                    quads.push_back(q);
                }
            } else if (sub == 1 || sub == 5) {
                ItemSpawn it{};
                it.sub = sub;
                int16_t rx = rd_i16(sec_c + off + 8);
                int16_t ry = rd_i16(sec_c + off + 10);
                it.x = static_cast<float>(rx);
                it.y = static_cast<float>(ry);
                it.w = static_cast<float>(sec_c[off + 12]);
                it.h = static_cast<float>(sec_c[off + 13]);
                it.z = static_cast<float>(static_cast<int8_t>(sec_c[off + 14]));
                it.oid = rd_i16(sec_c + off + 15);
                it.flag = sec_c[off + 17];
                it.from_bank = (it.flag & 2) != 0;
                if (!it.from_bank && it.oid == 0) {
                    it.rolled_tree = true;
                    tree_roll(rx, it.w, it.h, it.oid);
                }
                items.push_back(it);
            } else if (sub == 3 || sub == 6) {
                PlacedProp pr{};
                pr.sub = sub;
                pr.x = static_cast<float>(rd_i16(sec_c + off + 8));
                pr.y = static_cast<float>(rd_i16(sec_c + off + 10));
                size_t o = off + (sub == 6 ? 16 : 12);
                float rw = static_cast<float>(sec_c[o]);
                float rh = static_cast<float>(sec_c[o + 1]);
                float rz = static_cast<float>(static_cast<int8_t>(sec_c[o + 2]));
                pr.face = static_cast<int8_t>(sec_c[o + 3]);
                pr.k = sec_c[o + 4];
                pr.oid = sec_c[o + 5];
                pr.flag = sec_c[o + 6];
                pr.bright = (pr.flag & 8) != 0;
                if (sub == 6 && static_object_size(pr.oid, pr.w, pr.h, pr.z)) {
                    // Use LoadStaticObjects table dimensions
                } else {
                    pr.w = rw;
                    pr.h = rh;
                    pr.z = rz;
                }
                props.push_back(pr);
            }

            off += static_cast<uint32_t>(len);
        }
    }

    IM_LOGI("WorldB3D(%s): %d records, %zu quads, %zu props, %zu items, %d failures",
            path.c_str(), record_count, quads.size(), props.size(), items.size(), failed_ranges);
    return failed_ranges == 0;
}

bool WorldB3D::load_encounter_b3d2(const OperaVfs& vfs, const std::string& path, bool is_medusa) {
    std::vector<uint8_t> d;
    if (!vfs.read_file(path, d) || d.size() < 12) {
        IM_LOGE("WorldB3D(b3d2): cannot read %s", path.c_str());
        return false;
    }

    size_t pos = 0;
    auto rd_next_u32 = [&](uint32_t& out) -> bool {
        if (pos + 4 > d.size()) return false;
        out = rd_u32(d.data() + pos);
        pos += 4;
        return true;
    };
    auto rd_next_i32 = [&](int32_t& out) -> bool {
        if (pos + 4 > d.size()) return false;
        out = rd_i32(d.data() + pos);
        pos += 4;
        return true;
    };

    // Exact 0x031a74 lattice seeding: 256 vertices running -128..112 in steps of 16.
    std::vector<std::array<float, 2>> verts;
    verts.reserve(512);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            verts.push_back({static_cast<float>(x * 16 - 128), static_cast<float>(y * 16 - 128)});
        }
    }

    uint32_t n_verts = 0;
    if (!rd_next_u32(n_verts) || n_verts > 4096) return false;
    for (uint32_t i = 0; i < n_verts; ++i) {
        int32_t vx = 0, vy = 0;
        if (!rd_next_i32(vx) || !rd_next_i32(vy)) return false;
        verts.push_back({static_cast<float>(vx), static_cast<float>(vy)});
    }

    quads.clear();
    props.clear();
    items.clear();
    record_count = 0;
    failed_ranges = 0;
    min_x = -128; max_x = 128;
    min_y = -128; max_y = 128;
    cell_w = 256; cell_h = 256;

    auto push_wall = [&](int32_t a, int32_t b, int32_t c, int32_t tex) {
        size_t va = static_cast<size_t>(a >> 1);
        size_t vb = static_cast<size_t>(b >> 1);
        if (a < 0 || b < 0 || va >= verts.size() || vb >= verts.size()) return;
        constexpr float kWallH = 15.0f;  // 0xf0000 in 0x031ba0
        WorldQuad q{};
        q.v[0] = {verts[va][0], verts[va][1], kWallH};
        q.v[1] = {verts[vb][0], verts[vb][1], kWallH};
        q.v[2] = {verts[vb][0], verts[vb][1], 0.0f};
        q.v[3] = {verts[va][0], verts[va][1], 0.0f};
        q.angle = static_cast<int8_t>((c >> 16) & 0xff);
        q.tex_id = static_cast<int16_t>(tex);
        q.face_flags = 0;
        quads.push_back(q);
        ++record_count;
    };

    uint32_t c0 = 0, c1 = 0, c2 = 0, c3 = 0;
    if (is_medusa) {
        if (!rd_next_u32(c0) || c0 > 65536u) return false;
    } else {
        if (!rd_next_u32(c0) || !rd_next_u32(c1) || !rd_next_u32(c2) || !rd_next_u32(c3)) return false;
        if (c0 > 65536u || c1 > 65536u) return false;
    }

    // Read c0 walls with optional 'NEWO' (0x4e45574f) object group markers
    for (uint32_t i = 0; i < c0; ++i) {
        uint32_t peek = 0;
        if (pos + 4 > d.size()) { ++failed_ranges; break; }
        peek = rd_u32(d.data() + pos);
        if (peek == 0x4e45574fu) pos += 4;  // 'NEWO'
        int32_t a = 0, b = 0, c = 0, t = 0;
        if (!rd_next_i32(a) || !rd_next_i32(b) || !rd_next_i32(c) || !rd_next_i32(t)) {
            ++failed_ranges;
            break;
        }
        push_wall(a, b, c, t);
    }

    if (is_medusa) {
        uint32_t n_groups = 0, n_walls = 0;
        if (rd_next_u32(n_groups) && rd_next_u32(n_walls) && n_groups <= 256u && n_walls <= 65536u) {
            for (uint32_t g = 0; g < n_groups; ++g) {
                for (uint32_t w = 0; w < n_walls; ++w) {
                    int32_t a = 0, b = 0, c = 0, t = 0;
                    if (!rd_next_i32(a) || !rd_next_i32(b) || !rd_next_i32(c) || !rd_next_i32(t)) {
                        ++failed_ranges;
                        break;
                    }
                    push_wall(a, b, c, t);
                }
            }
        }
    } else {
        for (uint32_t i = 0; i < c1; ++i) {
            int32_t a = 0, b = 0, c = 0, t = 0;
            if (!rd_next_i32(a) || !rd_next_i32(b) || !rd_next_i32(c) || !rd_next_i32(t)) {
                ++failed_ranges;
                break;
            }
            push_wall(a, b, c, t);
        }
    }

    IM_LOGI("WorldB3D(b3d2 %s): %u file verts, %zu quads, %d failures",
            path.c_str(), n_verts, quads.size(), failed_ranges);
    return !quads.empty() && failed_ranges == 0;
}

void WorldB3D::append_arena_perimeter(float x0, float x1, float y0, float y1, float height,
                                      int16_t tex_id, int subdivisions) {
    subdivisions = std::max(1, subdivisions);
    auto add_edge = [&](float ax, float ay, float bx, float by, int8_t ang) {
        for (int i = 0; i < subdivisions; ++i) {
            float t0 = static_cast<float>(i) / static_cast<float>(subdivisions);
            float t1 = static_cast<float>(i + 1) / static_cast<float>(subdivisions);
            float px0 = ax + (bx - ax) * t0;
            float py0 = ay + (by - ay) * t0;
            float px1 = ax + (bx - ax) * t1;
            float py1 = ay + (by - ay) * t1;
            WorldQuad q{};
            q.v[0] = {px1, py1, height};
            q.v[1] = {px0, py0, height};
            q.v[2] = {px0, py0, 0.0f};
            q.v[3] = {px1, py1, 0.0f};
            q.angle = ang;
            q.tex_id = tex_id;
            quads.push_back(q);
        }
    };
    add_edge(x0, y1, x1, y1, 64);
    add_edge(x1, y1, x1, y0, 0);
    add_edge(x1, y0, x0, y0, -63);
    add_edge(x0, y0, x0, y1, -127);
}

bool MoversB3D::load(const OperaVfs& vfs, const std::string& path) {
    std::vector<uint8_t> d;
    if (!vfs.read_file(path, d) || d.size() < 4) {
        IM_LOGE("MoversB3D: cannot read %s", path.c_str());
        return false;
    }

    size_t o = 0;
    auto rd_next = [&](int32_t& out) -> bool {
        if (o + 4 > d.size()) return false;
        out = rd_i32(d.data() + o);
        o += 4;
        return true;
    };

    int32_t count = 0;
    if (!rd_next(count) || count <= 0 || count > 64) return false;
    classes.clear();
    classes.resize(static_cast<size_t>(count));

    for (int m = 0; m < count; ++m) {
        int32_t a = 0, n = 0, b = 0;
        if (!rd_next(a) || !rd_next(n) || !rd_next(b)) return false;
        if (n < 0 || o + static_cast<size_t>(n) * 20 > d.size()) return false;

        MoverClassInfo& cls = classes[static_cast<size_t>(m)];
        cls.anims.resize(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            char buf[21]{};
            std::memcpy(buf, d.data() + o, 20);
            o += 20;
            cls.anims[static_cast<size_t>(i)].name = buf;
        }
        // 7 column-major arrays of n i32s
        for (int col = 0; col < 7; ++col) {
            for (int i = 0; i < n; ++i) {
                int32_t v = 0;
                if (!rd_next(v)) return false;
                auto& an = cls.anims[static_cast<size_t>(i)];
                switch (col) {
                    case 0: an.death = v; break;
                    case 1: an.mode = v; break;
                    case 2: an.width_f16 = v; break;
                    case 3: an.height_f16 = v; break;
                    case 4: an.ground_f16 = v; break;
                    case 5: an.speed_f16 = v; break;
                    case 6: an.rate_f16 = v; break;
                }
            }
        }
        if (m != 0) {
            int32_t extra[20]{};
            for (int i = 0; i < 20; ++i) {
                if (!rd_next(extra[i])) return false;
            }
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) cls.patrol_rects[r][c] = extra[r * 4 + c];
            }
            for (int i = 0; i < 8; ++i) cls.stats[i] = extra[12 + i];
        }
    }

    IM_LOGI("MoversB3D(%s): %zu character classes loaded (%zu/%zu bytes)",
            path.c_str(), classes.size(), o, d.size());
    return o == d.size();
}

}  // namespace im
