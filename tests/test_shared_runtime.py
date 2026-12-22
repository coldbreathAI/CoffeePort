"""Both routes must bind the same strong symbols and retain profile boundaries."""

import unittest
from unittest.mock import patch

from core import compatibility, memory, ports, sd_layout, wut_reference
from tools import service_coverage


class SharedRuntime(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        kits = list(ports.engines())
        cls.common, cls.engine = next(
            (p, s) for p, s in kits if s.get("type") == "automatic"
        )
        cls.folder, cls.profile = next(
            (p, s) for p, s in kits if s.get("shared_engine")
        )

    def fixture(self):
        spec = self.profile
        mod = {
            "name": spec["rpx"],
            "sha256": spec["sha256"],
            "architecture": "PowerPC 32-bit big-endian",
            "imports": {"gx2": ["GX2SwapScanBuffers"], "vpad": ["VPADRead"]},
        }
        data = {
            "kind": "base",
            "title": "Synthetic title",
            "title_id": spec["title_id"],
            "version": spec["version"],
            "modules": [mod],
        }
        return data, mod

    def test_shared_runtime(self):
        spec = self.profile
        self.assertEqual(self.common.name, spec["shared_engine"])
        self.assertEqual(self.engine["release"], spec["release"])
        self.assertEqual(self.engine["exports"], spec["exports"])
        self.assertEqual(self.engine["service_providers"], spec["service_providers"])
        self.assertEqual(len(spec["hooks"]), 11)
        self.assertFalse(self.engine["hooks"])
        self.assertEqual(
            [x for x in spec["files"] if x.endswith((".o", ".a"))], ["nexo_profile.o"]
        )
        self.assertEqual(
            [
                x.replace("@RUNTIME@", "@KIT@")
                for x in spec["link"]
                if x != "@KIT@/nexo_profile.o"
            ],
            self.engine["link"],
        )
        ports.verify_kit(self.folder, spec)
        for override in (
            {"shared_engine": "f" * 64},
            {"release": "0.1.0"},
            {"link": []},
            {"exports": []},
        ):
            with self.assertRaises(ValueError):
                ports.verify_kit(self.folder, dict(spec, **override))
        with patch.object(
            ports,
            "digest",
            side_effect=lambda p: (
                "" if p.parent == self.common else spec["files"][p.name]
            ),
        ), self.assertRaises(ValueError):
            ports.verify_kit(self.folder, spec)

    def test_exact_profile_and_retry(self):
        data, mod = self.fixture()
        data["port"] = {
            "status": "pending",
            "issue": "missing_imports",
            "missing_imports": ["imp_vpad_VPADRead"],
        }
        kit, spec = ports.find_profile(data, mod)
        self.assertEqual(kit, self.folder)
        self.assertEqual(sd_layout.prefix(spec), sd_layout.prefix(self.profile))
        self.assertEqual(spec["functions"], self.profile["functions"])
        self.assertTrue(memory.resumable(data))
        alternate = dict(mod, sha256="d" * 64)
        self.assertFalse(ports.find_profile(data, alternate)[1]["hooks"])
        mod["imports"]["coreinit"] = ["NotAService"]
        self.assertIsNone(ports.find_profile(data, mod))
        self.assertFalse(memory.resumable(data))

    def test_family_bindings(self):
        groups = {
            "coreinit": "FSCancelCommand FSCloseDirAsync FSReadDirAsync FSWriteFileAsync FSWriteFileWithPos FSWriteFileWithPosAsync OSGetMemBound OSInitCoroutine OSIsMainCore OSSwitchCoroutine",
            "nn_save": "SAVEFlushQuotaAsync SAVEGetFreeSpaceSizeAsync SAVEGetStatAsync SAVEMakeDirAsync SAVEOpenDirAsync SAVEOpenFileAsync SAVERemoveAsync SAVERollbackQuotaAsync",
            "padscore": "WPADIsMotorEnabled",
            "proc_ui": "ProcUISetBucketStorage",
            "vpad": "VPADDisableStickCrossClamp",
            "snd_core": "AXGetAuxCallback AXGetMasterDRCVolume AXMakeCompressorTable AXRegisterFrameCallback AXSetDeviceCompressorTable AXSetMasterDRCVolume AXSetVoiceLoopOffset AXVoiceIsProtected",
            "snd_user": "MIXDRCInitChannel MIXInitChannel MIXQuit",
            "nn_ac": "GetStatus__Q2_2nn2acFPQ3_2nn2ac6Status",
            "nn_act": "GetAccountIdEx__Q2_2nn3actFPcUc GetHostServerSettings__Q2_2nn3actFP11ACTNnasTypeP10ACTNfsTypePUcUc GetNfsPasswordEx__Q2_2nn3actFPcUc GetPrincipalIdEx__Q2_2nn3actFPUiUc IsNetworkAccountEx__Q2_2nn3actFUc",
            "nn_boss": "RestoreLifeTime__Q3_2nn4boss4TaskFv",
            "nn_fp": "AddRecentPlayRecord__Q2_2nn2fpFPCQ3_2nn2fp16RecentPlayRecordUi",
        }
        for spec in (self.engine, self.profile):
            imports = {key: value.split() for key, value in groups.items()}
            plan = compatibility.plan(spec, {"imports": imports})
            self.assertEqual(len(plan.resolved), 40)
            self.assertEqual(plan.blocked, [])
            self.assertEqual(list(plan.providers.values()).count("network"), 8)
            imports["nn_act"].append("UnknownNetworkCall")
            self.assertEqual(
                compatibility.plan(spec, {"imports": imports}).blocked,
                ["imp_nn_act_UnknownNetworkCall"],
            )

    def test_common_extensions(self):
        imports = {
            "coreinit": ["MPStartTaskQ", "IM_GetParameters", "OSMapMemory", "IOS_Open"],
            "gx2": ["GX2SetRasterizerClipControlEx"],
            "h264": ["H264DECFindIdrpoint"],
            "nn_temp": ["TEMPOpenNewFile"],
            "nsysnet": ["netconf_init"],
            "nsyshid": ["HIDRead"],
            "nn_cmpt": ["CMPTLaunchMenu"],
        }
        for spec in (self.engine, self.profile):
            plan = compatibility.plan(spec, {"imports": imports})
            self.assertFalse(plan.blocked)
            self.assertNotIn("imp_coreinit_OSMapMemory", plan.providers)
            self.assertEqual(plan.providers["imp_coreinit_IOS_Open"], "system")
            self.assertEqual(plan.providers["imp_nn_temp_TEMPOpenNewFile"], "filesystem")
            self.assertEqual(plan.providers["imp_nn_cmpt_CMPTLaunchMenu"], "foreground")
            self.assertEqual(plan.providers["imp_nsyshid_HIDRead"], "device")
            self.assertNotIn("imp_nsysnet_netconf_init", plan.providers)
            self.assertNotIn("imp_coreinit_MPStartTaskQ", plan.providers)
        audit = service_coverage.audit(self.engine)
        self.assertLess(audit["counts"]["pending_declared"], 260)
        self.assertLess(audit["counts"]["pending_name_only"], 4097)

    def test_local_service_policy(self):
        imports = {
            "nn_spm": ["Initialize__Q2_2nn3spmFv"],
            "nn_uds": ["Finalize__Q3_2nn3uds4CafeFv"],
            "nn_dlp": ["Finalize__Q4_2nn3dlp4Cafe6ServerSFv"],
            "nn_nfp": ["Finalize__Q2_2nn3nfpFv"],
            "nn_olv": ["GetCommunityId__Q3_2nn3olv21UploadedCommunityDataCFv"],
        }
        limits = {"nn_uds": "network", "nn_dlp": "network", "nn_nfp": "device", "nn_olv": "community"}
        for spec in (self.engine, self.profile):
            plan = compatibility.plan(spec, {"imports": imports})
            self.assertFalse(plan.blocked)
            for module, names in imports.items():
                self.assertEqual(plan.providers.get(f"imp_{module}_{names[0]}"), limits.get(module))

    def test_channel_update_imports(self):
        imports = {
            "nn_sl": ["__ct__Q3_2nn2sl18LaunchInfoDatabaseFv"],
            "coreinit": ["DisassemblePPCOpcode", "MCP_GetSystemVersion"],
            "lzma920": ["LzmaUncompress", "LzmaProps_Decode"],
        }
        for spec in (self.engine, self.profile):
            plan = compatibility.plan(spec, {"imports": imports})
            self.assertFalse(plan.blocked)
            self.assertEqual(len(plan.resolved), 5)
            self.assertNotIn("imp_coreinit_MCP_GetSystemVersion", plan.providers)
            encoder = compatibility.plan(spec, {"imports": {"lzma920": ["LzmaEncode"]}})
            self.assertFalse(encoder.blocked)
            self.assertEqual(encoder.providers.get("imp_lzma920_LzmaEncode"), "compression")
            session = compatibility.plan(spec, {"imports": {
                "nn_nets2": ["somemopt"], "nsysnet": ["set_multicast_state", "socket_lib_finish"],
            }})
            self.assertFalse(session.blocked)
            self.assertEqual(list(session.providers.values()), ["network"] * 3)

    def test_session_and_stream_bindings(self):
        imports = {
            "coreinit": ["PPCSync", "PPCMffpscr", "PPCMfpmc1", "PPCMtmmcr0"],
            "lzma920": [
                "LzmaDec_Free", "LzmaDec_FreeProbs", "Lzma2Dec_Init", "LzmaDec_Init",
                "LzmaEnc_WriteProperties", "Lzma2Enc_WriteProperties",
            ],
            "nn_pdm": ["GetPlayDiary__Q2_2nn3pdmFPQ3_2nn3pdm9PlayDiaryiT2"],
            "nn_uds": ["CreateNetwork__Q3_2nn3uds4CafeFUcT1UiPCcT3bT1PCvT3"],
            "nn_act": ["GetDefaultAccount__Q2_2nn3actFv", "IsCommittedEx__Q2_2nn3actFUc"],
        }
        for spec in (self.engine, self.profile):
            plan = compatibility.plan(spec, {"imports": imports})
            self.assertFalse(plan.blocked)
            self.assertEqual(len(plan.resolved), sum(map(len, imports.values())))
            self.assertEqual(plan.providers, {
                "imp_coreinit_PPCMfpmc1": "registers",
                "imp_coreinit_PPCMtmmcr0": "registers",
                "imp_nn_pdm_" + imports["nn_pdm"][0]: "system",
                "imp_nn_uds_" + imports["nn_uds"][0]: "network",
                **{"imp_nn_act_" + name: "network" for name in imports["nn_act"]},
            })

    def test_partial_services_across_profiles(self):
        imports = {
            "coreinit": ["OSSaveContext", "OSSaveCoroutine", "OSLoadCoroutine", "OSLoadContext"],
            "lzma920": [
                "LzmaDec_Allocate", "Lzma2Dec_DecodeToBuf", "Lzma2Decode", "LzmaCompress",
                "Lzma2Enc_Encode", "MatchFinder_Init", "GetMatchesSpec1",
            ],
            "nn_ndm": ["NDMInitialize", "NDMFinalize", "GetSchedulerDisableCount__Q2_2nn3ndmFPi"],
            "nsyskbd": [
                "KBDGetKey", "KBDGetChannelStatus", "KPRInitQueue", "KPRSetMode",
                "KPRGetMode", "KPRClearQueue", "KPRRemoveChar", "KPRLookAhead", "KPRGetChar", "KPRPutChar",
            ],
            "gx2": ["GX2SetGPUTimeout", "GX2SetDefaultAllocator", "GX2DebugCaptureFrame"],
            "sndcore2": ["AIGetDMALength", "AXGetAuxACallback"],
        }
        limits = {
            "coreinit": "registers", "lzma920": "compression", "nn_ndm": "daemons",
            "nsyskbd": "device", "gx2": "graphics_local", "sndcore2": "audio",
        }
        for spec in (self.engine, self.profile):
            plan = compatibility.plan(spec, {"imports": imports})
            self.assertFalse(plan.blocked)
            self.assertEqual(len(plan.resolved), sum(map(len, imports.values())))
            direct = {
                "GX2SetDefaultAllocator", "GX2SetGPUTimeout", "AIGetDMALength", "NDMInitialize",
                "NDMFinalize", "Lzma2Decode", "LzmaCompress", "GetMatchesSpec1",
                "KPRInitQueue", "KPRSetMode", "KPRGetMode", "KPRClearQueue", "KPRRemoveChar", "KPRLookAhead",
            }
            for module, names in imports.items():
                for name in names:
                    key = f"imp_{module}_{name}"
                    expected = None if name in direct else limits[module]
                    self.assertEqual(plan.providers.get(key), expected, key)

    def test_all_reference_functions_agree_with_both_manifests(self):
        # The planner also checks the list of system modules. A newly linked
        # library can silently stay blocked if it is missing from that list.
        groups = {}
        for (library, symbol), (kind, _, _) in wut_reference._index().items():
            if kind == "function":
                groups.setdefault(library, []).append(symbol)
        keys = {f"imp_{m}_{s}" for m, symbols in groups.items() for s in symbols}
        self.assertEqual(len(keys), sum(map(len, groups.values())))
        self.assertGreaterEqual(len(keys), 6406)
        for spec in (self.engine, self.profile):
            linked = keys.intersection(spec["exports"])
            providers = {k: v for k, v in spec["service_providers"].items() if k in linked}
            for suffix in ("", ".rpl", ".RPL"):
                with self.subTest(profile=bool(spec.get("hooks")), suffix=suffix):
                    names = {m: (m.upper() if suffix == ".RPL" else m) + suffix for m in groups}
                    imports = {names[m]: symbols for m, symbols in groups.items()}
                    plan = compatibility.plan(spec, {"imports": imports})
                    self.assertSetEqual(plan.resolved, linked)
                    self.assertEqual(plan.providers, providers)
                    rejected = {
                        f"imp_{names[m].removesuffix('.rpl')}_{s}"
                        for m, symbols in groups.items()
                        for s in symbols if f"imp_{m}_{s}" not in linked
                    }
                    self.assertEqual(plan.blocked, sorted(rejected))
                    self.assertEqual(set(plan.aliases.values()), linked if suffix == ".RPL" else set())

    def test_offline_reference_inventory(self):
        result = service_coverage.audit(self.engine)
        self.assertGreaterEqual(result["matched"], 2958)
        self.assertGreaterEqual(result["registered_exports"], 3299)
        unresolved = sum(len(lib["pending"]) for lib in result["libraries"].values())
        self.assertEqual(result["matched"] + unresolved, result["reference_functions"])
        reduced = dict(
            self.engine, exports=set(self.engine["exports"]) - {"imp_vpad_VPADRead"}
        )
        reduced["exports"] = sorted(reduced["exports"])
        self.assertEqual(
            service_coverage.audit(reduced)["matched"], result["matched"] - 1
        )
