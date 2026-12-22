"""Translate a synthetic RPX with local dynamic TLS and two imported calls."""

import hashlib
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

from core.rpx import inspect_rpx


def tls_executable(first=b"__tls_get_addr", second=b"OSGetSecurityLevel", initial=0x3C601000):
    pc, descriptor, slot = 0x02001000, 0x10000080, 0xC0000010
    names = (
        b"\0.shstrtab\0.symtab\0.strtab\0.fimport_coreinit\0.text\0"
        b".tdata\0.tbss\0.data\0.rela.text\0.rela.data\0"
    )
    strings = b"\0".join((b"", first, second, b"value", b""))

    def symbol(name, value, kind, section):
        offset = strings.index(name + b"\0")
        return struct.pack(">IIIBBH", offset, value, 4, 0x10 | kind, 0, section)

    symbols = (
        bytes(16)
        + symbol(first, slot, 2, 4)
        + symbol(second, slot + 8, 2, 4)
        + symbol(b"value", 4, 6, 7)
    )
    # Default: lis r3, 0x1000 / addi r3, r3, 0x80 / bl tls / bl security / blr.
    code = struct.pack(
        ">5I", initial, 0x38630080, 0x48000001, 0x48000001, 0x4E800020
    )
    blob = bytearray(
        struct.pack(
            ">16sHHIIIIIHHHHHH",
            b"\x7fELF\1\2\1\xca\xfe",
            0xFE01,
            20,
            1,
            pc,
            0,
            52,
            0,
            52,
            0,
            0,
            40,
            11,
            1,
        )
    )
    blob.extend(bytes(40 * 11))

    def section(index, name, kind, flags, address, data, link=0, target=0, stride=0):
        length = len(data)
        if kind != 8:
            data = struct.pack(">I", length) + zlib.compress(data)
            flags |= 0x08000000
            length = len(data)
        struct.pack_into(
            ">10I",
            blob,
            52 + index * 40,
            names.index(name + b"\0"),
            kind,
            flags,
            address,
            len(blob),
            length,
            link,
            target,
            4,
            stride,
        )
        if kind != 8:
            blob.extend(data)

    section(1, b".shstrtab", 3, 0, 0, names)
    section(2, b".symtab", 2, 0, 0, symbols, 3, 0, 16)
    section(3, b".strtab", 3, 0, 0, strings)
    section(4, b".fimport_coreinit", 0x80000002, 6, slot - 16, bytes(32))
    section(5, b".text", 1, 6, pc, code)
    section(6, b".tdata", 1, 0x04000003, 0x10000000, b"DATA")
    section(7, b".tbss", 8, 0x04000003, 0x10000004, bytes(4))
    section(8, b".data", 1, 3, descriptor, bytes(8))
    calls = struct.pack(">6I", pc + 8, 0x10A, 0, pc + 12, 0x20A, 0)
    tls = struct.pack(">6I", descriptor, 0x344, 0, descriptor + 4, 0x34E, 0)
    section(9, b".rela.text", 4, 0, 0, calls, 2, 5, 12)
    section(10, b".rela.data", 4, 0, 0, tls, 2, 8, 12)
    return bytes(blob)


class CafeTlsTranslation(unittest.TestCase):
    def test_imports_and_translation(self):
        with tempfile.TemporaryDirectory() as root:
            module = Path(root) / "sample.rpx"
            out = Path(root) / "translated"
            module.write_bytes(tls_executable())
            expected = ["OSGetSecurityLevel", "__tls_get_addr"]
            self.assertEqual(inspect_rpx(module)["imports"], {"coreinit": expected})
            # The translator installs a process-wide profile and import paths.
            subprocess.run(
                [
                    sys.executable,
                    "-B",
                    "-c",
                    (
                        "from pathlib import Path; import sys; from core.translate import generate; "
                        "generate(Path(sys.argv[1]), Path(sys.argv[2]), '0005000012345600', sys.argv[3])"
                    ),
                    module,
                    out,
                    hashlib.sha256(module.read_bytes()).hexdigest(),
                ],
                cwd=Path(__file__).resolve().parents[1],
                check=True,
                timeout=30,
            )
            translated = "\n".join(
                f.read_text(encoding="utf-8") for f in out.glob("*.c")
            )
            for name in expected:
                self.assertIn(f"imp_coreinit_{name}(c)", translated)
