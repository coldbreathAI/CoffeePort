"""Offline, evidence-based Cafe imports. This report never authorizes a build."""

import json
import re
import tempfile
from collections import Counter, defaultdict
from pathlib import Path

from . import (
    automatic,
    catalog,
    compatibility,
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
        "snd_user.AXFXChorusExpInit",
        "snd_user.AXFXChorusExpSettingsUpdate",
        "snd_user.AXFXChorusExpShutdown",
        "snd_user.AXFXDelayExpCallback",
        "snd_user.AXFXDelayExpInit",
        "snd_user.AXFXDelayExpSettings",
        "snd_user.AXFXDelayExpSettingsUpdate",
        "snd_user.AXFXDelayExpShutdown",
        "snd_user.AXFXReverbHiExpCallback",
        "snd_user.AXFXReverbHiExpInit",
        "snd_user.AXFXReverbHiExpSettings",
        "snd_user.AXFXReverbHiExpSettingsUpdate",
        "snd_user.AXFXReverbHiExpShutdown",
        "snd_user.AXFXReverbStdExpCallback",
        "snd_user.AXFXReverbStdExpInit",
        "snd_user.AXFXReverbStdExpSettings",
        "snd_user.AXFXReverbStdExpSettingsUpdate",
        "snd_user.AXFXReverbStdExpShutdown",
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

# The module-wide policy is a fallback. These tests exercise specific limits
# of a single operation, even when other calls in the module work normally.
_OFFLINE = "test_offline_extensions.OfflineExtensions.test_guest_calls"
_COMMUNITY = ("offline", _OFFLINE)
_STREAM = "test_stream_output.StreamOutput.test_guest_commands"
_GX2_DEVICE = "test_dma_services.DmaServicesTests.test_device_state_shader_patches_and_predication"
_ENCODE = "test_lzma_encode.LzmaEncode.test_roundtrip"
_MIX = ("stereo_mix", "test_mix_audio.MixAudio.test_device_controls_aux_and_envelope")
_OUTPUT = "test_mix_audio.MixAudio.test_mode_master_and_ppc_budget"
_HEAP = "test_block_heap.BlockHeap.test_guest_block_allocator"
_ADAPTERS = {
    "foreground": (
        "foreground_only",
        "test_local_compat.LocalCompat.test_guest_catalog",
    ),
    "compression": (
        "compression",
        "test_local_compat.LocalCompat.test_lzma_streams",
    ),
    "daemons": (
        "daemons",
        "test_local_compat.LocalCompat.test_daemon_and_keyboard_lifecycle",
    ),
    "registers": (
        "registers",
        "test_coreinit_services.CafeServices.test_guest_register_images",
    ),
    "graphics_local": (
        "graphics_local",
        _GX2_DEVICE,
    ),
    "profiling": (
        "profiling",
        "test_graphics_profiling.GraphicsProfiling.test_marker_observer_and_unavailable_metrics",
    ),
    "graphics_state": (
        "graphics_state",
        "test_gx2_register_io.RegisterIO.test_guest_register_io",
    ),
    "fixed_memory": (
        "fixed_memory",
        "test_coreinit_services.CafeServices.test_guest_dma_and_fixed_memory_map",
    ),
    "system": (
        "unavailable_system",
        "test_local_compat.LocalCompat.test_guest_catalog",
    ),
    "filesystem": (
        "restricted_filesystem",
        "test_async_blocks.AsyncBlocks.test_exclusion_callback_resubmit_and_result",
    ),
    "device": (
        "disconnected",
        "test_peripheral_services.PeripheralServices.test_disconnected_devices",
    ),
    "accessory": (
        "disconnected",
        "test_compatibility.Compatibility.test_device_contracts",
    ),
    "acp": (
        "acp_unavailable",
        "test_offline_adapters.OfflineAdapters.test_guest_failures",
    ),
    "network": ("offline", "test_offline_adapters.OfflineAdapters.test_guest_failures"),
    "foreign_save": (
        "isolated_saves",
        "test_offline_adapters.OfflineAdapters.test_guest_failures",
    ),
    "audio": (
        "shared_audio",
        "test_audio_aliases.AudioAliases.test_static_and_dynamic_exports",
    ),
}
_SERVICE_LIMITS = {
    "nn_olv.AddStampData__Q3_2nn3olv28UploadPostDataByPostAppParamFPCUcUi": _COMMUNITY,
    "nn_olv.GetAppDataSize__Q3_2nn3olv18DownloadedDataBaseCFv": _COMMUNITY,
    "nn_olv.GetMiiData__Q3_2nn3olv18DownloadedDataBaseCFP12FFLStoreData": _COMMUNITY,
    "nn_olv.GetPostId__Q3_2nn3olv18DownloadedPostDataCFv": _COMMUNITY,
    "nn_olv.SetSearchKey__Q3_2nn3olv19UploadPostDataParamFPCwUc": _COMMUNITY,
    "nn_olv.SetSearchKey__Q3_2nn3olv25DownloadPostDataListParamFPCw": _COMMUNITY,
    "nn_olv.SetTopicTag__Q3_2nn3olv19UploadPostDataParamFPCw": _COMMUNITY,
    "nn_olv.SetWork__Q3_2nn3olv28UploadPostDataByPostAppParamFPUcUi": _COMMUNITY,
    "nn_olv.__dt__Q3_2nn3olv28UploadPostDataByPostAppParamFv": _COMMUNITY,
    "nn_save.SAVEGetStatOtherApplication": ("isolated_saves", _OFFLINE),
    "nn_save.SAVEOpenFileOtherApplication": ("isolated_saves", _OFFLINE),
    "nn_acp.ACPMiiWrap": ("mii_unsupported", _STREAM),
    "nn_acp.ACPMiiUnwrap": ("mii_unsupported", _STREAM),
    "gx2.GX2RSetStreamOutBuffer": ("stream_registers", _STREAM),
    "gx2.GX2DrawStreamOut": ("stream_registers", _STREAM),
    "gx2.GX2SetStreamOutBuffer": ("stream_registers", _STREAM),
    "gx2.GX2SetStreamOutContext": ("stream_registers", _STREAM),
    "gx2.GX2SaveStreamOutContext": ("stream_registers", _STREAM),
    "padscore.WPADRegisterAllocator": ("unused_allocator", _STREAM),
    "coreinit.OSSetScreenCapturePermission": ("capture_preference", _STREAM),
    "coreinit.OSGetScreenCapturePermission": ("capture_preference", _STREAM),
    "snd_core.AXSetMode": ("stereo_mix", _OUTPUT),
    "snd_core.AXSetPpcLoadLimit": ("host_mix_budget", _OUTPUT),
    "snd_user.MIXInit": _MIX,
    "snd_user.MIXAssignChannel": _MIX,
    "snd_user.MIXReleaseChannel": (
        "stereo_mix",
        "test_mix_audio.MixAudio.test_release_steal_and_raw_ax_overrides",
    ),
    "snd_user.MIXSetSoundMode": _MIX,
    "snd_user.MIXInitInputControl": _MIX,
    "snd_user.MIXSetInput": _MIX,
    "snd_user.MIXInitDeviceControl": _MIX,
    "snd_user.MIXSetDeviceAux": _MIX,
    "snd_user.MIXUpdateSettings": _MIX,
}
_TESTS.update(
    {
        "coreinit.MEMInitBlockHeap": _HEAP,
        "coreinit.MEMAddBlockHeapTracking": _HEAP,
        "coreinit.MEMAllocFromBlockHeapEx": _HEAP,
        "coreinit.MEMAllocFromBlockHeapAt": _HEAP,
        "coreinit.MEMFreeToBlockHeap": _HEAP,
        "coreinit.MEMGetTrackingLeftInBlockHeap": _HEAP,
        "coreinit.MEMGetTotalFreeSizeForBlockHeap": _HEAP,
        "coreinit.MEMGetAllocatableSizeForBlockHeapEx": _HEAP,
        "coreinit.MEMDestroyBlockHeap": _HEAP,
        "snd_core.AXSetMasterVolume": _OUTPUT,
        "snd_core.AXSetVoiceSamplesAddr": "test_mix_audio.MixAudio.test_sample_address_preserves_playback",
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


_ASYNC_FS = "test_async_blocks.AsyncBlocks.test_exclusion_callback_resubmit_and_result"
for _family, _case in (
    (("gx2.GX2GetLastFrameGammaA gx2.GX2PatchDisplayList gx2.GX2QueryBeginConditionalRender "
      "gx2.GX2SetGPUTimeout gx2.GX2GetGPUTimeout gx2.GX2SetDefaultAllocator"), _GX2_DEVICE),
    (("lzma920.LzmaDecode lzma920.Lzma2Decode lzma920.LzmaDec_Init lzma920.Lzma2Dec_Init "
      "lzma920.LzmaDec_Free lzma920.LzmaDec_FreeProbs"), "test_local_compat.LocalCompat.test_lzma_streams"),
    ("lzma920.LzmaEnc_WriteProperties lzma920.Lzma2Enc_WriteProperties", _ENCODE),
    (("coreinit.PPCMffpscr coreinit.PPCMtfpscr coreinit.PPCSetFpIEEEMode coreinit.PPCSetFpNonIEEEMode "
      "coreinit.PPCIsync coreinit.PPCEieio coreinit.PPCSync"), "test_coreinit_services.CafeServices.test_guest_powerpc_accessors"),
    ("gx2.GX2SetComputeSampler gx2.GX2SetComputeTexture", "test_texture_levels.TextureLevelTests.test_rendered_views_and_sampling"),
    ("coreinit.__OSCalendarTimeToPOSIXTime", "test_coreinit_services.CafeServices.test_calendar_posix_seconds_and_ticks"),
    ("lzma920.LzmaCompress lzma920.GetMatchesSpec1", _ENCODE),
    (("nn_ndm.NDMInitialize nn_ndm.NDMFinalize nn_ndm.IsInitialized__Q2_2nn3ndmFv "
      "nn_ndm.Initialize__Q2_2nn3ndmFv nn_ndm.Finalize__Q2_2nn3ndmFv"),
     "test_local_compat.LocalCompat.test_daemon_and_keyboard_lifecycle"),
    ("coreinit.MPStartTaskQ coreinit.MPEnqueTask coreinit.MPRunTask",
     "test_coreinit_mp.TaskQueue.test_guest_abi_and_replay"),
    ("coreinit.IM_Open coreinit.IM_Close coreinit.IM_GetParameters coreinit.IM_SetParameter",
     "test_local_compat.LocalCompat.test_timers_and_policy"),
    ("h264.H264DECCheckDecunitLength h264.H264DECCheckSkipableFrame h264.H264DECFindDecstartpoint h264.H264DECFindIdrpoint",
     "test_local_compat.LocalCompat.test_stream_offsets"),
    ("avm.AVMGetTVScanMode avm.AVMSetTVUnderScan avm.AVMSetTVScanMode avm.AVMSetDRCGamma",
     "test_local_compat.LocalCompat.test_video_settings"),
    ("coreinit.MCP_GetTitleId coreinit.MCP_TitleList coreinit.MCP_GetTitleInfo",
     "test_local_compat.LocalCompat.test_guest_catalog"),
    ("proc_ui.ProcUICalcMemorySize proc_ui.ProcUISetMemoryPool proc_ui.ProcUIRegisterBackgroundCallback",
     "test_sysapp.SysAppTests.test_title_arguments_and_procui"),
    (("coreinit.FSCancelCommand coreinit.FSCloseDirAsync coreinit.FSReadDirAsync "
     "coreinit.FSWriteFileAsync coreinit.FSWriteFileWithPos coreinit.FSWriteFileWithPosAsync "
     "nn_save.SAVEFlushQuotaAsync nn_save.SAVEGetFreeSpaceSizeAsync nn_save.SAVEGetStatAsync "
     "nn_save.SAVEMakeDirAsync nn_save.SAVEOpenDirAsync nn_save.SAVEOpenFileAsync "
     "nn_save.SAVERemoveAsync nn_save.SAVERollbackQuotaAsync"), _ASYNC_FS),
    ("coreinit.OSInitCoroutine coreinit.OSSwitchCoroutine",
     "test_coreinit_services.CafeServices.test_stackful_coroutines"),
    ("coreinit.OSGetMemBound", "test_coreinit_services.CafeServices.test_memory_ranges"),
    ("coreinit.OSIsMainCore", "test_coreinit_services.CafeServices.test_fibers_and_core"),
    (("vpad.VPADEnableStickCrossClamp vpad.VPADDisableStickCrossClamp "
     "vpad.VPADSetRStickClampThreshold vpad.VPADGetRStickClampThreshold "
     "vpad.VPADDisableRStickZeroClamp"), "test_vpad_services.VpadServices.test_gamepad"),
    (("snd_core.AXUserBegin snd_core.AXUserEnd snd_core.AXUserIsProtected "
     "snd_core.AXSetVoiceLoopOffset snd_core.AXVoiceIsProtected"),
     "test_audio_aliases.AudioAliases.test_voice_offsets_and_protection"),
):
    _TESTS.update(dict.fromkeys(_family.split(), _case))

for _library in ("snd_core", "sndcore2"):
    for _name in ("AXMakeCompressorTable", "AXSetDeviceCompressorTable", "AXSetDeviceCompressor"):
        _SERVICE_LIMITS[f"{_library}.{_name}"] = (
            "stereo_mix", "test_audio_aliases.AudioAliases.test_device_callbacks_and_compression"
        )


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
            known = bool(ref) or module in compatibility._SYSTEM or native in exports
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
                symbol = module + "." + name
                test = _TESTS.get(symbol)
                if test:
                    row.update(support="tested", test="tests." + test)
                if symbol in _PROVISIONAL and not test:
                    row.update(support="provisional")
                    row["notes"].append("limited_body")
                if module == "zlib125" and test:
                    row.update(support="partial", policy_test=row["test"], test="")
                    row["notes"].append("zlib_host")
                policy = spec.get("service_providers", {}).get(native)
                if symbol in _SERVICE_LIMITS or policy in _ADAPTERS:
                    note, case = _SERVICE_LIMITS.get(symbol) or _ADAPTERS[policy]
                    if policy == "network" and (
                        module == "nn_nets2"
                        or (module == "nsysnet" and name in {"set_multicast_state", "socket_lib_init", "socket_lib_finish"})
                    ):
                        note = "socket_pool"
                        case = "test_local_compat.LocalCompat.test_socket_buffer_lifecycle"
                    if policy == "network" and module == "nsysnet" and name.startswith("get"):
                        case = "test_local_compat.LocalCompat.test_resolver_callbacks"
                    if policy == "network" and module == "nsysnet" and name.startswith(("netconf_", "NSSL")):
                        case = "test_local_compat.LocalCompat.test_offline_session"
                    if policy == "device" and module in {"nn_ccr", "nsysccr", "nsyshid", "nn_hpad", "vpadbase"}:
                        case = "test_local_compat.LocalCompat.test_guest_devices"
                    if policy == "accessory" and module == "vpad":
                        case = "test_vpad_services.VpadServices.test_gamepad"
                    if policy == "accessory" and module == "padscore" and name.startswith(
                        ("WBC", "WPADSetVSM", "WPADGetRadioSensitivity", "WPADiHIDParser")
                    ):
                        case = "test_vpad_services.VpadServices.test_process_and_motor"
                    if module == "avm" and name in {"AVMEnableCEC", "AVMDisableCEC"}:
                        case = "test_local_compat.LocalCompat.test_video_settings"
                    if module == "nn_pdm" and name.startswith("GetPlay"):
                        note, case = "local_diary", "test_diary.Diary.test_session_records_and_lifecycle"
                    if policy == "network" and module in {"nn_uds", "nn_dlp"}:
                        case = "test_local_compat.LocalCompat.test_radio_waits_and_cancellation"
                        if name.startswith("CreateNetwork__") and "bT1PCv" in name:
                            case = "test_radio_profile.RadioProfile.test_network_overload_and_beacon"
                    if policy == "device" and module in {"nn_nfp", "ntag"}:
                        case = "test_local_compat.LocalCompat.test_station_and_reader"
                    if policy == "accessory" and module == "sndcore2":
                        case = "test_audio_aliases.AudioAliases.test_renderer_rate_delay_and_decoder"
                    if policy == "foreign_save" and name.endswith("Async"):
                        case = _ASYNC_FS
                    if policy == "network" and module in {"nn_act", "nn_fp", "nn_boss"}:
                        case = "test_local_compat.LocalCompat.test_local_identity"
                    if policy == "network" and module == "nn_fp":
                        case = "test_local_compat.LocalCompat.test_local_profiles_and_completion"
                    if policy == "network" and name.startswith("GetStatus__Q2_2nn2ac"):
                        case = "test_local_compat.LocalCompat.test_local_identity"
                    if policy == "network" and (module == "nlibcurl" or name in {
                        "mw_socket", "recvfrom_ex", "recvfrom_multi", "sendto_multi",
                        "sendto_multi_ex", "getpeername", "get_socket_rm_fd",
                        "getsocklibopt", "setsocklibopt", "GetHostServerSettings__Q2_2nn3actFPcT1Uc",
                    }):
                        case = "test_local_compat.LocalCompat.test_optional_services"
                    if module == "nsyskbd" and name in {"KPRPutChar", "KPRGetChar"}:
                        note = "keyboard_queue"
                        case = "test_keyboard_queue.KeyboardQueue.test_direct_text_fifo"
                    if module == "nsyskbd" and name in {"KBDGetKey", "KBDGetChannelStatus"}:
                        note = "foreground_keyboard"
                        case = "test_local_compat.LocalCompat.test_foreground_keyboard"
                    if policy == "compression":
                        if name.startswith(("LzmaEnc", "Lzma2Enc")):
                            note, case = "compression_encode", _ENCODE
                        elif "MatchFinder" in name:
                            note, case = "compression_finder", _ENCODE
                    if policy == "daemons" and name.startswith((
                        "GetSchedulerDisableCount", "SuspendDaemonsAndDisconnect", "ResumeDaemonsAndConnect",
                    )):
                        case = "test_local_compat.LocalCompat.test_nested_background_pauses"
                    if policy == "registers":
                        if name.startswith("PPCM"):
                            note = "monitor_cycles"
                            case = "test_coreinit_services.CafeServices.test_guest_powerpc_accessors"
                        elif name == "OSSetPerformanceMonitor":
                            note = "monitor_cycles"
                            case = "test_coreinit_services.CafeServices.test_guest_user_performance_counters"
                        elif name in {"OSLoadCoroutine", "OSLoadContext", "__OSSetAndLoadContext"}:
                            case = "test_coreinit_services.CafeServices.test_live_context_and_coroutine_continuations"
                    if policy == "graphics_local":
                        if name == "GX2SubmitUserTimeStamp":
                            note = "graphics_timestamps"
                        elif name in {"GX2GetCurrentScanBuffer", "GX2MarkScanBufferCopied"}:
                            note = "graphics_scan"
                        elif name == "GX2GetLastFrameGammaB":
                            note = "graphics_gamma"
                        elif name.startswith(("GX2DebugCapture", "_GX2DebugSetCapture", "GX2NotifyMem")):
                            note = "graphics_capture"
                    if policy == "audio" and name.startswith("AXFX") and (
                        "Exp" in name or name == "AXFXMultiChReverbSettingsUpdateNoReset"
                    ):
                        case = "test_audio_aliases.AudioAliases.test_expanded_effects"
                    if policy == "audio" and name.startswith("AXFX") and name.endswith("Dpl2"):
                        case = "test_audio_aliases.AudioAliases.test_expanded_aux_layouts"
                    if policy == "audio" and name in {
                        "AXFXMultiChReverbSettingsUpdateNoReset", "AXFXMultiChReverbGetMemSize",
                    }:
                        case = "test_audio_aliases.AudioAliases.test_reverb_workspace_and_tail"
                    if policy == "audio" and re.fullmatch(r"AX(?:Register|Get)Aux[ABC]Callback", name):
                        case = "test_audio_aliases.AudioAliases.test_aux_bus_callbacks"
                    if policy == "audio" and name.startswith("AIGetDMA"):
                        case = "test_audio_aliases.AudioAliases.test_device_output_and_subwoofer_mix"
                    row.update(support="partial", test="", policy_test="tests." + case)
                    row["notes"].append(note)
                elif module in _PARTIAL:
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
                        row.pop("policy_test", None)
                        row["notes"].append("alias_mismatch")
            elif kind == "data" and raw == "coreinit" and name in compatibility._DATA:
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
