"""Synthetic RPX fixtures, two titles, a duplicate revision and runtime traces."""

import io
import json
import os
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

from core import census, ports, rpx, session_report
from core.build import store
from core.census_report import render

if __package__:
    from .spanish import ES
    from .test_rpx_relocations import relocated
else:
    from spanish import ES
    from test_rpx_relocations import relocated

SPEC = {
    "type": "automatic",
    "exports": [
        "imp_coreinit_Shared",
        "imp_gx2_Shared",
        "imp_coreinit_FSIsEof",
        "imp_coreinit_OSGetTime",
    ],
    "dynamic_exports": [],
    "release": "0.4.18",
}


def sample(n):
    return {
        "title_id": f"00050000{n:08X}",
        "title": "Sample <A>",
        "version": 2,
        "kind": "base",
        "bytes": 1024,
        "modules": [
            {
                "name": "Sample.rpx",
                "sha256": str(n) * 64,
                "imports": {"coreinit": ["Shared", "FSIsEof"], "gx2": ["Shared"]},
                "import_evidence": [
                    ("coreinit", "Shared", "function", "relocation"),
                    ("coreinit", "FSIsEof", "function", "relocation"),
                    ("gx2", "Shared", "function", "relocation"),
                    ("gx2", "Unused", "function", "declaration"),
                ],
            }
        ],
    }


class Census(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def test_two_titles_and_internal(self):
        a = census.inspect_title(
            sample(1), SPEC, pending=["f_02000800", "imp_coreinit_Shared"]
        )
        b = census.inspect_title(sample(2), SPEC)
        s = census.summarize([a, a, b])
        self.assertEqual((s["titles"], s["functions"]), (2, 3))
        same = [x for x in s["shared"] if x["name"] == "Shared"]
        self.assertEqual({x["module"] for x in same}, {"coreinit", "gx2"})
        self.assertTrue(all(len(x["titles"]) == 2 for x in same))
        self.assertEqual(s["blockers"][0]["stage"], "internal")
        self.assertFalse(any(x["name"] == "f_02000800" for x in s["shared"]))
        self.assertFalse(any(x["blocking"] for x in a["symbols"]))
        self.assertEqual(a["symbols"][1]["support"], "tested")
        self.assertTrue(a["symbols"][1]["test"].startswith("tests."))

    def test_single_blocker_and_registration(self):
        d = sample(1)
        d["modules"][0]["import_evidence"].append(
            ("coreinit", "Missing", "function", "relocation")
        )
        diag = {
            "rpx_sha256": "1" * 64,
            "link_failure": {"stage": "registration", "symbols": ["imp_gx2_Shared"]},
        }
        a = census.inspect_title(d, SPEC, diagnostic=diag, current_failure=True)
        s = census.summarize([a])
        self.assertTrue(any(x["name"] == "Missing" for x in s["blockers"]))
        self.assertTrue(any(x["stage"] == "registration" for x in s["blockers"]))
        self.assertEqual(len(s["blockers"]), 2)
        self.assertEqual(
            next(
                x
                for x in a["symbols"]
                if x["module"] == "gx2" and x["name"] == "Shared"
            )["support"],
            "provisional",
        )
        self.assertNotIn("Unused", [x["name"] for x in s["blockers"]])

    def test_rpl_origin(self):
        d = sample(1)
        m = d["modules"][0]
        m["imports"]["SharedGame.rpl"] = ["Local"]
        m["import_evidence"].append(
            ("SharedGame.rpl", "Local", "function", "relocation")
        )
        d["modules"].append(
            {
                "name": "SharedGame.rpl",
                "sha256": "2" * 64,
                "function_exports": ["Local"],
            }
        )
        with patch.object(ports, "engines", return_value=[(self.root, SPEC)]):
            p = ports.diagnose(self.root, d, m)
        self.assertNotIn("missing_imports", p)
        self.assertEqual(p["guest_libraries"], ["SharedGame.rpl"])
        a = census.inspect_title(d, SPEC)
        self.assertEqual(a["symbols"][-1]["provider"], "game_rpl")
        self.assertEqual(census.summarize([a])["blockers"][0]["stage"], "guest_loader")

    def test_replaced_rpl(self):
        d = sample(1)
        d["modules"][0]["dynamic_modules"] = ["erreula"]
        d["modules"].append(
            {
                "name": "erreula.rpl",
                "sha256": "9" * 64,
                "function_exports": ["Boot"],
                "import_evidence": [("coreinit", "Unknown", "function", "relocation")],
            }
        )
        spec = dict(
            SPEC,
            dynamic_exports=["imp_erreula_Boot"],
            exports=SPEC["exports"] + ["imp_erreula_Boot"],
        )
        a = census.inspect_title(d, spec)
        self.assertTrue(a["symbols"][-1]["substituted"])
        self.assertFalse(census.summarize([a])["blockers"])

    def test_requests_are_not_calls(self):
        log = b"""[nexo] Wii U 0005000000000001 v2, Nexo 0.4.18, build abc
[dynload] FindExport(coreinit.Shared, func) resolved
[dynload] FindExport(coreinit.Shared, func) resolved
[dynload] FindExport(coreinit.Shared, data) not implemented
[hle] unimplemented gx2.Shared(00000000, 00000000, 00000000, 00000000) lr=01234567
"""
        s = session_report._parse(
            io.BytesIO(log), "sample.log", len(log), lambda: False
        )
        self.assertEqual(s["dynamic_imports"], ["coreinit.Shared (data)"])
        self.assertEqual(len(s["symbol_observations"]), 3)
        a = census.inspect_title(sample(1), SPEC, sessions=[s])
        hit = a["symbols"][0]
        self.assertIn("lookup_hit", hit["evidence"])
        self.assertNotIn("call", hit["evidence"])
        self.assertIn("call_unimplemented", a["symbols"][2]["evidence"])
        self.assertEqual(a["symbols"][-1]["kind"], "data")
        self.assertFalse(census.summarize([a])["blockers"])

    def fixture(self):
        d = sample(1)
        folder = self.root / "Proyectos" / "0005000000000001-v2-cccccccccccc-port02"
        folder.mkdir(parents=True)
        binary = folder / "code" / "sample.rpx"
        binary.parent.mkdir()
        binary.write_bytes(relocated((3, 1), (2, 7)))
        d["modules"] = [dict(rpx.inspect_rpx(binary), name=binary.name)]
        d["data_path"] = "."
        store(folder / "manifest.json", d)
        return folder

    def test_offline_export(self):
        f = self.fixture()
        with patch("core.pipeline.generate_c", side_effect=AssertionError):
            z = census.run(self.root, selected=f, lang="es")
        report = json.loads(z["path"].with_name("Compatibility.json").read_bytes())
        self.assertFalse(report["warnings"])
        rows = report["titles"][0]["symbols"]
        self.assertEqual(len(rows), 4)
        self.assertEqual(sum(r["active"] for r in rows), 2)
        self.assertEqual(next(r["kind"] for r in rows if r["name"] == "Data"), "data")
        self.assertNotIn("<A>", render(report, "en"))
        self.assertIn(ES["wii_u_compatibility"], z["path"].read_text("utf8"))
        self.assertFalse((f / "Codigo").exists())
        with self.assertRaises(InterruptedError):
            census.run(self.root, cancelled=lambda: True)

    def test_desktop_scan(self):
        os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
        from gui import QApplication, QPushButton, Qt, Studio

        self.fixture()
        app = QApplication.instance() or QApplication([])
        settings = self.root / "settings.json"
        store(settings, {"output": str(self.root), "lang": "es"})
        window = Studio(config=settings)
        self.addCleanup(window.close)
        window.setAttribute(Qt.WA_DontShowOnScreen, True)
        window.resize(850, 640)
        window.show()
        window.navigate("logs")
        app.processEvents()

        def find(name):
            return next(
                b
                for b in window.centralWidget().findChildren(QPushButton)
                if b.accessibleName() == name
            )

        find(ES["analyze"]).click()
        until = time.monotonic() + 15
        while window.worker and time.monotonic() < until:
            app.processEvents()
            time.sleep(0.005)
        self.assertFalse(window.worker)
        self.assertEqual(
            window.results[0]["kind"], "census", str(window.results[0])[:200]
        )
        with patch.object(window, "visit") as visit:
            find(ES["view_report"]).click()
            self.assertTrue(visit.call_args[0][0].is_file())
        self.assertEqual(window.scroll.horizontalScrollBar().maximum(), 0)
