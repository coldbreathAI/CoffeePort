"""Check the language resources and their callers independently of the desktop UI."""

import ast
import json
import string
import unittest
from pathlib import Path

from core.locales import DIRECTORY, MESSAGE_FILES, spanish


class LocaleTests(unittest.TestCase):
    def test_desktop_strings(self):
        root = Path(__file__).resolve().parents[1]
        expected = set()
        for group in MESSAGE_FILES:
            messages = json.loads((DIRECTORY / f"{group}.json").read_bytes())
            self.assertTrue(messages)
            for key, text in messages.items():
                self.assertIsInstance(text, str)
                expected.add((group, key))

        used = set()
        for path in [*root.glob("*.py"), *(root / "core").glob("*.py")]:
            for node in ast.walk(ast.parse(path.read_bytes())):
                if not isinstance(node, ast.Call) or not isinstance(
                    node.func, ast.Name
                ):
                    continue
                if node.func.id != "spanish":
                    continue
                group, key = [ast.literal_eval(arg) for arg in node.args[:2]]
                used.add((group, key))
                count = len(node.args) - 2
                with self.subTest(module=path.name, key=key):
                    template = spanish(group, key)
                    if count:
                        fields = {
                            index
                            for _, index, _, _ in string.Formatter().parse(template)
                            if index is not None
                        }
                        self.assertEqual(fields, {str(i) for i in range(count)})
                        spanish(group, key, *range(count))
        self.assertEqual(used, expected)
        with self.assertRaises(ValueError):
            spanish("../catalog", "accepted_inputs")
        with self.assertRaises(KeyError):
            spanish("desktop", "missing_message")
