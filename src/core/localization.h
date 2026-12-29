#pragma once

#include <string>
#include <unordered_map>

namespace im {

enum class Language : int {
    Original = 0,  // Disc's native language (English on US/EU disc, Japanese on JP disc)
    English  = 1,  // English UI & translation overrides
    Japanese = 2,  // Full Japanese (日本語) UI, HUD, weapons, bosses, DOAsys & banners
};

// Bidirectional English <-> Japanese localization registry.
// Routes UI, HUD, Settings, Boss Rush, Pause, Stats, Weapons, Characters, Banners, and DOAsys text
// without altering core 1995 simulation logic.
class Localization {
public:
    static Localization& instance();

    void set_language(Language lang) { lang_ = lang; }
    Language language() const { return lang_; }
    void cycle_language(int dir = 1) {
        int next = (static_cast<int>(lang_) + (dir >= 0 ? 1 : 2)) % 3;
        lang_ = static_cast<Language>(next);
    }
    void toggle_language() { cycle_language(1); }

    bool is_japanese() const {
        return lang_ == Language::Japanese || (lang_ == Language::Original && disc_is_japanese_);
    }

    const char* language_label() const {
        switch (lang_) {
            case Language::Japanese: return "言語: 日本語";
            case Language::Original: return "LANGUAGE: ORIGINAL";
            default:                 return "LANGUAGE: ENGLISH";
        }
    }

    void set_disc_is_japanese(bool jp) { disc_is_japanese_ = jp; }
    bool disc_is_japanese() const { return disc_is_japanese_; }

    // Register custom English / Japanese overrides for a key.
    void register_english(const std::string& key, const std::string& english_text);
    void register_japanese(const std::string& key, const std::string& japanese_text);

    // Resolve text by key according to active Language.
    const char* resolve(const std::string& key, const char* original_text) const;

    // Localized helpers for retail entities & dynamic combat banners.
    const char* weapon_name(int weapon_id, const char* fallback_en) const;
    const char* character_name(int char_id, const char* fallback_en) const;
    const char* boss_subtitle(int char_id) const;
    std::string translate_subject(const std::string& en_subject) const;
    std::string translate_banner(const std::string& en_banner) const;

private:
    Localization();

    Language lang_ = Language::English;
    bool disc_is_japanese_ = false;
    std::unordered_map<std::string, std::string> en_overrides_;
    std::unordered_map<std::string, std::string> ja_overrides_;
    std::unordered_map<std::string, std::string> ja_subjects_;
};

}  // namespace im
