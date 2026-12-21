"""Checks that must pass in a Git checkout without a compiler or local kits."""

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import codegen, knowledge, knowledge_stamp, ports
from tools import learn, portable_kit


class SourceCheckout(unittest.TestCase):
    def test_release_catalog_is_intact(self):
        self.assertEqual(set(knowledge.load()), set(knowledge_stamp.FIXES))
        self.assertEqual(learn.logic_hash(), knowledge_stamp.APP_LOGIC)

    def test_header_probe_uses_the_generated_header(self):
        def gcc(*args, input, cwd):
            self.assertIn(codegen.HEADER_NAME, args)
            self.assertEqual(
                (cwd / codegen.HEADER_NAME).read_text("ascii"), codegen.HEADER
            )
            header_dir = sdk / "devkitA64/include"
            return b"\n".join(
                (header_dir / line.split("<")[1].rstrip(">")).as_posix().encode()
                for line in input.decode().splitlines()
            )

        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.object(portable_kit, "run", side_effect=gcc),
        ):
            sdk = Path(tmp).resolve()
            headers = portable_kit.dependency_headers(sdk)
            self.assertIn("devkitA64/include/stdio.h", headers)
            self.assertFalse(any(sdk.iterdir()))

    def sdk_files(self, manifests):
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch.object(portable_kit, "ROOT", Path(tmp)),
            patch.object(ports, "KITS", Path(tmp) / "local/engines"),
            patch.object(ports, "ALLOWED", frozenset({"first", "second"})),
            patch.object(ports.engine_verify, "validate", side_effect=manifests),
            patch.object(portable_kit, "run", return_value=b"16.1.0"),
            patch.object(portable_kit, "dependency_headers", return_value=set()),
        ):
            return portable_kit.tool_files(Path(tmp))

    def test_portable_archives_follow_both_release_manifests(self):
        files = self.sdk_files(
            [
                {"link": ["@SDK@/portlibs/switch/lib/liblz4.a", "-lm"]},
                {
                    "link": [
                        "@SDK@/portlibs/switch/lib/libz.a",
                        "@SDK@/portlibs/switch2/lib/libuam2rt.a",
                    ]
                },
            ]
        )
        self.assertTrue(
            {
                "portlibs/switch/lib/liblz4.a",
                "portlibs/switch/lib/libz.a",
                "portlibs/switch2/lib/libuam2rt.a",
            }
            <= files
        )

    def test_incomplete_engine_set_stops_assembly(self):
        with self.assertRaises(ValueError):
            self.sdk_files([{"link": []}, FileNotFoundError()])

    def test_unexpected_sdk_archive_stops_assembly(self):
        with self.assertRaisesRegex(ValueError, "Unexpected profile archive"):
            self.sdk_files([{"link": ["@SDK@/other/libbad.a"]}])
