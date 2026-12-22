"""Build the exact-match hook module for one shared CoffeePort runtime.

Run dedicated_engine.py SHARED_ID after auto_engine.py. Only metadata and
the checked scan header are reused from the last standalone profile.
"""

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import port
from package_guides import runtime_guide

ROOT = port.ROOT.parent
ENGINES = ROOT / "local/engines"
BASE_ID = "62ee4e18c0539c66475c167369d42e23085a430c8741a6962a318f2cbaa2f8da"
BASE = ENGINES / BASE_ID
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


def compile_profile(folder, spec):
    target = folder / "nexo_profile.o"
    flags = port.params() + ["-DNEXO_GENERIC=1"]
    for path in (port.HOME, port.WW, port.ROOT, port.DK):
        for variant in sorted({str(path), path.as_posix()}):
            flags.append("-ffile-prefix-map=" + variant + "=.")
    source = port.SRC / "nexo_profile.cpp"
    subprocess.run(flags + ["-c", source, "-o", target], check=True, cwd=folder)
    subprocess.run([port.PFX + "strip.exe", "-g", target], check=True)
    names = subprocess.check_output(
        [port.PFX + "nm.exe", "-g", "--defined-only", target], text=True
    )
    hooks = re.findall(r" [tT] f_([0-9A-F]{8})$", names, re.MULTILINE)
    if sorted(hooks) != sorted(spec["hooks"]) or re.search(
        r" f_[0-9A-F]{8}_orig\b| g_recomp_funcs\b| imp_\w+", names
    ):
        raise ValueError("Unexpected hooks, services or guest code in the profile")
    if b"c:/users/" in target.read_bytes().lower().replace(b"\\", b"/"):
        raise ValueError("Local path embedded in profile")


def rebuild(shared_id):
    from core.engine_verify import validate

    if not re.fullmatch("[a-f0-9]{64}", shared_id):
        raise ValueError("Expected a shared runtime manifest digest")
    shared = ENGINES / shared_id
    common = validate(shared, {shared_id})
    if common.get("type") != "automatic" or common["hooks"]:
        raise ValueError("Expected a title-independent runtime")
    for name, sha in common["files"].items():
        if digest(shared / name) != sha:
            raise ValueError(f"Changed shared component: {name}")
    spec = verify(BASE, BASE_ID)
    spec["release"] = common["release"]
    spec["shared_engine"] = shared_id
    spec["name"] = "Mario + Luigi U · Europe v0"
    spec["link"] = ["@KIT@/nexo_profile.o"]
    with tempfile.TemporaryDirectory(dir=ENGINES.parent) as tmp:
        kit = Path(tmp) / "kit"
        kit.mkdir()
        compile_profile(kit, spec)
        shutil.copyfile(BASE / "nexo_csv.h", kit / "nexo_csv.h")
        if digest(kit / "nexo_csv.h") != spec["files"]["nexo_csv.h"]:
            raise ValueError("The scan header changed")
        license_text = (shared / "OpenH264-LICENSE.txt").read_bytes()
        for name in DOCS:
            guide = runtime_guide("dedicated", name)
            expected = ("COFFEEPORT " + spec["release"] + " ").encode()
            if not guide.startswith(expected):
                raise ValueError("Profile guide is out of date")
            (kit / name).write_bytes(guide + b"\n\nCisco OpenH264\n" + license_text)
        spec["files"] = {p.name: digest(p) for p in sorted(kit.iterdir())}
        manifest = kit / "runtime.json"
        manifest.write_text(
            json.dumps(spec, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
            newline="\n",
        )
        key = digest(manifest)
        staged = kit.rename(Path(tmp) / key)
        verify(staged, key)
        target = ENGINES / key
        if not target.exists():
            staged.rename(target)
        verify(target, key)
        return key


if __name__ == "__main__":
    sys.path.insert(0, str(ROOT))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shared_id", help="Digest printed by auto_engine.py")
    print(rebuild(parser.parse_args().shared_id))
