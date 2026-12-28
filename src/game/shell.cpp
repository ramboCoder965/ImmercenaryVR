#include "game/shell.h"
#include "core/log.h"

#include <algorithm>
#include <cstdio>
#include <fstream>

namespace im {

namespace {

constexpr const char* kFilmTable[GameShell::kFilmCount] = {
    "RavensPlea.strm",  // 0
    "Opening.strm",     // 1
    "I01.strm",         // 2
    "I02.strm",         // 3
    "I40.strm",         // 4
    "I03.strm",         // 5
    "I04.strm",         // 6
    "I17.strm",         // 7
    "I18.strm",         // 8
    "I19.strm",         // 9
    "I39.strm",         // 10
    "I20.strm",         // 11
    "I41.strm",         // 12
    "I25.strm",         // 13
    "I26.strm",         // 14
    "I21.strm",         // 15
    "I05.strm",         // 16 (cut from retail disc)
    "I06.strm",         // 17 (cut)
    "I07.strm",         // 18 (cut)
    "I08.strm",         // 19 (cut)
    "I09.strm",         // 20 (cut)
    "I10.strm",         // 21 (cut)
    "I11.strm",         // 22 (cut)
    "I12.strm",         // 23 (cut)
    "I13.strm",         // 24 (cut)
    "I14.strm",         // 25
    "I15.strm",         // 26
    "I16.strm",         // 27
    "I23.strm",         // 28
    "I27.strm",         // 29
    "I28.strm",         // 30
    "I29.strm",         // 31
    "I30.strm",         // 32
    "I32.strm",         // 33
    "I33.strm",         // 34
    "I35.strm",         // 35 (triggers Raven in DOAsys Spire when == 1!)
    "I36.strm",         // 36
    "I37.strm",         // 37
    "GameWin.strm",     // 38
    "DeathScene.strm",  // 39
};

}  // namespace

const char* GameShell::film_filename(int film_index) {
    if (film_index < 0 || film_index >= kFilmCount) return "";
    return kFilmTable[film_index];
}

std::string GameShell::film_vfs_path(int film_index) {
    const char* name = film_filename(film_index);
    if (!name || !name[0]) return {};
    return std::string("Perfect/Film/") + name;
}

bool GameShell::film_exists_on_retail_disc(int film_index) {
    if (film_index < 0 || film_index >= kFilmCount) return false;
    return !(film_index >= 16 && film_index <= 24);
}

int GameShell::compute_effectiveness(const JumpStats& st) {
    // 0x001c20 / 0x001560: clamp(0, 100, 100 * (DamageGiven - DamageTaken) / (4 * OffenseUsed))
    int64_t denom = static_cast<int64_t>(st.offense_spent) * 4;
    if (denom <= 0) return 0;
    int64_t num = static_cast<int64_t>(st.damage_dealt - st.damage_taken) * 100;
    int eff = static_cast<int>(num / denom);
    return std::clamp(eff, 0, 100);
}

int GameShell::count_dead_lieutenants(uint32_t flags) {
    // 0x00126c: count clear bits in bits 3..11 (9 lieutenants)
    int dead = 0;
    for (int bit = 3; bit <= 11; ++bit) {
        if ((flags & (1u << bit)) == 0) ++dead;
    }
    return dead;
}

int GameShell::choose_next_interlude(SaveState& save, Rand3DO& rng) {
    // Exact 18-arm + random-pool logic from CinepakSubroutine 0x0012a0 (docs/17-the-front-end.md)
    int dead_lt = count_dead_lieutenants(save.flags);
    int total_ticks = save.stats_jump.ticks + save.stats_total.ticks;
    int total_huffmans = static_cast<int>(save.stats_jump.huffmans) + static_cast<int>(save.stats_total.huffmans);
    auto played = [&](int idx) -> uint8_t {
        return (idx >= 0 && idx < 38) ? save.interludes[static_cast<size_t>(idx)] : 255;
    };

    int chosen = -1;

    // 1. First lieutenant dead -> I23 (28)
    if (dead_lt >= 1 && played(28) == 0) {
        chosen = 28;
    }
    // 2-3. First and second interludes ever -> I01 (2), I02 (3)
    else if (played(2) == 0) {
        chosen = 2;
    } else if (played(3) == 0) {
        chosen = 3;
    }
    // 4. Earned Defense still under 3.0 -> I21 (15)
    else if (save.dmax < 0x30000 && played(15) == 0) {
        chosen = 15;
    }
    // 5-7. All three of D/O/A past 32.0, 64.0, 96.0 -> I14 (25), I15 (26), I16 (27)
    else if (save.dmax >= 0x200000 && save.omax >= 0x200000 && save.amax >= 0x200000 && played(25) == 0) {
        chosen = 25;
    } else if (save.dmax >= 0x400000 && save.omax >= 0x400000 && save.amax >= 0x400000 && played(26) == 0) {
        chosen = 26;
    } else if (save.dmax >= 0x600000 && save.omax >= 0x600000 && save.amax >= 0x600000 && played(27) == 0) {
        chosen = 27;
    }
    // 8. Two minutes played (7200 ticks), or 1-in-10 chance -> I27 (29)
    else if ((total_ticks >= 7200 || rng.below(10) == 0) && played(29) == 0) {
        chosen = 29;
    }
    // 9. Five minutes played (18000 ticks) and 0 huffmans -> I28 (30)
    else if (total_ticks >= 18000 && total_huffmans == 0 && played(30) == 0) {
        chosen = 30;
    }
    // 10. First huffman -> I29 (31)
    else if (total_huffmans >= 1 && played(31) == 0) {
        chosen = 31;
    }
    // 11. > 20 huffmans, or 10 minutes (36000 ticks) and >= 1 huffman -> I30 (32)
    else if ((total_huffmans > 20 || (total_ticks >= 36000 && total_huffmans >= 1)) && played(32) == 0) {
        chosen = 32;
    }
    // 12-14. Lieutenant milestones: >6 -> I35 (35), >=1 -> I32 (33), >4 -> I33 (34)
    else if (dead_lt > 6 && played(35) == 0) {
        chosen = 35;
    } else if (dead_lt >= 1 && played(33) == 0) {
        chosen = 33;
    } else if (dead_lt > 4 && played(34) == 0) {
        chosen = 34;
    }
    // 15-16. One lieutenant left (8 dead) -> I36 (36); all nine dead -> I37 (37)
    else if (dead_lt >= 8 && played(36) == 0) {
        chosen = 36;
    } else if (dead_lt >= 9 && played(37) == 0) {
        chosen = 37;
    }

    // 17-18. Post-crash performance interludes (only if D <= 0) and random pool 4..12
    if (chosen < 0) {
        uint8_t min_pool = 255;
        for (int i = 4; i <= 12; ++i) {
            min_pool = std::min(min_pool, played(i));
        }
        if (save.d <= 0) {
            int eff_jump = compute_effectiveness(save.stats_jump);
            int eff_total = compute_effectiveness(save.stats_total);
            if ((save.dmax - save.jump_base_d) > 0x30000 && played(13) <= min_pool) {
                chosen = 13;  // I25
            } else if (eff_jump >= eff_total + 15 && played(14) <= min_pool) {
                chosen = 14;  // I26
            }
        }
        if (chosen < 0) {
            for (int tries = 0; tries < 64; ++tries) {
                int cand = 4 + static_cast<int>(rng.below(9));
                if (played(cand) <= min_pool) {
                    chosen = cand;
                    break;
                }
            }
            if (chosen < 0) chosen = 4;
        }
    }

    if (chosen >= 0 && chosen < 38) {
        if (save.interludes[static_cast<size_t>(chosen)] < 255) {
            ++save.interludes[static_cast<size_t>(chosen)];
        }
    }
    return chosen;
}

void GameShell::begin_jump(SaveState& save) {
    // launchme verb 0x11 (0x000cd0)
    save.stats_jump = {};
    save.jump_base_d = save.dmax;
    save.jump_base_o = save.omax;
    save.jump_base_a = save.amax;
}

void GameShell::end_jump(SaveState& save, uint32_t crash_mask, Rand3DO& rng) {
    // launchme verb 0x10 (0x000a68)
    save.fold_end_of_jump(crash_mask, rng);
}

void GameShell::refresh_save_slots() {
    for (int i = 0; i < kSaveSlotCount; ++i) {
        auto& s = slots_[static_cast<size_t>(i)];
        s.slot = i + 1;
        s.occupied = false;
        s.rank = 255;
        s.label = "empty";
        s.path.clear();
    }

    std::error_code ec;
    if (!std::filesystem::exists(save_dir_, ec)) return;

    for (const auto& entry : std::filesystem::directory_iterator(save_dir_, ec)) {
        if (!entry.is_regular_file()) continue;
        std::string fn = entry.path().filename().string();
        int slot_num = 0;
        int rank_num = 255;
        if (std::sscanf(fn.c_str(), "Immerce  %d (%d)", &slot_num, &rank_num) == 2 ||
            std::sscanf(fn.c_str(), "Immerce_%d_%d.sav", &slot_num, &rank_num) == 2) {
            if (slot_num >= 1 && slot_num <= kSaveSlotCount) {
                auto& s = slots_[static_cast<size_t>(slot_num - 1)];
                s.occupied = true;
                s.rank = static_cast<uint8_t>(std::clamp(rank_num, 0, 255));
                s.path = entry.path();
                char lbl[48];
                std::snprintf(lbl, sizeof(lbl), "Mission %d (%u)", slot_num, static_cast<unsigned>(s.rank));
                s.label = lbl;
            }
        }
    }
}

bool GameShell::any_save_exists() const {
    for (const auto& s : slots_) {
        if (s.occupied) return true;
    }
    return false;
}

bool GameShell::save_to_slot(int slot_1_to_8, const SaveState& save) {
    if (slot_1_to_8 < 1 || slot_1_to_8 > kSaveSlotCount) return false;
    std::error_code ec;
    std::filesystem::create_directories(save_dir_, ec);

    // Remove any previous file for this slot number (rank might have changed)
    refresh_save_slots();
    const auto& prev = slots_[static_cast<size_t>(slot_1_to_8 - 1)];
    if (prev.occupied && !prev.path.empty()) {
        std::filesystem::remove(prev.path, ec);
    }

    char fname[64];
    std::snprintf(fname, sizeof(fname), "Immerce  %d (%u)",
                  slot_1_to_8, static_cast<unsigned>(save.rank()));
    std::filesystem::path dst = save_dir_ / fname;
    std::filesystem::path tmp = save_dir_ / (std::string(fname) + ".tmp");

    uint8_t raw[512];
    save.serialize(raw);
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            IM_LOGE("GameShell: failed to write save file %s", tmp.string().c_str());
            return false;
        }
        f.write(reinterpret_cast<const char*>(raw), 512);
        if (!f.good()) {
            IM_LOGE("GameShell: write error saving %s", tmp.string().c_str());
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, dst, ec);
    if (ec) {
        IM_LOGE("GameShell: atomic rename failed for %s: %s", dst.string().c_str(), ec.message().c_str());
        std::filesystem::remove(tmp, ec);
        return false;
    }
    refresh_save_slots();
    IM_LOGI("GameShell: saved slot %d (%s)", slot_1_to_8, dst.string().c_str());
    return true;
}

bool GameShell::load_from_slot(int slot_1_to_8, SaveState& out_save) {
    if (slot_1_to_8 < 1 || slot_1_to_8 > kSaveSlotCount) return false;
    refresh_save_slots();
    const auto& s = slots_[static_cast<size_t>(slot_1_to_8 - 1)];
    if (!s.occupied || s.path.empty()) return false;

    std::ifstream f(s.path, std::ios::binary);
    if (!f) return false;
    uint8_t raw[512];
    f.read(reinterpret_cast<char*>(raw), 512);
    if (f.gcount() != 512) return false;
    out_save.deserialize(raw);
    IM_LOGI("GameShell: loaded slot %d (rank=%u)", slot_1_to_8, static_cast<unsigned>(out_save.rank()));
    return true;
}

}  // namespace im
