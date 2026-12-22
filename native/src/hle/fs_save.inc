// SPDX-License-Identifier: MPL-2.0
// Included in the generic engine's filesystem service. Hold g_fs_mutex from
// handle checks through mutation, just as for close and staged save commits.

enum class SaveOp { MakeDir, Remove, Rename };

bool valid_client_args(Cpu* c) {
    return cafe_sync::mapped(arg(c, 0), 0x1700) && cafe_sync::mapped(arg(c, 1), 0xA80);
}

bool local_slot(uint32_t slot) {
    return slot == 1 || slot == 0xFE || slot == 0xFF;  // user, current user, common
}

int32_t fs_error(int e) {
    switch (e) {
        case EEXIST: return FS_EXISTS;
        case ENOENT: return FS_NOT_FOUND;
        case ENOTDIR: return FS_NOT_DIR;
        case EISDIR: return FS_NOT_FILE;
        case EBUSY: return FS_ALREADY_OPEN;
        case ENOSPC: return FS_STORAGE_FULL;
        case EFBIG: return FS_FILE_TOO_BIG;
        case EROFS: case EPERM: case EACCES: return FS_PERMISSION_ERROR;
        case EIO: return FS_MEDIA_ERROR;
        default: return FS_ACCESS_ERROR;
    }
}

std::string fold_save_name(std::string name) {
    for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return name;
}

// Only the active title belongs to the local group. The guest sees the WUT
// no_delete path, backed by the same isolated root as the rest of this title.
const std::string& protected_group() {
    static const std::string name = [] {
        char text[64];
        std::snprintf(text, sizeof text, "shared/system/no_delete/%08x/%08x",
                      uint32_t(nexo_title_id >> 32), uint32_t(nexo_title_id));
        return std::string(text);
    }();
    return name;
}
std::string protected_path() {
    return "/vol/storage_mlc01/usr/save/" + protected_group().substr(7);
}
bool local_group(const std::string& relative) {
    return nexo_title_id && (relative == protected_group() || relative.starts_with(protected_group() + "/"));
}
bool save_namespace(const std::string& gp) {
    return gp.starts_with("/vol/save/") || gp == protected_path() || gp.starts_with(protected_path() + "/");
}

bool valid_save_target(const std::string& path) {
    const auto root = hle_fs::save_root();
    if (root.empty() || !path.starts_with(root + "/")) return false;
    // FAT ignores case. Reserve the commit and backup names even on other hosts.
    const auto relative = fold_save_name(path.substr(root.size() + 1));
    if ((relative == "shared/system/no_delete" || relative.starts_with("shared/system/no_delete/")) &&
        !local_group(relative)) return false;
    for (size_t start = 0; start < relative.size();) {
        const size_t end = relative.find('/', start);
        const auto part = relative.substr(start, end - start);
        if (part.empty() || part.ends_with('.') || part.ends_with(' ') ||
            part.ends_with(".nexo-prev") || part.ends_with(".nexo-writing")) return false;
        if (end == std::string::npos) break;
        start = end + 1;
    }
#ifndef __SWITCH__
    // A desktop test directory may contain links. The SD filesystem has none.
    std::error_code ec;
    for (auto current = std::filesystem::path(path); !current.empty();) {
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(current, ec)) ||
            (ec && ec != std::errc::no_such_file_or_directory)) return false;
        const auto parent = current.parent_path();
        if (current == parent) break;
        current = parent;
    }
    for (const char* suffix : {".nexo-prev", ".nexo-writing"}) {
        if (std::filesystem::is_symlink(std::filesystem::symlink_status(path + suffix, ec)) ||
            (ec && ec != std::errc::no_such_file_or_directory)) return false;
    }
#endif
    return true;
}

bool save_in_use(const std::string& hp) {
    const auto target = fold_save_name(hp);
    auto overlaps = [&](const std::string& host) {
        const auto path = fold_save_name(host);
        return path == target || path.starts_with(target + "/");
    };
    for (const auto& [id, file] : g_files)
        if ((writable_path(file.path) || fs_temp::guest_path(file.path)) && overlaps(host_path_exact(file.path))) return true;
    for (const auto& [id, dir] : g_dirs)
        if (overlaps(dir.path)) return true;
    return false;
}

// The submitter may reuse its stack as soon as the command is enqueued.
bool snapshot_string(uint32_t address, uint32_t limit, std::string& text) {
    for (uint32_t i = 0; i < limit; ++i) {
        if (!cafe_sync::mapped(address + i, 1)) return false;
        const char ch = char(ld8(address + i));
        if (!ch) return true;
        text.push_back(ch);
    }
    return false;
}

int32_t save_argument(Cpu* c, int index, bool by_slot, std::string& gp,
                      bool allow_root = false, bool defer_relative = false) {
    if (by_slot && !local_slot(arg(c, 2))) return FS_NOT_FOUND;
    std::string path;
    if (!snapshot_string(arg(c, index), 0x280, path)) return FS_FATAL;
    if ((path.empty() && !(by_slot && allow_root)) || ("/" + path + "/").find("/../") != std::string::npos)
        return FS_PERMISSION_ERROR;
    if (!by_slot && defer_relative && path.front() != '/') {
        gp = std::move(path);
        return FS_OK;
    }
    gp = by_slot ? save_path(arg(c, 2), path) :
         normalize(path.front() == '/' ? path : cwd(arg(c, 0)) + "/" + path);
    if (!save_namespace(gp)) return FS_PERMISSION_ERROR;
    return FS_OK;
}

// Keep operations on a single account or the common directory. A directory
// handle may have been opened under the persistent ID instead of the slot.
std::string save_volume(const std::string& hp) {
    const auto path = fold_save_name(hp.substr(hle_fs::save_root().size() + 1));
    if (local_group(path)) return protected_group();
    const auto head = path.substr(0, path.find('/'));
    if (hle_fs::separate_persistent_id && head == "80000001") return head;
    return head == "user" || head == "common" || head == "shared" ? head : "";
}

#include "fs_modes.inc"

int32_t change_save_path(SaveOp op, bool by_slot, const std::string& gp, const std::string& next,
                         uint32_t create_mode = modes::initial) {
    if (!save_namespace(gp) || (op == SaveOp::Rename && !save_namespace(next)))
        return FS_PERMISSION_ERROR;
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    if (g_returning) return FS_ACCESS_ERROR;
    SaveMutation changed;
    const auto hp = host_path(gp);
    if (!valid_save_target(hp)) return FS_PERMISSION_ERROR;
    const auto volume = save_volume(hp);
    const auto base = hle_fs::save_root() + "/" + volume;
    if (volume.empty() || volume == "shared") return FS_PERMISSION_ERROR;
    std::error_code ec;
    if (op == SaveOp::MakeDir) {
        // Create the implicit account mount only. Missing intermediate game
        // directories are reported to the caller.
        if (by_slot && hp != base) {
            std::filesystem::create_directory(base, ec);
            if (ec) return fs_error(ec.value());
        }
        const bool created = std::filesystem::create_directory(hp, ec);
        if (created && !ec) modes::set(hp, create_mode);
        return ec ? fs_error(ec.value()) : created ? FS_OK : FS_EXISTS;
    }
    if (fold_save_name(hp) == fold_save_name(base)) return FS_PERMISSION_ERROR;
    if (save_in_use(hp)) return FS_ALREADY_OPEN;
    recover_save(hp);
    struct stat status{};
    if (stat(hp.c_str(), &status)) return fs_error(errno);
    const auto backup = backup_path(hp);
    const bool has_previous = !S_ISDIR(status.st_mode) && exists_file(backup);
    if (op == SaveOp::Remove) {
        // Do not let recover_save resurrect an explicitly removed file.
        if (has_previous && std::remove(backup.c_str())) return fs_error(errno);
        const bool removed = std::filesystem::remove(hp, ec);
        if (removed && !ec) modes::move(hp);
        return ec ? fs_error(ec.value()) : removed ? FS_OK : FS_NOT_FOUND;
    }
    const auto dest = host_path(next);
    if (!valid_save_target(dest) || save_volume(dest) != volume ||
        fold_save_name(dest) == fold_save_name(base) ||
        fold_save_name(dest).starts_with(fold_save_name(hp) + "/")) return FS_PERMISSION_ERROR;
    if (save_in_use(dest)) return FS_ALREADY_OPEN;
    recover_save(dest);
    if (!stat(dest.c_str(), &status)) return FS_EXISTS;
    if (errno != ENOENT) return fs_error(errno);
    const auto dest_backup = backup_path(dest);
    if (exists_file(dest_backup)) return FS_EXISTS;
    if (has_previous && std::rename(backup.c_str(), dest_backup.c_str())) return fs_error(errno);
    if (std::rename(hp.c_str(), dest.c_str())) {
        const auto error = fs_error(errno);
        if (has_previous && std::rename(dest_backup.c_str(), backup.c_str())) return FS_MEDIA_ERROR;
        return error;
    }
    modes::move(hp, dest);
    return FS_OK;
}

int32_t change_save(Cpu* c, SaveOp op, bool by_slot) {
    if (!valid_client_args(c)) return FS_FATAL;
    std::string gp, next;
    if (auto error = save_argument(c, by_slot ? 3 : 2, by_slot, gp)) return error;
    if (op == SaveOp::Rename) {
        if (auto error = save_argument(c, by_slot ? 4 : 3, by_slot, next)) return error;
    }
    return change_save_path(op, by_slot, gp, next);
}

int32_t resize_file(uint32_t handle, uint32_t size = 0, uint32_t count = 0, bool truncate = true) {
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    auto it = g_files.find(handle);
    if (it == g_files.end() || it->second.destination.empty()) return FS_ACCESS_ERROR;
    auto& file = it->second;
    if (file.failed) return FS_ACCESS_ERROR;
    if (!truncate && (!size || !count)) return 0;
    auto failed = [&](int32_t error) { file.failed = true; return error; };
    const uint64_t bytes = uint64_t(size) * count;
    if (bytes > UINT32_MAX || count > INT32_MAX) return failed(FS_FILE_TOO_BIG);
    const int fd = fileno(file.f);
    struct stat status{};
    if (std::fflush(file.f) || fstat(fd, &status)) return failed(fs_error(errno));
    const uint64_t length = truncate ? uint64_t(file.tell()) : uint64_t(status.st_size) + bytes;
    if (length > UINT32_MAX) return failed(FS_FILE_TOO_BIG);
    if (file.staging.empty()) {
        if (auto error = fs_temp::growth(file, length)) return error;
    }
    // Extend the staged file without changing the stream position. Only a
    // successful FSCloseFile can replace the last committed generation.
#ifdef _WIN32
    if (const int error = _chsize_s(fd, length)) return failed(fs_error(error));
#else
    if (length > uint64_t(std::numeric_limits<off_t>::max())) return failed(FS_FILE_TOO_BIG);
    if (ftruncate(fd, off_t(length))) return failed(fs_error(errno));
#endif
    return int32_t(count);
}

int32_t save_capacity(uint64_t& available) {
    if (hle_fs::save_root().empty()) return FS_NOT_FOUND;
    {
        HostFsCall call;
#ifdef __SWITCH__
        FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc");
        s64 bytes = 0;
        if (!fs || R_FAILED(fsFsGetFreeSpace(fs, "/", &bytes)) || bytes < 0) return FS_MEDIA_ERROR;
        available = uint64_t(bytes);
#else
        std::error_code ec;
        available = std::filesystem::space(hle_fs::save_root(), ec).available;
        if (ec || available == UINT64_MAX) return FS_MEDIA_ERROR;
#endif
    }
    return FS_OK;
}

int32_t get_save_space(uint32_t output) {
    if (!cafe_sync::mapped(output, 8)) return FS_FATAL;
    uint64_t available;
    if (auto status = save_capacity(available)) return status;
    st64(output, available);
    return FS_OK;
}

int32_t flush_file(uint32_t handle) {
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    auto it = g_files.find(handle);
    if (it == g_files.end() || it->second.destination.empty()) return FS_ACCESS_ERROR;
    auto& file = it->second;
    if (file.failed) return FS_ACCESS_ERROR;
    if (sync_save(file.f)) return FS_OK;
    file.failed = true;
    return fs_error(errno);
}

int32_t init_save_directory(uint32_t slot) {
    if (!local_slot(slot)) return FS_NOT_FOUND;
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    if (g_returning) return FS_ACCESS_ERROR;
    const auto path = host_path(save_path(slot, "x"));
    if (!valid_save_target(path)) return FS_PERMISSION_ERROR;
    return make_parent_dirs(path) ? FS_OK : FS_ACCESS_ERROR;
}

int32_t quota_path(Cpu* c, bool by_slot, std::string& path, bool space = false) {
    if (by_slot) {
        if (!local_slot(arg(c, 2))) return FS_NOT_FOUND;
        path = save_path(arg(c, 2), "");
    } else {
        std::string name;
        if (!snapshot_string(arg(c, 2), 0x280, name)) return FS_FATAL;
        if (name.empty() || ("/" + name + "/").find("/../") != std::string::npos)
            return FS_PERMISSION_ERROR;
        path = normalize(name[0] == '/' ? name : cwd(arg(c, 0)) + "/" + name);
        if (space && fs_temp::guest_path(path)) return FS_OK;
        if (path == "/vol/save/80000001") {
            if (!hle_fs::separate_persistent_id) path = "/vol/save/user";
            return FS_OK;
        }
        if (path != "/vol/save" && path != "/vol/save/user" && path != "/vol/save/common")
            return FS_PERMISSION_ERROR;
    }
    return FS_OK;
}

// Closing a writer commits it in this filesystem. Never restore an unrelated
// .nexo-prev file on rollback. Discard only still-open staging files from the
// requested volume. Read handles and previously committed files stay intact.
int32_t save_quota(const std::string& path, bool rollback) {
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    const auto root = host_path_exact(path);
    if (hle_fs::save_root().empty() || root.empty()) return FS_ACCESS_ERROR;
    const auto prefix = fold_save_name(root + "/");
    int32_t status = FS_OK;
    for (auto it = g_files.begin(); it != g_files.end();) {
        auto current = it++;
        auto& file = current->second;
        if (file.owner != fsa_owner) continue;
        if (file.destination.empty() || !fold_save_name(file.destination).starts_with(prefix)) continue;
        if (rollback) {
            if (!valid_save_target(file.destination) || file.staging != file.destination + ".nexo-writing") {
                file.failed = true;
                status = FS_PERMISSION_ERROR;
                continue;
            }
            const int closed = std::fclose(file.f);
            if (std::remove(file.staging.c_str()) || closed) status = FS_MEDIA_ERROR;
            g_files.erase(current);
        } else if (file.failed || !sync_save(file.f)) {
            file.failed = true;
            status = FS_ACCESS_ERROR;
        }
    }
    return status;
}
