"""Synthetic PPC functions and generated C excerpts. No native compiler needed."""

import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from core import jump_context, translate
from vendor.rpx import Rpx

START = 0x02001110
RESTORE = 0x02002220
END = RESTORE + 16
PAIR = START, RESTORE, END
NOP = 0x60000000
BLR = 0x4E800020


def fixture():
    text = object()
    words = {
        START: 0x7C0802A6,
        START + 4: 0x90030000,
        START + 8: 0x90230004,
        START + 12: BLR,
        RESTORE: NOP,
        RESTORE + 4: 0x801F0000,
        RESTORE + 8: 0x7C0803A6,
        RESTORE + 12: 0x803F0004,
        END: BLR,
    }

    def symbol(name, pc, length):
        return SimpleNamespace(name=name, type=2, section=text, value=pc, size=length)

    symbols = [symbol("setjmp", START, 16), symbol("longjmp", RESTORE, 20)]
    return SimpleNamespace(
        text=text,
        rpx=SimpleNamespace(symbols=symbols),
        in_text=lambda pc: START <= pc <= END,
        word=words.__getitem__,
        call_targets={START},
        words=words,
    )


class IdentifyJump(unittest.TestCase):
    def test_exact_names_in_translation_mode(self):
        reader = Rpx.__new__(Rpx)
        reader.limits = translate.LIMITS
        reader._name_bytes = 0
        for name in (
            b"setjmp",
            b"longjmp",
            b"$UNDEF",
            b"_setjmp",
            b"longjmpX",
            b"setJmp",
        ):
            result = reader._read_name(b"prefix\0" + name + b"\0", 7, local=True)
            expected = (
                name.decode() if name in (b"setjmp", b"longjmp", b"$UNDEF") else ""
            )
            self.assertEqual(result, expected)

    def test_exact_pair_and_duplicate_declarations(self):
        program = fixture()
        self.assertEqual(jump_context.identify(program), PAIR)
        program.rpx.symbols.extend(program.rpx.symbols[:])
        self.assertEqual(jump_context.identify(program), PAIR)
        del program.call_targets
        self.assertEqual(jump_context.identify(program), PAIR)

    def test_no_guessing_from_partial_symbols_or_code(self):
        for pc in (
            START,
            START + 4,
            START + 8,
            RESTORE + 4,
            RESTORE + 8,
            RESTORE + 12,
            END,
        ):
            with self.subTest(pc=pc):
                program = fixture()
                program.words[pc] = NOP
                self.assertIsNone(jump_context.identify(program))
        program = fixture()
        program.words[RESTORE + 4], program.words[RESTORE + 8] = 0x7C0803A6, 0x801F0000
        self.assertIsNone(jump_context.identify(program))
        program = fixture()
        program.call_targets = {RESTORE}
        self.assertIsNone(jump_context.identify(program))
        program = fixture()
        program.rpx.symbols.append(SimpleNamespace(**vars(program.rpx.symbols[0])))
        program.rpx.symbols[-1].value += 16
        self.assertIsNone(jump_context.identify(program))

    def test_ranges_alignment_symbol_kind_and_overlaps(self):
        for i, key, value in (
            (0, "section", object()),
            (0, "type", 3),
            (0, "name", "setjmp2"),
            (1, "name", "_longjmp"),
            (0, "value", START - 4),
            (0, "value", START + 1),
            (0, "size", 8),
            (0, "size", 15),
            (0, "size", RESTORE - START + 4),
            (1, "size", 24),
        ):
            with self.subTest(index=i, key=key, value=value):
                program = fixture()
                setattr(program.rpx.symbols[i], key, value)
                self.assertIsNone(jump_context.identify(program))


HEADER = b'#include "funcs.h"\n'
CALLS = b"""void f_02003000(Cpu* __restrict c) {
    c->lr = 0x02003008u; f_02001110(c);
    c->lr = 0x0200301Cu; f_02001110(c);
    MUSTTAIL return f_02004000(c);
}
"""
RESTORE_BODY = b"""void f_02002220(Cpu* __restrict c) {
    if (c->lr == 0) return; /* 02002224: 4E800020 */
    return; /* 02002230: 4E800020 */
}
"""
OTHER = b"""void f_02004000(Cpu* __restrict c) {
    c->lr = 0x0200400Cu; f_02001114(c);
    MUSTTAIL return f_02001110(c);
}
"""


class AdaptJump(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        self.root = Path(area.name)

    def source(self, name, content, crlf=False):
        path = self.root / name
        blob = HEADER + content
        path.write_bytes(blob.replace(b"\n", b"\r\n") if crlf else blob)
        return path

    def test_distinct_frames_and_exact_return_across_translation_units(self):
        caller = self.source("code_001.c", CALLS + OTHER, crlf=True)
        callee = self.source("code_003.c", RESTORE_BODY)
        untouched = self.source("code_002.c", OTHER)
        excluded = self.source("table.c", CALLS)
        self.assertEqual(
            jump_context.adapt(self.root, PAIR), [caller.name, callee.name]
        )
        self.assertEqual(untouched.read_bytes(), HEADER + OTHER)
        self.assertEqual(excluded.read_bytes(), HEADER + CALLS)
        code = caller.read_bytes().replace(b"\r\n", b"\n")
        self.assertTrue(code.startswith(HEADER))
        self.assertTrue(code.endswith(OTHER))
        self.assertEqual(code.count(b"#include <setjmp.h>"), 1)
        self.assertEqual(code.count(b"cleanup(nexo_leave)"), 1)
        self.assertEqual(code.count(b'#pragma push_macro("MUSTTAIL")'), 1)
        self.assertEqual(code.count(b'#pragma pop_macro("MUSTTAIL")'), 1)
        for i, pc in enumerate((0x02003008, 0x0200301C)):
            self.assertIn(b"NexoJump nexo_j%d;" % i, code)
            self.assertIn(b"c->lr = 0x%08Xu; nexo_push(c, &nexo_j%d);" % (pc, i), code)
            self.assertIn(
                b"if (setjmp(nexo_j%d.continuation) == 0) { f_02001110(c); }" % i, code
            )
        restored = callee.read_bytes()
        self.assertEqual(restored.count(b"nexo_resume(c);"), 1)
        self.assertNotIn(b"02002230: 4E800020", restored)
        self.assertIn(b"02002224: 4E800020", restored)

    def test_same_file_instruments_only_once_and_no_pair_is_a_noop(self):
        unit = self.source("code_000.c", CALLS + RESTORE_BODY)
        original = unit.read_bytes()
        self.assertEqual(jump_context.adapt(self.root, None), [])
        self.assertEqual(unit.read_bytes(), original)
        self.assertEqual(jump_context.adapt(self.root, PAIR), [unit.name])
        self.assertEqual(unit.read_bytes().count(b"#include <setjmp.h>"), 1)

    def test_mismatched_caller_and_return_cannot_form_a_pair(self):
        for content, reason in (
            (CALLS, "longjmp"),
            (OTHER + RESTORE_BODY, "setjmp"),
            (CALLS + RESTORE_BODY + RESTORE_BODY, "longjmp"),
        ):
            with self.subTest(reason=reason):
                self.source("code_000.c", content)
                with self.assertRaisesRegex(ValueError, reason):
                    jump_context.adapt(self.root, PAIR)

    def test_os_continuation_cache_is_selective(self):
        manifest = self.root / "translation.json"
        old = {"sha256": "a" * 64}
        module = dict(old, imports={"coreinit.rpl": ["OSLoadCoroutine"]})
        stale = jump_context.needs_retranslation
        self.assertFalse(stale(self.root, module))
        manifest.write_text(json.dumps(old))
        self.assertTrue(stale(self.root, module))
        for name in jump_context.OS_LOADS:
            self.assertTrue(stale(self.root, dict(old, imports={"COREINIT": [name]})))
        for lib, name in (("x", "OSLoadContext"), ("coreinit", "OSSaveContext"),
                          ("coreinit", "OSSwitchCoroutine"), ("coreinit", "OSLoadFPUContext")):
            self.assertFalse(stale(self.root, dict(old, imports={lib: [name]})))
        self.assertFalse(stale(self.root, dict(module, sha256="b" * 64)))
        perf = dict(old, imports={"coreinit": ["OSSetPerformanceMonitor"]})
        self.assertFalse(stale(self.root, perf))
        self.source("code_001.c", b"c->r[3] = 0; /* mfspr 937 */\n")
        self.assertTrue(stale(self.root, perf))
        manifest.write_text(json.dumps(dict(old, os_continuations=1)))
        self.assertFalse(stale(self.root, module))
        self.source("code_001.c", b"c->pc = t; PPC_ICALL(c, t);\n")
        self.assertTrue(stale(self.root, module))
        self.source("code_001.c", b"c->r[3] = nexo_read_monitor(937);\n")
        self.assertTrue(stale(self.root, perf))
        manifest.write_text(json.dumps(dict(old, os_continuations=jump_context.OS_CONTINUATIONS)))
        self.assertFalse(stale(self.root, module))
        self.assertFalse(stale(self.root, perf))

    def test_indirect_routes_and_unrelated_branches(self):
        routes = SimpleNamespace(
            import_data={3: ("coreinit", "OSLoadContext", 0xC0000010, 1),
                         4: ("unknown", "OSSaveContext", 0xC0000020, 1)},
            import_calls={6: ("coreinit", "OSSaveContext", 0xC0000020),
                          8: ("coreinit.rpl", "OSSaveCoroutine", 0xC0000028),
                          12: ("coreinit", "OSSaveContext", 0xC0000020)},
            in_text=lambda pc: pc < 16,
            word=lambda pc: 0x48000001 if pc == 12 else 0x48000000,
        )
        pointers, wrappers = jump_context.context_routes(routes, {6, 8, 12})
        self.assertEqual(pointers, {"OSLoadContext"})
        self.assertEqual(wrappers, {8: "OSSaveCoroutine"})
        unit = self.source("code_001.c", b"""void f_02002000(Cpu* __restrict c) {
    { uint32_t t = c->ctr; c->lr = 0x02002004u; c->pc = t; PPC_ICALL(c, t); }
}
""")
        self.assertEqual(jump_context.adapt(self.root, None, os_context=True), [])
        jump_context.adapt(self.root, None, os_context=True, indirect=pointers)
        self.assertIn(b"nexo_context_indirect(t, &service)", unit.read_bytes())
        self.assertNotIn(b"setjmp(", unit.read_bytes())

    def test_counter_runs_are_bounded_and_only_added_for_pmc_readers(self):
        row = b"    c->r[3] = 0; /* 02001000: 80680000 */\n"
        unit = self.source("code_001.c", b"void f_02001000(Cpu* __restrict c) {\n" + row*256 + b"}\n")
        self.assertEqual(jump_context.adapt(self.root, None, monitor=True), [])
        self.source("code_002.c", b"""void f_02002000(Cpu* __restrict c) {
    c->r[3] = 0; /* mfspr 937 */
}
""")
        jump_context.adapt(self.root, None, monitor=True)
        self.assertIn(b"nexo_monitor_block(0x0000FFFFu)", unit.read_bytes())
        self.assertIn(b"nexo_monitor_block(0x00000101u)", unit.read_bytes())
        self.assertTrue(jump_context.os_monitor("coreinit", "PPCMtmmcr1"))
        self.assertFalse(jump_context.os_monitor("coreinit", "PPCMtpmc5"))

    def test_pipeline_preserves_old_translation_and_revision_suffix(self):
        from core import pipeline

        revision = "131313131313"
        digest = "a" * 64
        module = {"name": "test.rpx", "sha256": digest, "imports": {"coreinit": ["OSLoadContext"]}}
        data = {
            "kind": "base", "title": "Fixture", "title_id": "0005000012345600",
            "version": 1, "files": 1, "modules": [module],
        }
        old = self.root / "Proyectos" / f"0005000012345600-v1-aaaaaaaaaaaa-port02-r{revision}"
        old_code = old / "Codigo"
        old_code.mkdir(parents=True)
        manifest = old_code / "translation.json"
        before = json.dumps({"sha256": digest}).encode()
        manifest.write_bytes(before)
        with (
            patch.object(pipeline.catalog, "inspect", return_value=data),
            patch.object(pipeline.ports, "find_profile", return_value=None),
            patch.object(pipeline, "stamp", return_value=digest),
            patch.object(pipeline, "service_preflight", return_value=True),
            patch.object(pipeline, "publish", side_effect=lambda folder, _: folder),
        ):
            target = pipeline.prepare(
                self.root, self.root, "port", "Folder", None, lambda _: None,
                lambda: False, revision=revision,
            )
        self.assertEqual(target, old.with_name(old.name.replace("-port02", "-port04")))
        self.assertEqual(manifest.read_bytes(), before)
        self.assertTrue(target.is_dir())

    def test_synthetic_imports_reach_the_worker_and_generated_callers(self):
        from tests.test_rpx_tls import tls_executable

        # mfspr r3, UPMC1 (SPR 937), followed by two statically imported calls.
        read_counter = (31 << 26) | (3 << 21) | ((937 & 31) << 16) | ((937 >> 5) << 11) | (339 << 1)
        for first, second, expected in (
            (b"OSSaveContext", b"OSLoadContext", "nexo_load_os(c, imp_coreinit_OSLoadContext);"),
            (b"OSSetPerformanceMonitor", b"OSGetCoreId", "c->r[3] = nexo_read_monitor(937);"),
        ):
            executable = self.root / "sample.rpx"
            out = self.root / first.decode()
            blob = tls_executable(first, second, read_counter)
            executable.write_bytes(blob)
            subprocess.run(
                [
                    sys.executable, "-B", "-c",
                    (
                        "from pathlib import Path; import sys; from core.translate import generate; "
                        "generate(Path(sys.argv[1]), Path(sys.argv[2]), '0005000012345600', sys.argv[3])"
                    ),
                    executable, out, hashlib.sha256(blob).hexdigest(),
                ],
                cwd=Path(__file__).resolve().parents[1], check=True, timeout=30,
            )
            text = "\n".join(f.read_text() for f in out.glob("code_*.c"))
            self.assertIn(expected, text)
            self.assertEqual("setjmp(" in text, first == b"OSSaveContext")
            info = json.loads((out / "translation.json").read_bytes())
            self.assertEqual(info["os_continuations"], jump_context.OS_CONTINUATIONS)
            self.assertEqual(len(info["jump_units"]), 1)

    def test_ghs_and_os_jumps_share_live_chain_and_ignore_unrelated_calls(self):
        extra = b"""void f_02003900(Cpu* __restrict c) {
    c->lr = 0x02003904u; imp_coreinit_OSSaveContext(c);
    c->lr = 0x02003908u; imp_coreinit_OSSaveCoroutine(c);
    c->lr = 0x0200390Cu; imp_coreinit_OSSaveFPUContext(c);
    MUSTTAIL return imp_coreinit_OSLoadCoroutine(c);
}
"""
        unit = self.source("code_001.c", CALLS + RESTORE_BODY + extra)
        self.assertEqual(jump_context.adapt(self.root, PAIR, os_context=True), [unit.name])
        content = unit.read_bytes()
        self.assertEqual(content.count(b"#include <setjmp.h>"), 1)
        self.assertEqual(content.count(b"if (setjmp("), 4)
        self.assertIn(b"nexo_j0.kind = 1;", content)
        self.assertIn(b"nexo_j1.kind = 2;", content)
        self.assertIn(b"nexo_load_os(c, imp_coreinit_OSLoadCoroutine);", content)
        self.assertIn(b"0x0200390Cu; imp_coreinit_OSSaveFPUContext(c);", content)
        self.assertNotIn(b"MUSTTAIL return nexo_load", content)
