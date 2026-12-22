// SPDX-License-Identifier: MPL-2.0
// Bind mounts are guest namespace entries. Never mount, unmount or expose
// the host device. Limit the source to read-only title data, with no chains.
namespace {
namespace fs_bind {
std::mutex lock;
std::unordered_map<std::string,std::string> roots;
constexpr auto card = "/vol/external01";

bool safe_host_path(const std::string& hp) {
#ifndef __SWITCH__
    std::error_code ec;
    std::filesystem::path current;
    for (const auto& component : std::filesystem::path(hp)) {
        current /= component;
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(current, ec)) ||
            (ec && ec != std::errc::no_such_file_or_directory)) return false;
    }
#endif
    return true;
}
bool media_entry(const std::string& hp) {
    if (!safe_host_path(hp)) return false;
    struct stat status{};
    if (stat(hp.c_str(), &status)) return false;
    if (S_ISDIR(status.st_mode)) return true;
#if !defined(_WIN32) && !defined(__SWITCH__)
    if (status.st_nlink != 1) return false;
#endif
    return S_ISREG(status.st_mode);
}
std::string resolve(const std::string& path) {
    if (!path.starts_with("/vol/")) return {};
    std::string hp;
    {
        std::lock_guard lk(lock);
        auto it = roots.find(path.substr(0, path.find('/', 5)));
        if (it == roots.end()) return {};
        hp = it->second + path.substr(it->first.size());
    }
    if (fs_temp::matches(path, card) || hp.find("/.coffee-external01") != std::string::npos) {
        // Explicit read-only media must never follow a link, inspect a
        // sibling, or open a FIFO or device as a regular file.
        return media_entry(hp) ? hp : std::string{};
    }
#if !defined(_WIN32) && !defined(__SWITCH__)
    hp = resolve_case(hp);
#endif
    return safe_host_path(hp) ? hp : std::string{};
}
bool permitted_target(const std::string& path) {
    if (!path.starts_with("/vol/") || path.size() < 6 || path.size() > 127) return false;
    const auto name = fold_save_name(path.substr(5));
    if (name == "save" || name == "content" || name == "code" || name == "meta" ||
        name == "aoc" || name == "temp" || name == "external01" || name.starts_with("storage_")) return false;
    return name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
}
int32_t bind(std::string src, const std::string& dst) {
    if (!permitted_target(dst) || (src + "/").find("/../") != std::string::npos)
        return FS_PERMISSION_ERROR;
    src = normalize(src);
    if (!fs_temp::matches(src, "/vol/content") && !fs_temp::matches(src, "/vol/meta") &&
        !fs_temp::matches(src, "/vol/code") && !fs_temp::matches(src, "/vol/aoc"))
        return FS_PERMISSION_ERROR;
    HostFsCall call;
    const auto hp = host_path(src);
    if (hp.empty() || !safe_host_path(hp)) return FS_PERMISSION_ERROR;
    struct stat status{};
    if (stat(hp.c_str(), &status)) return fs_error(errno);
    if (!S_ISDIR(status.st_mode)) return FS_NOT_DIR;
    std::lock_guard lk(lock);
    if (roots.contains(dst)) return FS_EXISTS;
    if (roots.size() >= 32) return -3;
    roots.emplace(dst, hp);
    return FS_OK;
}
int32_t mount(uint32_t source, uint32_t target) {
    std::string src, dst;
    if (!snapshot_string(source, 0x280, src) || !snapshot_string(target, 0x280, dst)) return FS_FATAL;
    return fs_bind::bind(src, dst);
}
int32_t unbind(const std::string& dst, bool media = false) {
    if (media ? dst != card : !permitted_target(dst)) return FS_PERMISSION_ERROR;
    std::lock_guard files(g_fs_mutex);
    std::lock_guard lk(lock);
    if (!roots.contains(dst)) return FS_NOT_FOUND;
    for (const auto& [id, file] : g_files)
        if (fs_temp::matches(file.path, dst)) return FS_ALREADY_OPEN;
    for (const auto& [id, dir] : g_dirs)
        if (fs_temp::matches(dir.gpath, dst)) return FS_ALREADY_OPEN;
    roots.erase(dst);
    return FS_OK;
}
int32_t unmount(uint32_t target) {
    std::string dst;
    if (!snapshot_string(target, 0x280, dst)) return FS_FATAL;
    return unbind(dst);
}

// Optional virtual SD media is part of the title package, never the host
// card. If the package has no such directory the source list stays empty.
std::string media_root() {
    if (config::game_dir.empty()) return {};
    const auto path = config::game_dir + "/content/.coffee-external01";
    struct stat status{};
    if (!safe_host_path(path) || stat(path.c_str(), &status) || !S_ISDIR(status.st_mode)) return {};
    return path;
}
int32_t source(uint32_t type, uint32_t out) {
    if (type > 1 || !cafe_sync::mapped(out, 0x283)) return FS_FATAL;
    HostFsCall call;
    if (type || media_root().empty()) return FS_END;
    // Only one source. FSGetMountSourceNext always reaches end of list.
    std::memset(mem::ptr(out), 0, 0x283);
    mem::write_cstr(out + 4, "external01", 0x27f);
    return FS_OK;
}
int32_t mount_card(const std::string& name, uint32_t out) {
    if (name != "external01") return FS_PERMISSION_ERROR;
    HostFsCall call;
    const auto root = media_root();
    if (root.empty()) return FS_NOT_FOUND;
    std::lock_guard lk(lock);
    if (roots.contains(card)) return FS_EXISTS;
    if (roots.size() >= 32) return -3;
    roots.emplace(card, root);
    if (out) mem::write_cstr(out, card, 128);
    return FS_OK;
}
} // namespace fs_bind
}
HLE(coreinit, FSBindMount) {
    if (fs_errors::injected(c)) return;
    fs_result(c, valid_client_args(c) ? fs_bind::mount(arg(c, 2), arg(c, 3)) : FS_FATAL);
}
HLE(coreinit, FSBindUnmount) {
    if (fs_errors::injected(c)) return;
    fs_result(c, valid_client_args(c) ? fs_bind::unmount(arg(c, 2)) : FS_FATAL);
}
HLE(coreinit, FSAMount) {
    fsa::Request request(arg(c, 0));
    if (request.error) { ret(c, request.error); return; }
    const auto flags = arg(c, 3);
    if (flags > 2) { ret(c, fsa::invalid_param); return; }
    if (arg(c, 5) && !cafe_sync::mapped(arg(c, 4), arg(c, 5))) { ret(c, fsa::invalid_buffer); return; }
    if (!flags && !arg(c, 5)) {
        std::string src, dst;
        if (!snapshot_string(arg(c, 1), 0x280, src) || !snapshot_string(arg(c, 2), 0x280, dst)) {
            ret(c, fsa::invalid_path);
            return;
        }
        if (src == "/dev/sdcard01" && dst == fs_bind::card) {
            const auto result = fs_bind::mount_card("external01", 0);
            ret(c, result == -3 ? -0x30010 : fsa::result(result));
            return;
        }
    }
    if (flags != 1 || arg(c, 5)) { ret(c, fsa::result(FS_PERMISSION_ERROR)); return; }
    const auto status = fs_bind::mount(arg(c, 1), arg(c, 2));
    ret(c, status == -3 ? -0x30010 : fsa::result(status));
}
HLE(coreinit, FSAUnmount) {
    fsa::Request request(arg(c, 0));
    if (request.error) { ret(c, request.error); return; }
    const auto flags = arg(c, 2);
    if (flags & ~0x80000002u) { ret(c, fsa::invalid_param); return; }
    if (!flags || flags == 0x80000000u) {
        std::string dst;
        if (!snapshot_string(arg(c, 1), 0x280, dst)) { ret(c, fsa::invalid_path); return; }
        if (dst == fs_bind::card) { ret(c, fsa::result(fs_bind::unbind(dst, true))); return; }
    }
    if (flags != 0x80000000u) { ret(c, fsa::result(FS_PERMISSION_ERROR)); return; }
    ret(c, fsa::result(fs_bind::unmount(arg(c, 1))));
}
