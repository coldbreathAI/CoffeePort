"""Verify exact offline exports, regenerated source and guest failure results."""

import shutil
import subprocess
import tempfile
import unittest
from collections import Counter
from pathlib import Path
from unittest.mock import patch

from tests.test_community_services import ROOT, WW
from tools import generate_offline_adapters as adapters


class OfflineAdapters(unittest.TestCase):
    def test_guest_failures(self):
        source = adapters.generate()
        self.assertEqual(source, adapters.OUTPUT.read_text(encoding="utf-8"))
        declared = list(adapters.declarations())
        self.assertEqual(
            Counter(lib for lib, *_ in declared),
            {"nn_acp": 19, "nn_ac": 1, "nsysnet": 2, "nn_save": 13},
        )
        self.assertNotIn("SAVEOpenFileOtherApplicationAsync", source)
        for lib, name, *_ in declared:
            with self.assertRaisesRegex(ValueError, "Duplicate export"):
                adapters.generate({f"imp_{lib}_{name}"})
        with (
            patch.object(adapters.wut, "lookup", return_value={}),
            self.assertRaisesRegex(ValueError, "Unverified declaration"),
        ):
            adapters.generate()

        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for offline services")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "offline-adapters.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-O1",
                    "-static",
                    "-DNEXO_GENERIC=1",
                    "-I",
                    ROOT / "native/include",
                    ROOT / "native/tests/check_offline_adapters.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
