"""Offline, evidence-based Cafe imports. This report never authorizes a build."""

import json
import re
import tempfile
from collections import Counter, defaultdict
from pathlib import Path

from . import (
    automatic,
    catalog,
    edition,
    memory,
    ports,
    review,
    rpx,
)
from . import wut_reference as wut
from .locales import spanish

# Registered single-definition no-op or constant bodies. Require explicit verification.
_PROVISIONAL = frozenset(
    [
        "coreinit.DCInvalidateRange",
        "coreinit.FSGetVolumeState",
        "coreinit.FSInit",
        "coreinit.FSSetCmdPriority",
        "coreinit.FSSetStateChangeNotification",
        "coreinit.FSShutdown",
        "coreinit.IMDisableDim",
        "coreinit.IMEnableDim",
        "coreinit.MCP_Open",
        "coreinit.OSDynLoad_Release",
        "coreinit.OSDynLoad_SetAllocator",
        "coreinit.OSGetCoreCount",
        "coreinit.OSGetMainCoreId",
        "coreinit.OSGetSharedData",
        "coreinit.OSGetShutdownReason",
        "coreinit.OSIsAddressRangeDCValid",
        "coreinit.OSIsDebuggerInitialized",
        "coreinit.OSIsDebuggerPresent",
        "coreinit.OSSavesDone_ReadyToRelease",
        "coreinit.UCClose",
        "coreinit.UCOpen",
        "nlibcurl.curl_global_cleanup",
        "nlibcurl.curl_global_init_mem",
        "nn_act.Cancel__Q2_2nn3actFv",
        "nn_act.GetNumOfAccounts__Q2_2nn3actFv",
        "nn_act.GetPrincipalId__Q2_2nn3actFv",
        "nn_act.GetSlotNo__Q2_2nn3actFv",
        "nn_act.HasNfsAccount__Q2_2nn3actFv",
        "nn_act.IsNetworkAccount__Q2_2nn3actFv",
        "nn_boss.ErrorCode__Q3_2nn4boss10TaskResultCFv",
        "nn_boss.Finalize__Q2_2nn4bossFv",
        "nn_boss.GetOptoutFlag__Q3_2nn4boss5TitleCFv",
        "nn_boss.Initialize__Q3_2nn4boss17PlayReportSettingFPvUi",
        "nn_boss.IsInitialized__Q2_2nn4bossFv",
        "nn_boss.IsRegistered__Q3_2nn4boss4TaskCFv",
        "nn_boss.Set__Q3_2nn4boss17PlayReportSettingFUiT1",
        "nn_boss.__dt__Q3_2nn4boss15NbdlTaskSettingFv",
        "nn_boss.__dt__Q3_2nn4boss17PlayReportSettingFv",
        "nn_boss.__dt__Q3_2nn4boss4TaskFv",
        "nn_boss.__dt__Q3_2nn4boss5TitleFv",
        "nn_fp.GetMyPrincipalId__Q2_2nn2fpFv",
        "nn_fp.HasLoggedIn__Q2_2nn2fpFv",
        "nn_fp.IsOnline__Q2_2nn2fpFv",
        "nn_olv.GetCommentCount__Q3_2nn3olv18DownloadedPostDataCFv",
        "nn_olv.GetEmpathyCount__Q3_2nn3olv18DownloadedPostDataCFv",
        "nn_olv.GetExternalBinaryDataSize__Q3_2nn3olv18DownloadedDataBaseCFv",
        "nn_olv.GetExternalImageDataSize__Q3_2nn3olv18DownloadedDataBaseCFv",
        "nn_olv.GetUserPid__Q3_2nn3olv18DownloadedDataBaseCFv",
        "nn_olv.IsInitialized__Q2_2nn3olvFv",
        "nn_olv.SetReportTypes__Q3_2nn3olv6ReportFUi",
        "nn_olv.TestFlags__Q3_2nn3olv18DownloadedDataBaseCFUi",
        "nn_save.SAVEInit",
        "nn_save.SAVEShutdown",
        "nsysnet.NSSLFinish",
        "nsysnet.NSSLInit",
        "nsysnet.socket_lib_finish",
        "nsysnet.socket_lib_init",
        "padscore.KPADGetMplsWorkSize",
        "padscore.KPADSetMplsWorkarea",
        "padscore.WPADCanSendStreamData",
        "padscore.WPADDisconnect",
        "padscore.WPADEnableURCC",
        "padscore.WPADEnableWiiRemote",
        "padscore.WPADGetBatteryLevel",
        "padscore.WPADGetSpeakerVolume",
        "padscore.WPADResetAutoSleepTimeCount",
        "padscore.WPADSetAutoSleepTime",
        "snd_core.AI2GetDMALength",
        "snd_core.AI2GetDMAStartAddr",
        "snd_core.AIGetDMALength",
        "snd_core.AIGetDMAStartAddr",
        "snd_core.AXGetSwapProfile",
        "snd_core.AXInitProfile",
        "snd_core.AXPrepareEfxData",
        "snd_core.AXRmtAdvancePtr",
        "snd_core.AXRmtGetSamples",
        "snd_core.AXRmtGetSamplesLeft",
        "snd_core.AXSetDRCVSDownmixBalance",
        "snd_core.AXSetDRCVSLC",
        "snd_core.AXSetDRCVSOutputGain",
        "snd_core.AXSetDRCVSSpeakerPosition",
        "snd_core.AXSetDRCVSSurroundDepth",
        "snd_core.AXSetDRCVSSurroundLevelGain",
        "snd_core.AXSetDefaultMixerSelect",
        "snd_core.AXSetDeviceCompressor",
        "snd_core.AXSetDeviceLinearUpsampler",
        "snd_core.AXSetVoiceMixerSelect",
        "snd_core.AXSetVoiceRmtIIR",
        "snd_core.AXSetVoiceRmtIIRCoefs",
        "snd_core.AXSetVoiceRmtOn",
        "snd_core.AXUserBegin",
        "snd_core.AXUserEnd",
        "snd_core.AXUserIsProtected",
        "snd_core.DRCVS_Process",
        "snd_core.DRCVS_SetOutputMode",
        "snd_user.AXFXChorusExpCallback",
        "snd_user.AXFXChorusExpGetMemSize",
        "snd_user.AXFXChorusExpInit",
        "snd_user.AXFXChorusExpSettingsUpdate",
        "snd_user.AXFXChorusExpShutdown",
        "snd_user.AXFXDelayExpCallback",
        "snd_user.AXFXDelayExpGetMemSize",
        "snd_user.AXFXDelayExpInit",
        "snd_user.AXFXDelayExpSettings",
        "snd_user.AXFXDelayExpSettingsUpdate",
        "snd_user.AXFXDelayExpShutdown",
        "snd_user.AXFXGetHooks",
        "snd_user.AXFXReverbHiExpCallback",
        "snd_user.AXFXReverbHiExpGetMemSize",
        "snd_user.AXFXReverbHiExpInit",
        "snd_user.AXFXReverbHiExpSettings",
        "snd_user.AXFXReverbHiExpSettingsUpdate",
        "snd_user.AXFXReverbHiExpShutdown",
        "snd_user.AXFXReverbStdExpCallback",
        "snd_user.AXFXReverbStdExpGetMemSize",
        "snd_user.AXFXReverbStdExpInit",
        "snd_user.AXFXReverbStdExpSettings",
        "snd_user.AXFXReverbStdExpSettingsUpdate",
        "snd_user.AXFXReverbStdExpShutdown",
        "snd_user.AXFXSetHooks",
        "sysapp.SYSLaunchAccount",
        "sysapp.SYSLaunchSettings",
        "sysapp.SYSSwitchToSyncControllerOnHBM",
        "vpad.VPADInit",
        "vpadbase.VPADBASEGetHeadphoneStatus",
    ]
)

_TESTS = {
    "coreinit.FSIsEof": "test_cafe_compat.CafeCompat.test_file_services",
    "coreinit.FSTimeToCalendarTime": "test_cafe_compat.CafeCompat.test_file_services",
    "coreinit.LCGetMaxSize": "test_cafe_compat.CafeCompat.test_system_state",
    "coreinit.OSSetThreadCleanupCallback": "test_cafe_compat.CafeCompat.test_thread_cleanup",
    "coreinit.OSIsHomeButtonMenuEnabled": "test_cafe_compat.CafeCompat.test_system_state",
    "gx2.GX2WaitForFlip": "test_cafe_compat.CafeCompat.test_flip_wait",
}
_PARTIAL = {
    "mic": "disconnected",
    "nn_fp": "offline",
    "nn_olv": "offline",
    "nn_ac": "offline",
    "nn_act": "local_identity",
    "nsysnet": "offline",
    "nlibcurl": "offline",
    "nn_boss": "offline",
}
_POLICY_TESTS = {
    "mic": "disconnected_microphone",
    "nn_fp": "friends_offline",
    "nn_olv": "external_data",
    "nn_act": "local_identity",
}
_TESTS.update(
    {
        "coreinit.OSAddAtomic": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSAndAtomic": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSAndAtomic64": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSCompareAndSwapAtomic": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSCompareAndSwapAtomic64": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSCompareAndSwapAtomicEx": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSOrAtomic": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSOrAtomic64": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSSetAtomic64": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSSwapAtomic": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSTestAndClearAtomic": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSTestAndClearAtomic64": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSTestAndSetAtomic": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSTestAndSetAtomic64": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSXorAtomic": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "coreinit.OSXorAtomic64": "test_coreinit_more.CoreinitMore.test_guest_atomic_operations",
        "gx2.GX2GetAAMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetAlphaTestReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetAlphaToMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetBlendConstantColorReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetBlendControlReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetColorControlReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetDepthStencilControlReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetLineWidthReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetPointLimitsReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetPointSizeReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetPolygonControlReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetPolygonOffsetReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetScissorReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetStencilMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetTargetChannelMasksReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2GetViewportReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitAAMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitAlphaTestReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitAlphaToMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitBlendConstantColorReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitBlendControlReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitColorControlReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitDepthStencilControlReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitLineWidthReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitPointLimitsReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitPointSizeReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitPolygonControlReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitPolygonOffsetReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitScissorReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitStencilMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitTargetChannelMasksReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2InitViewportReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetAAMask": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetAAMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetAlphaToMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetLineWidthReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetPointLimitsReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetPointSizeReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetScissorReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetStencilMaskReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetTargetChannelMasksReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "gx2.GX2SetViewportReg": "test_gx2_register_io.RegisterIO.test_guest_register_io",
        "zlib125.adler32": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.adler32_combine": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.compress": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.compress2": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.compressBound": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.crc32": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.crc32_combine": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflate": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateBound": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateCopy": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateEnd": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateInit2_": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateInit_": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateParams": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflatePrime": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateReset": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateSetDictionary": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.deflateTune": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflateCopy": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflateInit_": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflateMark": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflatePrime": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflateReset": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflateReset2": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflateSetDictionary": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflateSync": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.inflateSyncPoint": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.uncompress": "test_zlib_more.ZlibMore.test_zlib_services",
        "zlib125.zlibCompileFlags": "test_zlib_more.ZlibMore.test_zlib_services",
    }
)
_OBS = {"lookup_hit", "lookup_miss", "call", "call_unimplemented"}


def norm(s):
    return re.sub(r"(?i)\.rpl$", "", s).lower()


def observations(session):
    for x in session.get("symbol_observations") or []:
        if (
            isinstance(x, (list, tuple))
            and len(x) == 4
            and all(isinstance(s, str) and 0 < len(s) <= 256 for s in x)
            and x[2] in ("data", "func")
            and x[3] in _OBS
        ):
            yield tuple(x)
    for old in session.get("dynamic_imports", []):
        m = re.fullmatch(
            r"([a-zA-Z0-9_]+(?:\.[rR][pP][lL])?)\.([A-Za-z0-9_.@$?]{1,250}) \((func|data)\)",
            old,
        )
        if m:
            yield (*m.groups(), "lookup_miss")


def _imports(module):
    if "import_evidence" in module:
        yield from module["import_evidence"]
        return
    for lib, names in module.get("imports", {}).items():
        data = set(module.get("data_imports", {}).get(lib, ()))
        for name in names:
            yield lib, name, "data" if name in data else "function", "manifest"


def inspect_title(
    data, spec, *, pending=(), diagnostic=None, sessions=(), current_failure=False
):
    """Classify by exact requesting binary, provider and data/function namespace."""
    mods = data["modules"]
    main = review.library_module(data) or next(
        (m for m in mods if m["name"].lower().endswith(".rpx")), None
    )
    owner = (main or mods[0])["name"]
    sha = (main or mods[0])["sha256"]
    diag = diagnostic or {}
    if diag.get("rpx_sha256") != sha:
        diag = {}
    past = set(diag.get("missing_imports", []))
    guest = {norm(n) for n in automatic.guest_libraries(spec, data, main or {})}
    rpls = {norm(m["name"]): m for m in mods if m["name"].lower().endswith(".rpl")}
    exports = set(spec["exports"])
    rows = {}
    symbols = defaultdict(list)
    pending = set(pending)
    faults = []

    def add(src, lib, name, kind, ev, session=None):
        module = norm(lib)
        key = (src, module, name, kind)
        if key not in rows:
            native = "imp_" + module + "_" + name
            raw = lib.removesuffix(".rpl")
            alias = "imp_" + raw.replace(".", "_") + "_" + name
            code = ("data_" if kind == "data" else "imp_") + raw + "_" + name
            ref = wut.lookup(module, name)
            known = bool(ref) or module in automatic._SYSTEM or native in exports
            target = module in guest
            provider = "game_rpl" if target else "cafe" if known else "unknown"
            replaced = src.lower().endswith(".rpl") and norm(src) not in guest
            row = {
                "requester": src,
                "module": module,
                "library": lib,
                "spellings": [],
                "name": name,
                "kind": kind,
                "provider": provider,
                "evidence": [],
                "support": "pending",
                "test": "",
                "reference": ref,
                "blocking": False,
                "signature_status": "pending",
                "notes": [],
                "substituted": replaced,
            }
            if ref and ref["kind"] not in (kind, "unknown"):
                row["notes"].append("reference_kind_conflict")
            if target:
                row["notes"].append(
                    "guest_export"
                    if kind == "function"
                    and name in rpls[module].get("function_exports", [])
                    else "guest_unverified"
                )
            elif kind == "function" and (native in exports or code in exports):
                row["implementation"] = native if native in exports else code
                row["support"] = "implemented"
                test = _TESTS.get(module + "." + name)
                if test:
                    row.update(support="tested", test="tests." + test)
                if module + "." + name in _PROVISIONAL and not test:
                    row.update(support="provisional")
                    row["notes"].append("limited_body")
                if module == "zlib125" and test:
                    row.update(support="partial", policy_test=row["test"], test="")
                    row["notes"].append("zlib_host")
                if module in _PARTIAL:
                    row.update(support="partial", test="")
                    row["notes"].append(_PARTIAL[module])
                    if module in _POLICY_TESTS:
                        row["policy_test"] = (
                            "tests.test_local_compat.LocalCompat.test_"
                            + _POLICY_TESTS[module]
                        )
                if alias != native and lib != module and ev not in _OBS:
                    check = {"imports": {lib: [name]}}
                    if automatic.missing(spec, check):
                        row.update(support="pending", test="")
                        row["notes"].append("alias_mismatch")
            elif kind == "data" and raw == "coreinit" and name in automatic._DATA:
                row.update(support="partial", implementation=code)
                row["notes"].append("data_slot")
            if replaced:
                row["notes"].append("replaced_rpl")
            if code in past and src == owner:
                row["evidence"].append("prior_missing")
            if kind == "function" and src == owner:
                for s in {code, alias}:
                    symbols[s].append(row)
                    if s in pending and "archive" not in row["evidence"]:
                        row["evidence"].append("archive")
            rows[key] = row
        row = rows[key]
        if lib not in row["spellings"]:
            row["spellings"].append(lib)
        if ev not in row["evidence"]:
            row["evidence"].append(ev)
        if session:
            version = session.get("engine_version") or session.get("nexo_version")
            key = (session["sha256"], version, ev)
            if key not in row.setdefault("sessions", []):
                row["sessions"].append(key)
        return row

    for m in mods:
        for lib, name, kind, level in _imports(m):
            add(m["name"], lib, name, kind, "declaration")
            if level != "declaration":
                add(m["name"], lib, name, kind, level)

    def fault(stage, symbol, evidence, blocking):
        x = {
            "requester": owner,
            "stage": stage,
            "name": symbol,
            "evidence": evidence,
            "blocking": blocking,
        }
        if x not in faults:
            faults.append(x)

    for name in sorted(guest):
        fault("guest_loader", rpls[name]["name"], "game_rpl", bool(main))
    for s in sorted(pending):
        if re.fullmatch(r"f_[0-9a-fA-F]{8}", s) or s == "ppc_unimplemented":
            fault("internal", s, "archive", True)
        elif s.startswith("imp_") and s not in symbols:
            # No module split by underscores. Only attribute an exact export.
            fault("archive", s, "archive", s not in exports)
    failure = diag.get("link_failure", {})
    for s in failure.get("symbols", []):
        stage = failure["stage"]
        if re.fullmatch(r"f_[0-9A-Fa-f]{8}", s):
            stage = "internal"
        if stage not in ("internal", "archive", "link", "registration"):
            stage = "unknown"
        if not symbols.get(s) and not any(
            x["name"] == s and x["stage"] == stage for x in faults
        ):
            fault(stage, s, "diagnostic", current_failure)
        for row in symbols.get(s, []):
            row["notes"].append(stage)
            row["failure_stage"] = stage
            row["evidence"].append("diagnostic")
            if current_failure:
                row.update(support="provisional", blocking=True)
    if (
        current_failure
        and diag.get("issue") == "build_failed"
        and not failure.get("symbols")
    ):
        fault("unknown", "build_failed", "diagnostic", True)
    for s in sessions:
        for lib, name, kind, ev in observations(s):
            add(owner, lib, name, "function" if kind == "func" else "data", ev, s)
        if (s.get("branch") or {}).get("target"):
            fault(
                "indirect_branch", str(s["branch"]["target"])[:32], s["sha256"], False
            )
    for row in rows.values():
        ev = set(row["evidence"])
        if ev.intersection({"lookup_miss", "call_unimplemented"}):
            row["notes"].append("observed_failure")
            if row["support"] == "implemented":
                row["support"] = "provisional"
        active = bool(
            ev
            & {
                "relocation",
                "archive",
                "call",
                "call_unimplemented",
                "lookup_hit",
                "lookup_miss",
            }
        )
        row["active"] = active and not row["substituted"]
        if (
            row["support"] == "pending"
            and row["active"]
            and ev & {"relocation", "archive"}
            and row["requester"] == owner
            and main
            and row["provider"] != "game_rpl"
        ):
            row["blocking"] = True
        if row["provider"] == "unknown" or ("uncertain" in ev and not active):
            row["notes"].append("uncertain")
        row["evidence"].sort()
    return {
        "title": data["title"],
        "title_id": data["title_id"],
        "version": data.get("version"),
        "executable": owner,
        "sha256": sha,
        "modules": [
            {
                "name": m["name"],
                "sha256": m["sha256"],
                "source": m.get("source", "manifest"),
            }
            for m in mods
        ],
        "symbols": list(rows.values()),
        "issues": faults,
        "sessions": len(sessions),
        "stage": diag.get("stage"),
        "previous_missing": len(past),
    }


def summarize(titles):
    common = defaultdict(set)
    blocks = defaultdict(set)
    modules = defaultdict(set)
    unresolved = defaultdict(set)
    failures = []
    for t in titles:
        tid = t["title_id"] or t["sha256"]
        for row in t["symbols"]:
            if row["provider"] == "cafe" and row["active"]:
                lib = row["module"]
                key = (lib, row["kind"], row["name"])
                common[key].add(tid)
                modules[lib].add(tid)
                if row["support"] in ("pending", "provisional"):
                    unresolved[lib].add(tid)
                if row["blocking"]:
                    blocks[lib].add(tid)
        for r in t["symbols"] + t["issues"]:
            if r["blocking"]:
                failures.append(
                    {
                        "title_id": tid,
                        "sha256": t["sha256"],
                        "requester": r["requester"],
                        "stage": r.get(
                            "failure_stage", r.get("stage", r.get("provider"))
                        ),
                        "module": r.get("library", ""),
                        "name": r["name"],
                        "evidence": r["evidence"],
                    }
                )
    counts = Counter(k[0] for k in common)
    return {
        "titles": len({t["title_id"] or t["sha256"] for t in titles}),
        "executables": len(titles),
        "functions": sum(k[1] == "function" for k in common),
        "data": sum(k[1] == "data" for k in common),
        "blockers": failures,
        "modules": [
            {
                "module": k,
                "titles": len(modules[k]),
                "affected": len(unresolved[k]),
                "blocked": len(blocks[k]),
                "symbols": counts[k],
            }
            for k in sorted(
                modules,
                key=lambda m: (
                    -len(blocks[m]),
                    -len(unresolved[m]),
                    -len(modules[m]),
                    -counts[m],
                    m,
                ),
            )
        ],
        "shared": [
            {"module": k[0], "kind": k[1], "name": k[2], "titles": sorted(v)}
            for k, v in sorted(common.items(), key=lambda x: (-len(x[1]), x[0]))
        ],
    }


def library(output):
    """Deduplicate revisions, not different RPX builds or companion libraries."""
    seen = set()
    for folder, d in review.projects(output):
        try:
            if not d["modules"]:
                continue
            key = (
                d["title_id"],
                d["version"],
                tuple(sorted((m["name"], m["sha256"]) for m in d["modules"])),
            )
            if key not in seen:
                seen.add(key)
                yield folder, d
        except memory._BAD:
            continue


def _binary(folder, d, m):
    name = m["name"]
    if not re.fullmatch(r'[^/\\\x00-\x1f:*?"<>|]+(?i:\.rpx|\.rpl)', name):
        raise ValueError("Invalid executable name")
    path = folder / d.get("data_path", "")
    if path.is_dir():
        path = path / "code" / name
    if (
        path.name != name
        or catalog.linked(path)
        or catalog.linked(path.parent)
        or not path.is_file()
    ):
        raise ValueError("File unavailable")
    scan = rpx.inspect_rpx(path, inventory=True)
    if scan["sha256"] != m["sha256"]:
        raise ValueError("Wrong executable")
    return dict(scan, name=name, source="binary")


def _saved(folder, d, main):
    meta = folder / "Codigo/arm64.json"
    diag = folder / "Diagnostico-port.json"
    pending = []
    tr = d.get("translation") or {}
    if (
        main
        and meta.is_file()
        and not catalog.linked(meta.parent)
        and tr.get("sha256") == main["sha256"]
    ):
        arch = memory._safe(meta, 16 << 20)
        if arch.get("sha256") and arch["sha256"] == tr.get("library_sha256"):
            pending = arch["pending"]
    return pending, memory._safe(diag, 16 << 20) if diag.is_file() else {}


def scan(output, selected=None, log=lambda msg: None, cancelled=lambda: False):
    output = Path(output)
    kit, spec = next((k, s) for k, s in ports.engines() if s.get("type") == "automatic")
    ports.verify_kit(kit, spec)
    journal = memory.Journal(output, cancelled)
    issues = []
    titles = []
    games = list(library(output))
    profiles = defaultdict(set)
    history = defaultdict(list)
    for old_folder, old in review.projects(output):
        try:
            file = old_folder / "Diagnostico-port.json"
            if not file.is_file():
                continue
            rec = memory._safe(file, 16 << 20)
            if rec.get("missing_imports") and rec.get("title_id") == old["title_id"]:
                history[
                    (old["title_id"], old.get("version"), rec["rpx_sha256"])
                ].append(rec)
        except memory._BAD:
            continue
    for folder, d in games:
        for m in d["modules"]:
            if str(m["name"]).lower().endswith(".rpx"):
                profiles[f"Wii U {d['title_id']} v{d['version']}"].add(m["sha256"])
    if selected is not None:
        games = [(f, d) for f, d in games if f == Path(selected)]
        if not games:
            raise ValueError(
                "Project unavailable / "
                + spanish("diagnostics", "census.project_unavailable")
            )
    for i, (folder, d) in enumerate(games, 1):
        if cancelled():
            raise InterruptedError()
        log(f"{i}/{len(games)}   ·   {d['title']}")
        try:
            mods = []
            for m in d["modules"]:
                if cancelled():
                    raise InterruptedError()
                try:
                    mods.append(_binary(folder, d, m))
                except (ValueError, OSError, KeyError):
                    issues.append(
                        {
                            "title_id": d["title_id"],
                            "module": m["name"],
                            "reason": "saved_metadata",
                        }
                    )
                    mods.append(dict(m, source="manifest"))
            for main in [m for m in mods if m["name"].lower().endswith(".rpx")] or [
                None
            ]:
                entry = dict(
                    d,
                    modules=[
                        m
                        for m in mods
                        if m is main or m["name"].lower().endswith(".rpl")
                    ],
                )
                try:
                    pending, diag = _saved(folder, d, main)
                except memory._BAD:
                    pending, diag = [], {}
                    issues.append(
                        {"title_id": d["title_id"], "reason": "bad_diagnostic"}
                    )
                sessions = []
                if main:
                    profile = f"Wii U {d['title_id']} v{d['version']}"
                    for s, pin, _ in journal.by_profile.get(profile, {}).values():
                        if pin == main["sha256"] or (
                            not pin and profiles[profile] == {main["sha256"]}
                        ):
                            sessions.append(s)
                        elif not pin or pin == "ambiguous":
                            issues.append(
                                {"title_id": d["title_id"], "reason": "ambiguous_log"}
                            )
                if main:
                    if diag.get("rpx_sha256") != main["sha256"]:
                        diag = {}
                    past = history.get(
                        (d["title_id"], d.get("version"), main["sha256"]), []
                    )
                    if past:
                        diag = dict(
                            diag,
                            rpx_sha256=main["sha256"],
                            missing_imports=sorted(
                                {
                                    s
                                    for prev in past
                                    for s in prev["missing_imports"]
                                    if isinstance(s, str)
                                }
                            ),
                        )
                selected_port = d.get("port") or {}
                record = inspect_title(
                    entry,
                    spec,
                    pending=pending,
                    diagnostic=diag,
                    sessions=sessions,
                    current_failure=selected_port.get("status") == "error",
                )
                record["port_version"] = selected_port.get("version")
                record["project"] = folder.name
                titles.append(record)
        except InterruptedError:
            raise
        except memory._BAD:
            issues.append({"title_id": d["title_id"], "reason": "invalid_project"})
    if journal.skipped or journal.limited:
        issues.append({"reason": "partial_history"})
    return {
        "schema": 1,
        "coffeeport": edition.VERSION,
        "engine": spec["release"],
        "engine_sha256": kit.name,
        "scope": "automatic",
        "wut": wut.VERSION,
        "wut_commit": wut.COMMIT,
        "summary": summarize(titles),
        "titles": titles,
        "warnings": issues,
    }


def run(
    output,
    selected=None,
    lang="en",
    log=lambda msg: None,
    cancelled=lambda: False,
    *,
    destination=None,
):
    from .census_report import render

    output = Path(output)
    result = scan(output, selected, log, cancelled)
    if cancelled():
        raise InterruptedError()
    target = Path(destination) if destination else output / "Diagnostics"
    if catalog.linked(target):
        raise ValueError("Invalid diagnostics directory")
    target.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=target, prefix=".inventory-") as temp:
        staging = Path(temp)
        for language in ("es", "en"):
            if cancelled():
                raise InterruptedError()
            (staging / ("Compatibility-" + language + ".html")).write_text(
                render(result, language), encoding="utf-8"
            )
        (staging / "Compatibility.json").write_text(
            json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8"
        )
        if cancelled():
            raise InterruptedError()
        final = target / ("Compatibility-" + staging.name.removeprefix(".inventory-"))
        if final.exists():
            raise FileExistsError(str(final))
        staging.rename(final)
    return {
        "kind": "census",
        "path": final / f"Compatibility-{lang}.html",
        "summary": result["summary"],
        "warnings": len(result["warnings"]),
    }
