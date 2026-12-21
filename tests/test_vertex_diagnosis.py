"""Reproduce the exact command fault without retaining console data."""

import io
import json
import unittest

from core import knowledge, memory, review, session_report
from tests.spanish import ES

_PROFILE = "Wii U 0005000011111111 v0"
_METHOD = "[gpu]   GPU method error (irq 0x00100000)\n"
_MARK = "[gpu]   [c797:184] = 0x200205f2 (VertexArraySize[2])\n"
_FAULT = (
    "[gpu] Queue (0) entered error state\n"
    "[gpu]   info32: 13 (graphics exception)\n"
    + _METHOD
    + _MARK
    + "[gpu]   Unknown data: 0x12345678; 0x0000\n"
    "FATAL: [dk] the deko3d queue is in an error state (a GPU fault) before draws of frame 921; deko3d messages 0\n"
    '[crash] abort() called in thread "GX2 render", frame 920\n'
)


def parse(log, version="0.4.5"):
    data = (f"[nexo] {_PROFILE}, Nexo {version}, build Test\n" + log).encode()
    return session_report._parse(io.BytesIO(data), "test.log", len(data), lambda: False)


def spec(auto=True):
    fixed, affected = ("0.4.7", "0.4.5") if auto else ("0.1.5", "0.1.4")
    return {
        "log_profile": _PROFILE,
        "release": fixed,
        "type": "automatic" if auto else "integrated",
        "repairs": [
            {
                "id": "vertex_commands",
                "fixed": fixed,
                "affected": [affected],
                "gpu": "vertex_size_index_header",
            }
        ],
    }


class VertexDiagnosis(unittest.TestCase):
    def test_exact_fault_and_repeat_for_both_engines(self):
        for auto in (True, False):
            kit = spec(auto)
            old = kit["repairs"][0]["affected"][0]
            session = parse(_FAULT, old)
            check = review.inspect_sessions([session], kit)
            self.assertEqual(check["status"], "available")
            self.assertEqual(check["fixes"], ["vertex_commands"])
            self.assertEqual(check["other"], 0)
            self.assertEqual(
                memory._issues(session, check), [("available", "vertex_commands")]
            )
            repeated = parse(_FAULT, kit["release"])
            check = review.inspect_sessions([repeated], kit)
            self.assertEqual(check["status"], "regression")
            self.assertEqual(check["repeated"], ["vertex_commands"])
            self.assertEqual(
                memory._issues(repeated, check), [("repeated", "vertex_commands")]
            )
            for value in ("0x200205f2", "c797:184", "0x12345678", "0x00100000"):
                self.assertNotIn(value, json.dumps(session))

    def test_reject_partial_unrelated_or_ambiguous_faults(self):
        for text in (
            _FAULT.replace(_METHOD, ""),
            _FAULT.replace(_MARK, ""),
            _FAULT.replace("0x200205f2", "0x200205f3"),
            _FAULT.replace("c797:184", "c797:186"),
            _FAULT.replace("VertexArraySize[2]", "VertexArraySize[3]"),
            _FAULT.replace(
                _METHOD, _METHOD + "[gpu]  message from a different method\n"
            ),
            _FAULT.replace(_METHOD, _METHOD + "[gpu]  GPU page fault\n"),
            _FAULT.replace("graphics exception", "MMU fault"),
            _FAULT.replace("graphics exception", "unknown exception"),
            _FAULT.replace("GX2 render", "guest"),
            _FAULT.replace("frame 920", "frame 25"),
            _FAULT.split("FATAL")[0],
            _METHOD
            + _MARK
            + '[crash] abort() called in thread "GX2 render", frame 920\n',
            _FAULT + "[gpu]  GPU timeout\n",
            "[gpu]  GPU timeout\n" + _FAULT,
            _FAULT + "FATAL: another failure\n",
        ):
            with self.subTest(text=text):
                result = review.inspect_sessions([parse(text)], spec())
                self.assertEqual(result["status"], "unknown")
                self.assertFalse(result["fixes"])
                self.assertGreater(result["other"], 0)

    def test_release_and_rule_are_both_required(self):
        for v in ("0.1.4", "0.4.3", "0.4.6", "0.4.5-dev", "0.4.5.0"):
            result = review.inspect_sessions([parse(_FAULT, v)], spec())
            self.assertEqual(result["status"], "unknown")
        for update in (
            {"id": "other"},
            {"gpu": "other"},
            {"affected": ["0.4.3", "0.4.5"]},
            {"fixed": "0.4.6"},
        ):
            kit = spec()
            kit["repairs"][0].update(update)
            self.assertFalse(knowledge.valid_vertex_rule(kit["repairs"][0], "auto"))
            self.assertEqual(
                review.inspect_sessions([parse(_FAULT)], kit)["status"], "unknown"
            )
        self.assertEqual(
            review.inspect_sessions([parse(_FAULT)], dict(spec(), release="0.4.5"))[
                "status"
            ],
            "unknown",
        )

    def test_shader_job_counter_and_use_have_separate_units(self):
        session = parse(
            "[prep] cached=21 known_pending=3 embedded=12 new=8\n"
            "[prep] done ready=11 failed=0 remaining=0 elapsed_ms=923\n"
            "[prep] compile jobs=10 worker_ms=1418 elapsed_ms=910\n"
            "[prep] usage new_vs=1 new_ps=2 cached_vs=5 cached_ps=6\n"
            "[prep] usage new_vs=2 new_ps=3 cached_vs=6 cached_ps=7\n"
        )
        prep = session["shader_prep"]
        self.assertEqual(
            (prep["new_vs"], prep["new_ps"], prep["cached_vs"], prep["cached_ps"]),
            (2, 3, 6, 7),
        )
        self.assertEqual(
            (
                prep["compile_jobs"],
                prep["worker_ms"],
                prep["compile_elapsed_ms"],
                prep["elapsed_ms"],
            ),
            (10, 1418, 910, 923),
        )
        for language, words in (
            ("en", ("worker", "wall", "2 vertex", "7 pixel")),
            ("es", (ES["cumulative"], "real", ES["two_vertex"], ES["seven_pixel"])),
        ):
            text = str(session_report.graphics_fields(session, language))
            for word in (*words, "1418 ms", "910 ms", "923 ms"):
                self.assertIn(word, text)
        invalid = parse(
            "[prep] compile jobs=20 worker_ms=10 elapsed_ms=0 noise\n"
            "[prep] usage new_vs=1 new_ps=2 cached_vs=5 cached_ps=-1\n"
        )
        self.assertEqual(invalid["shader_prep"], {})

    def test_partial_scan_keeps_a_warning_and_usage_falls_back_to_latest_totals(self):
        error = (
            "[prep] usage new_vs=1 new_ps=2 cached_vs=5 cached_ps=6\n"
            "[prep] exact matches used VS=7 PS=10\n"
            "[files] entry 30 unreadable\n"
            "[files] entry 48 changed or incomplete\n"
        )
        session = parse(error, "0.4.7")
        self.assertEqual(session["file_check"], {"errors": 2, "partial": True})
        state = review.inspect_sessions([session], spec())
        self.assertEqual(memory._issues(session, state), [("files", "")])
        text = str(session_report.graphics_fields(session, "en"))
        self.assertIn("A file check failed", text)
        self.assertIn("7 vertex · 10 pixel", text)
        self.assertNotIn("New shaders used", text)
        summary = "[files] mode=warm read=52 planned=52 bytes=1024 kept=1 ram=256 errors=9 skipped=0 elapsed_ms=89\n"
        complete = parse(error + summary, "0.4.7")["file_check"]
        self.assertEqual(complete["errors"], 9)
        self.assertNotIn("partial", complete)

    def test_file_read_errors_are_a_warning_not_an_install_or_clean_exit(self):
        error = "[files] mode=full read=120 planned=120 bytes=9543 kept=5 ram=1024 errors=2 skipped=0 elapsed_ms=47\n"
        exit_log = "[dk] 30.0 fps\n" * 3 + "[game] exit(0)\n"
        clean = parse(error.replace("errors=2", "errors=0") + exit_log, "0.4.7")
        self.assertTrue(review.inspect_sessions([clean], spec())["followup"])
        session = parse(
            error + error.replace("errors=2", "errors=0") + exit_log, "0.4.7"
        )
        self.assertEqual(session["file_check"]["errors"], 2)
        state = review.inspect_sessions([session], spec())
        self.assertEqual(state["status"], "unknown")
        self.assertEqual(state["other"], 1)
        self.assertFalse(state.get("full_install"))
        self.assertFalse(state["fixes"])
        self.assertFalse(state["followup"])
        self.assertEqual(memory._issues(session, state), [("files", "")])
        self.assertNotEqual(
            review.inspect_sessions([parse(_FAULT), session], spec())["status"],
            "observed",
        )
        for language, words in (
            ("en", ("Game data warning", "Full scan")),
            ("es", (ES["game_data_warning"], ES["full_read"])),
        ):
            text = str(session_report.graphics_fields(session, language))
            for word in (*words, "120/120", "9543 bytes", "47 ms", "5 · 1024 bytes"):
                self.assertIn(word, text)

    def test_warm_and_skipped_file_reads_do_not_count_as_errors(self):
        log = "[files] mode=warm read=8 planned=60 bytes=6453 kept=7 ram=6000 errors=0 skipped=1 elapsed_ms=33\n"
        session = parse(log + "[game] exit(0)\n", "0.4.7")
        self.assertEqual(
            session["file_check"],
            {
                "mode": "warm",
                "read": 8,
                "planned": 60,
                "bytes": 6453,
                "kept": 7,
                "ram": 6000,
                "errors": 0,
                "skipped": 1,
                "elapsed_ms": 33,
            },
        )
        self.assertEqual(review.inspect_sessions([session], spec())["status"], "clear")
        for language, words in (
            ("en", ("Warm start", "skipped the rest")),
            ("es", (ES["warm_start"], ES["remainder_omitted"])),
        ):
            text = str(session_report.graphics_fields(session, language))
            for word in (*words, "8/60", "6453 bytes", "33 ms", "7 · 6000 bytes"):
                self.assertIn(word, text)
        for token, bad in (
            ("warm", "partial"),
            ("skipped=1", "skipped=2"),
            ("read=8", "read=-4"),
            ("bytes=6453", "bytes=" + "1" * 21),
        ):
            self.assertEqual(parse(log.replace(token, bad))["file_check"], {})
