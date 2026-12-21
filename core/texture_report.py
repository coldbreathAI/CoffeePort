"""Keep bounded measurements of texture upload bursts, independent of faults."""

import re

from core.locales import spanish

_LEGACY = re.compile(
    r"\[dk\] upload staging: frame ([1-9][0-9]{0,19}) needs more than the "
    r"([1-9][0-9]{0,3}) MiB ring; a one-off ([1-9][0-9]{0,6}) KiB block"
)
_PAGE = re.compile(
    r"\[dk\] upload pool: frame ([1-9][0-9]{0,19}), creating page ([1-9][0-9]{0,9}), "
    r"([1-9][0-9]{0,6}) KiB"
)
_FAILED = re.compile(
    r"\[dk\] upload pool: frame ([1-9][0-9]{0,19}), allocation failed, ([0-9]{1,10}) KiB"
)
_SUBMITTED = re.compile(
    r"\[dk\] upload pool: frame ([1-9][0-9]{0,19}), ([1-9][0-9]{0,9}) slices, "
    r"([1-9][0-9]{0,19}) bytes, ([1-9][0-9]{0,9}) pages, ([0-9]{1,10}) reused"
)
# Drako3D DkResult, restricted to the error values known to the bundled SDK.
DRIVER_ABORT = re.compile(r"\[gpu\] driver abort result=([1-9])")
_MESSAGES = (
    ("", ""),
    ("Unspecified failure", spanish("reports", "texture_report.unspecified_failure")),
    ("Timeout", spanish("reports", "texture_report.timeout")),
    ("Out of memory", spanish("reports", "texture_report.out_memory")),
    (
        "Operation not implemented",
        spanish("reports", "texture_report.operation_not_implemented"),
    ),
    ("Misaligned size", spanish("reports", "texture_report.misaligned_size")),
    ("Misaligned data", spanish("reports", "texture_report.misaligned_data")),
    ("Invalid input", spanish("reports", "texture_report.invalid_input")),
    ("Invalid flags", spanish("reports", "texture_report.invalid_flags")),
    ("Invalid state", spanish("reports", "texture_report.invalid_state")),
)


def record(out, line):
    if match := _LEGACY.fullmatch(line):
        frame, ring, kib = map(int, match.groups())
        # Older builds log only the first 20 allocation attempts. Never
        # interpret those attempts as total allocations or an allocation fault.
        if (out.get("frame"), out.get("ring")) != (frame, ring):
            out.update(frame=frame, ring=ring, attempts=0, kib=0)
        out["attempts"] += 1
        out["kib"] += kib
    elif match := _PAGE.fullmatch(line):
        frame, number, kib = map(int, match.groups())
        out["request"] = {"frame": frame, "number": number, "kib": kib}
    elif match := _FAILED.fullmatch(line):
        frame, kib = map(int, match.groups())
        out["failed"] = {"frame": frame, "kib": kib}
    elif match := _SUBMITTED.fullmatch(line):
        frame, slices, size, pages, reused = map(int, match.groups())
        if reused > pages or pages > slices or size < slices:
            return
        if out.get("request", {}).get("frame") == frame:
            out.pop("request")
        out["submitted"] = {
            "frame": frame,
            "slices": slices,
            "bytes": size,
            "pages": pages,
            "reused": reused,
        }


def fields(session, lang):
    def t(en, es):
        return es if lang == "es" else en

    out = session.get("texture_uploads") or {}
    result = (session.get("gpu") or {}).get("driver_abort")
    if type(result) is int and 0 < result < len(_MESSAGES):
        yield (
            t(
                "Graphics driver abort",
                spanish("reports", "texture_report.graphics_driver_abort"),
            ),
            f"DkResult {result} · " + t(*_MESSAGES[result]),
        )
    if out.get("attempts"):
        yield (
            t(
                "Texture upload overflow",
                spanish("reports", "texture_report.texture_upload_overflow"),
            ),
            t(
                f"Frame {out['frame']} · {out['ring']} MiB buffer · at least {out['attempts']} extra requests ({out['kib']} KiB recorded)",
                spanish(
                    "reports",
                    "texture_report.frame_mib_buffer_least_extra",
                    out["frame"],
                    out["ring"],
                    out["attempts"],
                    out["kib"],
                ),
            ),
        )
    if item := out.get("submitted"):
        yield (
            t(
                "Extra texture uploads submitted",
                spanish("reports", "texture_report.extra_texture_uploads_submitted"),
            ),
            t(
                f"Frame {item['frame']} · {item['bytes']} bytes in {item['slices']} transfers · {item['pages']} pages, {item['reused']} reused",
                spanish(
                    "reports",
                    "texture_report.frame_bytes_transfers_pages_4",
                    item["frame"],
                    item["bytes"],
                    item["slices"],
                    item["pages"],
                    item["reused"],
                ),
            ),
        )
    if item := out.get("request"):
        yield (
            t(
                "Last upload page requested",
                spanish("reports", "texture_report.last_upload_page_requested"),
            ),
            t(
                f"Frame {item['frame']} · page {item['number']} · {item['kib']} KiB",
                spanish(
                    "reports",
                    "texture_report.frame_page_kib",
                    item["frame"],
                    item["number"],
                    item["kib"],
                ),
            ),
        )
    if item := out.get("failed"):
        yield (
            t(
                "Upload allocation failed",
                spanish("reports", "texture_report.upload_allocation_failed"),
            ),
            t("Frame ", spanish("reports", "texture_report.frame"))
            + f"{item['frame']} · {item['kib']} KiB",
        )
