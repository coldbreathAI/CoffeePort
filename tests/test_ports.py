import json
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

import nexo
from core import identity, pipeline, ports, review
from core.build import digest, read, store

if __package__:
    from .spanish import ES
    from .test_pipeline import demo, fixture
else:
    from spanish import ES
    from test_pipeline import demo, fixture


class TestPort(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.dest = self.root / "Project with Ω"
        self.dest.mkdir()
        self.kit = self.root / "kits" / "profile"
        self.kit.mkdir(parents=True)
        self.game = self.root / "input"
        for name, value in [
            ("code/main.rpx", demo()),
            ("meta/iconTex.tga", b"icon"),
            ("content/one", b"data"),
        ]:
            p = self.game / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(value)
        self.sha = digest(self.game / "code/main.rpx")
        self.module = {
            "name": "main.rpx",
            "sha256": self.sha,
            "imports": {"vpad.rpl": ["VPADRead"], "gx2": ["GX2Draw"]},
        }
        self.spec = {
            "format": 1,
            "name": "Example",
            "title_id": "00050000DEADBEEF",
            "version": 0,
            "sha256": self.sha,
            "rpx": "main.rpx",
            "folder": "Game",
            "title": "Game",
            "release": "0.1.0",
            "hooks": [],
            "functions": 1,
            "imports": 0,
            "files": {},
        }
        for name in ("ACTUALIZAR.txt", "LEEME.txt"):
            (self.kit / name).write_text(name, encoding="utf-8")
            self.spec["files"][name] = digest(self.kit / name)
        store(self.kit / "runtime.json", self.spec)
        identity = digest(self.kit / "runtime.json")
        self.kit = self.kit.rename(self.kit.with_name(identity))
        allow = patch.object(ports, "ALLOWED", {identity})
        allow.start()
        self.addCleanup(allow.stop)
        self.data = {
            "kind": "base",
            "title_id": self.spec["title_id"],
            "version": 0,
            "modules": [self.module],
            "bytes": 1000,
            "files_sha256": pipeline.verify_files(
                self.game, self.dest, lambda t: None, lambda: False
            ),
            "translation": {
                "arm64": True,
                "functions": 1,
                "library_sha256": "7" * 64,
                "sha256": self.sha,
            },
        }
        kits = patch.object(ports, "KITS", self.kit.parent)
        kits.start()
        self.addCleanup(kits.stop)

    def test_exact_identity(self):
        self.assertEqual(
            ports.find_profile(self.data, self.module), (self.kit, self.spec)
        )
        for key, value in (
            ("kind", "dlc"),
            ("kind", "update"),
            ("version", 1),
            ("title_id", "00050000CAFEBABE"),
        ):
            self.assertIsNone(
                ports.find_profile({**self.data, key: value}, self.module)
            )
        for key, value in (("name", "second.rpx"), ("sha256", "1" * 64)):
            self.assertIsNone(
                ports.find_profile(self.data, {**self.module, key: value})
            )
        self.assertIsNone(ports.find_profile(self.data, None))

    def test_profile_incomplete(self):
        ports.verify_kit(self.kit, self.spec)
        (self.kit / "LEEME.txt").write_bytes(b"x")
        with self.assertRaises(ValueError):
            ports.verify_kit(self.kit, self.spec)

    def test_diagnostics(self):
        r = ports.diagnose(self.dest, self.data, self.module)
        d = read(self.dest / r["diagnostic"])
        self.assertEqual(d["executable"]["rpx"], "main.rpx")
        self.assertEqual(
            d["detected_import_groups"], {"gamepad": ["vpad"], "video": ["gx2"]}
        )
        self.assertEqual(r["status"], "pending")

    def test_reject_unsafe_paths(self):
        index = self.dest / "Archivos.sha256"
        for name in [
            "save/test",
            "content/../code/main.rpx",
            "/content/one",
            "content//one",
            "code\\one",
            "content/one:",
        ]:
            index.write_text(f"{self.sha}  {name}\n", encoding="utf-8")
            with self.subTest(name=name), self.assertRaises(ValueError):
                ports.inventory(index, self.game)

    def run_port(self):
        return ports.build_port(
            self.game, self.dest, self.data, self.module, lambda t: None, lambda: False
        )

    @staticmethod
    def fake_link(code, work, *args):
        for name in ("nexo.elf", "nexo.map", "Game.nro"):
            (work / name).write_bytes(b"test")
        return work / "Game.nro"

    def test_packages_and_repeat(self):
        with patch.object(ports, "link", side_effect=self.fake_link) as link:
            first = self.run_port()
            self.assertEqual(first, self.run_port())
            link.assert_called_once()
            self.assertEqual(first["status"], "ready")
            with zipfile.ZipFile(first["zip"]) as z:
                self.assertEqual(len(z.namelist()), 5)
                self.assertEqual(z.read("switch/CoffeePort/games/Game/game/content/one"), b"data")
                self.assertIsNone(z.testzip())
            with zipfile.ZipFile(first["update_zip"]) as z:
                self.assertEqual(
                    set(z.namelist()), {"LEEME.txt", "switch/CoffeePort/games/Game/Game.nro"}
                )
            Path(first["update_zip"]).write_bytes(b"changed")
            with self.assertRaises(RuntimeError):
                self.run_port()
            link.assert_called_once()

    def test_old_layout_forces_relink_and_preserves_backup(self):
        with patch.object(ports, "link", side_effect=self.fake_link) as link:
            result = self.run_port()
            receipt = self.dest / "Switch2/compilacion.json"
            old = read(receipt)
            # Simulate the original layout even with the same kit and code hashes.
            with zipfile.ZipFile(result["update_zip"], "w") as archive:
                archive.writestr("LEEME.txt", b"legacy")
                archive.writestr("switch/Game/Game.nro", b"test")
            old["update_sha256"] = digest(Path(result["update_zip"]))
            store(receipt, old)
            self.assertFalse(review.delivery(self.dest, self.kit, self.spec, {}, lambda: False))
            del old["signature"]["sd_prefix"]
            store(receipt, old)
            self.assertEqual(ports.previous_build(receipt.parent), old)
            updated = self.run_port()
            self.assertEqual(link.call_count, 2)
            with zipfile.ZipFile(updated["update_zip"]) as archive:
                self.assertEqual(archive.read("switch/CoffeePort/games/Game/Game.nro"), b"test")
            preserved = list(self.dest.glob("Switch2-anterior-*"))
            self.assertEqual(len(preserved), 1)
            self.assertEqual(digest(preserved[0] / old["update"]), old["update_sha256"])

    def test_port_identity_invalidates_packaging_only(self):
        release = self.spec["release"]
        with patch.object(ports, "link", side_effect=self.fake_link) as link:
            initial = self.run_port()
            self.assertEqual((initial["author"], initial["version"]), ("CoffeePort", release))
            self.assertEqual(initial["engine_release"], release)
            for number, (author, version) in enumerate((
                ("Zoë & 作者", "1.0"),
                ("Other author", "1.0"),
                ("Other author", "2.0-beta"),
            ), 2):
                with identity.port_identity(author, version):
                    result = self.run_port()
                    self.assertEqual(result, self.run_port())
                    self.assertEqual(link.call_count, number)
                    self.assertEqual((result["author"], result["version"]), (author, version))
                    self.assertEqual(result["engine_release"], release)
                    spec = link.call_args.args[3]
                    self.assertEqual(spec["release"], release)
                    self.assertEqual(spec["version"], 0)
                    self.assertEqual((spec["author"], spec["port_version"]), (author, version))
                    receipt = ports.previous_build(self.dest / "Switch2")
                    self.assertEqual(receipt["release"], release)
                    self.assertEqual(receipt["signature"]["identity"], identity.resolve(self.spec))
                    for key in ("zip", "update_zip"):
                        self.assertIn(f"-Switch2-{version}-", result[key])
                        with zipfile.ZipFile(result[key]) as z:
                            note = z.read("LEEME.txt").decode("utf-8")
                            self.assertIn(author, note)
                            self.assertIn(version, note)
                    self.assertEqual(
                        review.delivery(self.dest, self.kit, self.spec, {}, lambda: False),
                        {"update": result["update_zip"]},
                    )
                    self.assertEqual(
                        review.delivery(self.dest, self.kit, self.spec, {"full_install": True}, lambda: False),
                        {"full": result["zip"]},
                    )
                self.assertFalse(review.delivery(self.dest, self.kit, self.spec, {}, lambda: False))
            self.assertEqual(len(list(self.dest.glob("Switch2-anterior-*"))), 3)
            self.assertEqual(initial, self.run_port())

    def test_never_replace_unknown_output(self):
        d = self.dest / "Switch2"
        d.mkdir()
        p = d / "my document.txt"
        p.write_bytes(b"existing")
        with self.assertRaises(ValueError):
            self.run_port()
        self.assertEqual(p.read_bytes(), b"existing")

    def test_incomplete_title_stops_before_linking(self):
        self.spec["required_files"] = ["content/one", "content/two"]
        store(self.kit / "runtime.json", self.spec)
        identity = digest(self.kit / "runtime.json")
        self.kit = self.kit.rename(self.kit.with_name(identity))
        ports.ALLOWED.add(identity)
        with (
            patch.object(ports, "link") as link,
            self.assertRaisesRegex(ValueError, "content/two"),
        ):
            self.run_port()
        link.assert_not_called()

    def test_old_build_preserved(self):
        with patch.object(ports, "link", side_effect=self.fake_link):
            r = self.run_port()
            prev = Path(r["zip"]).read_bytes()
            self.data["translation"]["library_sha256"] = "6" * 64
            self.run_port()
            archives = list(self.dest.glob("Switch2-anterior-*"))
            self.assertEqual(len(archives), 1)
            self.assertEqual((archives[0] / Path(r["zip"]).name).read_bytes(), prev)

    def test_no_partial_packages(self):
        with (
            patch.object(ports, "link", side_effect=self.fake_link),
            patch.object(ports, "verify_zip", side_effect=InterruptedError),
            self.assertRaises(InterruptedError),
        ):
            self.run_port()
        self.assertFalse(any(self.dest.rglob("*.zip")))
        self.assertFalse((self.dest / "Switch2").exists())

    def test_unsupported_game_and_dlc(self):
        p = self.root / "second.wua"
        p.write_bytes(fixture())

        def fake_arm64(dest, tr, log, cancel):
            tr.update(arm64=True, pending_symbols=0)

        with (
            patch.object(pipeline, "arm64", side_effect=fake_arm64) as arm,
            patch.object(ports, "link") as link,
        ):
            files = pipeline.process(p, self.dest, "port", lambda t: None)
            self.assertEqual(len(files), 2)
            for report in files:
                data = read(report.with_name("manifest.json"))
                self.assertEqual(data["port"]["status"], "pending")
                self.assertTrue(report.with_name(data["port"]["diagnostic"]).is_file())
            arm.assert_called_once()
            link.assert_not_called()
            self.assertFalse(any(self.dest.rglob("*.zip")))
            self.assertIn("00050000DEADBEEF", read(self.dest / "Biblioteca.json"))

    def test_cancelled_status(self):
        p = self.root / "test.rpx"
        p.write_bytes(demo())
        with (
            patch.object(pipeline, "generate_c", side_effect=InterruptedError),
            self.assertRaises(InterruptedError),
        ):
            pipeline.process(p, self.dest, "port", lambda t: None)
        self.assertIn(
            ES["cancelled"], read(next(self.dest.rglob("manifest.json")))["port"]["message"]
        )

    def test_error_has_priority(self):
        reports = []
        for n, status in enumerate(("error", "pending")):
            d = self.dest / str(n)
            d.mkdir()
            (d / "manifest.json").write_text(
                json.dumps(
                    {
                        "port": {"status": status},
                        "kind": "base",
                        "title": "Test",
                        "files": 1,
                        "bytes": 50,
                        "version": 0,
                        "title_id": "000500001014B800",
                        "modules": [],
                    }
                ),
                encoding="utf-8",
            )
            reports.append(d / "Informe.html")
        for seq in [reports, reports[::-1]]:
            with (
                patch.object(pipeline, "process", return_value=seq),
                patch("sys.stdout", None),
            ):
                self.assertEqual(nexo.main(["first", "--mode", "port"]), 1)
