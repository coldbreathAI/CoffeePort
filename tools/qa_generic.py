"""Exercise the full local builder using tiny, original, non-playable RPX fixtures."""

import json
import sys
import tempfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import struct

from PIL import Image

from core import pipeline


def fixture(root, tid, offset, fn="GX2SwapScanBuffers", compress=False):
    import zlib

    game = (root / "fixtures" / tid).resolve()
    for part in ("code", "content", "meta"):
        (game / part).mkdir(parents=True, exist_ok=True)
    (game / "meta/meta.xml").write_text(
        f"<menu><title_id>{tid}</title_id><title_version>7</title_version><longname_en>Sample {tid[-4:]}</longname_en><region>00000002</region></menu>"
    )
    Image.new("RGB", (32, 32), (0, 128, 100)).save(game / "meta/iconTex.tga")
    (game / "content/data.bin").write_bytes(b"sample")
    names = [
        b"",
        b".shstrtab",
        b".symtab",
        b".strtab",
        b".fimport_gx2",
        b".data",
        b".text",
    ]
    strings = b"\0" + fn.encode() + b"\0"
    entry = 0x02000000 + offset
    symbols = bytes(16) + struct.pack(">IIIBBH", 1, 0xC0000008, 0, 0x12, 0, 4)
    code = struct.pack(">II", 0x38600000, 0x4E800020)
    body = [
        b"",
        b"\0".join(names) + b"\0",
        symbols,
        strings,
        bytes(4) + b"gx2\0" + bytes(8),
        b"\0" * 16,
        code,
    ]
    output = bytearray(
        struct.pack(
            ">16sHHIIIIIHHHHHH",
            b"\x7fELF\1\2\1\xca\xfe",
            0xFE01,
            20,
            1,
            entry,
            0,
            52,
            0,
            52,
            0,
            0,
            40,
            len(names),
            1,
        )
    )
    output.extend(bytes(40 * len(names)))
    for i, raw in enumerate(body):
        flags = [0, 0, 0, 0, 2, 3, 6][i]
        if compress and i in (5, 6):
            flags |= 0x08000000
            raw = struct.pack(">I", len(raw)) + zlib.compress(raw)
        struct.pack_into(
            ">10I",
            output,
            52 + i * 40,
            body[1].index(names[i] + b"\0"),
            [0, 3, 2, 3, 0x80000002, 1, 1][i],
            flags,
            [0, 0, 0, 0, 0xC0000000, 0x10000000, entry][i],
            len(output) if raw else 0,
            len(raw),
            3 if i == 2 else 0,
            0,
            4,
            16 if i == 2 else 0,
        )
        output.extend(raw)
    (game / "code" / ("demo_" + tid[-4:] + ".rpx")).write_bytes(output)
    return game


def testfixture(root, tid, offset, fn="GX2SwapScanBuffers", compress=False):
    game = fixture(root, tid, offset, fn, compress)
    folder = (root / "fixtures-out").resolve()
    logs = []
    reports = pipeline.process(game, folder, "port", logs.append, lambda: False)
    return json.loads(reports[0].with_name("manifest.json").read_text(encoding="utf-8"))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        for i, offset in enumerate((0x1000, 0x2061000, 0x8000000), 1):
            tid = f"00050000F0F0{i:04X}"
            data = testfixture(root, tid, offset, compress=i > 1)
            result = data["port"]
            assert result["status"] == "ready" and result["engine"] == "generic", result
            assert result["functions"] == 1
            with zipfile.ZipFile(result["zip"]) as z:
                assert not z.testzip()
                name = f"Sample {tid[-4:]}"
                assert z.read(f"switch/CoffeePort/games/{name}/{name}.nro")[16:20] == b"NRO0"
        missing = testfixture(root, "00050000F0F0FFF0", 0x3000, "GX2NeedsFunction")[
            "port"
        ]
        assert missing["issue"] == "missing_imports"
        assert missing["missing_imports"] == ["imp_gx2_GX2NeedsFunction"]
        assert "zip" not in missing
        print("3 synthetic RPX builds verified. Unknown import correctly blocked.")
