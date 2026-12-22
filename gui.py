"""CoffeePort desktop. Native Qt controls and optional Nintendo artwork."""

import re
import shutil
import sys
import threading
import traceback
from pathlib import Path

from PySide6.QtCore import QEvent, QSize, Qt, QThread, QTimer, QUrl, Signal
from PySide6.QtGui import QDesktopServices, QShortcut
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
    QComboBox,
    QDialog,
    QFileDialog,
    QFrame,
    QHBoxLayout,
    QLabel,
    QListWidget,
    QMainWindow,
    QMenu,
    QMessageBox,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QVBoxLayout,
    QWidget,
)

import coffee_home
import coffee_theme as theme
from coffee_views import Action, Appearance, BuildPanel, Header, ProjectList
from core import (
    delivery,
    knowledge,
    memory,
    pipeline,
    portable,
    project_bin,
    report,
    review,
)
from core.build import read, store
from core.catalog import INPUT_PATTERNS, grouped_selection
from core.edition import CONFIG, VERSION
from core.identity import port_identity, validate_identity
from core.locales import spanish
from core.presentation import (
    install_note,
    make_report,
    missing_note,
    package_note,
    project_state,
    readable,
    resume_note,
    review_text,
    short_progress,
    state_text,
    tr,
    zip_step,
)
from core.sd_layout import GAMES
from core.session_report import graphics_fields
from core.tasks import run_task
from studio import MINT, SUB, Diagram, icon, mark

FORMATS = " ".join(INPUT_PATTERNS)
MODES = {
    "census": ("Scan Wii U dependencies", spanish("desktop", "scan_wii_u_dependencies")),
    "port": ("Create a port", spanish("desktop", "create_a_port")),
    "prepare": ("Inspect files", spanish("desktop", "inspect_files")),
    "c": ("Translate to C", spanish("desktop", "translate_to_c")),
    "arm64": ("Compile ARM64 library", spanish("desktop", "compile_arm64_library")),
    "wud": ("Expand WUX to WUD", spanish("desktop", "expand_wux_to_wud")),
    "rebuild": ("Rebuild separately", spanish("desktop", "rebuild_separately")),
    "logs": ("Read logs only", spanish("desktop", "read_logs_only")),
    "repair": ("Diagnose and repair", spanish("desktop", "diagnose_and_repair")),
    "tools": ("Verify local tools", spanish("desktop", "verify_local_tools")),
}
PAGES = {
    "home": ("New port", spanish("desktop", "new_port")),
    "library": ("Library", spanish("desktop", "library")),
    "logs": ("Diagnostics", spanish("desktop", "diagnostics")),
    "knowledge": ("Fix history", spanish("desktop", "fix_history")),
    "pad": ("GamePad", spanish("desktop", "gamepad")),
    "settings": ("Settings", spanish("desktop", "settings")),
}
LAYOUTS = {
    "tv": ("TV only", spanish("desktop", "tv_only")),
    "gamepad": ("GamePad only", spanish("desktop", "gamepad_only")),
    "pip": ("Picture in picture", spanish("desktop", "picture_in_picture")),
    "split": ("Side by side", spanish("desktop", "side_by_side")),
}


def box(parent, vertical=False, margin=0, space=10):
    layout = (QVBoxLayout if vertical else QHBoxLayout)(parent)
    if type(margin) is int:
        margin = (margin,) * 4
    layout.setContentsMargins(*margin)
    layout.setSpacing(space)
    return layout


def part(parent, kind="", vertical=False, margin=0, space=10, stretch=0, widget=None):
    f = widget if widget is not None else QFrame()
    if kind:
        f.setObjectName(kind)
    parent.addWidget(f, stretch)
    return box(f, vertical, margin, space)


def label(parent, text, kind="", wrap=False, stretch=0):
    a = QLabel()
    a.setTextFormat(Qt.PlainText)
    a.setText(str(text))
    a.setObjectName(kind)
    a.setWordWrap(wrap)
    if wrap:
        a.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Preferred)
    parent.addWidget(a, stretch)
    return a


def refresh_icon(w):
    name = w.property("symbol")
    if not name:
        return
    token = w.property("tint") or "secondaryText"
    tint = theme.color(token).name()
    if isinstance(w, QLabel):
        w.setPixmap(mark(name, tint, w.width()))
    elif isinstance(w, QPushButton):
        w.setIcon(icon(name, tint, 20))


def symbol(parent, name, size=19, color=SUB):
    item = label(parent, "")
    item.setProperty("symbol", name)
    item.setProperty("tint", "actionLabel" if color == MINT else "secondaryText")
    item.setFixedSize(size, size)
    refresh_icon(item)
    return item


def button(parent, text, callback, name="", kind="secondary", tip=None, stretch=0):
    b = QPushButton(("  " if name and text and not text.startswith(" ") else "") + text)
    b.setObjectName(kind)
    b.setCursor(Qt.PointingHandCursor)
    if name:
        b.setProperty("symbol", name)
        b.setProperty(
            "tint",
            "actionText"
            if kind == "primary"
            else "actionLabel"
            if kind == "link"
            else "secondaryText",
        )
        b.setIconSize(QSize(19, 19))
        refresh_icon(b)
    if tip:
        b.setToolTip(tip)
    b.setAccessibleName(tip or text.strip() or name)
    b.clicked.connect(lambda _: callback())
    if parent is not None:
        parent.addWidget(b, stretch)
    return b


def tag(parent, text, tone="mint"):
    x = label(parent, text)
    x.setProperty("badge", "1")
    x.setProperty("tone", tone)
    x.setFixedHeight(27)


def tone(state):
    return {
        "ready": "mint",
        "error": "red",
        "pending": "warn",
        "missing_imports": "warn",
        "resume_port": "mint",
        "unsupported_edition": "warn",
        "arm64": "purple",
        "dlc": "purple",
        "update": "purple",
    }.get(state, "neutral")


def check_type(path):
    return path.suffix.casefold() == ".log" or (
        path.is_dir() and path.name.casefold() == "logs"
    )


def open_item(path):
    p = Path(path).absolute()
    if not p.exists() or (
        p.is_file()
        and p.suffix.lower() not in (".html", ".zip", ".txt", ".json", ".log")
    ):
        raise ValueError("File unavailable")
    if not QDesktopServices.openUrl(QUrl.fromLocalFile(str(p))):
        raise OSError(str(p))


class Worker(QThread):
    message = Signal(str)
    outcome = Signal(object)

    def __init__(self, jobs, output, lang, author="", version="", destination=None):
        super().__init__()
        self.jobs, self.output, self.lang = jobs, output, lang
        self.author, self.version, self.destination = author, version, destination
        self.stop = threading.Event()

    def run(self):
        try:
            with port_identity(self.author, self.version, self.lang):
                if self.destination and self.output.is_dir():
                    # Keep project removal locked until export has finished too.
                    with project_bin.building(self.output):
                        self.run_batch()
                else:
                    self.run_batch()
        except InterruptedError:
            self.stop.set()
        except Exception as exc:  # noqa: BLE001 - catch preflight and batch errors
            self.outcome.emit(
                {
                    "kind": "failure",
                    "mode": self.jobs[0][1],
                    "source": self.jobs[0][0],
                    "message": str(exc),
                }
            )

    def run_batch(self):
        jobs = (
            list(grouped_selection(self.jobs, self.stop.is_set))
            if len(self.jobs) > 1
            else self.jobs
        )
        for i, (src, mode, game) in enumerate(jobs, 1):
            if self.stop.is_set():
                break
            self.message.emit(
                f"{i}/{len(jobs)}   ·   "
                + (
                    src[0].name
                    if isinstance(src, tuple)
                    else src.name
                    if src
                    else "CoffeePort"
                )
            )

            def log(msg):
                self.message.emit(short_progress(msg, self.lang))

            try:
                for result in run_task(
                    src, self.output, mode, log, self.stop.is_set, self.lang, game
                ):
                    if (
                        self.destination
                        and result.get("kind") == "game"
                        and result["data"].get("port", {}).get("status") == "ready"
                    ):
                        self.message.emit(
                            tr(
                                self.lang,
                                "Saving ZIP packages…",
                                spanish("desktop", "saving_zip_packages"),
                            )
                        )
                        try:
                            result["exports"] = delivery.publish(
                                result, self.destination, self.stop.is_set, log=log
                            )
                            if result["exports"]:
                                self.message.emit(
                                    tr(
                                        self.lang,
                                        "ZIP packages saved",
                                        spanish("desktop", "zip_packages_saved"),
                                    )
                                )
                        except InterruptedError:
                            self.stop.set()
                            result["export_error"] = tr(
                                self.lang, "Export cancelled.", spanish("desktop", "export_cancelled")
                            )
                        except (OSError, ValueError, TypeError, KeyError) as err:
                            result["export_error"] = str(err)
                    self.outcome.emit({**result, "source": src, "mode": mode})
            except InterruptedError:
                self.stop.set()
            except Exception as exc:  # noqa: BLE001 - catch per job and retain its diagnostic
                trace = None
                try:
                    import time

                    traces = self.output / "Diagnostics"
                    traces.mkdir(exist_ok=True, parents=True)
                    trace = traces / (str(time.time_ns()) + ".log")
                    trace.write_text(traceback.format_exc(), encoding="utf-8")
                except OSError:
                    trace = None
                self.outcome.emit(
                    {
                        "kind": "failure",
                        "source": src,
                        "mode": mode,
                        "message": str(exc),
                        "trace": trace,
                    }
                )


class Studio(QMainWindow):
    def __init__(self, initial=(), config=CONFIG):
        super().__init__()
        self.config = Path(config)
        try:
            settings = read(self.config)
            if not isinstance(settings, dict):
                settings = {}
        except (OSError, ValueError):
            settings = {}
        self._settings = dict(settings)
        self.pending_mode = "port"
        self.pending = []
        self.collapsed = False
        self.online = settings.get("artwork", True) is not False
        self.author = (
            settings["author"] if isinstance(settings.get("author"), str) else ""
        )
        self.version = (
            settings["version"] if isinstance(settings.get("version"), str) else ""
        )
        custom = settings.get("destination")
        self.destination = (
            Path(custom)
            if isinstance(custom, str) and Path(custom).is_absolute()
            else Path.home() / "CoffeePort" / "Ports"
        )
        self.art_pool = coffee_home.ArtworkQueue(self)
        self.close_after_cancel = False
        self.theme = settings.get("appearance", "system")
        if self.theme not in ("light", "dark", "system"):
            self.theme = "system"
        theme.install(self.theme)
        self.lang = "es" if settings.get("lang") == "es" else "en"
        path = settings.get("output")
        self.output = (
            Path(path)
            if isinstance(path, str) and Path(path).is_absolute()
            else pipeline.DEFAULT_OUTPUT
        )
        self.layout_mode = settings.get("layout", "tv")
        if not isinstance(self.layout_mode, str) or self.layout_mode not in LAYOUTS:
            self.layout_mode = "tv"
        self.worker = None
        self.results = []
        self.page = "home"
        self.memory_tab = "local"
        self.memory_build = None
        self.memory_page = 0
        self.selected = None
        self.screen_game = None
        self.controller_choices = {}
        self._return_focus = None
        self.setWindowTitle("CoffeePort")
        self.section = "build"
        self.active_record = None
        self.popup = None
        app = QApplication.instance()
        app.installEventFilter(self)
        app.styleHints().colorSchemeChanged.connect(self.system_appearance)
        QShortcut("Ctrl+F", self, activated=self.find_project)
        QShortcut("Ctrl+,", self, activated=lambda: self.navigate("settings"))
        QShortcut(
            "Ctrl+N", self, activated=lambda: self.new_project_menu(self.header.main)
        )
        QShortcut(
            "Ctrl+O", self, activated=lambda: None if self.worker else self.choose()
        )
        QShortcut("Alt+Left", self, activated=self.go_back)
        self.setWindowIcon(theme.app_icon())
        self.setAcceptDrops(True)
        self.setMinimumSize(820, 525)
        area = QApplication.primaryScreen().availableGeometry()
        self.resize(
            min(1036, int(area.width() * 0.88)), min(682, int(area.height() * 0.86))
        )
        self.move(area.center() - self.rect().center())
        self.draw()
        if initial:
            QTimer.singleShot(0, lambda: self.stage([Path(s) for s in initial]))

    def t(self, en, es):
        return tr(self.lang, en, es)

    def save(self):
        try:
            extras = dict(self._settings)
            for k, value, default in [
                ("author", self.author, ""),
                ("version", self.version, ""),
                ("artwork", self.online, True),
                (
                    "destination",
                    str(self.destination),
                    str(Path.home() / "CoffeePort" / "Ports"),
                ),
            ]:
                if value != default or k in extras:
                    extras[k] = value
            self.config.parent.mkdir(exist_ok=True, parents=True)
            store(
                self.config,
                {
                    **extras,
                    "appearance": self.theme,
                    "lang": self.lang,
                    "output": str(self.output),
                    "layout": self.layout_mode,
                },
            )
        except OSError as exc:
            self.warn(str(exc))

    def warn(self, s):
        QMessageBox.warning(self, "CoffeePort", s)

    def visit(self, path):
        try:
            open_item(path)
        except (OSError, ValueError):
            self.warn(
                self.t(
                    "This file is unavailable. Check your workspace.",
                    spanish("desktop", "file_unavailable"),
                )
            )

    def navigate(self, page):
        if self.worker:
            return
        self.page = page
        self.draw()

    def change_lang(self, lang):
        if self.worker:
            return
        self.lang = lang
        self.save()
        self.draw()

    def language_menu(self, anchor=None):
        popup = QMenu(self)
        for k, name in [("en", "English"), ("es", spanish("desktop", "language_name"))]:
            a = popup.addAction(name)
            a.setCheckable(True)
            a.setChecked(k == self.lang)
            a.triggered.connect(lambda _, key=k: self.change_lang(key))
        self.show_menu(popup, anchor or self.language)

    def update_look(self):
        theme.install(self.theme)
        widgets = self.centralWidget()
        if not widgets:
            return
        for widget in widgets.findChildren(QWidget):
            change = getattr(widget, "refresh_theme", None)
            if callable(change):
                change()
            refresh_icon(widget)
        widgets.update()

    def system_appearance(self, *_):
        if self.theme == "system":
            self.update_look()

    def set_theme(self, choice):
        if choice not in ("system", "light", "dark"):
            return
        self.theme = choice
        self.update_look()
        self.save()

    def position_popup(self):
        corner = self.header.gear.mapTo(
            self.centralWidget(), self.header.gear.rect().bottomRight()
        )
        self.popup.move(corner.x() - self.popup.width() + 1, corner.y() + 7)

    def open_appearance(self):
        if self.popup.isVisible():
            self.dismiss_popup()
            return
        focus = QApplication.focusWidget()
        if focus is not None and focus is not self.header.gear:
            self._return_focus = focus
        self.position_popup()
        self.popup.adjustSize()
        self.popup.show()
        self.popup.raise_()
        self.popup.options[self.theme].setFocus(Qt.PopupFocusReason)

    def dismiss_popup(self):
        self.popup.hide()
        target = getattr(self, "_return_focus", None)
        self._return_focus = None
        if (
            target is not None
            and target in self.centralWidget().findChildren(QWidget)
            and target.isVisible()
        ):
            target.setFocus(Qt.PopupFocusReason)
        else:
            self.header.gear.setFocus(Qt.PopupFocusReason)

    def eventFilter(self, obj, event):
        popup = getattr(self, "popup", None)
        if (
            popup
            and event.type() == QEvent.MouseButtonPress
            and obj is self.header.gear
            and not popup.isVisible()
        ):
            self._return_focus = QApplication.focusWidget()
        if popup and popup.isVisible():
            if event.type() == QEvent.MouseButtonPress:
                point = event.globalPosition().toPoint()
                if not popup.rect().contains(
                    popup.mapFromGlobal(point)
                ) and not self.header.gear.rect().contains(
                    self.header.gear.mapFromGlobal(point)
                ):
                    popup.hide()
            elif event.type() == QEvent.WindowDeactivate and obj == self:
                popup.hide()
            elif event.type() == QEvent.KeyPress:
                if event.key() == Qt.Key_Escape:
                    self.dismiss_popup()
                    return True
                if event.key() in (Qt.Key_Up, Qt.Key_Down, Qt.Key_Tab, Qt.Key_Backtab):
                    buttons = list(popup.options.values())
                    if popup.settings.isVisible():
                        buttons.append(popup.settings)
                    i = buttons.index(obj) if obj in buttons else 0
                    step = -1 if event.key() in (Qt.Key_Up, Qt.Key_Backtab) else 1
                    buttons[(i + step) % len(buttons)].setFocus(Qt.TabFocusReason)
                    return True
        return super().eventFilter(obj, event)

    def keyPressEvent(self, event):
        if event.key() == Qt.Key_Escape and not self.worker:
            if self.page == "library" and self.library_view.query.isVisible():
                self.library_view.start_search()
            else:
                self.go_back()
            return
        super().keyPressEvent(event)

    def find_project(self):
        if self.worker:
            return
        if self.page != "library":
            self.navigate("library")
        if self.library_view.query.isHidden():
            self.library_view.start_search()
        self.library_view.query.setFocus()
        self.library_view.query.selectAll()

    def new_project_menu(self, widget, library=False):
        if self.worker:
            return
        t = self.t
        m = QMenu(self)
        m.addAction(t("Add games…", spanish("desktop", "menu_add_games")), lambda: self.choose())
        m.addAction(t("Open folder…", spanish("desktop", "menu_open_folder")), lambda: self.choose(True))
        m.addSeparator()
        if library:
            m.addAction(t("Open workspace", spanish("desktop", "open_workspace")), self.open_output)
        else:
            m.addAction(
                t("All projects", spanish("desktop", "all_projects")),
                lambda: self.navigate("library"),
            )
        self.extra_actions(m)
        self.show_menu(m, widget)

    def extra_actions(self, m):
        for key in ("logs", "pad", "settings"):
            action = m.addAction(self.t(*PAGES[key]))
            action.triggered.connect(lambda _, k=key: self.navigate(k))

    def show_menu(self, menu, button, position=None):
        menu.setAttribute(Qt.WA_DeleteOnClose)
        anchor = position or button.rect().bottomLeft()
        menu.popup(button.mapToGlobal(anchor))

    def project_menu(self, widget, p, d, position=None):
        if self.worker:
            return
        t = self.t
        m = QMenu(self)
        m.addAction(
            t("Open project", spanish("desktop", "open_project")), lambda: self.show_project(p, d)
        )
        m.addAction(
            t("View report", spanish("desktop", "view_report")),
            lambda: self.open_report(p / "Informe.html"),
        )
        m.addAction(t("Project files", spanish("desktop", "menu_project_files")), lambda: self.visit(p))
        if project_state(d, p) not in ("dlc", "update", "module", "homebrew"):
            m.addAction(
                t("Rebuild separately", spanish("desktop", "rebuild_separately")),
                lambda: self.rebuild(p, d),
            )
        m.addSeparator()
        m.addAction(
            t("Delete project…", spanish("desktop", "delete_project")),
            lambda: self.delete_project(p, d),
        )
        m.addSeparator()
        self.extra_actions(m)
        self.show_menu(m, widget, position)

    def delete_project(self, p, d):
        if self.worker:
            return
        t = self.t
        confirm = QMessageBox(self)
        confirm.setWindowTitle(t("Delete project", spanish("desktop", "delete_title")))
        confirm.setIcon(QMessageBox.Warning)
        confirm.setTextFormat(Qt.PlainText)
        title = " ".join(d["title"].split())
        if len(title) > 85:
            title = title[:84] + "…"
        confirm.setText(
            t(f"Delete “{title}”?", spanish("desktop", "delete_prompt", title))
        )
        confirm.setInformativeText(
            p.name
            + "\n\n"
            + t(
                "Only this revision moves to Library → Deleted projects. You can restore it there. "
                "The game, exported ZIPs and saves stay in place. This does not free disk space.",
                spanish("desktop", "delete_explanation"),
            )
        )
        if d["kind"] == "base":
            confirm.setCheckBox(
                QCheckBox(
                    t(
                        "Start a fresh build after removal",
                        spanish("desktop", "start_fresh"),
                    ),
                    confirm,
                )
            )
        delete = confirm.addButton(
            t("Delete project", spanish("desktop", "delete_title")),
            QMessageBox.DestructiveRole,
        )
        cancel = confirm.addButton(
            t("Cancel", spanish("desktop", "cancel")), QMessageBox.RejectRole
        )
        confirm.setDefaultButton(cancel)
        confirm.setEscapeButton(cancel)
        confirm.exec()
        fresh = confirm.checkBox() is not None and confirm.checkBox().isChecked()
        accepted = confirm.clickedButton() is delete
        confirm.deleteLater()
        if accepted and self.move_project(p, d, restore=False) and fresh:
            # The normal rebuild flow uses a unique revision, even if a sibling
            # project has the same title and executable.
            self.rebuild(p, d)

    def move_project(self, p, d, *, restore):
        if self.worker:
            return False
        t = self.t
        try:
            move = project_bin.restore if restore else project_bin.remove
            move(self.output, p, d)
        except project_bin.Busy:
            self.warn(
                t(
                    "This workspace has an unfinished task. Finish or cancel it before moving the project.",
                    spanish("desktop", "project_busy"),
                )
            )
            return False
        except project_bin.Conflict:
            self.warn(
                t(
                    "A project already uses this folder. Nothing was replaced. "
                    "You can open the deleted project's files or move the active revision first.",
                    spanish("desktop", "restore_conflict"),
                )
            )
            return False
        except project_bin.IndexFailure:
            self.warn(
                t(
                    "The project moved, but CoffeePort could not refresh the workspace index. "
                    "The library will still show the current projects.",
                    spanish("desktop", "project_index_error"),
                )
            )
        except (OSError, ValueError, RecursionError):
            self.warn(
                t(
                    "CoffeePort could not safely move this project. Check for changed files, links "
                    "or open folders, then reopen the library.",
                    spanish("desktop", "project_move_error"),
                )
            )
            return False
        self.selected = None
        self.active_record = None
        self.results = [r for r in self.results if r.get("path") != p / "Informe.html"]
        self.navigate("library")
        return True

    def deleted_projects(self):
        if self.worker:
            return
        t = self.t
        items = list(project_bin.deleted(self.output))
        if not items:
            self.navigate("library")
            return
        dialog = QDialog(self)
        dialog.setWindowTitle(
            t("Deleted projects", spanish("desktop", "deleted_projects"))
        )
        dialog.resize(600, 350)
        area = box(dialog, True, 18)
        label(
            area,
            t(
                "Restore a revision to the library or open its saved files.",
                spanish("desktop", "restore_explanation"),
            ),
            "desc",
            True,
        )
        listing = QListWidget(dialog)
        listing.setAccessibleName(dialog.windowTitle())
        for _, meta, when, name in items:
            title = " ".join(meta["title"].split())
            listing.addItem(f"{title}  ·  {when:%Y-%m-%d %H:%M:%S}\n{name}")
        listing.setCurrentRow(0)
        area.addWidget(listing, 1)
        row = part(area)

        def open_saved():
            index = listing.currentRow()
            if index < 0:
                return
            try:
                self.visit(project_bin.checked_folder(self.output, *items[index][:2]))
            except (OSError, ValueError, RecursionError):
                self.warn(
                    t(
                        "This file is unavailable. Check your workspace.",
                        spanish("desktop", "file_unavailable"),
                    )
                )

        button(
            row,
            t("Open files", spanish("desktop", "open_files")),
            open_saved,
            "folder",
            "link",
        )
        row.addStretch()
        button(row, t("Cancel", spanish("desktop", "cancel")), dialog.reject)
        button(
            row,
            t("Restore", spanish("desktop", "restore_project")),
            dialog.accept,
            "",
            "primary",
        )
        accepted = dialog.exec() == QDialog.Accepted
        index = listing.currentRow()
        dialog.deleteLater()
        if accepted and index >= 0:
            self.move_project(*items[index][:2], restore=True)

    def show_project(self, p, d):
        if self.worker:
            return
        self.selected = (p, d)
        self.section = (
            "files"
            if project_state(d, p) in ("module", "update", "dlc", "homebrew")
            else "build"
        )
        self.navigate("detail")

    def project_tab(self, key):
        if self.worker:
            return
        self.section = key
        self.draw()

    def project_history(self, parent, p, d):
        label(parent, self.t("Project history", spanish("desktop", "project_history")), "section")
        for path, meta in self.projects(True):
            if path == p or (
                d.get("title_id") and meta.get("title_id") == d["title_id"]
            ):
                row = part(parent, "project", margin=15)
                col = part(row, vertical=True, space=4, stretch=1)
                label(col, meta["title"], "item", True)
                label(
                    col,
                    state_text(project_state(meta, path), self.lang)
                    + "  ·  "
                    + coffee_home.activity_text(self, path, meta),
                    "small",
                    True,
                )
                label(col, path.name, "small", True)
                button(
                    row,
                    self.t("Open", spanish("desktop", "open")),
                    lambda a=path, b=meta: self.show_project(a, b),
                    "chev",
                    "link",
                )
        button(
            parent,
            self.t("Session history", spanish("desktop", "session_history")),
            lambda: self.navigate("logs"),
            "logs",
            "secondary",
        )

    def go_back(self):
        if self.worker:
            return
        if self.page == "detail":
            self.navigate("library")
        elif self.page == "knowledge":
            self.navigate("logs")
        elif self.page != "home":
            self.navigate("home")

    def resizeEvent(self, event):
        super().resizeEvent(event)
        if hasattr(self, "header"):
            self.header.adapt(self.width())
            if self.home:
                self.home.adapt(self.height())
            if self.popup and self.popup.isVisible():
                self.position_popup()

    def draw(self):
        t = self.t
        self._return_focus = None
        self.popup = self.library_view = self.home = self.scroll = None
        self.art_pool.clear()
        body = QWidget()
        body.setObjectName("main")
        self.setCentralWidget(body)
        root = box(body, False, space=0)
        self.header = Header(self)
        root.addWidget(self.header)
        shell = part(root, "main", True, (28, 20, 28, 21), 17, 1)
        bar = part(shell, space=10)
        if self.page in ("detail", "knowledge"):
            bar.addWidget(
                Action(
                    "",
                    self.go_back,
                    "back",
                    "round",
                    t("Back to library", spanish("desktop", "back_to_library"))
                    if self.page == "detail"
                    else t("Back to diagnostics", spanish("desktop", "back_to_diagnostics")),
                )
            )
        title = t(*PAGES.get(self.page, ("Results", spanish("desktop", "results"))))
        if self.page == "detail":
            title = t("Project", spanish("desktop", "project"))
        if self.page == "work":
            title = t(*MODES[self.worker.jobs[0][1]])
        titles = part(bar, vertical=True, space=2, stretch=1)
        label(titles, title, "title")
        if self.page == "home":
            label(titles, "Wii U   →   Nintendo Switch 2", "trail")
        if self.page == "library" and next(project_bin.deleted(self.output), None):
            bar.addWidget(
                Action(
                    t("Deleted projects", spanish("desktop", "deleted_projects")),
                    self.deleted_projects,
                    kind="link",
                )
            )
        self.language = Action(
            "", self.language_menu, "globe", "round", t("Language", spanish("desktop", "language"))
        )
        self.language.setEnabled(not self.worker)
        bar.addWidget(self.language)
        bar.addWidget(self.header.gear)
        if self.page == "library":
            self.library_view = ProjectList(self)
            shell.addWidget(self.library_view, 1)
        else:
            scroll = QScrollArea()
            scroll.setWidgetResizable(True)
            scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
            pane = QWidget()
            pane.setObjectName("pane")
            self.area = box(pane, True, (0, 0, 1, 1), 13)
            self.scroll = scroll
            scroll.setWidget(pane)
            shell.addWidget(scroll, 1)
            if self.page == "home":
                self.home = coffee_home.CoffeeHome(self, self.projects())
                self.area.addWidget(self.home, 1)
                self.home.adapt(self.height())
            elif self.page == "work":
                self.area.addWidget(BuildPanel(self, self.active_record), 1)
            elif self.page == "detail":
                p, d = self.selected
                self.area.addWidget(
                    coffee_home.Banner(self, p, d["title"], d.get("title_id", "")), 1
                )
                row = part(self.area)
                for k, en, es in [
                    ("build", "Build", spanish("desktop", "build")),
                    ("files", "Files", spanish("desktop", "files")),
                    ("history", "History", spanish("desktop", "history")),
                ]:
                    a = Action(t(en, es), lambda k=k: self.project_tab(k))
                    a.setCheckable(True)
                    a.setChecked(self.section == k)
                    row.addWidget(a)
                row.addStretch()
                row.addWidget(Action(
                    t("Delete project…", spanish("desktop", "delete_project")),
                    lambda: self.delete_project(p, d),
                    kind="link",
                ))
                if self.section == "build":
                    self.game_card(self.area, p, d)
                elif self.section == "history":
                    self.project_history(self.area, p, d)
                else:
                    for name, folder in [
                        (t("Project files", spanish("desktop", "project_files")), p),
                        (t("Switch 2 packages", spanish("desktop", "switch_2_packages")), p / "Switch2"),
                        (t("Generated code", spanish("desktop", "generated_code")), p / "Codigo"),
                    ]:
                        if folder.is_dir():
                            row = part(self.area, "panel", margin=14)
                            col = part(row, vertical=True, space=3, stretch=1)
                            label(col, name, "item")
                            view = label(col, str(folder), "small")
                            view.setSizePolicy(
                                QSizePolicy.Ignored, QSizePolicy.Preferred
                            )
                            view.setToolTip(str(folder))
                            button(
                                row,
                                t("Open", spanish("desktop", "open")),
                                lambda f=folder: self.visit(f),
                                "folder",
                            )
                    button(
                        self.area,
                        t("View report", spanish("desktop", "view_report")),
                        lambda: self.open_report(p / "Informe.html"),
                        "file",
                        "link",
                    )
                self.area.addStretch(1)
            else:
                getattr(self, "view_" + self.page)()
                self.area.addStretch(1)
        self.popup = Appearance(self)
        self.centralWidget().setFocus(Qt.OtherFocusReason)

    def line(self):
        l = QFrame()
        l.setObjectName("line")
        l.setFixedHeight(1)
        return l

    def choose(self, folder=False, mode=None, game_for=None):
        logs = mode in ("repair", "logs")
        t = self.t
        if folder:
            name = QFileDialog.getExistingDirectory(
                self, t("Select folder", spanish("desktop", "select_folder"))
            )
            names = [name] if name else []
        else:
            filters = (
                t("Console sessions", spanish("desktop", "console_sessions")) + " (*.log)"
                if logs
                else t("Wii U games", spanish("desktop", "wii_u_games")) + " (" + FORMATS + ")"
            )
            filters += ";;" + t("All files", spanish("desktop", "all_files")) + " (*)"
            names = QFileDialog.getOpenFileNames(
                self, t("Open files", spanish("desktop", "open_files")), "", filters
            )[0]
        if names:
            if game_for:
                self.launch([game_for], "repair", Path(names[0]))
            else:
                paths = [Path(n) for n in names]
                if mode in (None, "port", "rebuild") and not any(
                    check_type(p) for p in paths
                ):
                    self.stage(paths, mode or "port")
                else:
                    self.launch(paths, mode)

    def stage(self, paths, mode="port"):
        if self.worker or not paths:
            return
        if any(check_type(p) for p in paths):
            self.launch(paths)
            return
        self.pending_mode = mode
        self.pending = list(dict.fromkeys(paths))
        self.navigate("home")

    def clear_sources(self):
        self.pending = []
        self.pending_mode = "port"
        self.navigate("home")

    def build_pending(self):
        if self.pending:
            self.launch(self.pending, self.pending_mode)

    def highlight_drop(self, value):
        if self.home:
            area = self.home.drop
            area.setProperty("drag", value)
            area.style().unpolish(area)
            area.style().polish(area)

    def dragLeaveEvent(self, e):
        self.highlight_drop(False)
        e.accept()

    def dragEnterEvent(self, e):
        if (
            not self.worker
            and e.mimeData().hasUrls()
            and all(u.isLocalFile() for u in e.mimeData().urls())
        ):
            self.highlight_drop(True)
            e.acceptProposedAction()

    def dropEvent(self, e):
        if (
            not self.worker
            and e.mimeData().hasUrls()
            and all(u.isLocalFile() for u in e.mimeData().urls())
        ):
            e.acceptProposedAction()
            files = [
                Path(u.toLocalFile()) for u in e.mimeData().urls() if u.isLocalFile()
            ]
            self.highlight_drop(False)
            self.stage(files)

    def launch(self, paths, mode=None, game=None):
        if self.worker or not paths:
            return
        unique = list(dict.fromkeys(paths))
        log_inputs = [
            s
            for s in unique
            if mode in ("repair", "logs") or (not mode and check_type(s))
        ]
        jobs = [(s, mode or "port", game) for s in unique if s not in log_inputs]
        if log_inputs:
            jobs.append(
                (
                    log_inputs[0] if len(log_inputs) == 1 else tuple(log_inputs),
                    mode or "repair",
                    game,
                )
            )
        build_game = any(job[1] in ("port", "rebuild") for job in jobs)
        if build_game:
            try:
                self.author, self.version = validate_identity(
                    self.author, self.version, self.lang
                )
                for src, task, _ in jobs:
                    if task not in ("port", "rebuild"):
                        continue
                    if not src.exists():
                        raise ValueError(
                            self.t(
                                "The input is no longer available.",
                                spanish("desktop", "input_unavailable"),
                            )
                        )
                    if src.is_dir() and any(
                        path.resolve().is_relative_to(src.resolve())
                        for path in (self.destination, self.output)
                    ):
                        raise ValueError(
                            self.t(
                                "Choose an output folder and workspace outside the game folder.",
                                spanish("desktop", "output_outside_game"),
                            )
                        )
                delivery.writable(self.destination)
                delivery.writable(self.output)
            except ValueError as exc:
                self.warn(str(exc))
                return
            except OSError as exc:
                self.warn(
                    self.t(
                        "Cannot write to the selected folder. ",
                        spanish("desktop", "folder_write_failed"),
                    )
                    + str(exc)
                )
                return
            self.save()
        self.results = []
        self.section = "build"
        self.active_record = None
        if mode == "rebuild" and self.selected:
            p, d = self.selected
            try:
                if Path(unique[0]).resolve() == (p / d["data_path"]).resolve():
                    self.active_record = self.selected
            except (OSError, ValueError, TypeError, KeyError):
                pass
        self.page = "work"
        self.last_message = ""
        self.worker = Worker(
            jobs,
            self.output,
            self.lang,
            self.author if build_game else "",
            self.version if build_game else "",
            self.destination if build_game else None,
        )
        self.draw()
        self.worker.message.connect(self.progress)
        self.worker.outcome.connect(self.results.append)
        self.worker.finished.connect(self.finished)
        self.worker.start()

    def progress(self, s):
        if s == self.last_message or not self.worker:
            return
        metric = zip_step(s)
        previous = zip_step(self.last_message) if metric else None
        compiling = s.startswith("ARM64 · ")
        same_minute = compiling and re.sub(r":\d\d\b", "", s) == re.sub(
            r":\d\d\b", "", self.last_message
        )
        self.last_message = s
        # Refresh the live counter smoothly. Only log milestones, not every tick.
        if not same_minute and (
            not metric
            or not previous
            or metric[0] != previous[0]
            or metric[1] // 100 != previous[1] // 100
        ):
            self.console.appendPlainText(s)
        if self.worker.stop.is_set():
            if compiling:
                self.step.setText(
                    self.t(
                        "Stopping after the current file…",
                        spanish("desktop", "stopping_after_file"),
                    )
                    + "\n"
                    + s
                )
            return
        self.step.setText(s)
        if metric:
            self.bar.setRange(0, 1000)
            self.bar.setValue(metric[1])
            return
        if s in (
            "ZIP packages saved",
            spanish("desktop", "zip_packages_saved"),
            "ZIP packages verified",
            spanish("desktop", "zip_packages_verified"),
        ):
            self.bar.setRange(0, 1000)
            self.bar.setValue(1000)
            return
        count = re.search(r"(\d+)/(\d+)$", s)
        if count:
            self.bar.setRange(0, int(count[2]))
            self.bar.setValue(int(count[1]))
        else:
            self.bar.setRange(0, 0)

    def cancel(self):
        if self.worker:
            self.worker.stop.set()
            self.stopbtn.setEnabled(False)
            self.step.setText(
                self.t(
                    "Stopping after the current file…",
                    spanish("desktop", "stopping_after_file"),
                )
            )

    def finished(self):
        w = self.worker
        self.was_cancelled = w.stop.is_set()
        w.wait()
        self.worker = None
        w.deleteLater()
        if self.close_after_cancel:
            self.close()
            return
        if (
            not self.was_cancelled
            and self.results
            and all(
                r.get("kind") == "game"
                and r["data"].get("port", {}).get("status") == "ready"
                for r in self.results
            )
        ):
            self.pending = []
        self.navigate("result")

    def closeEvent(self, event):
        if self.worker:
            event.ignore()
            if (
                QMessageBox.question(
                    self,
                    "CoffeePort",
                    self.t(
                        "Cancel the current task before closing?",
                        spanish("desktop", "cancel_on_close"),
                    ),
                )
                == QMessageBox.Yes
            ):
                self.close_after_cancel = True
                self.cancel()
        else:
            self.art_pool.clear()
            event.accept()

    def projects(self, all_versions=False):
        result = []
        seen = set()
        for folder, d in review.projects(self.output):
            key = (
                d.get("title_id"),
                d.get("version"),
                tuple(m.get("sha256") for m in d.get("modules", [])),
                d.get("kind"),
                d.get("title"),
            )
            if not all_versions and key in seen:
                continue
            seen.add(key)
            result.append((folder, d))
        return result

    def open_output(self):
        try:
            self.output.mkdir(exist_ok=True, parents=True)
        except OSError as exc:
            return self.warn(str(exc))
        self.visit(self.output)

    def open_report(self, path):
        try:
            self.visit(make_report(path, self.lang))
        except (OSError, ValueError, KeyError):
            self.warn(
                self.t(
                    "Could not read the project report.", spanish("desktop", "project_report_unreadable")
                )
            )

    def game_card(self, parent, p, d, result=None):
        t = self.t
        status = project_state(d, p)
        info = report.port_summary(d, p)
        card = part(parent, "panel", True, 21, 14)
        row = part(card)
        if self.page == "detail":
            label(row, t("Build status", spanish("desktop", "build_status")), "item", False, 1)
        else:
            row.addWidget(coffee_home.small_icon(self, p))
        if self.page != "detail":
            label(row, d["title"], "section", True, 1)
        tag(row, state_text(status, self.lang), tone(status))
        detail = [
            str(x)
            for x in (
                d.get("title_id"),
                d.get("format", "").replace(spanish("desktop", "folder"), t("Folder", spanish("desktop", "folder"))),
                report._size(d.get("bytes", 0)).replace(",", t(".", spanish("desktop", "decimal_separator"))),
            )
            if x
        ]
        if info.get("author"):
            detail.append(info["author"])
        if info.get("version"):
            detail.append(t("Build ", spanish("desktop", "build_prefix")) + info["version"])
        if isinstance(d.get("port"), dict) and d["port"].get("engine") == "generic":
            detail.append(t("Automatic build", spanish("desktop", "automatic_build")))
        label(card, "   ·   ".join(detail), "small", True)
        if status == "ready":
            record = d["port"].get("knowledge")
            if isinstance(record, dict) and record.get("included"):
                notes = knowledge.describe(record, self.lang)
                if notes:
                    summary = part(card)
                    label(
                        summary,
                        t("Included engine changes", spanish("desktop", "included_engine_changes"))
                        + " · "
                        + str(len(record["included"])),
                        "item",
                        True,
                        1,
                    )
                    button(
                        summary,
                        t("Details", spanish("desktop", "details")),
                        lambda: self.show_knowledge("engine", record),
                        "library",
                        "link",
                    )
                    for message in notes[1:]:
                        label(card, message, "desc", True)
            exported = (result or {}).get("exports") or []
            full_path = exported[0] if exported else p / info["zip"]
            update_path = (
                exported[1] if len(exported) > 1 else p / info.get("update_zip", "")
            )
            if result and result.get("export_error"):
                label(
                    card,
                    t(
                        "The build is saved in the project, but export failed. ",
                        spanish("desktop", "export_failed_after_build"),
                    )
                    + result["export_error"],
                    "error",
                    True,
                )
            if result and result.get("exports"):
                out = result["exports"][0].parent
                row = part(card)
                dest = label(
                    row,
                    self.fontMetrics().elidedText(str(out), Qt.ElideMiddle, 448),
                    "small",
                    False,
                    1,
                )
                dest.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
                dest.setToolTip(str(out))
                button(
                    row,
                    t("Show in folder", spanish("desktop", "show_in_folder")),
                    lambda: self.visit(out),
                    "folder",
                    "link",
                )
            from core.build_review import describe

            if checks := describe(d["port"], self.lang, brief=True):
                label(card, checks, "desc", True)
            label(card, package_note(self.lang), "item", True)
            label(
                card,
                install_note(info, self.lang),
                "desc",
                True,
            )
            row = part(card)
            button(
                row,
                t("Full installation", spanish("desktop", "full_installation")),
                lambda: self.visit(full_path),
                "zip",
                "primary",
            )
            if info.get("update_zip"):
                button(
                    row,
                    t("Update ZIP", spanish("desktop", "update_zip")),
                    lambda: self.visit(update_path),
                    "download",
                )
            row.addStretch()
            label(
                card,
                t(
                    "Extract the ZIP on your PC. Merge its switch folder into the microSD root and keep your saves.",
                    spanish("desktop", "extract_and_merge"),
                ),
                "small",
                True,
            )
        elif status in ("dlc", "update"):
            label(
                card,
                t(
                    "This content needs the matching base game. It is listed separately and has not been merged.",
                    spanish("desktop", "base_game_required"),
                ),
                "desc",
                True,
            )
        elif status == "resume_port":
            label(card, resume_note(self.lang), "desc", True)
        elif status == "missing_imports":
            label(card, missing_note(d, self.lang), "desc", True)
            label(
                card,
                t(
                    "The report lists the missing functions. This project will show Resume port when they are available.",
                    spanish("desktop", "missing_functions_hint"),
                ),
                "small",
                True,
            )
        elif status in ("unsupported_edition", "pending"):
            label(card, readable(info.get("message", ""), self.lang), "desc", True)
        elif status == "error":
            label(card, readable(info["message"], self.lang), "desc", True)
        elif status == "homebrew":
            label(
                card,
                t(
                    "This homebrew package can be inspected. Game packaging does not apply to this format.",
                    spanish("desktop", "homebrew_inspection_only"),
                ),
                "desc",
                True,
            )
        elif status == "module":
            label(
                card,
                t(
                    "A standalone module can be inspected. Select the complete game to create a port.",
                    spanish("desktop", "module_inspection_only"),
                ),
                "desc",
                True,
            )
        if d.get("translation"):
            trans = d["translation"]
            row = part(card)
            for k, val in [
                (t("Functions", spanish("desktop", "functions")), trans.get("functions", "—")),
                ("ARM64", t("Compiled", spanish("desktop", "compiled")) if trans.get("arm64") else "—"),
                (t("Files", spanish("desktop", "files")), d.get("files", 0)),
            ]:
                metric = part(row, vertical=True, space=2, stretch=1)
                label(metric, k, "small")
                label(metric, str(val), "item")
        card.addWidget(self.line())
        row = part(card)
        button(
            row,
            t("View report", spanish("desktop", "view_report")),
            lambda: self.open_report(p / "Informe.html"),
            "file",
            "link",
        )
        button(
            row, t("Project files", spanish("desktop", "menu_project_files")), lambda: self.visit(p), "folder", "link"
        )
        row.addStretch()
        if status not in ("update", "dlc", "module", "homebrew"):
            row.addWidget(
                Action(
                    t("Resume port", spanish("desktop", "resume_port"))
                    if status == "resume_port"
                    else t("Check again", spanish("desktop", "check_again"))
                    if status == "missing_imports"
                    else t("Rebuild", spanish("desktop", "rebuild")),
                    lambda: self.rebuild(
                        p, d, resume=status in ("resume_port", "missing_imports")
                    ),
                    "retry",
                    "cta",
                )
            )

    def rebuild(self, p, d, *, resume=False):
        mode = "port" if resume else "rebuild"
        try:
            src = (p / d["data_path"]).resolve()
            if src.is_relative_to(self.output.resolve() / "Datos") and src.is_dir():
                previous = d.get("port") or {}
                self.author = previous.get("author") or self.author
                self.version = previous.get("version") or self.version
                self.pending = [src]
                self.pending_mode = mode
                self.navigate("home")
                return
        except (OSError, KeyError, ValueError, TypeError):
            pass
        self.import_menu(mode)

    def import_menu(self, mode):
        t = self.t
        m = QMenu(self)
        m.addAction(
            t("Select file", spanish("desktop", "select_file")), lambda: self.choose(False, mode)
        )
        m.addAction(
            t("Select folder", spanish("desktop", "select_folder")), lambda: self.choose(True, mode)
        )
        from PySide6.QtGui import QCursor

        m.exec(QCursor.pos())

    def show_knowledge(self, tab, record=None, page=0):
        self.memory_tab = tab
        self.memory_page = page
        self.memory_build = record
        self.navigate("knowledge")

    def view_knowledge(self):
        t = self.t
        tab = self.memory_tab
        selected = self.memory_build
        try:
            entries = knowledge.load()
        except ValueError:
            label(
                self.area,
                t(
                    "Reinstall CoffeePort to restore the verified fix catalog.",
                    spanish("desktop", "restore_fix_catalog"),
                ),
                "error",
                True,
            )
            return
        tabs = part(self.area)
        choices = [
            ("local", t("My reports", spanish("desktop", "my_reports"))),
            ("repair", t("Repairs", spanish("desktop", "repairs"))),
            ("all", t("All changes", spanish("desktop", "all_changes"))),
        ]
        if selected:
            choices.insert(0, ("engine", t("This port", spanish("desktop", "this_port"))))
        for key, text in choices:
            action = Action(text, lambda k=key: self.show_knowledge(k, selected))
            action.setCheckable(True)
            action.setChecked(tab == key)
            tabs.addWidget(action)
        tabs.addStretch()
        if tab == "local":
            journal = memory.Journal(self.output)
            cases = journal.cases(self.output) + list(memory.build_cases(self.output))
            count = sum(len(v) for v in journal.by_profile.values())
            intro = part(self.area, "panel", True, 18, 8)
            row = part(intro)
            symbol(row, "clock", 21, MINT)
            label(
                row,
                t("Unique logs", spanish("desktop", "unique_logs")) + " · " + str(count),
                "item",
                True,
                1,
            )
            label(
                intro,
                t(
                    "CoffeePort checks saved logs and missing Wii U functions against the installed engines. It counts each log once and flags recurring faults.",
                    spanish("desktop", "how_saved_logs_are_checked"),
                ),
                "desc",
                True,
            )
            if journal.limited or journal.skipped:
                label(
                    intro,
                    t(
                        "Some older reports could not be checked. Review the original logs.",
                        spanish("desktop", "older_reports_unavailable"),
                    ),
                    "error",
                    True,
                )
            if not cases:
                label(
                    self.area,
                    t(
                        "No issues to list. Import a console log in Diagnostics to compare sessions.",
                        spanish("desktop", "no_issues"),
                    ),
                    "desc",
                    True,
                )
                button(
                    self.area,
                    t("Open diagnostics", spanish("desktop", "open_diagnostics")),
                    lambda: self.navigate("logs"),
                    "logs",
                )
                return
            labels = memory.case_labels(self.lang)
            for case in self.memory_slice(cases):
                row = part(self.area, "panel", False, 17, 14)
                col = part(row, vertical=True, stretch=1, space=6)
                category = case["category"]
                label(col, labels[category], "item", True)
                if "project" in case:
                    label(
                        col,
                        case["profile"]
                        + "  ·  "
                        + t("Functions", spanish("desktop", "functions"))
                        + " × "
                        + str(case["count"]),
                        "small",
                        True,
                    )
                    button(
                        row,
                        t("Project", spanish("desktop", "project")),
                        lambda c=case: self.show_project(c["folder"], c["project"]),
                        "folder",
                        "link",
                    )
                    continue
                key = case["signature"]
                if key:
                    name = (
                        entries[key]["title"][self.lang]
                        if category in ("repeated", "available", "observed")
                        and key in entries
                        else key
                    )
                    label(col, name, "desc", True)
                label(
                    col,
                    (case["profile"] or t("Unknown edition", spanish("desktop", "unknown_edition")))
                    + "  ·  "
                    + t("Logs", spanish("desktop", "logs"))
                    + " × "
                    + str(case["count"]),
                    "small",
                    True,
                )
                path = case["folder"] / "Informe.html"
                if category == "available":
                    text = t("Review and repair", spanish("desktop", "review_and_repair"))
                    if case["batch"] > 1:
                        text = (
                            t("Repair batch", spanish("desktop", "repair_batch"))
                            + " ("
                            + str(case["batch"])
                            + ")"
                        )
                    button(
                        row, text, lambda p=path: self.launch([p], "repair"), "wrench"
                    )
                else:
                    button(
                        row,
                        t("Report", spanish("desktop", "report")),
                        lambda p=path: self.open_report(p),
                        "file",
                        "link",
                    )
            return
        names = {
            "app": "CoffeePort",
            "auto": t("Automatic engine", spanish("desktop", "automatic_engine")),
            "mario": t("Mario · Europe v0 · Engine", spanish("desktop", "dedicated_engine_europe")),
            "all": t("Both engines", spanish("desktop", "both_engines")),
        }
        types = {
            "repair": t("Repair", spanish("desktop", "repair")),
            "diagnostic": t("Diagnosis", spanish("desktop", "diagnosis")),
            "improvement": t("Improvement", spanish("desktop", "improvement")),
        }
        if tab == "engine" and selected:
            items = [e for k, e in entries.items() if k in selected["included"]]
            intro = t(
                "Changes included in the engine used to build this port. Some apply only to certain games.",
                spanish("desktop", "build_changes_description"),
            )
        elif tab == "repair":
            items = [e for e in entries.values() if e["kind"] == "repair"]
            intro = t(
                "A matching log and game edition are required. CoffeePort checks the existing files before offering a repair.",
                spanish("desktop", "repair_requirements"),
            )
        else:
            items = list(entries.values())
            intro = t(
                "Installed changes by engine and version. Future releases can recognize issues in your saved reports.",
                spanish("desktop", "installed_changes_description"),
            )
        label(self.area, intro, "desc", True)
        for item in self.memory_slice(items):
            card = part(self.area, "panel", True, 17, 7)
            row = part(card)
            label(row, item["title"][self.lang], "item", True, 1)
            tag(
                row,
                types[item["kind"]],
                "mint" if item["kind"] == "repair" else "neutral",
            )
            label(card, item["detail"][self.lang], "desc", True)
            scope = item["scope"]
            group = ("auto", "mario") if scope == "all" else (scope,)
            if tab == "engine" and selected:
                group = (
                    (selected["engine"],)
                    if scope == "all" and selected.get("engine") in ("mario", "auto")
                    else group
                )
            label(
                card,
                "   ·   ".join(
                    names[k] + " " + knowledge.since(item, k) for k in group
                ),
                "small",
                True,
            )

    def memory_slice(self, items):
        t = self.t
        size = 12
        pages = (len(items) + size - 1) // size
        pos = max(0, min(self.memory_page, pages - 1))
        if pages > 1:
            row = part(self.area)
            label(
                row,
                t("Page ", spanish("desktop", "page_prefix"))
                + str(pos + 1)
                + " / "
                + str(pages)
                + "    ·    "
                + str(len(items))
                + t(" entries", spanish("desktop", "entries_suffix")),
                "small",
                True,
                1,
            )
            for step, name, glyph in [
                (-1, t("Previous", spanish("desktop", "previous")), "back"),
                (1, t("Next", spanish("desktop", "next")), "right"),
            ]:
                b = button(
                    row,
                    name,
                    lambda p=pos + step: self.show_knowledge(
                        self.memory_tab, self.memory_build, p
                    ),
                    glyph,
                    "link",
                )
                b.setEnabled(0 <= pos + step < pages)
        return items[pos * size : (pos + 1) * size]

    def view_logs(self):
        from core import census

        t = self.t
        panel = part(self.area, "panel", True, 20, 10)
        label(
            panel, t("Wii U compatibility", spanish("desktop", "wii_u_compatibility")), "section", True
        )
        label(
            panel,
            t(
                "Check system functions and game libraries without building a port. Save a report and JSON in Diagnostics.",
                spanish("desktop", "scan_description"),
            ),
            "desc",
            True,
        )
        row = part(panel)
        choice = QComboBox()
        choice.setMinimumWidth(100)
        choice.setMinimumContentsLength(12)
        choice.setSizeAdjustPolicy(QComboBox.AdjustToMinimumContentsLengthWithIcon)
        choice.addItem(t("Entire library", spanish("desktop", "entire_library")), None)
        for folder, d in census.library(self.output):
            choice.addItem(
                f"{d['title']}  ·  v{d.get('version')}  ·  {d.get('title_id')}  ·  {d['modules'][0]['sha256'][:8]}",
                folder,
            )
        row.addWidget(choice, 1)
        button(
            row,
            t("Scan", spanish("desktop", "scan")),
            lambda: self.launch([self.output], "census", choice.currentData()),
            "search",
            "primary",
        )
        if (self.output / "Diagnostics").is_dir():
            button(
                row,
                t("Reports", spanish("desktop", "reports")),
                lambda: self.visit(self.output / "Diagnostics"),
                "folder",
                "link",
            )
        hero = part(self.area, "panel", True, 22, 12)
        row = part(hero)
        symbol(row, "logs", 24, MINT)
        label(
            row,
            t("Check a console session", spanish("desktop", "check_console_session")),
            "section",
            True,
            1,
        )
        label(
            hero,
            t("Drop the logs folder from {games}/[game]/logs or select a console .log file. Matching repairs use the saved game files or a verified full ZIP. Your previous build stays intact.", spanish("desktop", "drop_logs_instruction")).format(games=GAMES),
            "desc",
            True,
        )
        row = part(hero)
        button(
            row,
            t("Open logs", spanish("desktop", "open_logs")),
            lambda: self.choose(False, "repair"),
            "file",
            "primary",
        )
        button(
            row,
            t("Open folder", spanish("desktop", "open_folder")),
            lambda: self.choose(True, "repair"),
            "folder",
        )
        row.addStretch()
        button(
            row,
            t("Read only", spanish("desktop", "read_only")),
            lambda: self.import_menu("logs"),
            "search",
            "link",
        )
        label(
            hero,
            t(
                "Repairs are local and version-specific. Unknown faults are reported without changing your build.",
                spanish("desktop", "repair_scope"),
            ),
            "small",
            True,
        )
        row = part(self.area)
        label(row, t("Session history", spanish("desktop", "session_history")), "section", True, 1)
        button(
            row,
            t("Fix history", spanish("desktop", "fix_history")),
            lambda: self.show_knowledge("local"),
            "library",
        )
        paths = sorted(
            (self.output / "Sesiones").glob("*/sesion.json"),
            key=lambda path: path.stat().st_mtime,
            reverse=True,
        )
        if not paths:
            label(
                self.area,
                t(
                    "Session reports will appear here after the first check.",
                    spanish("desktop", "no_session_reports"),
                ),
                "desc",
                True,
            )
        for path in paths[:20]:
            try:
                meta = read(path)
                s = meta["sessions"][0]
                row = part(self.area, "project", margin=17)
                box1 = part(row, vertical=True, stretch=1, space=5)
                label(box1, s.get("profile") or s["name"], "item", True)
                label(
                    box1,
                    s["name"]
                    + "  ·  "
                    + str(len(meta["sessions"]))
                    + (
                        t(" log", spanish("desktop", "single_log_suffix"))
                        if len(meta["sessions"]) == 1
                        else t(" logs", spanish("desktop", "multiple_logs_suffix"))
                    ),
                    "small",
                    True,
                )
                button(
                    row,
                    t("Review", spanish("desktop", "review")),
                    lambda p=path: self.launch([p.with_name("Informe.html")], "repair"),
                    "retry",
                    "link",
                )
                button(
                    row,
                    t("Report", spanish("desktop", "report")),
                    lambda p=path: self.open_report(p),
                    "file",
                    "link",
                )
            except (OSError, ValueError, TypeError, KeyError, IndexError):
                continue

    def session_card(self, result):
        t = self.t
        path = result["path"]
        data = read(path.with_name("sesion.json"))
        for check in result["checks"]:
            card = part(self.area, "panel", True, 20, 11)
            label(
                card,
                check["profile"] or t("Unknown edition", spanish("desktop", "unknown_edition")),
                "section",
                True,
            )
            for name in memory.notes(check, self.lang):
                label(card, name, "item", True)
            label(card, review_text(check, self.lang), "desc", True)
            if check.get("other") and check["status"] in ("verified", "rebuilt"):
                label(
                    card,
                    t(
                        "Additional issues in this log have no matching fix.",
                        spanish("desktop", "unmatched_log_issues"),
                    ),
                    "desc",
                    True,
                )
            if check.get("detail"):
                label(card, readable(check["detail"], self.lang), "desc", True)
            if check.get("full"):
                line = part(card)
                button(
                    line,
                    t("Full installation", spanish("desktop", "full_installation")),
                    lambda z=check["full"]: self.visit(z),
                    "zip",
                    "primary",
                )
                button(
                    line,
                    t("Show files", spanish("desktop", "show_files")),
                    lambda z=check["full"]: self.visit(Path(z).parent),
                    "folder",
                )
                line.addStretch()
            elif check.get("update"):
                line = part(card)
                button(
                    line,
                    t("Open update", spanish("desktop", "open_update")),
                    lambda z=check["update"]: self.visit(z),
                    "download",
                    "primary",
                )
                button(
                    line,
                    t("Show files", spanish("desktop", "show_files")),
                    lambda z=check["update"]: self.visit(Path(z).parent),
                    "folder",
                )
                line.addStretch()
            elif check["status"] == "needs_source":
                line = part(card)
                button(
                    line,
                    t("Game or backup", spanish("desktop", "game_or_backup")),
                    lambda: self.choose(False, "port", path),
                    "file",
                    "primary",
                )
                button(
                    line,
                    t("Game folder", spanish("desktop", "game_folder")),
                    lambda: self.choose(True, "port", path),
                    "folder",
                )
                line.addStretch()
        for s in data["sessions"][:8]:
            panel = part(self.area, "panel", True, 18, 11)
            row = part(panel)
            label(row, s["name"], "item", True, 1)
            tag(
                row,
                state_text(s["status"], self.lang),
                "red" if s["status"] in ("branch", "crash", "fatal") else "neutral",
            )
            row = part(panel)
            for key, val in [
                (t("Mean FPS", spanish("desktop", "mean_fps")), s["fps"]["mean"]),
                (t("Final FPS", spanish("desktop", "final_fps")), s["fps"]["tail_mean"]),
                (t("Longest pause", spanish("desktop", "longest_pause")), s["hitches"]["peak_ms"]),
                (t("Audio gaps", spanish("desktop", "audio_gaps")), s["audio"]["gaps_ms"]),
            ]:
                col = part(row, vertical=True, space=4, stretch=1)
                label(col, key, "small", True)
                label(
                    col,
                    str(val) + ("" if "FPS" in key else " ms")
                    if val is not None
                    else "—",
                    "item",
                )
            for key, value in graphics_fields(s, self.lang):
                label(panel, f"{key} · {value}", "desc", True)
        line = part(self.area)
        button(
            line,
            t("Session report", spanish("desktop", "session_report")),
            lambda: self.open_report(path),
            "file",
        )
        line.addStretch()

    def view_result(self):
        t = self.t
        if not self.results and not self.was_cancelled:
            label(
                self.area,
                t(
                    "No compatible files found in this selection.",
                    spanish("desktop", "no_compatible_files"),
                ),
                "desc",
                True,
            )
            button(
                self.area,
                t("Choose another game", spanish("desktop", "choose_another_game")),
                lambda: self.navigate("home"),
                "folder",
            )
        if self.was_cancelled:
            label(
                self.area,
                t(
                    "Cancelled. Completed stages were saved.",
                    spanish("desktop", "cancelled_with_progress"),
                ),
                "section",
                True,
            )
        for result in self.results:
            k = result["kind"]
            if k == "tools":
                label(
                    self.area,
                    t(
                        "The built-in compiler and engine passed verification.",
                        spanish("desktop", "local_tools_verified"),
                    ),
                    "section",
                    True,
                )
            if k == "failure":
                card = part(self.area, "panel", True, 19, 10)
                label(card, t("Could not finish", spanish("desktop", "could_not_finish")), "section")
                if result["source"]:
                    label(
                        card,
                        result["source"][0].name
                        if isinstance(result["source"], tuple)
                        else result["source"].name,
                        "item",
                        True,
                    )
                label(card, readable(result["message"], self.lang), "desc", True)
                row = part(card)
                if result.get("trace"):
                    button(
                        row,
                        t("Technical log", spanish("desktop", "technical_log")),
                        lambda p=result["trace"]: self.visit(p),
                        "file",
                        "link",
                    )
                if result["mode"] == "port":
                    button(
                        row,
                        t("Rebuild separately", spanish("desktop", "rebuild_separately")),
                        lambda p=result["source"]: self.launch([p], "rebuild"),
                        "retry",
                        "link",
                    )
                row.addStretch()
            elif k == "census":
                card = part(self.area, "panel", True, 20, 12)
                info = result["summary"]
                label(
                    card,
                    t("Wii U compatibility", spanish("desktop", "wii_u_compatibility")),
                    "section",
                    True,
                )
                if info["titles"]:
                    label(
                        card,
                        f"{info['titles']} "
                        + t("titles", spanish("desktop", "titles"))
                        + f"   ·   {info['functions']} "
                        + t("distinct functions", spanish("desktop", "distinct_functions"))
                        + f"   ·   {len(info['blockers'])} "
                        + t("confirmed blockers", spanish("desktop", "confirmed_blockers")),
                        "item",
                        True,
                    )
                    label(
                        card,
                        t(
                            "Checks imports and saved logs. Playability requires a console test.",
                            spanish("desktop", "compatibility_scope"),
                        ),
                        "desc",
                        True,
                    )
                else:
                    label(
                        card,
                        t(
                            "No RPX or RPL files found. Inspect a game to add it to your library.",
                            spanish("desktop", "no_modules"),
                        ),
                        "desc",
                        True,
                    )
                if result["warnings"]:
                    label(
                        card,
                        t(
                            "Partial scan. See report for details.",
                            spanish("desktop", "partial_scan"),
                        ),
                        "desc",
                        True,
                    )
                base = result["path"].parent
                row = part(card)
                button(
                    row,
                    t("View report", spanish("desktop", "view_report")),
                    lambda p=base: self.visit(p / f"Compatibility-{self.lang}.html"),
                    "file",
                    "primary",
                )
                button(
                    row,
                    t("JSON folder", spanish("desktop", "json_folder")),
                    lambda p=base: self.visit(p),
                    "folder",
                )
                button(
                    row,
                    t("Diagnostics", spanish("desktop", "diagnostics")),
                    lambda: self.navigate("logs"),
                    "logs",
                    "link",
                )
            elif k == "game":
                self.game_card(self.area, result["path"].parent, result["data"], result)
            elif k == "logs":
                self.session_card(result)
            elif k == "file":
                button(
                    self.area,
                    str(result["path"]),
                    lambda p=result["path"]: self.visit(p.parent),
                    "folder",
                )

    def view_pad(self):
        t = self.t
        label(
            self.area,
            t(
                "Choose how to show the TV and GamePad on one display. Choose a virtual controller when both inputs are detected.",
                spanish("desktop", "display_options"),
            ),
            "desc",
            True,
        )
        row = part(self.area)
        label(row, t("Game", spanish("desktop", "game")), "item")
        titles = QComboBox()
        for name, folder in review.screen_games(self.output):
            titles.addItem(name, folder)
        if titles.count():
            if self.screen_game is not None:
                titles.setCurrentIndex(max(0, titles.findData(self.screen_game)))

            profiles_by_folder = {
                s["folder"]: s for _, s in review.library_engines(self.output)
            }
            controller = QComboBox()
            controller.addItem(t("Auto · GamePad", spanish("desktop", "auto_gamepad")), "auto")
            controller.addItem("Pro Controller", "pro")
            controller.setAccessibleName(t("Virtual controller", spanish("desktop", "virtual_controller")))
            controller.setToolTip(
                t(
                    "A game may read both inputs but require the GamePad.",
                    spanish("desktop", "gamepad_input_hint"),
                )
            )

            def remember_title():
                self.screen_game = titles.currentData()
                titles.setAccessibleDescription(titles.currentText())
                hybrid = (
                    profiles_by_folder.get(self.screen_game, {}).get("controller") == 3
                )
                controller.setVisible(hybrid)
                controller.blockSignals(True)
                controller.setCurrentIndex(
                    1
                    if hybrid and self.controller_choices.get(self.screen_game) == "pro"
                    else 0
                )
                controller.blockSignals(False)

            remember_title()
            titles.currentIndexChanged.connect(remember_title)
            titles.setSizeAdjustPolicy(QComboBox.AdjustToMinimumContentsLengthWithIcon)
            titles.setMinimumContentsLength(12)
            row.addWidget(titles, 1)
            row.addWidget(controller)
            controller.currentIndexChanged.connect(
                lambda: self.controller_choices.update(
                    {titles.currentData(): controller.currentData()}
                )
            )
        else:
            label(
                row,
                t(
                    "Add a supported game to your library to export a layout.",
                    spanish("desktop", "layout_requires_game"),
                ),
                "desc",
                True,
                1,
            )
            button(
                row,
                t("Add games", spanish("desktop", "add_games")),
                lambda: self.import_menu("port"),
                "add",
                "primary",
            )
        row = part(self.area, space=10)
        for k, names in LAYOUTS.items():
            selected = self.layout_mode == k
            layout = part(
                row, "selected" if selected else "choice", True, (9, 16, 9, 12), 6, 1
            )
            layout.addWidget(Diagram(k))
            a = label(layout, t(*names), "item", True)
            a.setAlignment(Qt.AlignCenter)
            b = button(
                layout,
                t("Selected", spanish("desktop", "selected")) if selected else t("Select", spanish("desktop", "select")),
                lambda m=k: self.set_layout(m),
                "check" if selected else "",
                "link",
            )
            b.setAccessibleName(t(*names))
            layout.parentWidget().mouseReleaseEvent = lambda e, m=k: self.set_layout(m)
            layout.parentWidget().setCursor(Qt.PointingHandCursor)
        card = part(self.area, "panel", True, 18, 10)
        label(card, t("Controls", spanish("desktop", "controls")), "section")
        for key, en, es in [
            (
                "L3 + R3",
                "Switch to the full GamePad and back.",
                spanish("desktop", "toggle_full_gamepad"),
            ),
            (
                t("Right stick", spanish("desktop", "right_stick")),
                "Game controls in TV view. Move the pointer in GamePad view.",
                spanish("desktop", "gamepad_pointer"),
            ),
            (
                "R3",
                "Tap or hold to drag. Touch also works in handheld mode.",
                spanish("desktop", "tap_or_drag"),
            ),
            (
                "L3",
                "Hold in dual views to use the stick for gameplay.",
                spanish("desktop", "stick_dual_view"),
            ),
        ]:
            line = part(card)
            label(line, key, "item").setFixedWidth(123)
            label(line, t(en, es), "desc", True, 1)
        row = part(self.area)
        self.screen_note = label(
            row,
            t(
                "Merge the switch folder from the layout ZIP into the root of the microSD.",
                spanish("desktop", "merge_layout"),
            ),
            "small",
            True,
            1,
        )
        btn = button(
            row,
            t("Export layout", spanish("desktop", "export_layout")),
            lambda: self.export_layout(titles.currentData()),
            "download",
            "primary",
        )
        btn.setEnabled(titles.count() > 0)
        if not titles.count():
            btn.hide()
            self.screen_note.hide()

    def set_layout(self, k):
        self.layout_mode = k
        self.save()
        self.draw()

    def export_layout(self, folder):
        try:
            p = review.screen_pack(
                self.output,
                folder,
                self.layout_mode,
                self.controller_choices.get(folder, "auto"),
            )
            self.screen_note.setText(str(p))
            self.visit(p.parent)
        except (ValueError, OSError) as exc:
            self.warn(str(exc))

    def open_destination(self):
        try:
            self.visit(delivery.writable(self.destination))
        except (ValueError, OSError) as exc:
            self.warn(str(exc))
        # A momentary sidebar action must not become the active page.
        self.header.nav["ports"][0].setChecked(False)

    def change_destination(self):
        name = QFileDialog.getExistingDirectory(
            self,
            self.t(
                "Where should the ZIP packages go?", spanish("desktop", "choose_zip_destination")
            ),
            str(self.destination),
        )
        if not name:
            return
        try:
            self.destination = delivery.writable(Path(name))
        except (ValueError, OSError) as exc:
            self.warn(str(exc))
            return
        self.save()
        self.draw()

    def switch_artwork(self):
        self.online = not self.online
        self.save()
        self.draw()

    def change_output(self):
        name = QFileDialog.getExistingDirectory(
            self, self.t("Select workspace", spanish("desktop", "select_workspace")), str(self.output)
        )
        if name:
            try:
                self.output = delivery.writable(Path(name))
            except (OSError, ValueError) as exc:
                self.warn(str(exc))
                return
            self.screen_game = None
            self.controller_choices.clear()
            self.selected = None
            self.save()
            self.draw()

    def view_settings(self):
        t = self.t
        card = part(self.area, "panel", True, 20, 14)
        row = part(card)
        label(row, t("Language", spanish("desktop", "language")), "item", False, 1)
        lang_button = button(
            row,
            t("English", spanish("desktop", "language_name")),
            lambda: self.language_menu(lang_button),
            "globe",
        )
        card.addWidget(self.line())
        row = part(card)
        label(row, t("Appearance", spanish("desktop", "appearance")), "item", False, 1)
        button(row, t("Change theme", spanish("desktop", "change_theme")), self.open_appearance, "settings")
        card.addWidget(self.line())
        row = part(card)
        col = part(row, vertical=True, space=4, stretch=1)
        label(col, t("Game artwork", spanish("desktop", "game_artwork")), "item")
        label(
            col,
            t(
                "Use images included with the game. If missing, look up its product code in Nintendo’s catalog.",
                spanish("desktop", "artwork_source"),
            ),
            "small",
            True,
        )
        a = button(
            row,
            t("Automatic", spanish("desktop", "automatic_artwork"))
            if self.online
            else t("Local only", spanish("desktop", "local_only")),
            self.switch_artwork,
            "download",
        )
        a.setToolTip(t("Change artwork downloads", spanish("desktop", "change_artwork_downloads")))
        card.addWidget(self.line())
        row = part(card)
        info = part(row, vertical=True, space=4, stretch=1)
        label(info, t("Output folder", spanish("desktop", "output_folder")), "item")
        field = label(info, str(self.destination), "desc")
        field.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
        field.setToolTip(str(self.destination))
        button(row, t("Change", spanish("desktop", "change")), self.change_destination, "folder")
        card.addWidget(self.line())
        row = part(card)
        info = part(row, vertical=True, space=4, stretch=1)
        label(info, t("Workspace", spanish("desktop", "workspace")), "item")
        label(
            info,
            t(
                "Library, extracted files and build cache. Changing folders switches libraries.",
                spanish("desktop", "workspace_description"),
            ),
            "small",
            True,
        )
        field = label(info, str(self.output), "desc")
        field.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
        field.setToolTip(str(self.output))
        try:
            vol = next(p for p in (self.output, *self.output.parents) if p.is_dir())
            free = shutil.disk_usage(vol).free
            label(
                info,
                report._size(free).replace(",", t(".", spanish("desktop", "decimal_separator"))) + t(" free", spanish("desktop", "free_space_suffix")),
                "small",
            )
        except (OSError, StopIteration):
            pass
        button(row, t("Open", spanish("desktop", "open")), self.open_output, "folder-open", "link")
        button(row, t("Change", spanish("desktop", "change")), self.change_output, "folder")
        card.addWidget(self.line())
        row = part(card)
        info = part(row, vertical=True, space=4, stretch=1)
        label(
            info,
            "CoffeePort "
            + VERSION
            + "   ·   "
            + (
                t("Local engine", spanish("desktop", "local_engine"))
                if portable.available()
                else t("Check tools", spanish("desktop", "check_tools"))
            ),
            "item",
            True,
        )
        label(
            info,
            t(
                "The compiler and game engine run locally.",
                spanish("desktop", "tools_run_locally"),
            ),
            "desc",
            True,
        )
        button(
            row,
            t("Check files", spanish("desktop", "check_files")),
            lambda: self.launch([None], "tools"),
            "shield",
        )
        card = part(self.area, "panel", True, 20, 12)
        label(card, t("Advanced tasks", spanish("desktop", "advanced_tasks")), "section")
        line = part(card)
        modes = QComboBox()
        for k in ("prepare", "rebuild", "wud", "c", "arm64"):
            modes.addItem(t(*MODES[k]), k)
        line.addWidget(modes, 1)
        button(
            line,
            t("Select input", spanish("desktop", "select_input")),
            lambda: self.import_menu(modes.currentData()),
            "folder",
        )
        label(
            card,
            t(
                "Use Rebuild to start a clean revision without replacing earlier results. An ARM64 library alone cannot run on the console.",
                spanish("desktop", "rebuild_description"),
            ),
            "small",
            True,
        )
        label(
            self.area,
            t("Formats and compatibility", spanish("desktop", "formats_and_compatibility")),
            "section",
        )
        label(
            self.area,
            t(
                "CoffeePort checks the game’s required functions automatically. If any are missing, the report lists them and your work is saved. Every package still needs a console test.",
                spanish("desktop", "function_checks_description"),
            ),
            "desc",
            True,
        )
        doc = (
            Path(sys.executable).parent / "FORMATOS.txt"
            if getattr(sys, "frozen", False)
            else Path(__file__).parent / "resources" / self.lang / "formats.txt"
        )
        if doc.is_file():
            button(
                self.area,
                t("All supported formats", spanish("desktop", "all_supported_formats")),
                lambda: self.visit(doc),
                "file",
                "link",
            )


def run(initial):
    app = QApplication.instance() or QApplication([sys.argv[0]])
    app.setApplicationName("CoffeePort")
    app.setOrganizationName("CoffeePort")
    app.setStyle("Fusion")
    app.setApplicationDisplayName("CoffeePort")
    window = Studio(initial)
    window.show()
    app.exec()
