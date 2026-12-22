"""Compatibility reports must distinguish a tested limitation from full support."""

import unittest

from core import census
from core.census_report import render
from core.locales import spanish


class CensusExtensions(unittest.TestCase):
    def test_service_coverage(self):
        groups = {
            "offline": (
                "nn_olv.AddStampData__Q3_2nn3olv28UploadPostDataByPostAppParamFPCUcUi",
                "nn_olv.GetAppDataSize__Q3_2nn3olv18DownloadedDataBaseCFv",
                "nn_olv.GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFP12FFLStoreData",
                "nn_olv.GetPostId__Q3_2nn3olv18DownloadedPostDataCFv",
                "nn_olv.SetSearchKey__Q3_2nn3olv19UploadPostDataParamFPCwUc",
                "nn_olv.SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCw",
                "nn_olv.SetTopicTag__Q3_2nn3olv19UploadPostDataParamFPCw",
                "nn_olv.SetWork__Q3_2nn3olv28UploadPostDataByPostAppParamFPUcUi",
                "nn_olv.__dt__Q3_2nn3olv28UploadPostDataByPostAppParamFv",
            ),
            "isolated_saves": (
                "nn_save.SAVEOpenFileOtherApplication",
                "nn_save.SAVEGetStatOtherApplication",
            ),
            "mii_unsupported": ("nn_acp.ACPMiiUnwrap", "nn_acp.ACPMiiWrap"),
            "stream_registers": (
                "gx2.GX2SetStreamOutBuffer",
                "gx2.GX2SetStreamOutContext",
                "gx2.GX2SaveStreamOutContext",
            ),
            "capture_preference": (
                "coreinit.OSSetScreenCapturePermission",
                "coreinit.OSGetScreenCapturePermission",
            ),
            "unused_allocator": ("padscore.WPADRegisterAllocator",),
            "stereo_mix": (
                "snd_user.MIXInit",
                "snd_user.MIXReleaseChannel",
                "snd_user.MIXAssignChannel",
                "snd_user.MIXSetSoundMode",
                "snd_user.MIXInitDeviceControl",
                "snd_user.MIXInitInputControl",
                "snd_user.MIXSetInput",
                "snd_user.MIXSetDeviceAux",
                "snd_user.MIXUpdateSettings",
                "snd_core.AXSetMode",
            ),
            "host_mix_budget": ("snd_core.AXSetPpcLoadLimit",),
            "tested": (
                "coreinit.MEMInitBlockHeap",
                "coreinit.MEMDestroyBlockHeap",
                "coreinit.MEMAddBlockHeapTracking",
                "coreinit.MEMAllocFromBlockHeapEx",
                "coreinit.MEMAllocFromBlockHeapAt",
                "coreinit.MEMFreeToBlockHeap",
                "coreinit.MEMGetTrackingLeftInBlockHeap",
                "coreinit.MEMGetTotalFreeSizeForBlockHeap",
                "coreinit.MEMGetAllocatableSizeForBlockHeapEx",
                "snd_core.AXSetMasterVolume",
                "snd_core.AXSetVoiceSamplesAddr",
            ),
            "implemented": ("nn_save.SAVEOpenFile", "nn_save.SAVEGetStat"),
        }
        expected = {key: group for group, keys in groups.items() for key in keys}
        evidence = [(*key.split("."), "function", "relocation") for key in expected]
        title = {
            "title": "Sample",
            "title_id": "0005000011111111",
            "version": 1,
            "modules": [
                {"name": "sample.rpx", "sha256": "a" * 64, "import_evidence": evidence}
            ],
        }
        exports = ["imp_" + key.replace(".", "_") for key in expected]
        spec = {"type": "automatic", "exports": exports}
        report = census.inspect_title(title, spec)
        self.assertEqual(len(report["symbols"]), len(expected))
        for row in report["symbols"]:
            key = row["module"] + "." + row["name"]
            group = expected[key]
            with self.subTest(symbol=key):
                self.assertFalse(row["blocking"])
                if group == "implemented":
                    self.assertEqual(row["support"], "implemented")
                    self.assertNotIn("policy_test", row)
                elif group == "tested":
                    self.assertEqual(row["support"], "tested")
                    suite = "block_heap" if row["module"] == "coreinit" else "mix_audio"
                    self.assertTrue(row["test"].startswith(f"tests.test_{suite}."))
                else:
                    self.assertEqual(row["support"], "partial")
                    self.assertIn(group, row["notes"])
                    self.assertFalse(row["test"])
                    if group in ("isolated_saves", "offline"):
                        suite = "offline_extensions"
                    elif group in ("stereo_mix", "host_mix_budget"):
                        suite = "mix_audio"
                    else:
                        suite = "stream_output"
                    self.assertTrue(
                        row["policy_test"].startswith(f"tests.test_{suite}.")
                    )

        payload = {
            "titles": [report],
            "summary": census.summarize([report]),
            "warnings": [],
            "coffeeport": "sample",
            "engine": "sample",
            "wut": "sample",
            "wut_commit": "sample",
        }
        en, es = render(payload, "en"), render(payload, "es")
        for note in groups.keys() - {"implemented", "tested", "offline"}:
            with self.subTest(note=note):
                text = spanish("reports", "census_report." + note)
                self.assertIn(text, es)
                self.assertNotIn(text, en)
                self.assertNotIn(note, en)
        self.assertIn("Saves from other titles appear as missing.", en)

        # A previous runtime lacking the same exports must still report blockers.
        old = census.inspect_title(title, dict(spec, exports=[]))
        for row in old["symbols"]:
            self.assertEqual(row["support"], "pending")
            self.assertTrue(row["blocking"])
            self.assertNotIn("policy_test", row)
