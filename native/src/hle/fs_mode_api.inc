// SPDX-License-Identifier: MPL-2.0
namespace {
int32_t mode_request(Cpu* c, uint32_t save_mask, bool async) {
    if (!valid_client_args(c)) return FS_FATAL;
    FsJob job{AsyncOp::ChangeMode, arg(c, 0), arg(c, 1), 0, 0, 0, c->core};
    job.by_slot = save_mask != 0;
    job.permission = arg(c, save_mask ? 4 : 3);
    job.mask = save_mask ? save_mask : arg(c, 4);
    if (save_mask) {
        job.error = save_argument(c, 3, true, job.path, true);
        if (!job.error && (job.permission & ~save_mask)) job.error = FS_PERMISSION_ERROR;
    } else {
        if (!snapshot_string(arg(c, 2), 0x280, job.path)) return FS_FATAL;
        if (job.path.empty()) job.path = ".";
        if (job.path.front() == '/') job.path = normalize(job.path);
    }
    if (!async) return job.execute(c);
    const auto data = arg(c, 6);
    if (!cafe_sync::mapped(data, 12)) return FS_FATAL;
    job.callback = ld32(data);
    job.context = ld32(data + 4);
    job.queue = ld32(data + 8);
    if (bool(job.callback) == bool(job.queue)) return FS_FATAL;
    return enqueue_fs_job(std::move(job));
}
}
HLE(nn_temp, TEMPChangeOthersMode) { fs_result(c, fs_temp::service(c, AsyncOp::ChangeMode)); }
HLE(nn_temp, TEMPChangeOthersModeAsync) { ret(c, fs_temp::service(c, AsyncOp::ChangeMode, 7)); }
HLE(nn_save, SAVEChangeGroupMode) {
    if (fs_errors::injected(c)) return;
    fs_result(c, mode_request(c, 0x060, false));
}
HLE(nn_save, SAVEChangeGroupModeAsync) { ret(c, mode_request(c, 0x060, true)); }
HLE(nn_save, SAVEChangeGroupAndOthersMode) {
    if (fs_errors::injected(c)) return;
    fs_result(c, mode_request(c, 0x066, false));
}
HLE(nn_save, SAVEChangeGroupAndOthersModeAsync) { ret(c, mode_request(c, 0x066, true)); }
HLE(coreinit, FSChangeMode) {
    if (fs_errors::injected(c)) return;
    fs_result(c, mode_request(c, 0, false));
}
HLE(coreinit, FSChangeModeAsync) { ret(c, mode_request(c, 0, true)); }
HLE(coreinit, FSAChangeMode) {
    fsa::Request request(arg(c, 0));
    if (request.error) { ret(c, request.error); return; }
    std::string path;
    if (auto error = request.path(arg(c, 1), path)) { ret(c, error); return; }
    ret(c, fsa::result(modes::change(path, arg(c, 2), modes::all)));
}
