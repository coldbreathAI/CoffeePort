"""Offline toolchain tests, including a complete private homebrew build with no game."""

import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import build, portable, ports


class OfflineCompiler(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="Nexo session Zoë Ω ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.sdk = self.root / "test environment"

    def fake_sdk(self):
        files = {}
        for name in portable._REQUIRED:
            path = self.sdk / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"fixture")
            files[name] = build.digest(path)
        build.store(
            self.sdk / "manifest.json",
            {
                "format": 1,
                "platform": "windows-x64",
                "target": "aarch64-none-elf",
                "files": files,
            },
        )

    def test_hash_and_missing(self):
        with patch.object(portable, "SDK", self.sdk):
            with self.assertRaises(RuntimeError):
                portable.verify()
            self.fake_sdk()
            self.assertTrue(portable.verify())
            path = self.sdk / "libounce/switch.ld"
            path.write_bytes(b"changed")
            with self.assertRaises(RuntimeError):
                portable.verify()
            path.unlink()
            with self.assertRaises(RuntimeError):
                portable.verify()

    def test_reject_foreign_inventory(self):
        self.fake_sdk()
        path = self.sdk / "manifest.json"
        data = build.read(path)
        data["files"]["../not-in-kit.txt"] = "abcd"
        build.store(path, data)
        with patch.object(portable, "SDK", self.sdk), self.assertRaises(RuntimeError):
            portable.verify()

    def test_hermetic_env(self):
        with patch.dict(
            os.environ,
            {
                "CPATH": "external",
                "GCC_EXEC_PREFIX": "external",
                "DEVKITPRO": "external",
                "PATH": "external",
            },
        ):
            env = portable.environment(self.sdk)
        self.assertNotIn("CPATH", env)
        self.assertNotIn("GCC_EXEC_PREFIX", env)
        self.assertEqual(env["DEVKITPRO"], self.sdk.as_posix())
        self.assertEqual(
            env["PATH"].split(os.pathsep),
            [str(self.sdk / "devkitA64/bin"), str(self.sdk / "tools/bin")],
        )

    def test_cancel_before_compile(self):
        code = self.root / "Codigo"
        code.mkdir()
        with (
            patch.object(portable, "_commands") as make,
            self.assertRaises(InterruptedError),
        ):
            portable.build(code, self.root / "log.txt", lambda line: None, lambda: True)
        make.assert_not_called()
        self.assertFalse(any(self.root.glob(".arm64-*")))
        self.assertFalse(any(code.iterdir()))

    def test_failure_does_not_replace_archive(self):
        code = self.root / "Codigo"
        code.mkdir()
        previous = code / "libgamecode.a"
        previous.write_bytes(b"untouched")
        with patch.object(portable, "SDK", self.sdk), self.assertRaises(RuntimeError):
            portable.build(
                code, self.root / "log.txt", lambda line: None, lambda: False
            )
        self.assertEqual(previous.read_bytes(), b"untouched")

    @unittest.skipUnless(portable.available(), "Windows portable toolset not assembled")
    def test_no_external_tools(self):
        from PIL import Image

        code = self.root / "Codigo"
        code.mkdir()
        for header in portable._HEADERS:
            (code / header).write_bytes(b"")
        (code / "code_000.c").write_text(
            "#include <stdint.h>\nuint32_t f_02001000(void){return 0;}\n",
            encoding="ascii",
        )
        (code / "table.c").write_text(
            "extern unsigned f_02001000(void);\n"
            "const unsigned g_recomp_entry_point=0x02001000;\n"
            "int main(void){return f_02001000();}\n",
            encoding="ascii",
        )
        (code / "imports.c").write_bytes(b"#error weak stubs must not be built")
        info = {"functions": 1, "entry": 0x02001000}
        build.store(code / "translation.json", info)
        work = self.root / "build folder"
        work.mkdir()
        game = self.root / "fixture"
        (game / "meta").mkdir(parents=True)
        Image.new("RGB", (64, 64), (9, 153, 129)).save(game / "meta/iconTex.tga")
        spec = {
            "hooks": [],
            "title": "Nexo test",
            "author": "Test",
            "folder": "Demo",
            "release": "0.0.1",
            "functions": 1,
            "imports": 0,
            "link": [
                "-fPIE",
                "-specs=@SDK@/libounce/switch.specs",
                "-L@SDK@/libounce/lib",
                "-o",
                "nexo.elf",
                "-Wl,--start-group",
                "game.a",
                "-lounce_core",
                "-lstdc++",
                "-lm",
                "-Wl,--end-group",
            ],
        }
        lines = []
        with (
            patch.dict(
                os.environ,
                {
                    "PATH": "",
                    "NEXO_DKP": "Z:/missing",
                    "NEXO_FFMPEG": "Z:/missing",
                    "DEVKITPRO": "Z:/missing",
                    "LOCALAPPDATA": str(self.root),
                },
            ),
            patch.object(
                build, "native_cmd", side_effect=AssertionError("WSL must not run")
            ),
        ):
            build.arm64(self.root, info, lines.append, lambda: False)
            self.assertTrue(info["arm64"])
            self.assertEqual(info["objects"], 2)
            self.assertEqual(ports.tools(), (portable.SDK, None))
            nro = ports.link(
                code,
                work,
                self.sdk,
                spec,
                game,
                lines.append,
                lambda: False,
                {"meta/iconTex.tga": build.digest(game / "meta/iconTex.tga")},
            )
            self.assertTrue((work / "coffee.files").read_bytes().startswith(b"CFI1"))
            self.assertEqual(nro.read_bytes()[16:20], b"NRO0")
            self.assertTrue((work / "icon.jpg").is_file())
            with Image.open(work / "icon.jpg") as img:
                self.assertEqual(img.size, (256, 256))
            with patch.object(
                portable, "build", side_effect=AssertionError("Cache not reused")
            ):
                build.arm64(self.root, info, lines.append, lambda: False)
