// SPDX-License-Identifier: MPL-2.0
// Guest-side FSA shim storage. WUT filesystem_fsa.h specifies 0x938 bytes
// and places FSAAsyncResult at 0x90c. Never pass a guest address to free().
namespace fsa::pool {
constexpr uint32_t size = 0x938, stride = 0x940, count = 32, result_offset = 0x90c;
constexpr int32_t exhausted = -0x3002c;
uint32_t base = 0;
bool used[count]{};

void reset_locked() {
    if (base) std::memset(mem::ptr(base), 0, stride * count);
    for (auto& slot : used) slot = false;
}
int32_t allocate(uint32_t output) {
    std::lock_guard lk(mutex);
    if (!initialized) return not_init;
    if (!cafe_sync::mapped(output, 4)) return invalid_buffer;
    if (!base) base = mem::runtime_alloc(stride * count, 64);
    if (!base) return exhausted;
    for (uint32_t i = 0; i < count; ++i) {
        if (used[i]) continue;
        const auto address = base + stride * i;
        std::memset(mem::ptr(address), 0, stride);
        st32(output, address);
        used[i] = true;
        return 0;
    }
    return exhausted;
}
void release(uint32_t address) {
    std::lock_guard lk(mutex);
    if (!base || address < base || address >= base + count * stride || (address-base) % stride) return;
    auto& active = used[(address-base)/stride];
    if (!active) return;
    std::memset(mem::ptr(address), 0, stride);
    active = false;
}
uint32_t result_from(uint32_t message) {
    if (!cafe_sync::mapped(message, 16)) return 0;
    const auto address = ld32(message), type = ld32(message + 12);
    // FsaCmdAsync, FsaPrCmdAsync and FsaAttachEvent. A queue delivers a
    // copy of the message, but its data member still points at the result.
    if (type != 4 && type != 5 && type != 7) return 0;
    if (!cafe_sync::mapped(address, 0x2c) || ld32(address + 4) != address ||
        ld32(address + 0x10) != type) return 0;
    return address;
}
} // namespace fsa::pool

// IOS encodes negative results with an inverted ten-bit category followed
// by a signed sixteen-bit result. The handle is informational, not an index.
// See Decaf ios_error.h and coreinit_fsa_shim.cpp.
HLE(coreinit, __FSAShimDecodeIosErrorToFsaStatus) {
    const uint32_t value = arg(c, 1);
    if (int32_t(value) >= 0) { ret(c, value); return; }
    const int32_t code = int16_t(value);
    switch ((~value >> 16) & 0x3ff) {
        case 0:
            if (code == -1) ret(c, fsa::invalid_buffer);
            else if (code == -4 || code == -6) ret(c, fsa::invalid_client);
            else if (code == -8) ret(c, fsa::busy);
            else ret(c, code);
            break;
        case 3: case 7: case 8: case 15: case 19: case 30: case 45:
            ret(c, code > -0x400 ? code - 0x30000 : code);
            break;
        default: ret(c, value);
    }
}

// Materialize the Cafe FSAClient only when a caller requests it. Host state
// remains authoritative even if the caller changes its guest-side copy.
HLE(coreinit, __FSAShimCheckClientHandle) {
    std::lock_guard lk(fsa::mutex);
    const auto id = arg(c, 0);
    auto it = fsa::clients.find(id);
    if (it == fsa::clients.end()) { ret(c, 0); return; }
    auto& address = it->second.guest;
    if (!address) {
        static uint32_t base = 0;
        if (!base) base = mem::runtime_alloc(64 * 0x210, 0x40);
        if (!base) { ret(c, 0); return; }
        bool used[64]{};
        for (const auto& [handle, client] : fsa::clients)
            if (client.guest) used[(client.guest - base) / 0x210] = true;
        for (unsigned i = 0; i < 64; ++i) {
            if (used[i]) continue;
            address = base + 0x210 * i;
            std::memset(mem::ptr(address), 0, 0x210);
            break;
        }
    }
    if (address) {
        st32(address, 1); // Allocated
        st32(address + 4, id);
    }
    ret(c, address);
}

HLE(coreinit, FSAGetTransactionBlockPoolAttributes) {
    for (int i = 0; i < 3; ++i)
        if (!cafe_sync::mapped(arg(c, i), 4)) { ret(c, fsa::invalid_buffer); return; }
    st32(arg(c, 0), fsa::pool::size);
    st32(arg(c, 1), fsa::pool::stride * fsa::pool::count);
    st32(arg(c, 2), fsa::pool::count);
    ret(c, 0);
}
HLE(coreinit, __FSAShimAllocateBuffer) { ret(c, fsa::pool::allocate(arg(c, 0))); }
HLE(coreinit, __FSAShimFreeBuffer) { fsa::pool::release(arg(c, 0)); }
HLE(coreinit, FSAFreeAsyncResult) {
    const auto ptr = arg(c, 0);
    if (ptr >= fsa::pool::result_offset) fsa::pool::release(ptr - fsa::pool::result_offset);
}
HLE(coreinit, FSAGetAsyncResult) {
    // Decaf's Cafe signature takes an OSMessage in r3 and returns a pointer.
    // WUT declares an aggregate return, which supplies its destination in r3
    // and the message in r4. Only copy a validated, self-referencing record.
    std::lock_guard lk(fsa::mutex);
    const auto first = arg(c, 0);
    if (auto result = fsa::pool::result_from(first)) { ret(c, result); return; }
    const auto result = fsa::pool::result_from(arg(c, 1));
    if (!result || !cafe_sync::mapped(first, 0x2c)) { ret(c, 0); return; }
    std::memmove(mem::ptr(first), mem::ptr(result), 0x2c);
    ret(c, first);
}
