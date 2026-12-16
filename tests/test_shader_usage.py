"""Host regressions for the verified translator and the on-console shader queue."""

import os
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

from core import shader_prep as prep

ROOT = Path(__file__).resolve().parents[1]
WW = Path(
    os.environ.get(
        "NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"
    )
)


def shader_pair():
    """Minimal position + colour export. All bytes are generated for this test."""

    def block(kind, body):
        return struct.pack(">4s7I", b"BLK{", 32, 1, 0, kind, len(body), 0, 0) + body

    def tagged(buf, strings=b""):
        begin = len(buf)
        end = begin + len(strings)
        return (
            bytes(buf)
            + strings
            + struct.pack(
                ">10I",
                0x7D424C4B,
                40,
                0,
                end,
                0xD0600000,
                len(strings),
                0xD0600000 | begin,
                0,
                0,
                0xD0600000 | end,
            )
        )

    # One active vec4 vertex attribute, location 0.
    v = bytearray(0x134 + 16)
    struct.pack_into(">I", v, 16 * 4, 1)
    struct.pack_into(">I", v, 0xD0, 8)
    struct.pack_into(">II", v, 0x104, 1, 0xD0600134)
    struct.pack_into(">4I", v, 0x134, 0xCA700144, 11, 0, 0)
    p = bytearray(0xE8)
    struct.pack_into(">I", p, 0xA4, 8)
    export = (0x28 << 23) | (1 << 21) | 0x688
    vc = struct.pack("<II", 60 | 1 << 13 | 1 << 15, export)
    pc = struct.pack("<II", 0, export)
    return (
        struct.pack(">4s7I", b"Gfx2", 32, 7, 1, 2, 0, 0, 0)
        + block(3, tagged(v, b"a_POSITION\0"))
        + block(5, vc)
        + block(6, tagged(p))
        + block(7, pc)
        + block(1, b"")
    )


class ShaderUsageTests(unittest.TestCase):
    def test_default_vertex_transform(self):
        with tempfile.TemporaryDirectory() as work:
            packed, count = prep.translate(
                [shader_pair()], Path(work), lambda: None, vertex=True
            )
        self.assertEqual(count, 1)
        tag, vertex, key, size, raw = struct.unpack_from("<BBQII", packed, 4)
        src = zlib.decompress(packed[22:])
        self.assertEqual((tag, vertex, size, raw), (1, 1, len(packed) - 22, len(src)))
        self.assertEqual(key, prep.glsl_hash(src, True))
        self.assertIn(b"SET_POSITION(vec4(R1f.x, R1f.y, R1f.z, R1f.w))", src)
        self.assertNotIn(b"uf_windowSpaceToClipSpaceTransform", src)

    def test_cache_usage_and_retry(self):
        """Compile the real queue methods against deterministic GPU and worker substitutes."""
        host_bin = os.environ.get("COFFEEPORT_HOST_BIN")
        host = (
            Path(host_bin) / "clang++.exe"
            if host_bin
            else next(
                (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"),
                None,
            )
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for the queue test")
        cpp = (ROOT / "native/src/gfx/deko/shaders_dk.cpp").read_text(encoding="utf-8")

        def section(start, end):
            first = cpp.index(start)
            return cpp[first : cpp.index(end, first)] + "\n"

        # Isolate the render-side logic without linking the console-only SDK.
        types = (
            section("struct ShaderCode {", "\n};")
            + "\n};\n"
            + section("struct Job {", "std::mutex workerMutex")
            + section("uint64_t prepVertexUses", "std::vector<ShaderCode*> wantedCodes")
        )
        methods = section(
            "void refresh(Shader* sh)", "void update_priorities()"
        ) + section("ShaderCode* code_for(", "void wait_for(ShaderCode*")
        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "queue_types.inc").write_text(types, encoding="utf-8")
            (temp / "queue_methods.inc").write_text(methods, encoding="utf-8")
            exe = temp / "check-usage.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-I",
                    temp,
                    ROOT / "native/tests/check_shader_usage.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
