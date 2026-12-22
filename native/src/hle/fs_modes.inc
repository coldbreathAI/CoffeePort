// SPDX-License-Identifier: MPL-2.0
// Guest permissions live for one title session. FAT cannot represent the Cafe
// owner/group/other fields. Never call chmod or relax the host volume policy.
namespace modes {
constexpr uint32_t all = 0x777, initial = 0x666;
std::unordered_map<std::string, uint32_t> entries;

// All calls hold g_fs_mutex. Key by the resolved path, so aliases of a save
// or a temporary file see the same rights regardless of the opening service.
uint32_t get(const std::string& path) {
    auto it = entries.find(fold_save_name(path));
    return it == entries.end() ? initial : it->second;
}
void set(const std::string& path, uint32_t value) {
    const auto key = fold_save_name(path);
    if (value == initial) entries.erase(key);
    else entries[key] = value;
}
bool permits(const std::string& path, const std::string& mode) {
    const auto bits = get(path);
    if (mode.find_first_of("r+") != std::string::npos && !(bits & 0x400)) return false;
    return mode.find_first_of("wa+") == std::string::npos || (bits & 0x200);
}
void move(const std::string& from, const std::string& to = {}) {
    const auto source = fold_save_name(from), target = fold_save_name(to);
    std::vector<std::pair<std::string, uint32_t>> moved;
    for (auto it = entries.begin(); it != entries.end();) {
        if (it->first != source && !it->first.starts_with(source + "/")) { ++it; continue; }
        if (!to.empty()) moved.emplace_back(target + it->first.substr(source.size()), it->second);
        it = entries.erase(it);
    }
    for (const auto& pair : moved) entries.insert_or_assign(pair.first, pair.second);
}
int32_t change(const std::string& path, uint32_t value, uint32_t mask) {
    if ((mask | value) & ~all) return FS_FATAL;
    const bool temp = fs_temp::guest_path(path);
    if (!temp && !writable_path(path)) return FS_PERMISSION_ERROR;
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    const auto hp = host_path(path);
    if (hp.empty()) return FS_NOT_FOUND;
    if (!temp && (!valid_save_target(hp) || save_volume(hp).empty() || save_volume(hp) == "shared"))
        return FS_PERMISSION_ERROR;
    struct stat status{};
    if (stat(hp.c_str(), &status)) return fs_error(errno);
    set(hp, (get(hp) & ~mask) | (value & mask));
    return FS_OK;
}
} // namespace modes
