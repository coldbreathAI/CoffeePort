// SPDX-License-Identifier: MPL-2.0
// Synchronous Cafe FSA service. ABI and result codes follow the public
// devkitPro/wut filesystem_fsa.h and filesystem.h declarations.
namespace fsa {
constexpr int32_t not_init = -0x30001, busy = -0x30002, end_file = -0x30005;
constexpr int32_t max_clients = -0x30012, unsupported = -0x30020;
constexpr int32_t invalid_param = -0x30021, invalid_path = -0x30022, invalid_buffer = -0x30023;
constexpr int32_t invalid_client = -0x30025, invalid_file = -0x30026, invalid_dir = -0x30027;
struct Client {
    std::string directory = "/vol/content";
    unsigned active = 0;
    uint32_t guest = 0;
    std::vector<std::string> registered;
};
std::mutex mutex;
std::unordered_map<uint32_t, Client> clients;
uint32_t next_client = 1;
bool initialized = false;

// Never hold a registry lock across host I/O. A concurrent delete observes
// the request count and cannot recycle the client or its working directory.
struct Request {
    uint32_t client;
    std::string base;
    int32_t error = 0;
    explicit Request(uint32_t id) : client(id) {
        std::lock_guard lk(mutex);
        const auto it = clients.find(id);
        if (!initialized) error = not_init;
        else if (it == clients.end()) error = invalid_client;
        else {
            ++it->second.active;
            base = it->second.directory;
            fsa_owner = id;
        }
    }
    ~Request() {
        if (error) return;
        fsa_owner = 0;
        std::lock_guard lk(mutex);
        --clients.at(client).active;
    }
    int32_t path(uint32_t ptr, std::string& result) const {
        std::string name;
        if (!snapshot_string(ptr, 0x280, name) || name.empty()) return invalid_path;
        if (("/" + name + "/").find("/../") != std::string::npos) return invalid_path;
        result = normalize(name.front() == '/' ? name : base + "/" + name);
        if (result.empty() || host_path_exact(result).empty()) return invalid_path;
        // Only the local account and common namespace are directly addressable.
        if (writable_path(result)) {
            const auto hp = host_path_exact(result);
            if (!valid_save_target(hp) || save_volume(hp).empty() || save_volume(hp) == "shared")
                return fs_errors::fsa_error(FS_PERMISSION_ERROR);
        }
        return 0;
    }
};

int32_t result(int32_t status) {
    if (status >= 0) return status; // Reads, writes and appends return element counts.
    return status == FS_FATAL ? invalid_param : fs_errors::fsa_error(status);
}

int32_t add(uint32_t attach) {
    std::lock_guard lk(mutex);
    if (!initialized) return not_init;
    if (attach) return unsupported; // No secondary device attach notifications.
    if (clients.size() >= 64) return max_clients;
    // Keep service IDs outside the mapped guest address space.
    uint32_t id;
    do { id = 0x50000000u | (next_client++ & 0xFFFFFFu); } while (clients.contains(id));
    clients.emplace(id, Client{});
    return int32_t(id);
}

int32_t remove_client(uint32_t id) {
    std::lock_guard lk(mutex);
    if (!initialized) return not_init;
    auto it = clients.find(id);
    if (it == clients.end()) return invalid_client;
    if (it->second.active) return busy;
    std::lock_guard files(g_fs_mutex);
    for (const auto& [h, f] : g_files) if (f.owner == id) return busy;
    for (const auto& [h, d] : g_dirs) if (d.owner == id) return busy;
    if (it->second.guest) std::memset(mem::ptr(it->second.guest), 0, 0x210);
    clients.erase(it);
    return 0;
}

bool quota_root(std::string& path) {
    if (path == "/vol/save/80000001" && !hle_fs::separate_persistent_id)
        path = "/vol/save/user";
    return path == "/vol/save" || path == "/vol/save/common" ||
           path == "/vol/save/user" || path == "/vol/save/80000001";
}

int32_t multi_quota(Cpu* c, bool flushing) {
    Request request(arg(c, 0));
    if (request.error) return request.error;
    std::string path;
    if (auto error = request.path(arg(c, 1), path)) return error;
    if (!quota_root(path)) return result(FS_PERMISSION_ERROR);
    auto add_once = [](auto& paths, const auto& item) {
        if (std::find(paths.begin(), paths.end(), item) == paths.end()) paths.push_back(item);
    };
    std::vector<std::string> pending;
    {
        std::lock_guard lk(mutex);
        auto& registered = clients.at(request.client).registered;
        if (!flushing) { add_once(registered, path); return 0; }
        pending.swap(registered);
    }
    // Include the path requested by the caller, then drain this client's
    // registrations. A flush syncs staging files without publishing them.
    add_once(pending, path);
    int32_t status = 0;
    for (const auto& current : pending) {
        if (auto error = save_quota(current, false)) {
            std::lock_guard lk(mutex);
            add_once(clients.at(request.client).registered, current);
            if (!status) status = result(error);
        }
    }
    return status;
}

int32_t dispatch(Cpu* c, AsyncOp op, bool extended = false) {
    Request request(arg(c, 0));
    if (request.error) return request.error;
    // Reuse the same execution primitives as FS. FSA does not use a command
    // block and never publishes an FSAsyncResult or an FSClient error record.
    FsJob job{op, request.client, 0, 0, 0, 0, c->core};
    switch (op) {
        case AsyncOp::Open:
        case AsyncOp::OpenEx:
        case AsyncOp::OpenDir:
        case AsyncOp::StatPath:
        case AsyncOp::ChangeDir:
        case AsyncOp::MakeDir:
        case AsyncOp::Remove:
        case AsyncOp::Rename:
        case AsyncOp::Space:
        case AsyncOp::FlushQuota:
        case AsyncOp::RollbackQuota: {
            if (auto error = request.path(arg(c, 1), job.path)) return error;
            if (op == AsyncOp::Open || op == AsyncOp::OpenEx) {
                if (!snapshot_string(arg(c, 2), 0x10, job.mode)) return invalid_param;
                if (op == AsyncOp::OpenEx) {
                    if (arg(c, 3) & ~0x777u) return invalid_param;
                    job.permission = arg(c, 3);
                    job.flags = arg(c, 4);
                    job.preallocate = arg(c, 5);
                }
                job.output = arg(c, op == AsyncOp::Open ? 3 : 6);
                if (!cafe_sync::mapped(job.output, 4)) return invalid_buffer;
            } else if (op == AsyncOp::StatPath || op == AsyncOp::OpenDir) {
                job.output = arg(c, 2);
                if (!cafe_sync::mapped(job.output, op == AsyncOp::OpenDir ? 4 : 0x64)) return invalid_buffer;
            } else if (op == AsyncOp::MakeDir) {
                if (arg(c, 2) & ~0x777u) return invalid_param;
                job.permission = arg(c, 2);
            } else if (op == AsyncOp::Rename) {
                if (auto error = request.path(arg(c, 2), job.next)) return error;
            } else if (op == AsyncOp::ChangeDir) {
                HostFsCall call;
                struct stat st{};
                if (stat(host_path(job.path).c_str(), &st)) return result(fs_error(errno));
                if (!S_ISDIR(st.st_mode)) return result(FS_NOT_DIR);
                std::lock_guard lk(mutex);
                clients.at(request.client).directory = job.path;
                return 0;
            } else if (op == AsyncOp::Space || op == AsyncOp::FlushQuota || op == AsyncOp::RollbackQuota) {
                if (!(op == AsyncOp::Space && fs_temp::guest_path(job.path)) && !quota_root(job.path))
                    return result(FS_PERMISSION_ERROR);
                if (op == AsyncOp::Space) {
                    job.output = arg(c, 2);
                    if (!cafe_sync::mapped(job.output, 8)) return invalid_buffer;
                }
            }
            break;
        }
        case AsyncOp::GetCwd:
            if (!cafe_sync::mapped(arg(c, 1), arg(c, 2))) return invalid_buffer;
            if (arg(c, 2) <= request.base.size()) return invalid_buffer;
            mem::write_cstr(arg(c, 1), request.base, arg(c, 2));
            return 0;
        case AsyncOp::ReadDir:
        case AsyncOp::RewindDir:
        case AsyncOp::CloseDir: {
            job.handle = arg(c, 1);
            std::lock_guard lk(g_fs_mutex);
            if (g_dirs.find(job.handle) == g_dirs.end()) return invalid_dir;
            if (op == AsyncOp::ReadDir) {
                job.output = arg(c, 2);
                if (!cafe_sync::mapped(job.output, 0x164)) return invalid_buffer;
            }
            break;
        }
        default: {
            const bool positional = op == AsyncOp::ReadAt || op == AsyncOp::WriteAt;
            const bool transfer = positional || op == AsyncOp::Read || op == AsyncOp::Write;
            job.handle = arg(c, transfer ? (positional ? 5 : 4) : 1);
            std::lock_guard lk(g_fs_mutex);
            if (g_files.find(job.handle) == g_files.end()) return invalid_file;
            if (transfer) {
                job.output = arg(c, 1);
                job.size = arg(c, 2);
                job.count = arg(c, 3);
                if (positional) job.pos = arg(c, 4);
                const uint64_t bytes = uint64_t(job.size) * job.count;
                if (bytes > UINT32_MAX || job.count > INT32_MAX) return invalid_param;
                if (bytes && !cafe_sync::mapped(job.output, uint32_t(bytes))) return invalid_buffer;
                if (arg(c, positional ? 6 : 5)) return unsupported;
            } else if (op == AsyncOp::Append) {
                if (extended && arg(c, 4)) return unsupported;
                job.size = arg(c, 2);
                job.count = arg(c, 3);
            } else if (op == AsyncOp::GetPos || op == AsyncOp::Stat) {
                job.output = arg(c, 2);
                if (!cafe_sync::mapped(job.output, op == AsyncOp::Stat ? 0x64 : 4)) return invalid_buffer;
            } else if (op == AsyncOp::SetPos) job.pos = arg(c, 2);
            break;
        }
    }
    const auto status = job.execute(c);
    if (op == AsyncOp::Eof && status == FS_END) return end_file;
    return result(status);
}
} // namespace fsa

#include "fs_ipc.inc"
#include "fs_bind.inc"

HLE(coreinit, FSAInit) {
    std::lock_guard lk(fsa::mutex);
    fsa::initialized = true;
    ret(c, 0);
}
HLE(coreinit, FSAShutdown) {
    std::lock_guard lk(fsa::mutex);
    if (fsa::clients.empty()) {
        fsa::pool::reset_locked();
        fsa::initialized = false;
    }
}
HLE(coreinit, FSAAddClient) { ret(c, fsa::add(arg(c, 0))); }
HLE(coreinit, FSADelClient) { ret(c, fsa::remove_client(arg(c, 0))); }
HLE(coreinit, FSAGetClientNum) {
    std::lock_guard lk(fsa::mutex);
    ret(c, uint32_t(fsa::clients.size()));
}
HLE(coreinit, FSAOpenFile) { ret(c, fsa::dispatch(c, AsyncOp::Open)); }
HLE(coreinit, FSAOpenFileEx) { ret(c, fsa::dispatch(c, AsyncOp::OpenEx)); }
HLE(coreinit, FSACloseFile) { ret(c, fsa::dispatch(c, AsyncOp::Close)); }
HLE(coreinit, FSAReadFile) { ret(c, fsa::dispatch(c, AsyncOp::Read)); }
HLE(coreinit, FSAReadFileWithPos) { ret(c, fsa::dispatch(c, AsyncOp::ReadAt)); }
HLE(coreinit, FSAWriteFile) { ret(c, fsa::dispatch(c, AsyncOp::Write)); }
HLE(coreinit, FSAWriteFileWithPos) { ret(c, fsa::dispatch(c, AsyncOp::WriteAt)); }
HLE(coreinit, FSAGetPosFile) { ret(c, fsa::dispatch(c, AsyncOp::GetPos)); }
HLE(coreinit, FSASetPosFile) { ret(c, fsa::dispatch(c, AsyncOp::SetPos)); }
HLE(coreinit, FSAIsEof) { ret(c, fsa::dispatch(c, AsyncOp::Eof)); }
HLE(coreinit, FSAGetStat) { ret(c, fsa::dispatch(c, AsyncOp::StatPath)); }
HLE(coreinit, FSAGetStatFile) { ret(c, fsa::dispatch(c, AsyncOp::Stat)); }
HLE(coreinit, FSAAppendFile) { ret(c, fsa::dispatch(c, AsyncOp::Append)); }
HLE(coreinit, FSAAppendFileEx) { ret(c, fsa::dispatch(c, AsyncOp::Append, true)); }
HLE(coreinit, FSAFlushFile) { ret(c, fsa::dispatch(c, AsyncOp::Flush)); }
HLE(coreinit, FSATruncateFile) { ret(c, fsa::dispatch(c, AsyncOp::Truncate)); }
HLE(coreinit, FSAOpenDir) { ret(c, fsa::dispatch(c, AsyncOp::OpenDir)); }
HLE(coreinit, FSAReadDir) { ret(c, fsa::dispatch(c, AsyncOp::ReadDir)); }
HLE(coreinit, FSARewindDir) { ret(c, fsa::dispatch(c, AsyncOp::RewindDir)); }
HLE(coreinit, FSACloseDir) { ret(c, fsa::dispatch(c, AsyncOp::CloseDir)); }
HLE(coreinit, FSAChangeDir) { ret(c, fsa::dispatch(c, AsyncOp::ChangeDir)); }
HLE(coreinit, FSAGetCwd) { ret(c, fsa::dispatch(c, AsyncOp::GetCwd)); }
HLE(coreinit, FSAMakeDir) { ret(c, fsa::dispatch(c, AsyncOp::MakeDir)); }
HLE(coreinit, FSARemove) { ret(c, fsa::dispatch(c, AsyncOp::Remove)); }
HLE(coreinit, FSARename) { ret(c, fsa::dispatch(c, AsyncOp::Rename)); }
HLE(coreinit, FSAGetFreeSpaceSize) { ret(c, fsa::dispatch(c, AsyncOp::Space)); }
HLE(coreinit, FSAFlushQuota) { ret(c, fsa::dispatch(c, AsyncOp::FlushQuota)); }
HLE(coreinit, FSARegisterFlushQuota) { ret(c, fsa::multi_quota(c, false)); }
HLE(coreinit, FSAFlushMultiQuota) { ret(c, fsa::multi_quota(c, true)); }
HLE(coreinit, FSAFlushVolume) { ret(c, fsa::dispatch(c, AsyncOp::FlushQuota)); }
HLE(coreinit, FSARollbackQuota) { ret(c, fsa::dispatch(c, AsyncOp::RollbackQuota)); }
HLE(coreinit, FSARollbackVolume) { ret(c, fsa::dispatch(c, AsyncOp::RollbackQuota)); }
HLE(coreinit, FSAMakeQuota) {
    fsa::Request request(arg(c, 0));
    if (request.error) { ret(c, request.error); return; }
    std::string path;
    if (auto error = request.path(arg(c, 1), path)) { ret(c, error); return; }
    // The aligned uint64_t quota follows three words and a pad register.
    ret(c, fsa::result(fs_temp::make_quota(path, arg(c, 2), arg64(c, 7))));
}

#include "fs_volume.inc"
#include "fs_save_meta.inc"
#include "fs_unavailable.inc"

HLE(coreinit, FSOpenFileEx) {
    if (fs_errors::injected(c)) return;
    std::string path, mode;
    if (!valid_client_args(c) || !snapshot_string(arg(c, 2), 0x280, path) ||
        !snapshot_string(arg(c, 3), 0x10, mode) || (arg(c, 4) & ~0x777u)) {
        fs_result(c, FS_FATAL);
        return;
    }
    path = normalize(!path.empty() && path.front() == '/' ? path : cwd(arg(c, 0)) + "/" + path);
    fs_result(c, open_file(path, mode, arg(c, 7), arg(c, 5), arg(c, 6), arg(c, 4)));
}
