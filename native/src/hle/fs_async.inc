// SPDX-License-Identifier: MPL-2.0
// Included by fs.cpp in the generic engine. The callback data, paths
// and mode can all be on a temporary guest stack. Snapshot them at submit.
#include "../service_callback.h"
extern "C" void imp_coreinit_OSSendMessage(Cpu*);

namespace {
int32_t volume_info(const std::string&, uint32_t);
int32_t directory_size(const std::string&, uint32_t, bool);
namespace fs_bind {
int32_t source(uint32_t, uint32_t);
int32_t mount_card(const std::string&, uint32_t);
int32_t bind(std::string, const std::string&);
int32_t unbind(const std::string&, bool);
}
enum class AsyncOp {
    Open, OpenEx, Close, Stat, StatPath, Read, ReadAt, Write, WriteAt, GetPos, SetPos, Eof,
    Append, Flush, Truncate, OpenDir, ReadDir, CloseDir, RewindDir, ChangeDir, GetCwd,
    MakeDir, Rename, Remove, Space, FlushQuota, RollbackQuota, ForeignSave, StatSlot, ChangeMode, Volume,
    DirSize, Bind, Unbind, Source, SourceNext, Mount, Unmount
};
constexpr uint32_t async_result_offset = 0x96C;
constexpr uint32_t async_message_offset = async_result_offset + 0x0C;

int32_t file_position(uint32_t handle, uint32_t out) {
    if (!cafe_sync::mapped(out, 4)) return FS_ACCESS_ERROR;
    HostFsCall call;
    std::lock_guard lk(g_fs_mutex);
    auto it = g_files.find(handle);
    if (it == g_files.end()) return FS_ACCESS_ERROR;
    const int64_t pos = it->second.tell();
    if (pos < 0 || pos > UINT32_MAX) return FS_ACCESS_ERROR;
    st32(out, uint32_t(pos));
    return FS_OK;
}

struct FsJob {
    AsyncOp op;
    uint32_t client, block, callback, context, queue, core;
    uint32_t handle = 0, output = 0, size = 0, count = 0, pos = 0;
    uint32_t flags = 0, preallocate = 0;
    uint32_t permission = modes::initial, mask = modes::all;
    std::string path, mode, next;
    int32_t error = FS_OK;
    uint8_t priority = 16;
    bool by_slot = false, cancelled = false, recorded = false;

    int32_t execute(Cpu* cpu) {
        if (cancelled) return -1;  // FS_STATUS_CANCELLED
        if (error) return error;
        if (block) {
            if (const auto injected = fs_errors::injected_status(client)) return injected;
        }
        // Relative FS paths use the client's working directory after any
        // earlier queued ChangeDir. SAVE paths are already slot-relative.
        if (!by_slot && ((!path.empty() && path.front() != '/') || (!next.empty() && next.front() != '/'))) {
            const auto base = cwd(client) + "/";
            if (!path.empty() && path.front() != '/') path = normalize(base + path);
            if (!next.empty() && next.front() != '/') next = normalize(base + next);
        }
        switch (op) {
            case AsyncOp::Open: return open_file(path, mode, output);
            case AsyncOp::OpenEx: return open_file(path, mode, output, flags, preallocate, permission);
            case AsyncOp::Volume: return volume_info(path, output);
            case AsyncOp::DirSize: return directory_size(path, output, true);
            case AsyncOp::Bind: return fs_bind::bind(path, next);
            case AsyncOp::Unbind: return fs_bind::unbind(path, false);
            case AsyncOp::Source: return fs_bind::source(flags, output);
            case AsyncOp::SourceNext: return FS_END;
            case AsyncOp::Mount: return fs_bind::mount_card(mode, output);
            case AsyncOp::Unmount: return fs_bind::unbind(path, true);
            case AsyncOp::StatSlot:
            case AsyncOp::StatPath: return stat_path(path, output);
            case AsyncOp::GetPos: return file_position(handle, output);
            // Resolve the current cursor on the worker, after earlier seeks
            // and reads have completed. A submit-time snapshot would be stale.
            case AsyncOp::Read: return read_file(handle, output, size, count);
            case AsyncOp::ReadAt: return read_file(handle, output, size, count, pos);
            case AsyncOp::Write: return write_file(handle, output, size, count);
            case AsyncOp::WriteAt: return write_file(handle, output, size, count, pos);
            case AsyncOp::Append: return resize_file(handle, size, count, false);
            case AsyncOp::Truncate: return resize_file(handle);
            case AsyncOp::Flush: return flush_file(handle);
            case AsyncOp::OpenDir: return open_dir(path, output);
            case AsyncOp::RewindDir: return rewind_dir(handle);
            case AsyncOp::ChangeDir: return change_dir(client, path);
            case AsyncOp::GetCwd: return get_cwd(client, output, size);
            case AsyncOp::MakeDir:
            case AsyncOp::Remove:
            case AsyncOp::Rename: {
                const auto action = op == AsyncOp::MakeDir ? SaveOp::MakeDir :
                                    op == AsyncOp::Remove ? SaveOp::Remove : SaveOp::Rename;
                if (fs_temp::guest_path(path)) return fs_temp::change(action, path, next, permission);
                return change_save_path(action, by_slot, path, next, permission);
            }
            case AsyncOp::Space:
                return fs_temp::guest_path(path) ? fs_temp::space(path, output) : get_save_space(output);
            case AsyncOp::ChangeMode: return modes::change(path, permission, mask);
            case AsyncOp::FlushQuota: return save_quota(path, false);
            case AsyncOp::RollbackQuota: return save_quota(path, true);
            case AsyncOp::ForeignSave: return FS_NOT_FOUND;
            case AsyncOp::Eof:
            case AsyncOp::ReadDir:
            case AsyncOp::CloseDir:
            case AsyncOp::Close:
            case AsyncOp::SetPos:
            case AsyncOp::Stat:
                // Use the same handle table and staged save commit as the sync API.
                cpu->r[3] = client;
                cpu->r[4] = block;
                cpu->r[5] = handle;
                cpu->r[6] = op == AsyncOp::SetPos ? pos : output;
                recorded = true;
                if (op == AsyncOp::Close) hle_impl_coreinit_FSCloseFile(cpu);
                else if (op == AsyncOp::SetPos) hle_impl_coreinit_FSSetPosFile(cpu);
                else if (op == AsyncOp::Eof) hle_impl_coreinit_FSIsEof(cpu);
                else if (op == AsyncOp::ReadDir) hle_impl_coreinit_FSReadDir(cpu);
                else if (op == AsyncOp::CloseDir) hle_impl_coreinit_FSCloseDir(cpu);
                else hle_impl_coreinit_FSGetStatFile(cpu);
                return int32_t(cpu->r[3]);
        }
        return FS_ACCESS_ERROR;
    }

    void publish(int32_t status) const {
        // The synchronous entry points already recorded their own results.
        if (!recorded) fs_errors::record(client, block, status);
        // FSAsyncResult is embedded in the 64-byte aligned FSCmdBlockBody.
        // Its lifetime extends past the queue send, until the block is reused.
        const uint32_t result = fs_errors::body(block) + async_result_offset;
        const uint32_t message = result + 0x0C;
        st32(result, callback);
        st32(result + 4, context);
        st32(result + 8, queue);
        st32(message, result);
        st32(message + 4, 0);
        st32(message + 8, 0);
        st32(message + 12, 8);  // OSFunctionType::FsCmdAsync
        st32(result + 0x1C, client);
        st32(result + 0x20, block);
        st32(result + 0x24, uint32_t(status));
    }

    void deliver(Cpu* cpu, int32_t status) const {
        if (callback) {
            cafe_service::invoke(cpu, callback, {client, block, uint32_t(status), context});
        } else {
            cpu->r[3] = queue;
            cpu->r[4] = fs_errors::body(block) + async_message_offset;
            cpu->r[5] = 1;  // blocking delivery, never discard a completion
            imp_coreinit_OSSendMessage(cpu);
        }
    }
};

struct FsQueue {
    std::mutex lock;
    std::condition_variable wake, drained;
    std::deque<FsJob> pending;
    std::vector<uint32_t> retiring;
    bool started = false;
    uint32_t active = 0;
    // Keep the client active until its callback returns, even though the
    // completed block can already be reused by that callback.
    uint32_t active_block = 0;

    bool closing(uint32_t client) const {
        return std::find(retiring.begin(), retiring.end(), client) != retiring.end();
    }

    bool busy(uint32_t block) const {
        const auto body = fs_errors::body(block);
        return fs_errors::body(active_block) == body || std::any_of(pending.begin(), pending.end(),
            [body](const FsJob& job) { return fs_errors::body(job.block) == body; });
    }
};

FsQueue& fs_queue() {
    // Like the alarm service, this worker lives for the process lifetime.
    static FsQueue* q = new FsQueue;
    return *q;
}

thread_local bool fs_worker = false;
void fs_worker_main() {
    fs_worker = true;
    auto& q = fs_queue();
    Cpu* cpu = threads::make_service_cpu("FS async", 0x20000);
    host::set_thread_name("FS async");
    for (;;) {
        std::unique_lock lk(q.lock);
        q.wake.wait(lk, [&] { return !q.pending.empty(); });
        FsJob job = std::move(q.pending.front());
        q.pending.pop_front();
        q.active = job.client;
        q.active_block = job.block;
        lk.unlock();

        threads::service_begin();
        threads::set_service_core(job.core);
        const bool took = threads::ensure_core();
        const int32_t status = job.execute(cpu);
        job.publish(status);
        lk.lock();
        q.active_block = 0;
        lk.unlock();
        // Neither the file lock nor the submission lock may be held here.
        // Callbacks can immediately submit another command on this block.
        job.deliver(cpu, status);
        if (took) threads::release_core();
        threads::service_end();

        lk.lock();
        q.active = 0;
        lk.unlock();
        q.drained.notify_all();
    }
}

bool start_fs_worker() {
#ifdef __SWITCH__
    pthread_attr_t attr;
    if (pthread_attr_init(&attr)) return false;
    pthread_t thread;
    const bool ok = !pthread_attr_setstacksize(&attr, 2 << 20) &&
        !pthread_create(&thread, &attr, [](void*) -> void* {
            host::raise_thread_priority();
            fs_worker_main();
            return nullptr;
        }, nullptr);
    pthread_attr_destroy(&attr);
    if (ok) pthread_detach(thread);
    return ok;
#else
    try { std::thread(fs_worker_main).detach(); }
    catch (const std::system_error&) { return false; }
    return true;
#endif
}

int32_t fs_cancel_pending(uint32_t client, bool remove) {
    if (!cafe_sync::mapped(client, fs_errors::client_size)) return FS_FATAL;
    auto& q = fs_queue();
    std::unique_lock lk(q.lock);
    auto pending = [&] {
        return std::any_of(q.pending.begin(), q.pending.end(), [client](const auto& job) {
            return job.client == client;
        });
    };
    if (remove) {
        // A callback cannot drain its own worker. Do not promise that its
        // client can be released while another completion still references it.
        if (q.closing(client) || (fs_worker && pending())) return FS_FATAL;
        std::lock_guard hold(g_cwd_mutex);
        if (!g_cwd.contains(client)) return FS_FATAL;
        q.retiring.push_back(client);
    }
    for (auto& job : q.pending)
        if (job.client == client) job.cancelled = true;
    if (!remove) return FS_OK;
    if (!fs_worker && (q.active == client || pending())) {
        // No callback can submit fresh work for this client during the
        // drain. Never hold the submission mutex while reacquiring a core.
        lk.unlock();
        {
            BlockingScope wait;
            lk.lock();
            q.drained.wait(lk, [&] { return q.active != client && !pending(); });
            lk.unlock();
        }
        lk.lock();
    }
    fs_errors::reset_client(client);
    std::lock_guard hold(g_cwd_mutex);
    g_cwd.erase(client);
    std::erase(q.retiring, client);
    return FS_OK;
}

int32_t enqueue_fs_job(FsJob job);
int32_t fs_submit(Cpu* c, AsyncOp op, uint32_t async, bool by_slot = false, bool sync = false) {
    const uint32_t client = arg(c, 0), block = arg(c, 1);
    if (!cafe_sync::mapped(client, fs_errors::client_size) ||
        !cafe_sync::mapped(block, fs_errors::block_size)) return FS_FATAL;
    FsJob job{op, client, block, 0, 0, 0, c->core};
    if (!sync) {
        if (!cafe_sync::mapped(async, 12)) return FS_FATAL;
        job.callback = ld32(async);
        job.context = ld32(async + 4);
        job.queue = ld32(async + 8);
        if (bool(job.callback) == bool(job.queue)) return FS_FATAL;
    }
    job.by_slot = by_slot;
    const int first = by_slot ? 3 : 2;
    switch (op) {
        case AsyncOp::Source:
        case AsyncOp::SourceNext:
            job.output = arg(c, op == AsyncOp::Source ? 3 : 2);
            if (op == AsyncOp::Source) job.flags = arg(c, 2);
            if (job.flags > 1 || !cafe_sync::mapped(job.output, 0x283)) return FS_FATAL;
            break;
        case AsyncOp::Mount: {
            const auto source = arg(c, 2);
            if (!cafe_sync::mapped(source, 0x283)) return FS_FATAL;
            if (ld32(source) > 1) return FS_FATAL;
            job.output = arg(c, 3);
            if (arg(c, 4) < 128 || !cafe_sync::mapped(job.output, arg(c, 4)) ||
                !snapshot_string(source + 4, 0x27f, job.mode)) return FS_FATAL;
            if (ld32(source) != 0 || job.mode != "external01") job.error = FS_PERMISSION_ERROR;
            break;
        }
        case AsyncOp::Bind:
        case AsyncOp::Unbind:
        case AsyncOp::Unmount:
            if (!snapshot_string(arg(c, 2), 0x280, job.path)) return FS_FATAL;
            if (op == AsyncOp::Bind && !snapshot_string(arg(c, 3), 0x280, job.next)) return FS_FATAL;
            if (!job.path.starts_with('/') || (op == AsyncOp::Bind && !job.next.starts_with('/')))
                job.error = FS_PERMISSION_ERROR;
            break;
        case AsyncOp::Open:
        case AsyncOp::OpenEx:
        case AsyncOp::OpenDir:
        case AsyncOp::ChangeDir:
        case AsyncOp::Volume:
        case AsyncOp::DirSize:
        case AsyncOp::StatPath: {
            if (by_slot) {
                job.error = save_argument(c, first, true, job.path, op != AsyncOp::Open);
            } else {
                if (!snapshot_string(arg(c, first), 0x280, job.path)) return FS_FATAL;
                if (job.path.empty()) job.path = ".";
                if (job.path.front() == '/') job.path = normalize(job.path);
            }
            if (op == AsyncOp::Open || op == AsyncOp::OpenEx) {
                if (!snapshot_string(arg(c, first + 1), 0x10, job.mode)) return FS_FATAL;
                job.output = arg(c, op == AsyncOp::OpenEx ? 7 : first + 2);
                if (op == AsyncOp::OpenEx) {
                    if (arg(c, 4) & ~0x777u) return FS_FATAL;
                    job.permission = arg(c, 4);
                    job.flags = arg(c, 5);
                    job.preallocate = arg(c, 6);
                }
                if (!cafe_sync::mapped(job.output, 4)) return FS_FATAL;
            } else if (op != AsyncOp::ChangeDir) {
                job.output = arg(c, first + 1);
                const auto bytes = op == AsyncOp::OpenDir ? 4 : op == AsyncOp::Volume ? 444 :
                                   op == AsyncOp::DirSize ? 8 : 0x64;
                if (!cafe_sync::mapped(job.output, bytes)) return FS_FATAL;
            }
            break;
        }
        case AsyncOp::MakeDir:
        case AsyncOp::Remove:
        case AsyncOp::Rename:
            job.error = save_argument(c, first, by_slot, job.path, false, true);
            if (!job.error && op == AsyncOp::Rename)
                job.error = save_argument(c, first + 1, by_slot, job.next, false, true);
            break;
        case AsyncOp::Space:
        case AsyncOp::FlushQuota:
        case AsyncOp::RollbackQuota:
            job.error = quota_path(c, by_slot, job.path, op == AsyncOp::Space);
            if (op == AsyncOp::Space) {
                job.output = arg(c, 3);
                if (!cafe_sync::mapped(job.output, 8)) return FS_FATAL;
            }
            break;
        case AsyncOp::GetCwd:
            job.output = arg(c, 2);
            job.size = arg(c, 3);
            if (!cafe_sync::mapped(job.output, job.size)) return FS_FATAL;
            break;
        case AsyncOp::Append:
            job.size = arg(c, 2);
            job.count = arg(c, 3);
            job.handle = arg(c, 4);
            break;
        case AsyncOp::ChangeMode: return FS_FATAL; // Submitted with its service-specific permission mask.
        case AsyncOp::ForeignSave: break;
        case AsyncOp::StatSlot:
            job.error = quota_path(c, true, job.path);
            job.output = arg(c, 3);
            if (!cafe_sync::mapped(job.output, 0x64)) return FS_FATAL;
            break;
        case AsyncOp::CloseDir:
        case AsyncOp::RewindDir:
        case AsyncOp::Eof:
        case AsyncOp::Flush:
        case AsyncOp::Truncate:
        case AsyncOp::Close: job.handle = arg(c, 2); break;
        case AsyncOp::SetPos:
            job.handle = arg(c, 2);
            job.pos = arg(c, 3);
            break;
        case AsyncOp::GetPos:
        case AsyncOp::ReadDir:
        case AsyncOp::Stat:
            job.handle = arg(c, 2);
            job.output = arg(c, 3);
            if (!cafe_sync::mapped(job.output, op == AsyncOp::GetPos ? 4 :
                                               op == AsyncOp::ReadDir ? 0x164 : 0x64)) return FS_FATAL;
            break;
        case AsyncOp::Write:
        case AsyncOp::WriteAt:
        case AsyncOp::Read:
        case AsyncOp::ReadAt: {
            job.output = arg(c, 2);
            job.size = arg(c, 3);
            job.count = arg(c, 4);
            const uint64_t bytes = uint64_t(job.size) * job.count;
            if (bytes > UINT32_MAX || (bytes && !cafe_sync::mapped(job.output, uint32_t(bytes))))
                return FS_FATAL;
            const bool positional = op == AsyncOp::ReadAt || op == AsyncOp::WriteAt;
            if (positional) job.pos = arg(c, 5);
            job.handle = arg(c, positional ? 6 : 5);
            break;
        }
    }
    return sync ? job.execute(c) : enqueue_fs_job(std::move(job));
}
int32_t enqueue_fs_job(FsJob job) {
    const uint32_t block = job.block;
    if (job.error == FS_FATAL) return FS_FATAL;
    // Validate before doing any I/O. All FS, SAVE and TEMP callers pass
    // through this point and may reuse the async parameters immediately.
    if (job.callback ? ((job.callback & 3) || !dispatch::lookup(job.callback) || job.queue)
                     : ((job.queue & 3) || !cafe_sync::mapped(job.queue, 0x3c))) return FS_FATAL;
    {
        std::lock_guard hold(fs_errors::lock);
        job.priority = ld8(fs_errors::body(block) + fs_errors::command_priority);
    }
    auto& q = fs_queue();
    std::unique_lock lk(q.lock);
    if (q.closing(job.client)) return FS_FATAL;
    {
        std::lock_guard hold(g_cwd_mutex);
        if (!g_cwd.contains(job.client)) return FS_FATAL;
    }
    // An aligned FSCmdBlockBody owns a single embedded FSAsyncResult.
    // Reject overlapping commands without changing the first result.
    if (q.busy(block)) return FS_FATAL;
    if (q.pending.size() >= 1024) return -3;
    if (!q.started) {
        q.started = start_fs_worker();
        if (!q.started) return -0x400;
    }
    // Lower numbers have priority. Preserve issue order for equal priorities.
    const auto at = std::find_if(q.pending.begin(), q.pending.end(), [&](const FsJob& other) {
        return other.priority > job.priority;
    });
    q.pending.insert(at, std::move(job));
    lk.unlock();
    q.wake.notify_one();
    return FS_OK;
}

// Eight PPC integer arguments fit in r3..r10. Later arguments begin at r1+8.
int32_t submit_stack(Cpu* c, AsyncOp op, uint32_t offset) {
    const auto sp = c->r[1];
    if (!cafe_sync::mapped(sp, offset + 4)) return FS_FATAL;
    return fs_submit(c, op, ld32(sp + offset));
}
}  // namespace

HLE(coreinit, FSGetAsyncResult) {
    const uint32_t message = arg(c, 0);
    const uint32_t result = cafe_sync::mapped(message, 16) ? ld32(message) : 0;
    ret(c, cafe_sync::mapped(result, 0x28) ? result : 0);
}
HLE(coreinit, FSGetFSMessage) {
    const uint32_t block = arg(c, 0);
    ret(c, cafe_sync::mapped(block, fs_errors::block_size)
        ? fs_errors::body(block) + async_message_offset : 0);
}
HLE(coreinit, FSGetClientNum) {
    std::lock_guard lk(g_cwd_mutex);
    ret(c, uint32_t(g_cwd.size()));
}
HLE(coreinit, FSCancelAllCommands) {
    ret(c, fs_cancel_pending(arg(c, 0), false));
}
HLE(coreinit, FSCancelCommand) {
    if (!valid_client_args(c)) { ret(c, FS_FATAL); return; }
    auto& q = fs_queue();
    std::lock_guard lk(q.lock);
    for (auto& job : q.pending)
        if (job.client == arg(c, 0) && fs_errors::body(job.block) == fs_errors::body(arg(c, 1)))
            job.cancelled = true;
    ret(c, FS_OK);
}
HLE(coreinit, FSGetCurrentCmdBlock) {
    auto& q = fs_queue();
    std::lock_guard lk(q.lock);
    ret(c, q.active == arg(c, 0) ? q.active_block : 0);
}
HLE(coreinit, FSGetPosFile) {
    if (fs_errors::injected(c)) return;
    fs_result(c, file_position(arg(c, 2), arg(c, 3)));
}
HLE(coreinit, FSOpenFileAsync) { ret(c, fs_submit(c, AsyncOp::Open, arg(c, 6))); }
HLE(coreinit, FSOpenFileExAsync) { ret(c, submit_stack(c, AsyncOp::OpenEx, 12)); }
HLE(coreinit, FSCloseFileAsync) { ret(c, fs_submit(c, AsyncOp::Close, arg(c, 4))); }
HLE(coreinit, FSGetStatFileAsync) { ret(c, fs_submit(c, AsyncOp::Stat, arg(c, 5))); }
HLE(coreinit, FSGetStatAsync) { ret(c, fs_submit(c, AsyncOp::StatPath, arg(c, 5))); }
HLE(coreinit, FSGetPosFileAsync) { ret(c, fs_submit(c, AsyncOp::GetPos, arg(c, 5))); }
HLE(coreinit, FSSetPosFileAsync) { ret(c, fs_submit(c, AsyncOp::SetPos, arg(c, 5))); }
HLE(coreinit, FSReadFileAsync) { ret(c, submit_stack(c, AsyncOp::Read, 8)); }
HLE(coreinit, FSReadFileWithPosAsync) { ret(c, submit_stack(c, AsyncOp::ReadAt, 12)); }
HLE(coreinit, FSWriteFileAsync) { ret(c, submit_stack(c, AsyncOp::Write, 8)); }
HLE(coreinit, FSWriteFileWithPosAsync) { ret(c, submit_stack(c, AsyncOp::WriteAt, 12)); }
HLE(coreinit, FSAppendFileAsync) { ret(c, fs_submit(c, AsyncOp::Append, arg(c, 6))); }
HLE(coreinit, FSFlushFileAsync) { ret(c, fs_submit(c, AsyncOp::Flush, arg(c, 4))); }
HLE(coreinit, FSTruncateFileAsync) { ret(c, fs_submit(c, AsyncOp::Truncate, arg(c, 4))); }
HLE(coreinit, FSIsEofAsync) { ret(c, fs_submit(c, AsyncOp::Eof, arg(c, 4))); }
HLE(coreinit, FSOpenDirAsync) { ret(c, fs_submit(c, AsyncOp::OpenDir, arg(c, 5))); }
HLE(coreinit, FSReadDirAsync) { ret(c, fs_submit(c, AsyncOp::ReadDir, arg(c, 5))); }
HLE(coreinit, FSCloseDirAsync) { ret(c, fs_submit(c, AsyncOp::CloseDir, arg(c, 4))); }
HLE(coreinit, FSRewindDirAsync) { ret(c, fs_submit(c, AsyncOp::RewindDir, arg(c, 4))); }
HLE(coreinit, FSChangeDirAsync) { ret(c, fs_submit(c, AsyncOp::ChangeDir, arg(c, 4))); }
HLE(coreinit, FSGetCwdAsync) { ret(c, fs_submit(c, AsyncOp::GetCwd, arg(c, 5))); }
HLE(coreinit, FSMakeDirAsync) { ret(c, fs_submit(c, AsyncOp::MakeDir, arg(c, 4))); }
HLE(coreinit, FSRenameAsync) { ret(c, fs_submit(c, AsyncOp::Rename, arg(c, 5))); }
HLE(coreinit, FSRemoveAsync) { ret(c, fs_submit(c, AsyncOp::Remove, arg(c, 4))); }
HLE(coreinit, FSFlushQuotaAsync) { ret(c, fs_submit(c, AsyncOp::FlushQuota, arg(c, 4))); }
HLE(coreinit, FSRollbackQuotaAsync) { ret(c, fs_submit(c, AsyncOp::RollbackQuota, arg(c, 4))); }
HLE(coreinit, FSGetFreeSpaceSizeAsync) { ret(c, fs_submit(c, AsyncOp::Space, arg(c, 5))); }
HLE(coreinit, FSGetDirSize) { fs_result(c, fs_submit(c, AsyncOp::DirSize, 0, false, true)); }
HLE(coreinit, FSGetDirSizeAsync) { ret(c, fs_submit(c, AsyncOp::DirSize, arg(c, 5))); }
HLE(coreinit, FSBindMountAsync) { ret(c, fs_submit(c, AsyncOp::Bind, arg(c, 5))); }
HLE(coreinit, FSBindUnmountAsync) { ret(c, fs_submit(c, AsyncOp::Unbind, arg(c, 4))); }
HLE(coreinit, FSGetMountSource) { fs_result(c, fs_submit(c, AsyncOp::Source, 0, false, true)); }
HLE(coreinit, FSGetMountSourceAsync) { ret(c, fs_submit(c, AsyncOp::Source, arg(c, 5))); }
HLE(coreinit, FSGetMountSourceNext) { fs_result(c, fs_submit(c, AsyncOp::SourceNext, 0, false, true)); }
HLE(coreinit, FSGetMountSourceNextAsync) { ret(c, fs_submit(c, AsyncOp::SourceNext, arg(c, 4))); }
HLE(coreinit, FSMount) { fs_result(c, fs_submit(c, AsyncOp::Mount, 0, false, true)); }
HLE(coreinit, FSMountAsync) { ret(c, fs_submit(c, AsyncOp::Mount, arg(c, 6))); }
HLE(coreinit, FSUnmount) { fs_result(c, fs_submit(c, AsyncOp::Unmount, 0, false, true)); }
HLE(coreinit, FSUnmountAsync) { ret(c, fs_submit(c, AsyncOp::Unmount, arg(c, 4))); }

HLE(nn_save, SAVEOpenFileAsync) { ret(c, fs_submit(c, AsyncOp::Open, arg(c, 7), true)); }
HLE(nn_save, SAVEOpenDirAsync) { ret(c, fs_submit(c, AsyncOp::OpenDir, arg(c, 6), true)); }
HLE(nn_save, SAVEGetStatAsync) {
    // Games supply a path before the output. The pathless WUT declaration
    // supplies the slot's stat buffer directly and shifts asyncData to r8.
    if (!cafe_sync::mapped(arg(c, 4), 0x64) && cafe_sync::mapped(arg(c, 5), 12))
        ret(c, fs_submit(c, AsyncOp::StatSlot, arg(c, 5), true));
    else
        ret(c, fs_submit(c, AsyncOp::StatPath, arg(c, 6), true));
}
HLE(nn_save, SAVEChangeDirAsync) { ret(c, fs_submit(c, AsyncOp::ChangeDir, arg(c, 5), true)); }
HLE(nn_save, SAVEMakeDirAsync) { ret(c, fs_submit(c, AsyncOp::MakeDir, arg(c, 5), true)); }
HLE(nn_save, SAVERenameAsync) { ret(c, fs_submit(c, AsyncOp::Rename, arg(c, 6), true)); }
HLE(nn_save, SAVERemoveAsync) { ret(c, fs_submit(c, AsyncOp::Remove, arg(c, 5), true)); }
HLE(nn_save, SAVEFlushQuotaAsync) { ret(c, fs_submit(c, AsyncOp::FlushQuota, arg(c, 4), true)); }
HLE(nn_save, SAVERollbackQuotaAsync) { ret(c, fs_submit(c, AsyncOp::RollbackQuota, arg(c, 4), true)); }
HLE(nn_save, SAVEGetFreeSpaceSizeAsync) { ret(c, fs_submit(c, AsyncOp::Space, arg(c, 5), true)); }

// Other titles have no mounted volume, just as in the sync service. Report
// the missing entry on the worker without ever resolving a local save path.
HLE(nn_save, SAVEGetStatOtherApplicationAsync) { ret(c, fs_submit(c, AsyncOp::ForeignSave, arg(c, 7))); }
HLE(nn_save, SAVEGetStatOtherDemoApplicationAsync) { ret(c, fs_submit(c, AsyncOp::ForeignSave, arg(c, 7))); }
HLE(nn_save, SAVEGetStatOtherNormalApplicationAsync) { ret(c, fs_submit(c, AsyncOp::ForeignSave, arg(c, 7))); }
HLE(nn_save, SAVEGetStatOtherDemoApplicationVariationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 8)); }
HLE(nn_save, SAVEGetStatOtherNormalApplicationVariationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 8)); }
HLE(nn_save, SAVEOpenDirOtherApplicationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 8)); }
HLE(nn_save, SAVEOpenDirOtherDemoApplicationAsync) { ret(c, fs_submit(c, AsyncOp::ForeignSave, arg(c, 7))); }
HLE(nn_save, SAVEOpenDirOtherNormalApplicationAsync) { ret(c, fs_submit(c, AsyncOp::ForeignSave, arg(c, 7))); }
HLE(nn_save, SAVEOpenDirOtherDemoApplicationVariationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 8)); }
HLE(nn_save, SAVEOpenDirOtherNormalApplicationVariationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 8)); }
HLE(nn_save, SAVEOpenFileOtherApplicationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 12)); }
HLE(nn_save, SAVEOpenFileOtherDemoApplicationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 8)); }
HLE(nn_save, SAVEOpenFileOtherNormalApplicationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 8)); }
HLE(nn_save, SAVEOpenFileOtherDemoApplicationVariationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 12)); }
HLE(nn_save, SAVEOpenFileOtherNormalApplicationVariationAsync) { ret(c, submit_stack(c, AsyncOp::ForeignSave, 12)); }
