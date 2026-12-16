"""Verify the actual SDK contract, including cache rollover on a verified RPX."""

import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from core import build, codegen, portable, ports


class CodeGeneration(unittest.TestCase):
    def test_contract(self):
        self.assertIs(ports.CFLAGS, codegen.CFLAGS)
        self.assertIn("-O3", ports.CFLAGS)
        self.assertNotIn("-O1", ports.CFLAGS)
        for flag in [
            "-ffp-contract=off",
            "-fno-fast-math",
            "-fwrapv",
            "-fno-strict-aliasing",
        ]:
            self.assertIn(flag, ports.CFLAGS)
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            codegen.prepare(path)
            self.assertIn(".balign 64", (path / codegen.HEADER_NAME).read_text())
            self.assertIn(
                "visibility push(hidden)", (path / codegen.HEADER_NAME).read_text()
            )

    def test_verified_cache_upgrade(self):
        with tempfile.TemporaryDirectory() as temp:
            target = Path(temp)
            src = target / "Codigo"
            src.mkdir()
            lib = src / "libgamecode.a"
            meta = src / "arm64.json"

            def write(data, **fields):
                lib.write_bytes(data)
                meta.write_text(
                    json.dumps(
                        dict(
                            functions=1,
                            objects=2,
                            pending=[],
                            sha256=hashlib.sha256(data).hexdigest(),
                            **fields,
                        )
                    )
                )

            write(b"previous")
            info = {"functions": 1}

            def rebuild(*args):
                write(b"current", codegen=codegen.STAMP)

            with (
                mock.patch.object(portable, "build", side_effect=rebuild) as windows,
                mock.patch.object(build, "native_cmd", return_value=[]),
                mock.patch.object(build, "run", side_effect=rebuild) as native,
            ):

                def compile_port():
                    build.arm64(target, info, lambda s: None, lambda: False)

                compile_port()
                self.assertEqual(info["library_sha256"], build.digest(lib))
                self.assertEqual(lib.read_bytes(), b"current")
                compile_port()
                self.assertEqual(windows.call_count + native.call_count, 1)
                write(b"legacy")
                lib.write_bytes(b"damaged")
                with self.assertRaises(RuntimeError):
                    compile_port()
                self.assertEqual(windows.call_count + native.call_count, 1)

    def test_jump_cache_staged_only(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            headers = Path(__file__).resolve().parents[1] / "vendor/include"
            original = root / "translated.c"
            copy = root / "compiled.c"
            plain = b"c->pc = c->ctr; MUSTTAIL return ppc_dispatch(c);"
            other = b"c->pc = c->lr; MUSTTAIL return ppc_dispatch(c);"
            original.write_bytes(plain + b"\n" + other)
            codegen.stage_unit(original, copy, headers)
            self.assertEqual(original.read_bytes(), plain + b"\n" + other)
            self.assertEqual(copy.read_bytes(), codegen.CACHED_TAIL + b"\n" + other)
            codegen.stage_unit(copy, copy, headers)
            self.assertEqual(copy.read_bytes().count(b"PPC_IJUMP(c)(c)"), 1)
            (root / "ppc.h").write_bytes(b"/* unrelated ABI */")
            codegen.stage_unit(original, copy, root)
            self.assertEqual(original.read_bytes(), copy.read_bytes())
