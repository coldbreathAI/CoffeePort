"""Verify exact audio RPL bindings through the real registry and dynamic loader."""

import json
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from core.wut_reference import lookup
from tests import test_audio_compat as compat
from tests.test_ax_lifecycle import ROOT, SRC

ALIASES = re.findall(
    r"^AUDIO_ALIAS\((\w+), (\w+), (\w+)\)$",
    (SRC / "hle/ax_aliases.inc").read_text(encoding="utf-8"),
    re.MULTILINE,
)


def section(path, start, end):
    source = (SRC / path).read_text(encoding="utf-8")
    begin = source.index(start)
    return source[begin : source.index(end, begin)]


def driver():
    host = compat.driver().split('#include "hle/ax_remix.inc"', 1)[0]
    host = host.replace("#define HLE(lib, fn) static void fn(Cpu* c)", "")

    registration = (
        "using PpcFunc = void (*)(Cpu*);\n"
        + section("runtime.h", "struct HleReg {", "PpcFunc hle_find(")
        + section(
            "core.cpp",
            "static std::vector<HleReg*>& hle_registry",
            "PpcFunc hle_find_any",
        )
        + section("runtime.h", "#define HLE(lib, name)", "// argument helpers")
    )
    at = host.index("static uint32_t arg(")
    host = host[:at] + registration + host[at:]
    host += section("savestate.h", "namespace ss {", "// ---- UI") + "}\n"
    host += section("hle/ax.cpp", "void ax_ss_save", "static void start_renderer(")
    for first, last in (
        ("AXGetDeviceMode", "AXSetDRCVSLC"),
        ("AXFreeVoice", "AXSetVoiceRmtIIR"),
        ("AXRegisterCallback", "AXPrepareEfxData"),
    ):
        host += section(
            "hle/ax.cpp", f"HLE(snd_core, {first})", f"HLE(snd_core, {last})"
        )
    return host


class AudioAliases(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        reference = Path(
            os.getenv("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD")
        )
        compiler = (
            next(
                (reference.parent / "Switch2-SDK/host").glob(
                    "llvm-mingw-*/bin/clang++.exe"
                ),
                None,
            )
            or shutil.which("clang++")
            or shutil.which("g++")
        )
        if not compiler:
            raise RuntimeError("Host C++ compiler required for audio alias tests")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        (work / "audio_host.inc").write_text(driver(), encoding="utf-8")
        loader = section(
            "hle/coreinit_misc.cpp",
            "static std::mutex g_dyn_mutex;",
            "// ---------------------------------------------------------------- system info",
        )
        (work / "audio_loader.inc").write_text(loader, encoding="utf-8")
        entries = "".join(
            f'{{"{old}", "{new}", "{fn}", imp_{old}_{fn}, imp_{new}_{fn}}},\n'
            for old, new, fn in ALIASES
        )
        (work / "audio_entries.inc").write_text(entries, encoding="utf-8")
        cls.exe = work / "aliases.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O2",
                "-static",
                "-pthread",
                "-I",
                SRC,
                "-I",
                SRC / "hle",
                "-I",
                work,
                SRC.parent / "tests/check_audio_aliases.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work,
            check=True,
            timeout=60,
        )

    def test_exact_module_pairs_and_reference_exports(self):
        modules = {"snd_core": "sndcore2", "snd_user": "snduser2"}
        destinations = set()
        for old, new, name in ALIASES:
            self.assertEqual(modules[old], new)
            self.assertEqual(lookup(new, name).get("kind"), "function", (new, name))
            destinations.add(f"imp_{new}_{name}")
        self.assertEqual(len(destinations), len(ALIASES))
        self.assertEqual(len(ALIASES), 230)
        # A standalone source checkout does not include archived engine kits.
        for path in (ROOT / "local/engines").glob("c530c72d*/runtime.json"):
            previous = set(json.loads(path.read_text(encoding="utf-8"))["exports"])
            self.assertEqual(len(previous), 1051)
            self.assertFalse(destinations & previous)
            # The first kit predates the new voice, MIX and device handlers.
            original = ALIASES[:62]
            self.assertTrue(
                all(f"imp_{old}_{name}" in previous for old, _, name in original)
            )

    def test_static_and_dynamic_exports(self):
        subprocess.run(
            [self.exe, "exports"], cwd=self.exe.parent, check=True, timeout=8
        )

    def test_aux_bus_callbacks(self):
        subprocess.run([self.exe, "aux"], cwd=self.exe.parent, check=True, timeout=8)

    def test_reverb_workspace_and_tail(self):
        subprocess.run([self.exe, "resizing"], cwd=self.exe.parent, check=True, timeout=8)

    def test_delay_filter_and_chorus_sweep(self):
        subprocess.run([self.exe, "scalars"], cwd=self.exe.parent, check=True, timeout=8)

    def test_expanded_aux_layouts(self):
        subprocess.run([self.exe, "shapes"], cwd=self.exe.parent, check=True, timeout=8)

    def test_expanded_effects(self):
        subprocess.run([self.exe, "expanded"], cwd=self.exe.parent, check=True, timeout=8)

    def test_legacy_effect_aliases_share_delay_state(self):
        subprocess.run([self.exe, "effects"], cwd=self.exe.parent, check=True, timeout=8)

    def test_multivoice_channels_and_registers(self):
        subprocess.run([self.exe, "groups"], cwd=self.exe.parent, check=True, timeout=8)

    def test_multivoice_reservation_and_drop_callbacks(self):
        subprocess.run([self.exe, "slots"], cwd=self.exe.parent, check=True, timeout=8)

    def test_multivoice_debug_state(self):
        subprocess.run([self.exe, "pool"], cwd=self.exe.parent, check=True, timeout=8)

    def test_device_queries_and_offset_bases(self):
        subprocess.run([self.exe, "query"], cwd=self.exe.parent, check=True, timeout=8)

    def test_voice_source_boundaries(self):
        subprocess.run([self.exe, "ranges"], cwd=self.exe.parent, check=True, timeout=8)

    def test_device_output_and_subwoofer_mix(self):
        subprocess.run([self.exe, "pcm"], cwd=self.exe.parent, check=True, timeout=8)

    def test_sound_tables_and_effect_sizes(self):
        subprocess.run([self.exe, "assets"], cwd=self.exe.parent, check=True, timeout=8)

    def test_device_callbacks_and_compression(self):
        subprocess.run([self.exe, "devices"], cwd=self.exe.parent, check=True, timeout=8)

    def test_voice_offsets_and_protection(self):
        subprocess.run([self.exe, "voices"], cwd=self.exe.parent, check=True, timeout=8)

    def test_legacy_channels_and_gamepad_output(self):
        subprocess.run([self.exe, "legacy_mix"], cwd=self.exe.parent, check=True, timeout=8)

    def test_renderer_rate_delay_and_decoder(self):
        subprocess.run([self.exe, "renderer"], cwd=self.exe.parent, check=True, timeout=8)

    def test_remote_pcm_queue(self):
        subprocess.run([self.exe, "remote"], cwd=self.exe.parent, check=True, timeout=8)

    def test_shared_renderer(self):
        subprocess.run([self.exe, "render"], cwd=self.exe.parent, check=True, timeout=8)
