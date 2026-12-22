// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <atomic>

// Guest preference shared by coreinit and NDM. It never changes host HOME handling.
inline std::atomic<bool> home_menu_enabled{true};
inline std::atomic<bool> background_enabled{true};
