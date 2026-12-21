"""Import resolution, early stop and recovery across automatic engine releases."""

import copy
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from core import automatic, memory, pipeline, ports, presentation, rpx
from tests.spanish import ES


class ServiceResolution(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.mod = {
            "name": "sample.rpx",
            "architecture": "PowerPC 32-bit big-endian",
            "imports": {"gx2": ["GX2SwapScanBuffers"], "mic.rpl": ["MICInit"]},
            "sha256": "c" * 64,
        }
        self.game = {
            "title": "Sample",
            "title_id": "0005000011111111",
            "version": 1,
            "kind": "base",
            "modules": [self.mod],
            "files": 4,
            "bytes": 54321,
            "warnings": [],
            "format": "Game",
        }
        self.spec = {
            "format": 1,
            "type": "automatic",
            "release": "0.4.0",
            "exports": ["imp_gx2_GX2SwapScanBuffers", "imp_vpad_VPADRead"],
        }

    def engines(self):
        return patch.object(
            ports, "engines", side_effect=lambda *a, **k: iter([(self.root, self.spec)])
        )

    def test_verified_aliases(self):
        self.mod["imports"] = {
            "GX2.RPL": ["GX2SwapScanBuffers"],
            "VPad.rpl": ["VPADRead"],
        }
        spec = automatic.bind(self.spec, self.game, self.mod)
        self.assertEqual(spec["controller"], 1)
        self.assertEqual(spec["imports"], 2)
        self.assertEqual(
            automatic.alias_flags(spec),
            [
                "-Wl,--defsym,imp_GX2_RPL_GX2SwapScanBuffers=imp_gx2_GX2SwapScanBuffers",
                "-Wl,--defsym,imp_VPad_VPADRead=imp_vpad_VPADRead",
            ],
        )
        with self.engines():
            self.assertEqual(rpx.compare_hle(self.mod)["unmatched_count"], 0)
        self.mod["imports"]["other"] = ["VPADRead"]
        self.mod["imports"]["vpad"] = ["vpadread"]
        self.mod["imports"]["GX2.RPL"].append("GX2SwapScanBuffers,--bad")
        self.mod["imports"]["mic"] = ["Data"]
        self.mod["data_imports"] = {"mic": ["Data"]}
        self.assertIsNone(automatic.bind(self.spec, self.game, self.mod))
        self.assertEqual(
            automatic.missing(self.spec, self.mod),
            sorted(
                [
                    "imp_other_VPADRead",
                    "imp_vpad_vpadread",
                    "data_mic_Data",
                    "imp_GX2.RPL_GX2SwapScanBuffers,--bad",
                ]
            ),
        )
        for alias in (
            "imp_OTHER_VPADRead",
            "imp_VPAD_VPADRead,-x",
            "imp_VPAD_vpadread",
        ):
            spec["import_aliases"] = {alias: "imp_vpad_VPADRead"}
            with self.assertRaises(ValueError):
                automatic.alias_flags(spec)

    def test_early_stop_and_resume(self):
        src = self.root / "Datos" / "sample"
        src.mkdir(parents=True)
        log = []

        def check():
            return pipeline.prepare(
                src, self.root, "port", "Folder", {}, log.append, lambda: False
            )

        def inspect(*args):
            return copy.deepcopy(self.game)

        with (
            self.engines(),
            patch.object(pipeline.catalog, "inspect", side_effect=inspect),
            patch.object(pipeline, "stamp", return_value="1" * 64),
            patch.object(pipeline, "verify_files", return_value="2" * 64) as scan,
            patch.object(
                pipeline, "generate_c", return_value={"functions": 11, "unhandled": 0}
            ) as translate,
            patch.object(pipeline, "arm64") as compile_arm,
            patch.object(
                ports,
                "build_port",
                return_value={"status": "pending", "message": "done"},
            ) as link,
        ):
            page = check()
            self.assertEqual(page, check())
            saved = json.loads(page.with_name("manifest.json").read_bytes())
            self.assertTrue(saved["port"]["preflight"])
            self.assertEqual(saved["port"]["missing_imports"], ["imp_mic_MICInit"])
            self.assertFalse(memory.resumable(saved))
            for lang, text in (("en", "before compiling"), ("es", ES["before_build"])):
                self.assertIn(
                    text, presentation.make_report(page, lang).read_text("utf8")
                )
            for fn in (scan, translate, compile_arm, link):
                fn.assert_not_called()
            self.spec["exports"].append("imp_mic_MICInit")
            (self.root / "runtime.json").write_text("{}")
            self.assertTrue(memory.resumable(saved))
            self.assertEqual(
                presentation.project_state(saved, page.parent), "resume_port"
            )
            for lang, text in (("en", "Resume port"), ("es", ES["continue_port"])):
                self.assertIn(
                    text, presentation.make_report(page, lang).read_text("utf8")
                )
            self.assertEqual(page, check())
            for fn in (scan, translate, compile_arm, link):
                fn.assert_called_once()

    def test_no_false_retry(self):
        self.game["port"] = {
            "issue": "missing_imports",
            "status": "pending",
            "missing_imports": ["imp_mic_MICInit"],
        }
        with self.engines():
            self.spec["exports"].append("imp_mic_MICInit")
            self.assertTrue(memory.resumable(self.game))
            self.mod["imports"]["other"] = ["MICInit"]
            self.assertFalse(memory.resumable(self.game))
            del self.mod["imports"]["other"]
            self.game["translation"] = {"has_unimplemented": True}
            self.assertFalse(memory.resumable(self.game))
            self.game.pop("translation")
            self.game["modules"].append({"name": "engine.rpl"})
            self.assertFalse(memory.resumable(self.game))

    def test_service_families(self):
        self.mod["imports"].update(
            {
                "coreinit": [
                    "FSIsEof",
                    "FSTimeToCalendarTime",
                    "LCGetMaxSize",
                    "OSIsHomeButtonMenuEnabled",
                    "OSSetThreadCleanupCallback",
                ],
                "gx2.rpl": ["GX2WaitForFlip"],
                "mic.rpl": [
                    "MIC" + s
                    for s in (
                        "Close",
                        "GetState",
                        "GetStatus",
                        "Init",
                        "Open",
                        "SetDataConsumed",
                        "SetState",
                        "Uninit",
                    )
                ],
                "nsysnet": ["set_resolver_allocator"],
                "snd_core": [
                    "AXSetDeviceRemixMatrix",
                    "AXSetVoiceMix",
                    "AXSetVoiceDRCMix",
                    "AXGetDeviceRemixMatrix",
                ],
                "nn_act": [
                    "GetMiiName__Q2_2nn3actFPw",
                    "GetMii__Q2_2nn3actFP12FFLStoreData",
                ],
                "nn_fp": [
                    "LoginAsync__Q2_2nn2fpFPFQ2_2nn6ResultPv_vPv",
                    "GetFriendList__Q2_2nn2fpFPUiT1UiT3",
                    "GetFriendAccountId__Q2_2nn2fpFPA17_cPCUiUi",
                    "HasLoggedIn__Q2_2nn2fpFv",
                    "IsOnline__Q2_2nn2fpFv",
                    "Logout__Q2_2nn2fpFv",
                ],
                "nn_olv": [
                    "DownloadExternalBinaryData__Q3_2nn3olv18DownloadedDataBaseCFPvPUiUi",
                    "GetExternalBinaryDataSize__Q3_2nn3olv18DownloadedDataBaseCFv",
                    "SetExternalBinaryData__Q3_2nn3olv15UploadParamBaseFPCUcUi",
                    "SetFlags__Q3_2nn3olv19UploadPostDataParamFUi",
                ],
            }
        )
        for title in ("0005000011111111", "0005000022222222"):
            self.game["title_id"] = title
            spec = ports.find_profile(self.game, self.mod)[1]
            self.assertEqual(spec["type"], "automatic")
            self.assertEqual(spec["imports"], 32)
            self.assertEqual(automatic.missing(spec, self.mod), [])
        self.mod["imports"]["mic.rpl"].append("MICUnknown")
        self.assertIsNone(ports.find_profile(self.game, self.mod))
