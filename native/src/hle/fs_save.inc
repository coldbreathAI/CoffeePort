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

bool valid_save_target(const std::string& path) {
    const auto root = hle_fs::save_root();
    if (root.empty() || !path.starts_with(root + "/")) return false;
    // FAT ignores case. Reserve the commit and backup names even on other hosts.
    const auto relative = fold_save_name(path.substr(root.size() + 1));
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
        if (writable_path(file.path) && overlaps(host_path_exact(file.path))) return true;
    for (const auto& [id, dir] : g_dirs)
        if (overlaps(dir.path)) return true;
    return false;
}

int32_t save_argument(Cpu* c, int index, bool by_slot, std::string& gp) {
    const uint32_t address = arg(c, index);
    std::string path;
    for (;;) {
        if (path.size() >= 0x280 || !cafe_sync::mapped(address, uint32_t(path.size() + 1)))
            return FS_FATAL;
        const auto value = ld8(address + uint32_t(path.size()));
        if (!value) break;
        path += char(value);
    }
    if (path.empty() || ("/" + path + "/").find("/../") != std::string::npos)
        return FS_PERMISSION_ERROR;
    gp = by_slot ? save_path(arg(c, 2), path) :
         normalize(path.front() == '/' ? path : cwd(arg(c, 0)) + "/" + path);
    if (!gp.starts_with("/vol/save/")) return FS_PERMISSION_ERROR;
    return FS_OK;
}

// Keep operations on a single account or the common directory. A directory
// handle may have been opened under the persistent ID instead of the slot.
std::string save_volume(const std::string& hp) {
    const auto path = fold_save_name(hp.substr(hle_fs::save_root().size() + 1));
    const auto head = path.substr(0, path.find('/'));
    return head == "user" || head == "common" || head == "shared" ? head : "";
}

int32_t change_save(Cpu* c, SaveOp op, bool by_slot) {
    if (!valid_client_args(c)) return FS_FATAL;
    if (by_slot && !local_slot(arg(c, 2))) return FS_NOT_FOUND;
    std::string gp, next;
    if (auto error = save_argument(c, by_slot ? 3 : 2, by_slot, gp)) return error;
    if (op == SaveOp::Rename) {
        if (auto error = save_argument(c, 3, false, next)) return error;
    }
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    const auto hp = host_path(gp);
    if (!valid_save_target(hp)) return FS_PERMISSION_ERROR;
    const auto volume = save_volume(hp);
    const auto base = hle_fs::save_root() + "/" + volume;
    if (volume == "shared") return FS_PERMISSION_ERROR;
    std::error_code ec;
    if (op == SaveOp::MakeDir) {
        // Create the implicit account mount only. Missing intermediate game
        // directories are reported to the caller.
        if (by_slot && hp != base) {
            std::filesystem::create_directory(base, ec);
            if (ec) return fs_error(ec.value());
        }
        const bool created = std::filesystem::create_directory(hp, ec);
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
    return FS_OK;
}

int32_t append_file(Cpu* c) {
    if (!valid_client_args(c)) return FS_FATAL;
    const auto size = arg(c, 2), count = arg(c, 3), handle = arg(c, 4);
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    auto it = g_files.find(handle);
    if (it == g_files.end() || it->second.destination.empty()) return FS_ACCESS_ERROR;
    auto& file = it->second;
    if (file.failed) return FS_ACCESS_ERROR;
    if (!size || !count) return 0;
    auto failed = [&](int32_t error) { file.failed = true; return error; };
    const uint64_t bytes = uint64_t(size) * count;
    if (bytes > UINT32_MAX || count > INT32_MAX) return failed(FS_FILE_TOO_BIG);
    const int fd = fileno(file.f);
    struct stat status{};
    if (std::fflush(file.f) || fstat(fd, &status)) return failed(fs_error(errno));
    const uint64_t length = uint64_t(status.st_size) + bytes;
    if (length > UINT32_MAX) return failed(FS_FILE_TOO_BIG);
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

int32_t get_save_space(Cpu* c) {
    const auto output = arg(c, 3);
    if (!valid_client_args(c) || !cafe_sync::mapped(output, 8)) return FS_FATAL;
    if (!local_slot(arg(c, 2))) return FS_NOT_FOUND;
    uint64_t available;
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
    st64(output, available);
    return FS_OK;
}
