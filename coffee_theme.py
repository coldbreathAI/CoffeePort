"""CoffeePort's local vector assets, fonts, palette and standard Qt controls."""

import json
from functools import lru_cache
from pathlib import Path

from PySide6.QtCore import QByteArray, Qt
from PySide6.QtGui import (
    QColor,
    QFont,
    QFontDatabase,
    QIcon,
    QPainter,
    QPalette,
    QPixmap,
)
from PySide6.QtSvg import QSvgRenderer
from PySide6.QtWidgets import QApplication

ASSETS = Path(__file__).resolve().with_name("coffee_assets")
DESIGN = json.loads((ASSETS / "medidas-y-colores.json").read_text(encoding="utf-8"))
_mode = "light"
_loaded = False


def color(role):
    return QColor(DESIGN[_mode][role])


def dark():
    return _mode == "dark"


def motion_ok():
    # Honour Windows' client-area animation preference, including changes while open.
    import sys

    if sys.platform == "win32":
        import ctypes

        enabled = ctypes.c_int()
        if ctypes.windll.user32.SystemParametersInfoW(
            0x1042, 0, ctypes.byref(enabled), 0
        ):
            return bool(enabled.value)
    return QApplication.isEffectEnabled(Qt.UIEffect.UI_General)


def font(px, weight=700):
    f = QFont("Segoe UI")
    f.setPixelSize(max(1, round(px)))
    f.setWeight(QFont.Weight(weight))
    f.setHintingPreference(QFont.PreferNoHinting)
    return f


@lru_cache(maxsize=180)
def _raster(name, tint, w, h):
    src = (ASSETS / (name + ".svg")).read_text("utf-8").replace("currentColor", tint)
    pm = QPixmap(w * 2, h * 2)
    pm.fill(Qt.transparent)
    p = QPainter(pm)
    QSvgRenderer(QByteArray(src.encode())).render(p)
    p.end()
    pm.setDevicePixelRatio(2)
    return pm


def brand():
    return _raster("marca/CoffeePort-" + ("oscuro" if dark() else "claro"), "", 212, 54)


def glyph(name, tint, size=20):
    n = max(1, round(size))
    return _raster("lucide/" + name, QColor(tint).name(), n, n)


def app_icon():
    return QIcon(str(ASSETS.parent / "tools" / "coffeeport.ico"))


def install(mode):
    global _mode, _loaded
    app = QApplication.instance()
    if not _loaded:
        for path in sorted((ASSETS / "nunito").glob("*.ttf")):
            if QFontDatabase.addApplicationFont(str(path)) < 0:
                raise RuntimeError("Cannot load " + path.name)
        # Qt's offscreen backend can lack the system fixed-pitch face.
        import os

        mono = Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts" / "consola.ttf"
        if mono.is_file() and "Consolas" not in QFontDatabase.families():
            QFontDatabase.addApplicationFont(str(mono))
        if "Segoe UI" not in QFontDatabase.families():
            for file in ("segoeui.ttf", "segoeuib.ttf", "seguisb.ttf"):
                if (mono.parent / file).is_file():
                    QFontDatabase.addApplicationFont(str(mono.parent / file))
        _loaded = True
    system = app.styleHints().colorScheme()
    _mode = (
        ("dark" if system == Qt.ColorScheme.Dark else "light")
        if mode == "system"
        else mode
    )
    if _mode not in ("light", "dark"):
        _mode = "light"
    app.setFont(font(14, 400))
    pal = QPalette()
    for role, name in {
        "Window": "surface",
        "WindowText": "primaryText",
        "Text": "primaryText",
        "Base": "surface",
        "AlternateBase": "shelfTop",
        "Button": "secondaryButtonTop",
        "ButtonText": "primaryText",
        "BrightText": "actionText",
        "ToolTipBase": "surface",
        "ToolTipText": "primaryText",
        "PlaceholderText": "muted",
        "Highlight": "selectedSurface",
        "HighlightedText": "actionLabel",
        "Link": "actionLabel",
        "Accent": "selectionRing",
        "Light": "shelfTop",
        "Mid": "fieldBorder",
        "Dark": "divider",
    }.items():
        pal.setColor(getattr(QPalette.ColorRole, role), color(name))
    for role in (QPalette.ButtonText, QPalette.Text, QPalette.WindowText):
        pal.setColor(QPalette.Disabled, role, color("muted"))
    app.setPalette(pal)
    app.setStyleSheet(stylesheet())


def stylesheet():
    tokens = dict(DESIGN[_mode])
    tokens.update(
        error="#ffb5af" if dark() else "#9a3232",
        warn="#ffdc99" if dark() else "#81520b",
        alert="#38272a" if dark() else "#ffedea",
        caution="#3b3426" if dark() else "#fff2d6",
    )
    return """
QWidget#main,QWidget#pane,QScrollArea,QScrollArea>QWidget>QWidget,QDialog,QMessageBox{{background:{surface};color:{primaryText};}}
QScrollArea{{border:0;}}
QFrame#sidebar{{background:{shelfTop};border-right:1px solid {divider};}}
QFrame#panel,QFrame#project,QFrame#choice,QFrame#drop,QFrame#flyout{{background:{shelfTop};border:1px solid {divider};border-radius:14px;}}
QFrame#drop{{border:1px dashed {fieldBorder};}}
QFrame#drop[drag="true"]{{border:2px dashed {selectionRing};background:{selectedSurface};}}
QFrame#flyout{{background:{field};border-color:{fieldBorder};}}
QFrame#project:hover,QFrame#choice:hover{{border-color:{fieldBorder};}}
QFrame#selected{{border:1px solid {selectionRing};border-radius:14px;background:{selectedSurface};}}
QFrame#line{{background:{divider};max-height:1px;}}
QLabel{{border:none;background:transparent;color:{primaryText};font:400 14px 'Segoe UI';}}
QLabel#brand{{font:700 19px 'Segoe UI';letter-spacing:-.6px;}}
QLabel#title{{font:700 30px 'Segoe UI';letter-spacing:-1px;}}
QLabel#logTitle{{font-size:21px;font-weight:600;}}
QLabel#section{{font-size:18px;font-weight:600;}}
QLabel#item{{font-size:14px;font-weight:600;color:{sectionTitle};}}
QLabel#desc{{font-size:14px;color:{secondaryText};}}
QLabel#small{{font-size:13px;color:{secondaryText};}}
QLabel#caption{{font:600 11px 'Segoe UI';color:{muted};letter-spacing:1.3px;}}
QLabel#trail{{font:500 13px 'Segoe UI';color:{secondaryText};}}
QLabel#status{{font:400 12px 'Segoe UI';color:{secondaryText};}}
QLabel#state,QLabel[badge="1"]{{border-radius:7px;background:{selectedSurface};color:{actionLabel};font:600 12px 'Segoe UI';padding:3px 9px;}}
QLabel[badge="1"][tone="neutral"],QLabel[badge="1"][tone="purple"]{{background:{field};color:{secondaryText};}}
QLabel[badge="1"][tone="warn"],QLabel#state[alert="true"]{{background:{caution};color:{warn};}}
QLabel[badge="1"][tone="red"],QLabel#error{{color:{error};background:{alert};border-radius:7px;padding:5px;}}
QPushButton,QComboBox,QLineEdit,QMenu{{font:400 14px 'Segoe UI';color:{primaryText};background:{secondaryButtonTop};border:1px solid {fieldBorder};border-radius:9px;}}
QPushButton{{font-weight:500;min-height:20px;padding:7px 13px;}}
QPushButton:hover,QComboBox:hover{{background:{fieldBorder};}}
QPushButton:pressed{{background:{divider};}}
QPushButton:checked{{background:{selectedSurface};color:{actionLabel};}}
QPushButton#primary{{background:{actionBottom};border:1px solid {actionTop};color:white;font-weight:600;}}
QPushButton#primary:hover{{background:{actionTop};}}
QPushButton#primary:pressed{{background:#1555AD;}}
QPushButton#link,QPushButton#nav{{background:transparent;border:1px solid transparent;color:{secondaryText};}}
QPushButton#link{{padding:5px 8px;color:{actionLabel};}}
QPushButton#nav{{padding:9px 10px;text-align:left;font:500 14px 'Segoe UI';color:{primaryText};}}
QPushButton#nav[mini="true"]{{text-align:center;padding:9px 0;}}
QPushButton#nav:hover,QPushButton#link:hover{{background:{divider};color:{primaryText};}}
QPushButton#nav:checked{{background:{selectedSurface};color:{actionLabel};font-weight:600;}}
QPushButton#round{{min-height:34px;max-height:34px;min-width:34px;max-width:34px;padding:0;border-radius:17px;background:{shelfTop};border:1px solid {divider};}}
QPushButton#round:hover{{background:{fieldBorder};}}
QPushButton:focus,QPushButton#nav:focus,QPushButton#link:focus,QPushButton#round:focus,QPushButton#primary:focus,QLineEdit:focus,QComboBox:focus{{border:1px solid {selectionRing};}}
QPushButton:disabled,QPushButton#primary:disabled{{background:{divider};border-color:{divider};color:{muted};}}
QPushButton#nav:disabled{{background:transparent;color:{muted};border-color:transparent;}}
QLineEdit,QComboBox{{padding:8px 11px;background:{field};min-height:20px;selection-background-color:{actionBottom};selection-color:white;}}
QComboBox::drop-down{{border:none;width:24px;}}
QComboBox QAbstractItemView,QMenu{{background:{field};color:{primaryText};padding:5px;border:1px solid {fieldBorder};selection-background-color:{selectedSurface};selection-color:{actionLabel};}}
QMenu::item{{padding:7px 22px 7px 12px;border-radius:6px;}}
QMenu::item:selected{{background:{selectedSurface};color:{actionLabel};}}
QMenu::separator{{height:1px;background:{divider};margin:4px;}}
QScrollBar:vertical{{background:transparent;width:8px;margin:4px 1px;}}
QScrollBar::handle:vertical{{background:{fieldBorder};min-height:36px;border-radius:3px;}}
QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{{height:0;}}
QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{{background:transparent;}}
QProgressBar{{background:{divider};height:6px;max-height:6px;border:0;border-radius:3px;}}
QProgressBar::chunk{{border-radius:3px;background:{selectionRing};}}
QPlainTextEdit{{border:1px solid {divider};border-radius:10px;background:{log};color:{primaryText};padding:10px;font:13px 'Consolas';selection-background-color:{selectedSurface};selection-color:{actionLabel};}}
QToolTip{{color:{primaryText};background:{field};border:1px solid {fieldBorder};padding:5px;font:400 13px 'Segoe UI';}}
""".format(**tokens)
