"""Bounded evidence of startup activity and thread context during a fatal exit."""

import re

from core.locales import spanish

_SUMMARY = re.compile(
    r"\[threads\] workers starts=(?P<starts>[0-9]{1,20}) reused=(?P<reused>[0-9]{1,20}) "
    r"active=(?P<active>[0-9]{1,20}) peak=(?P<peak>[0-9]{1,20}) "
    r"finished=(?P<finished>[0-9]{1,20}) failed=(?P<failed>[0-9]{1,20})"
)
_QUEUED = re.compile(
    r'\[thread\] start "QueuedThread" core [0-2] prio -?[0-9]{1,10} affinity [0-9A-F]{1,8}'
)
_IDLE = re.compile(
    r"\[watchdog\] no frame for ([0-9]{1,8}\.[0-9]) s \(swap 0\)\. "
    r"Render thread: waiting for commands; 0 command words queued; "
    r"game syncs issued ([0-9]{1,20}), done \2"
)
_FRAME = re.compile(
    r"\[watchdog\] (?:frames again after |no frame for [0-9]{1,8}\.[0-9] s \(swap [1-9])"
    r"|\[gx2\] (?:slow swap |frame )[1-9]|\[dk\] (?:capture )?frame [1-9]"
)
_ABORT = re.compile(
    r'\[crash\] abort\(\) called in thread "([^"\r\n]{0,128})", frame ([0-9]{1,20})'
)
_GUEST = re.compile(
    r"\[crash\] guest thread [0-9a-fA-F]{8}: lr ([0-9a-fA-F]{8}), "
    r"r1 [0-9a-fA-F]{8}, r3 [0-9a-fA-F]{8}, r4 [0-9a-fA-F]{8}"
)


class BranchAbort:
    """Track only the crash block immediately following the recorded branch."""

    def __init__(self, lr):
        self.lr = lr
        self.frame = None
        self.render_waiting = False
        self.guest_lr_matches = False
        self.done = False

    def record(self, line):
        if self.done or not line:
            return None
        if self.frame is None:
            abort = _ABORT.fullmatch(line)
            if not abort or abort[1] == "GX2 render":
                self.done = True
            else:
                self.frame = int(abort[2])
            return None
        if line.startswith("[crash] "):
            if line == "[crash] render thread: waiting":
                self.render_waiting = True
            elif line.startswith("[crash] guest thread "):
                guest = _GUEST.fullmatch(line)
                if not guest or self.lr != guest[1].upper():
                    self.done = True
                else:
                    self.guest_lr_matches = True
            elif ' in thread "' in line:
                self.done = True
            return None
        self.done = True
        # A specific driver error, or evidence outside this immediate sequence,
        # is still handled independently by the standard graphics diagnostics.
        if line == "[gpu] driver abort result=1":
            return {
                "frame": self.frame,
                "guest_lr_matches": self.guest_lr_matches,
                "render_waiting": self.render_waiting,
                "driver_result": 1,
            }
        return None


def _prepared(prep):
    if "cached" not in prep or any(
        prep.get(k)
        for k in ("invalid_list", "timeout", "failed", "remaining", "deferred")
    ):
        return False
    requested = prep["known_pending"] + prep["new"]
    if prep.get("status") == "done":
        return requested > 0 and prep["ready"] == requested
    return (
        prep.get("status") == "nothing pending"
        and requested == 0
        and prep["cached"] > 0
        and not prep.get("compile_jobs")
    )


class Workers:
    def __init__(self):
        self.snapshot = {}
        self.launched = False
        self.before_launch = 0
        self.queued = 0
        self.wait = 0.0
        self.frame_seen = False

    def record(self, line, prep):
        if line.startswith("[threads] workers "):
            if match := _SUMMARY.fullmatch(line):
                counts = {k: int(v) for k, v in match.groupdict().items()}
                # Snapshots are cumulative, active can decrease. Ignore stale
                # samples rather than erasing a previously reported failure.
                if (
                    counts["active"] <= counts["peak"] <= counts["starts"]
                    and counts["finished"] <= counts["starts"]
                    and counts["reused"] <= counts["starts"]
                    and all(
                        value >= self.snapshot.get(key, 0)
                        for key, value in counts.items()
                        if key != "active"
                    )
                ):
                    self.snapshot = counts
        elif line in (
            spanish("reports", "worker_report.coffee_launch"),
            spanish("reports", "worker_report.legacy_launch"),
        ):
            self.launched = _prepared(prep)
            self.before_launch = self.snapshot.get("starts", 0)
            self.queued = 0
            self.wait = 0.0
        elif self.launched and not self.frame_seen:
            if _FRAME.match(line):
                self.frame_seen = True
            elif _QUEUED.fullmatch(line):
                self.queued += 1
            elif line.startswith("[watchdog] no frame for "):
                # Only the last watchdog sample describes the latest queue.
                match = _IDLE.fullmatch(line)
                self.wait = float(match[1]) if match else 0.0

    def interrupted(self):
        # A normal pool start or a watchdog pause alone is too weak. This
        # threshold only groups unusually frequent starts for review.
        if (
            not self.launched
            or self.frame_seen
            or self.wait < 3
            or self.snapshot.get("failed")
        ):
            return {}
        # New builds rate-limit individual thread names. Their counters include
        # every worker, so don't attribute them to a particular guest thread.
        started = self.snapshot.get("starts", 0) - self.before_launch
        if started >= 64:
            return {"worker_starts": started, "wait_seconds": self.wait}
        if self.queued >= 64:
            return {"queued_starts": self.queued, "wait_seconds": self.wait}
        return {}


def fields(session, lang):
    es = lang == "es"
    if crash := session.get("branch_abort"):
        frame = crash["frame"]
        details = [
            spanish("reports", "worker_report.branch_abort", frame)
            if es
            else f"The indirect branch failed before abort() at frame {frame}."
        ]
        if crash["guest_lr_matches"]:
            details.append(
                spanish("reports", "worker_report.indirect_branch_failed_before_abort")
                if es
                else "The guest thread and the branch report the same LR."
            )
        if crash["render_waiting"]:
            details.append(
                spanish("reports", "worker_report.guest_thread_branch_report_same")
                if es
                else "The render thread was waiting."
            )
        details.append(
            spanish("reports", "worker_report.render_thread_waiting")
            if es
            else "The driver reported DkResult 1 afterwards. This generic code does not identify the cause."
        )
        yield (
            spanish(
                "reports", "worker_report.driver_reported_dkresult_afterwards_generic"
            )
            if es
            else "Recorded failure sequence",
            " ".join(details),
        )
    if startup := session.get("startup_workers"):
        seconds = f"{startup['wait_seconds']:.1f}"
        if "queued_starts" in startup:
            count = startup["queued_starts"]
            detail = (
                spanish("reports", "worker_report.startup_workers", count)
                if es
                else f"{count} QueuedThread starts"
            )
        else:
            count = startup["worker_starts"]
            detail = (
                spanish("reports", "worker_report.queuedthread_starts", count)
                if es
                else f"{count} worker starts"
            )
        yield (
            spanish("reports", "worker_report.worker_starts") if es else "Game startup",
            (
                spanish(
                    "reports",
                    "worker_report.game_startup",
                    seconds.replace(".", ","),
                    detail,
                )
                if es
                else f"After {seconds} s without a frame, the render queue was empty. "
                f"The log shows {detail} and ends without recording "
                "the first frame or a cause."
            ),
        )
    if stats := session.get("workers"):
        if stats["failed"]:
            yield (
                spanish("reports", "worker_report.workers")
                if es
                else "Host thread creation",
                (
                    spanish(
                        "reports", "worker_report.host_thread_creation", stats["failed"]
                    )
                    if es
                    else f"Failed attempts to start worker threads · {stats['failed']}"
                ),
            )
        yield (
            spanish("reports", "worker_report.failed_attempts_start_worker_threads")
            if es
            else "Worker threads",
            (
                spanish(
                    "reports",
                    "worker_report.worker_threads",
                    stats["starts"],
                    stats["reused"],
                    stats["active"],
                    stats["peak"],
                    stats["finished"],
                    stats["failed"],
                )
                if es
                else f"{stats['starts']} starts · {stats['reused']} reused · "
                f"{stats['active']} active · peak {stats['peak']} · "
                f"{stats['finished']} finished · {stats['failed']} failed"
            ),
        )
