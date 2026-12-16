"""Compare PPC H.264 import callbacks with a reference decode of generated media."""

import argparse
import hashlib
import itertools
import re
import struct
import subprocess


def verify(
    ffmpeg, runner, raw, width, height, profile, per_frame=False, use_avcc=False
):
    markers = [m.start() for m in re.finditer(rb"\x00\x00(?:\x00)?\x01\x09", raw)]
    if not markers:
        raise ValueError("Insert H.264 access unit delimiters before decoding")
    markers[0] = 0
    markers.append(len(raw))
    packet = bytearray(struct.pack("<4I", width, height, profile, per_frame))
    for start, end in itertools.pairwise(markers):
        au = raw[start:end]
        if use_avcc:
            parts = re.split(rb"\x00\x00(?:\x00)?\x01", au)
            au = b"".join(struct.pack(">I", len(p)) + p for p in parts if p)
        packet += struct.pack("<I", len(au)) + au
    digest = (
        subprocess.check_output(
            [
                ffmpeg,
                "-v",
                "error",
                "-f",
                "h264",
                "-i",
                "pipe:0",
                "-an",
                "-fps_mode",
                "passthrough",
                "-pix_fmt",
                "nv12",
                "-f",
                "hash",
                "-hash",
                "sha256",
                "pipe:1",
            ],
            input=raw,
        )
        .decode()
        .strip()
        .split("=")[-1]
    )
    result = subprocess.check_output(runner, input=packet, timeout=120)
    actual = hashlib.sha256(result).hexdigest()
    if digest != actual or len(result) != (len(markers) - 1) * width * height * 3 // 2:
        raise AssertionError(f"Expected {digest}, got {actual}, {len(result)} bytes")
    print(
        f"{width}x{height} profile {profile}, {len(markers) - 1} NV12 frames, SHA-256 {digest}",
        flush=True,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument(
        "runner",
        nargs=argparse.REMAINDER,
        help="Path to the Linux test binary, optionally prefixed by QEMU",
    )
    args = parser.parse_args()
    for profile, idc, bframes in [
        ("baseline", 66, 0),
        ("main", 77, 0),
        ("high", 100, 2),
    ]:
        raw = subprocess.check_output(
            [
                args.ffmpeg,
                "-v",
                "error",
                "-f",
                "lavfi",
                "-i",
                "testsrc2=size=320x178:rate=30",
                "-frames:v",
                "10",
                "-pix_fmt",
                "yuv420p",
                "-profile:v",
                profile,
                "-c:v",
                "libx264",
                "-bf",
                str(bframes),
                "-x264-params",
                "aud=1",
                "-f",
                "h264",
                "pipe:1",
            ],
        )
        verify(args.ffmpeg, args.runner, raw, 320, 178, idc, per_frame=not bframes)
        verify(
            args.ffmpeg,
            args.runner,
            raw,
            320,
            178,
            idc,
            per_frame=not bframes,
            use_avcc=True,
        )


if __name__ == "__main__":
    main()
