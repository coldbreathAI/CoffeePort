#pragma once
// Match the memory windows actually backed by platform/core_switch.cpp.
namespace cafe_sync {
inline bool mapped(uint32_t address, uint32_t size) {
    const uint64_t end = uint64_t(address) + size;
    return (address >= 0x10000 && end <= 0x04000000) ||
           (address >= mem::kMem2Start && end <= mem::kMem2End) ||
           (address >= mem::kRuntimeStart && end <= mem::kRuntimeEnd) ||
           (address >= 0xC0000000 && end <= 0xC2100000) ||
           (address >= mem::kFgBucket && end <= mem::kFgBucket + mem::kFgBucketSize) ||
           (address >= mem::kMem1 && end <= mem::kMem1 + mem::kMem1Size);
}
}
