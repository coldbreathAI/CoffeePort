import os
import stat
import tempfile
import unittest
import warnings
import zipfile
from pathlib import Path
from unittest.mock import patch

from core import ports, profile_pack
from core.build import digest, store
from tests.spanish import ES


class TestProfilePack(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        base = Path(area.name)
        self.kit = base / "kit"
        self.kit.mkdir()
        self.root = base / "Installation Ω"
        self.package = base / "example.nxprofile"
        self.manifest = self.kit / "runtime.json"
        self.object = self.kit / "demo.o"
        self.object.write_bytes(b"fixture")
        (self.kit / "notes.log").write_bytes(b"ignored")
        self.spec = {
            "format": 1,
            "files": {"demo.o": digest(self.object)},
            "hooks": [],
        }
        store(self.manifest, self.spec)
        self.key = digest(self.manifest)
        self.assertEqual(profile_pack.create(self.kit, self.package), self.key)
        self.folder = self.root / self.key

    def install(self):
        return profile_pack.install(self.package, self.root, {self.key})

    def repack(self, info, data):
        with zipfile.ZipFile(self.package, "w") as archive:
            archive.writestr("runtime.json", self.manifest.read_bytes())
            archive.writestr(info, data)

    def test_exact_inventory_and_reproducibility(self):
        with zipfile.ZipFile(self.package) as archive:
            self.assertEqual(archive.namelist(), ["runtime.json", "demo.o"])
        other = self.package.with_name("copy.nxprofile")
        os.utime(self.object, (1, 1))
        profile_pack.create(self.kit, other)
        self.assertEqual(self.package.read_bytes(), other.read_bytes())
        with self.assertRaises(FileExistsError):
            profile_pack.create(self.kit, other)
        self.object.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            profile_pack.create(self.kit, self.package.with_name("changed.nxprofile"))

    def test_reuse_verified_install_and_no_rehash_in_ui(self):
        self.assertEqual(self.install(), self.spec)
        obj = self.folder / "demo.o"
        os.utime(obj, (1, 1))
        before = obj.stat()
        with patch.object(ports, "verify_kit", side_effect=AssertionError):
            self.assertEqual(profile_pack.validate(self.folder, {self.key}), self.spec)
        self.assertEqual(self.install(), self.spec)
        self.assertEqual(before.st_mtime_ns, obj.stat().st_mtime_ns)
        self.assertEqual(list(self.root.iterdir()), [self.folder])
        obj.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            self.install()
        self.assertEqual(obj.read_bytes(), b"changed")

    def test_unapproved_or_edited_manifest(self):
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            profile_pack.install(self.package, self.root, set())
        self.assertFalse(self.root.exists())
        self.install()
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            profile_pack.validate(self.folder, set())
        wrong_name = self.folder.with_name("different")
        self.folder.rename(wrong_name)
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            profile_pack.validate(wrong_name, {self.key})
        wrong_name.rename(self.folder)
        (self.folder / "runtime.json").write_bytes(self.manifest.read_bytes() + b" ")
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            profile_pack.validate(self.folder, {self.key})

    def test_no_partial_profile_on_bad_payload(self):
        self.repack("demo.o", b"changed")
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            self.install()
        self.assertEqual(list(self.root.iterdir()), [])
        self.package.write_bytes(b"truncated")
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            self.install()
        self.assertFalse(self.folder.exists())

    def test_unexpected_files_and_zip_links(self):
        symlink = zipfile.ZipInfo("demo.o")
        symlink.external_attr = (stat.S_IFLNK | 0o777) << 16
        for info in (symlink, "extra.log", "../demo.o", "C:demo.o", "DEMO.O"):
            with self.subTest(info=info):
                self.repack(info, self.object.read_bytes())
                with self.assertRaisesRegex(ValueError, ES["engine"]):
                    self.install()
        self.repack("demo.o", self.object.read_bytes())
        with warnings.catch_warnings(), zipfile.ZipFile(self.package, "a") as archive:
            warnings.simplefilter("ignore", UserWarning)
            archive.writestr("demo.o", self.object.read_bytes())
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            self.install()
        self.assertFalse(self.folder.exists())

    def test_reserved_names_and_paths_rejected_before_creation(self):
        for name in ("con.o", "AUX.txt", "log.exe", "../demo.o", "hidden:demo.o"):
            with self.subTest(name=name):
                self.spec["files"] = {name: digest(self.object)}
                store(self.manifest, self.spec)
                with self.assertRaisesRegex(ValueError, ES["engine"]):
                    profile_pack.create(
                        self.kit, self.package.with_name("bad.nxprofile")
                    )

    def test_hardlinked_file_and_extra_file_not_reused(self):
        self.install()
        extra = self.folder / "other.o"
        extra.write_bytes(b"ignored")
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            profile_pack.validate(self.folder, {self.key})
        extra.unlink()
        (self.root / "other.o").hardlink_to(self.folder / "demo.o")
        with self.assertRaisesRegex(ValueError, ES["engine"]):
            profile_pack.validate(self.folder, {self.key})

    def test_size_limits(self):
        for limit in ("_MAX_TOTAL", "_MAX_MANIFEST"):
            with (
                self.subTest(limit=limit),
                patch.object(profile_pack, limit, 2),
                self.assertRaisesRegex(ValueError, ES["engine"]),
            ):
                self.install()
        self.assertFalse(self.folder.exists())
