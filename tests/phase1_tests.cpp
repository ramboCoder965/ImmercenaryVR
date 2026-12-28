#include "assets/b3d_loader.h"
#include "assets/cel_assets.h"
#include "assets/opera_vfs.h"
#include "assets/radar_maps.h"
#include "game/world_sim.h"
#include "render/texture_atlas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

static int g_failures = 0;

#define CHECK(cond, msg, ...)                                                     \
    do {                                                                          \
        if (!(cond)) {                                                            \
            std::fprintf(stderr, "FAIL: " msg "\n", ##__VA_ARGS__);               \
            ++g_failures;                                                         \
        } else {                                                                  \
            std::printf("  ok  " msg "\n", ##__VA_ARGS__);                        \
        }                                                                         \
    } while (0)

int main(int argc, char** argv) {
    const char* disc = (argc > 1) ? argv[1] : "build/disc-eu-img/Immercenary (Europe).bin";

    im::OperaVfs vfs;
    CHECK(vfs.open(disc), "open disc image %s", disc);
    if (g_failures) return 1;
    CHECK(vfs.info().file_count == 747, "disc file count == 747 (got %d)", vfs.info().file_count);

    // 1. CondensedPerfectWorld.B3D exact parity with tools/b3d.py
    im::WorldB3D world;
    CHECK(world.load(vfs), "load CondensedPerfectWorld.B3D");
    CHECK(world.record_count == 2680, "world record count == 2680 (got %d)", world.record_count);
    CHECK(world.quads.size() == 8463, "world quad count == 8463 (got %zu)", world.quads.size());
    CHECK(world.props.size() == 373, "world prop count == 373 (got %zu)", world.props.size());
    CHECK(world.items.size() == 1174, "world item spawn count == 1174 (got %zu)", world.items.size());
    CHECK(world.failed_ranges == 0, "world failed ranges == 0 (got %d)", world.failed_ranges);

    // 2. PerfectMovers.B3D exact parity with tools/b3d2.py
    im::MoversB3D movers_b3d;
    CHECK(movers_b3d.load(vfs), "load PerfectMovers.B3D");
    CHECK(movers_b3d.classes.size() == 19, "mover classes == 19 (got %zu)", movers_b3d.classes.size());

    // 3. PerfectWorld.CELS decode check across all referenced wall textures
    im::WorldCelBank bank;
    CHECK(bank.load(vfs), "load PerfectWorld.CELS");
    CHECK(bank.slot_count() == 3603, "bank slot count == 3603 (got %d)", bank.slot_count());
    std::set<int> wall_ids;
    for (const auto& q : world.quads) {
        if (q.tex_id >= 0) wall_ids.insert(q.tex_id);
    }
    std::vector<std::pair<int, im::RgbaImage>> wall_imgs;
    uint64_t wall_px = 0;
    for (int id : wall_ids) {
        im::RgbaImage img;
        if (bank.decode_wall_tex(id, img)) {
            wall_px += static_cast<uint64_t>(img.w + 2) * static_cast<uint64_t>(img.h + 2);
            wall_imgs.push_back({id, std::move(img)});
        }
    }
    std::sort(wall_imgs.begin(), wall_imgs.end(),
              [](const auto& a, const auto& b) { return a.second.h > b.second.h; });
    int decoded_walls = static_cast<int>(wall_imgs.size());
    im::TextureAtlas test_atlas(4096, 4096);
    int packed_walls = 0;
    for (const auto& kv : wall_imgs) {
        if (test_atlas.add(kv.second).valid) ++packed_walls;
    }
    std::printf("  info wall total padded pixels = %.2f M (4096x4096 = 16.78 M)\n",
                static_cast<double>(wall_px) / 1e6);
    CHECK(decoded_walls == static_cast<int>(wall_ids.size()),
          "all %zu unique wall textures decoded (%d ok)", wall_ids.size(), decoded_walls);
    CHECK(packed_walls == decoded_walls,
          "all %d sorted wall textures fit in 4096x4096 atlas (%d packed)", decoded_walls, packed_walls);

    // 4. FloorAssets & animated lake
    im::FloorAssets floor;
    CHECK(floor.load(vfs), "load AllFloor + AllLakePals");
    CHECK(floor.near_tiles[0].w == 32 && floor.near_tiles[0].h == 32, "floor near tile 0 is 32x32");
    CHECK(floor.lake_frames[3].w == 32 && floor.lake_frames[3].h == 32, "lake frame 3 is 32x32");

    // 5. OverworldSprites + sorted sprite atlas packing check
    im::OverworldSprites sprites;
    CHECK(sprites.load(vfs), "load AllStaticObjects + prop anims + 19 character anims");
    CHECK(sprites.static_near.size() == 28, "static objects == 28 (got %zu)", sprites.static_near.size());
    CHECK(!sprites.char_run[0].frames.empty(), "Goner run frames loaded (%zu frames)", sprites.char_run[0].frames.size());
    {
        std::vector<const im::RgbaImage*> sp_imgs;
        for (const auto& img : sprites.static_near) sp_imgs.push_back(&img);
        for (const auto& a : sprites.prop_anims) for (const auto& img : a.frames) sp_imgs.push_back(&img);
        for (const auto& a : sprites.char_run) for (const auto& img : a.frames) sp_imgs.push_back(&img);
        std::sort(sp_imgs.begin(), sp_imgs.end(),
                  [](const im::RgbaImage* a, const im::RgbaImage* b) { return a->h > b->h; });
        im::TextureAtlas sp_atlas(4096, 4096);
        int sp_ok = 0;
        for (const im::RgbaImage* img : sp_imgs) {
            if (sp_atlas.add(*img).valid) ++sp_ok;
        }
        CHECK(sp_ok == static_cast<int>(sp_imgs.size()),
              "all %zu sorted sprite frames fit in 4096x4096 atlas (%d packed)", sp_imgs.size(), sp_ok);
    }

    // 6. RadarMaps & MapProbe
    im::RadarMaps radar;
    CHECK(radar.load(vfs, world.min_x, world.max_x, world.min_y, world.max_y), "load NearHUD + FarHUD");
    radar.look_from(0, -200);
    CHECK(radar.probe_at(0, -200) == im::PR_OPEN, "spawn (0, -200) is PR_OPEN");

    // 7. WorldSim 600-tick simulation + collision + lake + mover invariants
    im::WorldSim sim;
    sim.init(world, movers_b3d, floor, radar, 1);
    CHECK(sim.movers().size() >= 20, "initial movers spawned (%zu)", sim.movers().size());

    im::PlayerInput in{};
    in.move_forward = 1.0f;
    for (int t = 0; t < 600; ++t) {
        sim.step_tick(in, floor, radar);
    }
    float px = sim.interp_x(1.0f), py = sim.interp_y(1.0f);
    CHECK(std::isfinite(px) && std::isfinite(py) && radar.inside_world(static_cast<int>(px), static_cast<int>(py)),
          "player stayed inside world after 600 ticks (%.1f, %.1f)", px, py);
    CHECK(sim.tick_count() == 600, "tick count == 600");

    int movers_ok = 0;
    for (const auto& m : sim.movers()) {
        if (radar.inside_world(m.x >> 16, m.y >> 16)) ++movers_ok;
    }
    CHECK(movers_ok == static_cast<int>(sim.movers().size()),
          "all %zu movers stayed inside world bounds", sim.movers().size());

    if (g_failures == 0) {
        std::printf("\nALL PHASE 1 CHECKS PASSED.\n");
        return 0;
    }
    std::fprintf(stderr, "\n%d PHASE 1 CHECK(S) FAILED.\n", g_failures);
    return 1;
}
