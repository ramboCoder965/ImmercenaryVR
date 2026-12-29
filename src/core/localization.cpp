#include "core/localization.h"

#include <algorithm>
#include <cctype>

namespace im {

namespace {

std::string to_upper_ascii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

}  // namespace

Localization::Localization() {
    // ── English overrides (also ready for JP disc -> English translation) ──
    en_overrides_["menu.new_jump"] = "NEW JUMP";
    en_overrides_["menu.resume"] = "RESUME";
    en_overrides_["menu.save"] = "SAVE...";
    en_overrides_["menu.load"] = "LOAD...";
    en_overrides_["menu.practice"] = "PRACTICE";
    en_overrides_["menu.boss_rush"] = "BOSS RUSH / ARENA...";
    en_overrides_["menu.settings"] = "SETTINGS / VR...";
    en_overrides_["menu.fps_120"] = "FPS MODE: 120 HZ";
    en_overrides_["menu.fps_std"] = "FPS MODE: 90/STD";
    en_overrides_["menu.hint"] = "UP/DOWN SELECT   ENTER/A CONFIRM   F WATCH INTRO";
    en_overrides_["saveload.save_title"] = "SAVE MISSION SLOT";
    en_overrides_["saveload.load_title"] = "LOAD MISSION SLOT";
    en_overrides_["saveload.hint"] = "ENTER CONFIRM   ESC BACK";
    en_overrides_["settings.title"] = "VR & VISUAL SETTINGS";
    en_overrides_["settings.hint"] = "ENTER/A TOGGLE   ESC/B SAVE & BACK";
    en_overrides_["bossrush.title"] = "BOSS RUSH / ARENA SELECT";
    en_overrides_["bossrush.hint"] = "UP/DOWN CHOOSE   ENTER/A FIGHT   ESC/B BACK";
    en_overrides_["film.skip"] = "SPACE / ESC SKIP";
    en_overrides_["stats.page1_hint"] = "PAGE 1/2   TAB/SPACE NEXT PAGE   ENTER CONTINUE";
    en_overrides_["stats.page2_hint"] = "PAGE 2/2   TAB/SPACE PREV PAGE   ENTER CONTINUE";
    en_overrides_["stats.combat_hdr"] = "COMBAT STATS          LAST JUMP    TOTAL";
    en_overrides_["stats.defense"] = "DEFENSE";
    en_overrides_["stats.offense"] = "OFFENSE";
    en_overrides_["stats.agility"] = "AGILITY";
    en_overrides_["stats.eff"] = "EFFECTIVENESS %";
    en_overrides_["stats.off_used"] = "OFFENSE USED";
    en_overrides_["stats.dmg_given"] = "DAMAGE GIVEN";
    en_overrides_["stats.dmg_taken"] = "DAMAGE TAKEN";
    en_overrides_["stats.low_crash"] = "LOWER CRASHES";
    en_overrides_["stats.high_crash"] = "HIGHER CRASHES";
    en_overrides_["stats.tot_crash"] = "TOTAL CRASHES";
    en_overrides_["stats.huffmans"] = "HUFFMANS";
    en_overrides_["pause.title"] = "PAUSED";
    en_overrides_["pause.msg_all"] = "GIVE ALL MESSAGES";
    en_overrides_["pause.msg_info"] = "INFORMATION ONLY";
    en_overrides_["pause.msg_warn"] = "WARNINGS ONLY";
    en_overrides_["pause.msg_none"] = "GIVE NO MESSAGES";
    en_overrides_["pause.music_on"] = "MUSIC ON";
    en_overrides_["pause.music_off"] = "MUSIC OFF";
    en_overrides_["pause.return_lab"] = "RETURN TO LAB";
    en_overrides_["hud.chaff"] = "CHAFF ACTIVE";
    en_overrides_["hud.shld"] = "SHLD";
    en_overrides_["hud.clk"] = "CLK";
    en_overrides_["hud.inf"] = "INF";
    en_overrides_["doa.q0"] = "WHAT/WHO IS";
    en_overrides_["doa.q1"] = "WHERE IS";
    en_overrides_["doa.goodbye"] = "* GOODBYE";
    en_overrides_["doa.never_mind"] = "* NEVER MIND";
    en_overrides_["doa.select_rithm"] = "SELECT RITHM TO PLUG INTO:";
    en_overrides_["doa.exit_spire"] = "ESC: EXIT SPIRE TO CITY";
    en_overrides_["doa.healing"] = "DOASYS HEALING FIELD ACTIVE (+0.25 DOA/TICK)";
    en_overrides_["doa.link"] = "DOASYS LINK";

    // ── Full Japanese (日本語) Localization ──
    ja_overrides_["menu.new_jump"] = "ニュージャンプ";
    ja_overrides_["menu.resume"] = "ゲーム再開";
    ja_overrides_["menu.save"] = "セーブ...";
    ja_overrides_["menu.load"] = "ロード...";
    ja_overrides_["menu.practice"] = "プラクティス";
    ja_overrides_["menu.boss_rush"] = "ボスラッシュ / アリーナ...";
    ja_overrides_["menu.settings"] = "VR・グラフィック設定...";
    ja_overrides_["menu.fps_120"] = "FPSモード: 120 HZ";
    ja_overrides_["menu.fps_std"] = "FPSモード: 標準";
    ja_overrides_["menu.hint"] = "上下:選択  決定:ENTER/A  F:オープニング";
    ja_overrides_["saveload.save_title"] = "ミッション セーブ";
    ja_overrides_["saveload.load_title"] = "ミッション ロード";
    ja_overrides_["saveload.hint"] = "ENTER:決定   ESC:もどる";
    ja_overrides_["settings.title"] = "VR・システム設定";
    ja_overrides_["settings.hint"] = "決定:切替   ESC/B:保存して戻る";
    ja_overrides_["bossrush.title"] = "ボスラッシュ・アリーナ選択";
    ja_overrides_["bossrush.hint"] = "上下:選択  決定:バトル開始  ESC/B:戻る";
    ja_overrides_["film.skip"] = "SPACE / ESC スキップ";
    ja_overrides_["stats.page1_hint"] = "1/2  TAB/SPACE:次ページ  ENTER:続行";
    ja_overrides_["stats.page2_hint"] = "2/2  TAB/SPACE:前ページ  ENTER:続行";
    ja_overrides_["stats.combat_hdr"] = "戦闘記録          今回      累計";
    ja_overrides_["stats.defense"] = "防御力";
    ja_overrides_["stats.offense"] = "攻撃力";
    ja_overrides_["stats.agility"] = "機動力";
    ja_overrides_["stats.eff"] = "戦闘効率 %";
    ja_overrides_["stats.off_used"] = "消費オフェンス";
    ja_overrides_["stats.dmg_given"] = "与ダメージ";
    ja_overrides_["stats.dmg_taken"] = "被ダメージ";
    ja_overrides_["stats.low_crash"] = "下位撃破";
    ja_overrides_["stats.high_crash"] = "上位撃破";
    ja_overrides_["stats.tot_crash"] = "総撃破数";
    ja_overrides_["stats.huffmans"] = "ハフマン回収";
    ja_overrides_["pause.title"] = "ポーズ";
    ja_overrides_["pause.msg_all"] = "メッセージ: すべて表示";
    ja_overrides_["pause.msg_info"] = "メッセージ: 情報のみ";
    ja_overrides_["pause.msg_warn"] = "メッセージ: 警告のみ";
    ja_overrides_["pause.msg_none"] = "メッセージ: オフ";
    ja_overrides_["pause.music_on"] = "ミュージック: オン";
    ja_overrides_["pause.music_off"] = "ミュージック: オフ";
    ja_overrides_["pause.return_lab"] = "ラボへ帰還する";
    ja_overrides_["hud.chaff"] = "チャフ展開中";
    ja_overrides_["hud.shld"] = "無敵";
    ja_overrides_["hud.clk"] = "隠密";
    ja_overrides_["hud.inf"] = "無限";
    ja_overrides_["doa.q0"] = "何者・何？:";
    ja_overrides_["doa.q1"] = "場所は？:";
    ja_overrides_["doa.goodbye"] = "* さようなら";
    ja_overrides_["doa.never_mind"] = "* なんでもない";
    ja_overrides_["doa.select_rithm"] = "接続するリズムを選択:";
    ja_overrides_["doa.exit_spire"] = "ESC: シティへ戻る";
    ja_overrides_["doa.healing"] = "DOAsys 回復フィールド起動中 (+0.25 DOA)";
    ja_overrides_["doa.link"] = "DOAsys リンク";

    // DOAsys subject keywords -> Japanese
    ja_subjects_["PERFECT"] = "パーフェクト";
    ja_subjects_["PERFECT ONE"] = "パーフェクト・ワン";
    ja_subjects_["THE PERFECT ONE"] = "パーフェクト・ワン";
    ja_subjects_["DOASYS"] = "DOAsys";
    ja_subjects_["DOASYS SPIRE"] = "DOAsysスパイア";
    ja_subjects_["SPIRE"] = "スパイア";
    ja_subjects_["HUFFMAN"] = "ハフマン";
    ja_subjects_["RITHM"] = "リズム";
    ja_subjects_["RITHMS"] = "リズム";
    ja_subjects_["GONER"] = "ゴナー";
    ja_subjects_["DAVID"] = "デイビッド";
    ja_subjects_["VENUS"] = "ヴィーナス";
    ja_subjects_["KILROY"] = "キルロイ";
    ja_subjects_["TORK"] = "トーク";
    ja_subjects_["PICASSO"] = "ピカソ";
    ja_subjects_["MEDUSA"] = "メデューサ";
    ja_subjects_["TESLA"] = "テスラ";
    ja_subjects_["BALKAN"] = "バルカン";
    ja_subjects_["SILVA"] = "シルヴァ";
    ja_subjects_["FLY"] = "フライ";
    ja_subjects_["RIBERTO"] = "リベルト";
    ja_subjects_["CHAMELEON"] = "カメレオン";
    ja_subjects_["CHANCE"] = "チャンス";
    ja_subjects_["LOKI"] = "ロキ";
    ja_subjects_["RAVEN"] = "レイヴン";
    ja_subjects_["BOOMERANG"] = "ブーメラン";
    ja_subjects_["HEX"] = "ヘックス";
    ja_subjects_["NUKE"] = "ニューク";
    ja_subjects_["STUNYA"] = "スタンヤ";
    ja_subjects_["PUSHYA"] = "プッシュヤ";
    ja_subjects_["ICE"] = "アイス";
    ja_subjects_["OFA"] = "OFA";
    ja_subjects_["SWITCHYA"] = "スイッチヤ";
    ja_subjects_["ANNABALLS"] = "アナボールズ";
    ja_subjects_["ASHFLAY"] = "アッシュフレイ";
    ja_subjects_["CHAFF"] = "チャフ";
    ja_subjects_["PEMS"] = "PEMS";
}

Localization& Localization::instance() {
    static Localization inst;
    return inst;
}

void Localization::register_english(const std::string& key, const std::string& english_text) {
    en_overrides_[key] = english_text;
}

void Localization::register_japanese(const std::string& key, const std::string& japanese_text) {
    ja_overrides_[key] = japanese_text;
}

const char* Localization::resolve(const std::string& key, const char* original_text) const {
    if (lang_ == Language::Japanese) {
        auto it = ja_overrides_.find(key);
        if (it != ja_overrides_.end()) return it->second.c_str();
    } else if (lang_ == Language::English) {
        auto it = en_overrides_.find(key);
        if (it != en_overrides_.end()) return it->second.c_str();
    }
    return original_text ? original_text : "";
}

const char* Localization::weapon_name(int weapon_id, const char* fallback_en) const {
    if (!is_japanese()) return fallback_en ? fallback_en : "LASER";
    static constexpr const char* kJaWeapons[14] = {
        "レーザー",     // 0: STANDARD
        "ブーメラン",   // 1: BOOMERANG
        "ヘックス",     // 2: HEX
        "ニューク",     // 3: NUKE
        "スタンヤ",     // 4: STUNYA
        "プッシュヤ",   // 5: PUSHYA
        "アイス",       // 6: ICE
        "OFA",          // 7: OFA
        "スイッチヤ",   // 8: SWITCHYA
        "アナボールズ", // 9: ANNABALLS
        "アッシュフレイ",// 10: ASHFLAY
        "チャフ",       // 11: CHAFF
        "PEMS",         // 12: PEMS
        "レーザー",     // 13: DEFAULT13
    };
    if (weapon_id >= 0 && weapon_id < 14) return kJaWeapons[weapon_id];
    return "レーザー";
}

const char* Localization::character_name(int char_id, const char* fallback_en) const {
    if (!is_japanese()) return fallback_en ? fallback_en : "RITHM";
    static constexpr const char* kJaChars[19] = {
        "ゴナー",           // 0
        "デイビッド",       // 1
        "ヴィーナス",       // 2
        "キルロイ",         // 3
        "トーク",           // 4
        "ピカソ",           // 5
        "メデューサ",       // 6
        "テスラ",           // 7
        "バルカン",         // 8
        "シルヴァ",         // 9
        "フライ",           // 10
        "リベルト",         // 11
        "カメレオン",       // 12
        "チャンス",         // 13
        "ロキ",             // 14
        "レイヴン",         // 15
        "パーフェクト・メイル",   // 16
        "パーフェクト・フィメイル", // 17
        "パーフェクト・ロボット",  // 18
    };
    if (char_id >= 0 && char_id < 19) return kJaChars[char_id];
    return "リズム";
}

const char* Localization::boss_subtitle(int char_id) const {
    const bool ja = is_japanese();
    switch (char_id) {
        case 6:  return ja ? "ピラミッドの守護者" : "PYRAMID GUARDIAN";
        case 7:  return ja ? "高圧発電所の支配者" : "HIGH-VOLTAGE OVERLORD";
        case 8:  return ja ? "地下要塞の重装甲幹部" : "FORTRESS JUGGERNAUT";
        case 9:  return ja ? "銀翼の処刑人" : "CHROME EXECUTIONER";
        case 10: return ja ? "空中奇襲の刺客" : "AERIAL SWARM ASSASSIN";
        case 11: return ja ? "迷宮の戦術家" : "LABYRINTH TACTICIAN";
        case 12: return ja ? "光学迷彩の暗殺者" : "OPTICAL STEALTH PHANTOM";
        case 13: return ja ? "混沌のギャンブラー" : "CHAOS GAMBLER";
        case 14: return ja ? "スタジアムの最終防衛官" : "STADIUM FINAL GUARDIAN";
        case 16: return ja ? "究極体 — 鋼の肉体" : "THE PERFECT ONE — TITAN FORM";
        case 17: return ja ? "究極体 — 液体金属" : "THE PERFECT ONE — LIQUID METAL";
        case 18: return ja ? "究極体 — 機神覚醒" : "THE PERFECT ONE — CYBER-MECH";
        default: return ja ? "パーフェクト1 エリート" : "PERFECT ONE LIEUTENANT";
    }
}

std::string Localization::translate_subject(const std::string& en_subject) const {
    if (!is_japanese()) return en_subject;
    auto it = ja_subjects_.find(to_upper_ascii(en_subject));
    if (it != ja_subjects_.end()) return it->second;
    return en_subject;
}

std::string Localization::translate_banner(const std::string& en_banner) const {
    if (!is_japanese()) return en_banner;
    if (en_banner == "ANNABALLS ACTIVATED - OFFENSE SURGE!") return "アナボールズ発動！攻撃力アップ！";
    if (en_banner == "ASHFLAY ACTIVATED - AGILITY SURGE!") return "アッシュフレイ発動！機動力アップ！";
    if (en_banner == "CHAFF SHIELD ACTIVE") return "チャフ・シールド展開！";
    if (en_banner == "PEMS TELEPORT TO DOASYS SPIRE") return "PEMS起動！DOAsysスパイアへ転送！";
    if (en_banner == "INSUFFICIENT OFFENSE") return "オフェンス不足！";
    if (en_banner == "SWITCHYA POSITION SWAP!") return "スイッチヤ！位置を入れ替えた！";
    if (en_banner == "SWITCHYA RETURNED") return "スイッチヤ帰還";
    if (en_banner == "LIEUTENANT RETREATS TO TERRITORY!") return "幹部がテリトリーへ撤退した！";
    if (en_banner == "RITHM CRASHED - COLLECT HUFFMAN STATIC") return "リズム撃破！ハフマンを回収せよ";
    if (en_banner == "WARNING: DEFENSE CRITICAL!") return "警告: 防御力が危険域！";
    if (en_banner == "HUFFMAN STATIC COLLECTED - DOA INCREASED!") return "ハフマン回収！DOAが上昇！";
    if (en_banner == "THE PERFECT ONE AWAKENS!") return "パーフェクト・ワン覚醒！";
    if (en_banner == "PERFECT ONE CRASHED! YOU ARE NUMBER ONE!") return "パーフェクト・ワン撃破！ナンバーワン達成！";

    if (en_banner.rfind("EQUIPPED: ", 0) == 0) {
        std::string w = en_banner.substr(10);
        return "装備切替: " + translate_subject(w);
    }
    if (en_banner.rfind("YOU PICKED UP ANOTHER ", 0) == 0) {
        std::string w = en_banner.substr(22);
        if (!w.empty() && w.back() == '!') w.pop_back();
        return translate_subject(w) + " を入手！";
    }
    if (en_banner.rfind("NEW WEAPON: ", 0) == 0) {
        std::string w = en_banner.substr(12);
        return "新兵器入手: " + translate_subject(w);
    }
    if (en_banner.rfind("RANK PROMOTED TO ", 0) == 0) {
        return "ランク昇格！ " + en_banner.substr(17);
    }
    if (en_banner.rfind("ENCOUNTER: ", 0) == 0) {
        return "ボス戦開始: " + translate_subject(en_banner.substr(11));
    }
    if (en_banner.rfind("FINAL ENCOUNTER: ", 0) == 0) {
        return "最終決戦: " + translate_subject(en_banner.substr(17));
    }
    if (en_banner.find("DEFEATED") != std::string::npos) {
        return "幹部撃破！テリトリー解放！";
    }
    return en_banner;
}

}  // namespace im
