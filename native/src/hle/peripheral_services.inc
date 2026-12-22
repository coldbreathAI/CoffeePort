// The automatic runtime exposes no NFC reader, USB client or camera.
// Requests fail synchronously. No transfer or callback can become pending.
// ABI references: wut nfc/nfc.h, ntag/ntag.h, nsysuhs/uhs.h and camera/camera.h.
#include "coreinit_generic_range.inc"

namespace cafe_peripheral {
// Cafe NFC returns a command-specific negative result with the reason
// in the low byte. NTAG translates that reason to its own error space.
// See Cemu's Cafe/OS/libs/nfc/nfc.h and ntag/ntag.h for the result layouts.
enum class NfcCommand : uint32_t {
    Init = 1, Read, Write, Format, SetReadOnly, IsTagPresent, Abort,
    Shutdown, Detect, SendRawData, SetMode, GetTagInfo = 0x14
};
static void nfc_error(Cpu* c, NfcCommand op) {
    ret(c, (0u - (uint32_t(op) << 8)) | 0x20);
}
constexpr uint32_t ntag_uninitialized = uint32_t(-999);
constexpr uint32_t invalid_args = 0xFFDEFFFD, invalid_state = 0xFFDEFFFC;

// Without a USB backend an open cannot transition to OPENED. Check the
// argument ranges without inspecting the caller's IPC or transfer buffers.
static void usb(Cpu* c, bool opening = false) {
    const bool valid = cafe_sync::mapped(arg(c, 0), 0x18) &&
                       (!opening || cafe_sync::mapped(arg(c, 1), 0x0C));
    ret(c, valid ? invalid_state : invalid_args);
}

// A caller may put CAMError on a guest stack. Exclude guest code, import
// slots, runtime scratch storage, and addresses straddling a mapped window.
static bool error_output(uint32_t p) {
    return !(p & 3) && cafe_sync::mapped(p, 4) &&
           ((p >= mem::kMem2Start && p < mem::kHostStart) ||
            (p >= mem::kFixedStart && p < mem::kRuntimeEnd) || p >= mem::kFgBucket);
}

constexpr uint32_t camera_bad_argument = uint32_t(-1);
constexpr uint32_t camera_not_ready = uint32_t(-6);
constexpr uint32_t camera_uninitialized = uint32_t(-8);
}  // namespace cafe_peripheral

namespace {
using cafe_peripheral::NfcCommand;
using cafe_peripheral::nfc_error;
}
HLE(nfc, NFCIsInit) { ret(c, 0); }
HLE(nfc, NFCGetMode) { ret(c, uint32_t(-1)); }  // NFC_MODE_INVALID
HLE(nfc, NFCProc) { (void)c; }
HLE(nfc, NFCSetTagDetectCallback) { (void)c; }
HLE(nfc, NFCInit) { nfc_error(c, NfcCommand::Init); }
HLE(nfc, NFCInitEx) { nfc_error(c, NfcCommand::Init); }
HLE(nfc, NFCShutdown) { nfc_error(c, NfcCommand::Shutdown); }
HLE(nfc, NFCSetMode) { nfc_error(c, NfcCommand::SetMode); }
HLE(nfc, NFCAbort) { nfc_error(c, NfcCommand::Abort); }
HLE(nfc, NFCRead) { nfc_error(c, NfcCommand::Read); }
HLE(nfc, NFCReadT2T) { nfc_error(c, NfcCommand::Read); }
HLE(nfc, NFCWrite) { nfc_error(c, NfcCommand::Write); }
HLE(nfc, NFCWriteT2T) { nfc_error(c, NfcCommand::Write); }
HLE(nfc, NFCFormat) { nfc_error(c, NfcCommand::Format); }
HLE(nfc, NFCSetReadOnly) { nfc_error(c, NfcCommand::SetReadOnly); }
HLE(nfc, NFCIsTagPresent) { nfc_error(c, NfcCommand::IsTagPresent); }
HLE(nfc, NFCDetect) { nfc_error(c, NfcCommand::Detect); }
HLE(nfc, NFCGetTagInfo) { nfc_error(c, NfcCommand::GetTagInfo); }
HLE(nfc, NFCGetTagInfoMulti) { nfc_error(c, NfcCommand::GetTagInfo); }
HLE(nfc, NFCSendRawData) { nfc_error(c, NfcCommand::SendRawData); }
HLE(nfc, NFCSendRawDataEx) { nfc_error(c, NfcCommand::SendRawData); }
HLE(nfc, NFCSendRawDataEx2) { nfc_error(c, NfcCommand::SendRawData); }
HLE(nfc, NFCSendRawDataTwice) { nfc_error(c, NfcCommand::SendRawData); }
HLE(nfc, NFCSendRawDataWithPrePolling) { nfc_error(c, NfcCommand::SendRawData); }
HLE(nfc, NFCSendRawDataWithPrePollingEx) { nfc_error(c, NfcCommand::SendRawData); }

HLE(ntag, NTAGIsInit) { ret(c, 0); }
HLE(ntag, NTAGProc) { (void)c; }
HLE(ntag, NTAGSetTagDetectCallback) { (void)c; }
#include "tag_headers.inc"
HLE(ntag, NTAGInit) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGInitEx) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGShutdown) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGAbort) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGFormat) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGSetReadOnly) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGRead) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGReadT2T) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGReadT2TRawData) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGWrite) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGWriteT2T) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGWriteT2TConfigArea) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGWriteT2TLockArea) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGWriteT2TRawData) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGWriteT2TRawDataEx) { ret(c, cafe_peripheral::ntag_uninitialized); }
HLE(ntag, NTAGWriteT2TWithConvert) { ret(c, cafe_peripheral::ntag_uninitialized); }

HLE(nsysuhs, UhsClientOpen) { cafe_peripheral::usb(c, true); }
HLE(nsysuhs, UhsClientClose) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsClassDrvReg) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsClassDrvUnReg) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsGetFullConfigDescriptor) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsGetDescriptorString) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsQueryInterfaces) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsAcquireInterface) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsReleaseInterface) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsAdministerDevice) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsAdministerEndpoint) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsClearEndpointHalt) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsSubmitControlRequest) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsSubmitBulkRequest) { cafe_peripheral::usb(c); }
HLE(nsysuhs, UhsSubmitInterruptRequest) { cafe_peripheral::usb(c); }

// CAMInit returns a handle. Only its explicit error output is writable.
// Do not read the setup's frame buffers or retain its event handler.
// Conservative stream workspace based on the Decaf camera layout.
// This is a size query only. CAMInit still reports an absent camera.
HLE(camera, CAMGetMemReq) {
    auto p=arg(c,0);
    if ((p&3) || !cafe_sync::mapped(p,12)) { ret(c,UINT32_MAX); return; }
    uint64_t pixels=uint64_t(ld32(p+4))*ld32(p+8);
    if (!pixels || pixels>(INT32_MAX-0x5428u)/10u) { ret(c,UINT32_MAX); return; }
    ret(c,uint32_t(pixels*10+0x5428));
}
HLE(camera, CAMCheckMemSegmentation) {
    auto p=arg(c,0), size=arg(c,1);
    ret(c, size && cafe_peripheral::error_output(p) && cafe_sync::mapped(p,size)
        ? 0 : cafe_peripheral::camera_bad_argument);
}
HLE(camera, CAMInit) {
    const uint32_t out = arg(c, 2);
    if (cafe_peripheral::error_output(out)) {
        const bool valid = cafe_sync::mapped(arg(c, 1), 0x34);
        st32(out, valid ? cafe_peripheral::camera_not_ready : cafe_peripheral::camera_bad_argument);
    }
    ret(c, uint32_t(-1));
}
HLE(camera, CAMOpen) { ret(c, cafe_peripheral::camera_uninitialized); }
HLE(camera, CAMClose) { ret(c, cafe_peripheral::camera_uninitialized); }
HLE(camera, CAMSubmitTargetSurface) { ret(c, cafe_peripheral::camera_uninitialized); }
HLE(camera, CAMExit) { (void)c; }
