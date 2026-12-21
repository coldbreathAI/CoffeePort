"""Validate the structure of installation packages and interface with the local CDecrypt tool."""

import hashlib
import shutil
import struct
import subprocess
import time
from pathlib import Path

from core.locales import spanish

from .catalog import linked


def check_package(path: Path):
    files = {}
    for f in path.iterdir():
        if linked(f):
            raise ValueError(spanish("diagnostics", "packages.linked_entry", f.name))
        if not f.is_file():
            continue
        key = f.name.casefold()
        if key in files:
            raise ValueError(
                spanish("diagnostics", "packages.ambiguous_filenames", f.name)
            )
        files[key] = f
    tmd = files.get("title.tmd")
    if not tmd or tmd.stat().st_size > 8 * 1024**2:
        raise ValueError(spanish("diagnostics", "packages.missing_tmd"))
    data = tmd.read_bytes()
    if len(data) < 0xB04:
        raise ValueError(spanish("diagnostics", "packages.bad_tmd"))
    title = data[0x18C:0x194].hex().upper()
    version, n = struct.unpack_from(">HH", data, 0x1DC)
    if n == 0 or len(data) < 0xB04 + n * 48:
        raise ValueError(spanish("diagnostics", "packages.content_table"))
    ids, indices, total, tables = set(), set(), 0, 0
    for i in range(n):
        cid, idx, flags, size, digest = struct.unpack_from(
            ">IHHQ32s", data, 0xB04 + i * 48
        )
        if cid in ids or idx in indices:
            raise ValueError(spanish("diagnostics", "packages.duplicate_entries"))
        ids.add(cid)
        indices.add(idx)
        name = f"{cid:08x}"
        app = files.get(name + ".app")
        if not app:
            raise ValueError(spanish("diagnostics", "packages.missing_file", name))
        if app.stat().st_size not in (size, (size + 15) // 16 * 16):
            raise ValueError(spanish("diagnostics", "packages.wrong_size", app.name))
        total += size
        if flags & 2:
            h = files.get(name + ".h3")
            if not h or not 0 < h.stat().st_size <= 8 * 1024**2:
                raise ValueError(
                    spanish("diagnostics", "packages.missing_or_damaged_h3", name)
                )
            if hashlib.sha1(h.read_bytes()).digest() != digest[:20]:
                raise ValueError(spanish("diagnostics", "packages.wrong_hash", h.name))
            tables += 1
    if "title.tik" not in files or files["title.tik"].stat().st_size == 0:
        raise ValueError(spanish("diagnostics", "packages.incomplete"))
    return {
        "title_id": title,
        "version": version,
        "contents": n,
        "bytes": total,
        "tables": tables,
    }


def convert(path, dest, tool, log=print, cancelled=lambda: False):
    info = check_package(path)
    log(
        spanish(
            "diagnostics",
            "packages.summary",
            info["title_id"],
            info["contents"],
            info["tables"],
        )
    )
    if not Path(tool).is_file():
        raise RuntimeError(spanish("diagnostics", "packages.tool_missing"))
    if shutil.disk_usage(dest.parent).free < info["bytes"] + 64 * 1024**2:
        raise RuntimeError(spanish("diagnostics", "packages.free_space"))
    dest.mkdir(exist_ok=True)
    if linked(dest) or any(dest.iterdir()):
        raise RuntimeError(spanish("diagnostics", "packages.output"))
    log(spanish("diagnostics", "packages.converting"))
    with subprocess.Popen(
        [str(Path(tool).resolve()), str(path.resolve()), str(dest.resolve())],
        cwd=dest,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    ) as proc:
        try:
            start = last = time.monotonic()
            while proc.poll() is None:
                if cancelled():
                    raise InterruptedError(
                        spanish("diagnostics", "packages.conversion_cancelled")
                    )
                if time.monotonic() - last >= 10:
                    log(
                        spanish(
                            "diagnostics",
                            "packages.extracting",
                            int(time.monotonic() - start),
                        )
                    )
                    last = time.monotonic()
                time.sleep(0.2)
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait()
        if proc.returncode:
            raise RuntimeError(
                spanish("diagnostics", "packages.conversion_error", proc.returncode)
            )
    if not (dest / "content").is_dir():
        raise RuntimeError(spanish("diagnostics", "packages.missing_output_content"))
    return info
