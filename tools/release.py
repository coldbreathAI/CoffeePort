"""Audit CoffeePort for Windows or export a clean, self-contained portable ZIP."""

import argparse
import json
import sys
import tempfile
import zipfile
from pathlib import Path

from PyInstaller.archive.readers import CArchiveReader

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from core.edition import VERSION as APP_VERSION
from tools.setup.build import VERSION, inventory, sha


def audit(root, extra):
    if VERSION != APP_VERSION:
        raise ValueError("Setup and application versions differ")
    from core import ports, shader_prep

    files = inventory(root)
    catalog = files.get("_internal/core/knowledge_catalog.json")
    if catalog is None or sha(catalog) != sha(ROOT / "core/knowledge_catalog.json"):
        raise ValueError("Missing or changed compatibility catalog.")
    for group in ("catalog", "desktop", "diagnostics", "reports"):
        resource = f"resources/es/{group}.json"
        bundled = files.get(f"_internal/{resource}")
        if bundled is None or sha(bundled) != sha(ROOT / resource):
            raise ValueError(f"Missing or changed language resource: {resource}")
    if sha(files["_internal/tools/shaders/coffee-shaders.exe"]) != shader_prep.HOST_SHA:
        raise ValueError("Unexpected shader translator")
    engines = root / "_internal/engines"
    if not ports.ALLOWED or {p.name for p in engines.iterdir()} != ports.ALLOWED:
        raise ValueError("Unexpected engine inventory")
    for folder, spec in ports.engines(engines):
        ports.verify_kit(folder, spec)
    sdk = root / "_internal/portable"
    index = json.loads((sdk / "manifest.json").read_bytes())
    for name, digest in index["files"].items():
        file = files.get("_internal/portable/" + name)
        if not file or sha(file) != digest:
            raise ValueError(f"Bundled build tool changed: {name}")
    if {k for k in files if "/" not in k} != {
        "CoffeePort.exe",
        "README.txt",
        "LEEME.txt",
        "TERCEROS.txt",
        "FORMATOS.txt",
    }:
        raise ValueError("Unexpected root contents")
    executable = files["CoffeePort.exe"].read_bytes()
    if any(s.encode("utf-16-le") not in executable for s in ("CoffeePort", "CoffeePort.exe", VERSION)):
        raise ValueError("The frozen app is missing the CoffeePort version resource.")
    for guide in ["README.txt", "LEEME.txt", "FORMATOS.txt"]:
        heading = files[guide].read_text("utf-8").splitlines()[0]
        if "CoffeePort" not in heading or VERSION not in heading:
            raise ValueError(f"Guide title or version is stale: {guide}")
    checks = [
        str(Path.home()),
        Path.home().as_posix(),
        str(ROOT),
        ROOT.as_posix(),
        *extra,
    ]
    markers = [
        (s, s.lower().encode(enc)) for s in checks if s for enc in ("utf-8", "utf-16le")
    ]

    def check(name, data):
        lowered = name.lower().encode("utf-8") + b"\0" + data.lower()
        for text, token in markers:
            if token in lowered:
                raise ValueError("Review private marker " + repr(text) + " in " + name)

    for name, file in files.items():
        if name.lower().endswith(
            (
                ".nxprofile",
                ".wuhb",
                ".nro",
                ".rpx",
                ".rpl",
                ".map",
                ".log",
                "studio.json",
                "settings.json",
            )
        ) or name.startswith("_internal/kit/"):
            raise ValueError("Unexpected application data " + name)
        check(name, file.read_bytes())
        if file.suffix.lower() == ".zip":
            with zipfile.ZipFile(file) as inner:
                for n in inner.namelist():
                    check(n, inner.read(n))
    exe = CArchiveReader(str(files["CoffeePort.exe"]))
    if "CoffeePort" not in exe.toc:
        raise ValueError("Unexpected frozen entry point")
    for name in exe.toc:
        if name != "PYZ.pyz":
            check(name, exe.extract(name))
    library = exe.open_embedded_archive("PYZ.pyz")
    for name in library.toc:
        check(name, library.extract(name, raw=True) or b"")
    print(
        f"Verified {len(files)} files and {len(library.toc)} frozen modules", flush=True
    )
    return files


def portable(root, destination, extra):
    files = audit(root, extra)
    destination = destination.resolve()
    if destination.exists() or destination.is_relative_to(root.resolve()):
        raise FileExistsError(destination)
    destination.parent.mkdir(exist_ok=True, parents=True)
    expected = {f"CoffeePort-{VERSION}/{n}": p for n, p in files.items()}
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        stage = Path(tmp) / "portable.zip"
        with zipfile.ZipFile(stage, "x", zipfile.ZIP_DEFLATED, compresslevel=5) as z:
            for n, p in expected.items():
                entry = zipfile.ZipInfo(n)
                entry.create_system = 0
                entry.external_attr = 0x20
                z.writestr(
                    entry,
                    p.read_bytes(),
                    compress_type=zipfile.ZIP_DEFLATED,
                    compresslevel=5,
                )
        with zipfile.ZipFile(stage) as z:
            if z.namelist() != list(expected):
                raise ValueError("Inventory mismatch")
            for n, p in expected.items():
                if z.read(n) != p.read_bytes():
                    raise ValueError("Archive content changed: " + n)
        stage.rename(destination)
    print(destination, destination.stat().st_size, sha(destination))


if __name__ == "__main__":
    arg = argparse.ArgumentParser()
    arg.add_argument("source", type=Path)
    arg.add_argument("destination", type=Path)
    arg.add_argument("--exclude-text", action="append", default=[])
    args = arg.parse_args()
    portable(args.source, args.destination, args.exclude_text)
