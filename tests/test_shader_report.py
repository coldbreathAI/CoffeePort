"""GPU error and shader time are independent observations in console diagnostics."""

import io
import json
import tempfile
import unittest
from pathlib import Path

from core import presentation, session_report
from tests.spanish import ES

_HEADER = "[nexo] Wii U 0005000000000000 v0, Nexo 0.4.3, build Jan 1 2026 10:00:00\n"
_QUEUE = (
    "FATAL: [dk] the deko3d queue is in an error state (a GPU fault) before "
    "acquiring a swapchain image of frame 855; deko3d messages 0; GX2 so far: 7 draws\n"
)
_ABORT = '[crash] abort() called in thread "GX2 render", frame 854\n'
_PREP = "[prep] cached=12 known_pending=3 embedded=5 new=2\n"


def hitch(frame, ms, shader_ms, loads):
    return (
        f"[hitch] frame {frame} took {ms} ms: render thread busy 867 ms, "
        f"591 draws (256 ms; 0 skipped), shaders {shader_ms} ms ({loads} DKSH loads), "
        "texture uploads 3 (0.0 ms), clears/copies/invalidates/scans 0.2 ms, "
        "submits 1 (0.0 ms), present 0.2 ms\n"
    )


def parse(lines):
    data = (_HEADER + lines).encode("utf-8")
    return session_report._parse(io.BytesIO(data), "a.log", len(data), lambda: False)


class ShaderReportTests(unittest.TestCase):
    def test_queue_and_render_abort_have_different_frame_numbers(self):
        session = parse(_QUEUE + _ABORT)
        self.assertEqual(session["status"], "fatal")
        self.assertEqual(session["crash_frame"], 854)
        self.assertEqual(
            session["gpu"],
            {"queue_fault": True, "queue_frame": 855, "renderer_abort_frame": 854},
        )
        self.assertFalse(session["shader_hitches"])
        self.assertFalse(session["shader_prep"])

    def test_no_fault_inferred_from_renderer_abort_or_shader_time(self):
        session = parse(hitch(777, 130, 89.2, 6) + _ABORT)
        self.assertEqual(session["status"], "crash")
        self.assertEqual(session["gpu"], {"renderer_abort_frame": 854})
        session = parse(hitch(776, 920, 722.6, 48))
        self.assertEqual(session["status"], "unknown")
        self.assertFalse(session["gpu"])
        self.assertFalse(parse(_ABORT.replace("GX2 render", "guest"))["gpu"])

    def test_positive_shader_measurements_only_and_independent_overall_peak(self):
        session = parse(
            "[dk] shaders: 105 translated, 86 compiled (1653 ms in uam)\n"
            "noise "
            + hitch(1, 2000, 1000, 99)
            + hitch(70, 1259, 0.0, 0)
            + hitch(776, 920, 722.6, 48)
            + hitch(844, 337, 291.1, 11)
            + "[dk] surfaces: 123; hitches 302\n"
        )
        self.assertEqual(
            session["hitches"], {"count": 302, "peak_frame": 70, "peak_ms": 1259}
        )
        self.assertEqual(
            session["shader_hitches"],
            {
                "count": 2,
                "peak_ms": 722.6,
                "peak_frame": 776,
                "frame_ms": 920,
                "dksh_loads": 48,
            },
        )
        self.assertFalse(parse(hitch(70, 1259, 0.0, 0))["shader_hitches"])

    def test_prep_complete_and_partial(self):
        for state in ("done", "continued"):
            with self.subTest(state=state):
                session = parse(
                    _PREP
                    + "[prep] reserving code space for game draws, deferring 1 sources\n"
                    + f"[prep] {state} ready=3 failed=1 remaining=0 elapsed_ms=98\n"
                )
                self.assertEqual(session["status"], "unknown")
                self.assertEqual(
                    session["shader_prep"],
                    {
                        "cached": 12,
                        "known_pending": 3,
                        "embedded": 5,
                        "new": 2,
                        "deferred": 1,
                        "status": state,
                        "ready": 3,
                        "failed": 1,
                        "remaining": 0,
                        "elapsed_ms": 98,
                    },
                )
        pending = parse(_PREP)["shader_prep"]
        self.assertNotIn("ready", pending)
        self.assertNotIn("status", pending)
        for state in ("nothing pending", "starting now"):
            self.assertEqual(
                parse(_PREP + f"[prep] {state}\n")["shader_prep"]["status"], state
            )

    def test_prepared_usage_is_cumulative_and_excludes_unseen_variants(self):
        session = parse(
            "[prep] invalid embedded shader list ignored\n"
            + _PREP
            + "[prep] no progress for 30 seconds, returning to normal compilation\n"
            + "[prep] continued ready=2 failed=0 remaining=3 elapsed_ms=31000\n"
            + "[prep] exact matches used VS=1 PS=0\n"
            + "[prep] exact matches used VS=1 PS=1\n"
        )
        self.assertEqual(session["shader_prep"]["used_vs"], 1)
        self.assertEqual(session["shader_prep"]["used_ps"], 1)
        fields = dict(session_report.graphics_fields(session, "en"))
        self.assertEqual(fields["Prepared shaders used"], "1 vertex · 1 pixel")
        self.assertIn("Invalid list", fields["Included shaders"])
        self.assertIn("30 seconds", fields["Preparation timeout"])
        self.assertFalse(session["gpu"])

    def test_supported_gpu_categories_and_no_addresses_or_paths(self):
        for kind in (
            "GPU page fault",
            "GPU method error",
            "GPU timeout",
            "GPU rejected command list",
        ):
            with self.subTest(kind=kind):
                session = parse(
                    "[gpu] Queue (2) entered error state\n"
                    "[gpu]   info32: 7 (MMU fault)\n"
                    f"[gpu]   {kind} (info 0xDEADBEEF)\n"
                    "[gpu]   Address: 0x12345678\n"
                    "[gpu]   Access type: Write\n"
                    "[gpu]   SM 1: global_esr 0xDEADBEEF pc 0xDEADBEEF\n"
                    "[gpu]   info32: 7 (sdmc:/private/file)\n"
                    "[gpu]   [0000:ABC] = 0x12345678 (private)\n"
                )
                gpu = session["gpu"]
                self.assertTrue(gpu["queue_fault"])
                self.assertEqual(gpu["notification"], "MMU fault")
                self.assertEqual(gpu["error"], kind)
                self.assertEqual(
                    gpu.get("access"), "Write" if kind == "GPU page fault" else None
                )
                for secret in ("DEADBEEF", "12345678", "private", "sdmc:"):
                    self.assertNotIn(secret, json.dumps(session))
        self.assertFalse(parse("[gpu]   SM error state: clear on all 2 SMs\n")["gpu"])

    def test_old_reports_keep_working(self):
        self.assertEqual(session_report.graphics_fields({}, "en"), [])
        self.assertEqual(session_report.graphics_fields({}, "es"), [])

    def test_bilingual_diagnosis_in_html(self):
        with tempfile.TemporaryDirectory() as name:
            folder = Path(name)
            source = folder / "test.log"
            source.write_text(
                _HEADER
                + _PREP
                + "[prep] continued ready=2 failed=0 remaining=3 elapsed_ms=384\n"
                + hitch(776, 920, 722.6, 48)
                + "[gpu]   GPU timeout\n"
                + _QUEUE
                + _ABORT,
                encoding="utf-8",
            )
            report = session_report.analyze(
                source, folder / "reports", lambda _: None, lambda: False
            )
            es = (
                ES["gpu_queue"],
                ES["interrupted_frame_854"],
                ES["gpu_wait_duration"],
                ES["frame_776"],
                ES["gpu_wait_timeout"],
                ES["twelve_cached"],
                ES["three_pending"],
                ES["game_continued"],
                "384 ms",
            )
            en = (
                "GPU queue",
                "Aborted at frame 854",
                "722.6 ms of 920 ms",
                "frame 776",
                "GPU timeout",
                "12 cached",
                "3 remaining",
                "Game continued",
                "384 ms",
            )
            for text in es:
                self.assertIn(text, report.read_text(encoding="utf-8"))
            for lang, items in (("en", en), ("es", es)):
                html = presentation.make_report(report, lang).read_text(
                    encoding="utf-8"
                )
                for text in items:
                    self.assertIn(text, html)
                self.assertNotIn("repaired", html.lower())
                self.assertNotIn(ES["repaired"], html.lower())
