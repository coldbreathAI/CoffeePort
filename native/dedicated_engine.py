"""Rebuild the dedicated kit from its pinned, game-free runtime baseline.

Run native/dedicated_engine.py [gfx/deko/surfaces ...] with the local SDK.
Arguments are additional native/src C++ unit names without the .cpp suffix.
The input kit is immutable. Pin the printed SHA-256 in core/edition.py after
validating the output. No translation, game files or installed app are used.
"""

import argparse
import concurrent.futures
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import gpu_report
import port
from package_guides import runtime_guide

ROOT = port.ROOT.parent
ENGINES = ROOT / "local/engines"
BASE_ID = "04337a0c50e14801380da1cd45633722be23d7d71a2895616c12a926715e3250"
BASE = ENGINES / BASE_ID
UNITS = (
    "main",
    "nexo_profile",
    "platform/input_switch",
    "platform/main_switch",
    "platform/hostui_switch",
    "hle/fs",
    "gfx/deko/backend",
    "gfx/deko/shaders_dk",
    "gfx/deko/surfaces",
    "gfx/deko/draw",
    "gfx/deko/memory",
)
DOCS = ("LEEME.txt", "ACTUALIZAR.txt")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify(folder, key):
    from core.engine_verify import validate

    spec = validate(folder, {key})
    if spec["hooks"] != port.HOOKS or spec["sha256"] != port.RPXSHA:
        raise ValueError("Unexpected dedicated runtime ABI")
    for name, sha in spec["files"].items():
        if digest(folder / name) != sha:
            raise ValueError(f"Changed kit file: {name}")
    return spec


def select(units, spec):
    """Match only existing link inputs, including individual Deko support members."""
    archive = subprocess.check_output(
        [port.PFX + "ar.exe", "t", BASE / "support.a"], text=True
    ).splitlines()
    direct, members = {}, {}
    for unit in dict.fromkeys((*UNITS, *units)):
        if not re.fullmatch(r"\w+(?:/\w+)*", unit, re.ASCII):
            raise ValueError(f"Invalid unit name: {unit}")
        source = port.SRC / (unit + ".cpp")
        if not source.is_file() or source.resolve() != source:
            raise ValueError(f"Missing or redirected source: {unit}")
        obj = unit.replace("/", "_") + ".o"
        if obj in spec["files"] and spec["link"].count("@KIT@/" + obj) == 1:
            direct[unit] = obj
        elif unit.startswith("gfx/deko/") and archive.count(source.stem + ".o") == 1:
            members[unit] = source.stem + ".o"
        else:
            raise ValueError(f"No matching runtime object in the baseline for {unit}")
    return direct, members


def compile_units(work, objects):
    flags = port.params()
    for path in (port.HOME, port.WW, port.ROOT, port.DK):
        for variant in sorted({str(path), path.as_posix()}):
            flags.append("-ffile-prefix-map=" + variant + "=.")

    def compile_one(unit):
        print(unit, flush=True)
        args = flags.copy()
        if unit.startswith(("gx2/", "gfx/deko/")):
            args.extend(["-include", port.WW / "runtime/third_party/cemu/cemu_shim.h"])
        source = port.SRC / (unit + ".cpp")
        obj = objects[unit]
        subprocess.run(args + ["-c", source, "-o", obj], check=True, cwd=work)
        subprocess.run([port.PFX + "strip.exe", "-g", obj], check=True, cwd=work)
        if b"c:/users/" in (work / obj).read_bytes().lower().replace(b"\\", b"/"):
            raise ValueError(f"Local path embedded in {obj}")

    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(compile_one, objects))


def check_symbols(folder, spec):
    names = subprocess.check_output(
        [
            port.PFX + "nm.exe",
            "-g",
            "--defined-only",
            *sorted(folder.glob("*.o")),
            folder / "support.a",
        ],
        text=True,
        errors="replace",
        stderr=subprocess.DEVNULL,
    )
    hooks = re.findall(r" [tT] f_([0-9A-F]{8})$", names, re.MULTILINE)
    if sorted(hooks) != sorted(spec["hooks"]) or re.search(
        r" f_[0-9A-F]{8}_orig\b|\bg_recomp_funcs\b", names
    ):
        raise ValueError("Unexpected hooks or guest code in the dedicated runtime")
    banner = ("CoffeePort " + spec["release"] + ", build").encode()
    if banner not in (folder / "platform_main_switch.o").read_bytes():
        raise ValueError("The launch log and package versions differ")


def rebuild(units):
    labels_es = port.runtime_labels_es()
    spec = verify(BASE, BASE_ID)
    direct, members = select(units, spec)
    header = (port.SRC / "nexo_profile.h").read_text(encoding="utf-8")
    release = re.search(
        r'^#define NEXO_PORT_VERSION "(\d+\.\d+\.\d+)"$', header, re.MULTILINE
    )
    if not release:
        raise ValueError("Missing NEXO_PORT_VERSION")
    spec["release"] = release[1]
    spec["folder"] = spec["title_id"]
    spec["repairs"].append(
        {
            "id": "vertex_commands",
            "fixed": "0.1.5",
            "affected": ["0.1.4"],
            "gpu": "vertex_size_index_header",
            "labels": [
                "Vertex buffer command overlap",
                labels_es["vertex_commands"],
            ],
        }
    )
    with tempfile.TemporaryDirectory(dir=ENGINES.parent) as tmp:
        work = Path(tmp)
        compile_units(work, direct | members)
        kit = work / "kit"
        kit.mkdir()
        for name, sha in spec["files"].items():
            if name in direct.values():
                shutil.copyfile(work / name, kit / name)
            elif name in DOCS:
                (kit / name).write_bytes(runtime_guide("dedicated", name))
            else:
                shutil.copyfile(BASE / name, kit / name)
                if digest(kit / name) != sha:
                    raise ValueError(f"Source changed while copying {name}")
        if members:
            subprocess.run(
                [port.PFX + "ar.exe", "rs", kit / "support.a", *members.values()],
                cwd=work,
                check=True,
            )
        name = gpu_report.add(kit, spec["link"])
        spec["files"][name] = digest(kit / name)
        check_symbols(kit, spec)
        spec["files"] = {name: digest(kit / name) for name in spec["files"]}
        manifest = kit / "runtime.json"
        manifest.write_text(
            json.dumps(spec, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
            newline="\n",
        )
        key = digest(manifest)
        staged = kit.rename(work / key)
        verify(staged, key)
        target = ENGINES / key
        if not target.exists():
            staged.rename(target)
        verify(target, key)
        return key


if __name__ == "__main__":
    sys.path.insert(0, str(ROOT))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("units", nargs="*", help="additional unit, e.g. gfx/deko/draw")
    print(rebuild(parser.parse_args().units))
