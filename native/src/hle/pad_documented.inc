// SPDX-License-Identifier: MPL-2.0
// These are documented API contracts, separate from hardware availability.
// devkitPro/wut v1.9.2 include/padscore/kpad.h lines 1709-1713.
// This function intentionally has no observable effect or return value.
HLE(padscore, KPADSetObjInterval) { (void)c; }
// devkitPro/wut v1.9.2 include/padscore/wbc.h lines 64-68.
// The product area is zero regardless of whether a board is attached.
HLE(padscore, WBCGetProductArea) { ret(c,0); }
