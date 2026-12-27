"""Drive the shipping Switch scanner with a temporary microSD layout."""

import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.spanish import ES
from tests.test_community_services import ROOT, WW

PROBE = r"""
#include "library.h"
#include <iostream>
int main(int argc, char **argv){
    if(argc!=2) return 1;
    coffee_library::Status s;
    auto games=coffee_library::library(s,argv[1]);
    std::cout << games.size() << "\n";
    for(auto &g:games){
        g.thumbnail();
        std::cout<<g.title<<"|"<<g.engine<<"|"<<g.level<<"|"
                 <<g.file.substr(g.folder.size())<<"|"<<g.icon.size();
#ifdef CHECK_REASONS
        std::cout<<"|"<<(g.ready()?"play":g.legacy?"update":"folder")<<"|"<<g.expected;
#endif
        std::cout<<"\n";
    }
#ifdef CHECK_REASONS
    std::cout<<s.incomplete<<" "<<s.unsupported<<" "<<s.archives<<" "<<s.loose<<" "<<s.raw<<" "<<s.nested<<"\n";
#endif
}
"""


def compile_probe(target, reasons=True):
    host = next(
        (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
    )
    compiler = host or shutil.which("clang++") or shutil.which("g++")
    source = target.with_suffix(".cpp")
    source.write_text(PROBE, encoding="utf-8")
    flags = ["-DCHECK_REASONS"] if reasons else []
    subprocess.run(
        [
            compiler,
            "-std=c++20",
            "-static",
            *flags,
            "-I",
            ROOT / "native/launcher",
            "-I",
            WW / "runtime/third_party/stb",
            source,
            "-o",
            target,
        ],
        check=True,
        timeout=90,
    )


def fixture(folder, title, *, old=False, name=None, version="0.4.22", bound=None):
    (folder / "game/code").mkdir(parents=True, exist_ok=True)
    (folder / "game/content").mkdir(exist_ok=True)
    (folder / "game/code/play.RPX").write_bytes(b"fixture")
    prefix = "sdmc:/switch/" + ("" if old else "CoffeePort/games/")
    version_tag = ", " + ("Nexo" if old else "CoffeePort") + f" {version}, build %s %s"
    # Ensure a split literal is discovered across two read blocks.
    ro = (
        b"\0" * (256 * 1024 - 9)
        + (prefix + (bound or folder.name) + "\0" + version_tag + "\0").encode()
    )
    header = bytearray(128)
    header[16:20] = b"NRO0"
    struct.pack_into("<II", header, 40, 128, len(ro))
    struct.pack_into("<I", header, 24, 128 + len(ro))
    meta = title.encode().ljust(0x4000, b"\0")
    assets = struct.pack("<4sIQQQQ", b"ASET", 0, 0, 0, 40, len(meta))
    path = folder / (name or folder.name + ".nro")
    path.write_bytes(header + ro + assets + meta)
    return path


class Library(unittest.TestCase):
    def test_release_guides(self):
        from core import ports

        releases = set()
        for folder, spec in ports.engines():
            releases.add(spec["release"])
            for name in ("ACTUALIZAR.txt", "LEEME.txt"):
                doc = (folder / name).read_text("utf-8")
                self.assertIn("CoffeePort Launcher 1.4.2", doc)
                self.assertIn("Max preload", doc)
                self.assertIn(ES["maximum_preload"], doc)
                if spec.get("shared_engine"):
                    self.assertIn("COFFEEPORT " + spec["release"], doc)
                self.assertIn("Cisco OpenH264", doc)
        self.assertEqual(len(releases), 1)

    def test_startup_support(self):
        with tempfile.TemporaryDirectory() as work:
            base = Path(work)
            probe = base / "probe.exe"
            compile_probe(probe)
            root = base / "games"
            versions = {"0.1.9": 0, "0.1.10": 3, "0.4.22": 2, "0.4.23": 3}
            for version in versions:
                fixture(root / version, version, version=version)
            result = subprocess.check_output(
                [probe, root.as_posix()], text=True, timeout=12
            ).splitlines()
            self.assertEqual(len(result), 6)
            for line in result[1:-1]:
                name, engine, level, *_ = line.split("|")
                self.assertEqual(engine, name)
                self.assertEqual(int(level), versions[engine])

    def test_detection(self):
        with tempfile.TemporaryDirectory() as work:
            base = Path(work)
            probe = base / "probe.exe"
            compile_probe(probe)
            root = base / "switch/CoffeePort/games"
            root.parent.parent.mkdir(parents=True)

            def scan():
                return subprocess.check_output(
                    [probe, root.as_posix()], text=True, timeout=12
                ).splitlines()

            self.assertEqual(scan(), ["0", "0 0 0 0 0 0"])
            old = root / "Nexo-00050000DEADBEEF"
            fixture(old, "Old", old=True, version="0.4.2")
            fixture(root / "Nexo-Mario", "Dedicated", old=True, version="0.1.2")
            fixture(root / "Renamed", "Other", bound="Original")
            current = root / "One + Two"
            fixture(current, "Current", name="custom.NRO")
            fixture(current, "Spare", old=True, bound=old.name, name="backup.nro")
            (current / "save").mkdir()
            (current / "save/slot").write_bytes(b"keep")
            fixture(root / "Bad", "Invalid", bound="../elsewhere")
            fixture(root / "Empty", "Incomplete").unlink()
            (root / "Empty/game/code/play.RPX").unlink()
            fixture(base / "switch/Outside", "Outside")
            (root / "pack.zip").touch()
            (root / "loose.nro").touch()
            (root / "Unconverted/code").mkdir(parents=True)
            (root / "Unconverted/content").mkdir()
            (root / "Extra/switch/CoffeePort/games").mkdir(parents=True)
            self.assertEqual(
                scan(),
                [
                    "4",
                    "Current|0.4.22|2|custom.NRO|0|play|One + Two",
                    "Dedicated|0.1.2|0|Nexo-Mario.nro|0|update|",
                    "Old|0.4.2|0|Nexo-00050000DEADBEEF.nro|0|update|",
                    "Other|0.4.22|2|Renamed.nro|0|folder|Original",
                    "1 1 1 1 1 1",
                ],
            )
            fixture(current, "Conflict", name="second.nro")
            self.assertFalse(any("Current|" in line for line in scan()))
            fixture(current, "Chosen")
            self.assertIn("Chosen|0.4.22|2|One + Two.nro|0|play|One + Two", scan())
            self.assertEqual((current / "save/slot").read_bytes(), b"keep")
