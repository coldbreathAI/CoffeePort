"""Regression cases for automatic compatibility checks and previously saved projects."""

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import pipeline, ports, report, review, tasks
from core.build import store
from core.presentation import (
    make_report,
    project_state,
    readable,
    short_progress,
    state_text,
)


class Automatic(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.output = Path(temp.name)
        self.project = (
            self.output / "Proyectos" / "0005000011111111-v0-abcd12345678-port02"
        )
        self.project.mkdir(parents=True)
        self.data = {
            "title": "Example",
            "kind": "base",
            "title_id": "0005000011111111",
            "version": 0,
            "files": 1,
            "bytes": 42,
            "translation": {"arm64": True, "functions": 100},
            "modules": [
                {
                    "name": "test.rpx",
                    "sha256": "a" * 64,
                    "imports": {"snd_core.rpl": ["foo"]},
                }
            ],
        }

    def test_existing_results_are_readable_without_manual_file(self):
        self.data["port"] = {
            "status": "pending",
            "message": "Falta un perfil para esta edición. Se conserva el trabajo realizado en el proyecto.",
        }
        path = pipeline.publish(self.project, self.data)
        self.assertEqual(project_state(self.data, self.project), "unsupported_edition")
        for lang in ("en", "es"):
            msg = make_report(path, lang).read_text("utf-8")
            self.assertIn(state_text("unsupported_edition", lang), msg)
            self.assertIn(readable(report.UNSUPPORTED_MESSAGE, lang), msg)
            self.assertNotRegex(msg.lower(), "perfil|profile|nxprofile")
            self.assertNotIn(".zip", msg.lower())
        self.assertNotIn("perfil", path.read_text("utf-8").lower())

    def test_cancelled_and_incomplete_inputs_are_distinct(self):
        self.data["port"] = {"status": "pending", "message": "Proceso cancelado."}
        self.assertEqual(project_state(self.data, self.project), "pending")
        for kind, state in [("dlc", "dlc"), ("update", "update"), ("module", "module")]:
            self.data["kind"] = kind
            self.assertEqual(project_state(self.data, self.project), state)

    def test_missing_engine_is_installation_error(self):
        with patch.object(ports, "KITS", self.project):
            with self.assertRaisesRegex(ValueError, "Reinstala CoffeePort"):
                ports.find_profile(self.data, self.data["modules"][0])
            self.assertEqual(list(review.screen_games(self.output)), [])
            with (
                patch.object(tasks.portable, "verify"),
                self.assertRaisesRegex(ValueError, "Reinstala CoffeePort"),
            ):
                tasks.run_task(None, self.output, "tools", print, lambda: False)

    def test_view_list_requires_local_match_including_edition(self):
        spec = {
            "folder": "Demo",
            "rpx": "test.rpx",
            "sha256": "a" * 64,
            "version": 0,
            "title_id": self.data["title_id"],
            "layouts": ["tv"],
        }
        with patch.object(review, "profiles", return_value=[(self.project, spec)]):
            self.assertEqual(list(review.screen_games(self.output)), [])
            self.data["version"] = 1
            store(self.project / "manifest.json", self.data)
            self.assertEqual(list(review.screen_games(self.output)), [])
            self.data["version"] = 0
            store(self.project / "manifest.json", self.data)
            self.assertEqual(
                list(review.screen_games(self.output)), [("Example", "Demo")]
            )

    def test_no_profile_prompt_on_partial_title(self):
        for lang in ("en", "es"):
            notice = short_progress("Solo análisis · Edición aún no compatible.", lang)
            self.assertNotRegex(notice.lower(), "perfil|profile")
            self.assertIn("only" if lang == "en" else "análisis", notice)
        self.data["port"] = ports.diagnose(
            self.project, self.data, self.data["modules"][0]
        )
        self.assertEqual(project_state(self.data, self.project), "missing_imports")
        self.assertEqual(self.data["port"]["missing_imports"], ["imp_snd_core_foo"])
        self.assertNotRegex(self.data["port"]["message"].lower(), "perfil|profile")
        self.assertIn(
            "snd_core", (self.project / "Diagnostico-port.json").read_text("utf-8")
        )
