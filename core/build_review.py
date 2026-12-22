"""Build-time evidence shared by both compilation paths and their reports."""

from __future__ import annotations

import hashlib
import math
import re
import struct
from html import escape

from . import boot_files, shader_native
from .catalog import linked
from .locales import spanish

MAX_FILES = 4096
MAX_BLOCKS = 65536
MAX_PER_FILE = 8192
MAX_NATIVE = shader_native.MAX_CACHE
BLOCK = struct.Struct(">4s7I")


def _block(stream, size, remaining, checkpoint):
    """Read GFD 7.x descriptors without loading or decompressing texture payloads."""
    if size < 32:
        return None
    magic, header, major, _, gpu, _, _, _ = BLOCK.unpack(stream.read(32))
    if (magic, header, major, gpu) != (b"Gfx2", 32, 7, 2):
        return None
    textures = image = mip = total = largest = stages = 0
    count = 0
    while count < min(remaining, MAX_PER_FILE):
        if not count % 64:
            checkpoint()
        count += 1
        raw = stream.read(32)
        if len(raw) != 32:
            raise ValueError("Incomplete GFD block")
        tag, header, version, _, kind, length, _, _ = BLOCK.unpack(raw)
        end = stream.tell() + length
        if tag != b"BLK{" or header != 32 or version != 1 or end > size:
            raise ValueError("Invalid GFD block")
        if kind == 1:
            if image or mip:
                raise ValueError("Missing texture payload")
            return textures, total, largest, stages, count
        if kind == 11:
            if image or mip or length < 0x9C:
                raise ValueError("Incomplete texture header")
            descriptor = stream.read(44)
            _, width, height, depth, levels, fmt, _, _, image, _, mip = struct.unpack(
                ">11I", descriptor
            )
            if not (width and height and depth and fmt and image) or levels > 14:
                raise ValueError("Invalid surface dimensions")
            textures += 1
            total += image + mip
            largest = max(largest, image + mip)
        elif kind == 12:
            if not image or length < image:
                raise ValueError("Short texture image")
            image = 0
        elif kind == 13:
            if image or not mip or length < mip:
                raise ValueError("Short mip chain")
            mip = 0
        elif kind in (5, 7, 9, 10, 15):
            if not length:
                raise ValueError("Empty shader block")
            stages += 1
        stream.seek(end)
    raise OverflowError("GFD scan budget")


def inspect_assets(game, entries, checkpoint):
    """Only inspect canonical, inventoried, standalone GFDs. Unknown layouts are advisory."""
    stats = dict.fromkeys(
        (
            "checked",
            "textures",
            "bytes",
            "largest",
            "stages",
            "suspect",
            "unknown",
            "skipped",
        ),
        0,
    )
    remaining = MAX_BLOCKS
    attempted = 0
    for name in entries:
        if not name.startswith("content/") or not name.lower().endswith(
            (".gfd", ".gtx", ".gsh")
        ):
            continue
        checkpoint()
        if attempted >= MAX_FILES or remaining <= 0:
            stats["skipped"] += 1
            continue
        attempted += 1
        try:
            parts = name.split("/")
            if any(
                not part
                or part.endswith((" ", "."))
                or ":" in part
                or "\\" in part
                or "\0" in part
                for part in parts
            ):
                raise ValueError("Noncanonical asset path")
            path = game
            for part in parts:
                path = path / part
                if linked(path):
                    raise ValueError("Linked asset")
            if not path.is_file() or game.resolve() not in path.resolve().parents:
                raise ValueError("Changed game path")
            with path.open("rb") as stream:
                info = _block(stream, path.stat().st_size, remaining, checkpoint)
        except InterruptedError:
            raise
        except OverflowError:
            stats["skipped"] += 1
            remaining -= MAX_PER_FILE
        except (ValueError, OSError, struct.error):
            stats["suspect"] += 1
            remaining -= MAX_PER_FILE
        else:
            if info is None:
                stats["unknown"] += 1
                continue
            textures, size, largest, stages, used = info
            remaining -= used
            stats["textures"] += textures
            stats["bytes"] += size
            stats["largest"] = max(largest, stats["largest"])
            stats["checked"] += 1
            stats["stages"] += stages
    return stats


def _embedded(nro, names, work, checkpoint):
    # The linker supplies section-relative image offsets. Never accept a
    # marker from the appended icon or NACP as evidence of embedded data.
    positions = {
        label: int(addr, 16)
        for addr, label in re.findall(
            r"^([a-fA-F0-9]+) [a-zA-Z] coffee_((?:seed|native|files)_(?:start|end))\r?$",
            names,
            re.MULTILINE,
        )
    }
    sizes = {}
    with nro.open("rb") as image:
        header = image.read(0x80)
        if len(header) != 0x80 or header[16:20] != b"NRO0":
            raise ValueError("Invalid image")
        start, length = struct.unpack_from("<II", header, 0x28)
        if (
            not start + length
            <= struct.unpack_from("<I", header, 0x18)[0]
            <= nro.stat().st_size
        ):
            raise ValueError("Invalid read-only segment")
        for key, extension, limit in (
            ("seed", "wgs", shader_native.MAX_DATA),
            ("native", "wdk", MAX_NATIVE),
            ("files", "files", boot_files.LIMIT),
        ):
            checkpoint()
            lo, hi = positions[key + "_start"], positions[key + "_end"]
            path = work / ("coffee." + extension)
            n = path.stat().st_size
            if not start <= lo <= hi <= start + length or hi - lo != n or n > limit:
                raise ValueError("Invalid resource span")
            image.seek(lo)
            with path.open("rb") as original:
                remaining = n
                while remaining:
                    checkpoint()
                    step = min(remaining, 1 << 20)
                    block = original.read(step)
                    if len(block) != step or block != image.read(step):
                        raise ValueError("Embedded bytes changed")
                    remaining -= step
            sizes[key] = n
    return sizes


def check_image(nro, names, work, info, checkpoint):
    """Stop packaging if the built image differs from the prepared assets."""
    try:
        sizes = _embedded(nro, names, work, checkpoint)
        if sizes["seed"] != info["bytes"] or sizes["native"] != info["native_bytes"]:
            raise ValueError("Source size mismatch")
        expected = {}
        for _, batch in shader_native.batches((work / "coffee.wgs").read_bytes()):
            expected.update(batch)
        if (list(expected.values()).count(4), list(expected.values()).count(0)) != (
            info["pixel"],
            info["vertex"],
        ):
            raise ValueError("Stage mismatch")
        blob = (work / "coffee.wdk").read_bytes()
        count = (
            sum(1 for _ in shader_native.checked(blob, expected, limit=MAX_NATIVE))
            if blob
            else 0
        )
        if count != info["native"]:
            raise ValueError("Native count mismatch")
        if sizes["files"]:
            manifest = (work / "coffee.files").read_bytes()
            if (
                manifest[:4] != b"CFI1"
                or hashlib.sha256(manifest[:16] + manifest[48:]).digest()
                != manifest[16:48]
            ):
                raise ValueError("Damaged SD inventory")
        return {"embedded": True, "inventory": bool(sizes["files"])}
    except InterruptedError:
        raise
    except (OSError, KeyError, ValueError, TypeError, struct.error) as error:
        raise ValueError(spanish("diagnostics", "quality.image")) from error


def observations(history, spec):
    """Only match sessions pinned to the same RPX. Never copy logs or paths."""
    result = dict.fromkeys(
        ("sessions", "exits", "crashes", "gpu", "uploads", "hitches", "formats"), 0
    )
    means = []
    if (
        history is not None
        and re.fullmatch(r"[a-fA-F0-9]{64}", str(spec.get("sha256")))
        and spec.get("log_profile")
    ):
        for session, binding, _ in history.by_profile.get(
            spec["log_profile"], {}
        ).values():
            if binding != spec["sha256"] or binding == "ambiguous":
                continue

            def section(key, row=session):
                part = row.get(key)
                return part if isinstance(part, dict) else {}

            result["sessions"] += 1
            result["exits"] += session.get("status") == "exit"
            result["crashes"] += session.get("status") in ("crash", "fatal", "branch")
            result["gpu"] += any(
                section("gpu").get(k)
                for k in ("queue_fault", "driver_abort", "error", "notification")
            )
            result["uploads"] += bool(section("texture_uploads").get("failed"))
            result["formats"] += bool(session.get("gx2_formats"))
            result["hitches"] += bool(
                section("hitches").get("count")
                or section("shader_hitches").get("count")
            )
            fps = section("fps")
            value = fps.get("mean")
            if (
                type(fps.get("samples")) is int
                and fps["samples"] > 0
                and type(value) in (float, int)
                and 0 <= value <= 10000
                and math.isfinite(value)
            ):
                means.append(value)
    if means:
        result.update(min_fps=round(min(means), 2), max_fps=round(max(means), 2))
    return result


def make(spec, assets, history):
    info = spec.get("shader_sources") or {}
    return {
        "schema": 1,
        "scan_failed": info.get("scanned") is False,
        "assets": assets,
        "history": observations(history, spec),
        "limited": sum(
            policy != "audio" for policy in spec.get("adapted_services", {}).values()
        ),
        "image": spec.get("image_check") or {},
        "stages": info.get("pixel", 0) + info.get("vertex", 0),
        "native": info.get("native", 0),
        "skipped": info.get("skipped", 0),
        "recovered": info.get("recovered", 0),
    }


_EN = {
    "title": "Build checks",
    "status": "Review recommended",
    "ok": "PC checks complete",
    "images": "Executable",
    "verified": "Embedded shaders and file index verified",
    "noindex": "Shader data verified. File preload index unavailable.",
    "limited": "Limited services",
    "services": "{0} imports depend on limited services. Check Compatibility below.",
    "textures": "Textures",
    "scan": "{0} GFD files checked. {1} textures, {2} MiB in the largest texture.",
    "none": "No standalone GFD files verified. Packed assets and runtime textures still need testing.",
    "excluded": "Check {0} suspect files. {1} files were unsupported or outside the scan budget.",
    "graphics": "Shaders and lighting",
    "stages": "{0} of {1} prepared shader stages compiled for the GPU. {2} recovered in smaller batches.",
    "noshader": "No shaders prepared on the PC. Compilation may occur during play.",
    "incomplete": "Shader discovery failed. Coverage is unknown.",
    "dropped": "{0} shader candidates skipped.",
    "sessions": "Earlier sessions",
    "history": "{0} sessions for this executable. {1} abnormal exits, {2} GPU faults, {3} failed texture uploads, {4} sessions with frame stalls and {5} with format warnings.",
    "nodata": "No prior sessions matched this executable.",
    "fps": "Previous session averages ranged from {0} to {1} FPS.",
    "console": "Console test required",
    "todo": "Check frame pacing, lighting, texture rendering and scene transitions on the console. Import a session report in Diagnostics to compare later builds.",
    "gui": "{0} \u00b7 GPU {1}/{2} \u00b7 Limited imports · {3} \u00b7 FPS and visuals need a console test.",
}


def _read(port):
    """Reports can be reopened from older or edited manifests."""
    if not isinstance(port, dict) or not isinstance(q := port.get("quality"), dict):
        return None
    if type(q.get("schema")) is not int or q["schema"] != 1:
        return None
    a, h, i = (q.get(k) for k in ("assets", "history", "image"))
    if not all(isinstance(item, dict) for item in (a, h, i)):
        return None
    if i.get("embedded") is not True or type(i.get("inventory")) is not bool:
        return None
    for data, keys in (
        (a, "textures checked largest suspect skipped unknown"),
        (h, "sessions crashes gpu uploads hitches formats"),
        (q, "limited stages native recovered skipped"),
    ):
        for k in keys.split():
            if type(data.get(k)) is not int or not 0 <= data[k] <= 2**63 - 1:
                return None
    if not q["recovered"] <= q["native"] <= q["stages"] <= 4096:
        return None
    if (h.get("min_fps") is not None or h.get("max_fps") is not None) and (
        not all(
            type(h.get(k)) in (int, float) and 0 <= h[k] <= 10000
            for k in ("min_fps", "max_fps")
        )
        or h["min_fps"] > h["max_fps"]
    ):
        return None
    return q, a, h, i


def describe(port, lang, *, brief=False):
    parsed = _read(port)
    if not parsed:
        return ""
    q, a, h, i = parsed

    messages = _EN
    if lang == "es":
        messages = {
            "title": spanish("reports", "quality.title"),
            "status": spanish("reports", "quality.status"),
            "ok": spanish("reports", "quality.ok"),
            "images": spanish("reports", "quality.images"),
            "verified": spanish("reports", "quality.verified"),
            "noindex": spanish("reports", "quality.noindex"),
            "limited": spanish("reports", "quality.limited"),
            "services": spanish("reports", "quality.services"),
            "textures": spanish("reports", "quality.textures"),
            "scan": spanish("reports", "quality.scan"),
            "none": spanish("reports", "quality.none"),
            "excluded": spanish("reports", "quality.excluded"),
            "graphics": spanish("reports", "quality.graphics"),
            "stages": spanish("reports", "quality.stages"),
            "noshader": spanish("reports", "quality.noshader"),
            "incomplete": spanish("reports", "quality.incomplete"),
            "dropped": spanish("reports", "quality.dropped"),
            "sessions": spanish("reports", "quality.sessions"),
            "history": spanish("reports", "quality.history"),
            "nodata": spanish("reports", "quality.nodata"),
            "fps": spanish("reports", "quality.fps"),
            "console": spanish("reports", "quality.console"),
            "todo": spanish("reports", "quality.todo"),
            "gui": spanish("reports", "quality.gui"),
        }

    def t(key, *args):
        return messages[key].format(*args)

    flags = [h[k] for k in ("crashes", "gpu", "uploads", "hitches", "formats")]
    warning = (
        any(flags)
        or a["suspect"]
        or a["unknown"]
        or a["skipped"]
        or q["limited"]
        or not i["inventory"]
        or q["native"] < q["stages"]
        or q["skipped"]
        or q.get("scan_failed")
    )
    status = t("status" if warning else "ok")
    if brief:
        return t("gui", status, q["native"], q["stages"], q["limited"])
    rows = [(t("images"), t("verified" if i["inventory"] else "noindex"))]
    if q["limited"]:
        rows.append((t("limited"), t("services", q["limited"])))
    textures = (
        t("scan", a["checked"], a["textures"], round(a["largest"] / (1 << 20), 2))
        if a["checked"]
        else t("none")
    )
    if a["suspect"] or a["unknown"] or a["skipped"]:
        textures += " " + t("excluded", a["suspect"], a["unknown"] + a["skipped"])
    rows.append((t("textures"), textures))
    shading = (
        t("stages", q["native"], q["stages"], q["recovered"])
        if q["stages"]
        else t("noshader")
    )
    if q.get("scan_failed"):
        shading += " " + t("incomplete")
    if q["skipped"]:
        shading += " " + t("dropped", q["skipped"])
    rows.append((t("graphics"), shading))
    previous = t("history", h["sessions"], *flags) if h["sessions"] else t("nodata")
    if h["sessions"] and h.get("min_fps") is not None:
        previous += " " + t("fps", h["min_fps"], h["max_fps"])
    rows.extend(((t("sessions"), previous), (t("console"), t("todo"))))
    return (
        "<section><h2>"
        + escape(t("title"))
        + " · "
        + escape(status)
        + "</h2>"
        + "".join(
            "<p><strong>" + escape(name) + "</strong><br>" + escape(text) + "</p>"
            for name, text in rows
        )
        + "</section>"
    )
