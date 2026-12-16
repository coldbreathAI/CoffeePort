import unittest

from core import automatic, census, ports


class ExtendedCoverage(unittest.TestCase):
    def test_new_imports(self):
        spec = next(s for k, s in ports.engines() if s.get("type") == "automatic")
        table = {
            "coreinit": ["OSAddAtomic", "OSAndAtomic64"],
            "gx2": ["GX2InitBlendControlReg", "GX2SetViewportReg"],
            "zlib125": ["deflate", "compressBound"],
        }
        mod = {"name": "test.rpx", "sha256": "a" * 64, "imports": table}
        data = {
            "title": "Example",
            "title_id": "0005000011111111",
            "modules": [mod],
            "version": 1,
        }
        self.assertEqual(automatic.missing(spec, mod), [])
        rows = census.inspect_title(data, spec)["symbols"]
        self.assertEqual(len(rows), 6)
        for row in rows:
            self.assertEqual(
                row["support"], "partial" if row["module"] == "zlib125" else "tested"
            )
            self.assertTrue(row["test"] or row["policy_test"])
        table["unknown"] = ["OSAddAtomic"]
        self.assertEqual(automatic.missing(spec, mod), ["imp_unknown_OSAddAtomic"])
