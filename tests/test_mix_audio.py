"""Run the legacy MIX exports through the AX renderer with synthetic PCM."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests import test_audio_compat as compat
from tests.test_ax_lifecycle import SRC


def driver():
    # Reuse the in-memory AX host, including its capture of submitted samples.
    host = compat.driver().split('#include "hle/ax_remix.inc"', 1)[0]
    host += "static void trace_voice_start(Cpu*, uint32_t, uint32_t) {}\n"
    source = (SRC / "hle/ax.cpp").read_text(encoding="utf-8")
    # Include the production in-memory serializer without the platform UI.
    state = (SRC / "savestate.h").read_text(encoding="utf-8")
    host += "#include <vector>\n#include <string>\n"
    host += state[state.index("namespace ss {") : state.index("// ---- UI")] + "}\n"
    host += source[
        source.index("void ax_ss_save") : source.index("static void start_renderer(")
    ]
    for start, end in (
        ("AXGetDeviceMode", "AXSetDeviceUpsampleStage"),
        ("AXFreeVoice", "AXSetVoiceSrcRatio"),
        ("AXSetVoiceSrcType", "AXSetVoiceAdpcm"),
    ):
        begin = source.index(f"HLE(snd_core, {start})")
        host += source[begin : source.index(f"HLE(snd_core, {end})", begin)]
    return host


class MixAudio(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        reference = Path(
            os.getenv("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD")
        )
        host = next(
            (reference.parent / "Switch2-SDK/host").glob(
                "llvm-mingw-*/bin/clang++.exe"
            ),
            None,
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for MIX tests")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        (work / "mix_host.inc").write_text(driver(), encoding="utf-8")
        cls.exe = work / "mix.exe"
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
                SRC.parent / "tests/check_mix_audio.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work,
            check=True,
            timeout=60,
        )

    def check(self, scenario):
        subprocess.run([self.exe, scenario], cwd=self.exe.parent, check=True, timeout=8)

    def test_device_controls_aux_and_envelope(self):
        self.check("levels")

    def test_mode_master_and_ppc_budget(self):
        self.check("output")

    def test_sample_address_preserves_playback(self):
        self.check("samples")

    def test_release_steal_and_raw_ax_overrides(self):
        self.check("lifecycle")

    def test_invalid_controls_leave_playing_voices_intact(self):
        self.check("bounds")

    def test_mix_state_roundtrip_and_legacy_snapshots(self):
        self.check("snapshot")
