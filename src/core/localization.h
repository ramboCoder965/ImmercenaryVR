#pragma once

#include <string>
#include <unordered_map>

namespace im {

enum class Language : int {
    Original = 0,  // Use disc's native language strings (English on US/EU disc, Japanese on JP disc)
    English  = 1,  // Force English translation overrides (for Japanese discs / optional translation)
};

// Lightweight localization registry so any Japanese disc text or UI string can be translated
// to English via an optional language setting without touching core game logic.
class Localization {
public:
    static Localization& instance();

    void set_language(Language lang) { lang_ = lang; }
    Language language() const { return lang_; }
    void toggle_language() {
        lang_ = (lang_ == Language::Original) ? Language::English : Language::Original;
    }

    const char* language_label() const {
        return (lang_ == Language::English) ? "LANGUAGE: ENGLISH" : "LANGUAGE: ORIGINAL";
    }

    void set_disc_is_japanese(bool jp) { disc_is_japanese_ = jp; }
    bool disc_is_japanese() const { return disc_is_japanese_; }

    // Register an English translation override for a disc/UI key (e.g. Japanese string or ID).
    void register_english(const std::string& key, const std::string& english_text);

    // Resolve text: if English mode is active and an override exists, returns the English string;
    // otherwise returns `original_text` verbatim.
    const char* resolve(const std::string& key, const char* original_text) const;

private:
    Localization();

    Language lang_ = Language::English;
    bool disc_is_japanese_ = false;
    std::unordered_map<std::string, std::string> en_overrides_;
};

}  // namespace im
