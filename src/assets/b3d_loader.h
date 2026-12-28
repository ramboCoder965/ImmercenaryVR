#pragma once

#include "assets/opera_vfs.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace im {

struct WorldQuad {
    // 4 corners in Immercenary world coords (x=East, y=North, z=Up).
    // Corner order matches 3DO wall quads: (far top, near top, near bottom, far bottom).
    std::array<std::array<float, 3>, 4> v{};
    int16_t tex_id = -1;
    int8_t angle = 0;
    uint8_t face_flags = 0;
    uint8_t territory_type = 0;
    uint16_t cell_index = 0;
};

struct PlacedProp {
    uint8_t sub = 3;         // 3 = turntable (k views), 6 = clock anim
    uint8_t oid = 0;         // ObjectAnimById index (0..26)
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;          // base height above ground
    float w = 0.0f;
    float h = 0.0f;
    int8_t face = 0;
    uint8_t k = 0;
    uint8_t flag = 0;
    bool bright = false;     // flag bit 3: pinned brightness (e.g. potflame)
};

struct ItemSpawn {
    uint8_t sub = 1;         // 1 or 5
    bool from_bank = false;  // flag bit 1: AllCels bank vs AllStaticObjects
    int16_t oid = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    uint8_t flag = 0;
    bool rolled_tree = false;
};

struct WorldB3D {
    int32_t min_x = -1948;
    int32_t max_y = 2611;
    int32_t max_x = 2146;
    int32_t min_y = -1483;
    int32_t cell_w = 256;
    int32_t cell_h = 256;

    int record_count = 0;
    int failed_ranges = 0;

    std::vector<WorldQuad> quads;
    std::vector<PlacedProp> props;
    std::vector<ItemSpawn> items;

    bool load(const OperaVfs& vfs, const std::string& path = "Perfect/CondensedPerfectWorld.B3D");

    // Second-family streamed encounter B3D loader (docs/10-second-b3d-family.md):
    // Supports MedusaEncounter.B3D (is_medusa=true), ChameleonEncounter.B3D, and RibertoEncounter.B3D.
    bool load_encounter_b3d2(const OperaVfs& vfs, const std::string& path, bool is_medusa = false);

    // Append a closed rectangular arena wall perimeter (used for Balkan's open-court arena).
    void append_arena_perimeter(float x0, float x1, float y0, float y1, float height = 18.0f,
                                int16_t tex_id = 0, int subdivisions = 8);
};

struct MoverAnimInfo {
    std::string name;
    int32_t death = 0;
    int32_t mode = 0;
    int32_t width_f16 = 0;
    int32_t height_f16 = 0;
    int32_t ground_f16 = 0;
    int32_t speed_f16 = 0;
    int32_t rate_f16 = 0;
};

struct MoverClassInfo {
    std::vector<MoverAnimInfo> anims;
    std::array<std::array<int32_t, 4>, 3> patrol_rects{};
    std::array<int32_t, 8> stats{};  // extra[12..19] for cid 1..18
};

struct MoversB3D {
    std::vector<MoverClassInfo> classes;  // 19 characters (0=Goner .. 18=PerfectRobot)

    bool load(const OperaVfs& vfs, const std::string& path = "Perfect/PerfectMovers.B3D");
};

// Exact 3DO C library additive lagged-Fibonacci RNG (0x04e4a8 / 0x04e448 / 0x038c00 / 0x038c40).
struct Rand3DO {
    uint32_t t[54]{};
    int a = 23;
    int b = 0;

    explicit Rand3DO(uint32_t seed = 1) { srand(seed); }

    void srand(uint32_t seed) {
        uint32_t x = seed;
        for (int i = 0; i < 54; ++i) {
            x = x * 69069u + 0x66d619e1u;
            t[i] = x + (x >> 16);
        }
        a = 23;
        b = 0;
    }

    uint32_t raw() {
        a = (a == 0) ? 53 : a - 1;
        b = (b == 0) ? 53 : b - 1;
        t[b] += t[a];
        return t[b];
    }

    uint32_t rand_pos() { return raw() & 0x7fffffffu; }

    uint32_t below(uint32_t n) {
        uint32_t v = 2u * rand_pos();
        return static_cast<uint32_t>((static_cast<uint64_t>(v) * n) >> 32);
    }

    uint32_t bits(int k) {
        uint32_t v = 2u * rand_pos();
        return static_cast<uint32_t>((static_cast<uint64_t>(v) << k) >> 32);
    }
};

}  // namespace im
