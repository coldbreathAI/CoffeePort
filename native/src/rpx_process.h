// SPDX-License-Identifier: MPL-2.0
// Cafe's process SDK version is the decimal sdk_version in code/app.xml.
// Standalone RPX builds can instead identify the SDK in RPLFileInfo_v4_2.
#pragma once
#include <cstdint>
#include <string_view>

namespace cafe_process {
// Published once by load_rpx before any guest threads are started.
inline uint32_t sdk_version;

inline uint32_t app_sdk(std::string_view xml) {
    // Only the canonical numeric field is relevant. Never expand entities,
    // interpret paths, or accept a shadow field in a comment or declaration.
    constexpr std::string_view name = "<sdk_version";
    constexpr std::string_view space = " \t\r\n";
    const auto tag = xml.find(name);
    if (tag == xml.npos || xml.find(name, tag + 1) != xml.npos ||
        xml.find("<!") != xml.npos || xml.find('\0') != xml.npos) return 0;
    const auto after = tag + name.size();
    if (after >= xml.size() || (xml[after] != '>' && space.find(xml[after]) == space.npos)) return 0;
    const auto open = xml.find_first_of("<>", after);
    if (open == xml.npos || xml[open] != '>') return 0;
    const auto begin = xml.find_first_not_of(space, open + 1);
    if (begin == xml.npos) return 0;
    size_t i = begin;
    uint32_t result = 0;
    while (i < xml.size() && xml[i] >= '0' && xml[i] <= '9') {
        const uint32_t digit = xml[i++] - '0';
        if (result > (UINT32_MAX - digit) / 10) return 0;
        result = result * 10 + digit;
    }
    const auto end = xml.find_first_not_of(space, i);
    if (i == begin || end == xml.npos || !xml.substr(end).starts_with("</sdk_version>")) return 0;
    return result;
}
}
