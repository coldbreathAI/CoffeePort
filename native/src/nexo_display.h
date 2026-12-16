// SPDX-License-Identifier: MPL-2.0
// One screen, one virtual GamePad. No title-specific addresses or GPU dependencies.
#pragma once
#include <cstdint>
#include <string_view>

namespace nexo_display {

enum class Layout : uint8_t { TV, GamePad, PiP, Split };

constexpr bool dual(Layout layout) { return layout == Layout::PiP || layout == Layout::Split; }

constexpr const char* name(Layout layout) {
    switch (layout) {
        case Layout::GamePad: return "gamepad";
        case Layout::PiP: return "pip";
        case Layout::Split: return "split";
        default: return "tv";
    }
}

// A quick switch always magnifies the GamePad and returns to the previous composition.
struct Selection {
    Layout current, home;
    explicit Selection(Layout start = Layout::TV) : current(start), home(dual(start) ? start : Layout::TV) {}
    Layout toggle() { return current = current == Layout::GamePad ? home : Layout::GamePad; }
};

inline std::string_view trim(std::string_view s) {
    auto i = s.find_first_not_of(" \r\t");
    if (i == s.npos) return {};
    return s.substr(i, s.find_last_not_of(" \r\t") - i + 1);
}

inline bool ascii_equal(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const char c = a[i] >= 'A' && a[i] <= 'Z' ? char(a[i] + 'a' - 'A') : a[i];
        if (c != b[i]) return false;
    }
    return true;
}

inline bool use_pro(std::string_view contents) {
    if(contents.size()>4096 || contents.find(char(0))!=contents.npos) return false;
    bool pro=false,found=false;
    while (!contents.empty()) {
        auto end=contents.find('\n');
        auto line=contents.substr(0,end);
        contents.remove_prefix(end==contents.npos?contents.size():end+1);
        line=trim(line.substr(0,line.find_first_of(";#")));
        auto eq=line.find('=');
        if (eq==line.npos || !ascii_equal(trim(line.substr(0,eq)),"controller")) continue;
        if(found) return false;
        found=true;
        pro=ascii_equal(trim(line.substr(eq+1)),"pro");
    }
    return pro;
}

// Optional coffeeport-screen.ini next to the executable. On bad input the caller keeps TV.
inline bool parse(std::string_view contents, Layout& result) {
    if (contents.size() > 4096 || contents.find('\0') != contents.npos) return false;
    if (contents.substr(0, 3) == "\xEF\xBB\xBF") contents.remove_prefix(3);
    Layout layout = Layout::TV;
    bool found = false;
    while (!contents.empty()) {
        const auto end = contents.find('\n');
        auto line = contents.substr(0, end);
        contents.remove_prefix(end == contents.npos ? contents.size() : end + 1);
        line = trim(line.substr(0, line.find_first_of(";#")));
        if (line.empty()) continue;
        const auto eq = line.find('=');
        if (eq == line.npos || !ascii_equal(trim(line.substr(0, eq)), "layout")) continue;
        if (found) return false;
        auto value = trim(line.substr(eq + 1));
        if (ascii_equal(value, "tv")) layout = Layout::TV;
        else if (ascii_equal(value, "gamepad")) layout = Layout::GamePad;
        else if (ascii_equal(value, "pip")) layout = Layout::PiP;
        else if (ascii_equal(value, "split")) layout = Layout::Split;
        else return false;
        found = true;
    }
    if (found) result = layout;
    return found;
}
}  // namespace nexo_display
