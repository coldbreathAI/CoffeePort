"""Compile CoffeePort's generated code as a relocatable library for the libounce ABI."""

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from core import codegen


def call(args, work):
    proc = subprocess.run(
        [str(x) for x in args],
        cwd=work,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    if proc.returncode:
        raise RuntimeError(proc.stdout.decode(errors="replace")[:2000])
    return proc.stdout


def build(root, sdk):
    prefix = sdk / "devkitA64/bin/aarch64-none-elf-"
    gcc, ar, nm = (str(prefix) + x for x in ["gcc", "ar", "nm"])
    if not (sdk / "libounce/include").is_dir() or not Path(gcc).is_file():
        raise RuntimeError("Could not find devkitA64 with libounce.")
    sources = sorted(
        p.name for p in root.glob("code_*.c") if re.fullmatch(r"code_\d+\.c", p.name)
    )
    if not sources or not (root / "table.c").is_file():
        raise RuntimeError("Generated source files are missing.")
    # Intentionally omit the weak fallback stubs in imports.c. Unresolved APIs
    # should stay visible until the port supplies a real implementation.
    sources.append("table.c")
    flags = codegen.CFLAGS
    with tempfile.TemporaryDirectory(prefix="nexo-") as tmp:
        work = Path(tmp)
        codegen.prepare(work)
        for name in [
            "ppc.h",
            "guest_addr.h",
            "recomp_table.h",
            "funcs.h",
            "inline_leaves.h",
        ]:
            shutil.copyfile(root / name, work / name)

        def one(name):
            obj = name[:-2] + ".o"
            codegen.stage_unit(root / name, work / name, work)
            call([gcc, *flags, "-c", name, "-o", obj], work)
            with (work / obj).open("rb") as f:
                h = f.read(20)
            if h[:6] != b"\x7fELF\x02\x01" or h[16:20] != b"\x01\x00\xb7\x00":
                raise RuntimeError("The generated object file targets a different architecture.")
            return obj

        objs = []
        with ThreadPoolExecutor(max_workers=min(5, os.cpu_count() or 2)) as pool:
            jobs = [pool.submit(one, name) for name in sources]
            try:
                for n, job in enumerate(jobs, 1):
                    objs.append(job.result())
                    print(f"ARM64 · {n}/{len(sources)}", flush=True)
            finally:
                for job in jobs:
                    job.cancel()
        lib = "libgamecode.a"
        call([ar, "rcsD", lib, *objs], work)
        if call([ar, "t", lib], work).decode().splitlines() != objs:
            raise RuntimeError("The generated library is incomplete.")
        symbols = call([nm, "-g", lib], work).decode(errors="replace")
        defined = set(
            re.findall(r"^[\da-fA-F]+\s+[A-Za-z]\s+(\S+)$", symbols, re.MULTILINE)
        )
        pending = sorted(
            set(re.findall(r"^\s*U\s+(\S+)$", symbols, re.MULTILINE)) - defined
        )
        if (
            any(s.startswith("f_") for s in pending)
            or "g_recomp_entry_point" not in defined
        ):
            raise RuntimeError("Some internal references remain unresolved.")
        info = json.loads((root / "translation.json").read_text(encoding="utf-8"))
        count = sum(bool(re.fullmatch(r"f_[0-9A-F]{8}", s)) for s in defined)
        if count != info["functions"] or f"f_{info['entry']:08X}" not in defined:
            raise RuntimeError("The library is missing functions.")
        summary = {
            "objects": len(objs),
            "functions": count,
            "architecture": "AArch64",
            "codegen": codegen.STAMP,
            "pending": pending,
            "compiler": call([gcc, "--version"], work).decode().splitlines()[0],
            "sha256": hashlib.sha256((work / lib).read_bytes()).hexdigest(),
        }
        shutil.copyfile(work / lib, root / (lib + ".partial"))
        (root / (lib + ".partial")).replace(root / lib)
        (root / "arm64.json").write_text(
            json.dumps(summary, indent=2), encoding="utf-8"
        )
        print(
            f"Verified {count} ARM64 functions in {len(objs)} object files.", flush=True
        )


if __name__ == "__main__":
    sdk = Path(sys.argv[2])
    if str(sdk) == "auto":
        sdk = next(
            (
                x
                for x in [Path.home() / ".local/share/nexo/sdk", Path("/opt/devkitpro")]
                if (x / "libounce/include").is_dir()
                and (x / "devkitA64/bin/aarch64-none-elf-gcc").is_file()
            ),
            Path("/opt/devkitpro"),
        )
    build(Path(sys.argv[1]).resolve(), sdk)
