"""Compile eligible shader sources for T239 on the PC and keep WGS1 as fallback."""

import hashlib
import os
import struct
import subprocess
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

from .build import CREATE, ROOT
from .catalog import linked
from .shader_prep import MAX_DATA, MAX_GLSL, MAX_RECORDS

HOST = ROOT / "tools/shaders/coffee-dksh.exe"
HOST_SHA = "c4d7a730143c341cafb97fe35fed01234017ec3bb98053a0fd345fb8514abad6"
HEADER = struct.pack("<4sIQ", b"WDK1", 1, 0x268D226D376FEF61)
MAX_CACHE = 24 << 20
BATCH_OUT = 8 << 20
TIMEOUT = 90


def batches(seed, *, batch_size=128):
    if not seed.startswith(b"WGS1") or len(seed) > MAX_DATA:
        raise ValueError("Invalid source list")
    start = pos = 4
    raw = 0
    seen = set()
    jobs = {}
    while pos < len(seed):
        if len(seed) - pos < 18:
            raise ValueError("Incomplete source")
        tag, vs, key, packed, size = struct.unpack_from("<BBQII", seed, pos)
        end = pos + 18 + packed
        if (
            tag != 1
            or vs > 1
            or not 0 < size <= MAX_GLSL
            or not packed
            or end > len(seed)
            or key in seen
            or len(seen) >= MAX_RECORDS
        ):
            raise ValueError("Invalid source")
        if len(jobs) == batch_size or raw + size > 16 << 20:
            yield b"WGS1" + seed[start:pos], jobs
            start, raw, jobs = pos, 0, {}
        seen.add(key)
        jobs[key] = 0 if vs else 4
        raw += size
        pos = end
    if jobs:
        yield b"WGS1" + seed[start:], jobs


def checked(blob, requested, *, limit=BATCH_OUT):
    """Match complete records to this batch, including stage, bindings and SPHv4."""
    if len(blob) > limit or not blob.startswith(HEADER):
        raise ValueError("Different compiler or invalid header")
    seen = set()
    offset = len(HEADER)
    while offset < len(blob):
        if len(blob) - offset < 145:
            raise ValueError("Incomplete record")
        stage, key = struct.unpack_from("<BQ", blob, offset)
        ubos, textures, slot, vk, n = struct.unpack_from("<BBbbI", blob, offset + 137)
        start = offset + 145
        end = start + n
        if (
            requested.get(key) != stage
            or key in seen
            or end > len(blob)
            or n < 512
            or n % 256
            or ubos > 16
            or textures > 32
            or not -1 <= slot < 16
            or not -1 <= vk < 64
            or any(16 <= b < 255 for b in blob[offset + 9 : offset + 73])
            or any(32 <= b < 255 for b in blob[offset + 73 : offset + 137])
        ):
            raise ValueError("Mismatched shader or bindings")
        header = struct.unpack_from("<7I", blob, start)
        sph = struct.unpack_from("<I", blob, start + 256)[0] & 0x3FFF
        if header != (0x48534B44, 24, 256, n - 256, 24, 1, int(stage == 4)) or sph != (
            0x1482 if stage else 0x0481
        ):
            raise ValueError("Mismatched GPU program")
        seen.add(key)
        yield blob[offset:end]
        offset = end


def compile_seed(seed, work, checkpoint, log, *, stats=None):
    tasks = list(batches(seed))
    total = sum(len(t[1]) for t in tasks)
    if not total:
        return b"", 0
    if linked(HOST) or hashlib.sha256(HOST.read_bytes()).hexdigest() != HOST_SHA:
        raise ValueError("Invalid T239 tool")
    cache = bytearray(HEADER)
    done = compiled = errors = 0
    workers = min(4, max(1, (os.cpu_count() or 2) // 2))
    log(f"Shaders · PC 0/{total} · DKSH 0")
    # Keep successful batches even when a sibling exits or times out. A
    # failed worker can cost 128 otherwise usable programs. Split its input
    # once, at most three times per build, after normal work has priority.
    primary = len(tasks)
    retries = []
    first = recovered = 0
    while first < len(tasks) or retries:
        if first == len(tasks):
            tasks.extend(retries)
            retries.clear()
        group = tasks[first : first + workers]
        retrying = first >= primary
        first += len(group)
        checkpoint()
        with ExitStack() as stack:
            running = []
            for source, keys in group:
                folder = Path(
                    stack.enter_context(
                        tempfile.TemporaryDirectory(dir=work, prefix="dk-")
                    )
                )
                (folder / "input.wgs").write_bytes(source)
                proc = stack.enter_context(
                    subprocess.Popen(
                        [str(HOST)],
                        cwd=folder,
                        creationflags=CREATE,
                        stdin=subprocess.DEVNULL,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                        env=dict(os.environ, WWHD_DK_DUAL_ISSUE="0"),
                    )
                )
                stack.callback(stop, proc)
                running.append((proc, folder / "output.wdk", source, keys))
            deadline = time.monotonic() + TIMEOUT
            timed_out = set()
            while any(p.poll() is None for p, _, _, _ in running):
                checkpoint()
                if time.monotonic() >= deadline:
                    for proc, _, _, _ in running:
                        if proc.poll() is None:
                            timed_out.add(proc)
                            stop(proc)
                    break
                time.sleep(0.03)
            # Output order is independent of CPU scheduling. Reject partial batches.
            for proc, path, source, keys in running:
                if not retrying:
                    done += len(keys)
                try:
                    if (
                        proc in timed_out
                        or proc.returncode
                        or not path.is_file()
                        or path.stat().st_size > BATCH_OUT
                    ):
                        raise ValueError("No complete output")
                    records = list(checked(path.read_bytes(), keys))
                except (ValueError, OSError):
                    errors += 1
                    if (
                        not retrying
                        and proc not in timed_out
                        and len(keys) > 1
                        and len(retries) < 6
                    ):
                        retries.extend(batches(source, batch_size=(len(keys) + 1) // 2))
                    continue
                for r in records:
                    if len(cache) + len(r) <= MAX_CACHE:
                        cache.extend(r)
                        compiled += 1
                        if retrying:
                            recovered += 1
            log(f"Shaders · PC {done}/{total} · DKSH {compiled}")
            if len(cache) + 657 > MAX_CACHE or timed_out:
                break
            if not retrying and errors >= 3 and not compiled:
                # Do not let a run of oversized batches suppress their own
                # split retries. Skip the remaining primary inputs instead.
                first = primary
    if stats is not None and recovered:
        stats["recovered"] = recovered
    if errors:
        log(f"Shaders · GPU runtime ({errors} DKSH)")
    return (bytes(cache) if compiled else b""), compiled


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
        proc.wait()


def embed(work, info, log, checkpoint):
    cache = b""
    count = 0
    try:
        seed = (work / "coffee.wgs").read_bytes()
        cache, count = compile_seed(seed, work, checkpoint, log, stats=info)
    except InterruptedError:
        raise
    except (OSError, ValueError) as exc:
        log(f"Shaders · DKSH · GPU runtime ({type(exc).__name__})")
    checkpoint()
    (work / "coffee.wdk").write_bytes(cache)
    with (work / "coffee.s").open("a", encoding="ascii") as asm:
        asm.write(
            '.section .rodata.coffee,"a",%progbits\n.balign 8\n'
            ".global coffee_native_start, coffee_native_end\n.hidden coffee_native_start, coffee_native_end\n"
            'coffee_native_start:\n.incbin "coffee.wdk"\ncoffee_native_end:\n'
            '.section .note.GNU-stack,"",%progbits\n'
        )
    info.update(native=count, native_bytes=len(cache))
