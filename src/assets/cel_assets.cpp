#include "assets/cel_assets.h"
#include "core/log.h"

extern "C" {
#include "tdk_cel.h"
}

#include <algorithm>
#include <cmath>
#include <cstring>

namespace im {

namespace {

inline uint32_t rd_u32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

constexpr uint32_t kCcbSize = 68;

const char* kObjectAnimPaths[27] = {
    "Perfect/Objects/DOAsys.anim",
    "Perfect/Objects/sphere.anim",
    "Perfect/Objects/potflame.anim",
    "Perfect/Objects/fountain.anim",
    nullptr,
    "Perfect/Weapons/BoomerangIcon.anim",
    "Perfect/Weapons/HexIcon.anim",
    "Perfect/Weapons/NukeIcon.anim",
    "Perfect/Weapons/StunIcon.anim",
    "Perfect/Weapons/PushIcon.anim",
    "Perfect/Weapons/IceIcon.anim",
    "Perfect/Weapons/OFAIcon.anim",
    "Perfect/Weapons/SwitchIcon.anim",
    "Perfect/Weapons/AnnabolsIcon.anim",
    "Perfect/Weapons/AshflayIcon.anim",
    "Perfect/Weapons/ChaffIcon.anim",
    "Perfect/Weapons/PEMSIcon.anim",
    "Perfect/Objects/meter.anim",
    "Perfect/Objects/trash.anim",
    "Perfect/Objects/trafficlight.anim",
    "Perfect/Objects/hedra.anim",
    "Perfect/Objects/hydrant.anim",
    "Perfect/Objects/DeadGoner.anim",
    "Perfect/Objects/donut.anim",
    "Perfect/Objects/FMOegg.anim",
    "Perfect/Objects/TrafficCone.anim",
    "Perfect/Objects/gong.anim",
};

const char* kCharNames[19] = {
    "Goner", "Picasso", "Tork", "Kilroy", "Venus", "David",
    "Medusa", "Tesla", "Balkan", "Silva", "Fly", "Riberto",
    "Chameleon", "Chance", "Loki", "Raven",
    "PerfectMale", "PerfectFemale", "PerfectRobot",
};

std::string char_anim_path(int cid, int slot) {
    if (cid < 0 || cid >= 19) return {};
    const char* n = kCharNames[cid];
    if (cid <= 5) {
        return std::string("Perfect/Characters/") + n + "." + std::to_string(slot + 1) + ".anim";
    }
    if (cid == 6 || cid == 11 || cid == 14) {
        return (slot == 1) ? (std::string("Perfect/") + n + "/" + n + ".Run.anim") : std::string();
    }
    if (cid == 7 || cid == 8 || cid == 9 || cid == 10 || cid == 13) {
        const char* s = (slot == 1) ? "Run" : "stand";
        return std::string("Perfect/") + n + "/" + n + "." + s + ".anim";
    }
    if (cid == 12) {
        return std::string("Perfect/Chameleon/chameleon.") + (slot == 1 ? "run" : "Stand") + ".anim";
    }
    if (cid == 15) {
        return std::string("Perfect/Loki/Raven.") + (slot == 1 ? "Run" : "stand") + ".anim";
    }
    if (cid == 16) return std::string("Perfect/PerfectOne/Male/pmale.") + (slot == 1 ? "Run" : "stand") + ".anim";
    if (cid == 17) return std::string("Perfect/PerfectOne/Female/pfemale.") + (slot == 1 ? "Run" : "stand") + ".anim";
    if (cid == 18) return std::string("Perfect/PerfectOne/Robot/probot.") + (slot == 1 ? "Run" : "stand") + ".anim";
    return {};
}

// Expressive secondary character animations (hit, strike, special) straight from retail disc
const char* char_hit_path(int cid) {
    switch (cid) {
        case 6:  return "Perfect/Medusa/Medusa.Hit.Anim";
        case 8:  return "Perfect/Balkan/Balkan.Hit.anim";
        case 9:  return "Perfect/Silva/Silva.Hit.anim";
        case 12: return "Perfect/Chameleon/chameleon.Hit.anim";
        case 13: return "Perfect/Chance/chance.Hit.anim";
        case 14: return "Perfect/Loki/Loki.Hit.anim";
        case 15: return "Perfect/Loki/Raven.Hit.anim";
        default: return nullptr;
    }
}

const char* char_strike_path(int cid) {
    switch (cid) {
        case 7:  return "Perfect/Tesla/tesla.strike.anim";
        case 9:  return "Perfect/Silva/silva.punch.anim";
        case 11: return "Perfect/Riberto/Riberto.Strike.anim";
        case 12: return "Perfect/Chameleon/chameleon.Strike.anim";
        case 13: return "Perfect/Chance/chance.stk.anim";
        case 16: return "Perfect/PerfectOne/Male/pmale.stk.anim";
        case 17: return "Perfect/PerfectOne/Female/pfemale.strike.anim";
        case 18: return "Perfect/PerfectOne/Robot/probot.strike.anim";
        default: return nullptr;
    }
}

const char* char_special_path(int cid) {
    switch (cid) {
        case 7:  return "Perfect/Tesla/tesla.defend.anim";
        case 11: return "Perfect/Riberto/Riberto.Defend.anim";
        case 12: return "Perfect/Chameleon/chameleon.Stealth.anim";
        case 16: return "Perfect/PerfectOne/Male/pmale.crab.anim";
        case 17: return "Perfect/PerfectOne/Female/pfemale.melt.anim";
        case 18: return "Perfect/PerfectOne/Robot/probot.flip.anim";
        default: return nullptr;
    }
}

}  // namespace

bool decode_cel_file(const std::vector<uint8_t>& data,
                     std::vector<RgbaImage>& out_frames,
                     const uint8_t* override_plut,
                     uint32_t override_plut_entries) {
    out_frames.clear();
    if (data.empty()) return false;

    int count = tdk_cel_parse(data.data(), static_cast<uint32_t>(data.size()), nullptr, 0);
    if (count <= 0) return false;

    std::vector<tdk_cel> cels(static_cast<size_t>(count));
    int got = tdk_cel_parse(data.data(), static_cast<uint32_t>(data.size()), cels.data(), count);
    if (got <= 0) return false;

    out_frames.reserve(static_cast<size_t>(got));
    for (int i = 0; i < got; ++i) {
        const tdk_cel& c = cels[static_cast<size_t>(i)];
        RgbaImage img;
        img.w = c.width;
        img.h = c.height;
        if (img.w > 0 && img.h > 0 && img.w <= 2048 && img.h <= 2048) {
            img.rgba.resize(static_cast<size_t>(img.w) * static_cast<size_t>(img.h) * 4u);
            if (tdk_cel_rgba(&c, override_plut, override_plut_entries, img.rgba.data()) != TDK_CEL_OK) {
                img.w = img.h = 0;
                img.rgba.clear();
            }
        }
        out_frames.push_back(std::move(img));
    }
    return !out_frames.empty();
}

bool parse_plut_chunks(const std::vector<uint8_t>& data,
                       std::vector<std::vector<uint8_t>>& out_pluts) {
    out_pluts.clear();
    size_t o = 0;
    while (o + 8 <= data.size()) {
        uint32_t sz = rd_u32(data.data() + o + 4);
        if (sz < 8 || o + sz > data.size()) break;
        if (std::memcmp(data.data() + o, "PLUT", 4) == 0 && sz >= 12) {
            uint32_t n = rd_u32(data.data() + o + 8);
            size_t bytes = static_cast<size_t>(n) * 2u;
            if (12 + bytes <= sz) {
                out_pluts.emplace_back(data.data() + o + 12, data.data() + o + 12 + bytes);
            }
        }
        o += sz;
    }
    return !out_pluts.empty();
}

bool WorldCelBank::load(const OperaVfs& vfs, const std::string& path) {
    chunked_mode_ = false;
    chunked_frames_.clear();
    chunked_mip_stride_ = 1;
    if (!vfs.read_file(path, data_) || data_.size() < 4) {
        IM_LOGE("WorldCelBank: cannot read %s", path.c_str());
        return false;
    }
    uint32_t first = rd_u32(data_.data());
    uint32_t n = first / 4u;
    if (n == 0 || static_cast<size_t>(n) * 4u > data_.size()) {
        IM_LOGE("WorldCelBank: invalid offset table in %s (first=%u)", path.c_str(), first);
        return false;
    }
    offsets_.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        offsets_[i] = rd_u32(data_.data() + static_cast<size_t>(i) * 4u);
    }
    IM_LOGI("WorldCelBank(%s): %u slots loaded (%.1f MiB)",
            path.c_str(), n, static_cast<double>(data_.size()) / (1024.0 * 1024.0));
    return true;
}

bool WorldCelBank::load_chunked_cels(const OperaVfs& vfs, const std::string& path, int mip_stride) {
    data_.clear();
    offsets_.clear();
    chunked_frames_.clear();
    chunked_mode_ = true;
    chunked_mip_stride_ = std::max(1, mip_stride);

    std::vector<uint8_t> raw;
    if (!vfs.read_file(path, raw) || !decode_cel_file(raw, chunked_frames_)) {
        IM_LOGE("WorldCelBank: cannot decode chunked cels from %s", path.c_str());
        chunked_mode_ = false;
        return false;
    }
    IM_LOGI("WorldCelBank(chunked %s): %zu frames decoded (stride=%d)",
            path.c_str(), chunked_frames_.size(), chunked_mip_stride_);
    return !chunked_frames_.empty();
}

bool WorldCelBank::decode_slot(int slot, RgbaImage& out) const {
    if (chunked_mode_) {
        if (slot < 0 || static_cast<size_t>(slot) >= chunked_frames_.size()) return false;
        const auto& src = chunked_frames_[static_cast<size_t>(slot)];
        if (src.w <= 0 || src.h <= 0 || src.rgba.empty()) return false;
        out = src;
        return true;
    }
    if (slot < 0 || static_cast<size_t>(slot) >= offsets_.size()) return false;
    uint32_t off = offsets_[static_cast<size_t>(slot)];
    if (off == 0 || off + 8u + kCcbSize > data_.size()) return false;

    uint32_t end = static_cast<uint32_t>(data_.size());
    for (size_t j = static_cast<size_t>(slot) + 1; j < offsets_.size(); ++j) {
        if (offsets_[j] != 0) {
            end = offsets_[j];
            break;
        }
    }
    uint32_t ccb_sz = rd_u32(data_.data() + off);
    uint32_t plut_bytes = rd_u32(data_.data() + off + 4);
    if (ccb_sz != kCcbSize) return false;

    const uint8_t* ccb_p = data_.data() + off + 8;
    tdk_cel c{};
    c.flags = rd_u32(ccb_p + 0);
    c.pixc = rd_u32(ccb_p + 12 * 4);
    c.pre0 = rd_u32(ccb_p + 13 * 4);
    c.pre1 = rd_u32(ccb_p + 14 * 4);
    c.width = static_cast<int32_t>(rd_u32(ccb_p + 15 * 4));
    c.height = static_cast<int32_t>(rd_u32(ccb_p + 16 * 4));
    if (c.width <= 0 || c.height <= 0 || c.width > 1024 || c.height > 1024) return false;

    uint32_t plut_off = off + 8u + kCcbSize;
    uint32_t pdat_off = plut_off + plut_bytes;
    if (pdat_off > end) return false;

    c.plut = plut_bytes ? (data_.data() + plut_off) : nullptr;
    c.plut_len = plut_bytes / 2u;
    c.pdat = data_.data() + pdat_off;
    c.pdat_len = end - pdat_off;

    out.w = c.width;
    out.h = c.height;
    out.rgba.resize(static_cast<size_t>(out.w) * static_cast<size_t>(out.h) * 4u);
    if (tdk_cel_rgba(&c, nullptr, 0, out.rgba.data()) != TDK_CEL_OK) {
        out.w = out.h = 0;
        out.rgba.clear();
        return false;
    }
    return true;
}

bool WorldCelBank::decode_wall_tex(int id, RgbaImage& out) const {
    if (chunked_mode_) {
        if (chunked_frames_.empty()) return false;
        int n = static_cast<int>(chunked_frames_.size());
        int idx = (id >= 0) ? (id * chunked_mip_stride_) : 0;
        if (idx >= n) idx = (id >= 0 ? id : 0) % n;
        if (decode_slot(idx, out)) return true;
        return decode_slot(idx % n, out);
    }
    if (id < 0 || id >= 1201) return false;
    // Prefer 4x (2402+id), then 2x (1201+id), then 1x (id).
    if (decode_slot(2402 + id, out)) return true;
    if (decode_slot(1201 + id, out)) return true;
    return decode_slot(id, out);
}

bool FloorAssets::load(const OperaVfs& vfs) {
    std::vector<uint8_t> raw_floor;
    if (!vfs.read_file("Perfect/Floor/AllFloor", raw_floor)) {
        IM_LOGE("FloorAssets: cannot read Perfect/Floor/AllFloor");
        return false;
    }

    int count = tdk_cel_parse(raw_floor.data(), static_cast<uint32_t>(raw_floor.size()), nullptr, 0);
    if (count < 31) {
        IM_LOGE("FloorAssets: expected 31 cels in AllFloor, got %d", count);
        return false;
    }
    std::vector<tdk_cel> cels(static_cast<size_t>(count));
    tdk_cel_parse(raw_floor.data(), static_cast<uint32_t>(raw_floor.size()), cels.data(), count);

    // Cels 15..29 are the 32x32 near floor materials.
    for (int i = 0; i < 15; ++i) {
        const tdk_cel& c = cels[static_cast<size_t>(15 + i)];
        near_tiles[static_cast<size_t>(i)].w = c.width;
        near_tiles[static_cast<size_t>(i)].h = c.height;
        near_tiles[static_cast<size_t>(i)].rgba.resize(static_cast<size_t>(c.width * c.height * 4));
        tdk_cel_rgba(&c, nullptr, 0, near_tiles[static_cast<size_t>(i)].rgba.data());
    }

    // Cel 30 is the 256x256 4bpp tile map stored as raw nibbles (MSB first).
    const tdk_cel& map_cel = cels[30];
    if (map_cel.pdat_len >= 32768) {
        for (size_t i = 0; i < 32768; ++i) {
            uint8_t b = map_cel.pdat[i];
            tile_map[i * 2] = (b >> 4) & 0x0f;
            tile_map[i * 2 + 1] = b & 0x0f;
        }
    } else {
        IM_LOGE("FloorAssets: tile map cel 30 too short (%u bytes)", map_cel.pdat_len);
        return false;
    }

    // Animated lake palettes (tile 9, near cel = 15 + 9 = 24).
    std::vector<uint8_t> raw_pals;
    std::vector<std::vector<uint8_t>> pluts;
    if (vfs.read_file("Perfect/Floor/AllLakePals", raw_pals) && parse_plut_chunks(raw_pals, pluts)) {
        const tdk_cel& lake_cel = cels[24];
        for (size_t i = 0; i < 4; ++i) {
            const auto& p = pluts[i % pluts.size()];
            lake_frames[i].w = lake_cel.width;
            lake_frames[i].h = lake_cel.height;
            lake_frames[i].rgba.resize(static_cast<size_t>(lake_cel.width * lake_cel.height * 4));
            tdk_cel_rgba(&lake_cel, p.data(), static_cast<uint32_t>(p.size() / 2), lake_frames[i].rgba.data());
        }
    } else {
        for (size_t i = 0; i < 4; ++i) lake_frames[i] = near_tiles[9];
    }

    // 360-degree VR sky / cloud panoramas (LongCloud.cel + Loki StadiumCloud.cel)
    auto load_single_cel = [&](const char* path, RgbaImage& out) {
        std::vector<uint8_t> raw;
        std::vector<RgbaImage> frames;
        if (vfs.read_file(path, raw) && decode_cel_file(raw, frames) && !frames.empty()) {
            out = std::move(frames[0]);
        }
    };
    load_single_cel("Perfect/Clouds/LongCloud.cel", long_cloud);
    load_single_cel("Perfect/Loki/StadiumCloud.cel", stadium_cloud);

    IM_LOGI("FloorAssets: loaded 15 near tiles, 4 lake frames, 256x256 tile map, clouds(%dx%d, %dx%d)",
            long_cloud.w, long_cloud.h, stadium_cloud.w, stadium_cloud.h);
    return true;
}

uint8_t FloorAssets::tile_at_world(float wx, float wy) const {
    int col = static_cast<int>(std::floor(wx / static_cast<float>(kTileSize))) + kColBias;
    int row = kRowBias - static_cast<int>(std::floor(wy / static_cast<float>(kTileSize)));
    if (col < 0 || col > 255 || row < 0 || row > 255) return 13;  // OUTSIDE
    return tile_map[static_cast<size_t>(row) * 256u + static_cast<size_t>(col)];
}

bool OverworldSprites::load(const OperaVfs& vfs) {
    // 1. AllStaticObjects (56 cels = 28 near/far pairs; keep near frames 2*i)
    std::vector<uint8_t> buf;
    if (vfs.read_file("Perfect/Objects/AllStaticObjects", buf)) {
        std::vector<RgbaImage> all;
        if (decode_cel_file(buf, all)) {
            static_near.clear();
            for (size_t i = 0; i + 1 < all.size(); i += 2) {
                static_near.push_back(std::move(all[i]));
            }
        }
    }

    // 2. Prop & weapon animations (ObjectAnimById 0..26)
    int prop_loaded = 0;
    for (int i = 0; i < 27; ++i) {
        if (!kObjectAnimPaths[i]) continue;
        if (vfs.read_file(kObjectAnimPaths[i], buf) &&
            decode_cel_file(buf, prop_anims[static_cast<size_t>(i)].frames)) {
            ++prop_loaded;
        }
    }

    // 3. Overworld & Boss character animations (run, stand, hit, strike, special)
    int char_loaded = 0;
    int extra_loaded = 0;
    for (int cid = 0; cid < 19; ++cid) {
        std::string run_p = char_anim_path(cid, 1);
        if (!run_p.empty() && vfs.read_file(run_p, buf) &&
            decode_cel_file(buf, char_run[static_cast<size_t>(cid)].frames)) {
            ++char_loaded;
        }
        std::string stand_p = char_anim_path(cid, 2);
        if (!stand_p.empty() && vfs.read_file(stand_p, buf)) {
            if (decode_cel_file(buf, char_stand[static_cast<size_t>(cid)].frames)) ++extra_loaded;
        }
        if (const char* hp = char_hit_path(cid)) {
            if (vfs.read_file(hp, buf) && decode_cel_file(buf, char_hit[static_cast<size_t>(cid)].frames)) {
                ++extra_loaded;
            }
        }
        if (const char* sp = char_strike_path(cid)) {
            if (vfs.read_file(sp, buf) && decode_cel_file(buf, char_strike[static_cast<size_t>(cid)].frames)) {
                ++extra_loaded;
            }
        }
        if (const char* xp = char_special_path(cid)) {
            if (vfs.read_file(xp, buf) && decode_cel_file(buf, char_special[static_cast<size_t>(cid)].frames)) {
                ++extra_loaded;
            }
        }
    }

    IM_LOGI("OverworldSprites: %zu static objects, %d prop anims, %d character run sets, %d extra combat anim sets",
            static_near.size(), prop_loaded, char_loaded, extra_loaded);
    return !static_near.empty() && prop_loaded > 0 && char_loaded > 0;
}

}  // namespace im
