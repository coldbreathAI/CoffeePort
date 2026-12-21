import io
import os
import stat
import subprocess
import tempfile
import unittest
import warnings
import zipfile
from pathlib import Path
from unittest.mock import patch

from core.archives import _seven_members, find_sevenzip, unpack

if __package__:
    from .spanish import ES
else:
    from spanish import ES

_SEVEN = find_sevenzip()
_RAR = Path(os.environ.get("ProgramFiles", "/nonexistent")) / "WinRAR" / "Rar.exe"


def _quiet(message):
    pass


class ArchiveTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.dest = self.root / "import"
        self.source = self.root / "game.zip"

    def pack(self, *entries):
        with zipfile.ZipFile(self.source, "w") as archive:
            for name, value in entries:
                archive.writestr(name, value)

    def reject(self, pattern=None):
        original = self.source.read_bytes()
        with self.assertRaisesRegex(RuntimeError, pattern or "."):
            unpack(self.source, self.dest, _quiet)
        self.assertEqual(self.source.read_bytes(), original)
        if self.dest.exists():
            self.assertEqual(list(self.dest.iterdir()), [])

    def test_native_zip_and_wup(self):
        for suffix in (".zip", ".wup"):
            self.source = self.root / ("game" + suffix)
            self.dest = self.root / ("target" + suffix)
            self.dest.mkdir()
            self.pack(
                ("Zoë/code/main.rpx", b"abcd"),
                ("Zoë/", b""),
                ("Zoë/meta/", b""),
                ("Zoë\\content\\empty", b""),
                ("do-not-run.cmd", b"exit /B 1"),
            )
            original = self.source.read_bytes()
            with patch("core.archives.subprocess.Popen", side_effect=AssertionError):
                unpack(self.source, self.dest, _quiet)
            self.assertEqual((self.dest / "Zoë/code/main.rpx").read_bytes(), b"abcd")
            self.assertTrue((self.dest / "Zoë/meta").is_dir())
            self.assertEqual((self.dest / "Zoë/content/empty").read_bytes(), b"")
            self.assertEqual(self.source.read_bytes(), original)

    def test_bad_paths(self):
        for name in (
            "../escape",
            "folder\\..\\escape",
            "A/./C",
            "/escape",
            "a//b",
            "\\\\host\\share",
            "C:\\escape",
            "foo:bar",
            "CON",
            "aux.dat",
            "COM¹.txt",
            "a. /b",
            "a./b",
            "dir/PRN /bad",
            "data\n",
            "a*b",
        ):
            with self.subTest(name=name):
                self.pack(("good", b"data"), (name, b"fail"))
                self.reject(ES["path"])
                self.assertFalse((self.root / "escape").exists())

    def test_ambiguous_names(self):
        for a, b in (
            ("x", "X"),
            ("a", "a/b"),
            ("a/b", "a"),
            ("A/X", "a/Y"),
            ("\u00e9.bin", "e\u0301.bin"),
            ("a/b", "a\\b"),
        ):
            with self.subTest(a=a, b=b), warnings.catch_warnings():
                warnings.filterwarnings("ignore", "Duplicate name", UserWarning)
                self.pack((a, b""), (b, b""))
                self.reject(ES["paths"])

    def test_link_and_reparse(self):
        for attrs in ((stat.S_IFLNK | 0o777) << 16, 0x400):
            info = zipfile.ZipInfo("link")
            info.create_system = 3
            info.external_attr = attrs
            self.pack((info, b"../escape"))
            self.reject(ES["link"])

    def test_nonempty_dest(self):
        self.dest.mkdir()
        data = self.dest / "kept"
        data.write_bytes(b"keep")
        self.pack(("kept", b"overwrite"))
        with self.assertRaisesRegex(RuntimeError, ES["empty_feminine"]):
            unpack(self.source, self.dest, _quiet)
        self.assertEqual(data.read_bytes(), b"keep")

    def test_empty_invalid_corrupt(self):
        self.pack()
        self.reject(ES["empty"])
        self.source.write_bytes(b"invalid")
        self.reject(ES["format"])
        self.pack(("ok", b"data"), ("bad", b"change_me"))
        self.source.write_bytes(self.source.read_bytes().replace(b"change_me", b"changed_!"))
        self.reject()

    def test_insufficient_free_space(self):
        self.pack(("ok", b"data"))
        with patch("core.archives.shutil.disk_usage") as usage:
            usage.return_value.free = 2
            self.reject(ES["space"])

    def test_seven_list_links_and_ambiguity(self):
        for field in (
            "Attributes = A_ lrwxrwxrwx",
            "Attributes = L",
            "Symbolic Link = target",
            "Hard Link = name",
            "Alternate Stream = +",
            "Path = again",
            "Encrypted = +",
        ):
            stream = io.BytesIO(f"Path = link\nSize = 1\n{field}\n".encode())
            with self.subTest(field=field), self.assertRaises(RuntimeError):
                list(_seven_members(stream))

    def test_seven_missing(self):
        self.source.write_bytes(b"7z\xbc\xaf\x27\x1c")
        with patch("core.archives.find_sevenzip", return_value=None):
            self.reject("7-Zip")

    def test_middle_volume(self):
        for suffix in (".part02.rar", ".7z.002"):
            self.source = self.root / ("game" + suffix)
            self.source.write_bytes(b"partial")
            self.reject(ES["first_part"])

    def make_external(self, suffix, options):
        folder = self.root / "Zoë - game"
        sample = {
            "a.txt": b"a" * 2048,
            "b.bin": os.urandom(5000),
            "nested/Ω.dat": b"data",
            "nested/empty.bin": b"",
            "hello.txt": b"x" * 24,
        }
        (folder / "nested").mkdir(parents=True)
        (folder / "empty").mkdir()
        for name, content in sample.items():
            (folder / name).write_bytes(content)
        self.source = self.root / ("Game Nº 1" + suffix)
        subprocess.run(
            [*options, self.source, folder.name],
            check=True,
            cwd=self.root,
            capture_output=True,
            stdin=subprocess.DEVNULL,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        return folder.name, sample

    def check_external(self, suffix, options, split=False):
        name, sample = self.make_external(suffix, options)
        if split:
            self.source = self.source.with_suffix(".7z.001")
            self.assertTrue(self.source.with_suffix(".002").exists())
        original = self.source.read_bytes()
        unpack(self.source, self.dest, _quiet, sevenzip=_SEVEN)
        self.assertEqual(self.source.read_bytes(), original)
        self.assertTrue((self.dest / name / "empty").is_dir())
        for path, content in sample.items():
            self.assertEqual((self.dest / name / path).read_bytes(), content)

    @unittest.skipUnless(_SEVEN, ES["seven_zip_missing"])
    def test_seven(self):
        self.check_external(".7z", [_SEVEN, "a", "-ms=on"])

    @unittest.skipUnless(_SEVEN, ES["seven_zip_missing"])
    def test_seven_split(self):
        self.check_external(".7z", [_SEVEN, "a", "-v1024b"], split=True)

    @unittest.skipUnless(_SEVEN, ES["seven_zip_missing"])
    def test_seven_missing_part(self):
        self.make_external(".7z", [_SEVEN, "a", "-v1024b"])
        self.source = self.source.with_suffix(".7z.001")
        self.source.with_suffix(".002").unlink()
        self.reject()

    @unittest.skipUnless(_SEVEN and _RAR.is_file(), ES["rar_or_seven_zip_missing"])
    def test_rar(self):
        self.check_external(".rar", [_RAR, "a", "-idq", "-cfg-", "-s"])

    @unittest.skipUnless(_SEVEN and _RAR.is_file(), ES["rar_or_seven_zip_missing"])
    def test_rar_split(self):
        data = os.urandom(180000)
        (self.root / "sample.bin").write_bytes(data)
        subprocess.run(
            [_RAR, "a", "-idq", "-cfg-", "-v64k", "test.rar", "sample.bin"],
            check=True,
            cwd=self.root,
            capture_output=True,
            stdin=subprocess.DEVNULL,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        self.assertTrue((self.root / "test.part2.rar").is_file())
        unpack(self.root / "test.part1.rar", self.dest, _quiet)
        self.assertEqual((self.dest / "sample.bin").read_bytes(), data)


if __name__ == "__main__":
    unittest.main()
