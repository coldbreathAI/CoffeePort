"""Developer-only Linux launch check for a trusted CoffeePort project.

Rebuild the guest for x86-64, exercise the generic HLE with no GPU driver,
and require real swap and draw commands. No code or saves are installed.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

NATIVE = Path(__file__).resolve().parents[1]
UNITS = [
    "core",
    "crash_memory",
    "game_clock",
    "main_profile",
    "nexo_offline",
    "peekz",
    "perf_metrics",
    "render_prof",
    "threads",
    "write_watch",
    "head",
    "headless",
    "null_render",
    "gx2/fetch_attributes",
    "gx2/gx2_core",
    "gx2/gx2_resources",
    "gx2/gx2_shader_regs",
    "gx2/gx2_state",
    "hle/ax",
    "hle/coreinit_mem",
    "hle/coreinit_misc",
    "hle/erreula",
    "hle/fs",
    "hle/fs_problems",
    "hle/local_services",
    "hle/offline_olv",
    "hle/os_time",
    "hle/padscore",
    "hle/snd_user",
    "hle/swkbd",
    "hle/system_stubs",
    "hle/zlib_hle",
]


def read(path):
    return json.loads(path.read_bytes())


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def host_workers(src):
    # Only the host work queue and stack size change here. Never use libnx APIs on Linux.
    for path in (src / "threads.cpp", src / "hle/coreinit_threads.inc"):
        text = path.read_text()
        text = text.replace(
            "#if defined(NEXO_GENERIC) && !defined(__SWITCH__)", "#if 0"
        )
        text = text.replace(
            "#if defined(NEXO_GENERIC) && defined(__SWITCH__)", "#ifdef NEXO_GENERIC"
        )
        for marker in ("WorkerTicket*", "// Horizon commits"):
            target = "#ifdef __SWITCH__\n    " + marker
            if path.name == "threads.cpp" and target not in text:
                raise RuntimeError("The host queue test needs updating")
            text = text.replace(target, "#ifdef NEXO_GENERIC\n    " + marker)
        path.write_text(text)


def route_environment(opt):
    """The harness cannot inherit a previous session's controller settings."""
    env = {
        key: value
        for key, value in os.environ.items()
        if not key.startswith("COFFEE_TEST_")
    }
    if watch := getattr(opt, "watch_read", None):
        if (
            not watch.startswith("content/")
            or "\\" in watch
            or any(x in (".", "..", "") for x in watch.split("/"))
            or any(ord(x) < 32 for x in watch)
        ):
            raise ValueError("Watch a relative content/ path inside the game")
        env["COFFEE_TEST_WATCH"] = "vol/" + watch
    if opt.buttons:
        if not re.fullmatch(r"[ABXYUDLR.+-]{1,2048}", opt.buttons):
            raise ValueError("Invalid button sequence")
        if not 0 < opt.hold < opt.step <= opt.swaps or not 0 <= opt.first < opt.swaps:
            raise ValueError("Choose a valid first frame, hold and interval")
        if opt.stop and not opt.first < opt.stop <= opt.swaps:
            raise ValueError("The last input frame must be inside the test")
        for key in ("buttons", "first", "step", "hold", "stop"):
            env["COFFEE_TEST_" + key.upper()] = str(getattr(opt, key))
    if not 0 <= opt.after < opt.swaps or (opt.after and not opt.expect):
        raise ValueError(
            "Choose a valid post-checkpoint frame count and at least one checkpoint"
        )
    for step in opt.expect:
        kind, _, suffix = step.partition("=")
        if (
            kind not in ("read", "save")
            or not suffix
            or "\\" in suffix
            or any(x in (".", "..", "") for x in suffix.split("/"))
            or any(ord(x) < 32 for x in suffix)
        ):
            raise ValueError(
                "Use read=filename or save=filename, optionally with a directory suffix"
            )
    return env


def read_coverage(text, size):
    """Count unique bytes even for overlapping reads, seeks and multiple handles."""
    if size <= 0:
        raise ValueError("An empty file cannot prove streaming progress")
    intervals = []
    for pos, length in re.findall(r"^\[test-range\] (\d+) (\d+)$", text, re.MULTILINE):
        lo, count = int(pos), int(length)
        if not count or lo + count > size:
            raise ValueError("Unexpected byte range in the test log")
        intervals.append((lo, lo + count))
    end = covered = 0
    for lo, hi in sorted(intervals):
        covered += max(0, hi - max(end, lo))
        end = max(end, hi)
    if not covered:
        raise SystemExit("The selected file was never read")
    print(
        f"Host reads covered {covered}/{size} unique bytes. This does not verify decoding."
    )
    return covered


def check_route(text, expected, swaps, after=0):
    """Require ordered, successful operations, optionally followed by more swaps."""
    if not expected:
        return
    index = 0
    last = -1
    for hit in re.finditer(
        r"^\[test-io\] (\d+) (read|save) (\d+) ([^\r\n]+)$", text, re.MULTILINE
    ):
        frame, operation, size, path = hit.groups()
        mode, _, suffix = expected[index].partition("=")
        if operation != mode or not path.casefold().endswith("/" + suffix.casefold()):
            continue
        if (operation == "read" and int(size) == 0) or not last <= int(frame) <= swaps:
            continue
        last = int(frame)
        print(f"Observed {expected[index]} at swap {last}")
        index += 1
        if index == len(expected):
            if swaps - last < after:
                raise SystemExit("Too few swaps after the last checkpoint")
            print(f"Observed {swaps - last} swaps after the final checkpoint.")
            return
    raise SystemExit("Did not reach checkpoint " + expected[index])


def run(opt, tmp):
    import resource

    env = route_environment(opt)
    project, game = opt.project.resolve(), opt.game.resolve()
    if opt.watch_read:
        watched = (game / opt.watch_read).resolve()
        if not watched.is_relative_to(game / "content") or not watched.is_file():
            raise ValueError("Select an existing asset inside the game")
    data = read(project / "manifest.json")
    code = project / "Codigo"
    meta = read(code / "translation.json")
    module = next(m for m in data["modules"] if m["name"].lower().endswith(".rpx"))
    name = module["name"]
    if (
        not re.fullmatch(r"[0-9A-Fa-f]{16}", data["title_id"])
        or meta["title_id"] != data["title_id"]
    ):
        raise ValueError("Unexpected title ID")
    if (
        Path(name).name != name
        or digest(game / "code" / name) != module["sha256"]
        or meta["sha256"] != module["sha256"]
    ):
        raise ValueError("Select the original game matching this translation")
    if data["port"].get("engine_release", "").startswith("0.1."):
        raise ValueError("Use the dedicated harness for this project")
    gen, src = tmp / "gen", tmp / "src"
    gen.mkdir()
    for unit, sha in meta["integrity"].items():
        if not re.fullmatch(r"[\w-]+\.[ch]", unit):
            raise ValueError("Invalid generated unit")
        shutil.copyfile(code / unit, gen / unit)
        if digest(gen / unit) != sha:
            raise ValueError("Unexpected translation digest for " + unit)
    shutil.copytree(NATIVE / "src", src)
    for unit in ("head", "headless", "null_render"):
        shutil.copyfile(NATIVE / "test" / (unit + ".cpp"), src / (unit + ".cpp"))
    host_workers(src)
    region = int(data.get("region") or "0", 16)
    (src / "bounds.cpp").write_text(
        f'extern "C" const unsigned nexo_region={region};\n'
        'extern "C" const unsigned nexo_code_end=0x04000000;\n'
        f'extern "C" const unsigned long long nexo_title_id=0x{data["title_id"]}ULL;\n'
    )
    vendor = opt.reference.resolve() / "runtime/third_party"
    cemu = vendor / "cemu"
    latte = cemu / "Cafe/HW/Latte/LatteAddrLib"
    inc = [
        gen,
        NATIVE / "include",
        src,
        src / "gx2",
        cemu,
        cemu / "Cafe",
        latte,
        vendor / "fmt/include",
        vendor / "imgui",
    ]
    common = ["-O0", "-fno-strict-aliasing", *("-I" + str(p) for p in inc)]
    cpp = [
        *(src / (s + ".cpp") for s in [*UNITS, "bounds"]),
        *(
            cemu / (s + ".cpp")
            for s in ("gx2_surface_calc", "gx2_texture_regs", "latte_support")
        ),
        latte / "LatteAddrLib.cpp",
        latte / "LatteAddrLib_Coord.cpp",
    ]

    def compile_one(item):
        i, unit = item
        obj = tmp / f"part{i}.o"
        if unit.suffix == ".c":
            cmd = ["clang-21", "-std=gnu17", "-fwrapv", "-ffp-contract=off", "-w"]
        else:
            cmd = [
                "clang++-21",
                "-std=gnu++20",
                "-g1",
                "-ffunction-sections",
                "-fdata-sections",
                "-DNEXO=1",
                "-DCOFFEE_ROUTE_TEST=1",
                "-DNEXO_GENERIC=1",
                f"-DNEXO_TEST_SWAPS={opt.swaps}",
            ]
            if unit.parent == src / "gx2" or cemu in unit.parents:
                cmd.extend(["-include", cemu / "cemu_shim.h"])
        subprocess.run([*cmd, *common, "-c", unit, "-o", obj], check=True, cwd=tmp)
        return obj

    units = [*cpp, src / "espresso_fp.c", *sorted(gen.glob("*.c"))]
    print(f"Host build: {len(units)} units", flush=True)
    with ThreadPoolExecutor(max_workers=opt.jobs) as pool:
        objects = list(pool.map(compile_one, enumerate(units)))
    binary = tmp / "host"
    subprocess.run(
        [
            "g++",
            "-no-pie",
            "-Wl,--gc-sections",
            *objects,
            "-lz",
            "-pthread",
            "-ldl",
            "-o",
            binary,
        ],
        cwd=tmp,
        check=True,
    )
    (tmp / "save").mkdir()
    (tmp / "game").symlink_to(game, target_is_directory=True)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    log = tmp / "session.log"
    with log.open("wb") as stream:
        try:
            proc = subprocess.run(
                [binary, name],
                check=False,
                cwd=tmp,
                stdout=stream,
                stderr=subprocess.STDOUT,
                timeout=opt.timeout,
                env=env,
            )
        finally:
            stream.flush()
            print(log.read_text(errors="replace")[-8192:], flush=True)
    proc.check_returncode()
    text = log.read_text(errors="replace")
    check_submissions(text, opt.swaps, opt.require_progress)
    check_route(text, opt.expect, opt.swaps, opt.after)
    if opt.watch_read:
        read_coverage(text, watched.stat().st_size)


def check_submissions(text, swaps, require_progress=False):
    """Distinguish CPU submissions from changes to the submitted workload."""
    summary = re.search(
        rf"^GX2 swaps={swaps} draws=[1-9]\d* TV=\d+ DRC=\d+ "
        r"first=(\d+) last=(\d+) changes=(\d+) longest=(\d+)$",
        text,
        re.MULTILINE,
    )
    if not summary:
        raise SystemExit("The game stopped before the requested frame count")
    if re.search(
        r"^(\[gx2\] invalid user surface|FATAL:|test-stop|\[threads\] pthread_create failed)",
        text,
        re.MULTILINE,
    ):
        raise SystemExit("A launch check failed")
    first, last, changes, longest = map(int, summary.groups())
    print(
        f"CPU submitted {swaps} swaps. Draws per frame: first={first} last={last} "
        f"changes={changes} longest unchanged run={longest}."
    )
    print("Gameplay, image, sound and physical input remain unverified.")
    # A stable menu can submit the same number of draws indefinitely.
    # Treat a dominant run as inconclusive, never as a confirmed hang.
    if 2 * longest >= swaps:
        print(
            "INDETERMINATE: the draw count stayed constant for at least half the sample."
        )
        if require_progress:
            raise SystemExit(3)
    else:
        print("Draw-count variation observed. This alone cannot confirm game progress.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("project", "game", "reference"):
        parser.add_argument(field, type=Path)
    parser.add_argument("--swaps", type=int, default=600)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--timeout", type=int, default=240)
    parser.add_argument(
        "--require-progress",
        action="store_true",
        help="Exit 3 (indeterminate) if one unchanged draw-count run covers at least half the swaps.",
    )
    parser.add_argument(
        "--buttons", help="Repeat a sequence of ABXYUDLR+-, with . for idle"
    )
    parser.add_argument("--first", type=int, default=260, help="First input frame")
    parser.add_argument(
        "--hold", type=int, default=6, help="Frames to hold each button"
    )
    parser.add_argument(
        "--step", type=int, default=52, help="Frames between button presses"
    )
    parser.add_argument("--stop", type=int, default=0, help="Stop input at this swap")
    parser.add_argument(
        "--expect",
        action="append",
        default=[],
        help="Ordered read=filename or save=filename after a successful operation",
    )
    parser.add_argument(
        "--after",
        type=int,
        default=0,
        help="Require additional swaps after the last event",
    )
    parser.add_argument(
        "--watch-read",
        help="Release controls and measure unique bytes on a content/ path",
    )
    options = parser.parse_args()
    if (
        options.swaps <= 0
        or options.swaps % 60
        or not 1 <= options.jobs <= 16
        or options.timeout <= 0
    ):
        parser.error(
            "Use a positive multiple of 60 swaps, 1–16 jobs and a positive timeout"
        )
    with tempfile.TemporaryDirectory(prefix="coffee-cpu-") as work:
        run(options, Path(work))
