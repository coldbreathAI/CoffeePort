"""Independently verify Mario's final profile, ELF, NRO and upgrade compatibility."""

import argparse
import hashlib
import re
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from core import ports, sd_layout
from core.build import digest, read


def contents(z, prefix=None):
    return {
        f.filename.partition("/game/")[2]: (f.file_size, f.CRC)
        for f in z.infolist()
        if f.filename.startswith((prefix or "switch/")) and "/game/" in f.filename
    }


def check(project, previous):
    data = read(project / "manifest.json")
    module = next(m for m in data["modules"] if m["name"] == "red-pro2.rpx")
    kit, spec = ports.find_profile(data, module)
    ports.verify_kit(kit, spec)
    root = project / "Switch2"
    receipt = ports.previous_build(root)
    signature = {
        "sd_prefix": sd_layout.prefix(spec),
        "kit": digest(kit / "runtime.json"),
        "files": digest(project / "Archivos.sha256"),
        "library": digest(project / "Codigo/libgamecode.a"),
    }
    port = data["port"]
    if "identity" in receipt["signature"]:
        signature["identity"] = {"author": port["author"], "version": port["version"]}
        spec = dict(spec, author=port["author"], port_version=port["version"])
    assert receipt["signature"] == signature
    assert port.get("engine_release", port["version"]) == spec["release"] == receipt["release"]
    sdk, _ = ports.tools()
    nm = sdk / "devkitA64/bin/aarch64-none-elf-nm.exe"
    names = subprocess.check_output(
        [nm, root / "Simbolos/CoffeePort.elf"], text=True, errors="replace"
    )
    symbols = set(re.findall(r" [tT] (\w+)$", names, re.MULTILINE))
    table = (project / "Codigo/table.c").read_text(encoding="utf-8")
    guest = set(re.findall(r"\bf_[0-9A-F]{8}\b", table))
    imports = set(re.findall(r"\bimp_\w+", table))
    assert len(guest) == 86431 and len(imports) == 456
    assert (guest | imports) <= symbols
    assert "f_02836384" not in symbols and "f_028362A8" in symbols
    assert all(f"f_{s}_orig" in symbols for s in spec["hooks"] if s != "029EB5C8")
    assert not re.search(
        r" [wW] imp_| U | hook_[0-9A-F]{8}| ppc_unimplemented|_ZN12debug_switch|_ZN6interp",
        names,
    )
    print("ELF", len(guest), "functions", len(imports), "imports, dispatch OK")
    path = sd_layout.prefix(spec) + sd_layout.game_name(spec) + ".nro"
    assert receipt["update_sha256"] == digest(root / receipt["update"])
    with zipfile.ZipFile(root / receipt["update"]) as z:
        assert sorted(z.namelist()) == ["LEEME.txt", path]
        assert z.testzip() is None
        raw = z.read(path)
        assert (
            hashlib.sha256(raw).hexdigest()
            == receipt["nro_sha256"]
            == data["port"]["nro_sha256"]
        )
    with tempfile.TemporaryDirectory() as work:
        nro = Path(work) / Path(path).name
        nro.write_bytes(raw)
        offset = struct.unpack_from("<I", raw, 0x18)[0]
        icon, nacp = Path(work) / "icon.jpg", Path(work) / "meta.nacp"
        for pos, resource in [(8, icon), (24, nacp)]:
            start, n = struct.unpack_from("<QQ", raw, offset + pos)
            resource.write_bytes(raw[offset + start : offset + start + n])
        ports.validate_nro(nro, nacp, icon, spec)
        print(
            "NRO",
            len(raw),
            "bytes",
            spec["author"],
            port["version"],
            receipt["nro_sha256"],
        )
    with zipfile.ZipFile(root / receipt["full"]) as z:
        assert raw == z.read(path)
        current = contents(z, sd_layout.prefix(spec) + "game/")
        assert len(current) == data["files"] == len(z.infolist()) - 2
        for archive in previous:
            with zipfile.ZipFile(archive) as base:
                assert current == contents(base)
            print(
                "Matched",
                len(current),
                "game files by path, size and CRC against",
                archive.name,
            )
    print("Verified", receipt["full"], receipt["update"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("project", type=Path)
    parser.add_argument("previous", type=Path, nargs="*")
    ns = parser.parse_args()
    check(ns.project, ns.previous)
