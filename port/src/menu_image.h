#pragma once

#include <string_view>

inline bool isMenuImage(std::string_view path) {
    return path.starts_with("assets/gfx/intro.gfx/") || path.starts_with("assets/gfx/inter.gfx/") ||
           path.starts_with("assets/gfx/end.gfx/") || path.starts_with("assets/gfx/theend.gfx/");
}
