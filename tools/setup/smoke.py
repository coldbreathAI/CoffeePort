"""No UI and no actual install. Exercise setup against an isolated fixture."""

import hashlib
import os
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path

from build import ASSET_FILES, ASSETS, PROJECT, TEMP, VERSION, build, inventory


def check_brand_inventory(source):
    dest = source / "_internal/coffee_assets"
    for relative in ASSET_FILES:
        target = dest / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ASSETS / relative, target)
    icon = source / "_internal/tools/coffeeport.ico"
    icon.parent.mkdir(parents=True)
    shutil.copyfile(PROJECT / "tools/coffeeport.ico", icon)
    inventory(source)
    for path in [dest / "nunito/OFL.txt", dest / "lucide/LICENSE.txt", icon]:
        data = path.read_bytes()
        path.unlink()
        confirm_rejection(source, path)
        path.write_bytes(b"edited")
        confirm_rejection(source, path)
        path.write_bytes(data)


def confirm_rejection(source, path):
    try:
        inventory(source)
    except ValueError:
        return
    raise RuntimeError(f"Distribution check accepted local file {path.name}")


def check_clean_inventory(source):
    if "CoffeePort.exe" not in inventory(source):
        raise RuntimeError("The minimal package failed its inventory check.")
    for relative in (
        "TEST.txt",
        "Nexo.exe",
        "Projects/demo.txt",
        "_internal/session.json",
        "_internal/abc.log",
        "_internal/cache/binary.dat",
        "_internal/config.ini",
        "_internal/game.a",
        "_internal/archive.wud",
        "_internal/coffee_assets/muestras/art.jpg",
        "_internal/coffee_assets/PROMPT.md",
        "_internal/coffee_assets/lucide/test.svg",
        "_internal/coffee_assets/extra.json",
    ):
        path = source / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
        confirm_rejection(source, path)
        path.unlink()
    extra = source / "Fuentes.zip"
    with zipfile.ZipFile(extra, "x") as archive:
        archive.writestr("build.py", "")
    inventory(source)
    with zipfile.ZipFile(extra, "a") as archive:
        archive.writestr("logs/run.log", "")
    confirm_rejection(source, extra)
    extra.unlink()


def check_engine_inventory(source):
    base = source / "_internal/engines"
    payload = b'{"format": 1}\n'
    fingerprint = hashlib.sha256(payload).hexdigest()
    for folder in (fingerprint.upper(), fingerprint[:-1], "0" * 64, "temporary"):
        invalid = base / folder / "runtime.json"
        invalid.parent.mkdir(parents=True)
        invalid.write_bytes(payload)
        confirm_rejection(source, invalid)
        invalid.unlink()
        invalid.parent.rmdir()
    engine = base / fingerprint
    engine.mkdir()
    metadata = engine / "runtime.json"
    for ext in (".a", ".o", ".h", ".txt"):
        (engine / ("lib" + ext)).write_bytes(b"fixture")
    confirm_rejection(source, metadata)
    metadata.write_bytes(payload + b"\n")
    confirm_rejection(source, metadata)
    metadata.write_bytes(payload)
    inventory(source)
    for name in ("config.json", "extra.dll", "nested/lib.o", "nested/runtime.json"):
        invalid = engine / name
        invalid.parent.mkdir(exist_ok=True)
        invalid.write_bytes(payload)
        confirm_rejection(source, invalid)
        invalid.unlink()
    # Additional engines may share file names but each needs its own manifest.
    second_payload = b'{"format": 1, "id": 2}\n'
    second = base / hashlib.sha256(second_payload).hexdigest()
    second.mkdir()
    (second / "lib.o").write_bytes(b"second fixture")
    second_metadata = second / "runtime.json"
    confirm_rejection(source, second_metadata)
    second_metadata.write_bytes(payload)
    confirm_rejection(source, second_metadata)
    second_metadata.write_bytes(second_payload)
    packaged = inventory(source)
    for folder in (engine, second):
        for name in ("runtime.json", "lib.o"):
            file = folder / name
            if packaged.get(file.relative_to(source).as_posix()) != file:
                raise RuntimeError("The multi-engine inventory is incomplete.")


def main():
    TEMP.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=TEMP, prefix="CoffeePort prueba ñ ") as td:
        root = Path(td)
        source = root / "CoffeePort"
        resources = source / "_internal/datos de prueba"
        resources.mkdir(parents=True)
        (source / "CoffeePort.exe").write_bytes(b"Not an executable. QA fixture only.")
        (resources / "Prueba en español.txt").write_text(
            "ÁÉÍÓÚ · CoffeePort", encoding="utf-8"
        )
        (resources / "empty.dat").touch()
        (resources / "binary.dat").write_bytes(os.urandom(2 << 20))
        check_brand_inventory(source)
        check_clean_inventory(source)
        check_engine_inventory(source)
        output = root / "Setup test.exe"
        build(source, output, smoke=True)
        if ("CoffeePort " + VERSION).encode("utf-16-le") not in output.read_bytes():
            raise RuntimeError("Unexpected product version in installer.")
        # Flip a byte inside the embedded ZIP to exercise the verification failure.
        raw = bytearray(output.read_bytes())
        pos = raw.index(b"PK\x03\x04") + 50
        raw[pos] ^= 1
        damaged = root / "Damaged.exe"
        damaged.write_bytes(raw)
        proc = subprocess.run(
            [str(damaged), "--verify"],
            env=dict(os.environ, TEMP=td, TMP=td),
            cwd=root,
            creationflags=subprocess.CREATE_NO_WINDOW,
            check=False,
        )
        if proc.returncode != 1:
            raise RuntimeError("The incorrect package did not fail as expected.")
        if {path.name for path in root.iterdir()} != {
            "CoffeePort",
            output.name,
            damaged.name,
        }:
            raise RuntimeError("The test left an unexpected temporary file.")
        print(
            "Brand, licenses, bilingual setup, clean inventory, multiple engine digests, "
            "version isolation, extraction, shortcut, verification, "
            "repair, preservation, removal and corruption checks passed."
        )


if __name__ == "__main__":
    main()
