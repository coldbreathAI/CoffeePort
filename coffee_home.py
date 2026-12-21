"""The import screen. Selection and artwork are independent from compilation."""

import threading
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime

from PySide6.QtCore import QObject, QRectF, Qt, QTimer, Slot
from PySide6.QtGui import (
    QBrush,
    QColor,
    QLinearGradient,
    QPainter,
    QPainterPath,
    QPixmap,
)
from PySide6.QtWidgets import QFrame, QLabel, QLineEdit, QSizePolicy, QWidget

import coffee_theme as theme
from core import artwork
from core.locales import spanish
from studio import mark, raster


def activity_text(window, p, d):
    """Use the same timestamp as review.projects, in the local time zone."""
    t = window.t
    try:
        stamp = datetime.fromtimestamp((p / "manifest.json").stat().st_mtime)
    except (OSError, OverflowError, ValueError):
        return ""
    now = datetime.now()
    minutes = int((now - stamp).total_seconds() // 60)
    if minutes < 0:
        return stamp.strftime(t("%Y-%m-%d, %H:%M", spanish("desktop", "date_time_format")))
    if minutes == 0:
        return t("Just now", spanish("desktop", "just_now"))
    if minutes == 1:
        return t("1 minute ago", spanish("desktop", "one_minute_ago"))
    if minutes < 60:
        return t("{minutes} minutes ago", spanish("desktop", "minutes_ago")).format(minutes=minutes)
    days = (now.date() - stamp.date()).days
    if days == 0:
        return stamp.strftime(t("Today at %H:%M", spanish("desktop", "today_time_format")))
    if days == 1:
        return stamp.strftime(t("Yesterday at %H:%M", spanish("desktop", "yesterday_time_format")))
    return stamp.strftime(t("%Y-%m-%d, %H:%M", spanish("desktop", "date_time_format")))


# No Qt objects on background threads. Widget deletion must never wait for
# a worker that needs Python's interpreter lock, even while a download runs.
_pool = ThreadPoolExecutor(max_workers=3, thread_name_prefix="CoffeePort-art")


class ArtworkQueue(QObject):
    def __init__(self, parent):
        super().__init__(parent)
        self.pending = {}
        self.cancelled = threading.Event()
        self.timer = QTimer(self)
        self.timer.setInterval(45)
        self.timer.timeout.connect(self.flush)

    def clear(self):
        self.timer.stop()
        self.cancelled.set()
        for job in self.pending:
            job.cancel()
        self.pending.clear()
        self.cancelled = threading.Event()

    def add(self, source, lang, online, cache, receiver):
        job = _pool.submit(
            artwork.detect, source, lang, online, self.cancelled.is_set, cache=cache
        )
        self.pending[job] = receiver
        if not self.timer.isActive():
            self.timer.start()

    @Slot()
    def flush(self):
        for job in list(self.pending):
            if not job.done():
                continue
            show = self.pending.pop(job)
            if job.cancelled():
                continue
            try:
                art = job.result()
            except Exception:  # noqa: BLE001 - malformed previews do not affect conversion
                art = artwork.Artwork()
            show(art)
        if not self.pending:
            self.timer.stop()


def request(win, src, receiver):
    if src:
        win.art_pool.add(
            src, win.lang, win.online, win.config.parent / "artwork", receiver
        )


class SmallIcon(QLabel):
    def __init__(self, win, src):
        super().__init__()
        self.setFixedSize(46, 46)
        self.setAlignment(Qt.AlignCenter)
        self.setPixmap(mark("pad", theme.color("actionLabel").name(), 26))
        request(win, src, self.show_icon)

    @Slot(object)
    def show_icon(self, art):
        pix = QPixmap()
        if art.icon and pix.loadFromData(art.icon):
            self.setPixmap(
                pix.scaled(44, 44, Qt.KeepAspectRatio, Qt.SmoothTransformation)
            )


def small_icon(win, src):
    return SmallIcon(win, src)


class Banner(QWidget):
    def __init__(self, win, src, title, detail="", remove=None):
        super().__init__()
        from coffee_views import Action, caption, layout

        self.setMinimumHeight(124)
        self.setMaximumHeight(230)
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Expanding)
        self.setAttribute(Qt.WA_StyledBackground, False)
        self.pix = QPixmap()
        self.thumb = QPixmap()
        self.detail = detail
        self.src = src
        self.win = win
        line = layout(self, pad=(24, 18, 18, 18), gap=16)
        self.cover = QLabel()
        self.cover.setFixedSize(76, 76)
        self.cover.setAlignment(Qt.AlignCenter)
        line.addWidget(self.cover)
        labels = layout(v=True, gap=5)
        labels.addStretch()
        self.title = caption(title, "section")
        self.title.setWordWrap(True)
        self.title.setMaximumHeight(58)
        self.title.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
        self.title.setToolTip(title)
        self.meta = caption(detail, "small")
        self.meta.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
        labels.addWidget(self.title)
        labels.addWidget(self.meta)
        labels.addStretch()
        line.addLayout(labels, 6)
        line.addStretch(2)
        if remove:
            b = Action(
                "",
                remove,
                "close",
                "round",
                win.t("Remove selection", spanish("desktop", "remove_selection")),
            )
            line.addWidget(b, 0, Qt.AlignTop | Qt.AlignRight)
        self.refresh_theme()
        request(win, src, self.set_art)

    def refresh_theme(self):
        tint = theme.color("actionLabel").name()
        if self.thumb.isNull():
            self.cover.setPixmap(mark("pad", tint, 44))
        self.update()

    @Slot(object)
    def set_art(self, art):
        if art.title:
            self.title.setText(art.title)
            self.title.setToolTip(art.title)
        if art.icon and self.thumb.loadFromData(art.icon):
            self.cover.setPixmap(
                self.thumb.scaled(76, 76, Qt.KeepAspectRatio, Qt.SmoothTransformation)
            )
        if art.background:
            self.pix.loadFromData(art.background)
        parts = list(
            dict.fromkeys(
                x for x in (art.title_id or art.product_code, self.detail) if x
            )
        )
        self.meta.setText(
            "   ·   ".join(parts)
            or self.win.t("Ready to build", spanish("desktop", "ready_to_build"))
        )
        self.update()

    def paintEvent(self, event):
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        r = QRectF(self.rect())
        path = QPainterPath()
        path.addRoundedRect(r, 14, 14)
        p.setClipPath(path)
        bg = theme.color("shelfTop")
        p.fillPath(path, bg)
        if not self.pix.isNull():
            p.setRenderHint(QPainter.SmoothPixmapTransform)
            w = max(
                self.width() * 0.57,
                self.height() * self.pix.width() / self.pix.height(),
            )
            h = w * self.pix.height() / self.pix.width()
            p.drawPixmap(
                QRectF(self.width() - w, (self.height() - h) / 2, w, h),
                self.pix,
                QRectF(self.pix.rect()),
            )
            fade = QLinearGradient(0, 0, r.width(), 0)
            fade.setColorAt(0, bg)
            fade.setColorAt(0.42, bg)
            soft = QColor(bg)
            soft.setAlpha(215)
            fade.setColorAt(0.60, soft)
            soft.setAlpha(0)
            fade.setColorAt(0.94, soft)
            p.fillPath(path, QBrush(fade))
        p.end()


def emblem():
    tint = theme.color("actionLabel").name()
    shade = theme.color("selectedSurface").name()
    return raster(
        f"""<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64" viewBox="0 0 64 64">
    <circle cx="32" cy="32" r="31" fill="{shade}"/>
    <g fill="none" stroke="{tint}" stroke-width="2.3" stroke-linecap="round" stroke-linejoin="round">
    <path d="M17 38l2.5-11.5q1.6-6 7.3-5l4.8 1.2q.5.2 1 0l4.8-1.2q5.7-1 7.3 5L47 38c1.1 5.3-4.1 7.3-7.3 3.4L36 37H28L24.2 41.5C21 45.4 15.9 43.3 17 38Z"/>
    <path d="M23 30h6M26 27v6M36 31h.4M40 28h.4"/></g></svg>""",
        58,
    )


class CoffeeHome(QWidget):
    def __init__(self, win, projects):
        super().__init__()
        from coffee_views import Action, caption, layout

        self.win = win
        self.projects = projects
        self.index = 0
        self.list_button = win.header.list_button
        t = win.t
        col = layout(self, v=True, gap=16)
        self.illustration = None
        if not win.pending:
            self.drop = QFrame()
            self.drop.setObjectName("drop")
            self.drop.setMinimumHeight(194)
            zone = layout(self.drop, v=True, pad=14, gap=7)
            zone.addStretch()
            self.illustration = caption("")
            self.illustration.setAlignment(Qt.AlignCenter)
            zone.addWidget(self.illustration)
            self.refresh_theme()
            title = caption(
                t("Drop a Wii U game here", spanish("desktop", "drop_game_prompt")),
                "section",
            )
            title.setAlignment(Qt.AlignCenter)
            zone.addWidget(title)
            hint = caption(
                t(
                    "Game folders, disc images or archives",
                    spanish("desktop", "accepted_inputs"),
                ),
                "small",
            )
            hint.setAlignment(Qt.AlignCenter)
            zone.addWidget(hint)
            zone.addSpacing(6)
            buttons = layout(gap=10)
            buttons.addStretch()
            self.file_button = Action(
                t("Select file", spanish("desktop", "choose_file")), lambda: win.choose(), "file", "cta"
            )
            self.folder_button = Action(
                t("Select folder", spanish("desktop", "choose_folder")), lambda: win.choose(True), "folder"
            )
            buttons.addWidget(self.file_button)
            buttons.addWidget(self.folder_button)
            buttons.addStretch()
            zone.addLayout(buttons)
            zone.addStretch()
            col.addWidget(self.drop, 3)
        else:
            src = win.pending[0]
            extra = (
                ("+ " + str(len(win.pending) - 1) + t(" more files", spanish("desktop", "more_files_suffix")))
                if len(win.pending) > 1
                else ""
            )
            self.drop = Banner(win, src, src.name, extra, win.clear_sources)
            self.drop.setToolTip("\n".join(str(s) for s in win.pending[:30]))
            self.drop.setMaximumHeight(450)
            col.addWidget(self.drop, 3)
            row = layout()
            self.input_summary = caption(
                "    ·    ".join(p.name for p in win.pending)
                if len(win.pending) > 1
                else str(src),
                "small",
            )
            self.input_summary.setSizePolicy(QSizePolicy.Ignored, QSizePolicy.Preferred)
            self.input_summary.setToolTip(self.drop.toolTip())
            row.addWidget(self.input_summary, 1)
            pick = Action(
                t("Change game", spanish("desktop", "change_game")),
                lambda: win.new_project_menu(pick),
                "retry",
                "link",
            )
            row.addWidget(pick)
            col.addLayout(row)
        settings = layout(v=True, gap=8)
        settings.addWidget(caption(t("Output folder", spanish("desktop", "output_folder")), "item"))
        row = layout(gap=9)
        self.path = QLineEdit(str(win.destination))
        self.path.setReadOnly(True)
        self.path.setAccessibleName(t("Output folder", spanish("desktop", "output_folder")))
        self.path.setToolTip(str(win.destination))
        self.path.setCursorPosition(0)
        row.addWidget(self.path, 1)
        self.browse = Action(
            t("Browse", spanish("desktop", "browse")), win.change_destination, "folder-open"
        )
        row.addWidget(self.browse)
        settings.addLayout(row)
        col.addLayout(settings)
        fields = layout(gap=14)

        def field(name, placeholder, value, store):
            stack = layout(v=True, gap=8)
            edit = QLineEdit(value)
            edit.setPlaceholderText(placeholder)
            edit.setAccessibleName(name)
            lab = caption(name, "item")
            lab.setBuddy(edit)
            stack.addWidget(lab)
            stack.addWidget(edit)
            edit.textChanged.connect(store)
            fields.addLayout(stack, 1)
            return edit

        self.author = field(
            t("Author", spanish("desktop", "author")),
            "CoffeePort",
            win.author,
            lambda s: setattr(win, "author", s),
        )
        self.version = field(
            t("Port version", spanish("desktop", "port_version")),
            t("Automatic", spanish("desktop", "automatic_version")),
            win.version,
            lambda s: setattr(win, "version", s),
        )
        self.version.setToolTip(
            t(
                "Up to 15 letters, digits, dots, dashes or underscores.",
                spanish("desktop", "version_constraints"),
            )
        )
        col.addLayout(fields)
        col.addSpacing(1)
        col.addWidget(win.line())
        foot = layout(gap=10)
        if projects:
            self.open_button = Action(
                t("Last project", spanish("desktop", "last_project")),
                self.open_project,
                "history",
                "link",
            )
            self.open_button.setToolTip(projects[0][1]["title"])
            foot.addWidget(self.open_button)
        else:
            self.open_button = win.header.main
            foot.addWidget(
                caption(
                    t("ZIP packages for microSD", spanish("desktop", "microsd_packages")), "small"
                )
            )
        foot.addStretch()
        self.create = Action(
            t("Rebuild", spanish("desktop", "rebuild"))
            if win.pending and win.pending_mode == "rebuild"
            else t("Create port", spanish("desktop", "create_port")),
            win.build_pending,
            "hammer",
            "cta",
        )
        self.create.setFixedSize(152, 41)
        self.create.setEnabled(bool(win.pending))
        if not win.pending:
            self.create.setToolTip(t("Select a game first", spanish("desktop", "select_game_first")))
        foot.addWidget(self.create)
        col.addLayout(foot)

    def refresh_theme(self):
        if self.illustration:
            self.illustration.setPixmap(emblem())

    def adapt(self, height):
        compact = height < 580
        self.layout().setSpacing(10 if compact else 16)
        if self.illustration is not None:
            self.illustration.setVisible(not compact)
            self.drop.setMinimumHeight(132 if compact else 194)

    def select(self, index, focus=False):
        if 0 <= index < len(self.projects):
            self.index = index
            self.open_button.setToolTip(self.projects[index][1]["title"])
            if focus:
                self.open_button.setFocus()

    def open_project(self):
        self.win.show_project(*self.projects[self.index])
