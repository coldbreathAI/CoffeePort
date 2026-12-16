import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import session_report

_HEADER = "[nexo] Demo EUR v0, build Dec 15 2026 10:00:00\n"
_BRANCH = (
    "FATAL: indirect branch to unknown address 02836388 (lr=02836334 ctr=02836388)\n"
)
_CRASH = '[crash] abort() called in thread "guest", frame 9269\n'
_SURFACE = (
    "[dk] unsupported GX2 surface format 0x823 (depth): its surfaces are not drawn\n"
)
_COPY = "[dk] unsupported CPU GX2CopySurface format layout (0x823 -> 0x823)\n"


class SessionReportTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.logs = self.root / "logs"
        self.logs.mkdir()
        self.output = self.root / "salida"
        self.messages = []

    def put(self, text, name="nexo.log"):
        path = self.logs / name
        path.write_text(text, encoding="utf-8")
        return path

    def analyze(self, source=None, cancelled=lambda: False):
        return session_report.analyze(
            source or self.logs, self.output, self.messages.append, cancelled
        )

    def read(self, source=None):
        report = self.analyze(source)
        html = report.read_text(encoding="utf-8")
        data = json.loads(report.with_name("sesion.json").read_text(encoding="utf-8"))
        return html, data

    def test_group_across_sessions(self):
        self.put(_HEADER + _SURFACE + _COPY * 2 + _BRANCH + _CRASH, "nexo_2.log")
        self.put(
            _HEADER + _COPY + _BRANCH + _CRASH.replace("9269", "14917"), "nexo_1.log"
        )
        html, data = self.read()
        self.assertEqual(len(data["sessions"]), 2)
        first, second = data["sessions"]
        self.assertEqual([first["crash_frame"], second["crash_frame"]], [9269, 14917])
        self.assertEqual(first["status"], "branch")
        self.assertEqual(
            first["branch"], {"target": "02836388", "lr": "02836334", "ctr": "02836388"}
        )
        self.assertEqual(
            data["branches"],
            [{"target": "02836388", "profile": "Demo EUR v0", "sessions": [1, 2]}],
        )
        self.assertEqual(data["gx2_formats"], {"0x823": [1, 2]})
        self.assertEqual(html.count("0x823"), 1)
        self.assertEqual(html.count("02836388"), 1)
        self.assertIn("Sesiones 1, 2", html)

    def test_group_only_same_profile_and_target(self):
        self.put(_HEADER + _BRANCH, "nexo_1.log")
        self.put(_HEADER.replace("EUR", "USA") + _BRANCH, "nexo_2.log")
        self.put(_HEADER + _BRANCH.replace("02836388", "0x0abc4567"), "nexo_3.log")
        _, data = self.read()
        self.assertEqual(len(data["branches"]), 3)
        self.assertEqual(data["branches"][0]["target"], "0ABC4567")

    def test_numeric_version_and_legacy_header(self):
        self.put(_HEADER.replace(", build", ", Nexo 0.1.2, build") + _BRANCH, "new.log")
        self.put(_HEADER + _BRANCH, "legacy.log")
        html, data = self.read()
        current, previous = data["sessions"]
        self.assertEqual(current["nexo_version"], "0.1.2")
        self.assertIsNone(previous["nexo_version"])
        self.assertEqual(current["profile"], previous["profile"])
        self.assertEqual(len(data["branches"]), 1)
        self.assertIn("Demo EUR v0 · CoffeePort 0.1.2 · Dec 15 2026 10:00:00", html)
        self.assertEqual(html.count("CoffeePort 0.1.2"), 1)

    def test_current_brand(self):
        title = "Demo EUR v0"
        self.put(f"[coffeeport] {title}, CoffeePort 0.4.22, build Jun 14 2026 10:00:00\n"
                 "[coffeeport] lanzando titulo\n[coffeeport] fin del hilo principal\n", "coffeeport_demo.log")
        html, data = self.read()
        result = data["sessions"][0]
        self.assertEqual(result["profile"], title)
        self.assertEqual(result["engine_version"], "0.4.22")
        self.assertEqual(result["status"], "exit")
        self.assertNotIn("nexo_version", result)
        self.assertIn("CoffeePort 0.4.22", html)
        self.assertNotIn("Nexo", html)

    def test_rolling_and_full_samples(self):
        path = self.put(
            _HEADER
            + '[dk] FPS counter self-test: "30.0 FPS"\n'
            + "[dk] 10.0 fps; GX2 per frame: 3 draws, audio gaps 98 ms; deko3d messages 0\n"
            + "[dk] 20.0 fps; audio gaps 0 ms\n"
            + "[dk] 60.0 fps; audio gaps 4 ms\n"
            + "[dk] 59.0 fps; audio gaps 0 ms\n"
            + "[dk] 58.0 fps; audio gaps 1 ms\n"
            + "[hitch] frame 4 took 246 ms: render thread busy 16 ms\n"
            + "[hitch] frame 14 took 610 ms: render thread busy 1 ms\n"
            + "[hitch] frame 15 took 246 ms: render thread busy 1 ms\n"
            + "[dk] surfaces: 123; hitches 2\n[dk] surfaces: 123; hitches 302\n"
        )
        html, data = self.read(path)
        [session] = data["sessions"]
        self.assertEqual(
            session["fps"],
            {
                "samples": 5,
                "mean": 41.4,
                "tail_samples": 3,
                "tail_mean": 59,
                "last": 58,
            },
        )
        self.assertEqual(session["audio"], {"samples": 5, "gaps_ms": 103, "last_ms": 1})
        self.assertEqual(
            session["hitches"], {"count": 302, "peak_ms": 610, "peak_frame": 14}
        )
        for text in ("41,4", "59,0", "58,0", "610 ms", "103 ms", "Últimas 3 muestras"):
            self.assertIn(text, html)

    def test_no_invented_end_or_performance(self):
        for line, status in (
            ("[nexo] lanzando titulo", "unknown"),
            ("[nexo] fin del hilo principal", "exit"),
            ("[game] exit(0)", "exit"),
            ("[game] _Exit(0)", "exit"),
            ("[game] exit(1)", "fatal"),
            ("[game] _Exit(-1)", "fatal"),
            ("[fatal] launch failed", "fatal"),
            ("[game] no FATAL: error", "unknown"),
            (_CRASH, "crash"),
            ("FATAL: std::terminate", "fatal"),
            ("FATAL: std::terminate\n" + _CRASH, "fatal"),
        ):
            with self.subTest(line=line):
                html, data = self.read(self.put(_HEADER + line))
                [session] = data["sessions"]
                self.assertEqual(session["status"], status)
                self.assertIsNone(session["fps"]["mean"])
                self.assertIsNone(session["audio"]["gaps_ms"])
                self.assertIsNone(session["hitches"]["peak_ms"])
                self.assertNotIn("0 ms", html)
                if status == "unknown":
                    self.assertIn("sin indicar cómo acabó", html)

    def test_zero_and_missing_samples(self):
        _, data = self.read(
            self.put(_HEADER + "[dk] 0.0 fps; audio gaps 0 ms\n[dk] 1.0 fps;\n")
        )
        [session] = data["sessions"]
        self.assertEqual(
            session["audio"], {"samples": 1, "gaps_ms": 0, "last_ms": None}
        )
        self.assertEqual(session["fps"]["tail_samples"], 2)
        self.assertEqual(session["fps"]["mean"], 0.5)

    def test_source_integrity_and_fingerprint(self):
        path = self.put("\ufeff" + _HEADER + _COPY, "copia ñ.LOG")
        before = path.read_bytes()
        report = self.analyze()
        self.assertEqual(report.name, "Informe.html")
        self.assertEqual(report.parent.parent, self.output / "Sesiones")
        self.assertEqual(self.analyze(path), report)
        self.assertEqual(set(self.logs.iterdir()), {path})
        self.assertEqual(path.read_bytes(), before)
        path.write_bytes(before + b"[nexo] iniciando GPU\n")
        self.assertNotEqual(self.analyze(), report)
        self.assertTrue(report.is_file())

    def test_escape_no_external_content_or_dump(self):
        path = self.put(
            '[nexo] <script>&", build <img src=x>\n[crash] frames: private-stack\n'
            "FATAL: uncaught exception: private-dump\n",
            "uno & dos.log",
        )
        html, data = self.read(path)
        self.assertIn("&lt;script&gt;&amp;&quot;", html)
        self.assertIn("uno &amp; dos.log", html)
        self.assertIn("default-src 'none'", html)
        for item in (
            "<script",
            "<img",
            "href=",
            "private-stack",
            "private-dump",
            str(self.root),
        ):
            self.assertNotIn(item, html)
        self.assertNotIn("private-", str(data))

    def test_only_direct_nexo_logs(self):
        nested = self.logs / "otro"
        nested.mkdir()
        (nested / "nexo.log").write_text(_HEADER + _BRANCH, encoding="utf-8")
        self.put(_HEADER + _BRANCH, "nexo.txt")
        self.put("noise [nexo] texto\n" + _BRANCH, "normal.log")
        self.put("x" * 4200 + "\n" + _HEADER, "oculto.log")
        self.put(_HEADER + "x" * 6000, "grande.log")
        with patch.object(session_report, "_FILE_BYTES", 5000):
            with self.assertRaises(ValueError):
                self.analyze()
            self.put("[session] fecha\n" + _HEADER)
            _, data = self.read()
        self.assertEqual(len(data["sessions"]), 1)
        self.assertEqual(data["skipped"], 3)
        self.assertFalse(data["branches"])

    def test_limits_and_input_output_separation(self):
        self.put(_HEADER, "a.log")
        self.put(_HEADER, "b.log")
        for limit in ("_MAX_FILES", "_TOTAL_BYTES"):
            with patch.object(session_report, limit, 1), self.assertRaises(ValueError):
                self.analyze()
        for out in (self.logs, self.logs / "analisis"):
            with self.assertRaises(ValueError):
                session_report.analyze(
                    self.logs, out, self.messages.append, lambda: False
                )
        with self.assertRaises(ValueError):
            self.analyze(self.put(_HEADER + "x" * 65537))
        self.assertFalse(self.output.exists())
        self.assertFalse((self.logs / "analisis").exists())

    def test_cancel_during_parse(self):
        path = self.put(_HEADER + "[dk] 60.0 fps;\n" * 1000)
        checks = 0

        def cancel():
            nonlocal checks
            if self.messages:
                checks += 1
            return checks == 3

        with self.assertRaises(InterruptedError):
            self.analyze(path, cancel)
        self.assertFalse(self.output.exists())

    def test_links_are_not_followed(self):
        real = self.put(_HEADER)
        link = self.logs / "otro.log"
        try:
            link.symlink_to(real)
        except OSError:
            if os.name != "nt":
                raise
            # Windows without developer mode supports directory junctions.
            import _winapi

            link = self.root / "externo"
            _winapi.CreateJunction(str(self.logs), str(link))
            with self.assertRaises(ValueError):
                self.analyze(link / real.name)
            self.output.mkdir()
            _winapi.CreateJunction(str(self.logs), str(self.output / "Sesiones"))
            with self.assertRaises(ValueError):
                self.analyze()
            self.assertEqual(set(self.logs.iterdir()), {real})
            return
        with self.assertRaises(ValueError):
            self.analyze(link)
        _, data = self.read()
        self.assertEqual(len(data["sessions"]), 1)
        self.output = self.root / "salida-enlace"
        self.output.mkdir()
        (self.output / "Sesiones").symlink_to(self.logs, target_is_directory=True)
        with self.assertRaises(ValueError):
            self.analyze()
        self.assertEqual(set(self.logs.iterdir()), {link, real})
