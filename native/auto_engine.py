"""Rebuild the title-independent runtime from the local toolchain. Never package guest code."""

import concurrent.futures
import hashlib
import json
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

import gpu_report
import port
from package_guides import runtime_guide

ROOT = port.ROOT.parent
QA = ROOT / "local/qa04"
BUILD = QA / "build"
ENGINES = ROOT / "local/engines"
BASE = ENGINES / "04337a0c50e14801380da1cd45633722be23d7d71a2895616c12a926715e3250"
UNITS = [
    "main",
    "core",
    "platform/core_switch",
    "platform/input_switch",
    "motion/fusion",
    "platform/hostui_switch",
    "platform/main_switch",
    "hle/coreinit_misc",
    "hle/padscore",
    "hle/system_stubs",
    "hle/local_services",
    "hle/erreula",
    "hle/swkbd",
    "hle/offline_olv",
    "hle/ax",
    "hle/snd_user",
    "hle/fs",
    "hle/coreinit_mem",
    "hle/zlib_hle",
    "hle/sdk_LzFind",
    "hle/sdk_LzmaEnc",
    "hle/sdk_Lzma2Enc",
    "hle/lzma_encode",
    "threads",
    "gx2/gx2_core",
    "gx2/gx2_resources",
    "gx2/gx2_state",
    "gfx/deko/backend",
    "gfx/deko/draw",
    "gfx/deko/gpu_sync",
    "gfx/deko/memory",
    "gfx/deko/shaders_dk",
    "gfx/deko/surfaces",
    "nexo_offline",
]


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def obj(name):
    return name.replace("/", "_") + ".o"


def build(name):
    source = port.SRC / (name + ".cpp")
    out = BUILD / obj(name)
    if name == "nexo_offline":
        # Reproducible prelink described in native/H264.md. Never use a no-video fallback.
        src = QA / "h264/switch270/nexo_offline.o"
        if not src.is_file() or src.stat().st_mtime < max(
            source.stat().st_mtime, (port.SRC / "nexo_avc.h").stat().st_mtime
        ):
            import sys

            subprocess.run(
                [
                    sys.executable,
                    port.ROOT / "h264_build.py",
                    "switch",
                    src.parent,
                    "--adapter",
                    "--reuse",
                ],
                check=True,
            )
        shutil.copyfile(src, out)
        return
    flags = port.params() + ["-DNEXO_GENERIC=1"]
    for path in [port.HOME, port.WW, port.ROOT]:
        for variant in {str(path), path.as_posix()}:
            flags.append("-ffile-prefix-map=" + variant + "=.")
    if name.startswith(("gx2/", "gfx/deko/")):
        flags += ["-include", str(port.WW / "runtime/third_party/cemu/cemu_shim.h")]
    related = [
        source,
        port.SRC / "automatic.h",
        port.SRC / "runtime.h",
        port.SRC / "platform/host.h",
        port.SRC / "nexo_pad.h",
        port.SRC / "vpad_state.h",
        port.SRC / "motion/fusion.h",
        port.SRC / "nexo_display.h",
        port.SRC / "coffee_files.h",
        port.SRC / "coffee_launch.h",
        port.SRC / "coffee_game_dir.h",
        port.SRC / "coffee_metrics.h",
        port.SRC / "coffee_pacing.h",
        port.SRC / "coffee_keyboard.h",
        port.SRC / "coffee_prefetch.h",
        port.SRC / "coffee_image.h",
        port.SRC / "coffee_usage.h",
        *source.parent.glob("*.inc"),
        port.SRC / "hle/save_root.h",
        port.SRC / "hle/guest_menu.h",
        port.SRC / "gx2/generic_display.h",
        port.SRC / "hle/coreinit_generic_range.inc",
        *source.parent.glob("generic*.h"),
    ]
    if name in ("hle/zlib_hle", "hle/lzma_encode") or name.startswith("hle/sdk_"):
        related.extend((port.SRC / "hle/lzma_sdk").glob("*.[ch]"))
    if name in ("threads", "hle/fs", "hle/ax", "hle/coreinit_misc"):
        related.append(port.SRC / "service_callback.h")
    if name in ("core", "threads", "hle/coreinit_misc"):
        related.extend((port.SRC / "rpx_tls.h", port.SRC / "rpx_tls_loader.inc"))
    if name == "gfx/deko/draw":
        import rectangle_shader

        related.append(rectangle_shader.prepare(BUILD, port.DK / "tools/bin/uam2.exe"))
        flags.extend(["-I", str(BUILD)])
    for dep in [port.SRC / "coffee_return.h", ROOT / "resources/es/return_ui.inc"]:
        if dep.is_file():
            related.append(dep)
    if name in ("core", "threads", "hle/coreinit_mem"):
        related.append(port.SRC / "rpx_preinit.h")
    if name == "threads":
        related.extend(
            [
                port.SRC / "scheduler_tick.h",
                port.SRC / "hle/coreinit_generic_range.inc",
                *sorted((port.SRC / "hle").glob("coreinit*.inc")),
            ]
        )
    if name.startswith(("gx2/", "gfx/deko/")):
        # GX2 and Deko share the queue opcodes, query storage and blit contract.
        # A change in one directory can alter the ABI used by the other.
        related.extend(
            [
                port.SRC / "gx2/gx2_cmd.h",
                port.SRC / "gx2/generic_display.h",
                port.SRC / "gx2/generic_gpu.h",
                port.SRC / "gfx/deko/cpu_surface_copy.h",
                port.SRC / "gfx/texture_levels.h",
                *sorted((port.SRC / "gfx/deko").glob("*.h")),
            ]
        )
    if out.exists() and out.stat().st_mtime > max(x.stat().st_mtime for x in related):
        return
    print(name, flush=True)
    log = out.with_suffix(".log")
    with log.open("wb") as text:
        result = subprocess.run(
            flags + ["-o", out, "-c", source],
            cwd=BUILD,
            check=False,
            stdout=text,
            stderr=subprocess.STDOUT,
        )
    if result.returncode:
        raise RuntimeError(log.read_text(errors="replace")[:1600])


def service_providers(exports, symbols):
    """Match the built registry to reviewed adapters, including dynamic lookups."""
    registered = re.findall(r" [bBdD] _ZL\d+hle_reg_(\w+)\r?$", symbols, re.MULTILINE)
    entries = {"imp_" + name for name in registered}
    if set(exports) != entries or len(entries) != len(registered):
        raise ValueError(
            f"Unregistered or duplicate services: {sorted(set(exports) ^ entries)}"
        )
    providers = {}
    folder = port.SRC / "hle"

    def record(module, name, policy):
        key = f"imp_{module}_{name}"
        if key not in entries or key in providers:
            raise ValueError(f"Invalid compatibility service: {key}")
        providers[key] = policy

    for source, policies in (
        ("fs_unavailable.inc", {"coreinit": "filesystem", "nn_save": "filesystem"}),
        ("foreground_only.inc", {"sysapp": "foreground", "nn_cmpt": "foreground"}),
        ("system_unavailable.inc", {"coreinit": "system"}),
        ("coreinit_interrupts.inc", {"coreinit": "system"}),
        ("smd_ipc.inc", {"coreinit": "system"}),
        ("radio_bindings.inc", {"nn_uds": "network", "nn_dlp": "network"}),
        ("friend_offline.inc", {"nn_fp": "network"}),
        ("reader_bindings.inc", {"nn_nfp": "device"}),
        ("socket_pool.inc", {"nsysnet": "network", "nn_nets2": "network"}),
        ("offline_transport.inc", dict.fromkeys(("nlibcurl","nsysnet","nn_act"),"network")),
        ("net_session.inc", {"nsysnet": "network", "nn_ac": "network"}),
        ("pad_disconnected.inc", {"padscore": "accessory"}),
        ("vpad_disconnected.inc", {"vpad": "accessory"}),
        (
            "absent_devices.inc",
            dict.fromkeys(("avm", "vpadbase", "nn_hpad", "nn_ccr", "nsysccr", "nsyshid"), "device"),
        ),
        (
            "accessories.inc",
            {"tve": "accessory", "avm": "accessory", "padscore": "accessory"},
        ),
        (
            "peripheral_services.inc",
            {
                "nfc": "device",
                "ntag": "device",
                "camera": "device",
                "nsysuhs": "device",
            },
        ),
        (
            "profile_services.inc",
            dict.fromkeys(("nn_ac", "nn_act", "nn_boss", "nn_fp"), "network"),
        ),
        (
            "offline_adapters.inc",
            {
                "nn_ac": "network",
                "nn_acp": "acp",
                "nsysnet": "network",
                "nn_save": "foreign_save",
            },
        ),
    ):
        text = (folder / source).read_text("utf-8")
        for module, name in re.findall(r"^HLE\((\w+),\s*(\w+)\)", text, re.MULTILINE):
            record(module, name, policies[module])
    for name in (
        "OSGetCodegenCore", "OSGetCodegenMode", "OSGetSecCodeGenMode",
        "OSGetCodegenVirtAddrRange",
        "OSCodegenCopy", "OSSwitchSecCodeGenMode",
    ):
        record("coreinit", name, "fixed_memory")
    text = (folder / "fs_temp_api.inc").read_text("utf-8")
    for module, name in re.findall(
        r"^HLE\((\w+),\s*((?:TEMPOpenNewFile|TEMPChangeOthersMode|SAVEChangeGroup(?:AndOthers)?Mode|FSA?ChangeMode)(?:Async)?)\)",
        text, re.MULTILINE,
    ):
        record(module, name, "filesystem")
    text = (folder / "fs_async.inc").read_text("utf-8")
    for name in re.findall(
        r"^HLE\(nn_save, (SAVE(?:GetStat|OpenDir|OpenFile)Other(?:Demo|Normal)?Application(?:Variation)?Async)\)",
        text, re.MULTILINE,
    ):
        record("nn_save", name, "foreign_save")
    text = (folder / "ax_aliases.inc").read_text("utf-8")
    for source, module, name in re.findall(
        r"^AUDIO_ALIAS\((\w+),\s*(\w+),\s*(\w+)\)", text, re.MULTILINE
    ):
        if f"imp_{source}_{name}" not in entries:
            raise ValueError(f"Missing audio target: {source}.{name}")
        if name not in {
            "AXSetVoiceOffsetsEx", "AXGetDeviceUpsampleStage", "SPGetSoundEntry",
            "AXFXDelayExpGetMemSize", "AXFXChorusExpGetMemSize",
            "AXFXReverbHiExpGetMemSize", "AXFXReverbStdExpGetMemSize",
        }:
            record(module, name, "audio")
    for inc, module, label in (
        ("lzma_stream.inc", "lzma920", "compression"),
        ("lzma_encode.cpp", "lzma920", "compression"),
        ("lzma_finder.inc", "lzma920", "compression"),
        ("local_daemons.inc", "nn_ndm", "daemons"),
    ):
        source = (folder / inc).read_text("utf-8")
        for name in re.findall(r"^HLE\(\w+,\s*(\w+)\)", source, re.MULTILINE):
            if name in {
                "LzmaDecode", "Lzma2Decode", "LzmaCompress", "GetMatchesSpec1",
                "LzmaDec_Init", "Lzma2Dec_Init", "LzmaDec_Free", "LzmaDec_FreeProbs",
                "LzmaEnc_WriteProperties", "Lzma2Enc_WriteProperties",
                "NDMInitialize", "NDMFinalize", "IsInitialized__Q2_2nn3ndmFv",
                "Initialize__Q2_2nn3ndmFv", "Finalize__Q2_2nn3ndmFv",
            }:
                continue
            record(module, name, label)
    for key in entries:
        if key.startswith("imp_nn_pdm_GetPlay"):
            record("nn_pdm", key.removeprefix("imp_nn_pdm_"), "system")
    for name in ("KBDGetKey", "KBDGetChannelStatus", "KPRGetChar", "KPRPutChar"):
        record("nsyskbd", name, "device")
    for name in (
        "PPCMfmmcr0", "PPCMfmmcr1", "PPCMfpmc1", "PPCMfpmc2", "PPCMfpmc3", "PPCMfpmc4",
        "PPCMtmmcr0", "PPCMtmmcr1", "PPCMtpmc1", "PPCMtpmc2", "PPCMtpmc3", "PPCMtpmc4",
        "OSSaveContext", "OSSaveCoroutine", "OSSetPerformanceMonitor",
        "OSLoadContext", "__OSSetAndLoadContext", "OSLoadCoroutine",
    ):
        record("coreinit", name, "registers")
    for name in (
        "GX2SetMiscParam", "GX2SubmitUserTimeStamp", "GX2GetLastFrameGammaB",
        "GX2GetCurrentScanBuffer", "GX2MarkScanBufferCopied",
        "_GX2DebugSetCaptureInterface", "GX2DebugCaptureFrame", "GX2DebugCaptureFrames",
        "GX2NotifyMemAlloc", "GX2NotifyMemFree", "GX2ResetGPU",
    ):
        record("gx2", name, "graphics_local")
    for key in entries:
        if key in providers:
            continue
        if (
            re.fullmatch(
                r"imp_snd(?:_user|user2)_AXFX(?:Chorus|Delay|ReverbHi|ReverbStd)Exp"
                r"(?:Init|Settings|SettingsUpdate|Callback|Shutdown)", key
            )
            or re.fullmatch(
                r"imp_snduser2_AXFX(?:Chorus|Delay|ReverbHi|ReverbStd)"
                r"(?:Exp(?:Init|Settings|SettingsUpdate|Callback|Shutdown|GetMemSize)|GetMemSize)Dpl2",
                key,
            )
            or re.fullmatch(r"imp_sndcore2_AX(?:Register|Get)Aux[ABC]Callback", key)
            or key in {
                "imp_snduser2_AXFXMultiChReverbSettingsUpdateNoReset",
                "imp_snduser2_AXFXMultiChReverbGetMemSize",
            }
        ):
            providers[key] = "audio"
    profiling = (port.SRC / "gx2/generic_profiling.inc").read_text("utf-8")
    for name in re.findall(r"^HLE\(gx2,\s*(\w+)\)", profiling, re.MULTILINE):
        record("gx2", name, "profiling")
    for name in ("GX2SetAAMode", "GX2SetHiStencilInfo", "GX2SetSpecialState"):
        record("gx2", name, "graphics_state")
    for name in (
        "GX2DrawStreamOut",
        "GX2RSetStreamOutBuffer",
        "GX2SetStreamOutBuffer",
        "GX2SetStreamOutContext",
        "GX2SaveStreamOutContext",
    ):
        record("gx2", name, "stream")
    for name in ("ACPMiiWrap", "ACPMiiUnwrap"):
        record("nn_acp", name, "avatar")
    for name in ("SAVEGetStatOtherApplication", "SAVEOpenFileOtherApplication"):
        record("nn_save", name, "foreign_save")
    for name in ("getaddrinfo", "getnameinfo", "gethostbyaddr", "gethostbyname"):
        record("nsysnet", name, "network")
    for name in exports:
        if name.startswith("imp_nn_olv_"):
            record("nn_olv", name.removeprefix("imp_nn_olv_"), "community")
    return providers


def prepare(target):
    labels_es = port.runtime_labels_es()
    header = (port.SRC / "automatic.h").read_text(encoding="utf-8")
    release = re.search(
        r'^#define NEXO_AUTOMATIC_RELEASE "(\d+\.\d+\.\d+)"$', header, re.MULTILINE
    ).group(1)
    spec = json.loads((BASE / "runtime.json").read_text())
    for name in spec["files"]:
        if name in (
            "nexo_profile.o",
            "nexo_csv.h",
            "LEEME.txt",
            "ACTUALIZAR.txt",
        ) or name in map(obj, UNITS):
            continue
        if digest(BASE / name) != spec["files"][name]:
            raise ValueError(name)
        shutil.copyfile(BASE / name, target / name)
    for unit in UNITS:
        name = obj(unit)
        subprocess.run(
            [port.PFX + "strip.exe", "-g", "-o", target / name, BUILD / name],
            check=True,
        )
    for name in ["LEEME.txt", "ACTUALIZAR.txt"]:
        (target / name).write_bytes(runtime_guide("automatic", name))
    license_file = QA / "h264/switch270/OpenH264-LICENSE.txt"
    shutil.copyfile(license_file, target / license_file.name)
    for name in ("LEEME.txt", "ACTUALIZAR.txt"):
        with (target / name).open("ab") as doc:
            doc.write(b"\n\nCisco OpenH264\n" + license_file.read_bytes())
    flags = [x for x in spec["link"] if x != "@KIT@/nexo_profile.o"]
    # A guest may discover a whole service only at runtime via OSDynLoad.
    # Link every new unit explicitly so its HleReg constructors actually run.
    extra = [
        "@KIT@/" + obj(unit) for unit in UNITS if "@KIT@/" + obj(unit) not in flags
    ]
    insert = flags.index("-Wl,--start-group")
    flags[insert:insert] = ["automatic.o", *extra]
    gpu_report.add(target, flags)
    if any(flags.count("@KIT@/" + obj(unit)) != 1 for unit in UNITS):
        raise ValueError("A runtime object is missing from the link or listed twice.")
    output = subprocess.check_output(
        [
            port.PFX + "nm.exe",
            "--defined-only",
            *sorted(target.glob("*.o")),
            target / "support.a",
        ],
        stderr=subprocess.DEVNULL,
    ).decode(errors="replace")
    exports = sorted(set(re.findall(r" T (imp_\w+)\r?$", output, re.MULTILINE)))
    if not exports or re.search(
        r" [wW] imp_| T f_[0-9A-F]{8}(?:_orig)?\r?$", output, re.MULTILINE
    ):
        raise ValueError("Invalid runtime symbols")
    for path in target.iterdir():
        body = path.read_bytes().lower().replace(b"\\", b"/")
        if b"c:/users/" in body or b"nexo-mario" in body:
            raise ValueError(f"Local reference in {path.name}")
    dynamic = [
        symbol
        for symbol in exports
        if symbol.startswith(("imp_erreula_", "imp_swkbd_"))
    ]
    create = "ErrEulaCreate__3RplFPUcQ3_2nn7erreula10RegionTypeQ3_2nn7erreula8LangTypeP8FSClient"
    declared = json.loads((ROOT / "vendor/hle.json").read_text(encoding="utf-8"))
    required = {f"imp_{module}_{symbol}" for module, symbol in declared}
    if not required.issubset(exports) or "imp_erreula_" + create not in dynamic:
        raise ValueError(
            f"Incomplete automatic runtime: {sorted(required - set(exports))}"
        )
    result = {
        "format": 1,
        "type": "automatic",
        "release": release,
        "author": "Nexo",
        "hooks": [],
        "layouts": spec["layouts"],
        "dynamic_exports": dynamic,
        "repairs": [
            {
                "id": "preinit_completion",
                "fixed": "0.4.15",
                "affected": ["0.4.14"],
                "rpx_sha256": "ea5f2ee2f7bf54104b3faaa6cbd5d0323a37fc3a64475c2876fff45927ed9631",
                "branch": "0000007E",
                "lr": "02029E7C",
                "require_guest_abort": True,
                "labels": [
                    "Missing program initialization before a streaming callback",
                    labels_es["preinit_completion"],
                ],
            },
            {
                "id": "erreula_dynamic",
                "fixed": "0.4.2",
                "dynamic": "erreula." + create + " (func)",
                "labels": [
                    "Startup crash while loading the Wii U error viewer",
                    labels_es["erreula_dynamic"],
                ],
            },
            {
                "id": "vertex_commands",
                "fixed": "0.4.7",
                "affected": ["0.4.5"],
                "gpu": "vertex_size_index_header",
                "labels": [
                    "Vertex buffer command overlap",
                    labels_es["vertex_commands"],
                ],
            },
        ],
        "exports": exports,
        "service_providers": service_providers(exports, output),
        "link": flags,
        "files": {f.name: digest(f) for f in sorted(target.iterdir())},
    }
    (target / "runtime.json").write_text(
        json.dumps(result, sort_keys=True, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    print("Exports", len(exports), "files", len(result["files"]), flush=True)
    return digest(target / "runtime.json")


if __name__ == "__main__":
    BUILD.mkdir(parents=True, exist_ok=True)
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        list(pool.map(build, UNITS))
    with tempfile.TemporaryDirectory(dir=QA) as tmp:
        target = Path(tmp)
        key = prepare(target)
        if not (ENGINES / key).exists():
            shutil.copytree(target, ENGINES / key)
        print(key)
        (QA / "engine.txt").write_text(key)
