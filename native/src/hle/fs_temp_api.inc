// SPDX-License-Identifier: MPL-2.0
// TEMPDirId occupies two consecutive PPC integer registers. The async form
// of TEMPOpenFile takes its ninth word from the caller's stack.
namespace {
namespace fs_temp {
int32_t copy_path(Cpu* c, bool global) {
    std::string path;
    if (auto error = get_path(arg64(c, 3), path, global, false)) return error;
    if (arg(c, 3) <= path.size() || !cafe_sync::mapped(arg(c, 2), arg(c, 3))) return FS_FATAL;
    mem::write_cstr(arg(c, 2), path, arg(c, 3));
    return FS_OK;
}
int32_t argument(uint32_t address, const std::string& base, std::string& output) {
    std::string name;
    if (!snapshot_string(address, 0x280, name)) return FS_FATAL;
    if (("/" + name + "/").find("/../") != std::string::npos) return FS_PERMISSION_ERROR;
    output = normalize(base + "/" + name);
    return matches(output, base) ? FS_OK : FS_PERMISSION_ERROR;
}
int32_t service(Cpu* c, AsyncOp op, int async_index = 0) {
    if (!valid_client_args(c)) return FS_FATAL;
    FsJob job{op, arg(c, 0), arg(c, 1), 0, 0, 0, c->core};
    if (async_index) {
        if (async_index == 8 && !cafe_sync::mapped(c->r[1], 12)) return FS_FATAL;
        const uint32_t data = async_index == 8 ? ld32(c->r[1] + 8) : arg(c, async_index);
        if (!cafe_sync::mapped(data, 12)) return FS_FATAL;
        job.callback = ld32(data);
        job.context = ld32(data + 4);
        job.queue = ld32(data + 8);
        if (bool(job.callback) == bool(job.queue)) return FS_FATAL;
    }
    std::string base;
    job.error = get_path(arg64(c, 5), base);
    if (op == AsyncOp::Space) {
        job.path = base;
        job.output = arg(c, 4);
        if (!cafe_sync::mapped(job.output, 8)) return FS_FATAL;
    } else {
        if (!job.error) job.error = argument(arg(c, 4), base, job.path);
        if (op == AsyncOp::Rename && !job.error) job.error = argument(arg(c, 5), base, job.next);
        if (op == AsyncOp::ChangeMode) {
            job.permission = arg(c, 5);
            job.mask = 0x004; // TEMP only controls FS_MODE_READ_OTHER.
            if (!job.error && (job.permission & ~job.mask)) job.error = FS_PERMISSION_ERROR;
        }
        if (op == AsyncOp::Open) {
            if (!snapshot_string(arg(c, 5), 0x10, job.mode)) return FS_FATAL;
            job.output = arg(c, 6);
            if (!cafe_sync::mapped(job.output, 4)) return FS_FATAL;
        } else if (op == AsyncOp::StatPath || op == AsyncOp::OpenDir) {
            job.output = arg(c, 5);
            if (!cafe_sync::mapped(job.output, op == AsyncOp::StatPath ? 0x64 : 4)) return FS_FATAL;
        }
    }
    if (async_index) return enqueue_fs_job(std::move(job));
    return job.execute(c);
}
} // namespace fs_temp
} // namespace

HLE(nn_temp, TEMPInit) {
    std::lock_guard lk(fs_temp::lock);
    ++fs_temp::refs;
    ret(c, FS_OK);
}
HLE(nn_temp, TEMPShutdown) { fs_temp::shutdown(); }
HLE(nn_temp, TEMPCreateAndInitTempDir) { ret(c, fs_temp::create(arg(c, 0), arg(c, 1), arg(c, 2))); }
HLE(nn_temp, TEMPMountTempDir) { ret(c, fs_temp::mount(arg64(c, 3), true)); }
HLE(nn_temp, TEMPUnmountTempDir) { ret(c, fs_temp::mount(arg64(c, 3), false)); }
HLE(nn_temp, TEMPShutdownTempDir) { ret(c, fs_temp::mount(arg64(c, 3), false, true)); }
HLE(nn_temp, TEMPGetDirGlobalPath) { ret(c, fs_temp::copy_path(c, true)); }
HLE(nn_temp, TEMPGetDirPath) { ret(c, fs_temp::copy_path(c, false)); }
HLE(nn_temp, TEMPChangeDir) { fs_result(c, fs_temp::service(c, AsyncOp::ChangeDir)); }
HLE(nn_temp, TEMPChangeDirAsync) { ret(c, fs_temp::service(c, AsyncOp::ChangeDir, 6)); }
HLE(nn_temp, TEMPMakeDir) { fs_result(c, fs_temp::service(c, AsyncOp::MakeDir)); }
HLE(nn_temp, TEMPMakeDirAsync) { ret(c, fs_temp::service(c, AsyncOp::MakeDir, 6)); }
HLE(nn_temp, TEMPOpenFile) { fs_result(c, fs_temp::service(c, AsyncOp::Open)); }
HLE(nn_temp, TEMPOpenFileAsync) { ret(c, fs_temp::service(c, AsyncOp::Open, 8)); }
HLE(nn_temp, TEMPOpenDir) { fs_result(c, fs_temp::service(c, AsyncOp::OpenDir)); }
HLE(nn_temp, TEMPOpenDirAsync) { ret(c, fs_temp::service(c, AsyncOp::OpenDir, 7)); }
HLE(nn_temp, TEMPGetStat) { fs_result(c, fs_temp::service(c, AsyncOp::StatPath)); }
HLE(nn_temp, TEMPGetStatAsync) { ret(c, fs_temp::service(c, AsyncOp::StatPath, 7)); }
HLE(nn_temp, TEMPGetFreeSpaceSize) { fs_result(c, fs_temp::service(c, AsyncOp::Space)); }
HLE(nn_temp, TEMPGetFreeSpaceSizeAsync) { ret(c, fs_temp::service(c, AsyncOp::Space, 6)); }
HLE(nn_temp, TEMPRemove) { fs_result(c, fs_temp::service(c, AsyncOp::Remove)); }
HLE(nn_temp, TEMPRemoveAsync) { ret(c, fs_temp::service(c, AsyncOp::Remove, 6)); }
HLE(nn_temp, TEMPRename) { fs_result(c, fs_temp::service(c, AsyncOp::Rename)); }
HLE(nn_temp, TEMPRenameAsync) { ret(c, fs_temp::service(c, AsyncOp::Rename, 7)); }

// The Cafe implementation returns UnsupportedCmd directly for these two
// entry points, including the async variant (no command is enqueued).
HLE(nn_temp, TEMPOpenNewFile) { ret(c, FS_UNSUPPORTED); }
HLE(nn_temp, TEMPOpenNewFileAsync) { ret(c, FS_UNSUPPORTED); }

#include "fs_mode_api.inc"
