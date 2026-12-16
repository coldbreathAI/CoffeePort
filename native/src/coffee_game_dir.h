// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <string_view>

namespace coffee_game_dir {
inline constexpr const char* root = "sdmc:/switch/CoffeePort/games";

// One non-empty microSD component. Preserve spaces within titles, punctuation
// such as '+' and UTF-8 characters, but never accept a relative path.
inline constexpr bool valid_folder(std::string_view name) {
    if (name.empty() || name.size()>255 || name.front()==' ' ||
        name.back()==' ' || name.back()=='.') return false;
    for (unsigned char c : name) {
        if (c<32 || c==127 || std::string_view("<>:\"/\\|?*").find(char(c))!=std::string_view::npos)
            return false;
    }
    return true;
}

// The linker supplies the full automatic title path. Neither argv nor a
// setting can redirect a title to a different directory.
inline constexpr bool matches(std::string_view path) {
    if (!path.starts_with(root)) return false;
    path.remove_prefix(std::string_view(root).size());
    if (!path.starts_with('/')) return false;
    path.remove_prefix(1);
    if (path.ends_with('/')) path.remove_suffix(1);
    return valid_folder(path);
}
} // namespace coffee_game_dir
