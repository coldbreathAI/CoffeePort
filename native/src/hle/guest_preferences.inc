// SPDX-License-Identifier: MPL-2.0
// Local OS preferences never change capture settings on the host.
namespace {
std::atomic<bool> guest_capture_allowed{true};
constexpr uint32_t acp_unsupported = uint32_t(-1800); // ACP_RESULT_UNSUPPORTED
}

HLE(coreinit, OSSetScreenCapturePermission) { guest_capture_allowed = arg(c, 0) != 0; }
HLE(coreinit, OSGetScreenCapturePermission) { ret(c, guest_capture_allowed.load()); }

// The offline profile has no console avatar service. Leave all output
// buffers untouched so callers cannot mistake plain data for a wrapped Mii.
HLE(nn_acp, ACPMiiWrap) { ret(c, acp_unsupported); }
HLE(nn_acp, ACPMiiUnwrap) { ret(c, acp_unsupported); }

// Deprecated void entry point in wut/padscore/wpad.h. WPAD owns its memory.
// Never retain or invoke the legacy guest allocator callbacks.
HLE(padscore, WPADRegisterAllocator) { (void)c; }
