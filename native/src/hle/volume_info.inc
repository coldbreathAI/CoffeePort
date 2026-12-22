// SPDX-License-Identifier: MPL-2.0
// Guest storage descriptors (WUT nn/spm/storage.h). All names and IDs
// describe the Cafe namespace. No host paths, serials or raw device reads.
namespace cafe_spm {
struct Volume {
    uint64_t index;
    const char* path;
    const char* connection;
    const char* format;
    uint32_t type;
    char id[16];
};
constexpr Volume internal{1, "/vol/storage_mlc01", "mlc", "wfs", 1, "mlc01"};
constexpr Volume card{4, "/vol/external01", "sd", "raw", 0, "external01"};
std::mutex lock;
uint32_t refs = 0;
char preferred[16]{}, previous[16]{};

struct Catalog {
    const Volume* volumes[2]{};
    uint32_t count = 0;
    Catalog() {
        if (!refs) return;
        // The internal volume is the private namespace used for the title
        // directory, local save and scratch mappings. It has no USB alias.
        if (nexo_title_id) volumes[count++] = &internal;
        std::lock_guard lk(fs_bind::lock);
        if (fs_bind::roots.contains(card.path)) volumes[count++] = &card;
    }
};
int32_t list(uint32_t output, uint32_t capacity) {
    std::lock_guard lk(lock);
    if (!refs) return -1;
    const Catalog catalog;
    const auto count = std::min(capacity, catalog.count);
    if (count && !cafe_sync::mapped(output, count * 16)) return -1;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& volume = *catalog.volumes[i];
        st64(output + i * 16, volume.index);
        st32(output + i * 16 + 8, 0);
        st32(output + i * 16 + 12, volume.type);
    }
    return int32_t(count);
}
int32_t describe(uint32_t output, uint32_t index) {
    if (!cafe_sync::mapped(output, 0x2a8) || !cafe_sync::mapped(index, 8)) return -1;
    const auto key = ld64(index);
    std::lock_guard lk(lock);
    const Catalog catalog;
    for (uint32_t i = 0; i < catalog.count; ++i) {
        const auto& volume = *catalog.volumes[i];
        if (volume.index != key) continue;
        std::memset(mem::ptr(output), 0, 0x2a8);
        mem::write_cstr(output, volume.path, 0x280);
        mem::write_cstr(output + 0x280, volume.connection, 8);
        mem::write_cstr(output + 0x288, volume.format, 8);
        st32(output + 0x294, volume.type);
        std::memcpy(mem::ptr(output + 0x298), volume.id, 16);
        return 0;
    }
    return -1;
}
const char* id(uint32_t address) {
    return reinterpret_cast<const char*>(mem::ptr(address));
}
bool find(uint32_t output, uint32_t name) {
    if (!cafe_sync::mapped(output, 8) || !cafe_sync::mapped(name, 16)) return false;
    std::lock_guard lk(lock);
    const Catalog catalog;
    for (uint32_t i = 0; i < catalog.count; ++i) {
        const auto& volume = *catalog.volumes[i];
        if (std::strncmp(volume.id, id(name), 16)) continue;
        st64(output, volume.index);
        return true;
    }
    return false;
}
} // namespace cafe_spm

HLE(nn_spm, Initialize__Q2_2nn3spmFv) {
    std::lock_guard lk(cafe_spm::lock);
    if (cafe_spm::refs != UINT32_MAX) ++cafe_spm::refs;
}
HLE(nn_spm, Finalize__Q2_2nn3spmFv) {
    std::lock_guard lk(cafe_spm::lock);
    if (!cafe_spm::refs || --cafe_spm::refs) return;
    std::memset(cafe_spm::preferred, 0, 16);
    std::memset(cafe_spm::previous, 0, 16);
}
HLE(nn_spm, __ct__Q3_2nn3spm8VolumeIdFPCc) {
    const auto out = arg(c, 0), src = arg(c, 1);
    if (!cafe_sync::mapped(out, 16)) { ret(c, 0); return; }
    // Like strncpy, a full 16-byte ID need not include a terminator.
    uint8_t bytes[16]{};
    for (uint32_t i = 0; i < 16; ++i) {
        if (!cafe_sync::mapped(src + i, 1)) { ret(c, 0); return; }
        bytes[i] = ld8(src + i);
        if (!bytes[i]) break;
    }
    std::memcpy(mem::ptr(out), bytes, 16);
    ret(c, out);
}
HLE(nn_spm, Compare__Q3_2nn3spm8VolumeIdCFRCQ3_2nn3spm8VolumeId) {
    const auto a = arg(c, 0), b = arg(c, 1);
    if (!cafe_sync::mapped(a, 16) || !cafe_sync::mapped(b, 16)) { ret(c, -1); return; }
    ret(c, std::strncmp(cafe_spm::id(a), cafe_spm::id(b), 16));
}
HLE(nn_spm, GetStorageList__Q2_2nn3spmFPQ3_2nn3spm15StorageListItemUi) {
    ret(c, cafe_spm::list(arg(c, 0), arg(c, 1)));
}
HLE(nn_spm, GetStorageInfo__Q2_2nn3spmFPQ3_2nn3spm11StorageInfoQ3_2nn3spm12StorageIndex) {
    ret(c, cafe_spm::describe(arg(c, 0), arg(c, 1)));
}
HLE(nn_spm, FindStorageByVolumeId__Q2_2nn3spmFPQ3_2nn3spm12StorageIndexRCQ3_2nn3spm8VolumeId) {
    ret(c, cafe_spm::find(arg(c, 0), arg(c, 1)));
}

// Preferences are guest-process state only. Saving a preference neither
// mounts a volume nor makes it writable. A disconnected ID may be retained.
HLE(nn_spm, SetDefaultExtendedStorageVolumeId__Q2_2nn3spmFRCQ3_2nn3spm8VolumeId) {
    const auto name = arg(c, 0);
    if (!cafe_sync::mapped(name, 16)) return;
    std::lock_guard lk(cafe_spm::lock);
    if (!cafe_spm::refs || !std::strncmp(cafe_spm::preferred, cafe_spm::id(name), 16)) return;
    std::memcpy(cafe_spm::previous, cafe_spm::preferred, 16);
    std::memcpy(cafe_spm::preferred, mem::ptr(name), 16);
}
HLE(nn_spm, GetDefaultExtendedStorageVolumeId__Q2_2nn3spmFv) {
    const auto out = arg(c, 0);
    if (!cafe_sync::mapped(out, 16)) return;
    std::lock_guard lk(cafe_spm::lock);
    if (cafe_spm::refs) std::memcpy(mem::ptr(out), cafe_spm::preferred, 16);
}
HLE(nn_spm, GetPreviousExtendedStorageVolumeId__Q2_2nn3spmFPbPQ3_2nn3spm8VolumeId) {
    const auto present = arg(c, 0), out = arg(c, 1);
    if (!cafe_sync::mapped(present, 1) || !cafe_sync::mapped(out, 16) ||
        (present >= out && present - out < 16)) { ret(c, false); return; }
    std::lock_guard lk(cafe_spm::lock);
    if (!cafe_spm::refs) { ret(c, false); return; }
    st8(present, cafe_spm::previous[0] != 0);
    std::memcpy(mem::ptr(out), cafe_spm::previous, 16);
    ret(c, true);
}
