"""Build desktop and console icons from the layered CoffeePort artwork."""

import argparse
import struct
from pathlib import Path

from PySide6.QtCore import QBuffer, QByteArray, QIODevice, QSize, Qt
from PySide6.QtGui import QImage, QPainter, QPainterPath
from PySide6.QtSvg import QSvgRenderer

ROOT = Path(__file__).resolve().parents[1]
MARK = ROOT / "coffee_assets/brand/CoffeePort.svg"
SIZES = (16, 20, 24, 32, 36, 40, 48, 64, 96, 128, 256)


def render(size, square=False):
    # Apply the same mask in the painter. Qt SVG does not reliably clip
    # embedded PNG layers. The console menu supplies its own outer frame.
    data = MARK.read_bytes().replace(b' clip-path="url(#tile)"', b"")
    svg = QSvgRenderer(QByteArray(data))
    if not svg.isValid() or svg.defaultSize() != QSize(256, 256):
        raise ValueError("Invalid CoffeePort symbol")
    result = QImage(size * 4, size * 4, QImage.Format_ARGB32_Premultiplied)
    result.fill(Qt.transparent)
    with QPainter(result) as painter:
        if not square:
            painter.setRenderHint(QPainter.Antialiasing)
            mask = QPainterPath()
            edge = result.width()
            radius = edge * 56 / 256
            mask.addRoundedRect(0, 0, edge, edge, radius, radius)
            painter.setClipPath(mask)
        svg.render(painter)
    return result.scaled(size, size, Qt.IgnoreAspectRatio, Qt.SmoothTransformation)


def ico_bytes():
    """Use 32-bit DIB resources at small sizes, PNG for the large shell views."""
    directory = bytearray(struct.pack("<HHH", 0, 1, len(SIZES)))
    offset = 6 + 16 * len(SIZES)
    images = bytearray()
    for n in SIZES:
        icon = render(n).convertToFormat(QImage.Format_ARGB32)
        if n <= 48:
            # Positive DIB height stores rows bottom-up and includes the AND mask.
            dib = struct.pack(
                "<IiiHHIIiiII", 40, n, 2 * n, 1, 32, 0, n * n * 4, 0, 0, 0, 0
            )
            inverted = icon.flipped(Qt.Vertical)
            rows = bytes(inverted.constBits())
            blob = dib + rows + bytes(((n + 31) // 32) * 4 * n)
        else:
            # Qt inherits screen DPI from the active GUI. Keep PNG metadata
            # identical for command-line builds and interactive Windows sessions.
            icon.setDotsPerMeterX(3780)
            icon.setDotsPerMeterY(3780)
            buf = QBuffer()
            if not buf.open(QIODevice.WriteOnly) or not icon.save(buf, "PNG"):
                raise OSError("Could not encode CoffeePort icon")
            blob = bytes(buf.data())
        directory.extend(
            struct.pack("<4BHHII", n % 256, n % 256, 0, 0, 1, 32, len(blob), offset)
        )
        images.extend(blob)
        offset += len(blob)
    return bytes(directory + images)


def nro_icon(dest):
    icon = render(256, square=True).convertToFormat(QImage.Format_RGB888)
    if not icon.save(str(dest), "JPEG", 97):
        raise OSError("Could not encode CoffeePort homebrew icon")


def header():
    icon = render(54).convertToFormat(QImage.Format_RGBA8888)
    values = struct.unpack("<2916I", bytes(icon.constBits()))
    lines = [
        "// Drawing routine: MPL-2.0. Icon artwork: see resources/artwork/NOTICE.txt.",
        "// Generated from CoffeePort.svg with tools/brand.py --header",
        "#pragma once",
        "static void draw_coffee_logo(u32* pixels,u32 pitch,int x,int y){",
        "    static constexpr u32 icon[54*54]={",
    ]
    lines.extend(
        "        "
        + ",".join(f"0x{value:08x}" for value in values[start : start + 9])
        + ","
        for start in range(0, len(values), 9)
    )
    lines.extend(
        (
            "    };",
            "    for(int j=0;j<54;j++)for(int i=0;i<54;i++){",
            "        const u32 c=icon[j*54+i],a=c>>24;",
            "        auto& dst=pixels[(y+j)*pitch+x+i];",
            "        if(!a)continue;",
            "        if(a==255){dst=c;continue;}",
            "        const auto channel=[&](unsigned shift){",
            "            return ((((c>>shift)&255)*a+((dst>>shift)&255)*(255-a)+127)/255)<<shift;",
            "        };",
            "        dst=0xff000000|channel(0)|channel(8)|channel(16);",
            "    }",
            "}",
            "",
        )
    )
    return "\n".join(lines)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--header", action="store_true")
    cli.add_argument("--nro", type=Path)
    opt = cli.parse_args()
    if opt.header:
        (ROOT / "native/launcher/brand.h").write_text(
            header(), encoding="ascii", newline="\n"
        )
    if opt.nro:
        nro_icon(opt.nro)
