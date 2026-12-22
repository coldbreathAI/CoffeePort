// SPDX-License-Identifier: MPL-2.0
// Private scratch mounts. Guest names never determine a host directory.
namespace fs_temp {
struct Volume {
    std::string root, local, global;
    uint32_t limit;
    bool mounted;
};
std::mutex lock;
std::unordered_map<uint64_t, Volume> volumes;
uint64_t sequence = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
unsigned refs = 0;

bool matches(const std::string& path, const std::string& prefix) {
    return path == prefix || path.starts_with(prefix + "/");
}
// Subdirectory quotas exist only inside private temporary volumes. Their
// lifetime matches that of the data. Hold g_fs_mutex for all quota operations.
std::unordered_map<std::string, uint64_t> quotas;
std::string quota_root(const std::string& hp) {
    if (quotas.empty()) return {};
    const auto path = fold_save_name(hp);
    for (const auto& [root, limit] : quotas)
        if (matches(path, fold_save_name(root))) return root;
    return {};
}
void stat_quota(const std::string& hp, uint32_t out) {
    const auto root = quota_root(hp);
    if (root.empty() || fold_save_name(root) != fold_save_name(hp)) return;
    st32(out, ld32(out) | 0x60000000u); // FS_STAT_QUOTA
    st64(out + 0x18, quotas.at(root));
}
bool guest_path(const std::string& path) {
    return path.starts_with("/vol/temp/") || path.starts_with("/vol/storage_mlc01/usr/tmp/app/");
}
std::string resolve(const std::string& path) {
    std::lock_guard lk(lock);
    for (const auto& [id, v] : volumes) {
        if (!v.mounted) continue;
        const auto& base = matches(path, v.local) ? v.local : v.global;
        if (!matches(path, base)) continue;
        std::string hp = v.root;
        for (size_t i = base.size(); i < path.size();) {
            const auto end = path.find('/', i + 1);
            const auto part = path.substr(i + 1, end - i - 1);
            if (part.empty() || part.ends_with(' ') || part.ends_with('.') ||
                part.find_first_of(":\\") != std::string::npos) return {};
            hp += "/" + part;
#ifndef __SWITCH__
            std::error_code ec;
            if (std::filesystem::is_symlink(std::filesystem::symlink_status(hp, ec)) ||
                (ec && ec != std::errc::no_such_file_or_directory)) return {};
#endif
            i = end;
        }
        return hp;
    }
    return {};
}

int32_t create(uint32_t limit, uint32_t preference, uint32_t out) {
    if (preference > 1 || !cafe_sync::mapped(out, 8)) return FS_FATAL;
    HostFsCall call;
    std::lock_guard lk(lock);
    if (!refs) return FS_FATAL;
    if (volumes.size() >= 32) return -3;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        const uint64_t id = ++sequence;
        char name[17];
        std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(id));
        Volume v{std::string("./.coffee-temp-") + name, std::string("/vol/temp/") + name,
                 std::string("/vol/storage_mlc01/usr/tmp/app/") + name, limit, true};
        std::error_code ec;
        if (!std::filesystem::create_directory(v.root, ec)) {
            if (ec && ec != std::errc::file_exists) return fs_error(ec.value());
            continue;
        }
        volumes.emplace(id, std::move(v));
        st64(out, id);
        return FS_OK;
    }
    return FS_EXISTS;
}

int32_t get_path(uint64_t id, std::string& path, bool global = false, bool mounted = true) {
    std::lock_guard lk(lock);
    if (!refs) return FS_FATAL;
    auto it = volumes.find(id);
    if (it == volumes.end() || (mounted && !it->second.mounted)) return FS_NOT_FOUND;
    path = global ? it->second.global : it->second.local;
    return FS_OK;
}
bool describe(const std::string& path, std::string& mount, uint32_t& limit) {
    std::lock_guard lk(lock);
    for (const auto& [id, volume] : volumes) {
        if (!volume.mounted || (!matches(path, volume.local) && !matches(path, volume.global))) continue;
        mount = matches(path, volume.local) ? volume.local : volume.global;
        limit = volume.limit;
        return true;
    }
    return false;
}

// Caller holds both the handle lock and the registry lock. Only release a
// directory this process created exclusively. No guest path reaches remove_all.
int32_t detach(const Volume& v, bool destroy) {
    for (const auto& [h, file] : g_files)
        if (matches(file.path, v.local) || matches(file.path, v.global)) return FS_ALREADY_OPEN;
    for (const auto& [h, dir] : g_dirs)
        if (matches(dir.path, v.root)) return FS_ALREADY_OPEN;
    if (destroy) {
        if (!v.root.starts_with("./.coffee-temp-") || v.root.size() != 31) return FS_PERMISSION_ERROR;
        std::error_code ec;
        std::filesystem::remove_all(v.root, ec);
        if (ec) return fs_error(ec.value());
        modes::move(v.root);
        std::erase_if(quotas, [&](const auto& item) { return matches(item.first, v.root); });
    }
    return FS_OK;
}
int32_t mount(uint64_t id, bool enable, bool destroy = false) {
    HostFsCall call;
    std::scoped_lock lk(g_fs_mutex, lock);
    if (!refs) return FS_FATAL;
    auto it = volumes.find(id);
    if (it == volumes.end()) return FS_NOT_FOUND;
    if (!enable) {
        if (auto error = detach(it->second, destroy)) return error;
    }
    if (destroy) volumes.erase(it);
    else it->second.mounted = enable;
    return FS_OK;
}
void shutdown() {
    HostFsCall call;
    std::scoped_lock lk(g_fs_mutex, lock);
    if (!refs || --refs) return;
    for (auto it = volumes.begin(); it != volumes.end();) {
        if (detach(it->second, true) == FS_OK) it = volumes.erase(it);
        else ++it;
    }
}

int32_t remaining(const std::string& root, uint64_t& available) {
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const auto info = it->symlink_status(ec);
        if (ec) break;
        if (!std::filesystem::is_regular_file(info)) continue;
        const auto bytes = it->file_size(ec);
        if (ec) break;
        available -= std::min<uint64_t>(available, bytes);
    }
    return ec ? FS_ACCESS_ERROR : FS_OK;
}

// Growth must fit both the overall scratch budget and the optional subquota.
int32_t space_locked(const std::string& path, uint64_t& available) {
    const auto hp = resolve(path);
    if (hp.empty()) return FS_NOT_FOUND;
    std::lock_guard lk(lock);
    for (const auto& [id, v] : volumes) {
        if (!matches(path, v.local) && !matches(path, v.global)) continue;
        if (!v.mounted) return FS_NOT_FOUND;
        available = v.limit;
        if (auto error = remaining(v.root, available)) return error;
        if (const auto root = quota_root(hp); !root.empty()) {
            uint64_t left = quotas.at(root);
            if (auto error = remaining(root, left)) return error;
            available = std::min(available, left);
        }
        return FS_OK;
    }
    return FS_NOT_FOUND;
}
int32_t space(const std::string& path, uint32_t output) {
    if (!cafe_sync::mapped(output, 8)) return FS_FATAL;
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    uint64_t bytes;
    if (auto error = space_locked(path, bytes)) return error;
    st64(output, bytes);
    return FS_OK;
}
int32_t make_quota(const std::string& path, uint32_t mode, uint64_t bytes) {
    if (!guest_path(path)) return FS_UNSUPPORTED;
    if (!bytes || (mode & ~modes::all)) return FS_FATAL;
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    const auto hp = resolve(path);
    if (hp.empty() || hp.find('/', 2) == std::string::npos) return FS_PERMISSION_ERROR;
    if (quotas.contains(hp)) return FS_EXISTS;
    if (!quota_root(hp).empty()) return FS_UNSUPPORTED;
    uint64_t available;
    if (auto error = space_locked(path, available)) return error;
    if (bytes > available) return FS_STORAGE_FULL;
    std::error_code ec;
    if (!std::filesystem::create_directory(hp, ec)) return ec ? fs_error(ec.value()) : FS_EXISTS;
    quotas.emplace(hp, bytes);
    modes::set(hp, mode);
    return FS_OK;
}
int32_t growth(const OpenFile& file, uint64_t length) {
    struct stat status{};
    if (fstat(fileno(file.f), &status)) return FS_ACCESS_ERROR;
    if (length <= uint64_t(status.st_size)) return FS_OK;
    uint64_t available;
    if (auto error = space_locked(file.path, available)) return error;
    return length - status.st_size > available ? FS_STORAGE_FULL : FS_OK;
}
int32_t open(const std::string& path, const std::string& mode, uint32_t output, bool writing,
             uint32_t create_mode) {
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    const auto hp = resolve(path);
    if (hp.empty()) return FS_NOT_FOUND;
    if (save_in_use(hp)) return FS_ALREADY_OPEN;
    struct stat status{};
    const bool present = !stat(hp.c_str(), &status);
    if (present && S_ISDIR(status.st_mode)) return FS_NOT_FILE;
    if (present && !modes::permits(hp, mode)) return FS_PERMISSION_ERROR;
    const auto m = mode.find('b') == std::string::npos ? mode + "b" : mode;
    auto* f = std::fopen(hp.c_str(), m.c_str());
    if (!f) return fs_error(errno);
    if (!present) modes::set(hp, create_mode);
    const auto h = g_next_handle++;
    g_files[h] = {f, path, m, writing ? hp : "", ""};
    st32(output, h);
    return FS_OK;
}
int32_t change(SaveOp op, const std::string& path, const std::string& next,
               uint32_t create_mode = modes::initial) {
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    const auto hp = resolve(path);
    if (hp.empty() || hp.find('/', 2) == std::string::npos) return FS_PERMISSION_ERROR;
    if (save_in_use(hp)) return FS_ALREADY_OPEN;
    std::error_code ec;
    if (op == SaveOp::MakeDir) {
        const bool ok = std::filesystem::create_directory(hp, ec);
        if (ok && !ec) modes::set(hp, create_mode);
        return ec ? fs_error(ec.value()) : ok ? FS_OK : FS_EXISTS;
    }
    if (op == SaveOp::Remove) {
        const bool ok = std::filesystem::remove(hp, ec);
        if (ok && !ec) {
            modes::move(hp);
            const auto root = quota_root(hp);
            if (!root.empty() && fold_save_name(root) == fold_save_name(hp)) quotas.erase(root);
        }
        return ec ? fs_error(ec.value()) : ok ? FS_OK : FS_NOT_FOUND;
    }
    const auto dest = resolve(next);
    if (!dest.starts_with(hp.substr(0, hp.find('/', 2) + 1))) return FS_PERMISSION_ERROR;
    if (quota_root(hp) != quota_root(dest)) return FS_PERMISSION_ERROR;
    for (const auto& [root, size] : quotas)
        if (matches(fold_save_name(root), fold_save_name(hp))) return FS_PERMISSION_ERROR;
    if (save_in_use(dest)) return FS_ALREADY_OPEN;
    if (std::filesystem::exists(dest, ec)) return FS_EXISTS;
    if (ec) return FS_ACCESS_ERROR;
    std::filesystem::rename(hp, dest, ec);
    if (!ec) modes::move(hp, dest);
    return ec ? fs_error(ec.value()) : FS_OK;
}
} // namespace fs_temp
