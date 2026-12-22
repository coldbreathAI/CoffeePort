// SPDX-License-Identifier: MPL-2.0
// Guest-only metadata. Never expose a host path, physical disk label or serial.
namespace {
int32_t volume_info(const std::string& path, uint32_t out) {
    if (!cafe_sync::mapped(out, 444)) return FS_FATAL;
    if (!path.starts_with("/vol/") || host_path_exact(path).empty()) return FS_NOT_FOUND;
    auto mount = path.substr(0, path.find('/', 5));
    uint32_t limit;
    const bool temp = fs_temp::guest_path(path);
    if (temp && !fs_temp::describe(path, mount, limit)) return FS_NOT_FOUND;
    if (!temp && (mount == "/vol/storage_mlc01" || mount == "/vol/temp")) return FS_UNSUPPORTED;
    if (hle_fs::bundled_aoc && fs_temp::matches(path, "/vol/aoc/0010")) mount = "/vol/aoc/0010";
    if (!temp && mount != "/vol/save" && mount != "/vol/content" && mount != "/vol/code" &&
        mount != "/vol/meta" && mount != "/vol/aoc" && mount != "/vol/aoc/0010" &&
        fs_bind::resolve(mount).empty()) return FS_NOT_FOUND;
    HostFsCall call;
    struct stat s{};
    const auto host = host_path_exact(mount);
    if (host.empty() || stat(host.c_str(), &s) || !S_ISDIR(s.st_mode)) return FS_NOT_FOUND;
    const auto label = temp ? mount.substr(mount.rfind('/') + 1) : mount.substr(5);
    std::memset(mem::ptr(out), 0, 444);
    st32(out + 4, 0); // FS_MEDIA_STATE_READY
    mem::write_cstr(out + 0x2c, label, 128);
    mem::write_cstr(out + 0xac, label, 128);
    mem::write_cstr(out + 0x13c, mount, 128);
    return FS_OK;
}
}

namespace {
int32_t directory_size(const std::string& path, uint32_t out, bool bytes) {
    if (!cafe_sync::mapped(out, bytes ? 8 : 4)) return FS_FATAL;
    if (path == "/vol/save" || path.starts_with("/vol/storage_mlc01/usr/save"))
        return FS_PERMISSION_ERROR;
    const auto hp = host_path_exact(path);
    if (hp.empty()) return FS_NOT_FOUND;
    if (!fs_bind::safe_host_path(hp)) return FS_PERMISSION_ERROR;
    if (writable_path(path) && (!valid_save_target(hp) || save_volume(hp).empty() || save_volume(hp) == "shared"))
        return FS_PERMISSION_ERROR;
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    uint64_t total = 0;
    // Count direct children, or sum logical file lengths throughout the tree.
    // Avoid recursion on a guest-controlled hierarchy and never follow links.
    std::vector<std::string> pending{host_path(path)};
    while (!pending.empty()) {
        auto dir = std::move(pending.back());
        pending.pop_back();
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(dir, ec);
        if (ec) return fs_error(ec.value());
        if (!std::filesystem::is_directory(status)) return FS_NOT_DIR;
        const std::filesystem::directory_iterator end;
        std::filesystem::directory_iterator it(dir, ec);
        for (; !ec && it != end; it.increment(ec)) {
            const auto child = it->path().string();
            if (child.ends_with(".nexo-writing") || child.ends_with(".nexo-prev") ||
                (writable_path(path) && !valid_save_target(child))) continue;
            const auto item = it->symlink_status(ec);
            if (ec) break;
            if (std::filesystem::is_symlink(item)) continue;
            if (child.find("/.coffee-external01") != std::string::npos && !fs_bind::media_entry(child))
                continue;
            if (!bytes) {
                if (total == UINT32_MAX) return FS_FILE_TOO_BIG;
                ++total;
            } else if (std::filesystem::is_directory(item)) {
                if (pending.size() >= 65536) return -3;
                pending.push_back(child);
            } else if (std::filesystem::is_regular_file(item)) {
                const auto n = it->file_size(ec);
                if (ec) break;
                if (n > UINT64_MAX - total) return FS_FILE_TOO_BIG;
                total += n;
            }
        }
        if (ec) return fs_error(ec.value());
    }
    if (bytes) st64(out, total);
    else st32(out, uint32_t(total));
    return 0;
}
}

namespace fsa {
int32_t directory_info(Cpu* c, bool bytes) {
    Request request(arg(c, 0));
    if (request.error) return request.error;
    std::string path;
    if (auto error = request.path(arg(c, 1), path)) return error;
    const auto out = arg(c, 2);
    if (!cafe_sync::mapped(out, bytes ? 8 : 4)) return invalid_buffer;
    const auto status = directory_size(path, out, bytes);
    return status == -3 ? -0x3002c : result(status);
}

int32_t open_by_stat(Cpu* c) {
    Request request(arg(c, 0));
    if (request.error) return request.error;
    const auto info = arg(c, 1), out = arg(c, 4);
    if (!cafe_sync::mapped(info, 0x64) || !cafe_sync::mapped(out, 4)) return invalid_buffer;
    std::string path, mode;
    if (auto error = request.path(arg(c, 3), path)) return error;
    if (!snapshot_string(arg(c, 2), 0x10, mode)) return invalid_param;
    // The host has no stable Cafe inode tokens. Never use a stale stat record
    // to select a writable file or let it bypass normal path resolution.
    if (mode != "r" && mode != "rb") return unsupported;
    if (ld32(info) & 0x80000000u) return result(FS_NOT_FILE);
    {
        HostFsCall call;
        struct stat st{};
        if (stat(host_path(path).c_str(), &st)) return result(fs_error(errno));
        if (!S_ISREG(st.st_mode)) return result(FS_NOT_FILE);
        if (uint64_t(st.st_size) != ld32(info + 16) || fs_modified(st.st_mtime) != ld64(info + 0x2c))
            return result(FS_NOT_FOUND);
    }
    return result(open_file(path, mode, out));
}
}
HLE(coreinit, FSAGetDirSize) { ret(c, fsa::directory_info(c, true)); }
HLE(coreinit, FSAGetEntryNum) { ret(c, fsa::directory_info(c, false)); }
HLE(coreinit, FSAOpenFileByStat) { ret(c, fsa::open_by_stat(c)); }
HLE(coreinit, FSARollbackQuotaForce) { ret(c, fsa::dispatch(c, AsyncOp::RollbackQuota)); }

HLE(coreinit, FSAGetStatusStr) {
    // Intern the public FS_ERROR enum names once in guest memory. An invalid
    // status is never used as an allocation size or an unchecked array index.
    struct Status { int32_t code; const char* text; };
    static constexpr Status labels[] = {
        {0, "FS_ERROR_OK"},
        {-0x30001, "FS_ERROR_NOT_INIT"},
        {-0x30002, "FS_ERROR_BUSY"},
        {-0x30003, "FS_ERROR_CANCELLED"},
        {-0x30004, "FS_ERROR_END_OF_DIR"},
        {-0x30005, "FS_ERROR_END_OF_FILE"},
        {-0x30010, "FS_ERROR_MAX_MOUNT_POINTS"},
        {-0x30011, "FS_ERROR_MAX_VOLUMES"},
        {-0x30012, "FS_ERROR_MAX_CLIENTS"},
        {-0x30013, "FS_ERROR_MAX_FILES"},
        {-0x30014, "FS_ERROR_MAX_DIRS"},
        {-0x30015, "FS_ERROR_ALREADY_OPEN"},
        {-0x30016, "FS_ERROR_ALREADY_EXISTS"},
        {-0x30017, "FS_ERROR_NOT_FOUND"},
        {-0x30018, "FS_ERROR_NOT_EMPTY"},
        {-0x30019, "FS_ERROR_ACCESS_ERROR"},
        {-0x3001a, "FS_ERROR_PERMISSION_ERROR"},
        {-0x3001b, "FS_ERROR_DATA_CORRUPTED"},
        {-0x3001c, "FS_ERROR_STORAGE_FULL"},
        {-0x3001d, "FS_ERROR_JOURNAL_FULL"},
        {-0x3001f, "FS_ERROR_UNAVAILABLE_COMMAND"},
        {-0x30020, "FS_ERROR_UNSUPPORTED_COMMAND"},
        {-0x30021, "FS_ERROR_INVALID_PARAM"},
        {-0x30022, "FS_ERROR_INVALID_PATH"},
        {-0x30023, "FS_ERROR_INVALID_BUFFER"},
        {-0x30024, "FS_ERROR_INVALID_ALIGNMENT"},
        {-0x30025, "FS_ERROR_INVALID_CLIENTHANDLE"},
        {-0x30026, "FS_ERROR_INVALID_FILEHANDLE"},
        {-0x30027, "FS_ERROR_INVALID_DIRHANDLE"},
        {-0x30028, "FS_ERROR_NOT_FILE"},
        {-0x30029, "FS_ERROR_NOT_DIR"},
        {-0x3002a, "FS_ERROR_FILE_TOO_BIG"},
        {-0x3002b, "FS_ERROR_OUT_OF_RANGE"},
        {-0x3002c, "FS_ERROR_OUT_OF_RESOURCES"},
        {-0x30040, "FS_ERROR_MEDIA_NOT_READY"},
        {-0x30041, "FS_ERROR_MEDIA_ERROR"},
        {-0x30042, "FS_ERROR_WRITE_PROTECTED"},
        {-0x30043, "FS_ERROR_INVALID_MEDIA"},
        {0, "FS_ERROR_UNKNOWN"},
    };
    constexpr unsigned count = sizeof(labels) / sizeof(labels[0]);
    static const uint32_t base = []() {
        const auto data = mem::runtime_alloc(count * 40, 4);
        if (!data) return 0u;
        for (unsigned i = 0; i < count; ++i)
            mem::write_cstr(data + 40 * i, labels[i].text, 40);
        return data;
    }();
    unsigned index = 0;
    while (index + 1 < count && labels[index].code != int32_t(arg(c, 0))) ++index;
    ret(c, base ? base + index * 40 : 0);
}
HLE(coreinit, FSAGetVolumeInfo) {
    fsa::Request request(arg(c, 0));
    std::string path;
    if (request.error) { ret(c, request.error); return; }
    if (auto error = request.path(arg(c, 1), path)) { ret(c, error); return; }
    if (!cafe_sync::mapped(arg(c, 2), 444)) { ret(c, fsa::invalid_buffer); return; }
    ret(c, fsa::result(volume_info(path, arg(c, 2))));
}
HLE(coreinit, FSAGetDeviceInfo) {
    fsa::Request request(arg(c, 0));
    if (request.error) { ret(c, request.error); return; }
    std::string path, mount;
    if (auto error = request.path(arg(c, 1), path)) { ret(c, error); return; }
    const auto out = arg(c, 2);
    if (!cafe_sync::mapped(out, 0x28)) { ret(c, fsa::invalid_buffer); return; }
    // A scratch mount is a bounded virtual device. Describe only that
    // logical capacity, never the physical card or an unbounded host path.
    constexpr uint32_t sector = 512;
    uint32_t limit;
    if (!fs_temp::describe(path, mount, limit) || !limit || limit % sector) {
        ret(c, fsa::unsupported);
        return;
    }
    std::memset(mem::ptr(out), 0, 0x28);
    st64(out + 8, limit / sector);
    st32(out + 16, sector);
    ret(c, 0);
}
HLE(coreinit, FSGetVolumeInfo) {
    if (fs_errors::injected(c)) return;
    std::string path;
    if (!valid_client_args(c) || !snapshot_string(arg(c, 2), 0x280, path)) {
        fs_result(c, FS_FATAL);
        return;
    }
    path = normalize(!path.empty() && path.front() == '/' ? path : cwd(arg(c, 0)) + "/" + path);
    fs_result(c, volume_info(path, arg(c, 3)));
}
HLE(coreinit, FSGetVolumeInfoAsync) { ret(c, fs_submit(c, AsyncOp::Volume, arg(c, 5))); }

HLE(nn_save, SAVEInitNoDeleteGroupSaveDir) {
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    const auto hp = host_path(protected_path());
    if (!valid_save_target(hp) || save_volume(hp) != protected_group()) return;
    // The exported function is void. Do not mark the volume initialized if
    // creation fails. Future guest calls still see the actual directory state.
    std::error_code ec;
    if (std::filesystem::create_directories(hp, ec) && !ec) modes::set(hp, 0x600);
}
HLE(nn_save, SAVEGetNoDeleteGroupSaveDirPath) {
    const auto out = arg(c, 0), limit = arg(c, 1);
    const auto path = protected_path();
    if (!nexo_title_id || limit <= path.size() || !cafe_sync::mapped(out, limit)) {
        ret(c, FS_NOT_FOUND);
        return;
    }
    mem::write_cstr(out, path, limit);
    ret(c, FS_OK);
}
HLE(nn_save, SAVEGetNoDeleteSaveDataPath) {
    char base[96];
    snprintf(base, sizeof base, "/vol/storage_mlc01/usr/save/system/no_delete/%08x/%08x", arg(c, 0), arg(c, 1));
    std::string relative;
    const auto out = arg(c, 3), limit = arg(c, 4);
    if ((arg(c, 2) && !snapshot_string(arg(c, 2), 0x280, relative)) ||
        ("/" + relative + "/").find("/../") != std::string::npos) { ret(c, FS_NOT_FOUND); return; }
    const auto path = normalize(std::string(base) + "/" + relative);
    if (path.empty() || limit <= path.size() || !cafe_sync::mapped(out, limit)) {
        ret(c, FS_NOT_FOUND);
        return;
    }
    mem::write_cstr(out, path, limit);
    ret(c, FS_OK);
}
