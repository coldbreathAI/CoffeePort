"""Compact navigation and responsive project screens."""

from PySide6.QtCore import QSize, Qt
from PySide6.QtWidgets import (
    QFrame,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QPlainTextEdit,
    QProgressBar,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QVBoxLayout,
    QWidget,
)

import coffee_theme as theme
from coffee_home import Banner, activity_text, small_icon
from core import portable
from core.edition import VERSION
from core.locales import spanish
from core.presentation import project_state, state_text
from studio import icon, mark


def layout(w=None, *, v=False, pad=0, gap=8):
    lay = (QVBoxLayout if v else QHBoxLayout)(w)
    lay.setContentsMargins(*((pad,) * 4 if isinstance(pad, int) else pad))
    lay.setSpacing(gap)
    return lay


def caption(text, name="small"):
    item = QLabel()
    item.setTextFormat(Qt.PlainText)
    item.setText(text)
    item.setObjectName(name)
    return item


class Action(QPushButton):
    def __init__(self, title, func, glyph="", kind="secondary", tip=None):
        super().__init__(("  " if glyph and title else "") + title)
        self.kind = kind
        self.glyph = glyph
        self.setObjectName("primary" if kind == "cta" else kind)
        self.setCursor(Qt.PointingHandCursor)
        self.setIconSize(QSize(17, 17))
        if kind == "round":
            self.setFixedSize(36, 36)
            self.setSizePolicy(QSizePolicy.Fixed, QSizePolicy.Fixed)
        if tip:
            self.setToolTip(tip)
        self.setAccessibleName(tip or title or glyph)
        self.clicked.connect(lambda _: func())
        self.refresh_theme()

    def refresh_theme(self):
        if not self.glyph:
            return
        glyph = self.glyph
        if glyph == "appearance":
            glyph = "sun" if theme.dark() else "moon"
        tint = (
            "actionText"
            if self.kind == "cta"
            else "actionLabel"
            if self.isChecked() or self.kind == "link"
            else "primaryText"
            if self.kind == "round"
            else "secondaryText"
        )
        self.setIcon(icon(glyph, theme.color(tint).name(), 17))


class Header(QFrame):
    """The sidebar stays visible during navigation. Its labels collapse at narrow widths."""

    def __init__(self, win):
        super().__init__()
        t = win.t
        self.win = win
        self.setObjectName("sidebar")
        self.nav = {}
        self.captions = []
        self.slim = None
        rail = layout(self, v=True, pad=(12, 19, 12, 16), gap=5)
        brand = layout(pad=(7, 0, 3, 7), gap=10)
        self.badge = caption("")
        self.badge.setPixmap(mark("logo", size=36))
        brand.addWidget(self.badge)
        self.word = QWidget()
        word = layout(self.word, v=True, gap=0)
        word.addWidget(caption("CoffeePort", "brand"))
        word.addWidget(caption("v" + VERSION, "status"))
        brand.addWidget(self.word, 1)
        self.collapse = Action(
            "",
            self.toggle,
            "collapse",
            "link",
            t("Toggle sidebar", spanish("desktop", "toggle_sidebar")),
        )
        self.collapse.setFixedSize(30, 32)
        self.collapse.setFocusPolicy(Qt.ClickFocus)
        brand.addWidget(self.collapse)
        rail.addLayout(brand)

        def group(txt):
            rail.addSpacing(15)
            lab = caption("   " + txt, "caption")
            self.captions.append(lab)
            rail.addWidget(lab)
            rail.addSpacing(2)

        def item(key, name, symbol, callback):
            b = Action(name, callback, symbol, "nav", name)
            b.setCheckable(True)
            active = {
                "detail": "library",
                "work": "home",
                "result": "home",
                "knowledge": "logs",
            }.get(win.page, win.page)
            b.setChecked(active == key)
            b.setEnabled(not win.worker)
            b.refresh_theme()
            self.nav[key] = (b, name)
            rail.addWidget(b)
            return b

        group(t("WORKSPACE", spanish("desktop", "workspace_section")))

        def create():
            if win.page == "home":
                self.main.setChecked(True)
                win.new_project_menu(self.main)
            else:
                win.navigate("home")

        self.main = item("home", t("New port", spanish("desktop", "new_port")), "add", create)
        self.list_button = item(
            "library",
            t("Library", spanish("desktop", "library")),
            "cards",
            lambda: win.navigate("library"),
        )
        item(
            "ports",
            t("Output folder", spanish("desktop", "output_folder")),
            "folder",
            win.open_destination,
        )
        group(t("TOOLS", spanish("desktop", "tools_section")))
        item(
            "logs",
            t("Diagnostics", spanish("desktop", "diagnostics")),
            "logs",
            lambda: win.navigate("logs"),
        )
        item("pad", "GamePad", "pad", lambda: win.navigate("pad"))
        rail.addStretch()
        item(
            "settings",
            t("Settings", spanish("desktop", "settings")),
            "settings",
            lambda: win.navigate("settings"),
        )
        rail.addSpacing(6)
        rail.addWidget(win.line())
        rail.addSpacing(6)
        self.engine = QWidget()
        bottom = layout(self.engine, pad=(12, 0, 2, 0))
        light = caption("●")
        good = portable.available()
        light.setStyleSheet(
            "color:" + ("#35c68c" if good else "#efa747") + ";font:14px 'Segoe UI';"
        )
        bottom.addWidget(light)
        bottom.addWidget(
            caption(
                t("Engine ready", spanish("desktop", "engine_ready"))
                if good
                else t("Check engine", spanish("desktop", "check_engine")),
                "status",
            )
        )
        bottom.addStretch()
        rail.addWidget(self.engine)
        self.gear = Action(
            "",
            win.open_appearance,
            "appearance",
            "round",
            t("Appearance", spanish("desktop", "appearance")),
        )
        self.adapt(win.width())

    def toggle(self):
        self.win.collapsed = not self.win.collapsed
        self.adapt(self.win.width())

    def adapt(self, width):
        slim = width < 940 or self.win.collapsed
        if slim == self.slim:
            return
        self.slim = slim
        self.setFixedWidth(74 if slim else 218)
        for w in [self.word, self.engine, *self.captions]:
            w.setVisible(not slim)
        self.badge.setVisible(not slim or width < 940)
        self.collapse.setVisible(width >= 940)
        self.collapse.glyph = "chev" if slim else "collapse"
        self.collapse.refresh_theme()
        for b, name in self.nav.values():
            b.setText("" if slim else "  " + name)
            b.setProperty("mini", slim)
            b.style().unpolish(b)
            b.style().polish(b)


class Appearance(QFrame):
    def __init__(self, win):
        super().__init__(win.centralWidget())
        self.setObjectName("flyout")
        t = win.t
        col = layout(self, v=True, pad=10, gap=3)
        self.options = {}
        for k, title, glyph in [
            ("system", t("System", spanish("desktop", "system")), "chip"),
            ("light", t("Light", spanish("desktop", "light")), "sun"),
            ("dark", t("Dark", spanish("desktop", "dark")), "moon"),
        ]:
            b = Action(title, lambda k=k: win.set_theme(k), glyph, "nav")
            b.setCheckable(True)
            self.options[k] = b
            col.addWidget(b)
        self.settings = Action(
            t("Settings", spanish("desktop", "settings")),
            lambda: win.navigate("settings"),
            "settings",
            "nav",
        )
        col.addWidget(self.settings)
        self.settings.setVisible(not win.worker)
        self.win = win
        self.setFixedWidth(192)
        self.refresh_theme()
        self.adjustSize()
        self.hide()

    def refresh_theme(self):
        for k, btn in self.options.items():
            btn.setChecked(k == self.win.theme)
            btn.refresh_theme()


class ProjectList(QWidget):
    def __init__(self, win):
        super().__init__()
        t = win.t
        col = layout(self, v=True, gap=12)
        top = layout()
        self.query = QLineEdit()
        self.query.setClearButtonEnabled(True)
        self.query.setPlaceholderText(
            t("Search by name or title ID", spanish("desktop", "search_by_title"))
        )
        self.query.setAccessibleName(self.query.placeholderText())
        top.addWidget(self.query, 1)
        self.grid = Action(
            t("New port", spanish("desktop", "new_port")), lambda: win.navigate("home"), "add", "cta"
        )
        top.addWidget(self.grid)
        col.addLayout(top)
        self.rows = []
        self.empty = caption("")
        self.empty.setAlignment(Qt.AlignCenter)
        self.empty.setWordWrap(True)
        col.addWidget(self.empty)
        contents = QWidget()
        contents.setObjectName("pane")
        area = layout(contents, v=True, gap=7)
        for p, d in win.projects():
            row = QFrame()
            row.setObjectName("project")
            line = layout(row, pad=(13, 11, 13, 11), gap=12)
            line.addWidget(small_icon(win, p))
            desc = layout(v=True, gap=2)
            title = caption(" ".join(d["title"].split()), "item")
            title.setToolTip(title.text())
            title.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
            desc.addWidget(title)
            desc.addWidget(
                caption(
                    "   ·   ".join(
                        filter(None, [d.get("title_id"), activity_text(win, p, d)])
                    ),
                    "status",
                )
            )
            line.addLayout(desc, 1)
            lab = caption(state_text(project_state(d, p), win.lang), "status")
            lab.setWordWrap(True)
            lab.setFixedWidth(140)
            lab.setAlignment(Qt.AlignRight | Qt.AlignVCenter)
            line.addWidget(lab)
            op = Action(
                t("Open", spanish("desktop", "open")),
                lambda p=p, d=d: win.show_project(p, d),
                "",
                "secondary",
            )
            line.addWidget(op)
            more = Action(
                "", lambda: None, "ellipsis", "round", t("More options", spanish("desktop", "more_options"))
            )
            more.clicked.connect(lambda _, b=more, p=p, d=d: win.project_menu(b, p, d))
            line.addWidget(more)
            area.addWidget(row)
            self.rows.append(
                (row, (title.text() + " " + str(d.get("title_id", ""))).casefold())
            )
        area.addStretch()
        win.scroll = QScrollArea()
        win.scroll.setWidgetResizable(True)
        win.scroll.setWidget(contents)
        win.scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        col.addWidget(win.scroll, 1)
        self.win = win
        self.query.textChanged.connect(self.filter)
        self.filter("")

    def start_search(self):
        if self.query.text():
            self.query.clear()
        else:
            self.win.go_back()

    def filter(self, text):
        any_match = False
        for row, title in self.rows:
            show = text.strip().casefold() in title
            row.setVisible(show)
            any_match |= show
        self.empty.setVisible(not any_match)
        if not any_match:
            self.empty.setMinimumHeight(155)
            self.empty.setText(
                self.win.t("No matches", spanish("desktop", "no_matches"))
                if self.rows
                else self.win.t(
                    "Your projects will appear here after the first build.",
                    spanish("desktop", "empty_library"),
                )
            )


class BuildPanel(QWidget):
    def __init__(self, win, record):
        super().__init__()
        t = win.t
        col = layout(self, v=True, gap=14)
        src = win.worker.jobs[0][0]
        if isinstance(src, tuple):
            src = src[0]
        if record or (src and win.worker.jobs[0][1] in ("port", "rebuild")):
            col.addWidget(
                Banner(
                    win,
                    record[0] if record else src,
                    record[1]["title"] if record else src.name,
                )
            )
        win.step = caption(t("Preparing…", spanish("desktop", "preparing")), "item")
        win.step.setWordWrap(True)
        col.addWidget(win.step)
        win.bar = QProgressBar()
        win.bar.setRange(0, 0)
        win.bar.setTextVisible(False)
        col.addWidget(win.bar)
        self.log = win.console = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.log.setMaximumBlockCount(3000)
        self.log.setMinimumHeight(100)
        col.addWidget(self.log, 1)
        row = layout()
        row.addStretch()
        win.stopbtn = Action(t("Cancel", spanish("desktop", "cancel")), win.cancel, "close")
        row.addWidget(win.stopbtn)
        col.addLayout(row)
