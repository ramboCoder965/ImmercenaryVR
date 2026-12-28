#include "core/localization.h"

namespace im {

Localization::Localization() {
    // Core UI keys — ready to map Japanese disc UI/DOA strings to English when a JP disc is detected.
    en_overrides_["menu.new_jump"] = "NEW JUMP";
    en_overrides_["menu.resume"] = "RESUME";
    en_overrides_["menu.save"] = "SAVE...";
    en_overrides_["menu.load"] = "LOAD...";
    en_overrides_["menu.practice"] = "PRACTICE";
    en_overrides_["doa.q0"] = "WHAT/WHO IS";
    en_overrides_["doa.q1"] = "WHERE IS";
    en_overrides_["doa.goodbye"] = "GOODBYE";
    en_overrides_["doa.never_mind"] = "* NEVER MIND";
}

Localization& Localization::instance() {
    static Localization inst;
    return inst;
}

void Localization::register_english(const std::string& key, const std::string& english_text) {
    en_overrides_[key] = english_text;
}

const char* Localization::resolve(const std::string& key, const char* original_text) const {
    if (lang_ == Language::English) {
        auto it = en_overrides_.find(key);
        if (it != en_overrides_.end()) {
            return it->second.c_str();
        }
    }
    return original_text ? original_text : "";
}

}  // namespace im
