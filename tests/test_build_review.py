"""Build checks against synthetic GFD files, a linked image and local session summaries."""

import hashlib
import io
import struct
import tempfile
import unittest
import zlib
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from core import boot_files, build_review, shader_native, shader_prep
from core.locales import spanish


def checkpoint():
    pass


def cancel():
    raise InterruptedError


GFD = struct.pack(">4s7I", b"Gfx2", 32, 7, 1, 2, 0, 0, 0)


def block(kind, data=b""):
    return struct.pack(">4s7I", b"BLK{", 32, 1, 0, kind, len(data), 0, 0) + data


def surface(image=32, mip=8, width=8, levels=2):
    fields = (1, width, 4, 1, levels, 1, 0, 1, image, 0, mip)
    return block(11, struct.pack(">11I", *fields).ljust(0x9C, b"\0"))


END = block(1)
TEXTURE = surface() + block(12, bytes(32)) + block(13, bytes(8))


class AssetChecks(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.game = Path(tmp.name)
        (self.game / "content").mkdir()
        (self.game / "code").mkdir()

    def scan(self, files):
        for name, data in files.items():
            (self.game / name).write_bytes(data)
        return build_review.inspect_assets(self.game, files, checkpoint)

    def test_only_complete_inventoried_content_contributes(self):
        (self.game / "content/unlisted.gfd").write_bytes(GFD + TEXTURE + END)
        data = self.scan(
            {
                "content/image.GTX": GFD
                + TEXTURE
                + surface(16, 0, levels=1)
                + block(12, bytes(16))
                + END,
                "content/program.gsh": GFD + block(5, b"vs") + block(7, b"ps") + END,
                "content/unknown.gfd": b"unknown layout".ljust(32, b"\0"),
                "content/packed.bin": GFD + TEXTURE + END,
                "code/unused.gtx": GFD + TEXTURE + END,
            }
        )
        self.assertEqual(
            data,
            {
                "checked": 2,
                "textures": 2,
                "bytes": 56,
                "largest": 40,
                "stages": 2,
                "suspect": 0,
                "unknown": 1,
                "skipped": 0,
            },
        )

    def test_bad_blocks_discard_partial_totals(self):
        image = block(12, bytes(32))
        for name, invalid in {
            "truncated header": END[:-1],
            "truncated payload": block(7, b"shader")[:-1],
            "missing end": TEXTURE,
            "invalid tag": b"bad!" + END[4:],
            "short descriptor": block(11, bytes(155)) + END,
            "empty width": surface(width=0) + image + block(13, bytes(8)) + END,
            "too many levels": surface(levels=15) + image + block(13, bytes(8)) + END,
            "orphan image": image + END,
            "orphan mip": block(13, bytes(8)) + END,
            "short image": surface() + block(12, bytes(31)) + block(13, bytes(8)) + END,
            "short mip": surface() + image + block(13, bytes(7)) + END,
            "missing mip": surface() + image + END,
            "empty shader": block(7) + END,
        }.items():
            with self.subTest(name=name):
                data = self.scan(
                    {"content/truncated.gfd": GFD + TEXTURE + block(5, b"vs") + invalid}
                )
                self.assertEqual(data["suspect"], 1)
                self.assertEqual(sum(data.values()), 1)

    def test_noncanonical_names_and_missing_files_are_never_read(self):
        for name in ("code/private.gfd", "content/local.gfd"):
            (self.game / name).write_bytes(GFD + TEXTURE + END)
        names = [
            "content/../code/private.gfd",
            "content//local.gfd",
            "content/missing.gfd",
        ]
        with patch.object(Path, "open", side_effect=AssertionError("unexpected read")):
            data = build_review.inspect_assets(self.game, names, checkpoint)
        self.assertEqual(data["checked"], 0)
        self.assertGreaterEqual(data["suspect"], 1)

    def test_file_and_block_budgets_are_independent(self):
        small = GFD + block(5, b"shader") + END
        files = {f"content/{i}.gsh": small for i in range(3)}
        for caps, expected in (
            ({"MAX_FILES": 1}, (1, 2)),
            ({"MAX_BLOCKS": 4}, (2, 1)),
            ({"MAX_PER_FILE": 1}, (0, 3)),
        ):
            with self.subTest(caps=caps), patch.multiple(build_review, **caps):
                data = self.scan(files)
                self.assertEqual((data["checked"], data["skipped"]), expected)
                self.assertEqual(data["stages"], data["checked"])
                self.assertEqual(data["suspect"], 0)

    def test_large_payloads_are_skipped_and_scan_is_cancellable(self):
        raw = GFD + surface(65536, 0, levels=1) + block(12, bytes(65536)) + END
        stream = io.BytesIO(raw)
        with patch.object(stream, "read", wraps=stream.read) as reads:
            build_review._block(stream, len(raw), 16, checkpoint)
        self.assertLessEqual(sum(call.args[0] for call in reads.call_args_list), 256)
        self.assertTrue(all(call.args[0] > 0 for call in reads.call_args_list))
        path = "content/many.gsh"
        (self.game / path).write_bytes(GFD + block(5, b"s") * 256 + END)
        checkpoints = iter([None, None])

        def stop_in_file():
            if next(checkpoints, True):
                cancel()

        with self.assertRaises(InterruptedError):
            build_review.inspect_assets(self.game, [path], stop_in_file)


def source(vertex):
    raw = b"#version 450\nvoid main() {}\n"
    key = shader_prep.glsl_hash(raw, vertex)
    packed = zlib.compress(raw)
    return key, struct.pack("<BBQII", 1, vertex, key, len(packed), len(raw)) + packed


def program(key):
    # A pixel record with empty binding tables and a synthetic DKSH/SPHv4 header.
    code = bytearray(512)
    struct.pack_into("<7I", code, 0, 0x48534B44, 24, 256, 256, 24, 1, 1)
    struct.pack_into("<I", code, 256, 0x1482)
    return (
        shader_native.HEADER
        + struct.pack("<BQ", 4, key)
        + bytes([255]) * 128
        + struct.pack("<BBbbI", 0, 0, -1, -1, len(code))
        + code
    )


class ImageChecks(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        self.nro = self.work / "synthetic.nro"
        (self.work / "content").mkdir()
        name = "content/data.bin"
        (self.work / name).write_bytes(b"fixture")
        inventory = boot_files.pack(
            self.work, {name: hashlib.sha256(b"fixture").hexdigest()}, checkpoint
        )
        key, pixel = source(False)
        seed = b"WGS1" + source(True)[1] + pixel
        self.resources = {"seed": seed, "native": program(key), "files": inventory}
        self.info = {
            "bytes": len(seed),
            "pixel": 1,
            "vertex": 1,
            "native": 1,
            "native_bytes": len(self.resources["native"]),
        }
        self.link()

    def link(self):
        # The executable ends at 0x3000. Appended metadata is outside .rodata.
        image = bytearray(0x3000)
        image[0x10:0x14] = b"NRO0"
        struct.pack_into("<I", image, 0x18, len(image))
        struct.pack_into("<6I", image, 0x20, 0, 0x1000, 0x1000, 0x1000, 0x2000, 0x1000)
        self.symbols = {}
        offset = 0x1000
        for key, ext in (("seed", "wgs"), ("native", "wdk"), ("files", "files")):
            data = self.resources[key]
            (self.work / f"coffee.{ext}").write_bytes(data)
            self.symbols[key + "_start"] = offset
            image[offset : offset + len(data)] = data
            self.symbols[key + "_end"] = offset + len(data)
            offset = (offset + len(data) + 7) & ~7
        self.nro.write_bytes(image)

    def check(self, tick=checkpoint):
        names = "\r\n".join(
            f"{address:016x} R coffee_{name}" for name, address in self.symbols.items()
        )
        return build_review.check_image(self.nro, names, self.work, self.info, tick)

    def test_accepts_matching_resources_and_empty_optional_data(self):
        self.assertEqual(self.check(), {"embedded": True, "inventory": True})
        self.resources.update(seed=b"WGS1", native=b"", files=b"")
        self.info.update(bytes=4, pixel=0, vertex=0, native=0, native_bytes=0)
        self.link()
        self.assertEqual(self.check(), {"embedded": True, "inventory": False})
        with self.assertRaises(InterruptedError):
            self.check(cancel)

    def test_rejects_changed_embedded_bytes_in_each_span(self):
        original = self.nro.read_bytes()
        for key in self.resources:
            with self.subTest(key=key):
                damaged = bytearray(original)
                damaged[self.symbols[key + "_end"] - 1] ^= 1
                self.nro.write_bytes(damaged)
                with self.assertRaises(ValueError) as error:
                    self.check()
                self.assertEqual(
                    str(error.exception), spanish("diagnostics", "quality.image")
                )

    def test_identical_bytes_do_not_bypass_format_and_count_checks(self):
        for key, index in (("seed", 0), ("native", -256), ("files", -1)):
            with self.subTest(key=key):
                original = self.resources[key]
                damaged = bytearray(original)
                damaged[index] ^= 1
                self.resources[key] = bytes(damaged)
                self.link()
                with self.assertRaises(ValueError):
                    self.check()
                self.resources[key] = original
        self.link()
        for key, count in self.info.copy().items():
            with (
                self.subTest(count=key),
                patch.dict(self.info, {key: count + 1}),
                self.assertRaises(ValueError),
            ):
                self.check()

    def test_rejects_missing_or_misplaced_symbols_and_truncated_image(self):
        with patch.dict(self.symbols):
            del self.symbols["seed_start"]
            with self.assertRaises(ValueError):
                self.check()
        original = self.nro.read_bytes()
        for start in (0x100, 0x2000, 0x3000):
            with self.subTest(offset=start):
                image = bytearray(original)
                end = start + len(self.resources["seed"])
                image[start:end] = self.resources["seed"]
                self.nro.write_bytes(image)
                with (
                    patch.dict(self.symbols, seed_start=start, seed_end=end),
                    self.assertRaises(ValueError),
                ):
                    self.check()
        self.nro.write_bytes(original[:-1])
        with self.assertRaises(ValueError):
            self.check()

    def test_rejects_resources_over_their_individual_limits(self):
        for module, attribute, key in (
            (shader_native, "MAX_DATA", "seed"),
            (build_review, "MAX_NATIVE", "native"),
            (boot_files, "LIMIT", "files"),
        ):
            with (
                self.subTest(key=key),
                patch.object(module, attribute, len(self.resources[key]) - 1),
                self.assertRaises(ValueError),
            ):
                self.check()


PIN = "a" * 64
SPEC = {"sha256": PIN, "log_profile": "sample"}


def journal(*sessions):
    folder = Path("private/session.log")
    return SimpleNamespace(
        by_profile={
            "sample": {
                i: (row, binding, folder) for i, (row, binding) in enumerate(sessions)
            },
            "other": {0: ({"status": "fatal"}, PIN, folder)},
        }
    )


def quality(history=None, **options):
    spec = dict(SPEC, image_check={"embedded": True, "inventory": True}, **options)
    assets = build_review.inspect_assets(None, (), checkpoint)
    return {"quality": build_review.make(spec, assets, history)}


class BuildEvidence(unittest.TestCase):
    def test_only_exact_profile_and_executable_bindings_are_counted(self):
        bad = {
            "status": "fatal",
            "gpu": {"queue_fault": True, "error": "private text"},
            "texture_uploads": {"failed": 20},
            "hitches": {"count": 90},
            "shader_hitches": {"count": 30},
            "gx2_formats": ["unknown"],
            "fps": {"samples": 90, "mean": 18.346},
        }
        history = journal(
            (bad, PIN),
            ({"status": "branch", "gpu": {"driver_abort": True}}, PIN),
            ({"status": "crash", "shader_hitches": {"count": 2}}, PIN),
            ({"status": "exit", "fps": {"samples": 100, "mean": 59.976}}, PIN),
            (bad, "ambiguous"),
            (bad, None),
            (bad, "b" * 64),
        )
        self.assertEqual(
            build_review.observations(history, SPEC),
            {
                "sessions": 4,
                "exits": 1,
                "crashes": 3,
                "gpu": 2,
                "uploads": 1,
                "hitches": 2,
                "formats": 1,
                "min_fps": 18.35,
                "max_fps": 59.98,
            },
        )
        for spec in (
            {},
            {"sha256": PIN},
            {"log_profile": "sample"},
            dict(SPEC, sha256="ambiguous"),
        ):
            with self.subTest(spec=spec):
                self.assertFalse(any(build_review.observations(history, spec).values()))

    def test_invalid_fps_samples_do_not_create_a_range(self):
        history = journal(
            *(
                (
                    {
                        "fps": {"samples": samples, "mean": mean},
                        "gpu": None,
                        "hitches": "unknown",
                    },
                    PIN,
                )
                for samples, mean in (
                    (0, 60),
                    (True, 1),
                    (12, False),
                    (10, -1),
                    (3, float("nan")),
                    (1, float("inf")),
                    (4, "60"),
                    (20, 10001),
                )
            )
        )
        observed = build_review.observations(history, SPEC)
        self.assertEqual(observed["sessions"], 8)
        self.assertNotIn("min_fps", observed)
        self.assertNotIn("max_fps", observed)
        self.assertEqual(observed["gpu"], 0)

    def test_reports_distinguish_pc_checks_from_console_testing(self):
        port = quality()
        en = build_review.describe(port, "en")
        self.assertIn("PC checks complete", en)
        self.assertIn("Console test required", en)
        self.assertIn("No prior sessions", en)
        self.assertIn("No shaders prepared", en)
        es = build_review.describe(port, "es")
        for key in ("title", "ok", "console", "verified", "nodata", "noshader", "none"):
            self.assertIn(spanish("reports", "quality." + key), es)
        self.assertNotIn("PC checks complete", es)

    def test_localized_warnings_and_brief_omit_private_data(self):
        history = journal(
            (
                {
                    "status": "fatal",
                    "fps": {"samples": 2, "mean": 24.5},
                    "gpu": {"error": "<private>"},
                    "path": "private",
                },
                PIN,
            )
        )
        port = quality(
            history,
            shader_sources={
                "vertex": 2,
                "pixel": 3,
                "native": 4,
                "recovered": 2,
                "skipped": 1,
            },
            adapted_services={"private": "filesystem", "other": "audio"},
        )
        q = port["quality"]
        q["assets"].update(
            checked=1, textures=3, largest=3 << 19, suspect=1, unknown=2, skipped=1
        )
        q["image"]["inventory"] = False
        self.assertEqual(q["limited"], 1)
        en = build_review.describe(port, "en")
        self.assertIn("Review recommended", en)
        self.assertIn("1.5 MiB", en)
        self.assertIn("4 of 5", en)
        self.assertIn("24.5 to 24.5 FPS", en)
        self.assertIn("2 recovered", en)
        es = build_review.describe(port, "es")
        for key, args in (
            ("status", ()),
            ("noindex", ()),
            ("scan", (1, 3, 1.5)),
            ("excluded", (1, 3)),
            ("services", (1,)),
            ("stages", (4, 5, 2)),
            ("dropped", (1,)),
            ("history", (1, 1, 1, 0, 0, 0)),
            ("fps", (24.5, 24.5)),
        ):
            self.assertIn(spanish("reports", "quality." + key, *args), es)
        for lang, status in (
            ("en", "Review recommended"),
            ("es", spanish("reports", "quality.status")),
        ):
            brief = build_review.describe(port, lang, brief=True)
            self.assertIn(status, brief)
            self.assertIn("GPU 4/5", brief)
            self.assertNotIn("<", brief)
            for private in ("private", PIN, "session.log"):
                self.assertNotIn(private, en + es + brief)

    def test_invalid_or_legacy_manifests_are_not_rendered(self):
        q = quality()["quality"]
        for invalid in (
            {},
            {"quality": []},
            {"quality": dict(q, schema=True)},
            {"quality": dict(q, schema=2)},
            {"quality": dict(q, skipped=-1)},
            {"quality": dict(q, stages=4097)},
            {"quality": dict(q, native=1)},
            {"quality": dict(q, recovered=1)},
            {"quality": dict(q, limited="<payload>")},
            {"quality": dict(q, image={"embedded": True, "inventory": 1})},
            {"quality": dict(q, history=dict(q["history"], min_fps=60, max_fps=30))},
            {
                "quality": dict(
                    q, history=dict(q["history"], min_fps=float("nan"), max_fps=30)
                )
            },
            {"quality": dict(q, assets=dict(q["assets"], textures=True))},
        ):
            with self.subTest(port=invalid):
                for brief in (False, True):
                    self.assertEqual(
                        build_review.describe(invalid, "en", brief=brief), ""
                    )
