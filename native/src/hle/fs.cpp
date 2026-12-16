// SPDX-License-Identifier: MPL-2.0
// Local Cafe volumes. Adapted from OunceWakerHD a11127f and the RDashRes
// mapping in nsmbu-recomp d35573d. /vol/content and /vol/code are read-only.
#include "../platform/filesystem.h"
#include "../runtime.h"
#include "../write_watch.h"
#include "save_root.h"
#include "../coffee_files.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef NEXO_GENERIC
#include "../platform/host.h"
#include "coreinit_generic_range.inc"
#include "os_time.h"
#include <cctype>
#include <condition_variable>
#include <deque>
#include <limits>
#endif
#ifndef _WIN32
#include <strings.h>
#endif

namespace hle_fs {
namespace {
std::mutex g_save_root_mutex;
std::string g_save_root;
std::atomic<bool> g_save_root_set{false};  // an override is set (the world editor's test mode): only then the lock
}  // namespace
void set_save_root(const std::string& dir) {
    std::lock_guard<std::mutex> lk(g_save_root_mutex);
    g_save_root = dir;
    g_save_root_set.store(!dir.empty(), std::memory_order_release);
}
std::string save_root() {
    if (!g_save_root_set.load(std::memory_order_acquire)) return config::save_dir;
    std::lock_guard<std::mutex> lk(g_save_root_mutex);
    return g_save_root.empty() ? config::save_dir : g_save_root;
}
}  // namespace hle_fs

namespace {

enum FSStatus : int32_t {
    FS_OK = 0,
    FS_END = -2,
    FS_ALREADY_OPEN = -4,
    FS_EXISTS = -5,
    FS_NOT_FOUND = -6,
    FS_NOT_FILE = -7,
    FS_NOT_DIR = -8,
    FS_ACCESS_ERROR = -9,
    FS_PERMISSION_ERROR = -10,
    FS_FILE_TOO_BIG = -11,
    FS_STORAGE_FULL = -12,
    FS_MEDIA_ERROR = -17,
    FS_FATAL = -0x400,
};

#ifdef COFFEE_ROUTE_TEST
} // namespace
void coffee_test_io(const char* type, const std::string& path, size_t bytes);
bool coffee_test_watched(const std::string& path);
void coffee_test_range(int64_t start, size_t count);
namespace {
#endif
struct OpenFile {
    FILE* f;
    std::string path;  // guest path
    std::string mode;
    std::string destination;  // nonempty only while staging a save write
    std::string staging;
    bool failed = false;
    const coffee_files::Blob* resident = nullptr;
    uint64_t cursor = 0;
    coffee_files::Record* usage = nullptr;
#ifdef COFFEE_ROUTE_TEST
    bool reported = false;
    void report_read(size_t bytes) {
        if (coffee_test_watched(path)) {
            const int64_t end = tell();
            if (end >= int64_t(bytes)) coffee_test_range(end - int64_t(bytes), bytes);
        }
        if (!reported && bytes) {
            reported = true;
            coffee_test_io("read", path, bytes);
        }
    }
#endif
    int64_t tell() const { return resident ? int64_t(cursor) : host::file_tell(f); }
    bool seek(uint64_t position) {
        if (resident) { cursor=position; return true; }
        return host::file_seek(f,position,SEEK_SET)==0;
    }
};
struct OpenDir {
    DIR* d;
    std::string path;  // host path
    std::string gpath;
    uint32_t read = 0;  // entries returned so far
};

std::mutex g_cwd_mutex;
std::unordered_map<uint32_t, std::string> g_cwd;
std::string cwd(uint32_t client) {
    std::lock_guard<std::mutex> lk(g_cwd_mutex);
    auto it = g_cwd.find(client);
    return it == g_cwd.end() ? "/vol/content" : it->second;
}

// Resolve dot components before selecting a volume. Never let a relative
// name or a device prefix escape into another directory on the SD card.
std::string normalize(std::string path) {
    if (path.empty() || path.front() != '/' || path.find_first_of(":\\") != std::string::npos) return {};
    std::string out;
    for (size_t i = 1; i < path.size();) {
        size_t end = path.find('/', i);
        const auto component = path.substr(i, end - i);
        if (component == "..") {
            if (out.empty()) return {};
            out.resize(out.find_last_of('/'));
        } else if (!component.empty() && component != ".") {
            out += "/" + component;
        }
        if (end == std::string::npos) break;
        i = end + 1;
    }
    return out;
}

std::string fs_path(Cpu* c) {
    const auto name = mem::read_cstr(arg(c, 2));
    return normalize(!name.empty() && name[0] == '/' ? name : cwd(arg(c, 0)) + "/" + name);
}

std::mutex g_fs_mutex;
std::unordered_map<uint32_t, OpenFile> g_files;
std::unordered_map<uint32_t, OpenDir> g_dirs;
uint32_t g_next_handle = 1;

// host file system calls and their time (fs_stats: the renderer's stats and hitch reports). Each
// call releases the caller's emulated core while the host works: on the Switch an SD card access
// can take milliseconds, and another guest thread of that core (the audio ones on core 0) runs.
std::atomic<uint64_t> g_fs_calls{0}, g_fs_ns{0};
struct HostFsCall : BlockingScope {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~HostFsCall() {
        g_fs_calls.fetch_add(1, std::memory_order_relaxed);
        g_fs_ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count(),
                          std::memory_order_relaxed);
    }
};

std::string host_path_exact(const std::string& guest) {
    const auto path = normalize(guest);
    auto map = [&](const char* prefix, const std::string& root) -> std::string {
        const size_t n = strlen(prefix);
        if (path.compare(0, n, prefix) || (path.size() > n && path[n] != '/')) return {};
        return root + path.substr(n);
    };
    if (auto hp = map("/vol/content", config::game_dir + "/content"); !hp.empty()) return hp;
    if (auto hp = map("/vol/code", config::game_dir + "/code"); !hp.empty()) return hp;
    if (auto hp = map("/vol/meta", config::game_dir + "/meta"); !hp.empty()) return hp;
#ifdef NEXO_GENERIC
    if (auto hp = map("/vol/aoc", config::game_dir + "/aoc"); !hp.empty()) return hp;
#else
    if (auto hp = map("/vol/aoc/0010", config::game_dir + "/content/RDashRes"); !hp.empty()) return hp;
#endif
#ifdef NEXO_GENERIC
    // FS clients can construct the same path that nn_save opens through slot 1.
    if (auto hp = map("/vol/save/80000001", hle_fs::save_root() + "/user"); !hp.empty()) return hp;
#endif
    if (auto hp = map("/vol/save", hle_fs::save_root()); !hp.empty()) return hp;
    if (auto hp = map("/vol/storage_mlc01/sys/title", config::game_dir + "/mlc01/sys/title"); !hp.empty()) return hp;
    return map("/vol/storage_mlc01/usr/save", hle_fs::save_root() + "/shared");
}

#ifndef _WIN32
// Wii U volumes are case-insensitive (the game asks for Common/Audiores, the disc folder is AudioRes);
// case-sensitive host file systems (Linux, case-sensitive APFS) need the path resolved one component
// at a time. Exact matches cost one stat(); resolved directories are cached. Components that don't
// exist yet (new save files) keep the guest's spelling.
std::string resolve_case(const std::string& p) {
    struct stat st;
    if (stat(p.c_str(), &st) == 0) return p;
    static std::mutex mu;
    static std::unordered_map<std::string, std::string> dirs;  // lower-cased dir path -> host dir path
    std::lock_guard<std::mutex> lk(mu);
    auto lower = [](std::string s) { for (char& ch : s) ch = (char)tolower((unsigned char)ch); return s; };
    std::string cur = p.compare(0, 1, "/") == 0 ? "/" : "";
    size_t pos = cur.size();
    while (pos <= p.size()) {
        size_t e = p.find('/', pos);
        if (e == std::string::npos) e = p.size();
        std::string comp = p.substr(pos, e - pos);
        pos = e + 1;
        if (comp.empty()) { if (e == p.size()) break; continue; }
        std::string base = cur.empty() ? "" : (cur == "/" ? "/" : cur + "/");
        std::string cand = base + comp;
        std::string key = lower(cand);
        if (auto it = dirs.find(key); it != dirs.end()) { cur = it->second; continue; }
        if (stat(cand.c_str(), &st) != 0) {
            std::string found;
            if (DIR* d = opendir(cur.empty() ? "." : cur.c_str())) {
                while (dirent* de = readdir(d))
                    if (!strcasecmp(de->d_name, comp.c_str())) { found = de->d_name; break; }
                closedir(d);
            }
            if (found.empty()) return cand + (e < p.size() ? p.substr(e) : "");  // not there: keep the rest as asked
            cand = base + found;
        }
        if (e < p.size()) dirs[key] = cand;  // only directories are cached
        cur = cand;
    }
    return cur;
}
#endif

std::string host_path(const std::string& guest) {
#ifdef _WIN32
    return host_path_exact(guest);  // Windows file systems are case-insensitive
#else
    return resolve_case(host_path_exact(guest));
#endif
}

bool make_parent_dirs(const std::string& path) {
    if (path.empty()) return false;
    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    std::filesystem::create_directories(parent,ec);
    return !ec;
}

bool exists_file(const std::string& p) {
    struct stat st{};
    return stat(p.c_str(), &st) == 0 && !S_ISDIR(st.st_mode);
}

// Save replacement uses two renames, including on FAT volumes where renaming
// onto an existing file is unsupported. Keep one previous good generation.
std::string backup_path(const std::string& hp) { return hp + ".nexo-prev"; }
void recover_save(const std::string& hp) {
    const auto backup = backup_path(hp);
    if (!exists_file(hp) && exists_file(backup) && !std::rename(backup.c_str(), hp.c_str()))
        LOG("[save] recovered interrupted commit %s", hp.c_str());
}

bool sync_save(FILE* f) {
    if (std::fflush(f)) return false;
    if (host::flush_file(f)) return true;
    return errno == ENOSYS || errno == ENOTSUP;
}

bool commit_save(const OpenFile& file) {
    const auto& hp = file.destination;
    const auto backup = backup_path(hp);
    const bool prior = exists_file(hp);
    if (prior) {
        if (exists_file(backup) && std::remove(backup.c_str())) return false;
        if (std::rename(hp.c_str(), backup.c_str())) return false;
    }
    if (std::rename(file.staging.c_str(), hp.c_str())) {
        if (prior) std::rename(backup.c_str(), hp.c_str());
        return false;
    }
    return true;
}

bool writable_path(const std::string& name) {
    return name.starts_with("/vol/save/") || name.starts_with("/vol/storage_mlc01/usr/save/");
}

std::string save_path(uint32_t slot, const std::string& p) {
    std::string base = slot == 0xFF ? "/vol/save/common" : "/vol/save/user";
    const auto result = normalize(base + "/" + p);
    return result == base || result.starts_with(base + "/") ? result : std::string{};
}

#ifdef NEXO_GENERIC
#include "fs_save.inc"
#endif

#ifdef NEXO_GENERIC
// FSTime is a count of microseconds from 1980, not the OSTime tick count
// from 2000. Unsupported or absent host timestamps use Cafe's zero value.
static constexpr int64_t kFsUnixEpoch = 315532800;
static constexpr int64_t kFsEpochDelta = os_time::kUnixTo2000 - kFsUnixEpoch;
static uint64_t fs_modified(int64_t unix_seconds) {
    if (unix_seconds < kFsUnixEpoch || unix_seconds > os_time::kUnixTo2000 + INT64_MAX / os_time::kTicksPerSec)
        return 0;
    return uint64_t(unix_seconds - kFsUnixEpoch) * 1000000;
}
#endif
void fill_stat(uint32_t out, const struct stat& st, uint64_t size = UINT64_MAX) {
    memset(mem::ptr(out), 0, 0x64);
    bool dir = S_ISDIR(st.st_mode);
    if (size == UINT64_MAX) size = (uint64_t)st.st_size;
    st32(out + 0x00, dir ? 0x80000000u : 0x01000000u);
    st32(out + 0x04, 0x666);
    st32(out + 0x10, dir ? 0 : (uint32_t)size);
    st32(out + 0x14, dir ? 0 : (uint32_t)size);
#ifdef NEXO_GENERIC
    // Do not expose a POSIX status-change time as a file creation time.
    st64(out + 0x2C, fs_modified(st.st_mtime));
#endif
}
int32_t open_file(const std::string& gpath, const std::string& mode, uint32_t out_handle) {
    if (mode.empty() || mode.find_first_not_of("rwa+b") != std::string::npos || !out_handle)
        return FS_ACCESS_ERROR;
    const bool writing = mode.find_first_of("wa+") != std::string::npos;
    const bool is_save = writable_path(gpath);
    if (writing && !is_save) return FS_PERMISSION_ERROR;
    const auto hp = host_path(gpath);
    if (hp.empty() || hp.ends_with(".nexo-prev") || hp.ends_with(".nexo-writing")) return FS_ACCESS_ERROR;
#ifdef NEXO_GENERIC
    if (is_save && !valid_save_target(hp)) return FS_PERMISSION_ERROR;
#endif
    const auto actual = writing ? hp + ".nexo-writing" : hp;
    const auto m = mode.find('b') == std::string::npos ? mode + "b" : mode;
    HostFsCall call;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    if (is_save) recover_save(hp);
    if (writing) {
        for (const auto& [id, file] : g_files)
            if (file.destination == hp) return FS_ACCESS_ERROR;
        if (!make_parent_dirs(hp)) return FS_ACCESS_ERROR;
        if (exists_file(actual) && std::remove(actual.c_str())) return FS_ACCESS_ERROR;
        if (m.front() != 'w' && exists_file(hp)) {
            std::error_code ec;
            if (!std::filesystem::copy_file(hp, actual, ec)) return FS_ACCESS_ERROR;
        }
    }
    FILE* f = fopen(actual.c_str(), m.c_str());
    if (!f) {
        const int error = errno;  // diagnostics can change errno
        if (writing || gpath.find("storage_mlc") != std::string::npos)
            LOG("[fs] open failed %s mode=%s errno=%d", gpath.c_str(), m.c_str(), error);
#ifdef NEXO_GENERIC
        return fs_error(error);
#else
        return (error == ENOENT) ? FS_NOT_FOUND : FS_ACCESS_ERROR;
#endif
    }
    const auto handle = g_next_handle++;
    g_files[handle] = {f, gpath, m, writing ? hp : "", writing ? actual : ""};
    // Keep the real file descriptor for FSGetStatFile and the original close
    // path. Only read-only game content is resident. Saves always use the SD.
    if (!writing && !is_save && m=="rb") {
        g_files[handle].resident=coffee_files::cache.find(hp);
        g_files[handle].usage=coffee_files::usage.lookup(hp);
    }
    st32(out_handle, handle);
    TRACE("[fs] open %s %s -> %u", gpath.c_str(), m.c_str(), handle);
    return FS_OK;
}

int32_t stat_path(const std::string& gpath, uint32_t out) {
    const auto hp = host_path(gpath);
    if (hp.empty() || !out) return FS_NOT_FOUND;
    HostFsCall call;
    if (writable_path(gpath)) {
#ifdef NEXO_GENERIC
        if (!valid_save_target(hp)) return FS_PERMISSION_ERROR;
#endif
        std::lock_guard<std::mutex> lk(g_fs_mutex);
        recover_save(hp);
    }
    struct stat st{};
    if (stat(hp.c_str(), &st) != 0) return FS_NOT_FOUND;
    fill_stat(out, st);
    return FS_OK;
}

int32_t read_file(uint32_t handle, uint32_t dst, uint32_t size, uint32_t count,
                  uint64_t pos = UINT64_MAX) {
    if (!size || !count) return 0;
    const uint64_t bytes = uint64_t(size) * count;
    if (!dst || bytes > UINT32_MAX || bytes + dst > (1ull << 32)) return FS_ACCESS_ERROR;
    HostFsCall call;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(handle);
    if (it == g_files.end()) return FS_ACCESS_ERROR;
    auto& file=it->second;
    FILE* f = file.f;
    if (pos != UINT64_MAX && !file.seek(pos)) return FS_ACCESS_ERROR;
    wwatch::HostWrite w(dst, uint32_t(bytes));
    if (file.resident) {
        const auto n=file.resident->read(mem::ptr(dst),file.cursor,size_t(bytes));
        coffee_files::usage.note(file.usage,n,true);
        file.cursor+=n;
#ifdef COFFEE_ROUTE_TEST
        if (n >= size) file.report_read(n);
#endif
        return int32_t(n / size);
    }
#ifdef NEXO_GENERIC
    errno = 0;
#endif
    const auto n = fread(mem::ptr(dst), 1, size_t(bytes), f);
#ifdef NEXO_GENERIC
    const int error = errno;
    const int32_t status = !n && ferror(f) ? fs_error(error) : int32_t(n / size);
#else
    const int32_t status = !n && ferror(f) ? FS_ACCESS_ERROR : int32_t(n / size);
#endif
    coffee_files::usage.note(file.usage,n,false);
#ifdef COFFEE_ROUTE_TEST
    if (status > 0) file.report_read(n);
#endif
    return status;
}

int32_t flush_saves() {
    HostFsCall call;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    int32_t status = FS_OK;
    for (auto& [id, file] : g_files) {
        if (file.destination.empty()) continue;
        if (file.failed || !sync_save(file.f)) {
            file.failed = true;
            status = FS_ACCESS_ERROR;
        }
    }
    return status;
}

int32_t open_dir(const std::string& gpath, uint32_t out_handle) {
    const auto hp = host_path(gpath);
    if (hp.empty() || !out_handle) return FS_NOT_FOUND;
    DIR* d = opendir(hp.c_str());
    TRACE("[fs] opendir %s -> %s", gpath.c_str(), d ? "ok" : "not found");
    if (!d) return FS_NOT_FOUND;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    uint32_t h = g_next_handle++;
    g_dirs[h] = {d, hp, gpath};
    st32(out_handle, h);
    return FS_OK;
}

}  // namespace

bool aoc_content_ready() {
#ifdef NEXO_GENERIC
    std::error_code ec;
    const auto root = host_path("/vol/aoc");
    for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec)) return true;
    return false;
#else
    return exists_file(host_path("/vol/aoc/0010/course_res_pack/1-1.szs"));
#endif
}

void fs_stats(uint64_t& calls, uint64_t& ns) {
    calls = g_fs_calls.load(std::memory_order_relaxed);
    ns = g_fs_ns.load(std::memory_order_relaxed);
}

// ---------------------------------------------------------------- FS
#ifdef NEXO_GENERIC
namespace {
void fs_cancel_pending(uint32_t client, bool drain);

// FSClient and FSCmdBlock embed 64-byte aligned bodies. Store completion
// metadata there rather than keeping stale host records for recycled blocks.
// The FSStatus returned in r3 differs from the underlying FSAStatus.
namespace fs_errors {
constexpr uint32_t client_size = 0x1700, block_size = 0xA80;
constexpr uint32_t last_command = 0x14C4, last_error = 0x15E8;
constexpr uint32_t command_owner = 0x938, command_error = 0x964;
constexpr int32_t storage_full = -0x3001C, media_error = -0x30041;
std::mutex lock;

uint32_t body(uint32_t address) { return (address + 63) & ~63u; }

int32_t fsa_error(int32_t status) {
    if (status >= 0) return 0;  // including successful byte and item counts
    switch (status) {
        case -1: return -0x30003;  // cancelled
        case FS_END: return -0x30004;
        case FS_ALREADY_OPEN: return -0x30015;
        case FS_EXISTS: return -0x30016;
        case FS_NOT_FOUND: return -0x30017;
        case FS_ACCESS_ERROR: return -0x30019;
        case FS_PERMISSION_ERROR: return -0x3001A;
        case FS_STORAGE_FULL: return storage_full;
        case FS_NOT_FILE: return -0x30028;
        case FS_NOT_DIR: return -0x30029;
        case FS_FILE_TOO_BIG: return -0x3002A;
        case FS_MEDIA_ERROR: return media_error;
        default: return FS_FATAL;
    }
}

void record(uint32_t client, uint32_t block, int32_t status) {
    if (!cafe_sync::mapped(client, client_size) || !cafe_sync::mapped(block, block_size)) return;
    const uint32_t owner = body(client), command = body(block);
    const int32_t error = fsa_error(status);
    std::lock_guard hold(lock);
    st32(command + command_owner, owner);
    st32(command + command_error, error);
    st32(owner + last_command, command);
    st32(owner + last_error, error);
}

void reset_client(uint32_t client) {
    if (!cafe_sync::mapped(client, client_size)) return;
    std::lock_guard hold(lock);
    st32(body(client) + last_command, 0);
    st32(body(client) + last_error, 0);
}

int32_t latest(uint32_t client) {
    if (!cafe_sync::mapped(client, client_size)) return 0;
    std::lock_guard hold(lock);
    return int32_t(ld32(body(client) + last_error));
}

int32_t viewer(int32_t error) {
    // Local volumes have no console ErrEula service. Keep the underlying
    // error for media and capacity failures. A missing save, EOF, cancelled
    // job or other normal application error must not trigger a retry dialog.
    return error == storage_full || error == media_error || error == FS_FATAL ? error : 0;
}

int32_t for_command(uint32_t client, uint32_t block) {
    if (!cafe_sync::mapped(client, client_size) || !cafe_sync::mapped(block, block_size)) return 0;
    const uint32_t command = body(block);
    std::lock_guard hold(lock);
    if (ld32(command + command_owner) != body(client)) return 0;
    return viewer(int32_t(ld32(command + command_error)));
}
}  // namespace fs_errors
}
#endif
static void fs_result(Cpu* c, int32_t status) {
#ifdef NEXO_GENERIC
    fs_errors::record(arg(c, 0), arg(c, 1), status);
#endif
    ret(c, status);
}
HLE(coreinit, FSInit) {}
HLE(coreinit, FSShutdown) {}
HLE(coreinit, FSAddClient) {
#ifdef NEXO_GENERIC
    fs_errors::reset_client(arg(c, 0));
#endif
    std::lock_guard<std::mutex> lk(g_cwd_mutex);
    g_cwd[arg(c,0)] = "/vol/content";
    ret(c, FS_OK);
}
HLE(coreinit, FSDelClient) {
#ifdef NEXO_GENERIC
    fs_cancel_pending(arg(c, 0), true);
    fs_errors::reset_client(arg(c, 0));
#endif
    std::lock_guard<std::mutex> lk(g_cwd_mutex);
    g_cwd.erase(arg(c,0));
    ret(c, FS_OK);
}
HLE(coreinit, FSInitCmdBlock) {
#ifdef NEXO_GENERIC
    if (!cafe_sync::mapped(arg(c, 0), fs_errors::block_size)) return;
    std::lock_guard hold(fs_errors::lock);
#endif
    memset(mem::ptr(arg(c, 0)), 0, 0xA80);
}
HLE(coreinit, FSSetCmdPriority) { ret(c, 0); }
HLE(coreinit, FSSetStateChangeNotification) {}
HLE(coreinit, FSGetVolumeState) { ret(c, 1); }  // FS_VOLSTATE_READY
#ifdef NEXO_GENERIC
HLE(coreinit, FSGetLastError) { ret(c, fs_errors::latest(arg(c, 0))); }
HLE(coreinit, FSGetLastErrorCodeForViewer) { ret(c, fs_errors::viewer(fs_errors::latest(arg(c, 0)))); }
HLE(coreinit, FSGetErrorCodeForViewer) { ret(c, fs_errors::for_command(arg(c, 0), arg(c, 1))); }
#else
HLE(coreinit, FSGetLastError) { ret(c, 0); }
HLE(coreinit, FSGetLastErrorCodeForViewer) { ret(c, 0); }
#endif
HLE(coreinit, FSGetCwd) {
    const auto dir = cwd(arg(c, 0));
    if (!arg(c, 2) || arg(c, 3) <= dir.size()) { fs_result(c, FS_ACCESS_ERROR); return; }
    mem::write_cstr(arg(c, 2), dir, arg(c, 3));
    fs_result(c, FS_OK);
}

HLE(coreinit, FSChangeDir) {
    const auto path = fs_path(c), host = host_path(path);
    struct stat st{};
    if (host.empty() || stat(host.c_str(), &st)) { fs_result(c, FS_NOT_FOUND); return; }
    if (!S_ISDIR(st.st_mode)) { fs_result(c, FS_NOT_DIR); return; }
    std::lock_guard<std::mutex> lk(g_cwd_mutex);
    g_cwd[arg(c, 0)] = path;
    fs_result(c, FS_OK);
}

HLE(coreinit, FSOpenFile) { fs_result(c, open_file(fs_path(c), mem::read_cstr(arg(c, 3)), arg(c, 4))); }
HLE(coreinit, FSFlushQuota) { fs_result(c, flush_saves()); }
HLE(coreinit, FSCloseFile) {
    HostFsCall call;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(arg(c, 2));
    if (it == g_files.end()) { fs_result(c, FS_ACCESS_ERROR); return; }
    auto& file = it->second;
    bool ok = !file.failed;
    if (!file.destination.empty() && !sync_save(file.f)) ok = false;
    if (std::fclose(file.f)) ok = false;
    if (!file.destination.empty()) {
        if (ok) ok = commit_save(file);
#ifdef COFFEE_ROUTE_TEST
        if (ok) coffee_test_io("save", file.path, 0);
#endif
        LOG("[save] %s %s", ok ? "committed" : "write failed", file.path.c_str());
    }
    g_files.erase(it);
    fs_result(c, ok ? FS_OK : FS_ACCESS_ERROR);
}

HLE(coreinit, FSReadFile) {
    fs_result(c, read_file(arg(c, 5), arg(c, 2), arg(c, 3), arg(c, 4)));
}

HLE(coreinit, FSReadFileWithPos) {
    // In the Cafe SDK and the combined European title, pos is an unsigned
    // 32-bit file offset in r8 and the handle follows immediately in r9.
    fs_result(c, read_file(arg(c, 6), arg(c, 2), arg(c, 3), arg(c, 4), arg(c, 5)));
}

HLE(coreinit, FSWriteFile) {
    const auto src = arg(c, 2), size = arg(c, 3), count = arg(c, 4);
    if (!size || !count) { fs_result(c, 0); return; }
    HostFsCall call;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(arg(c, 5));
    if (it == g_files.end() || it->second.destination.empty()) { fs_result(c, FS_ACCESS_ERROR); return; }
    auto& file = it->second;
    const uint64_t bytes = uint64_t(size) * count;
    if (!src || bytes > UINT32_MAX || bytes + src > (1ull << 32)) {
        file.failed = true;
        fs_result(c, FS_ACCESS_ERROR);
        return;
    }
#ifdef NEXO_GENERIC
    errno = 0;
#endif
    size_t n = fwrite(mem::ptr(src), 1, size_t(bytes), file.f);
    if (n != bytes || fflush(file.f)) {
        file.failed = true;
#ifdef NEXO_GENERIC
        fs_result(c, fs_error(errno));
        return;
#endif
    }
    fs_result(c, file.failed ? int32_t(FS_ACCESS_ERROR) : int32_t(n / size));
}

HLE(coreinit, FSSetPosFile) {
    HostFsCall call;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(arg(c, 2));
    fs_result(c, it != g_files.end() && it->second.seek(arg(c,3)) ? FS_OK : FS_ACCESS_ERROR);
}
#ifdef NEXO_GENERIC
HLE(coreinit, FSIsEof) {
    HostFsCall call;
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(arg(c, 2));
    if (it == g_files.end()) { fs_result(c, FS_ACCESS_ERROR); return; }
    const auto& file = it->second;
    if (file.resident) {
        fs_result(c, file.cursor >= file.resident->size ? FS_END : FS_OK);
        return;
    }
    // feof() is set only by an attempted read past EOF. A seek or an
    // exact-size read can reach EOF without it. Never consume a byte here.
    const auto pos = file.tell();
    struct stat st{};
    if (pos < 0 || fstat(fileno(file.f), &st) || st.st_size < 0) {
        fs_result(c, FS_ACCESS_ERROR);
        return;
    }
    fs_result(c, uint64_t(pos) >= uint64_t(st.st_size) ? FS_END : FS_OK);
}

HLE(coreinit, FSTimeToCalendarTime) {
    const uint32_t out = arg(c, 2);
    if (!cafe_sync::mapped(out, 40)) return;
    const uint64_t us = arg64(c, 3);
    const int64_t seconds = int64_t(us / 1000000) - kFsEpochDelta;
    const bool valid = seconds <= INT64_MAX / os_time::kTicksPerSec;
    // Convert whole seconds only. A tick does not divide a microsecond
    // exactly, so the two subsecond fields come from the original value.
    const auto t = os_time::to_calendar((valid ? seconds : -kFsEpochDelta) * os_time::kTicksPerSec);
    const int32_t sub = valid ? int32_t(us % 1000000) : 0;
    const int32_t fields[] = {t.sec, t.min, t.hour, t.mday, t.mon, t.year, t.wday, t.yday, sub / 1000, sub % 1000};
    for (unsigned i = 0; i < 10; ++i) st32(out + i * 4, uint32_t(fields[i]));
}
#endif
HLE(coreinit, FSGetStat) { fs_result(c, stat_path(fs_path(c), arg(c, 3))); }
HLE(coreinit, FSGetStatFile) {
#ifdef NEXO_GENERIC
    if (!arg(c, 3) || arg(c, 3) > UINT32_MAX - 0x63) { fs_result(c, FS_ACCESS_ERROR); return; }
    HostFsCall call;
#endif
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_files.find(arg(c, 2));
    struct stat st{};
    if (it == g_files.end() || fstat(fileno(it->second.f), &st) != 0) { fs_result(c, FS_NOT_FOUND); return; }
    fill_stat(arg(c, 3), st);
    fs_result(c, FS_OK);
}
HLE(coreinit, FSOpenDir) { fs_result(c, open_dir(fs_path(c), arg(c, 3))); }

HLE(coreinit, FSReadDir) {
    uint32_t out = arg(c, 3);
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_dirs.find(arg(c, 2));
    if (it == g_dirs.end()) { fs_result(c, FS_NOT_DIR); return; }
    struct dirent* de;
    while ((de = readdir(it->second.d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        struct stat st;
        auto path=it->second.path + "/" + de->d_name;
        if (path.ends_with(".nexo-prev") || path.ends_with(".nexo-writing")) continue;
        if (stat(path.c_str(), &st) != 0) continue;
        fill_stat(out, st);
        mem::write_cstr(out + 0x64, de->d_name, 256);
        it->second.read++;
        fs_result(c, FS_OK);
        return;
    }
    fs_result(c, FS_END);
}

HLE(coreinit, FSCloseDir) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    auto it = g_dirs.find(arg(c, 2));
    if (it != g_dirs.end()) {
        closedir(it->second.d);
        g_dirs.erase(it);
    }
    fs_result(c, FS_OK);
}

#ifdef NEXO_GENERIC
#include "fs_async.inc"

HLE(coreinit, FSAppendFile) { fs_result(c, append_file(c)); }
HLE(coreinit, FSMakeDir) { fs_result(c, change_save(c, SaveOp::MakeDir, false)); }
HLE(coreinit, FSRemove) { fs_result(c, change_save(c, SaveOp::Remove, false)); }
HLE(coreinit, FSRename) { fs_result(c, change_save(c, SaveOp::Rename, false)); }
HLE(nn_save, SAVEMakeDir) { fs_result(c, change_save(c, SaveOp::MakeDir, true)); }
HLE(nn_save, SAVERemove) { fs_result(c, change_save(c, SaveOp::Remove, true)); }
HLE(nn_save, SAVEGetFreeSpaceSize) { fs_result(c, get_save_space(c)); }
#endif

// ---------------------------------------------------------------- nn_save
// Saves live in <save dir>/<account slot or "common">/<path>
HLE(nn_save, SAVEInit) { ret(c, 0); }
HLE(nn_save, SAVEShutdown) {}
HLE(nn_save, SAVEInitSaveDir) {
    ret(c, make_parent_dirs(host_path(save_path(arg(c, 0), "x"))) ? FS_OK : FS_ACCESS_ERROR);
}
HLE(nn_save, SAVEFlushQuota) { fs_result(c, flush_saves()); }
HLE(nn_save, SAVEOpenFile) {
    fs_result(c, open_file(save_path(arg(c, 2), mem::read_cstr(arg(c, 3))), mem::read_cstr(arg(c, 4)), arg(c, 5)));
}
HLE(nn_save, SAVEGetStat) { fs_result(c, stat_path(save_path(arg(c, 2), mem::read_cstr(arg(c, 3))), arg(c, 4))); }
HLE(nn_save, SAVEOpenDir) {
    std::string gp = save_path(arg(c, 2), mem::read_cstr(arg(c, 3)));
    if (!gp.empty()) make_parent_dirs(host_path(gp) + "/");
    fs_result(c, open_dir(gp, arg(c, 4)));
}

static void shared_path(Cpu* c, bool save) {
    char base[112];
    snprintf(base, sizeof base, save ? "/vol/storage_mlc01/usr/save/%08x/%08x/user/common" :
              "/vol/storage_mlc01/sys/title/%08x/%08x/content", arg(c,0), arg(c,1));
    const auto rel = arg(c,2) ? mem::read_cstr(arg(c,2)) : std::string{};
    const auto path = normalize(std::string(base) + "/" + rel);
    if (!arg(c,3) || arg(c,4) <= path.size() || (path != base && !path.starts_with(std::string(base)+"/"))) {
        ret(c, FS_ACCESS_ERROR);
        return;
    }
    mem::write_cstr(arg(c,3), path, arg(c,4));
    ret(c, FS_OK);
}
HLE(nn_save, SAVEGetSharedDataTitlePath) { shared_path(c, false); }
HLE(nn_save, SAVEGetSharedSaveDataPath) { shared_path(c, true); }

// ---------------------------------------------------------------- save states: open files
#include <algorithm>
#include <vector>

#include "../savestate.h"
#include "../state_file_section.h"
void fs_ss_save(ss::Writer& w) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    w.u32(g_next_handle);
    std::vector<uint32_t> keys;
    for (auto& [h, f] : g_files) keys.push_back(h);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t h : keys) {
        OpenFile& f = g_files[h];
        w.u32(h);
        w.str(f.path);
        w.str(f.mode);
        w.u64((uint64_t)f.tell());
    }
    keys.clear();
    for (auto& [h, d] : g_dirs) keys.push_back(h);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t h : keys) {
        w.u32(h);
        w.str(g_dirs[h].gpath);
        w.u32(g_dirs[h].read);
    }
}

bool fs_ss_check(ss::Reader r,std::string& why) {return ss::check_file_section(r,why);}

void fs_ss_load(ss::Reader& r) {
    std::lock_guard<std::mutex> lk(g_fs_mutex);
    uint32_t next = r.u32();
    for (auto& [h, f] : g_files) fclose(f.f);
    g_files.clear();
    for (auto& [h, d] : g_dirs) closedir(d.d);
    g_dirs.clear();
    uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t h = r.u32();
        std::string gp = r.str(), mode = r.str();
        uint64_t pos = r.u64();
        // reopening must not truncate or create: writers continue in update mode
        // A restored state cannot safely reconstruct an uncommitted write.
        if (mode.find_first_of("wa+") != std::string::npos) continue;
        FILE* f = fopen(host_path(gp).c_str(), "rb");
        if (!f) continue;
        if (host::file_seek(f,pos,SEEK_SET)) { fclose(f); continue; }
        g_files[h] = {f, gp, "rb", {}, {}};
    }
    n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t h = r.u32();
        std::string gp = r.str();
        uint32_t read = r.u32();
        DIR* d = opendir(host_path(gp).c_str());
        if (!d) continue;
        OpenDir od{d, host_path(gp), gp, 0};
        while (od.read < read) {
            struct dirent* de = readdir(d);
            if (!de) break;
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            od.read++;
        }
        g_dirs[h] = od;
    }
    g_next_handle = std::max(g_next_handle, next);
}
