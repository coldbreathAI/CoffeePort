// SPDX-License-Identifier: MPL-2.0
// Local SAVE operations have exactly one title, one account and one
// backing store. Neither a device number nor XML can redirect that store.
namespace {
namespace save_meta {
int32_t status(int32_t value) {
    return value == FS_OK || value == FS_STORAGE_FULL ? value : FS_NOT_FOUND;
}

// The flat local layout needs no ACP data migration. Only succeed when the
// title root exists and the user and common directories are accessible.
// An update can fill missing directories but never moves or rewrites data.
int32_t layout(bool update) {
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    if (update && g_returning) return FS_ACCESS_ERROR;
    const auto root = hle_fs::save_root();
    if (!nexo_title_id || root.empty() || !fs_bind::safe_host_path(root)) return FS_NOT_FOUND;
    struct stat s{};
    if (stat(root.c_str(), &s) || !S_ISDIR(s.st_mode)) return FS_NOT_FOUND;
    std::vector<std::string> missing;
    for (const auto* name : {"user", "common"}) {
        const auto dir = root + "/" + name;
        if (!valid_save_target(dir)) return FS_NOT_FOUND;
        if (stat(dir.c_str(), &s)) {
            if (errno != ENOENT || !update) return FS_NOT_FOUND;
            missing.push_back(dir);
        } else if (!S_ISDIR(s.st_mode)) return FS_NOT_FOUND;
    }
    for (const auto& dir : missing) {
        std::error_code ec;
        if (!std::filesystem::create_directory(dir, ec))
            return ec == std::errc::no_space_on_device ? FS_STORAGE_FULL : FS_NOT_FOUND;
    }
    return FS_OK;
}

bool load(uint32_t name, const char* canonical, uint32_t address, uint32_t capacity,
          uint32_t minimum, std::vector<uint8_t>& bytes) {
    if (!name || (address & 63) || (capacity & 63) || capacity < minimum ||
        !cafe_sync::mapped(address, capacity)) return false;
    std::string path;
    if (!snapshot_string(name, 0x280, path) || path != canonical || config::game_dir.empty()) return false;
    const auto hp = host_path_exact(path);
    if (hp.empty() || !fs_bind::media_entry(hp)) return false;
    struct stat s{};
    if (stat(hp.c_str(), &s) || !S_ISREG(s.st_mode) || s.st_size <= 0 ||
        uint64_t(s.st_size) > std::min(capacity, uint32_t(0x100000))) return false;
    bytes.resize(size_t(s.st_size));
    auto* f = std::fopen(hp.c_str(), "rb");
    if (!f) return false;
    const bool ok = std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size();
    return !std::fclose(f) && ok;
}
bool current_title(const std::vector<uint8_t>& xml) {
    // Match the canonical hexadecimal title_id field only. Do not resolve
    // entities or process any XML paths, account numbers or permissions.
    if (!nexo_title_id) return false;
    const std::string text(xml.begin(), xml.end());
    const auto field = text.find("<title_id");
    if (field == std::string::npos || text.find("<title_id", field + 1) != std::string::npos ||
        text.find("<!DOCTYPE") != std::string::npos || text.find('\0') != std::string::npos ||
        text.find_first_of(" >\t\r\n", field + 9) != field + 9) return false;
    const auto open = text.find('>', field + 9);
    if (open == std::string::npos) return false;
    const auto end = text.find("</title_id>", open + 1);
    if (end != open + 17) return false;
    char expected[17];
    std::snprintf(expected, sizeof expected, "%016llx", nexo_title_id);
    return fold_save_name(text.substr(open + 1, 16)) == expected;
}
int32_t by_app_meta(Cpu* c) {
    const auto slot = arg(c, 0), xml_out = arg(c, 2), icon_out = arg(c, 5);
    if (!local_slot(slot) ||
        (uint64_t(xml_out) < uint64_t(icon_out) + arg(c, 6) &&
         uint64_t(icon_out) < uint64_t(xml_out) + arg(c, 3))) return FS_NOT_FOUND;
    std::vector<uint8_t> xml, icon;
    {
        HostFsCall call;
        if (!load(arg(c, 1), "/vol/meta/meta.xml", xml_out, arg(c, 3), 0x8000, xml) ||
            !current_title(xml) ||
            !load(arg(c, 4), "/vol/meta/iconTex.tga", icon_out, arg(c, 6), 0x10040, icon))
            return FS_NOT_FOUND;
    }
    // A standard Cafe icon is a 128 x 128 uncompressed 32-bit TGA.
    if (icon.size() < 18 || icon[1] || icon[2] != 2 || icon[12] != 128 || icon[13] ||
        icon[14] != 128 || icon[15] || icon[16] != 32 || icon.size() < 18u + icon[0] + 65536u)
        return FS_NOT_FOUND;
    auto result = status(init_save_directory(slot));
    if (result) return result;
    std::memcpy(mem::ptr(xml_out), xml.data(), xml.size());
    if (xml.size() < arg(c, 3)) st8(xml_out + uint32_t(xml.size()), 0);
    std::memcpy(mem::ptr(icon_out), icon.data(), icon.size());
    return FS_OK;
}
} // namespace save_meta
}

HLE(coreinit, FSAGetJournalFreeSpaceSize) {
    fsa::Request request(arg(c, 0));
    if (request.error) { ret(c, request.error); return; }
    std::string path;
    if (auto error = request.path(arg(c, 1), path)) { ret(c, error); return; }
    if (!cafe_sync::mapped(arg(c, 2), 8)) { ret(c, fsa::invalid_buffer); return; }
    // Save transactions stage replacements on the same volume. Other
    // volumes do not have a writable journal.
    if (!fsa::quota_root(path)) { ret(c, fsa::unsupported); return; }
    ret(c, fsa::result(get_save_space(arg(c, 2))));
}
HLE(nn_save, SAVEGetFreeSpaceSizeOfDevice) {
    // WUT declares a SAVEStatus return, no output parameter. Byte counts
    // are available through SAVEGetFreeSpaceSize and the FSA interface.
    const auto device = arg(c, 0);
    uint64_t available = 0;
    if ((device != 1 && device != 3) || save_capacity(available)) { ret(c, FS_NOT_FOUND); return; }
    ret(c, available ? FS_OK : FS_STORAGE_FULL);
}
HLE(nn_save, SAVECheckSaveDirRequiredUpdate) {
    const auto flag = arg(c, 0), size = arg(c, 1);
    if (!cafe_sync::mapped(flag, 4) || !cafe_sync::mapped(size, 8) ||
        (uint64_t(flag) < uint64_t(size) + 8 && uint64_t(size) < uint64_t(flag) + 4)) {
        ret(c, FS_NOT_FOUND);
        return;
    }
    const auto status = save_meta::layout(false);
    if (!status) { st32(flag, 0); st64(size, 0); }
    ret(c, status);
}
HLE(nn_save, SAVEUpdateSaveDir) { ret(c, save_meta::layout(true)); }
HLE(nn_save, SAVEInitSaveDirByAppMeta) { ret(c, save_meta::by_app_meta(c)); }
