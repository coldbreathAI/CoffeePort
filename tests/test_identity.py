import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest.mock import patch

import nexo
from core import identity, ports, tasks
from tests.spanish import ES


class PortIdentity(unittest.TestCase):
    def test_validate_normalizes_printable_utf8_and_rejects_bad_fields(self):
        self.assertEqual(
            identity.validate_identity(" n\u0303-1 ", " 1.0 "), ("\u00f1-1", "1.0")
        )
        for author in ("A" * 255, "測" * 85, "Zoë van der Müller", "@alias"):
            self.assertEqual(identity.validate_identity(author, "")[0], author)
        for author in (
            "A" * 256,
            "測" * 86,
            "\0alias",
            "x\nline",
            "\u202efoo",
            0,
            None,
        ):
            with self.subTest(author=author), self.assertRaises(ValueError):
                identity.validate_identity(author, "")
        for version in ("", "v1.0", "beta-2", "1.0_2026", "0" * 15):
            self.assertEqual(identity.validate_identity("", version)[1], version)
        for version in (
            "0" * 16,
            "-1",
            "../x",
            "1/x",
            "1 2",
            "file\\x",
            "1\n2",
            "2:4",
            "vå",
        ):
            with (
                self.subTest(version=version),
                self.assertRaisesRegex(ValueError, ES["version"]),
            ):
                identity.validate_identity("", version, "es")

    def test_selection_scoped_to_worker_and_resets_after_error(self):
        spec = {"release": "0.4.3", "version": 7, "author": "Legacy"}
        default = {"author": "CoffeePort", "version": "0.4.3"}
        self.assertEqual(identity.resolve(spec), default)
        self.assertTrue(identity.matches({}, spec))
        with identity.port_identity("Name", "v1.2"):
            self.assertFalse(identity.matches({}, spec))
            with ThreadPoolExecutor(max_workers=1) as pool:
                self.assertEqual(pool.submit(identity.resolve, spec).result(), default)
            with self.assertRaises(InterruptedError), identity.port_identity("Nested"):
                self.assertEqual(identity.resolve(spec)["author"], "Nested")
                raise InterruptedError
            self.assertEqual(
                identity.resolve(spec), {"author": "Name", "version": "v1.2"}
            )
        self.assertEqual(identity.resolve(spec), default)

    def test_cli_options_are_local_and_invalid_input_stops_before_build(self):
        calls = []

        def fake_build(*args):
            calls.append(identity.resolve({"release": "0.4.3"}))
            return []

        with (
            patch.object(tasks, "run_task", side_effect=fake_build),
            patch("sys.stdout", None),
        ):
            self.assertEqual(
                nexo.main(["first", "--author", "Alias", "--version", "1.0"]), 0
            )
            self.assertEqual(nexo.main(["second", "--version", "../invalid"]), 1)
            self.assertEqual(nexo.main(["third", "--mode", "rebuild"]), 0)
        self.assertEqual(
            calls,
            [
                {"author": "Alias", "version": "1.0"},
                {"author": "CoffeePort", "version": "0.4.3"},
            ],
        )

    def test_nacp_utf8_all_active_languages_preserve_control_fields(self):
        title, author, version = "Title Ω ™", "漢" * 85, "2.0-stable"
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "meta.nacp"
            original = bytearray(0x4000)
            original[0x3060 : 0x3060 + len(version)] = version.encode()
            original[0x31AA] = 77

            def invoke(tool, mode, name, label, release, target):
                self.assertTrue(name.isascii() and label.isascii())
                self.assertEqual(
                    (mode, release, target), ("--create", version, path.name)
                )
                for off in (0x000, 0x300, 0x2D00):
                    original[off : off + len(name)] = name.encode()
                    start = off + 0x200
                    original[start : start + len(label)] = label.encode()
                path.write_bytes(original)

            identity.write_nacp(invoke, None, path, title, author, version)
            raw = bytearray(path.read_bytes())
            self.assertTrue(identity.valid_nacp(raw, title, author, version))
            self.assertEqual(raw[0x3000:], original[0x3000:])
            self.assertEqual(raw[0x600:0x900], bytes(0x300))
            self.assertEqual(raw[0x2F00:0x3000], author.encode() + b"\0")
            self.assertFalse(identity.valid_nacp(raw, title, author, "0.4.3"))
            raw[0x2F00] = 0
            self.assertFalse(identity.valid_nacp(raw, title, author, version))

    def test_readme_preserves_paths_and_credits(self):
        spec = {
            "title": "Sample",
            "folder": "Demo",
            "port_version": "1.2",
            "author": "Author",
        }
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "LEEME.txt"
            p.write_text(
                "NEXO SAMPLE 0.1.3    /    UPDATE\n"
                "GamePad page in Nexo 0.3\n"
                "switch/Nexo-Sample/Nexo-Sample.nro\n"
                "Cisco OpenH264\nCopyright (c) 2013, Cisco Systems\n",
                encoding="utf-8",
            )
            note = ports.package_help(p, spec).decode("utf-8")
            self.assertIn("switch/CoffeePort/games/Sample/Sample.nro", note)
            self.assertNotIn("Nexo", note)
            self.assertIn("UPDATE", note)
            self.assertNotIn("0.1.3", note)
            self.assertIn("GamePad page in CoffeePort", note)
            self.assertIn("Cisco OpenH264\nCopyright (c) 2013, Cisco Systems", note)
