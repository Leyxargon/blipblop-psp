#pragma once

#include <algorithm>
#include <string>

#include "core/config.h"
#include "localization_data.h"

namespace PspLocale {

int language();

inline const char* text(Key key, int selectedLanguage) {
    return strings[static_cast<unsigned>(key)][selectedLanguage == LANG_IT];
}

inline const char* text(Key key) {
    return text(key, language());
}

inline const char* languageName(int value) {
    return text(value == LANG_IT ? Key::language_it : Key::language_en);
}

// The offline manifest identifies actual replacements. Shared art keeps its original cache identity.
inline std::string alternateFrame(const std::string& path) {
    if (std::ranges::find(localizedFrames, std::string_view(path)) == std::end(localizedFrames)) return {};
    return "assets/gfx/it/" + path.substr(sizeof("assets/gfx/") - 1);
}

}
