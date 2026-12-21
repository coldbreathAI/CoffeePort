"""Synthetic editions exercise engine selection, isolation, diagnostics and saved projects."""

import json
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from core import automatic, ports, review
from tests.spanish import ES


class RuntimeBinding(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.module = {
            "name": "Test Game.rpx",
            "sha256": "f" * 64,
            "architecture": "PowerPC 32-bit big-endian",
            "imports": {
                "coreinit": ["MEMFreeToDefaultHeap", "OSGetTime"],
                "gx2": ["GX2SwapScanBuffers"],
                "vpad.rpl": ["VPADRead"],
            },
            "data_imports": {"coreinit": ["MEMFreeToDefaultHeap"]},
        }
        self.data = {
            "title_id": "0005000000112233",
            "kind": "base",
            "version": 2,
            "modules": [self.module],
            "region": "00000002",
            "bytes": 111,
            "title": "Test Game",
            "translation": {"functions": 12},
            "port": {"status": "ready", "engine": "generic"},
        }
        self.kit = {
            "type": "automatic",
            "format": 1,
            "hooks": [],
            "files": {},
            "release": "0.4.0",
            "layouts": ["tv", "split"],
            "exports": [
                "imp_coreinit_OSGetTime",
                "imp_gx2_GX2SwapScanBuffers",
                "imp_padscore_KPADRead",
                "imp_vpad_VPADRead",
            ],
        }
        self.engines = [(self.root, self.kit)]
        p = patch.object(
            ports, "engines", side_effect=lambda *a, **kw: iter(self.engines)
        )
        p.start()
        self.addCleanup(p.stop)

    def bind(self):
        match = ports.find_profile(self.data, self.module)
        return match[1] if match else None

    def test_new_runtime_does_not_clear_a_failure_or_offer_unknown_fix(self):
        from core import session_report

        spec = self.bind()
        for event, expected, available in (
            ("[fatal] Unknown cause", "unknown", []),
            ("[game] exit(1)", "unknown", []),
            (
                "[dynload] FindExport(dummy.unknownTest, func) not implemented",
                "unknown",
                [],
            ),
            (
                ES["legacy_rpx_mismatch"],
                "available",
                ["game_data"],
            ),
        ):
            log = self.root / "nexo.log"
            log.write_text(
                f"[nexo] {spec['log_profile']}, Nexo 0.4.0, build QA\n{event}\n"
            )
            path = session_report.analyze(
                log, self.root, lambda msg: None, lambda: False
            )
            events = json.loads(path.with_name("sesion.json").read_text())["sessions"]
            result = review.inspect_sessions(events, spec)
            self.assertEqual(result["status"], expected)
            self.assertEqual(result["fixes"], available)
            if "dynload" in event:
                self.assertIn("dummy.unknownTest", path.read_text())

    def test_title_independent(self):
        spec = self.bind()
        self.assertEqual(
            (spec["imports"], spec["region"], spec["controller"]), (3, 2, 1)
        )
        self.module.update(name="Other.rpx", sha256="e" * 64)
        self.data.update(title_id="000500001234ABCD", version=9)
        other = self.bind()
        self.assertEqual(other["folder"], "000500001234ABCD")
        self.assertNotEqual(spec["folder"], other["folder"])
        self.assertNotIn("title_id", self.kit)
        self.assertNotIn("Test Game", automatic.source(spec))
        self.assertIn("nexo_code_end", automatic.source(spec))

    def test_integrated_precedes_generic(self):
        spec = dict(self.bind(), type="integrated")
        self.engines.append((self.root, spec))
        self.assertIs(self.bind(), spec)

    def test_invalid_module_is_never_used_as_path(self):
        for value in (
            "../escape.rpx",
            "x/y.rpx",
            "empty.rpl",
            "a\r\nb.rpx",
            "a\\b.rpx",
        ):
            self.module["name"] = value
            self.assertIsNone(self.bind())

    def test_missing_data_and_functions_block_linking(self):
        self.module["imports"]["other.rpl"] = ["A", "B"]
        self.module["data_imports"]["other.rpl"] = ["B"]
        self.assertIsNone(self.bind())
        report = ports.diagnose(self.root, self.data, self.module)
        self.assertEqual(report["issue"], "missing_imports")
        self.assertEqual(report["missing_imports"], ["data_other_B", "imp_other_A"])
        self.assertNotIn("zip", report)

    def test_rpl_update_and_non_graphical_inputs(self):
        self.data["modules"].append({"name": "extra.rpl"})
        self.assertIsNone(self.bind())
        self.data["modules"].pop()
        for kind in ("module", "update", "dlc"):
            self.data["kind"] = kind
            self.assertIsNone(self.bind())
        self.data["kind"] = "base"
        del self.module["imports"]["gx2"]
        self.assertIsNone(self.bind())

    def test_controller_selection_and_layout_zip(self):
        self.module["imports"]["padscore"] = ["KPADRead"]
        both = self.bind()
        self.assertEqual(both["controller"], 3)
        dest = self.root / "Proyectos" / "0005000000112233-v2-ffffffffff12-port02"
        dest.mkdir(parents=True)
        (dest / "manifest.json").write_text(json.dumps(self.data))
        self.assertEqual(
            list(review.screen_games(self.root)), [("Test Game", both["folder"])]
        )
        for layout in ("tv", "split"):
            file = review.screen_pack(self.root, both["folder"], layout, "pro")
            self.assertEqual(
                file, review.screen_pack(self.root, both["folder"], layout, "pro")
            )
            with zipfile.ZipFile(file) as z:
                self.assertEqual(
                    z.namelist(), ["switch/CoffeePort/games/Test Game/coffeeport-screen.ini"]
                )
                self.assertEqual(
                    z.read(z.namelist()[0]),
                    f"layout={layout}\ncontroller=pro\n".encode(),
                )
        del self.module["imports"]["vpad.rpl"]
        self.assertEqual(self.bind()["controller"], 2)
        (dest / "manifest.json").write_text(json.dumps(self.data))
        with self.assertRaises(ValueError):
            review.screen_pack(self.root, both["folder"], "tv", "gamepad")
        self.data["port"] = None
        (dest / "manifest.json").write_text(json.dumps(self.data))
        self.assertEqual(list(review.screen_games(self.root)), [])
