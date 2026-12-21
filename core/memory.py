"""Re-evaluate saved sessions against today's engines, without modifying old reports.

The workspace's session reports are the persistent journal. A renamed log is
one observation. Prior observations can veto a retry, never authorize one.
"""

import hashlib
import re
from collections import Counter, defaultdict

from core.locales import spanish

from . import catalog
from .build import read


def _safe(file, limit):
    if catalog.linked(file) or not file.is_file() or file.stat().st_size > limit:
        raise ValueError("Invalid history file")
    return read(file)


def _events(folder):
    data = _safe(folder / "sesion.json", 8 << 20)
    rows = data["sessions"]
    if not isinstance(rows, list) or not 1 <= len(rows) <= 64:
        raise ValueError("Invalid session count")
    digest = hashlib.sha256()
    for s in rows:
        digest.update(s["name"].encode("utf-8") + b"\0" + bytes.fromhex(s["sha256"]))
        if (
            not re.fullmatch("[0-9a-f]{64}", s["sha256"])
            or not isinstance(s["profile"], str)
            or len(s["profile"]) > 120
            or not isinstance(s.get("fps"), dict)
            or not isinstance(s.get("branch") or {}, dict)
            or any(
                not isinstance(s.get(k, {}), dict)
                for k in (
                    "gpu",
                    "shader_prep",
                    "shader_hitches",
                    "file_check",
                    "texture_uploads",
                    "workers",
                    "startup_workers",
                )
            )
            or any(
                not isinstance(s.get(k, []), list)
                or not all(isinstance(v, str) for v in s.get(k, []))
                for k in ("dynamic_imports", "gx2_formats")
            )
        ):
            raise ValueError("Invalid session")
    if folder.name != digest.hexdigest()[:16]:
        raise ValueError("Unexpected session directory")
    bindings = {}
    pinned = {}
    revision = folder / "Revision.json"
    if revision.exists():
        rec = _safe(revision, 2 << 20)
        if rec["logs"] != [s["sha256"] for s in rows]:
            raise ValueError("Session receipt mismatch")
        pinned = rec.get("bindings", {})
        if not isinstance(pinned, dict) or not all(
            re.fullmatch("[0-9a-f]{64}", v) for v in pinned.values()
        ):
            raise ValueError("Bad binding")
        for check in rec["checks"]:
            if check.get("rpx_sha256"):
                if not re.fullmatch("[0-9a-f]{64}", check["rpx_sha256"]):
                    raise ValueError("Bad binding")
                bindings[check["profile"]] = check["rpx_sha256"]
    return [
        (s, pinned.get(s["sha256"], bindings.get(s["profile"])), len(rows))
        for s in rows
    ]


_BAD = (
    AttributeError,
    KeyError,
    ValueError,
    TypeError,
    OverflowError,
    OSError,
    RecursionError,
)


class Journal:
    def __init__(self, output, cancelled=lambda: False):
        self.by_profile = defaultdict(dict)
        self.batches = {}
        self.skipped = 0
        self.limited = False
        root = output / "Sesiones"
        if not root.is_dir() or catalog.linked(root) or catalog.linked(output):
            return
        try:
            dated = []
            for path in root.iterdir():
                if re.fullmatch("[a-f0-9]{16}", path.name):
                    try:
                        dated.append((path.lstat().st_mtime_ns, path))
                    except OSError:
                        self.skipped += 1
            folders = [p for _, p in sorted(dated, reverse=True)]
        except OSError:
            self.skipped += 1
            return
        remaining = 64 << 20
        for folder in folders:
            if cancelled():
                raise InterruptedError(spanish("reports", "memory.cancelled"))
            try:
                if catalog.linked(folder):
                    raise ValueError("Linked report")
                size = (folder / "sesion.json").lstat().st_size
                if size > 8 << 20:
                    raise ValueError("Oversized history file")
                remaining -= size
                if remaining < 0:
                    self.limited = True
                    break
                for s, binding, count in _events(folder):
                    self.batches[folder] = count
                    events = self.by_profile[s["profile"]]
                    key = s["sha256"]
                    previous = events.get(key)
                    if previous is None or (binding and not previous[1]):
                        events[key] = (s, binding, folder)
                    elif previous[1] and binding and previous[1] != binding:
                        events[key] = (s, "ambiguous", folder)
            except _BAD:
                self.skipped += 1

    def pins(self, sessions):
        return {
            s["sha256"]: record[1]
            for s in sessions
            if (record := self.by_profile.get(s["profile"], {}).get(s["sha256"]))
            and record[1]
        }

    def summary(self, spec, exclude=()):
        """Only evidence bound to this executable participates in retry decisions."""
        from .review import inspect_sessions

        summary = Counter()
        repeated = set()
        found = set()
        for key, (s, binding, _) in self.by_profile.get(
            spec["log_profile"], {}
        ).items():
            if key in exclude or binding != spec["sha256"]:
                continue
            try:
                item = inspect_sessions([s], spec)
            except _BAD:
                continue
            summary["sessions"] += 1
            if item["followup"]:
                summary["clean"] += 1
            if item.get("other"):
                summary["pending"] += 1
            found.update(item["fixes"])
            repeated.update(item["repeated"])
        return dict(summary, matched=sorted(found), repeated=sorted(repeated))

    def compare(self, state, sessions, spec):
        """Do not blindly send the same update again after a later recurrence."""
        state["rpx_sha256"] = spec["sha256"]
        prior = self.summary(spec, {s["sha256"] for s in sessions})
        state["history"] = prior
        if self.limited or self.skipped:
            state["partial_history"] = True
        overlap = set(state["fixes"]).intersection(prior["repeated"])
        if overlap:
            state["repeated"] = sorted(set(state["repeated"]) | overlap)
            state["status"] = "regression"
        # A separate, clean launch is evidence, not proof of an end-to-end fix.
        if (
            state["status"] == "clear"
            and state["followup"]
            and not state.get("incomplete")
            and not state["other"]
            and not prior.get("repeated")
            and set(prior["matched"]) - {"game_data"}
        ):
            state["status"] = "observed"
            state["previous_fixes"] = sorted(set(prior["matched"]) - {"game_data"})

    def cases(self, output):
        """Reclassify old failures when a new release gains a matching rule."""
        from . import review

        if not self.by_profile:
            return []
        by_name = defaultdict(list)
        for _, spec in review.library_engines(output):
            by_name[spec["log_profile"]].append(spec)
        groups = {}
        followups = {}
        for profile, events in self.by_profile.items():
            choices = by_name.get(profile, ())
            for s, binding, path in events.values():
                spec = choices[0] if len(choices) == 1 else None
                if spec and binding and spec["sha256"] != binding:
                    spec = None
                try:
                    state = review.inspect_sessions([s], spec) if spec else {}
                    issues = _issues(s, state)
                except _BAD:
                    self.skipped += 1
                    continue
                if state.get("followup") and binding:
                    followups.setdefault((profile, binding), path)
                for category, signature in issues:
                    key = (profile, binding, category, signature)
                    record = groups.setdefault(
                        key,
                        {
                            "profile": (spec.get("title") or profile)
                            if spec
                            else profile,
                            "category": category,
                            "signature": signature,
                            "count": 0,
                            "folder": path,
                            "batch": self.batches[path],
                            "version": s.get("engine_version") or s.get("nexo_version"),
                        },
                    )
                    record["count"] += 1
        # A newer recurrence supersedes all offers of the exact same fix.
        for (profile, binding, category, signature), item in list(groups.items()):
            if category == "repeated":
                groups.pop((profile, binding, "available", signature), None)
            elif (
                category == "available"
                and signature != "game_data"
                and (profile, binding) in followups
            ):
                item["category"] = "observed"
                item["folder"] = followups[profile, binding]
        priority = [
            "repeated",
            "available",
            "gpu",
            "prep",
            "files",
            "worker_failure",
            "startup_workers",
            "unknown",
            "incomplete",
            "unbound",
            "observed",
        ]
        return sorted(groups.values(), key=lambda g: priority.index(g["category"]))


def _issues(s, state):
    if not state:
        return [("unbound", "")]
    items = [("repeated", k) for k in state["repeated"]] + [
        ("available", k) for k in state["fixes"]
    ]
    gpu = s.get("gpu", {})
    prep = s.get("shader_prep", {})
    if not any(k == "vertex_commands" for _, k in items) and (
        gpu.get("queue_fault")
        or gpu.get("error")
        or gpu.get("notification")
        or gpu.get("driver_abort")
    ):
        code = gpu.get("driver_abort")
        if type(code) is int and 1 <= code <= 9:
            items.append(("gpu", f"DkResult {code}"))
        else:
            items.append(
                ("gpu", str(gpu.get("error") or gpu.get("notification") or "GX2")[:52])
            )
    if prep.get("failed") or prep.get("timeout") or prep.get("invalid_list"):
        items.append(("prep", ""))
    if (s.get("file_check") or {}).get("errors"):
        items.append(("files", ""))
    if state.get("worker_failure"):
        items.append(("worker_failure", ""))
    elif state.get("startup_workers"):
        items.append(("startup_workers", ""))
    if state["other"] and not any(
        k in ("gpu", "prep", "files", "worker_failure") for k, _ in items
    ):
        branch = s.get("branch") or {}
        signals = s.get("dynamic_imports", []) + s.get("gx2_formats", [])
        evidence = [branch.get("target"), branch.get("lr"), *signals]
        items.append(("unknown", " · ".join(str(x) for x in evidence if x)[:124]))
    if state.get("incomplete") and not items:
        items.append(("incomplete", ""))
    return items


def resumable(data):
    """Offer a retry only if this exact edition can bind every saved import."""
    from . import ports, report, review

    try:
        if (
            data.get("kind") != "base"
            or data.get("port", {}).get("status") != "pending"
        ):
            return False
        missing = report.missing_functions(data)
        module = review.library_module(data)
        if (
            not missing
            or not module
            or data.get("translation", {}).get("has_unimplemented")
        ):
            return False
        pair = ports.find_profile(data, module)
        if not pair or pair[1].get("type") != "automatic":
            return False
        spec = pair[1]
        aliases = spec.get("import_aliases", {})
        exports = set(spec["exports"])
        return all(
            symbol in exports or aliases.get(symbol.replace(".", "_")) in exports
            for symbol in missing
        )
    except _BAD:
        return False


def build_cases(output):
    """Recheck the newest failed project per executable without opening the game."""
    from . import report, review

    seen = set()
    for folder, data in review.projects(output):
        try:
            port = data.get("port")
            if data.get("kind") != "base" or not isinstance(port, dict):
                continue
            mod = review.library_module(data)
            if not mod:
                continue
            key = (data["title_id"], data["version"], mod["sha256"])
            if key in seen:
                continue
            seen.add(key)
            missing = report.missing_functions(data)
            if not missing or port.get("status") != "pending":
                continue
            available = resumable(data)
            yield {
                "category": "retry_build" if available else "blocked_build",
                "folder": folder,
                "project": data,
                "profile": data["title"],
                "count": len(missing),
                "signature": "",
            }
        except _BAD:
            continue


def case_labels(lang):
    labels = {
        "startup_workers": (
            "Repeated worker starts · log ends without recording the first frame",
            spanish("reports", "memory.repeated_worker_starts_log_ends"),
        ),
        "worker_failure": (
            "The engine reported a failed worker start",
            spanish("reports", "memory.engine_reported_failed_worker_start"),
        ),
        "files": (
            "Some game files could not be verified",
            spanish("reports", "memory.some_game_files_could_not"),
        ),
        "retry_build": (
            "All required functions are available. Resume this port from its project.",
            spanish("reports", "memory.all_required_functions_available_resume"),
        ),
        "blocked_build": (
            "Build waiting for Wii U functions",
            spanish("reports", "memory.build_waiting_for_wii_u"),
        ),
        "observed": (
            "No repeat in a session on the updated engine",
            spanish("reports", "memory.no_repeat_session_updated_engine"),
        ),
        "repeated": (
            "Seen again after a fix",
            spanish("reports", "memory.seen_again_after_fix"),
        ),
        "available": (
            "Matching fix in this release",
            spanish("reports", "memory.matching_fix_release"),
        ),
        "gpu": (
            "GPU fault · cause under review",
            spanish("reports", "memory.gpu_fault_cause_under_review"),
        ),
        "prep": (
            "Shader preparation needs review",
            spanish("reports", "memory.shader_preparation_needs_review"),
        ),
        "unknown": (
            "No matching repair",
            spanish("reports", "memory.no_matching_repair"),
        ),
        "incomplete": ("Incomplete log", spanish("reports", "memory.incomplete_log")),
        "unbound": (
            "Edition could not be matched",
            spanish("reports", "memory.edition_could_not_be_matched"),
        ),
    }
    return {k: v[int(lang == "es")] for k, v in labels.items()}


def notes(state, lang):
    from .knowledge import titles

    es = lang == "es"
    lines = []
    for key in ("worker_failure", "startup_workers"):
        if state.get(key):
            lines.append(case_labels(lang)[key])
    hist = state.get("history", {})
    if hist.get("sessions"):
        lines.append(
            (
                spanish("reports", "memory.other_logs")
                if es
                else "Other logs for this edition"
            )
            + " · "
            + str(hist["sessions"])
        )
    if state.get("partial_history"):
        lines.append(
            spanish("reports", "memory.other_logs_for_edition")
            if es
            else "Some session history could not be read."
        )
    for key in ["fixes", "repeated", "previous_fixes"]:
        for fix in state.get(key, []):
            names = titles([fix], lang)
            labels = state.get("labels", {}).get(fix)
            if names:
                lines.extend(names)
            elif (
                isinstance(labels, list)
                and len(labels) == 2
                and all(isinstance(s, str) for s in labels)
            ):
                lines.append(labels[int(es)])
            else:
                lines.append(str(fix))
    return list(dict.fromkeys(lines))
