"""Tablas de saltos PowerPC sintéticas en memoria, sin RPX ni archivos de juegos."""

import struct
import sys
import unittest
from types import SimpleNamespace
from unittest.mock import patch

# Los módulos del recompilador añaden sus directorios al inicio de sys.path.
with patch.object(sys, "path", sys.path.copy()):
    from vendor.recomp import analyze, recomp


TEXT = 0x02010000
NOP = 0x60000000
BLR = 0x4E800020
BCTR = 0x4E800420
MTCTR_R6 = 0x7CC903A6
MTCTR_R7 = 0x7CE903A6


def branch(delta):
    return 0x48000000 | (delta & 0x03FFFFFC)


def program(words, refs, entry=TEXT):
    """Simula sólo el lector ELF. Program recibe palabras big-endian y reubicaciones."""
    data = struct.pack(f">{len(words)}I", *words)
    text = SimpleNamespace(addr=TEXT, data=data, size=len(data))
    relocs = []
    for site, section, kind, target in refs:
        symbol = SimpleNamespace(import_lib=None, value=target)
        relocs.append((SimpleNamespace(name=section), site, kind, symbol, 0))
    image = SimpleNamespace(by_name={".text": text}, relocs=relocs, entry=entry)
    with patch.object(analyze, "Rpx", return_value=image):
        return analyze.Program("synthetic.rpx")


def fixture(count=16, distance=48, prefix=16):
    """Devuelve instrucciones, dirección de tabla y reubicación del inmediato."""
    base = TEXT + prefix + distance
    words = [NOP] * ((base - TEXT) // 4)
    words[prefix // 4] = 0x38C60000 | (base & 0xFFFF)  # addi r6,r6,lo
    words[prefix // 4 + 1] = 0x90A30008  # stw r5,8(r3)
    words[prefix // 4 + 2] = MTCTR_R6
    words[-2] = 0x8143000C  # lwz r10,12(r3)
    words[-1] = BCTR
    # Las dos primeras entradas comparten destino. El resto apunta a casos distintos.
    for index in range(count):
        target = count + max(0, index - 1)
        words.append(branch(4 * (target - index)))
    words.extend([BLR] * max(1, count))
    return words, base, [(TEXT + prefix + 2, ".text", analyze.R_PPC_ADDR16_LO, base)]


class TestJumpTables(unittest.TestCase):
    def assert_rejected(self, words, base, refs, entry=TEXT):
        p = program(words, refs, entry)
        entries = p.discover()
        self.assertEqual(p.jump_tables, {})
        self.assertIn(base, entries)
        return entries

    def test_scheduled_dispatch_emits_all_sixteen_cases(self):
        words, base, refs = fixture()
        self.assertEqual(base - refs[0][0], 46)
        p = program(words, refs)
        self.assertEqual(p.discover(), [TEXT])
        self.assertEqual(p.jump_tables, {base - 4: (base, 16)})
        # Comprobar la salida del generador además del reconocimiento de la tabla.
        engine = recomp.Recompiler.__new__(recomp.Recompiler)
        engine.p = p
        engine.entries = set(p.entries)
        engine._fixpoint()
        engine.cur_start = engine.func_of(base - 4)
        engine.cur_end = engine.func_end(engine.cur_start)
        engine.labels = set()
        code = engine.indirect_jump(base - 4)
        self.assertEqual(engine.labels, set(range(base, base + 64, 4)))
        self.assertEqual(code.count("case "), 16)
        for pc in engine.labels:
            self.assertIn(f"case 0x{pc:08X}u: goto L_{pc:08X};", code)

    def test_unrelated_virtual_call_preserves_adjacent_thunks(self):
        words = [0x81830004, 0x80CC0008, MTCTR_R6, BCTR, branch(8), branch(8), BLR, BLR]
        base = TEXT + 16
        refs = [
            (0x10000000 + i, ".rodata", analyze.R_PPC_ADDR32, base + i) for i in (0, 4)
        ]
        self.assertEqual(
            self.assert_rejected(words, base, refs), [TEXT, base, base + 4]
        )

    def test_dispatch_requires_matching_address_and_control_flow(self):
        for name, delta, insn in (
            ("missing addi", -48, NOP),
            ("li instead of addi", -48, 0x38C00040),
            ("lwz overwrites r6 before mtctr", -44, 0x80C30008),
            ("addi overwrites r6 before mtctr", -44, 0x38C70004),
            ("ori overwrites r6 via RA", -44, 0x60E60001),
            ("unknown GPR effects before mtctr", -44, 0x7CE63B78),
            ("wrong source", -40, MTCTR_R7),
            ("missing mtctr", -40, NOP),
            ("overwritten CTR", -8, MTCTR_R7),
            ("conditional branch", -12, 0x41820008),
            ("unconditional branch", -12, branch(8)),
            ("return", -12, BLR),
            ("not bctr", -4, BLR),
        ):
            with self.subTest(name=name):
                words, base, refs = fixture()
                words[(base + delta - TEXT) // 4] = insn
                self.assert_rejected(words, base, refs)

    def test_independent_loads_and_reuse_after_mtctr(self):
        for insn in (0x80E30008, 0x60C70001, 0xC0C30008):  # lwz r7, ori r7,r6, lfs f6
            with self.subTest(insn=hex(insn)):
                words, base, refs = fixture()
                words[(base - 44 - TEXT) // 4] = insn
                words[(base - 8 - TEXT) // 4] = 0x80C30008  # lwz r6 tras mtctr
                p = program(words, refs)
                self.assertEqual(p.discover(), [TEXT])
                self.assertEqual(p.jump_tables, {base - 4: (base, 16)})

    def test_non_table_relocations_preserve_entry(self):
        words, base, refs = fixture()
        for section, kind in (
            (".rodata", analyze.R_PPC_ADDR16_LO),
            (".text", analyze.R_PPC_ADDR32),
        ):
            with self.subTest(section=section, kind=kind):
                self.assert_rejected(words, base, [(refs[0][0], section, kind, base)])
        self.assert_rejected(
            words, base, refs + [(0x10000000, ".rodata", analyze.R_PPC_ADDR32, base)]
        )

    def test_address_taken_slots_and_direct_calls_stay_reachable(self):
        for offset in (0, 4, 60):
            for kind in ("entry", "call", "pointer"):
                with self.subTest(offset=offset, kind=kind):
                    words, base, refs = fixture()
                    target = base + offset
                    if kind == "call":
                        words[0] = branch(target - TEXT) | 1
                    if kind == "pointer":
                        refs.append(
                            (0x10000000, ".rodata", analyze.R_PPC_ADDR32, target)
                        )
                    entries = self.assert_rejected(
                        words, base, refs, target if kind == "entry" else TEXT
                    )
                    self.assertIn(target, entries)

    def test_only_relative_non_linking_branches_with_in_text_targets(self):
        for count in (0, 1):
            with self.subTest(count=count):
                self.assert_rejected(*fixture(count=count))
        for name, insn in (
            ("absolute", branch(8) | 2),
            ("link", branch(8) | 1),
            ("below text", branch(-0x100)),
            ("past text", branch(0x100)),
        ):
            with self.subTest(name=name):
                words, base, refs = fixture(count=2)
                words[(base - TEXT) // 4 + 1] = insn
                self.assert_rejected(words, base, refs)

    def test_lookback_limit_and_text_end(self):
        words, base, refs = fixture(count=2, distance=128, prefix=0)
        # Dos saltos hacia atrás al final exacto del segmento.
        words[-4:] = [branch(TEXT - base), branch(TEXT - base - 4)]
        p = program(words, refs)
        p.discover()
        self.assertEqual(p.jump_tables, {base - 4: (base, 2)})
        self.assert_rejected(*fixture(count=2, distance=132))

    def test_unaligned_table_and_missing_predecessor(self):
        words, base, refs = fixture()
        for target in (TEXT, base + 2):
            with self.subTest(target=target):
                self.assert_rejected(words, target, [(*refs[0][:3], target)])

    def test_legacy_compare_limits_run_of_branches(self):
        words, base, refs = fixture(count=8, distance=28)
        words[0] = 0x28040003  # cmplwi r4,3
        p = program(words, refs)
        self.assertEqual(p.discover(), [TEXT])
        self.assertEqual(p.jump_tables, {base - 4: (base, 4)})

    def test_legacy_near_text_start_does_not_read_wrapped_negative_indices(self):
        words, base, refs = fixture(count=3, distance=20, prefix=0)
        words[-1] = 0x2804007F
        p = program(words, refs)
        self.assertEqual(p.discover(), [TEXT])
        self.assertEqual(p.jump_tables, {base - 4: (base, 3)})
