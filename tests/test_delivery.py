import errno
import os
import tempfile
import unittest
import zipfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from core import delivery
from core.build import digest, store


class TestDelivery(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.out = self.root / "Output with Ω"
        self.build = self.root / "cache" / "Project" / "Switch2"
        self.build.mkdir(parents=True)
        self.full = self.build / "sample-full.zip"
        self.update = self.build / "sample-update.zip"
        self.port = {
            "status": "ready",
            "zip": str(self.full),
            "update_zip": str(self.update),
            "version": "v1.0-beta",
        }
        self.data = {
            "title": "Sample:  Nº 2 / 新",
            "title_id": "00050000AABB1234",
            "port": self.port,
        }
        self.result = {
            "kind": "game",
            "path": self.build.parent / "Informe.html",
            "data": self.data,
        }
        self.folder = self.out / "Sample Nº 2 新"
        self.receipt = {}
        self.meta = self.build / "compilacion.json"
        for key, path in (("full", self.full), ("update", self.update)):
            with zipfile.ZipFile(path, "x") as z:
                z.writestr("switch/Demo/Demo.nro", b"fixture")
                if key == "full":
                    z.writestr("switch/Demo/game/content/file.bin", b"sample")
            self.receipt[key] = path.name
            self.receipt[key + "_sha256"] = digest(path)
        store(self.meta, self.receipt)

    def publish(self, stop=lambda: False):
        return delivery.publish(self.result, self.out, stop)

    def test_writable_absolute_new_resolved_path(self):
        self.assertEqual(delivery.writable(self.out), self.out)
        self.assertFalse(list(self.out.iterdir()))
        with self.assertRaises(ValueError):
            delivery.writable("relative")
        with self.assertRaises(OSError):
            delivery.writable(self.full)

    def test_normal_export_and_idempotent_repeat(self):
        items = self.publish()
        self.assertEqual(
            items,
            [
                self.folder / "Sample Nº 2 新 - Full - v1.0-beta.zip",
                self.folder / "Sample Nº 2 新 - Update - v1.0-beta.zip",
            ],
        )
        self.assertEqual(self.publish(), items)
        self.assertEqual(set(self.folder.iterdir()), set(items))
        for source, exported in zip((self.full, self.update), items, strict=True):
            self.assertEqual(digest(source), digest(exported))
            with zipfile.ZipFile(exported) as z:
                self.assertIsNone(z.testzip())

    def test_full_only_and_reserved_name(self):
        self.data["title"] = "CON.txt"
        self.port.pop("update_zip")
        [file] = self.publish()
        self.assertEqual(file.parent.name, "_CON.txt")
        self.assertEqual(file.read_bytes(), self.full.read_bytes())

    def test_title_folder_already_contains_a_game(self):
        (self.folder / "code").mkdir(parents=True)
        self.data["data_path"] = os.path.relpath(self.folder, self.build.parent)
        full, update = self.publish()
        self.assertEqual(
            full.parent, self.folder.with_name(self.folder.name + " - Ports")
        )
        self.assertEqual(update.parent, full.parent)
        self.assertEqual(list(self.folder.iterdir()), [self.folder / "code"])

    def test_destination_inside_managed_files_is_rejected(self):
        game = self.root / "game"
        self.data["data_path"] = str(game)
        for folder in (game, game / "content", self.build, self.build / "subfolder"):
            with self.subTest(path=folder), self.assertRaises(ValueError):
                delivery.publish(self.result, folder)
            self.assertFalse(any(folder.glob("*[0-9]]")))

    def test_collision_and_second_collision_preserve_old_exports(self):
        self.folder.mkdir(parents=True)
        first = self.folder / "Sample Nº 2 新 - Full - v1.0-beta.zip"
        first.write_bytes(b"old")
        checksum = digest(self.full)[:10]
        second = self.folder / f"Sample Nº 2 新 - Full - v1.0-beta - {checksum}.zip"
        second.write_bytes(b"earlier")
        full, update = self.publish()
        self.assertEqual(full, self.folder / f"Sample Nº 2 新 - Full - v1.0-beta - {checksum} (2).zip")
        self.assertEqual(self.publish(), [full, update])
        self.assertEqual(first.read_bytes(), b"old")
        self.assertEqual(second.read_bytes(), b"earlier")

    def test_non_ready_and_non_game_do_not_create_output(self):
        for status in ("error", "pending"):
            self.port["status"] = status
            self.assertIsNone(self.publish())
        self.port["status"] = "ready"
        self.port["zip"] = "../Switch2/fake.zip"
        self.assertIsNone(self.publish())
        for kind in ("file", "logs", "tools"):
            self.assertIsNone(delivery.publish({"kind": kind}, self.out))
        self.assertFalse(self.out.exists())

    def test_cancellation_before_copy_and_after_staging_leaves_no_partial_pair(self):
        with self.assertRaises(InterruptedError):
            self.publish(lambda: True)
        self.assertFalse(self.out.exists())

        def partial():
            return self.folder.exists() and any(self.folder.glob("*/update.part"))

        with self.assertRaises(InterruptedError):
            self.publish(partial)
        self.assertFalse(list(self.folder.iterdir()))
        self.assertEqual(digest(self.full), self.receipt["full_sha256"])
        self.assertEqual(digest(self.update), self.receipt["update_sha256"])

    def test_staged_file_fails_hash_before_either_is_published(self):
        self.update.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.publish()
        self.assertFalse(list(self.folder.iterdir()))

    def test_malformed_receipt_missing_digest_or_wrong_package(self):
        for change in (
            {"update_sha256": None},
            {"update": "x.zip"},
            {"full_sha256": "z" * 64},
        ):
            with self.subTest(change=change):
                store(self.meta, {**self.receipt, **change})
                with self.assertRaises(ValueError):
                    self.publish()
                self.assertFalse(list(self.folder.iterdir()))

    def test_other_volume_verifies_an_independent_copy(self):
        native_link = os.link

        def exdev(src, dst):
            if src.parent == self.build:
                raise OSError(errno.EXDEV, "Different volume")
            return native_link(src, dst)

        with patch.object(delivery.os, "link", side_effect=exdev):
            full, update = self.publish()
        for src, dst in ((self.full, full), (self.update, update)):
            self.assertFalse(src.samefile(dst))
            self.assertEqual(src.read_bytes(), dst.read_bytes())
        self.assertEqual(set(self.folder.iterdir()), {full, update})

    def test_other_volume_out_of_space_keeps_prior_version(self):
        self.folder.mkdir(parents=True)
        before = self.folder / "Sample Nº 2 新 - Full - v1.0-beta.zip"
        before.write_bytes(b"keep")
        with (
            patch.object(
                delivery.os,
                "link",
                side_effect=OSError(errno.EXDEV, "Different volume"),
            ),
            patch.object(
                delivery.shutil, "disk_usage", return_value=SimpleNamespace(free=0)
            ),
            self.assertRaises(OSError) as exc,
        ):
            self.publish()
        self.assertEqual(exc.exception.errno, errno.ENOSPC)
        self.assertEqual(list(self.folder.iterdir()), [before])
        self.assertEqual(before.read_bytes(), b"keep")

    def test_linked_folder_and_bad_title_id_rejected(self):
        with (
            patch.object(
                delivery, "linked", side_effect=lambda path: path == self.folder
            ),
            self.assertRaises(ValueError),
        ):
            self.publish()
        self.data["title_id"] = "../escape"
        with self.assertRaises(ValueError):
            self.publish()
        self.assertFalse(self.out.exists())

    def test_racing_export_preserves_concurrent_file_and_rolls_back_first(self):
        self.folder.mkdir(parents=True)
        first = self.folder / "first.zip"
        second = self.folder / "second.zip"
        second.write_bytes(b"other writer")
        staged = self.root / "staged"
        staged.mkdir()
        full, update = staged / "full.part", staged / "update.part"
        full.write_bytes(b"full")
        update.write_bytes(b"update")
        with self.assertRaises(FileExistsError):
            delivery._commit([(full, first), (update, second)])
        self.assertFalse(first.exists())
        self.assertEqual(second.read_bytes(), b"other writer")
