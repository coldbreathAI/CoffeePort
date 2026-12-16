"""Vector artwork, icons and visual tokens for the desktop workspace."""

from PySide6.QtCore import QByteArray, QRectF, Qt
from PySide6.QtGui import QIcon, QPainter, QPixmap
from PySide6.QtSvg import QSvgRenderer
from PySide6.QtWidgets import QWidget

MINT = "#64e3d0"
SUB = "#98aabd"
PATHS = {
    "sun": "M12 7a5 5 0 1 1 0 10 5 5 0 1 1 0-10M12 2V4M12 20V22M2 12H4M20 12H22M5 5L6 6M18 18L19 19M5 19L6 18M18 6L19 5",
    "moon": "M21 13A9 9 0 1 1 11 3A7 7 0 0 0 21 13Z",
    "collapse": "M14 6 8 12 14 18",
    "upload": "M4 14V19Q4 21 6 21H18Q20 21 20 19V14M12 16V3M7 8 12 3 17 8",
    "cards": "M3 3H10V10H3ZM14 3H21V10H14ZM3 14H10V21H3ZM14 14H21V21H14Z",
    "wrench": "M20 3L16 7 17 10 20 11 23 8A6 6 0 0 1 15 15L8 22Q5 23 3 21T3 17L11 10A6 6 0 0 1 20 3Z",
    "box": "M3 7 12 2 21 7 12 12ZM3 7V17L12 22 21 17V7M12 12V22M8 5L16 9",
    "home": "M3 10 12 3 21 10V20Q21 21 20 21H15V14H9V21H4Q3 21 3 20Z",
    "library": "M4 4V20 M9 4V20 M14 5L20 20 M3 6H5 M8 17H10",
    "logs": "M3 12H7L10 4 14 20 17 12H21 M3 4H5 M19 20H21",
    "pad": "M6 6Q3 6 2 17Q2 21 5 19L9 15H15L19 19Q22 21 22 17Q21 6 18 6Z M5 10H9M7 8V12 M16 11h.3 M18.5 9h.3",
    "settings": "M4 7H9M13 7H20M4 17H12M16 17H20 M9 7a2 2 0 1 0 4 0a2 2 0 1 0-4 0 M12 17a2 2 0 1 0 4 0a2 2 0 1 0-4 0",
    "add": "M5 12H19 M12 5V19",
    "folder": "M2 7V5Q2 4 4 4H9L12 7H20Q22 7 22 9V18Q22 20 20 20H4Q2 20 2 18Z M3 10H21",
    "file": "M5 3H14L19 8V21H5Z M14 3V9H19 M9 13H15 M9 17H14",
    "right": "M5 12H19 M13 6 19 12 13 18",
    "back": "M19 12H5M11 6 5 12 11 18",
    "chev": "M9 6 15 12 9 18",
    "more": "M6 9 12 15 18 9",
    "check": "M5 12 10 17 20 6",
    "retry": "M3 11A9 9 0 1 1 5 18 M3 4V11H10",
    "zip": "M3 5H21V9H3Z M5 9V20H19V9 M10 13H14",
    "download": "M12 3V15M7 10 12 15 17 10 M4 16V20H20V16",
    "search": "M10 3A7 7 0 1 0 10 17A7 7 0 1 0 10 3 M15 15 21 21",
    "globe": "M12 2A10 10 0 1 0 12 22A10 10 0 1 0 12 2M2 12H22M12 2Q4 12 12 22Q20 12 12 2",
    "chip": "M5 5H19V19H5Z M9 9H15V15H9Z M9 2V5M15 2V5M9 19V22M15 19V22M2 9H5M2 15H5M19 9H22M19 15H22",
    "expand": "M14 4H20V10M20 4 10 14M10 5H4V20H19V14",
    "clock": "M12 3A9 9 0 1 0 12 21A9 9 0 1 0 12 3M12 7V12L16 14",
    "close": "M6 6 18 18 M18 6 6 18",
    "help": "M12 3A9 9 0 1 0 12 21A9 9 0 1 0 12 3 M9 9Q9 6 12 6Q15 6 15 9Q15 11 12 12V13 M12 17V17.1",
    "shield": "M12 2 20 5V12Q20 18 12 22Q4 18 4 12V5Z M8 12 11 15 16 9",
    "link": "M10 13Q8 10 12 7L15 4Q20 1 22 7Q22 9 17 13 M14 11Q16 14 12 17L9 20Q4 23 2 17Q2 15 7 11",
}


def raster(raw, size):
    p = QPixmap(size * 2, size * 2)
    p.fill(Qt.transparent)
    q = QPainter(p)
    QSvgRenderer(QByteArray(raw.encode())).render(q)
    q.end()
    p.setDevicePixelRatio(2)
    return p


def mark(name, tint=SUB, size=20):
    from coffee_theme import ASSETS, app_icon, color, glyph

    if name == "logo":
        return app_icon().pixmap(size, size)
    if tint == SUB:
        tint = color("secondaryText").name()
    elif tint == MINT:
        tint = color("actionLabel").name()
    key = {
        "clock": "clock-3",
        "right": "arrow-right",
        "back": "chevron-left",
        "chev": "chevron-right",
        "add": "plus",
        "more": "chevron-down",
        "library": "list",
    }.get(name, name)
    if (ASSETS / "lucide" / (key + ".svg")).is_file():
        return glyph(key, tint, size)
    return raster(
        f'<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24"><path d="{PATHS[name]}" stroke="{tint}" fill="none" stroke-width="1.85" stroke-linecap="round" stroke-linejoin="round"/></svg>',
        size,
    )


def icon(name, color=SUB, size=20):
    return QIcon(mark(name, color, size))


class Diagram(QWidget):
    def __init__(self, mode):
        super().__init__()
        self.setMinimumSize(105, 83)
        self.mode = mode
        self.refresh_theme()

    def refresh_theme(self):
        from coffee_theme import color

        mode = self.mode
        rects = {
            "tv": [(6, 5, 148, 82)],
            "gamepad": [(6, 5, 148, 82)],
            "pip": [(6, 5, 148, 82), (98, 52, 51, 29)],
            "split": [(4, 21, 89, 50), (98, 30, 58, 33)],
        }
        art = ""
        for i, (x, y, w, h) in enumerate(rects[mode]):
            c, b = (
                (color("secondaryText").name(), color("field").name())
                if i or mode == "gamepad"
                else (color("actionLabel").name(), color("selectedSurface").name())
            )
            art += f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="5" fill="{b}" stroke="{c}" stroke-width="1.8"/><path d="M{x + w * 0.13} {y + h * 0.69}l{w * 0.23} -{h * 0.34} {w * 0.16} {h * 0.17} {w * 0.12} -{h * 0.11} {w * 0.2} {h * 0.28}" stroke="{c}" stroke-width="1.8" fill="none"/>'
        self.svg = QSvgRenderer(
            QByteArray(
                f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 160 92">{art}</svg>'.encode()
            )
        )

    def paintEvent(self, e):
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        w = min(self.width(), self.height() * 160 / 92)
        self.svg.render(
            p,
            QRectF(
                (self.width() - w) / 2,
                (self.height() - w * 92 / 160) / 2,
                w,
                w * 92 / 160,
            ),
        )
        p.end()
