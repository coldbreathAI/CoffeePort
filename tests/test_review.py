import hashlib
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from core import pipeline, ports, review, tasks
from core.build import digest, store

PROFILE = "Demo EUR v0"
LEGACY = "Dec 15 2026 02:59:21"
HEAD = f"[nexo] {PROFILE}, build {LEGACY}\n"
BRANCH = (
    "FATAL: indirect branch to unknown address 02836388 (lr=02836334 ctr=02836388)\n"
)
LIGHT = "[dk] unsupported CPU GX2CopySurface format layout (0x823 -> 0x823)\n"


class CheckRepair(unittest.TestCase):
    def test_bad_kit_does_not_break_settings_or_pass_verification(self):
        manifest = self.kit / "runtime.json"
        with patch.object(tasks.portable, "verify"):
            for bad in ("{", "[]", '{"format":1,"log_profile":"bad"}', None):
                if bad is None:
                    manifest.unlink()
                else:
                    manifest.write_text(bad, encoding="utf-8")
                self.assertEqual(list(review.profiles()), [])
                with self.assertRaisesRegex(ValueError, "motor"):
                    tasks.run_task(None, self.out, "tools", print, lambda: False)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out = self.root / "backup root"
        self.logs = self.root / "logs"
        self.logs.mkdir()
        self.folder = self.out / "Proyectos" / "000500001014B800-v0-45b87ec6532d-port02"
        self.folder.mkdir(parents=True)
        self.game = self.out / "Datos/game"
        (self.game / "code").mkdir(parents=True)
        (self.game / "content").mkdir()
        (self.game / "code/main.rpx").write_bytes(b"demo")
        self.level = self.game / "content/level"
        self.level.write_bytes(b"unchanged")
        h = digest(self.game / "code/main.rpx")
        self.spec = {
            "name": "Demo",
            "rpx": "main.rpx",
            "title_id": "000500001014B800",
            "format": 1,
            "version": 0,
            "release": "0.1.3",
            "sha256": h,
            "folder": "Demo",
            "title": "Demo",
            "hooks": [],
            "files": {},
            "layouts": ["tv", "pip", "gamepad", "split"],
            "legacy_builds": [LEGACY],
            "log_profile": PROFILE,
            "repairs": [
                {
                    "id": "branch_4136",
                    "branch": "02836388",
                    "lr": "02836334",
                    "fixed": "0.1.1",
                },
                {"id": "light_map", "format": "0x823", "fixed": "0.1.2"},
            ],
        }
        self.kit = self.root / "kits/demo"
        self.kit.mkdir(parents=True)
        (self.kit / "test.txt").write_bytes(b"fixture")
        self.spec["files"]["test.txt"] = digest(self.kit / "test.txt")
        store(self.kit / "runtime.json", self.spec)
        identity = digest(self.kit / "runtime.json")
        self.kit = self.kit.rename(self.kit.with_name(identity))
        allow = patch.object(ports, "ALLOWED", {identity})
        allow.start()
        self.addCleanup(allow.stop)
        p = patch.object(ports, "KITS", self.kit.parent)
        p.start()
        self.addCleanup(p.stop)
        self.data = {
            "title": "Test",
            "modules": [{"name": "main.rpx", "sha256": h}],
            "kind": "base",
            "version": 0,
            "title_id": self.spec["title_id"],
            "bytes": 20,
            "data_path": "../../Datos/game",
            "files_sha256": pipeline.verify_files(
                self.game, self.folder, lambda s: None, lambda: False
            ),
        }
        store(self.folder / "manifest.json", self.data)
        self.old = self.logs / "one.log"
        self.old.write_text(HEAD + BRANCH + LIGHT, encoding="utf-8")
        self.new = self.logs / "two.log"
        self.latest = f"[nexo] {PROFILE}, Nexo 0.1.3, build later\n"

    def runlog(self, path=None, mode="repair", game=None):
        [res] = tasks.run_task(
            path or self.logs, self.out, mode, lambda s: None, lambda: False, game=game
        )
        return res

    def fake_zip(self):
        root = self.folder / "Switch2"
        root.mkdir()
        app = b"private executable"
        patchfile = root / "Demo-Switch2-0.1.3-actualizacion.zip"
        with zipfile.ZipFile(patchfile, "x") as z:
            z.writestr("LEEME.txt", "Update")
            z.writestr("switch/CoffeePort/games/Demo/Demo.nro", app)
        backup = root / "Demo-Switch2-0.1.3-completo-privado.zip"
        backup.write_bytes(b"verified test backup")
        store(
            root / "compilacion.json",
            {
                "signature": {
                    "kit": digest(self.kit / "runtime.json"),
                    "sd_prefix": "switch/CoffeePort/games/Demo/",
                },
                "release": "0.1.3",
                "update": patchfile.name,
                "update_sha256": digest(patchfile),
                "nro_sha256": hashlib.sha256(app).hexdigest(),
                "full": backup.name,
                "full_sha256": digest(backup),
            },
        )
        return backup, patchfile

    def test_group_before_repair(self):
        self.new.write_text(self.latest + BRANCH)
        with patch.object(pipeline, "process") as build:
            res = self.runlog((self.old, self.new))
            self.assertEqual(res["checks"][0]["status"], "regression")
            build.assert_not_called()

    def test_current_engine_and_legacy_log(self):
        self.new.write_text(f"[coffeeport] {PROFILE}, CoffeePort 0.1.3, build later\n" + BRANCH)
        with patch.object(pipeline, "process") as build:
            res = self.runlog((self.old, self.new))
            self.assertEqual(res["checks"][0]["status"], "regression")
            build.assert_not_called()

    def test_exit_and_incomplete_sessions(self):
        self.new.write_text(self.latest + "[dk] 60.0 fps; audio gaps 0 ms\n")
        self.assertEqual(self.runlog(mode="logs")["checks"][0]["status"], "available")
        self.new.write_text(
            self.latest
            + "[dk] 60.0 fps; audio gaps 0 ms\n" * 4
            + "[nexo] fin del hilo principal\n"
        )
        self.assertEqual(self.runlog()["checks"][0]["status"], "observed")

    def test_unknown_title(self):
        self.old.write_text(HEAD.replace("EUR", "USA") + BRANCH)
        self.assertEqual(self.runlog()["checks"][0]["status"], "unsupported")

    def test_unknown_build(self):
        self.old.write_text(HEAD.replace(LEGACY, "unrecognized") + BRANCH)
        self.assertEqual(self.runlog()["checks"][0]["status"], "unknown")

    def test_nonmatching_callsite(self):
        self.old.write_text(HEAD + BRANCH.replace("02836334", "02830123"))
        self.assertEqual(self.runlog()["checks"][0]["status"], "unknown")

    def test_verify_update_without_full_archive(self):
        full, update = self.fake_zip()
        full.unlink()
        with patch.object(pipeline, "process") as build:
            res = self.runlog()["checks"][0]
            self.assertEqual(res["status"], "verified")
            self.assertEqual(res["update"], str(update))
            build.assert_not_called()

    def test_missing_game_data_requires_full_not_update(self):
        full, _ = self.fake_zip()
        self.old.write_text(
            self.latest + "FATAL: Nexo: falta game/code/red-pro2.rpx o game/content\n",
            encoding="utf-8",
        )
        res = self.runlog()["checks"][0]
        self.assertEqual(res["full"], str(full))
        self.assertNotIn("update", res)

    def test_no_retry_loop(self):
        with (
            patch.object(
                pipeline,
                "process",
                side_effect=RuntimeError("La conversión guardada en test ha cambiado"),
            ) as p,
            self.assertRaises(RuntimeError),
        ):
            tasks.run_task(self.game, self.out, "port", lambda s: None, lambda: False)
        self.assertEqual(p.call_count, 2)
        self.assertTrue(p.call_args.kwargs["revision"])

    def test_cancelled_and_unknown_errors_never_rebuild(self):
        for error in (InterruptedError(), RuntimeError("Other error")):
            with (
                patch.object(pipeline, "process", side_effect=error) as p,
                self.assertRaises(type(error)),
            ):
                tasks.run_task(
                    self.game, self.out, "port", lambda s: None, lambda: False
                )
            p.assert_called_once()

    def test_incomplete_game_backup(self):
        full, update = self.fake_zip()
        self.level.write_bytes(b"damaged")
        update.write_bytes(b"damaged")
        with patch.object(pipeline, "process", return_value=[]) as build:
            self.assertEqual(self.runlog()["checks"][0]["status"], "needs_source")
            self.assertEqual(build.call_args.args[0], full)
        full.write_bytes(b"unknown")
        self.assertEqual(
            list(review.saved_sources(self.out, self.spec, lambda: False)), []
        )

    def test_fallback_source_if_first_rebuild_failed(self):
        full, update = self.fake_zip()
        update.write_bytes(b"bad")
        with patch.object(
            pipeline, "process", side_effect=[RuntimeError("broken"), []]
        ) as build:
            self.runlog()
            self.assertEqual(build.call_count, 2)
            self.assertEqual(build.call_args.args[0], full)
            self.assertNotEqual(
                build.call_args_list[0].kwargs["revision"],
                build.call_args_list[1].kwargs["revision"],
            )

    def test_report_after_disconnect(self):
        res = self.runlog(mode="logs")
        self.old.unlink()
        with patch.object(pipeline, "process", return_value=[]) as build:
            self.runlog(res["path"], game=self.game)
            self.assertEqual(build.call_args.kwargs["expected"], self.spec["sha256"])

    def test_broken_metadata(self):
        store(self.folder / "manifest.json", {"title": "broken", "modules": [True]})
        self.assertFalse(list(review.projects(self.out)))

    def test_cancel_before_backup(self):
        with self.assertRaises(InterruptedError):
            list(review.saved_sources(self.out, self.spec, lambda: True))

    def test_screen_pack_is_independent(self):
        for k in ("tv", "gamepad", "pip", "split"):
            f = review.screen_pack(self.out, "Demo", k)
            self.assertEqual(f, review.screen_pack(self.out, "Demo", k))
            with zipfile.ZipFile(f) as z:
                self.assertEqual(z.namelist(), ["switch/CoffeePort/games/Demo/coffeeport-screen.ini"])
                self.assertEqual(z.read(z.namelist()[0]), f"layout={k}\n".encode())
        with self.assertRaises(ValueError):
            review.screen_pack(self.out, "Demo", "no-such-mode")

    def test_rebuild_keeps_broken_extraction(self):
        source = self.root / "source.zip"
        with zipfile.ZipFile(source, "w") as z:
            z.writestr("game/file", "preserve")
        data, _ = pipeline.convert(
            "ZIP", source, self.out, lambda s: None, lambda: False
        )
        (data / "game/file").write_bytes(b"broken")
        other, _ = pipeline.convert(
            "ZIP", source, self.out, lambda s: None, lambda: False, "a" * 12
        )
        self.assertEqual((other / "game/file").read_bytes(), b"preserve")
        self.assertEqual((data / "game/file").read_bytes(), b"broken")
