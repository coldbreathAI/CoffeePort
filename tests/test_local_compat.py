"""Guest ABI tests for local identity, friend requests and unavailable devices."""

import lzma
import os
import random
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class LocalCompat(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        reference = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host = next(
            (reference.parent / "Switch2-SDK/host").glob(
                "llvm-mingw-*/bin/clang++.exe"
            ),
            None,
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for local service tests")
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        cls.exe = Path(work.name) / "local-compat.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-pthread",
                "-static",
                "-O2",
                "-I",
                ROOT / "native/include",
                ROOT / "native/tests/check_local_compat.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work.name,
            check=True,
            timeout=90,
        )

    def check(self, mode):
        subprocess.run([self.exe, mode], cwd=self.exe.parent, check=True, timeout=10)

    def test_optional_services(self):
        self.check("optional")

    def test_local_identity(self):
        self.check("identity")

    def test_friends_offline(self):
        self.check("friends")

    def test_disconnected_microphone(self):
        self.check("mic")

    def test_external_data(self):
        self.check("external")

    def test_guest_devices(self):
        self.check("guest_devices")

    def test_timers_and_policy(self):
        self.check("timers_and_policy")

    def test_video_settings(self):
        self.check("video_settings")

    def test_stream_offsets(self):
        self.check("stream_offsets")

    def test_guest_catalog(self):
        self.check("guest_catalog")

    def test_resolver_callbacks(self):
        self.check("resolver")

    def test_daemon_and_keyboard_lifecycle(self):
        self.check("lifecycle")

    def test_nested_background_pauses(self):
        self.check("scheduler")

    def test_foreground_keyboard(self):
        self.check("keys")

    def test_lzma_streams(self):
        noise = random.Random(433).randbytes(7200)
        with (self.exe.parent / "stream.bin").open("wb") as stream:
            for kind, codec in enumerate((lzma.FILTER_LZMA1, lzma.FILTER_LZMA2), 1):
                for raw in (b"A", b"Archive" * 50, noise, b"XYZ" * 4500):
                    packed = lzma.compress(
                        raw, format=lzma.FORMAT_RAW, filters=[{"id": codec, "dict_size": 4096}]
                    )
                    stream.write(struct.pack(">BHH4x", kind, len(packed), len(raw)))
                    stream.write(packed)
                    stream.write(raw)
        self.check("stream_cases")

    def test_lzma_guest_buffers(self):
        random_source = random.Random(431)
        noise = random_source.randbytes(7000)
        cases = [b"", b"A", b"LZMA" * 800, noise, noise + noise + noise[:4500]]
        with (self.exe.parent / "vectors.bin").open("wb") as stream:
            for lc, lp, pb in [(0, 0, 0), (3, 0, 2), (2, 2, 4), (0, 3, 1)]:
                options = {"id": lzma.FILTER_LZMA1, "dict_size": 65536, "lc": lc, "lp": lp, "pb": pb}
                for data in cases:
                    packed = lzma.compress(data, format=lzma.FORMAT_RAW, filters=[options])
                    stream.write(struct.pack("<BI3x", (pb * 5 + lp) * 9 + lc, 65536))
                    stream.write(struct.pack(">II", len(packed), len(data)))
                    stream.write(packed)
                    stream.write(data)
        self.check("lzma")

    def test_background_records(self):
        self.check("background_records")

    def test_local_profiles_and_completion(self):
        self.check("social")

    def test_socket_buffer_lifecycle(self):
        self.check("sockets")

    def test_local_radio_queues(self):
        self.check("radio")

    def test_radio_waits_and_cancellation(self):
        self.check("radio_waits")

    def test_station_and_reader(self):
        self.check("peripherals")

    def test_guest_shared_buffers(self):
        self.check("smd")

    def test_offline_session(self):
        self.check("offline_session")
