#pragma once

#include "assets/b3d_loader.h"
#include "assets/radar_maps.h"

#include <array>
#include <cstdint>

namespace im {

enum WeaponId : int {
    WPN_STANDARD  = 0,
    WPN_BOOMERANG = 1,
    WPN_HEX       = 2,
    WPN_NUKE      = 3,
    WPN_STUNYA    = 4,
    WPN_PUSHYA    = 5,
    WPN_ICE       = 6,
    WPN_OFA       = 7,
    WPN_SWITCHYA  = 8,
    WPN_ANNABALLS = 9,
    WPN_ASHFLAY   = 10,
    WPN_CHAFF     = 11,
    WPN_PEMS      = 12,
    WPN_DEFAULT13 = 13,
};

struct JumpStats {
    int32_t ticks = 0;           // +0x00 Time in Combat (60 Hz ticks)
    int32_t lost_or_jumps = 0;   // +0x04 per-jump: weapon id lost on crash; total: Total Jumps
    int32_t offense_spent = 0;   // +0x08 Offense Used (16.16)
    int32_t damage_dealt = 0;    // +0x0c Damage Given (16.16)
    int32_t damage_taken = 0;    // +0x10 Damage Taken (16.16)
    int32_t lower_crashes = 0;   // +0x14 Lower Crashes
    uint16_t higher_crashes = 0; // +0x18 Higher Crashes
    uint16_t huffmans = 0;       // +0x1a Huffmans collected
};

// Full 512-byte Immercenary game state block (0x089d40 in `p`, 0x06ea04 in `p1e`).
// Matches docs/18-the-save-game.md offset-for-offset with big-endian serialization.
class SaveState {
public:
    static constexpr int32_t kMaxStatF16 = 0x800000;      // 128.0 in 16.16
    static constexpr uint32_t kUnsetPosSentinel = 0x12345678u;
    static constexpr int kPickupCount = 64;
    static constexpr int kWeaponCount = 12;
    static constexpr int32_t kPickupBiasX = 1948;
    static constexpr int32_t kPickupBiasY = 1483;

    // Five tier upper thresholds + boss floor from 0x0082a4: {255, 131, 67, 35, 19, 11}
    static constexpr std::array<int, 6> kRankThresholds = {255, 131, 67, 35, 19, 11};
    // Default stat thresholds from PerfectMovers.B3D (bytes +0x1c..+0x1e summed per tier)
    static constexpr std::array<int, 5> kDefaultStatThresholds = {26, 62, 114, 174, 230};
    // Default initial populations (PerfectMovers.B3D byte +0x1f for cid 1..5)
    static constexpr std::array<int32_t, 5> kDefaultPopulations = {123, 64, 32, 16, 8};

    // Exact 16 x 3 Huffman reward table from `p` (0x00ce94..0x00cf54, 16.16 fixed point)
    struct DoaReward {
        int32_t d, o, a;
    };
    static const std::array<DoaReward, 16>& huffman_rewards();

    static const char* weapon_name(int weapon_id);
    static const char* weapon_article_name(int weapon_id);
    static bool weapon_is_consumable(int weapon_id) { return weapon_id > 5 && weapon_id <= 12; }

    // 0x01c5b0 NewGame
    void init_new_game(const MoversB3D* movers_b3d, Rand3DO& rng, const RadarMaps* radar = nullptr,
                       int32_t min_x = -1948, int32_t max_x = 2146,
                       int32_t min_y = -1483, int32_t max_y = 2611, int mode = 0);

    // 0x01c45c EnterPerfect (heals D/O/A to earned max if entering fresh or practice/god mode)
    void enter_perfect(int mode = 0);

    // 0x01c764 GameTick: advances ticks, drains/refills Agility from |speed_f16| >> 9.
    // Returns true on game over (D <= 0, or practice mode ticks >= 18000).
    bool game_tick(int32_t& speed_f16, int ticks_delta = 1, int mode = 0);

    // Weapon inventory (0x01cab8, 0x01c9fc, 0x01ca14, 0x01c828)
    uint8_t have_ammo(int weapon_id, int mode = 0) const;
    void add_ammo(int weapon_id);
    void use_ammo(int weapon_id, int mode = 0);
    int next_weapon(int current, int dir = 1, int mode = 0) const;

    // HUD state word (+0x8c) accessors
    uint8_t rank() const { return static_cast<uint8_t>((state >> 24) & 0xffu); }
    void set_rank(uint8_t r) { state = (state & 0x00ffffffu) | (static_cast<uint32_t>(r) << 24); }

    bool fire_side_left() const { return (state & 0x00800000u) != 0; }
    void set_fire_side_left(bool left) {
        if (left) state |= 0x00800000u;
        else state &= ~0x00800000u;
    }

    int slot_weapon(int slot_idx) const;        // slot_idx in 0..2 (slot1, slot2, slot3)
    void set_slot_weapon(int slot_idx, int weapon_id);

    bool music_on() const { return (state & 0x00000200u) != 0; }
    void toggle_music() { state ^= 0x00000200u; }

    int message_verbosity() const { return static_cast<int>((state >> 7) & 3u); }
    void cycle_message_verbosity() {
        uint32_t v = ((state >> 7) + 1u) & 3u;
        state = (state & ~0x180u) | (v << 7);
    }

    uint8_t ending_id() const { return static_cast<uint8_t>(state & 0x7fu); }
    void set_ending_id(uint8_t e) { state = (state & ~0x7fu) | (e & 0x7fu); }

    // Weapon discovered flag in +0x9c (bit 11 + weapon_id)
    bool has_discovered_weapon(int weapon_id) const {
        if (weapon_id < 1 || weapon_id > 12) return false;
        return (flags & (1u << (weapon_id + 11))) != 0;
    }
    void mark_discovered_weapon(int weapon_id) {
        if (weapon_id >= 1 && weapon_id <= 12) flags |= (1u << (weapon_id + 11));
    }

    // Lieutenant alive flag in +0x9c (bits 3..11 for mover cid 6..14)
    bool is_lieutenant_alive(int cid) const {
        if (cid < 6 || cid > 14) return false;
        return (flags & (1u << (cid - 3))) != 0;
    }
    void clear_lieutenant_alive(int cid) {
        if (cid >= 6 && cid <= 14) flags &= ~(1u << (cid - 3));
    }

    // Rank bitmap operations (0x00b278, 0x00b3a8, 0x00aee4)
    void mark_rank_in_use(int r);
    void clear_rank_in_use(int r);
    void mark_rank_crashed(int r);
    bool is_rank_in_use(int r) const;
    bool is_rank_crashed(int r) const;
    int alloc_rank(int from_rank);
    int alloc_mover_rank_for_tier(int cid);

    // Difficulty tier 1..5 (PlayerTier 0x008dc4)
    int player_tier() const;

    // Shape cache selection (RithmShapeCache 0x009138)
    bool choose_shape_cache(Rand3DO& rng, int current[2], int next_out[2]) const;

    // Crash & Huffman progression (CreditCrash 0x00211c, CrashMover 0x00b4d8, Huffman 0x00cb58)
    // Returns true if the player ranked up.
    bool credit_crash(int victim_rank, int victim_cid, bool killed_by_player);
    // Collect a crashed rithm's Huffman static. Returns true if collected.
    bool collect_huffman(int victim_cid, int victim_rank, int goner_doa_kind = 0);

    // Pickup slot helpers (PackPickup 0x042f40, TakePickup 0x0438c8)
    static uint32_t pack_pickup_word(int weapon_id, int wx, int wy, bool present, bool taken_this_visit);
    static void unpack_pickup_word(uint32_t word, int& weapon_id, int& wx, int& wy,
                                   bool& present, bool& taken_this_visit);

    // Shell verb 0x10: fold jump stats into total stats and apply crash penalties if D <= 0
    void fold_end_of_jump(uint32_t crash_mask, Rand3DO& rng);

    // Exact 512-byte big-endian serialization (verbatim 3DO NVRAM format)
    void serialize(uint8_t out[512]) const;
    void deserialize(const uint8_t in[512]);

    // Convenience float accessors
    float d_float() const { return static_cast<float>(d) / 65536.0f; }
    float o_float() const { return static_cast<float>(o) / 65536.0f; }
    float a_float() const { return static_cast<float>(a) / 65536.0f; }
    float dmax_float() const { return static_cast<float>(dmax) / 65536.0f; }
    float omax_float() const { return static_cast<float>(omax) / 65536.0f; }
    float amax_float() const { return static_cast<float>(amax) / 65536.0f; }

    // Live 512-byte state fields
    int32_t d = 0x80000;
    int32_t o = 0x80000;
    int32_t a = 0xc0000;
    int32_t dmax = 0x80000;
    int32_t omax = 0x80000;
    int32_t amax = 0xc0000;
    int32_t jump_base_d = 0x80000;
    int32_t jump_base_o = 0x80000;
    int32_t jump_base_a = 0xc0000;

    JumpStats stats_jump{};
    JumpStats stats_total{};
    std::array<uint8_t, 38> interludes{};

    uint32_t state = 0xff768200u;     // rank=255, slot3=13, slot2=10, slot1=9, music=1
    std::array<uint8_t, 12> ammo{};   // ids 1..12
    uint32_t flags = 0xff8u;          // bits 3-11 lieutenants, bits 12-23 weapons held
    std::array<int32_t, 5> alive = kDefaultPopulations;
    std::array<uint8_t, 31> crashed{};
    std::array<uint8_t, 31> in_use{};
    std::array<uint32_t, 64> pickups{};

    int32_t saved_x = static_cast<int32_t>(kUnsetPosSentinel);
    int32_t saved_y = 0;
    int32_t saved_facing = 0;

    // Stat thresholds read from PerfectMovers.B3D (used by PlayerTier 0x008dc4)
    std::array<int, 5> stat_thresholds = kDefaultStatThresholds;

private:
    static bool rank_to_bitmap_pos(int r, int& out_byte_off, uint8_t& out_mask);
    void clamp_earned();
};

}  // namespace im
