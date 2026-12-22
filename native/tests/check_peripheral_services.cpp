// No host devices or callback dispatcher are linked into this test.
#include <algorithm>
#include <cassert>
#include "runtime.h"

#undef HLE
#define HLE(lib, name) static void name(Cpu* c)
constexpr uint32_t buffer = 0x10000, mirror = 0x10F00;
constexpr uint32_t error_out = mem::kMem2Start + mirror;
static void store_error(uint32_t addr, uint32_t value) {
    assert(addr == error_out);
    st32(mirror, value);
}
#define st32 store_error
#include "hle/peripheral_services.inc"
#undef st32

static uint32_t invoke(PpcFunc fn, uint32_t a = 0, uint32_t b = buffer, uint32_t d = buffer) {
    Cpu c{};
    std::fill_n(c.r, 32, 0xFFFFFFFCu);
    c.r[3] = a;
    c.r[4] = b;
    c.r[5] = d;
    fn(&c);
    for (int i = 0; i < 32; ++i) {
        if (i != 3) assert(c.r[i] == (i == 4 ? b : i == 5 ? d : 0xFFFFFFFCu));
    }
    return c.r[3];
}

static void tags() {
    assert(!invoke(NFCIsInit) && !invoke(NTAGIsInit));
    assert(invoke(NFCGetMode) == uint32_t(-1));
    for (const auto& [fn, expected] : std::initializer_list<std::pair<PpcFunc, uint32_t>>{
        {NFCInit, 0xFFFFFF20}, {NFCInitEx, 0xFFFFFF20},
        {NFCRead, 0xFFFFFE20}, {NFCReadT2T, 0xFFFFFE20},
        {NFCWrite, 0xFFFFFD20}, {NFCWriteT2T, 0xFFFFFD20},
        {NFCFormat, 0xFFFFFC20}, {NFCSetReadOnly, 0xFFFFFB20},
        {NFCIsTagPresent, 0xFFFFFA20}, {NFCAbort, 0xFFFFF920},
        {NFCShutdown, 0xFFFFF820}, {NFCDetect, 0xFFFFF720},
        {NFCSetMode, 0xFFFFF520}, {NFCGetTagInfo, 0xFFFFEC20},
        {NFCGetTagInfoMulti, 0xFFFFEC20}}) {
        assert(invoke(fn) == expected);
    }
    for (PpcFunc fn : {NFCSendRawData, NFCSendRawDataEx, NFCSendRawDataEx2,
                       NFCSendRawDataTwice, NFCSendRawDataWithPrePolling,
                       NFCSendRawDataWithPrePollingEx}) {
        assert(invoke(fn) == 0xFFFFF620);
    }
    for (PpcFunc fn : {NTAGInit, NTAGInitEx, NTAGShutdown, NTAGAbort, NTAGFormat,
                       NTAGSetReadOnly, NTAGRead, NTAGReadT2T, NTAGReadT2TRawData,
                       NTAGWrite, NTAGWriteT2T, NTAGWriteT2TConfigArea,
                       NTAGWriteT2TLockArea, NTAGWriteT2TRawData, NTAGWriteT2TRawDataEx,
                       NTAGWriteT2TWithConvert}) {
        assert(invoke(fn) == uint32_t(-999));
    }
    for (PpcFunc fn : {NFCSetTagDetectCallback, NTAGSetTagDetectCallback,
                       NTAGSetFormatSettings, NFCProc, NTAGProc}) {
        assert(invoke(fn, 1) == 1);  // void, keep r3 untouched
    }
    assert(!invoke(NFCIsInit) && !invoke(NTAGIsInit));
}

static void usb() {
    for (PpcFunc fn : {UhsClientOpen, UhsClientClose, UhsClassDrvReg, UhsClassDrvUnReg,
                       UhsGetFullConfigDescriptor, UhsGetDescriptorString,
                       UhsQueryInterfaces, UhsAcquireInterface, UhsReleaseInterface,
                       UhsAdministerDevice, UhsAdministerEndpoint, UhsClearEndpointHalt,
                       UhsSubmitControlRequest, UhsSubmitBulkRequest, UhsSubmitInterruptRequest}) {
        assert(invoke(fn, buffer, buffer + 0x20) == 0xFFDEFFFC);
        assert(invoke(fn, 0) == 0xFFDEFFFD);
        assert(invoke(fn, 0x03FFFFF0) == 0xFFDEFFFD);
    }
    assert(invoke(UhsClientOpen, buffer, 0) == 0xFFDEFFFD);
    assert(invoke(UhsClientOpen, buffer, 0xFFFFFFFC) == 0xFFDEFFFD);
}

static void camera() {
    assert(invoke(CAMGetMemReq,0)==UINT32_MAX);
    const auto old_h=ld32(buffer+4), old_w=ld32(buffer+8);
    st32(buffer+4,240); st32(buffer+8,320);
    assert(invoke(CAMGetMemReq,buffer)==320*240*10+0x5428);
    st32(buffer+4,UINT32_MAX);
    assert(invoke(CAMGetMemReq,buffer)==UINT32_MAX);
    st32(buffer+4,old_h); st32(buffer+8,old_w);
    assert(!invoke(CAMCheckMemSegmentation,error_out,32));
    assert(invoke(CAMCheckMemSegmentation,error_out,UINT32_MAX)==UINT32_MAX);
    assert(invoke(CAMInit, 0, buffer, error_out) == UINT32_MAX);
    assert(ld32(mirror) == uint32_t(-6) && ld8(mirror + 3) == 0xFA);
    assert(invoke(CAMInit, 0, 0, error_out) == UINT32_MAX && ld32(mirror) == UINT32_MAX);
    assert(cafe_peripheral::error_output(mem::kRuntimeStart));
    assert(cafe_peripheral::error_output(mem::kFgBucket));
    assert(cafe_peripheral::error_output(mem::kMem1));
    for (uint32_t bad : {0u, buffer, error_out + 1, mem::kMem2End - 2,
                         mem::kHostStart, mem::kHleFuncBase, 0x02000000u})
        assert(invoke(CAMInit, 0, buffer, bad) == UINT32_MAX);
    assert(invoke(CAMInit, 0, buffer, 0x03FFFFFE) == UINT32_MAX);
    assert(invoke(CAMInit, 0, buffer, 0xFFFFFFFF) == UINT32_MAX);
    for (PpcFunc fn : {CAMOpen, CAMClose, CAMSubmitTargetSurface})
        assert(invoke(fn, 1) == uint32_t(-8));
    assert(invoke(CAMExit, 15) == 15);
}

int main() {
    memset(mem::ptr(buffer), 0xA6, 0x1000);
    tags();
    usb();
    camera();
    // Only the four bytes of CAMInit's explicit error output may change.
    for (uint32_t p = buffer; p < buffer + 0x1000; ++p)
        assert(ld8(p) == (p >= mirror && p < mirror + 4 ? 0xFF : 0xA6));
}
