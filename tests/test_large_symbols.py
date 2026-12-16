"""Synthetic Cafe modules. Test both independent readers and the translation worker."""

import hashlib
import json
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from core import automatic, build, rpx, translate
from vendor.rpx import Rpx

ENTRY = 0x02001000


def image(sections, compressed=False):
    """Make a small Cafe ELF with indexed sections beginning at index 2."""
    names = bytearray(b"\0.shstrtab\0")
    offsets = []
    for label, *_ in sections:
        offsets.append(len(names))
        names.extend(label.encode("ascii") + b"\0")
    count = len(sections) + 2
    result = bytearray(
        struct.pack(
            ">16sHHIIIIIHHHHHH",
            b"\x7fELF\x01\x02\x01\xca\xfe",
            0xFE01,
            20,
            1,
            ENTRY,
            0,
            52,
            0,
            52,
            0,
            0,
            40,
            count,
            1,
        )
    )
    result.extend(bytes(count * 40))
    for i, (offset, section) in enumerate(
        zip(
            [1, *offsets],
            [(".shstrtab", 3, names), *sections],
            strict=True,
        ),
        1,
    ):
        label, kind, payload, *fields = section
        link, target = fields or (0, 0)
        flags = 6 if label == ".text" else 0
        if compressed:
            flags |= 0x08000000
            payload = struct.pack(">I", len(payload)) + zlib.compress(payload)
        struct.pack_into(
            ">10I",
            result,
            52 + i * 40,
            offset,
            kind,
            flags,
            ENTRY if flags & 4 else 0,
            len(result),
            len(payload),
            link,
            target,
            4,
            {2: 16, 4: 12}.get(kind, 0),
        )
        result.extend(payload)
    return result


def program(
    *,
    debug=b"debug",
    copies=1,
    refs=((1, 10), (2, 10)),
    second=False,
    rel=False,
    compressed=False,
    bad_offset=None,
    terminate=True,
):
    strings = b"\0$UNDEF\0$UNDEF-long\0Draw\0Unused\0OSGetTime\0Other\0" + debug
    debug_start = len(strings) - len(debug)
    if terminate:
        strings += b"\0"

    def symbol(name, section, address=0, kind=2):
        index = name if isinstance(name, int) else strings.index(name + b"\0")
        return struct.pack(">IIIBBH", index, address, 0, kind, 0, section)

    def relocations(pairs):
        return b"".join(
            struct.pack(">IIi", ENTRY + 4 * i, n << 8 | t, 0)
            for i, (n, t) in enumerate(pairs)
        )

    # Deliberately alias slots 2 and 3. Only the referenced symbol's name is used.
    symbols = (
        bytes(16)
        + symbol(b"$UNDEF", 0)
        + symbol(b"Draw", 5, 0xC0000008)
        + symbol(b"Unused", 5, 0xC0000008)
        + symbol(b"$UNDEF-long", 2)
        + symbol(0, 5, kind=3)
        + symbol(b"OSGetTime", 7, 0xC0001008)
        + symbol(debug_start if bad_offset is None else bad_offset, 2) * copies
    )
    sections = [
        (".text", 1, struct.pack(">III", 0x48000001, 0x48000001, 0x4E800020)),
        (".strtab", 3, strings),
        (".symtab", 2, symbols, 3, 0),
        (".fimport_gx2", 0x80000002, bytes(24)),
        (".rela.text", 4, relocations(refs), 4, 2),
        (".fimport_coreinit", 0x80000002, bytes(24)),
    ]
    if second:
        symbols2 = (
            bytes(16)
            + symbol(b"OSGetTime", 7, 0xC0001008)
            + symbol(b"Other", 5, 0xC0000048)
        )
        sections.extend(
            [
                (".symtab.other", 2, symbols2, 3, 0),
                (".rela.other", 4, relocations([(1, 1)]), 8, 2),
            ]
        )
    if rel:
        sections.append((".rel.unresolved", 9, bytes(8), 4, 2))
    return image(sections, compressed)


class Fixture(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def write(self, payload, name="Main.rpx"):
        path = self.root / name
        path.write_bytes(payload)
        return path


class LargeSymbols(Fixture):
    def test_large_local_name_inventory_and_exact_undef(self):
        # A few hundred KiB of symbols represent over 24 MiB of repeated debug names.
        path = self.write(program(debug=b"D" * 1024, copies=25000, compressed=True))
        with self.assertRaisesRegex(ValueError, "aggregate name budget"):
            Rpx(path, limits=dict(translate.LIMITS, translation_names=False))
        obj = Rpx(path, limits=translate.LIMITS)
        self.assertEqual(obj.symbols[1].name, "$UNDEF")
        self.assertEqual(obj.symbols[4].name, "")
        self.assertEqual(obj.symbols[-1].name, "")
        self.assertEqual(obj.symbols[2].name, "Draw")
        self.assertLess(obj._name_bytes, 1024)
        self.assertEqual(
            obj.buffer_sha256, hashlib.sha256(path.read_bytes()).hexdigest()
        )

    def test_worker_preserves_undefined_call_and_discards_unused_slot(self):
        path = self.write(program(debug=b"L" * 1024, copies=25000, compressed=True))
        build.generate_c(
            path,
            self.root,
            "00050000EE112233",
            build.digest(path),
            lambda _: None,
            lambda: False,
        )
        out = self.root / "Codigo"
        imports = json.loads((out / "imports.json").read_text("utf-8"))
        self.assertEqual([row["name"] for row in imports], ["Draw"])
        text = "".join(p.read_text("utf-8") for p in out.glob("code_*.c"))
        self.assertIn("call to undefined symbol", text)
        self.assertIn("imp_gx2_Draw", text)
        self.assertNotIn("imp_gx2_Unused", text)

    def test_local_names_remain_bounded_and_terminated(self):
        for kwargs in (
            {"debug": b"a" * 1025},
            {"bad_offset": 0xFFFFFFFF},
            {"terminate": False},
        ):
            with (
                self.subTest(kwargs=kwargs),
                self.assertRaisesRegex(ValueError, "RPX name"),
            ):
                Rpx(self.write(program(**kwargs)), limits=translate.LIMITS)

    def test_kept_names_and_section_limits(self):
        path = self.write(program(compressed=True))
        budget = Rpx(path, limits=translate.LIMITS)._name_bytes
        exact = Rpx(path, limits=dict(translate.LIMITS, name_bytes=budget))
        self.assertEqual(exact.symbols[-1].name, "")
        for key, maximum, why in [
            ("name_bytes", budget - 1, "aggregate name budget"),
            ("symbols", 7, "symbol count"),
            ("relocations", 1, "relocation count"),
            ("sections", 7, "section count"),
            ("inflated", 20, "inflated"),
            ("file", path.stat().st_size - 1, "size limit"),
        ]:
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, why):
                Rpx(path, limits=dict(translate.LIMITS, **{key: maximum}))

    def test_inspection_and_translation_agree_for_each_symbol_table(self):
        all_names = {"Draw", "Unused", "OSGetTime"}
        cases = [
            ({"refs": ()}, all_names),
            ({"refs": [(0, 1), (2, 0)]}, all_names),
            ({"refs": [(4, 1)]}, set()),
            ({"refs": [(5, 1)]}, {"Draw", "Unused"}),
            ({"refs": [(2, 10)]}, {"Draw"}),
            ({"refs": [(2, 10)], "rel": True}, all_names),
            ({"refs": [(2, 10)], "second": True}, {"Draw", "OSGetTime"}),
            ({"refs": [(2, 10)], "second": True, "rel": True}, all_names),
        ]
        for kwargs, expected in cases:
            with self.subTest(kwargs=kwargs):
                path = self.write(program(**kwargs))
                inventory = rpx.inspect_rpx(path)["imports"]
                self.assertEqual(
                    {name for names in inventory.values() for name in names}, expected
                )
                obj = Rpx(path, limits=translate.LIMITS)
                translate.select_imports(obj)
                selected = {s.name for s in obj.symbols if s.import_lib and s.type != 3}
                self.assertEqual(selected, expected)

    def test_padding_and_relocations_stay_within_their_table(self):
        blob = program(refs=[(2, 10), (0, 0)], second=True)
        obj = Rpx(self.write(blob), limits=translate.LIMITS)
        self.assertEqual([s.table for _, _, _, s, _ in obj.relocs], [4, 4, 8])
        self.assertEqual([s.ordinal for _, _, _, s, _ in obj.relocs], [2, 0, 1])
        self.assertTrue(obj.symbols[5].anonymous)
        self.assertEqual(obj.relocs[-1][3].name, "OSGetTime")
        # Index 3 exists in .symtab but not .symtab.other.
        bad = bytearray(blob)
        struct.pack_into(">I", bad, len(bad) - 8, 3 << 8 | 1)
        with self.assertRaisesRegex(ValueError, "invalid symbol"):
            Rpx(self.write(bad), limits=translate.LIMITS)
        struct.pack_into(">I", blob, 52 + 9 * 40 + 24, 3)
        with self.assertRaisesRegex(ValueError, "missing its symbol table"):
            Rpx(self.write(blob), limits=translate.LIMITS)


def export_table(*names):
    # Cafe pads the string table to an alignment boundary.
    raw = bytearray(struct.pack(">II", len(names), 0x11223344) + bytes(8 * len(names)))
    for i, name in enumerate(names):
        struct.pack_into(">II", raw, 8 + 8 * i, ENTRY + i * 4, len(raw))
        raw += name + b"\0"
        raw += bytes(-len(raw) % 4)
    return raw + bytes(16)


class LibraryDecision(Fixture):
    def setUp(self):
        super().setUp()
        self.module = {
            "name": "Main.rpx",
            "sha256": "a" * 64,
            "architecture": "PowerPC 32-bit big-endian",
            "imports": {"gx2": ["GX2SwapScanBuffers"]},
            "dynamic_modules": ["erreula"],
        }
        self.kit = {
            "exports": [
                "imp_gx2_GX2SwapScanBuffers",
                "imp_erreula_First",
                "imp_erreula_Next",
            ],
            "dynamic_exports": ["imp_erreula_First", "imp_erreula_Next"],
        }

    def library(self, payload, *, compressed=False, extra=()):
        sections = [(".fexports", 0x80000001, payload), *extra]
        path = self.write(image(sections, compressed), "erreula.rpl")
        return dict(rpx.inspect_rpx(path), name=path.name)

    def bind(self, library):
        data = {
            "kind": "base",
            "title_id": "00050000EE112233",
            "version": 1,
            "modules": [self.module, library],
        }
        return automatic.bind(self.kit, data, self.module)

    def test_padded_uncompressed_and_compressed_exports(self):
        for packed in (True, False):
            with self.subTest(packed=packed):
                library = self.library(
                    export_table(b"Next", b"First"), compressed=packed
                )
                self.assertEqual(library["function_exports"], ["First", "Next"])
                self.assertIsNotNone(self.bind(library))

    def test_unresolved_or_unidentified_libraries_stay_pending(self):
        both = self.library(export_table(b"First", b"Next"))
        self.assertIsNone(self.bind(self.library(export_table(b"First", b"Missing"))))
        self.assertIsNone(self.bind(dict(both, name="other.rpl")))
        for field in ("exports", "dynamic_exports"):
            with self.subTest(field=field):
                missing = self.kit[field].pop()
                self.assertIsNone(self.bind(both))
                self.kit[field].append(missing)
        self.module["dynamic_modules"] = []
        self.assertIsNone(self.bind(both))

    def test_ambiguous_or_malformed_tables_never_qualify(self):
        valid = export_table(b"First")
        for section in (".dexports", ".fexports"):
            with self.subTest(section=section):
                self.assertIsNone(
                    self.bind(self.library(valid, extra=[(section, 0x80000001, valid)]))
                )
        for invalid in (
            bytes(8),
            export_table(b"First", b"First"),
            export_table(b"illegal name"),
            valid[:12] + bytes(4) + valid[16:],
            valid[:12] + b"\xff" * 4 + valid[16:],
            valid[:12],
            valid + bytes(1 << 20),
        ):
            with self.subTest(size=len(invalid)):
                self.assertIsNone(self.bind(self.library(invalid, compressed=True)))
