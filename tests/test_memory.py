"""Exercise the same on-disk workflow as the Windows app in isolated folders."""

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import memory, pipeline, review, tasks
from core.build import read, store
from tests.spanish import ES

PROFILE = "Test EUR v0"
SHA = "c" * 64
SPEC = {
    "log_profile": PROFILE,
    "release": "0.1.4",
    "sha256": SHA,
    "repairs": [
        {
            "id": "light_map",
            "fixed": "0.1.2",
            "format": "0x823",
            "labels": ["Lighting", ES["lighting"]],
        }
    ],
}
HEADER = f"[nexo] {PROFILE}, Nexo 0.1.4, build QA\n"
FORMAT = "[dk] unsupported GX2 surface format 0x823\n"
END = "[game] exit(0)\n"
OLD = HEADER.replace("0.1.4", "0.1.1") + FORMAT + END
NEW = HEADER + FORMAT + END
CLEAN = HEADER + "[dk] 30.0 fps\n" * 3 + END


class JournalTest(unittest.TestCase):
    def test_build_recheck_requires_the_actual_missing_services(self):
        project = self.out / "Proyectos" / "0005000011111111-v0-0123456789ab-port02"
        project.mkdir(parents=True)
        game = {
            "title": "Test",
            "title_id": "0005000011111111",
            "version": 0,
            "kind": "base",
            "bytes": 12,
            "modules": [{"name": "launch.rpx", "sha256": SHA}],
            "port": {
                "status": "pending",
                "issue": "missing_imports",
                "missing_imports": ["imp_test_service"],
            },
        }
        store(project / "manifest.json", game)
        engine = {"type": "automatic", "exports": ["imp_test_service_extra"]}
        with patch.object(
            review.ports, "find_profile", return_value=(self.root, engine)
        ):
            self.assertEqual(
                next(iter(memory.build_cases(self.out)))["category"], "blocked_build"
            )
            engine["exports"] = ["imp_test_service"]
            self.assertEqual(
                next(iter(memory.build_cases(self.out)))["category"], "retry_build"
            )
            game["port"]["status"] = "ready"
            store(project / "manifest.json", game)
            self.assertEqual(list(memory.build_cases(self.out)), [])

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / "output"
        self.spec = dict(SPEC)
        env = patch.object(
            review,
            "library_engines",
            side_effect=lambda _: iter([(self.root, self.spec)]),
        )
        env.start()
        self.addCleanup(env.stop)

    def check(self, log, name="a.log", mode="logs", root=None):
        path = self.root / name
        path.write_text(log, encoding="utf-8")
        [item] = tasks.run_task(
            path, root or self.out, mode, lambda _: None, lambda: False, "es"
        )
        self.last = item["path"]
        return item["checks"][0]

    def test_separate_imports_cannot_reapply_a_failed_fix(self):
        self.assertEqual(self.check(NEW)["status"], "regression")
        with (
            patch.object(pipeline, "process") as build,
            patch.object(review.ports, "verify_kit") as verify,
        ):
            result = self.check(OLD, mode="repair")
            self.assertEqual(result["status"], "regression")
            self.assertEqual(result["repeated"], ["light_map"])
            self.assertEqual(result["history"]["sessions"], 1)
            build.assert_not_called()
            verify.assert_not_called()
        self.assertEqual(
            [x["category"] for x in memory.Journal(self.out).cases(self.out)],
            ["repeated"],
        )

    def test_prior_pin_survives_reopening_a_log_with_another_executable(self):
        self.check(OLD)
        self.spec["sha256"] = "d" * 64
        self.assertEqual(self.check(OLD)["status"], "unsupported")
        self.assertEqual(self.check(OLD, "renamed.log")["status"], "unsupported")
        self.spec["sha256"] = SHA
        self.assertEqual(self.check(OLD)["status"], "available")

    def test_same_file_different_names_count_once(self):
        self.check(OLD)
        self.assertEqual(
            self.check(OLD, "renamed.log")["history"].get("sessions", 0), 0
        )
        journal = memory.Journal(self.out)
        self.assertEqual(journal.summary(self.spec)["sessions"], 1)
        self.assertEqual(len(journal.cases(self.out)), 1)
        self.assertEqual(self.check(CLEAN)["status"], "observed")
        self.assertEqual(
            memory.Journal(self.out).cases(self.out)[0]["category"], "observed"
        )
        self.assertEqual(self.check(HEADER + END)["status"], "clear")

    def test_no_transfer_to_another_rpx_or_workspace(self):
        self.check(NEW)
        self.assertEqual(
            self.check(OLD, root=self.root / "separate")["status"], "available"
        )
        self.spec["sha256"] = "d" * 64
        self.assertEqual(self.check(OLD)["status"], "available")
        self.assertEqual(self.check(CLEAN)["history"]["sessions"], 1)

    def test_new_engine_reclassifies_unresolved_report_without_reimport(self):
        self.spec["repairs"] = []
        self.assertEqual(self.check(OLD)["status"], "unknown")
        previous = self.last.with_name("Revision.json").read_bytes()
        self.assertEqual(
            memory.Journal(self.out).cases(self.out)[0]["category"], "unknown"
        )
        self.spec = dict(SPEC)
        journal = memory.Journal(self.out)
        self.assertEqual(journal.cases(self.out)[0]["category"], "available")
        self.assertEqual(journal.summary(self.spec)["matched"], ["light_map"])
        self.assertEqual(self.last.with_name("Revision.json").read_bytes(), previous)
        self.assertEqual(self.check(CLEAN)["status"], "observed")

    def test_gpu_and_shaders_remain_separate(self):
        s = (
            HEADER
            + "[gpu] Queue (12) entered error state\n[prep] invalid embedded shader list ignored\n"
            + END
        )
        self.assertEqual(self.check(s)["status"], "unknown")
        journal = memory.Journal(self.out)
        self.assertEqual(
            {r["category"] for r in journal.cases(self.out)}, {"gpu", "prep"}
        )
        self.assertEqual(journal.summary(self.spec)["matched"], [])

    def test_corrupt_history_is_not_used_to_trigger_a_fix(self):
        self.check(NEW)
        path = self.last.with_name("sesion.json")
        data = read(path)
        data["sessions"][0]["sha256"] = "f" * 64
        store(path, data)
        result = self.check(CLEAN)
        self.assertTrue(result["partial_history"])
        self.assertFalse(result["history"]["repeated"])
        self.assertEqual(result["status"], "clear")

    def test_new_branch_rule_requires_exact_executable_and_source_release(self):
        branch = (
            HEADER.replace("0.1.4", "0.1.1")
            + "FATAL: indirect branch to unknown address 12345678 (lr=87654321 ctr=12345678)\n"
        )
        rule = {
            "id": "future",
            "fixed": "0.1.3",
            "branch": "12345678",
            "lr": "87654321",
        }
        self.spec.update(type="automatic", repairs=[rule])
        self.assertEqual(self.check(branch)["status"], "unknown")
        rule["rpx_sha256"] = "1" * 64
        self.assertEqual(self.check(branch)["status"], "unknown")
        rule.update(rpx_sha256=SHA, affected=["0.1.0"])
        self.assertEqual(self.check(branch)["status"], "unknown")
        rule["affected"] = ["0.1.1"]
        self.assertEqual(self.check(branch)["status"], "available")
