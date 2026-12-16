// SPDX-License-Identifier: MPL-2.0
#pragma once
// Also read by auto_engine.py for the applet metadata and repair receipts.
#define NEXO_AUTOMATIC_RELEASE "0.4.23"
// Data supplied at link time. No guest names are used as C source or host paths.
extern "C" {
extern const char nexo_rpx_name[];
extern const char nexo_base_path[];
extern const char nexo_edition[];
extern const unsigned nexo_region;
extern const unsigned nexo_controller;
}
