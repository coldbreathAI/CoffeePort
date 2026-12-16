"""Synthetic RPX startup cases. The program and its resources stay outside the tests."""

import io
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]


def check_host():
    compiler = shutil.which("clang++-21") or shutil.which("clang++")
    if not compiler:
        raise RuntimeError("The host RPX regression requires Clang")
    with tempfile.TemporaryDirectory() as work:
        exe = Path(work) / "preinit"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O1",
                "-DNEXO_GENERIC=1",
                "-pthread",
                "-ffunction-sections",
                "-fdata-sections",
                "-Wl,--gc-sections",
                "-Inative/include",
                "-Inative/src",
                "native/test/preinit.cpp",
                "native/src/core.cpp",
                "-lz",
                "-o",
                exe,
            ],
            cwd=ROOT,
            check=True,
            timeout=100,
        )
        subprocess.run([exe], cwd=work, check=True, timeout=15)


class Preinit(unittest.TestCase):
    def test_compressed_startup_once_on_real_loader(self):
        if sys.platform == "linux":
            check_host()
        elif sys.platform == "win32" and shutil.which("wsl.exe"):
            subprocess.run(
                [
                    "wsl.exe",
                    "--exec",
                    "python3",
                    "-B",
                    "tests/test_preinit.py",
                    "--host",
                ],
                cwd=ROOT,
                check=True,
                timeout=140,
            )
        else:
            self.skipTest("Linux or WSL needed for the loader regression")

    def test_unreferenced_export_and_legacy_cache(self):
        from core import rpx, translate

        fn, entry = 0x02001000, 0x02002000
        blob = struct.pack(">IIII", 1, 0, fn, 16) + b"__preinit_user\0"
        packed = struct.pack(">I", len(blob)) + zlib.compress(blob)
        section = SimpleNamespace(
            type=0x80000001,
            kind=0x80000001,
            flags=0x08000006,
            data=blob,
            offset=0,
            size=len(packed),
        )
        self.assertEqual(rpx._preinit(io.BytesIO(packed), [section], entry), fn)
        program = SimpleNamespace(
            rpx=SimpleNamespace(sections=[section]),
            entry=entry,
            code_refs={},
            in_text=lambda value: value == fn,
        )
        self.assertEqual(translate.seed_startup(program), fn)
        self.assertIn(fn, program.code_refs)
        program.code_refs[fn].append((0, ".text", 1))
        translate.seed_startup(program)
        self.assertEqual(len(program.code_refs[fn]), 1)
        with tempfile.TemporaryDirectory() as tmp:
            code = Path(tmp)
            self.assertTrue(rpx.translated_startup(code, 0))
            self.assertFalse(rpx.translated_startup(code, fn))
            table = code / "table.c"
            table.write_bytes(b"    {0x02001000u, f_02001004},\n")
            self.assertFalse(rpx.translated_startup(code, fn))
            table.write_bytes(b"    {0x02001000u, f_02001000},\n")
            self.assertTrue(rpx.translated_startup(code, fn))
        self.assertEqual(rpx.preinit_symbol(blob[:-1] + b"2\0", entry), 0)
        section.flags = 2
        self.assertEqual(translate.seed_startup(program), 0)
        section.flags = 6
        with self.assertRaises(ValueError):
            translate.seed_startup(
                SimpleNamespace(**{**vars(program), "in_text": lambda _: False})
            )
        for invalid in (
            blob[:5],
            struct.pack(">I", 0xFFFFFFFF) + blob[4:],
            blob[:12] + bytes(4) + blob[16:],
        ):
            with self.assertRaises(rpx.RPXError):
                rpx.preinit_symbol(invalid, entry)
        with self.assertRaises(rpx.RPXError):
            rpx.preinit_symbol(blob, fn)

    def test_repair_requires_matching_build_and_abort(self):
        from core import review

        profile = "Wii U 0005000011111111 v0"
        rule = {
            "id": "preinit_completion",
            "branch": "00000088",
            "lr": "0200010C",
            "rpx_sha256": "b" * 64,
            "fixed": "0.4.15",
            "affected": ["0.4.14"],
            "require_guest_abort": True,
        }
        spec = {
            "type": "automatic",
            "log_profile": profile,
            "sha256": "b" * 64,
            "repairs": [rule],
            "release": "0.4.15",
        }
        trace = {
            "profile": profile,
            "nexo_version": "0.4.14",
            "status": "branch",
            "crash_frame": 101,
            "branch": {"target": "00000088", "ctr": "00000088", "lr": "0200010C"},
            "branch_abort": {"frame": 101, "guest_lr_matches": True},
        }
        match = review.inspect_sessions([trace], spec)
        self.assertEqual(match["fixes"], ["preinit_completion"])
        self.assertEqual(match["other"], 0)
        for key, value in (
            ("branch", dict(trace["branch"], lr="02000110")),
            ("branch", dict(trace["branch"], ctr="00000080")),
            ("branch", dict(trace["branch"], target="00000080")),
            ("crash_frame", 0),
            ("branch_abort", {}),
            ("nexo_version", "0.4.13"),
            ("gpu", {"driver_abort": True}),
            ("game_data_issue", True),
        ):
            state = review.inspect_sessions([{**trace, key: value}], spec)
            self.assertNotIn("preinit_completion", state["fixes"])
        self.assertFalse(
            review.inspect_sessions([trace], dict(spec, sha256="a" * 64))["fixes"]
        )
        updated = review.inspect_sessions([dict(trace, nexo_version="0.4.15")], spec)
        self.assertEqual(updated["repeated"], ["preinit_completion"])
        self.assertFalse(updated["fixes"])


if __name__ == "__main__":
    if sys.argv[1:] == ["--host"] and sys.platform == "linux":
        check_host()
    else:
        unittest.main()
