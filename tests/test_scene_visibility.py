"""Exercise the renderer selection on synthetic translation fragments."""

import io
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from core import edition, knowledge, session_report, visibility
from tests.spanish import ES

SPEC = {
    "type": "automatic",
    "title_id": visibility.TITLE,
    "version": 0,
    "sha256": visibility.RPX,
    "release": edition.VERSION,
}


def fragment(index):
    fn, pc, base, reg, offset = visibility.SITES[index]
    insn = 0x98000000 | reg << 21 | base << 16 | offset
    return (
        f"void f_{fn}(Cpu* __restrict c) {{\n"
        f"    st8(c->r[{base}] + 0x{offset:08X}u, c->r[{reg}]); /* {pc}: {insn:08X} */\n"
        "}\n"
    ).encode()


class SceneVisibility(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.code = Path(root.name) / "code"
        self.work = Path(root.name) / "link"
        self.code.mkdir()
        self.work.mkdir()
        self.left = self.code / "code_003.c"
        self.right = self.code / "code_100.c"
        self.left.write_bytes(fragment(0) + fragment(1))
        self.right.write_bytes(fragment(2))

    def test_isolated_translation(self):
        checkpoint = mock.Mock()
        self.assertEqual(
            visibility.stage(self.code, self.work, SPEC, checkpoint),
            ["code_003", "code_100"],
        )
        self.assertEqual(checkpoint.call_count, 2)
        self.assertEqual(self.left.read_bytes(), fragment(0) + fragment(1))
        self.assertEqual(self.right.read_bytes(), fragment(2))
        for path, indices in ((self.left, (0, 1)), (self.right, (2,))):
            content = (self.work / path.name).read_bytes()
            self.assertEqual(content.count(b"extern unsigned coffee_visible_store"), 1)
            for i in indices:
                self.assertIn(f"coffee_visible_store({i}u, c->r[".encode(), content)
            with self.assertRaises(ValueError):
                visibility.patch_unit(content, *indices)

    @mock.patch.object(knowledge, "load", return_value=knowledge.load(sealed=False))
    def test_every_check_is_required(self, catalog):
        for changes in (
            {"type": "dedicated"},
            {"title_id": "0005000011111111"},
            {"version": 1},
            {"version": False},
            {"sha256": "0" * 64},
        ):
            spec = dict(SPEC, **changes)
            self.assertEqual(
                visibility.stage(self.code, self.work, spec, self.fail), []
            )
            report = knowledge.snapshot(spec, knowledge.ENGINES[knowledge.scope(spec)])
            self.assertNotIn("scene_occlusion", report["included"])
        report = knowledge.snapshot(SPEC, knowledge.ENGINES["auto"])
        self.assertIn("scene_occlusion", report["included"])
        self.assertTrue(catalog.called)
        self.assertEqual(list(self.work.iterdir()), [])

    def test_host_helper_controls_only_three_bytes(self):
        root = Path(__file__).resolve().parents[1]
        ww = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host = next(
            (ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        main = (root / "native/src/main.cpp").read_bytes()
        start = main.index(b'extern "C" unsigned coffee_visible_store(')
        helper = main[start : main.index(b"\n}", start) + 2]
        code = (
            b"""
#include <atomic>
#include <cassert>
#include <cstring>
unsigned hits[3][2];
#define LOG(fmt,site,state) (++hits[site][state])
struct Cpu { unsigned r[32]; };
unsigned char ram[0x4000];
void st8(unsigned addr, unsigned val) { assert(addr < sizeof(ram)); ram[addr] = val; }
"""
            + helper
            + b"\n"
        )
        raw = b"".join(fragment(i) for i in range(3))
        code += visibility.patch_unit(raw, 0, 1, 2) + b"int main() {\n"
        for i, (fn, _, base, reg, offset) in enumerate(visibility.SITES):
            code += f"""
    for (unsigned v : {{0x101u, 0x100u, 1u, 0u}}) {{
        Cpu c = {{}};
        memset(ram, 0x7d, sizeof ram);
        c.r[{base}] = 16;
        c.r[{reg}] = v;
        f_{fn}(&c);
        for (unsigned j=0; j<sizeof ram; ++j)
            assert(ram[j] == (j == {16 + offset}u ? 0 : 0x7d));
    }}
    assert(hits[{i}][0]==1 && hits[{i}][1]==1);
""".encode()
        code += b"assert(coffee_visible_store(3, 0x102) == 0x102); }\n"
        source = self.work / "check.cpp"
        source.write_bytes(b"#include <initializer_list>\n" + code)
        out = self.work / "check.exe"
        subprocess.run(
            [compiler, "-std=c++17", source, "-o", out], check=True, timeout=90
        )
        subprocess.run([out], check=True, timeout=10)

    def test_ambiguous_moved_or_changed_store_refuses_entire_adjustment(self):
        raw = fragment(2)
        for data in (
            raw + raw,
            raw + fragment(0),
            b"",
            raw.replace(b"st8", b"st16"),
            raw.replace(b"c->r[7]", b"c->r[8]"),
            raw.replace(b"    st8", b"}\n    st8"),
        ):
            self.right.write_bytes(data)
            with self.assertRaises(ValueError):
                visibility.stage(self.code, self.work, SPEC, lambda: None)
            self.assertEqual(list(self.work.iterdir()), [])


class SceneReport(unittest.TestCase):
    def test_depth_selection_is_observation_only(self):
        body = "[scene] depth alias selected"
        self.assertFalse(self.parse(body + " extra\n")["depth_alias"])
        session = self.parse((body + "\n") * 2)
        self.assertTrue(session["depth_alias"])
        self.assertFalse(session.get("gpu", {}).get("queue_fault"))
        for language, word in (
            ("en", "newer depth image"),
            ("es", ES["latest_depth"]),
        ):
            self.assertEqual(
                str(session_report.graphics_fields(session, language)).count(word), 1
            )

    def parse(self, body):
        data = (
            "[nexo] Wii U 0005000010112E00 v0, Nexo 0.4.9, build Test\n"
            + body
            + "[game] exit(0)\n"
        ).encode()
        return session_report._parse(
            io.BytesIO(data), "test.log", len(data), lambda: False
        )

    def test_read_totals_and_requested_filters(self):
        session = self.parse(
            "[scene] occlusion site=0 requested=0 active=0\n"
            "[scene] occlusion site=2 requested=1 active=0\n"
            "[scene] occlusion site=1 requested=1 active=0\n"
            * 2
            + "[gx2] query reads=11 visible=7 zero=4 deferred=2 unresolved=1 invalid=0 host=9 cancelled=3\n"
        )
        self.assertEqual(session["scene_requests"], [1, 2])
        self.assertEqual(session["query_reads"]["cancelled"], 3)
        self.assertFalse(session.get("gpu", {}).get("queue_fault"))
        for lang, words in (
            (
                "es",
                (
                    ES["gpu_queries"],
                    ES["cpu_occlusion"],
                    ES["eleven_reads"],
                    ES["one_unresolved"],
                ),
            ),
            ("en", ("GPU queries", "CPU occluders", "11 reads", "1 unresolved")),
        ):
            fields = str(session_report.graphics_fields(session, lang))
            for word in words:
                self.assertIn(word, fields)

    def test_malformed_or_disabled_filter_is_not_counted(self):
        s = self.parse(
            "[scene] occlusion site=3 requested=1 active=0\n"
            "[scene] occlusion site=0 requested=0 active=0\n"
            "[scene] occlusion site=1 requested=1 active=0 extra\n"
            "[gx2] query reads=10 visible=7 zero=4 deferred=2 unresolved=1 invalid=0 host=9 cancelled=3\n"
        )
        self.assertEqual(s["scene_requests"], [])
        self.assertEqual(s["query_reads"], {})
