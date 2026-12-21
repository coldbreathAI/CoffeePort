"""Offline dynamic-import repairs with synthetic sessions and isolated projects."""

import hashlib
import io
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from core import automatic, pipeline, ports, review, session_report, tasks
from core.build import digest, read, store
from tests.spanish import ES

CREATE = (
    "ErrEulaCreate__3RplFPUcQ3_2nn7erreula10RegionTypeQ3_2nn7erreula8LangTypeP8FSClient"
)
DESTROY = "ErrEulaDestroy__3RplFv"
KEY = "erreula_dynamic"
LABELS = ["Error dialog", ES["error_dialog"]]
PROFILE = "Wii U 0005000011111111 v0"
SYMBOL = f"erreula.{CREATE} (func)"
KIT = {
    "type": "automatic",
    "format": 1,
    "release": "0.4.2",
    "hooks": [],
    "exports": [
        "imp_gx2_GX2SwapScanBuffers",
        "imp_erreula_" + CREATE,
        "imp_erreula_" + DESTROY,
        "imp_another_Symbol",
    ],
    "repairs": [
        {"id": KEY, "dynamic": SYMBOL, "fixed": "0.4.2", "labels": LABELS},
    ],
}


def log(release="0.4.0"):
    return (
        f"[nexo] {PROFILE}, Nexo {release}, build Test\n"
        f"[dynload] FindExport(erreula.{CREATE}, func) not implemented\n"
        f"[dynload] FindExport(erreula.{DESTROY}, func) not implemented\n"
        "FATAL: indirect branch to unknown address 00000000 (lr=026E0898 ctr=00000000)\n"
        '[crash] abort() called in thread "guest", frame 0\n'
    )


def session(text):
    raw = text.encode("utf-8")
    return session_report._parse(io.BytesIO(raw), "sample.log", len(raw), lambda: False)


class DynamicDiagnosis(unittest.TestCase):
    def inspect(self, events, **kwargs):
        return review.inspect_sessions(events, dict(KIT, log_profile=PROFILE, **kwargs))

    def test_exact_export_and_startup_fault_deduplicated(self):
        result = self.inspect([session(log()), session(log("0.4.1"))])
        self.assertEqual(result["status"], "available")
        self.assertEqual(result["fixes"], [KEY])
        self.assertEqual(result["labels"][KEY], LABELS)
        self.assertEqual(result["other"], 0)

    def test_missing_evidence_cannot_diagnose_a_null_branch(self):
        for text in (
            log().replace(CREATE, CREATE + "2"),
            log().replace("erreula.", "elsewhere."),
            log().replace(", func)", ", data)"),
            log().replace("ctr=00000000", "ctr=00000001"),
            log().replace("address 00000000", "address 00000001"),
            log().replace("frame 0", "frame 42"),
            log().replace("frame 0", "not recorded"),
            log().split("FATAL")[0],
            log("0.3.8"),
            log("0.4.0-preview"),
            log().replace(", Nexo 0.4.0", ""),
        ):
            with self.subTest(text=text):
                result = self.inspect([session(text)])
                self.assertEqual(result["status"], "unknown")
                self.assertEqual(result["fixes"], [])
                self.assertGreater(result["other"], 0)

    def test_kit_must_supply_exact_export_and_fixed_release(self):
        for changes in (
            {"exports": ["imp_erreula_" + CREATE + "_extra"]},
            {"exports": []},
            {"type": "integrated"},
            {"release": "0.4.1"},
            {"release": "unknown"},
            {"repairs": []},
        ):
            with self.subTest(changes=changes):
                result = self.inspect([session(log())], **changes)
                self.assertEqual(result["status"], "unknown")
                self.assertEqual(result["fixes"], [])

    def test_only_covered_symbols_can_be_discounted(self):
        event = session(log())
        result = self.inspect([event], exports=["imp_erreula_" + CREATE])
        self.assertEqual(result["fixes"], [KEY])
        self.assertEqual(result["other"], 1)
        for unrelated in (
            "erreula.NoSuchCall (func)",
            "another.Symbol (func)",
            "erreula.data (data)",
        ):
            with self.subTest(unrelated=unrelated):
                event = session(log())
                event["dynamic_imports"].append(unrelated)
                event["gx2_formats"] = ["0x23"]
                result = self.inspect([event])
                self.assertEqual(result["other"], 2)
                self.assertEqual(result["fixes"], [KEY])

    def test_recurrence_takes_precedence_over_a_clean_exit(self):
        exit_log = (
            f"[nexo] {PROFILE}, Nexo 0.4.2, build Test\n"
            + "[dk] 30.0 fps\n" * 3
            + "[game] exit(0)\n"
        )
        events = [session(log()), session(exit_log)]
        self.assertEqual(self.inspect(events)["status"], "observed")
        for release in ("0.4.2", "0.4.3"):
            result = self.inspect([*events, session(log(release))])
            self.assertEqual(result["status"], "regression")
            self.assertEqual(result["repeated"], [KEY])


class DynamicDelivery(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.out = root / "library"
        self.log = root / "sample.log"
        self.log.write_text(log(), encoding="utf-8")
        self.project = (
            self.out / "Proyectos" / "0005000011111111-v0-0123456789ab-port02"
        )
        self.project.mkdir(parents=True)
        self.game = self.out / "Datos" / "game"
        (self.game / "code").mkdir(parents=True)
        rpx = self.game / "code" / "fixture.rpx"
        rpx.write_bytes(b"synthetic module")
        module = {
            "architecture": "PowerPC 32-bit big-endian",
            "name": rpx.name,
            "sha256": digest(rpx),
            "imports": {"gx2": ["GX2SwapScanBuffers"]},
        }
        self.data = {
            "kind": "base",
            "title": "Sample",
            "title_id": "0005000011111111",
            "version": 0,
            "modules": [module],
            "translation": {
                "functions": 1,
                "sha256": digest(rpx),
                "library_sha256": "a" * 64,
            },
            "data_path": "../../Datos/game",
            "files_sha256": pipeline.verify_files(
                self.game, self.project, lambda s: None, lambda: False
            ),
            "bytes": rpx.stat().st_size,
            "port": {"status": "ready", "engine": "generic", "version": "0.4.0"},
        }
        store(self.project / "manifest.json", self.data)
        kit = root / "kits" / "fixture"
        kit.mkdir(parents=True)
        (kit / "sample.o").write_bytes(b"test")
        raw = dict(KIT, files={"sample.o": digest(kit / "sample.o")})
        store(kit / "runtime.json", raw)
        self.identity = digest(kit / "runtime.json")
        self.kit = kit.rename(kit.with_name(self.identity))
        self.enterContext(patch.object(ports, "KITS", self.kit.parent))
        self.enterContext(patch.object(ports, "ALLOWED", {self.identity}))
        self.spec = automatic.bind(raw, self.data, module)

    def deliver(self, project):
        folder = self.spec["title"]
        build = project / "Switch2"
        build.mkdir(parents=True)
        update = build / f"{folder}-Switch2-0.4.2-actualizacion.zip"
        full = build / f"{folder}-Switch2-0.4.2-completo-privado.zip"
        full.write_bytes(b"full archive placeholder")
        nro = b"synthetic executable"
        with zipfile.ZipFile(update, "x") as archive:
            archive.writestr("LEEME.txt", "Example")
            archive.writestr(f"switch/CoffeePort/games/{folder}/{folder}.nro", nro)
        checksum = hashlib.sha256(nro).hexdigest()
        store(
            build / "compilacion.json",
            {
                "signature": {
                    "sd_prefix": f"switch/CoffeePort/games/{folder}/",
                    "kit": self.identity,
                    "files": self.data["files_sha256"],
                    "library": self.data["translation"]["library_sha256"],
                },
                "profile": PROFILE,
                "release": "0.4.2",
                "update": update.name,
                "update_sha256": digest(update),
                "nro_sha256": checksum,
            },
        )
        port = dict(
            self.data["port"],
            version="0.4.2",
            nro_sha256=checksum,
            zip=str(full),
            update_zip=str(update),
        )
        store(project / "manifest.json", dict(self.data, port=port))
        return update

    def check(self, mode="repair"):
        [report] = tasks.run_task(
            self.log, self.out, mode, lambda s: None, lambda: False
        )
        [state] = report["checks"]
        return state

    def test_one_rpx_and_a_system_rpl_with_null_main_module(self):
        module = self.data["modules"][0]
        module["dynamic_modules"] = ["erreula"]
        self.data["main_module"] = None
        self.data["modules"].append(
            {"name": "erreula.rpl", "sha256": "e" * 64, "function_exports": [CREATE]}
        )
        store(self.project / "manifest.json", self.data)
        with patch.object(
            ports,
            "engines",
            return_value=[
                (self.kit, dict(KIT, dynamic_exports=["imp_erreula_" + CREATE]))
            ],
        ):
            self.assertEqual(self.check("logs")["status"], "available")

    def test_two_executables_without_a_main_module_stay_ambiguous(self):
        self.data["main_module"] = None
        self.data["modules"].append(
            dict(self.data["modules"][0], name="other.rpx", sha256="b" * 64)
        )
        store(self.project / "manifest.json", self.data)
        self.assertEqual(self.check("logs")["status"], "unsupported")
        self.data["main_module"] = "fixture.rpx"
        store(self.project / "manifest.json", self.data)
        self.assertEqual(self.check("logs")["status"], "available")

    def test_rebuild_once_then_reuse_the_separate_revision(self):
        old = digest(self.project / "manifest.json")
        rev = review.revision_id(self.spec)
        new = self.project.with_name(self.project.name + "-r" + rev)

        def fake_build(source, output, mode, *_args, **kwargs):
            self.assertEqual((source, output, mode), (self.game, self.out, "port"))
            self.assertEqual(kwargs, {"expected": self.spec["sha256"], "revision": rev})
            self.deliver(new)
            return [new / "Informe.html"]

        with patch.object(pipeline, "process", side_effect=fake_build) as build:
            self.assertEqual(self.check("logs")["status"], "available")
            build.assert_not_called()
            first = self.check()
            self.assertEqual(first["status"], "rebuilt")
            second = self.check()
            self.assertEqual(second["status"], "verified")
            self.assertEqual(first["update"], second["update"])
            build.assert_called_once()
        self.assertEqual(digest(self.project / "manifest.json"), old)

    def test_same_kit_but_different_library_not_reused(self):
        self.deliver(self.project)
        path = self.project / "Switch2" / "compilacion.json"
        receipt = read(path)
        receipt["signature"]["library"] = "b" * 64
        store(path, receipt)
        with patch.object(pipeline, "process", return_value=[]) as build:
            self.assertEqual(self.check()["status"], "needs_source")
            build.assert_called_once()

    def test_ambiguous_edition_or_regression_never_rebuild(self):
        with patch.object(pipeline, "process") as build:
            self.log.write_text(log("0.4.2"), encoding="utf-8")
            self.assertEqual(self.check()["status"], "regression")
            self.log.write_text(log(), encoding="utf-8")
            other = self.project.with_name(self.project.name + "-r123456789abc")
            other.mkdir()
            module = dict(self.data["modules"][0], sha256="d" * 64)
            store(other / "manifest.json", dict(self.data, modules=[module]))
            self.assertEqual(self.check()["status"], "unsupported")
            build.assert_not_called()
