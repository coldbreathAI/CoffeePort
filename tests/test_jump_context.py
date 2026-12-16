"""Synthetic PPC functions and generated C excerpts. No native compiler needed."""

import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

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
