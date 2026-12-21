import json
import struct
import tempfile
import unittest
import zipfile
from pathlib import Path

from core import pipeline

if __package__:
    from .spanish import ES
    from .test_disc import _A, _B, _wux
    from .test_rpx import module
    from .test_wua import _encode
else:
    from spanish import ES
    from test_disc import _A, _B, _wux
    from test_rpx import module
    from test_wua import _encode


def demo():
    # Minimal executable with a single BLR, no imports, and an entry in .text.
    blob = module(code=bytes.fromhex("4e800020"))
    struct.pack_into(">I", blob, 52 + 8 * 40 + 12, 0x02001000)
    struct.pack_into(">I", blob, 52 + 2 * 40 + 20, 16)
    return bytes(blob)


def fixture():
    return _encode(
        {
            "00050000DEADBEEF_v1": {
                "code": {"main.rpx": demo()},
                "content": {"test": b"fixture"},
                "meta": {
                    "meta.xml": b"<menu><title_id>00050000DEADBEEF</title_id><longname_es>Demo</longname_es></menu>"
                },
            },
            "0005000CDEADBEEF_v2": {
                "content": {"extra": b"bonus"},
                "meta": {"meta.xml": b"<menu><title_id>0005000CDEADBEEF</title_id></menu>"},
            },
        }
    )


class EndToEnd(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.out = self.root / "Destination Ω"
        self.logs = []

    def go(self, path, mode="prepare"):
        return pipeline.process(path, self.out, mode, self.logs.append)

    def test_nested_and_resume(self):
        path = self.root / "Demo [ES].wup"
        with zipfile.ZipFile(path, "w") as archive:
            archive.writestr("folder/game.wua", fixture())
        files = self.go(path)
        self.assertEqual(len(files), 2)
        data = [json.loads(f.with_name("manifest.json").read_text(encoding="utf-8")) for f in files]
        self.assertEqual({d["kind"] for d in data}, {"base", "dlc"})
        groups = json.loads((self.out / "Biblioteca.json").read_text(encoding="utf-8"))
        self.assertEqual(list(groups), ["00050000DEADBEEF"])
        self.assertEqual([x["kind"] for x in groups["00050000DEADBEEF"]], ["base", "dlc"])
        self.assertTrue(all((self.out / x["report"]).is_file() for x in groups["00050000DEADBEEF"]))
        self.assertTrue(all(ES["zip_wua_folder"] == d["format"] for d in data))
        self.assertEqual(self.go(path), files)
        self.assertEqual(2, sum(ES["previous_verified"] in msg for msg in self.logs))
        next((self.out / "Datos").rglob("main.rpx")).write_bytes(b"changed")
        with self.assertRaises(RuntimeError):
            self.go(path)

    def test_translate(self):
        p = self.root / "single.rpx"
        p.write_bytes(demo())
        [report] = self.go(p, "c")
        text = json.loads(report.with_name("manifest.json").read_text(encoding="utf-8"))
        self.assertIn("translation", text, text.get("warnings"))
        self.assertEqual(text["translation"]["functions"], 1)
        self.assertEqual(text["translation"]["unhandled"], 0)
        self.assertEqual(self.go(p, "c"), [report])
        self.assertTrue(any(ES["saved_c_code"] in msg for msg in self.logs))
        self.assertEqual(p.read_bytes(), demo())

    def test_wux(self):
        path = self.root / "sample.wux"
        path.write_bytes(_wux([0, 1, 0], _A + _B))
        [f] = self.go(path, "wud")
        self.assertEqual(f.read_bytes(), _A + _B + _A)
        with self.assertRaises(RuntimeError):
            self.go(path, "wud")

    def test_cancellation(self):
        path = self.root / "sample.wua"
        path.write_bytes(fixture())
        with self.assertRaises(InterruptedError):
            pipeline.process(path, self.out, "prepare", self.logs.append, lambda: len(self.logs) > 1)
        self.assertFalse(any(self.out.rglob("manifest.json")))

    def test_input_protected(self):
        with self.assertRaises(ValueError):
            pipeline.process(self.root, self.root / "hijo")
        self.assertFalse((self.root / "hijo").exists())

    def test_detect_changed_content_even_with_original_timestamp(self):
        import os

        p = self.root / "Demo"
        (p / "code").mkdir(parents=True)
        (p / "content").mkdir()
        (p / "code/main.rpx").write_bytes(demo())
        f = p / "content/asset"
        f.write_bytes(b"old")
        self.go(p)
        stat = f.stat()
        f.write_bytes(b"new")
        os.utime(f, ns=(stat.st_atime_ns, stat.st_mtime_ns))
        with self.assertRaisesRegex(RuntimeError, ES["file_index"]):
            self.go(p)
        with self.assertRaises(ValueError):
            pipeline.process(p / "code/main.rpx", p / "output")
        self.assertFalse((p / "output").exists())

    def test_select_individual_rpx(self):
        p = self.root / "Multi"
        (p / "code").mkdir(parents=True)
        (p / "content").mkdir()
        a = p / "code/a.rpx"
        a.write_bytes(demo())
        (p / "code/b.rpx").write_bytes(demo())
        self.assertEqual(list(pipeline.catalog.discover(a)), [("RPX", a)])
