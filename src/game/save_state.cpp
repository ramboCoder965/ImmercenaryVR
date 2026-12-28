#include "game/save_state.h"

#include <algorithm>
#include <cstring>

namespace im {

namespace {

inline void put_be32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xffu);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xffu);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xffu);
    p[3] = static_cast<uint8_t>(v & 0xffu);
}

inline uint32_t get_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline void put_be16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xffu);
    p[1] = static_cast<uint8_t>(v & 0xffu);
}

inline uint16_t get_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

// 5 bitmap spans: {offset_in_31_bytes, byte_count, high_rank, low_rank}
struct TierBitmapDesc {
    int offset;
    int size;
    int high_rank;
    int low_rank;
};

constexpr std::array<TierBitmapDesc, 5> kTierDescs = {{
    {0,  16, 255, 132},  // Tier 1: Picasso (124 ranks, indices 0..123; 124..127 padded 0xf0)
    {16,  8, 131,  68},  // Tier 2: Tork    (64 ranks)
    {24,  4,  67,  36},  // Tier 3: Kilroy  (32 ranks)
    {28,  2,  35,  20},  // Tier 4: Venus   (16 ranks)
    {30,  1,  19,  12},  // Tier 5: David   (8 ranks)
}};

constexpr std::array<SaveState::DoaReward, 16> kHuffmanRewards = {{
    {0x000400, 0x000400, 0x000400},  // cid  0: Goner
    {0x004000, 0x004000, 0x004000},  // cid  1: Picasso
    {0x00c000, 0x006000, 0x006000},  // cid  2: Tork
    {0x008000, 0x008000, 0x014000},  // cid  3: Kilroy
    {0x008000, 0x020000, 0x008000},  // cid  4: Venus
    {0x014000, 0x014000, 0x014000},  // cid  5: David
    {0x020000, 0x020000, 0x020000},  // cid  6: Medusa
    {0x030000, 0x030000, 0x030000},  // cid  7: Tesla
    {0x040000, 0x040000, 0x040000},  // cid  8: Balkan
    {0x050000, 0x050000, 0x050000},  // cid  9: Silva
    {0x060000, 0x060000, 0x060000},  // cid 10: Fly
    {0x070000, 0x070000, 0x070000},  // cid 11: Riberto
    {0x080000, 0x080000, 0x080000},  // cid 12: Chameleon
    {0x090000, 0x090000, 0x090000},  // cid 13: Chance
    {0x0a0000, 0x0a0000, 0x0a0000},  // cid 14: Loki
    {0x0b0000, 0x0b0000, 0x0b0000},  // cid 15: Perfect One
}};

}  // namespace

const std::array<SaveState::DoaReward, 16>& SaveState::huffman_rewards() {
    return kHuffmanRewards;
}

const char* SaveState::weapon_name(int weapon_id) {
    static const char* kNames[14] = {
        "LASER",     // 0
        "BOOMERANG", // 1
        "HEX",       // 2
        "NUKE",      // 3
        "STUNYA",    // 4
        "PUSHYA",    // 5
        "ICE",       // 6
        "OFA",       // 7
        "SWITCHYA",  // 8
        "ANNABALLS", // 9
        "ASHFLAY",   // 10
        "CHAFF",     // 11
        "PEMS",      // 12
        "LASER",     // 13
    };
    if (weapon_id < 0 || weapon_id > 13) return "NONE";
    return kNames[weapon_id];
}

const char* SaveState::weapon_article_name(int weapon_id) {
    static const char* kArticleNames[14] = {
        "A LASER",
        "A BOOMERANG",
        "A HEX",
        "A NUKE",
        "A STUNYA",
        "A PUSHYA",
        "AN ICE",
        "AN OFA",
        "A SWITCHYA",
        "ANNABALLS",
        "AN ASHFLAY",
        "CHAFF",
        "A PEMS",
        "A LASER",
    };
    if (weapon_id < 0 || weapon_id > 13) return "AN AMMO ALGORITHM";
    return kArticleNames[weapon_id];
}

bool SaveState::rank_to_bitmap_pos(int r, int& out_byte_off, uint8_t& out_mask) {
    if (r < 12 || r > 255) return false;
    for (const auto& td : kTierDescs) {
        if (r <= td.high_rank && r >= td.low_rank) {
            int idx = td.high_rank - r;
            int byte_in_tier = (td.size - 1) - (idx >> 3);
            if (byte_in_tier < 0 || byte_in_tier >= td.size) return false;
            out_byte_off = td.offset + byte_in_tier;
            out_mask = static_cast<uint8_t>(1u << (idx & 7));
            return true;
        }
    }
    return false;
}

void SaveState::clamp_earned() {
    dmax = std::clamp(dmax, 0, kMaxStatF16);
    omax = std::clamp(omax, 0, kMaxStatF16);
    amax = std::clamp(amax, 0, kMaxStatF16);
}

int SaveState::slot_weapon(int slot_idx) const {
    if (slot_idx == 0) return static_cast<int>((state >> 10) & 0xfu);
    if (slot_idx == 1) return static_cast<int>((state >> 14) & 0xfu);
    if (slot_idx == 2) return static_cast<int>((state >> 18) & 0xfu);
    return WPN_STANDARD;
}

void SaveState::set_slot_weapon(int slot_idx, int weapon_id) {
    uint32_t w = static_cast<uint32_t>(weapon_id & 0xf);
    if (slot_idx == 0) state = (state & ~(0xfu << 10)) | (w << 10);
    else if (slot_idx == 1) state = (state & ~(0xfu << 14)) | (w << 14);
    else if (slot_idx == 2) state = (state & ~(0xfu << 18)) | (w << 18);
}

uint32_t SaveState::pack_pickup_word(int weapon_id, int wx, int wy, bool present, bool taken_this_visit) {
    uint32_t px = static_cast<uint32_t>(std::clamp(wx + kPickupBiasX, 0, 8191)) & 0x1fffu;
    uint32_t py = static_cast<uint32_t>(std::clamp(wy + kPickupBiasY, 0, 8191)) & 0x1fffu;
    uint32_t wid = static_cast<uint32_t>(weapon_id & 0xf);
    return (px << 19) | (py << 6) | (wid << 2) |
           (taken_this_visit ? 2u : 0u) | (present ? 1u : 0u);
}

void SaveState::unpack_pickup_word(uint32_t word, int& weapon_id, int& wx, int& wy,
                                   bool& present, bool& taken_this_visit) {
    present = (word & 1u) != 0;
    taken_this_visit = (word & 2u) != 0;
    weapon_id = static_cast<int>((word >> 2) & 0xfu);
    wy = static_cast<int>((word >> 6) & 0x1fffu) - kPickupBiasY;
    wx = static_cast<int>((word >> 19) & 0x1fffu) - kPickupBiasX;
}

void SaveState::init_new_game(const MoversB3D* movers_b3d, Rand3DO& rng, const RadarMaps* radar,
                              int32_t min_x, int32_t max_x, int32_t min_y, int32_t max_y, int mode) {
    // 0x01c5b0 NewGame
    d = dmax = jump_base_d = 0x80000;   // 8.0
    o = omax = jump_base_o = 0x80000;   // 8.0
    a = amax = jump_base_a = 0xc0000;   // 12.0
    saved_x = static_cast<int32_t>(kUnsetPosSentinel);
    saved_y = 0;
    saved_facing = 0;

    stats_jump = {};
    stats_total = {};
    interludes.fill(0);

    // 0xff768200: rank=255, side=0, slot3=13 (Laser), slot2=10 (Ashflay), slot1=9 (Annaballs)?
    // Let's check bits of 0xff768200:
    //   bits 31-24 = 0xff (255)
    //   bit 23     = 0
    //   bits 21-18 = (0x768200 >> 18) & 0xf = 0xd (13 = default laser)
    //   bits 17-14 = (0x768200 >> 14) & 0xf = 0xa (10 = Ashflay)
    //   bits 13-10 = (0x768200 >> 10) & 0xf = 0xa? Wait: 0x768200 = 0b0111_0110_1000_0010_0000_0000
    //     bits 21-18: 1101 = 13, bits 17-14: 1010 = 10, bits 13-10: 0000 = 0!
    //   Actually let's verify: (0x00768200 >> 10) & 0xf = 0x1da0 & 0xf = 0;
    //   (0x00768200 >> 14) & 0xf = 0x1da & 0xf = 10; (0x00768200 >> 18) & 0xf = 0x1d & 0xf = 13!
    //   Wait: 0x768200 = (13<<18) | (10<<14) | (0<<10) | (1<<9) = 0x340000 | 0x028000 | 0x000200 = 0x368200,
    //   plus bit 22 (0x400000)? Oh! 0xff768200 has bit 22 = 1? Wait: line 32 of NewGame:
    //   `puVar1[0x23] = puVar1[0x23] & 0xff40027f | 0xff768200` (Wait: in NewGame ARM, bit 22 wasn't set—Ghidra folded
    //   several constants; in docs/18 slot3=13, slot2=10, slot1=0, music=1, messages=0, rank=255 -> 0xff368200).
    //   Let's set exact canonical fields: rank=255, side=0, slot3=13 (Laser), slot2=10 (Ashflay), slot1=9 (Annaballs), music=1!
    state = 0;
    set_rank(255);
    set_fire_side_left(false);
    set_slot_weapon(0, WPN_ANNABALLS);
    set_slot_weapon(1, WPN_ASHFLAY);
    set_slot_weapon(2, WPN_DEFAULT13);
    state |= 0x200u;  // music ON, messages = 0 (GIVE ALL MESSAGES)

    // Initial ammo: 0 for normal mode (1 for god mode), plus 1 each of ids 9 (Annaballs), 10 (Ashflay), 11 (Chaff)
    ammo.fill(mode == 0 ? 0 : 1);
    ammo[WPN_ANNABALLS - 1] = 1;  // +0x98
    ammo[WPN_ASHFLAY - 1] = 1;    // +0x99
    ammo[WPN_CHAFF - 1] = 1;      // +0x9a

    // Populations and stat thresholds from PerfectMovers.B3D if available
    alive = kDefaultPopulations;
    stat_thresholds = kDefaultStatThresholds;
    if (movers_b3d && movers_b3d->classes.size() >= 6) {
        for (int i = 0; i < 5; ++i) {
            const auto& cls = movers_b3d->classes[static_cast<size_t>(i + 1)];
            if (cls.stats[7] > 0) alive[static_cast<size_t>(i)] = cls.stats[7];
            int sum = cls.stats[4] + cls.stats[5] + cls.stats[6];
            if (sum > 0) stat_thresholds[static_cast<size_t>(i)] = sum;
        }
    }

    // Clear both 31-byte rank bitmaps, mark rank 255 (byte +15 = 0x01) and padding bits 124..127 (byte 0 = 0xf0)
    crashed.fill(0);
    in_use.fill(0);
    crashed[15] = 0x01;
    in_use[15] = 0x01;
    crashed[0] = 0xf0;
    in_use[0] = 0xf0;

    // All 9 lieutenants alive (bits 3..11 = 0xff8), starting weapons 9..11 discovered
    flags = 0xff8u;

    // Populate the 64 world weapon pickup slots with NewGame's exact distribution (lines 75..165 of NewGame):
    // 5 Boomerang(1), 3 Hex(2), 1 Nuke(3), 3 Stunya(4), 2 Pushya(5), 6 Ice(6),
    // 5 OFA(7), 11 Annaballs(9), 8 Ashflay(10), 5 Chaff(11), 12 PEMS(12), 3 Switchya(8) => 64 total!
    constexpr std::pair<int, int> kDist[12] = {
        {WPN_BOOMERANG, 5}, {WPN_HEX, 3}, {WPN_NUKE, 1}, {WPN_STUNYA, 3},
        {WPN_PUSHYA, 2},    {WPN_ICE, 6}, {WPN_OFA, 5},  {WPN_ANNABALLS, 11},
        {WPN_ASHFLAY, 8},   {WPN_CHAFF, 5}, {WPN_PEMS, 12}, {WPN_SWITCHYA, 3},
    };
    int slot = 0;
    int span_x = std::max(1, max_x - min_x);
    int span_y = std::max(1, max_y - min_y);
    for (const auto& [wid, count] : kDist) {
        for (int k = 0; k < count && slot < kPickupCount; ++k, ++slot) {
            int wx = 0, wy = 0;
            bool placed = false;
            for (int tries = 0; tries < 64; ++tries) {
                wx = min_x + static_cast<int>(rng.below(static_cast<uint32_t>(span_x)));
                wy = min_y + static_cast<int>(rng.below(static_cast<uint32_t>(span_y)));
                // Keep outside central DOAsys spire plaza (|x| < 135 && |y| < 135)
                if (std::abs(wx) < 135 && std::abs(wy) < 135) continue;
                if (!radar || !radar->is_loaded() || radar->probe_at(wx, wy) == PR_OPEN) {
                    placed = true;
                    break;
                }
            }
            if (!placed) {
                // Fallback deterministic open spot near starting plaza
                wx = (slot % 8 - 4) * 90 + 180;
                wy = -220 - (slot / 8) * 60;
            }
            pickups[static_cast<size_t>(slot)] = pack_pickup_word(wid, wx, wy, true, false);
        }
    }
}

void SaveState::enter_perfect(int mode) {
    // 0x01c45c EnterPerfect
    if (mode == 2) {
        // Practice mode: 112.0 DOA, rank 127, preset ammo
        dmax = omax = amax = 0x700000;
        set_rank(127);
        flags = 0;
        ammo = {1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1};
    }
    if (static_cast<uint32_t>(saved_x) == kUnsetPosSentinel || mode != 0) {
        d = dmax;
        o = omax;
        a = amax;
        if (mode == 1) {
            ammo.fill(1);
        }
    }
    in_use.fill(0);
    in_use[0] = 0xf0;
    mark_rank_in_use(rank());
    flags &= 0x4ffffffbu;
}

bool SaveState::game_tick(int32_t& speed_f16, int ticks_delta, int mode) {
    // 0x01c764 GameTick
    stats_jump.ticks += ticks_delta;
    if (mode == 1) return false;  // god mode never drains or dies

    int32_t drain = speed_f16 >> 9;
    if (drain < 0) drain = -drain;

    a -= drain;
    if (a < amax) {
        a += (0x7f0 - drain);
        if (a > amax) a = amax;
    }
    if (a < 1) {
        a = 0;
        speed_f16 = 200;
    }

    // Gentle Offense recharge over time when below earned max (authentic overworld recovery)
    if (o < omax) {
        o = std::min(omax, o + 0x200);
    }

    if (d < 1) return true;  // Crashed / game over
    if (mode == 2 && stats_jump.ticks >= 18000) return true;  // Practice 5-min limit (0x4650)
    return false;
}

uint8_t SaveState::have_ammo(int weapon_id, int mode) const {
    if (weapon_id < 0 || weapon_id > 13) return 0;
    if (weapon_id == WPN_STANDARD || weapon_id == WPN_DEFAULT13) return 1;
    uint8_t count = ammo[static_cast<size_t>(weapon_id - 1)];
    if (mode != 1) return count;
    return count != 0 ? count : 1;
}

void SaveState::add_ammo(int weapon_id) {
    if (weapon_id < 1 || weapon_id > 12) return;
    uint8_t& c = ammo[static_cast<size_t>(weapon_id - 1)];
    if (c < 255) ++c;
}

void SaveState::use_ammo(int weapon_id, int mode) {
    // 0x01ca14 UseAmmo: only weapons > 5 are consumable (fn_02a000)
    if (!weapon_is_consumable(weapon_id) || mode == 1) return;
    uint8_t& c = ammo[static_cast<size_t>(weapon_id - 1)];
    if (c > 0) --c;
    if (c != 0) return;

    // Clear the depleted weapon out of whichever HUD slot holds it
    if (slot_weapon(2) == weapon_id) {
        set_slot_weapon(2, WPN_DEFAULT13);
    } else if (slot_weapon(1) == weapon_id) {
        set_slot_weapon(1, WPN_STANDARD);
    } else if (slot_weapon(0) == weapon_id) {
        set_slot_weapon(0, WPN_STANDARD);
    }
}

int SaveState::next_weapon(int current, int dir, int mode) const {
    // 0x01c828 NextWeapon
    int w = current;
    if (dir < 0 && w == 0) w = 14;
    else if (dir > 0 && w == 13) w = -1;
    for (int guard = 0; guard < 16; ++guard) {
        w += (dir >= 0 ? 1 : -1);
        if (w > 13 || w < 0) return WPN_STANDARD;
        if (w == 0) return WPN_STANDARD;
        if (have_ammo(w, mode) != 0) return w;
    }
    return WPN_STANDARD;
}

void SaveState::mark_rank_in_use(int r) {
    int bo = 0;
    uint8_t mask = 0;
    if (rank_to_bitmap_pos(r, bo, mask)) in_use[static_cast<size_t>(bo)] |= mask;
}

void SaveState::clear_rank_in_use(int r) {
    int bo = 0;
    uint8_t mask = 0;
    if (rank_to_bitmap_pos(r, bo, mask)) in_use[static_cast<size_t>(bo)] &= static_cast<uint8_t>(~mask);
}

void SaveState::mark_rank_crashed(int r) {
    int bo = 0;
    uint8_t mask = 0;
    if (rank_to_bitmap_pos(r, bo, mask)) crashed[static_cast<size_t>(bo)] |= mask;
}

bool SaveState::is_rank_in_use(int r) const {
    int bo = 0;
    uint8_t mask = 0;
    if (!rank_to_bitmap_pos(r, bo, mask)) return false;
    return (in_use[static_cast<size_t>(bo)] & mask) != 0;
}

bool SaveState::is_rank_crashed(int r) const {
    int bo = 0;
    uint8_t mask = 0;
    if (!rank_to_bitmap_pos(r, bo, mask)) return false;
    return (crashed[static_cast<size_t>(bo)] & mask) != 0;
}

int SaveState::alloc_rank(int from_rank) {
    // 0x00aee4 AllocRank: returns highest-numbered (worst) uncrashed rank strictly below from_rank
    // (i.e. next better rank up the ladder), marks it in_use.
    if (from_rank < 2) return 1;
    if (from_rank < 13) return from_rank - 1;

    int start_tier = 0;
    for (int i = 0; i < 5; ++i) {
        if (kRankThresholds[static_cast<size_t>(i + 1)] <= from_rank) break;
        ++start_tier;
    }

    int last_crashed_below = 0;
    for (int t = start_tier; t < 5; ++t) {
        const auto& td = kTierDescs[static_cast<size_t>(t)];
        int r = td.high_rank;
        for (int b = td.size - 1; b >= 0; --b) {
            uint8_t cbyte = crashed[static_cast<size_t>(td.offset + b)];
            if (cbyte == 0xffu) {
                r -= 8;
                if (r < from_rank) last_crashed_below = r;
            } else {
                for (int bit = 0; bit < 8; ++bit) {
                    uint8_t m = static_cast<uint8_t>(1u << bit);
                    if ((cbyte & m) == 0) {
                        if (r < from_rank && r >= td.low_rank) {
                            in_use[static_cast<size_t>(td.offset + b)] |= m;
                            return r;
                        }
                    } else if (r < from_rank) {
                        last_crashed_below = r;
                    }
                    --r;
                }
            }
        }
    }
    return (last_crashed_below < from_rank && last_crashed_below > 0) ? last_crashed_below : 0;
}

int SaveState::alloc_mover_rank_for_tier(int cid) {
    if (cid == 0) return 255;
    if (cid >= 6 && cid <= 16) return 17 - cid;  // bosses 11..1
    if (cid < 1 || cid > 5) return 255;

    const auto& td = kTierDescs[static_cast<size_t>(cid - 1)];
    for (int r = td.high_rank; r >= td.low_rank; --r) {
        if (!is_rank_crashed(r) && !is_rank_in_use(r)) {
            mark_rank_in_use(r);
            return r;
        }
    }
    // Fallback to any rank in that tier's range
    return td.low_rank;
}

int SaveState::player_tier() const {
    // 0x008dc4 PlayerTier
    int32_t earned_sum = dmax + omax + amax;
    int stat_tier = 0;
    for (int i = 0; i < 5; ++i) {
        if (earned_sum <= (stat_thresholds[static_cast<size_t>(i)] << 16)) break;
        ++stat_tier;
    }

    int r = rank();
    int rank_tier = 0;
    for (int i = 0; i < 5; ++i) {
        if (kRankThresholds[static_cast<size_t>(i + 1)] < r) break;
        ++rank_tier;
    }

    // round((3 * rank_tier + stat_tier) / 4), clamped to 1..5
    int combined = (((rank_tier * 0x30000 + stat_tier * 0x10000) >> 2) + 0x8000) >> 16;
    return std::clamp(combined, 1, 5);
}

bool SaveState::choose_shape_cache(Rand3DO& rng, int current[2], int next_out[2]) const {
    // 0x009138 RithmShapeCache
    bool any_alive = false;
    for (int i = 0; i < 5; ++i) {
        if (alive[static_cast<size_t>(i)] > 0) {
            any_alive = true;
            break;
        }
    }
    if (!any_alive) return false;

    int cur0 = current[0];
    int cur1 = current[1];
    if (cur1 < cur0) std::swap(cur0, cur1);

    int tier = player_tier();
    int total_higher = static_cast<int>(stats_jump.higher_crashes) + static_cast<int>(stats_total.higher_crashes);
    uint32_t roll = rng.bits(4);
    bool want_non_goner = (roll > static_cast<uint32_t>(12 - tier));

    auto pick_alive_near_tier = [&](int prefer_high) -> int {
        int target = std::clamp(tier + (prefer_high ? 0 : -1), 1, 5);
        for (int d_off = 0; d_off < 5; ++d_off) {
            for (int sign : {0, -1, 1}) {
                int cand = target + sign * d_off;
                if (cand >= 1 && cand <= 5 && alive[static_cast<size_t>(cand - 1)] > 0) {
                    return cand;
                }
            }
        }
        return -1;
    };

    int s0 = cur0;
    int s1 = pick_alive_near_tier(1);
    if (s1 < 1) s1 = cur1;
    if (total_higher > 4 && (cur0 != 0 || want_non_goner)) {
        if (!want_non_goner) {
            s0 = 0;
        } else {
            int cand = pick_alive_near_tier(0);
            if (cand > 0 && cand != s1) s0 = cand;
        }
    }

    next_out[0] = s0;
    next_out[1] = s1;
    return (next_out[0] != current[0] || next_out[1] != current[1]);
}

bool SaveState::credit_crash(int victim_rank, int victim_cid, bool killed_by_player) {
    // 0x00211c CreditCrash / 0x00b4d8 CrashMover
    int cur_rank = rank();
    if (cur_rank == 0) cur_rank = 255;

    bool ranked_up = false;
    if (victim_cid > 0 && victim_rank < cur_rank) {
        // Victim ranked higher (smaller rank number) than player!
        if (killed_by_player) {
            ++stats_jump.higher_crashes;
        }
        int new_rank = alloc_rank(cur_rank);
        if (new_rank == 0) {
            dmax += 0x4000;
            omax += 0x4000;
            amax += 0x4000;
        } else {
            for (int r = new_rank; r < cur_rank; ++r) {
                dmax += 0x4000;
                omax += 0x4000;
                amax += 0x4000;
            }
            clear_rank_in_use(cur_rank);
            set_rank(static_cast<uint8_t>(new_rank));
            ranked_up = true;
        }
        if (victim_cid >= 6 && victim_cid <= 14) {
            clear_lieutenant_alive(victim_cid);
        }
    } else {
        // Lower crash (bigger rank number or Goner)
        if (killed_by_player) {
            ++stats_jump.lower_crashes;
        }
        dmax += 0x400;
        omax += 0x400;
        amax += 0x400;
    }

    clamp_earned();
    return ranked_up;
}

bool SaveState::collect_huffman(int victim_cid, int victim_rank, int goner_doa_kind) {
    // 0x00cb58 Huffman
    if (victim_cid < 0 || victim_cid >= 16) return false;

    const auto& rw = kHuffmanRewards[static_cast<size_t>(victim_cid)];
    dmax += rw.d;
    omax += rw.o;
    amax += rw.a;

    if (victim_cid == 0) {
        if (goner_doa_kind == 1) amax += 0x800;
        else if (goner_doa_kind == 2) omax += 0x800;
        else if (goner_doa_kind == 3) dmax += 0x800;
    }
    clamp_earned();

    ++stats_jump.huffmans;

    if (victim_cid >= 1 && victim_cid <= 5) {
        int32_t& pop = alive[static_cast<size_t>(victim_cid - 1)];
        if (pop > 0) --pop;

        int cur_rank = rank();
        if (cur_rank < victim_rank) {
            mark_rank_crashed(victim_rank);
        } else {
            mark_rank_crashed(cur_rank);
        }
    }
    return true;
}

void SaveState::fold_end_of_jump(uint32_t crash_mask, Rand3DO& rng) {
    // launchme verb 0x10 (0x000a68)
    stats_total.ticks += stats_jump.ticks;
    stats_total.lost_or_jumps += 1;
    stats_total.offense_spent += stats_jump.offense_spent;
    stats_total.damage_dealt += stats_jump.damage_dealt;
    stats_total.damage_taken += stats_jump.damage_taken;
    stats_total.lower_crashes += stats_jump.lower_crashes;
    stats_total.higher_crashes = static_cast<uint16_t>(stats_total.higher_crashes + stats_jump.higher_crashes);
    stats_total.huffmans = static_cast<uint16_t>(stats_total.huffmans + stats_jump.huffmans);
    stats_jump.lost_or_jumps = 0;

    if (d <= 0) {
        if (crash_mask & (1u << 0)) dmax -= 0x10000;
        if (crash_mask & (1u << 1)) omax -= 0x10000;
        if (crash_mask & (1u << 2)) amax -= 0x10000;
        if (crash_mask & (1u << 3)) dmax -= (dmax >> 3);
        if (crash_mask & (1u << 4)) omax -= (omax >> 3);
        if (crash_mask & (1u << 5)) amax -= (amax >> 3);
        clamp_earned();

        int total_ammo = 0;
        for (uint8_t c : ammo) total_ammo += c;
        if (total_ammo > 3) {
            int s1 = slot_weapon(0);
            int s3 = slot_weapon(2);
            for (int tries = 0; tries < total_ammo * 2; ++tries) {
                if (rng.below(100) >= 75) continue;
                int wid = 1 + static_cast<int>(rng.below(12));
                if (wid <= 5 && wid != s1 && wid != s3) continue;
                if (ammo[static_cast<size_t>(wid - 1)] > 0) {
                    --ammo[static_cast<size_t>(wid - 1)];
                    stats_jump.lost_or_jumps = wid;
                    break;
                }
            }
        }
    }
}

void SaveState::serialize(uint8_t out[512]) const {
    std::memset(out, 0, 512);
    put_be32(out + 0x000, static_cast<uint32_t>(d));
    put_be32(out + 0x004, static_cast<uint32_t>(o));
    put_be32(out + 0x008, static_cast<uint32_t>(a));
    put_be32(out + 0x00c, static_cast<uint32_t>(dmax));
    put_be32(out + 0x010, static_cast<uint32_t>(omax));
    put_be32(out + 0x014, static_cast<uint32_t>(amax));
    put_be32(out + 0x018, static_cast<uint32_t>(jump_base_d));
    put_be32(out + 0x01c, static_cast<uint32_t>(jump_base_o));
    put_be32(out + 0x020, static_cast<uint32_t>(jump_base_a));

    auto write_stats = [&](size_t off, const JumpStats& st) {
        put_be32(out + off + 0x00, static_cast<uint32_t>(st.ticks));
        put_be32(out + off + 0x04, static_cast<uint32_t>(st.lost_or_jumps));
        put_be32(out + off + 0x08, static_cast<uint32_t>(st.offense_spent));
        put_be32(out + off + 0x0c, static_cast<uint32_t>(st.damage_dealt));
        put_be32(out + off + 0x10, static_cast<uint32_t>(st.damage_taken));
        put_be32(out + off + 0x14, static_cast<uint32_t>(st.lower_crashes));
        put_be16(out + off + 0x18, st.higher_crashes);
        put_be16(out + off + 0x1a, st.huffmans);
    };
    write_stats(0x024, stats_jump);
    write_stats(0x040, stats_total);

    std::memcpy(out + 0x05c, interludes.data(), interludes.size());
    put_be32(out + 0x08c, state);
    std::memcpy(out + 0x090, ammo.data(), ammo.size());
    put_be32(out + 0x09c, flags);
    for (size_t i = 0; i < 5; ++i) {
        put_be32(out + 0x0a0 + i * 4, static_cast<uint32_t>(alive[i]));
    }
    std::memcpy(out + 0x0b4, crashed.data(), crashed.size());
    std::memcpy(out + 0x0d3, in_use.data(), in_use.size());
    for (size_t i = 0; i < 64; ++i) {
        put_be32(out + 0x0f4 + i * 4, pickups[i]);
    }
    put_be32(out + 0x1f4, static_cast<uint32_t>(saved_x));
    put_be32(out + 0x1f8, static_cast<uint32_t>(saved_y));
    put_be32(out + 0x1fc, static_cast<uint32_t>(saved_facing));
}

void SaveState::deserialize(const uint8_t in[512]) {
    d = static_cast<int32_t>(get_be32(in + 0x000));
    o = static_cast<int32_t>(get_be32(in + 0x004));
    a = static_cast<int32_t>(get_be32(in + 0x008));
    dmax = static_cast<int32_t>(get_be32(in + 0x00c));
    omax = static_cast<int32_t>(get_be32(in + 0x010));
    amax = static_cast<int32_t>(get_be32(in + 0x014));
    jump_base_d = static_cast<int32_t>(get_be32(in + 0x018));
    jump_base_o = static_cast<int32_t>(get_be32(in + 0x01c));
    jump_base_a = static_cast<int32_t>(get_be32(in + 0x020));

    auto read_stats = [&](size_t off, JumpStats& st) {
        st.ticks = static_cast<int32_t>(get_be32(in + off + 0x00));
        st.lost_or_jumps = static_cast<int32_t>(get_be32(in + off + 0x04));
        st.offense_spent = static_cast<int32_t>(get_be32(in + off + 0x08));
        st.damage_dealt = static_cast<int32_t>(get_be32(in + off + 0x0c));
        st.damage_taken = static_cast<int32_t>(get_be32(in + off + 0x10));
        st.lower_crashes = static_cast<int32_t>(get_be32(in + off + 0x14));
        st.higher_crashes = get_be16(in + off + 0x18);
        st.huffmans = get_be16(in + off + 0x1a);
    };
    read_stats(0x024, stats_jump);
    read_stats(0x040, stats_total);

    std::memcpy(interludes.data(), in + 0x05c, interludes.size());
    state = get_be32(in + 0x08c);
    std::memcpy(ammo.data(), in + 0x090, ammo.size());
    flags = get_be32(in + 0x09c);
    for (size_t i = 0; i < 5; ++i) {
        alive[i] = static_cast<int32_t>(get_be32(in + 0x0a0 + i * 4));
    }
    std::memcpy(crashed.data(), in + 0x0b4, crashed.size());
    std::memcpy(in_use.data(), in + 0x0d3, in_use.size());
    for (size_t i = 0; i < 64; ++i) {
        pickups[i] = get_be32(in + 0x0f4 + i * 4);
    }
    saved_x = static_cast<int32_t>(get_be32(in + 0x1f4));
    saved_y = static_cast<int32_t>(get_be32(in + 0x1f8));
    saved_facing = static_cast<int32_t>(get_be32(in + 0x1fc));
}

}  // namespace im
