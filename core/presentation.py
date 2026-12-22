"""Human-facing status and bilingual reports. Identifiers and file names stay unchanged."""

import hashlib
import html
import re
import time
from urllib.parse import quote

from core.locales import spanish

from . import knowledge, memory, report, sd_layout
from .build import read, write
from .session_report import graphics_fields


def tr(lang, en, es):
    return es if lang == "es" else en


def resume_note(lang):
    return tr(
        lang,
        "This version supports the missing functions. Select Resume port in the project. CoffeePort checks the game and reuses verified work.",
        spanish("reports", "presentation.resume"),
    )


def missing_note(data, lang):
    n = len(report.missing_functions(data))
    if data["port"].get("preflight"):
        return tr(
            lang,
            "CoffeePort checked the game's requirements before compiling. "
            + (
                "One Wii U function is missing."
                if n == 1
                else f"{n} Wii U functions are missing."
            )
            + " The project is saved. No package was created.",
            spanish("reports", "presentation.checked")
            + (
                spanish("reports", "presentation.missing_one")
                if n == 1
                else spanish("reports", "presentation.missing_many", n)
            )
            + spanish("reports", "presentation.saved"),
        )
    if n == 1:
        return tr(
            lang,
            "The built-in engine lacks one Wii U function this game needs. CoffeePort kept your work but could not create a Switch 2 package.",
            spanish("reports", "presentation.missing_function"),
        )
    return tr(
        lang,
        "The built-in engine lacks "
        + (str(n) if n else "some")
        + " Wii U functions this game needs. CoffeePort kept your work but could not create a Switch 2 package.",
        spanish("reports", "presentation.engine_lacks")
        + (str(n) if n else spanish("reports", "presentation.some"))
        + spanish("reports", "presentation.functions_needed"),
    )


def package_note(lang):
    return tr(
        lang,
        "Files checked on PC. Startup, graphics, sound and controls still need testing on Switch 2.",
        spanish("reports", "presentation.files_checked"),
    )


def install_note(info, lang):
    if note := sd_layout.instructions(info, lang):
        return note
    if info.get("update_zip"):
        return tr(
            lang,
            "Use the full ZIP for a new installation. If you already installed this edition with CoffeePort, use only the update.",
            spanish("reports", "presentation.full_zip"),
        )
    return tr(
        lang,
        "Only the full installation ZIP is available. Back up your saves before merging its files.",
        spanish("reports", "presentation.full_only"),
    )


def readable(message, lang):
    s = str(message)
    if s.startswith(spanish("reports", "presentation.missing_symbol")):
        return tr(
            lang,
            "The linked executable is missing a Wii U service. No package was created. "
            "First missing symbol · " + s.rpartition(" · ")[2],
            s,
        )
    if s in (
        report.UNSUPPORTED_MESSAGE,
        report.LEGACY_UNSUPPORTED_MESSAGE,
    ) or s.startswith(spanish("reports", "presentation.missing_package")):
        return tr(
            lang,
            "CoffeePort could not package this edition. Your progress is saved. Rebuild the project when a compatible CoffeePort update is available.",
            report.UNSUPPORTED_MESSAGE,
        )
    if any(
        w in s.casefold()
        for w in (
            spanish("reports", "presentation.pending_functions"),
            spanish("reports", "presentation.missing_pattern"),
            spanish("reports", "presentation.pending_imports"),
            spanish("reports", "presentation.unimplemented_functions"),
            spanish("reports", "presentation.unresolved_functions"),
        )
    ):
        return missing_note({}, lang)
    if lang == "es":
        return s
    low = s.casefold()
    for words, en in [
        (
            (spanish("reports", "presentation.catalog"),),
            "Reinstall CoffeePort to restore the verified fix catalog.",
        ),
        (
            (spanish("reports", "presentation.multiple_sessions"),),
            "This file contains multiple launches. Use a separate log for each session.",
        ),
        (
            (
                spanish("reports", "presentation.compiler"),
                spanish("reports", "presentation.engine"),
                spanish("reports", "presentation.runtime"),
            ),
            "Reinstall the complete CoffeePort package. The bundled compiler or runtime is missing or damaged.",
        ),
        (
            (spanish("reports", "presentation.cancelled"),),
            "Cancelled. Completed stages have been kept.",
        ),
        (
            (
                spanish("reports", "presentation.insufficient_space"),
                spanish("reports", "presentation.no_space"),
                spanish("reports", "presentation.out_of_space"),
                "not enough space",
            ),
            "Free up space or choose a different workspace in Settings.",
        ),
        (
            (
                spanish("reports", "presentation.preserved"),
                spanish("reports", "presentation.not_found"),
                spanish("reports", "presentation.package_changed"),
                spanish("reports", "presentation.existing_folder"),
                spanish("reports", "presentation.saved_changed"),
                spanish("reports", "presentation.library_pattern"),
                spanish("reports", "presentation.other_folder"),
                spanish("reports", "presentation.other_destination"),
                spanish("reports", "presentation.output_folder"),
                spanish("reports", "presentation.file_index"),
            ),
            "The previous result is missing or has changed. Use Rebuild to make a separate revision.",
        ),
        (
            (
                spanish("reports", "presentation.incomplete_copy"),
                spanish("reports", "presentation.incomplete_pattern"),
                spanish("reports", "presentation.missing_files"),
                spanish("reports", "presentation.absent_file"),
            ),
            "The copy is incomplete. Keep all parts together or select the original game folder.",
        ),
        (
            (spanish("reports", "presentation.log_mismatch"),),
            "The game and the log do not match. Select the same region and version.",
        ),
        (
            (
                spanish("reports", "presentation.log"),
                spanish("reports", "presentation.session"),
                spanish("reports", "presentation.logs"),
            ),
            "Select a game .log file or its logs folder. Each file must be 16 MiB or smaller.",
        ),
        (
            (
                spanish("reports", "presentation.key"),
                "key",
                spanish("reports", "presentation.encrypted"),
                "cdecrypt",
                "disc reader",
            ),
            "The disc reader could not open this copy. Select a readable, extracted code/content/meta folder.",
        ),
        (
            ("wux", "wud"),
            "The disc image could not be opened. Check that the copy is complete or choose an extracted game folder.",
        ),
        (
            (spanish("reports", "presentation.password"), "password"),
            "Extract the password-protected archive before importing it.",
        ),
        (
            (
                spanish("reports", "presentation.volume"),
                spanish("reports", "presentation.part"),
                spanish("reports", "presentation.split"),
                spanish("reports", "presentation.segment"),
            ),
            "One or more archive parts are missing or inconsistent. Keep all volumes in one folder.",
        ),
        (
            (
                spanish("reports", "presentation.base_game"),
                spanish("reports", "presentation.addon_pattern"),
            ),
            "Add the matching base game. Updates and DLC are stored separately.",
        ),
        (
            (spanish("reports", "presentation.review_pattern"),),
            "The translation needs further work. Your intermediate files are saved.",
        ),
        (
            (
                spanish("reports", "presentation.single"),
                spanish("reports", "presentation.multiple_rpx"),
            ),
            "Select a game folder with one main RPX or open one module for analysis.",
        ),
        (
            ("rpx", "rpl", spanish("reports", "presentation.module_pattern")),
            "Check the executable and include the code, content and meta folders for a playable build.",
        ),
        (
            ("traductor.log",),
            "PowerPC to C translation stopped. Check the translation log in the project report.",
        ),
        (
            ("compilador.log",),
            "ARM64 compilation stopped. Check the build log in the project report.",
        ),
        (
            (
                spanish("reports", "presentation.link"),
                spanish("reports", "presentation.outside_folder"),
                spanish("reports", "presentation.inside_game"),
                spanish("reports", "presentation.outside_target"),
            ),
            "Use a local folder outside the game directory, without shortcuts or linked folders.",
        ),
        (
            (
                spanish("reports", "presentation.permission"),
                spanish("reports", "presentation.denied"),
            ),
            "The folder is not writable. Select a workspace you can write to.",
        ),
        (
            (
                spanish("reports", "presentation.no_files"),
                spanish("reports", "presentation.unrecognized"),
                spanish("reports", "presentation.format"),
                spanish("reports", "presentation.input"),
                spanish("reports", "presentation.file"),
                spanish("reports", "presentation.container"),
            ),
            "Check the file format and choose a complete game copy or a supported archive.",
        ),
        (
            (
                "sdk",
                "toolchain",
                "devkit",
                spanish("reports", "presentation.tool"),
                spanish("reports", "presentation.runtime"),
            ),
            "Check the bundled tools in Settings or reinstall the complete CoffeePort package.",
        ),
    ]:
        if any(w in low for w in words):
            return en
    if not re.search(
        spanish("reports", "presentation.language_pattern"),
        low,
    ):
        return s[:360]
    return "Processing stopped. Check the original copy and workspace. The previous files have been kept."


def state_text(status, lang):
    pairs = {
        "ready": ("Package built", spanish("reports", "presentation.package_built")),
        "pending": ("Incomplete", spanish("reports", "presentation.incomplete")),
        "missing_imports": (
            "Missing functions",
            spanish("reports", "presentation.missing_functions"),
        ),
        "resume_port": (
            "Ready to resume",
            spanish("reports", "presentation.ready_resume"),
        ),
        "unsupported_edition": (
            "Not supported yet",
            spanish("reports", "presentation.not_supported_yet"),
        ),
        "error": (
            "Needs attention",
            spanish("reports", "presentation.needs_attention"),
        ),
        "arm64": ("ARM64 library", spanish("reports", "presentation.arm64_library")),
        "c": ("Translated", spanish("reports", "presentation.translated")),
        "prepared": ("Inspected", spanish("reports", "presentation.inspected")),
        "update": ("Game update", spanish("reports", "presentation.game_update")),
        "dlc": ("Add-on", spanish("reports", "presentation.addon")),
        "module": ("Module", spanish("reports", "presentation.module")),
        "homebrew": (
            "WUHB inspected",
            spanish("reports", "presentation.wuhb_inspected"),
        ),
        "branch": ("Unknown jump", spanish("reports", "presentation.unknown_jump")),
        "fatal": ("Fatal error", spanish("reports", "presentation.fatal_error")),
        "crash": ("Crash", spanish("reports", "presentation.crash")),
        "exit": ("Game exited", spanish("reports", "presentation.game_exited")),
        "unknown": ("Inconclusive", spanish("reports", "presentation.inconclusive")),
    }
    return tr(lang, *pairs.get(status, (status, status)))


def project_state(d, folder):
    port = report.port_summary(d, folder)
    if d.get("kind") in ("dlc", "update", "module", "homebrew"):
        return d["kind"]
    if port:
        if port["status"] == "pending" and d["port"].get("issue") == "missing_imports":
            return "resume_port" if memory.resumable(d) else "missing_imports"
        return "unsupported_edition" if port.get("unsupported") else port["status"]
    trans = d.get("translation", {})
    return "arm64" if trans.get("arm64") else "c" if trans else "prepared"


def review_text(r, lang):
    if r["status"] == "unknown" and r.get("incomplete") and not r.get("other"):
        return tr(
            lang,
            "The log is incomplete. The outcome of this session is unknown.",
            spanish("reports", "presentation.incomplete_log"),
        )
    if r.get("full") and r["status"] in ("verified", "rebuilt"):
        return tr(
            lang,
            "The console could not load its game data. Restore the verified full ZIP by merging its switch folder into the SD root. Keep the existing save folder.",
            spanish("reports", "presentation.load_failed"),
        )
    return tr(
        lang,
        *{
            "regression": (
                "The fault also occurred on a build that contains the fix. Reapplying it would be unsafe. Keep the last working package.",
                spanish("reports", "presentation.recurring_fault"),
            ),
            "observed": (
                "A session on the updated engine ended without the same fault. This does not confirm the graphics or a full playthrough.",
                spanish("reports", "presentation.updated_engine"),
            ),
            "verified": (
                "A verified update in your library already includes the correction. Install it and import a fresh session to check the result.",
                spanish("reports", "presentation.verified_update"),
            ),
            "rebuilt": (
                "A separate revision was built and verified. Install its update and bring back a new session log.",
                spanish("reports", "presentation.verified_revision"),
            ),
            "available": (
                "A matching correction is available for this build.",
                spanish("reports", "presentation.correction_available"),
            ),
            "needs_source": (
                "Select the original game or a previous full installation ZIP to retry. The edition will be checked before building.",
                spanish("reports", "presentation.select_original"),
            ),
            "unknown": (
                "No tested repair matches this fault. Nothing was changed. Save the log and check the project details.",
                spanish("reports", "presentation.no_repair"),
            ),
            "unsupported": (
                "This version of CoffeePort can analyze the log but has no automatic repair for this edition.",
                spanish("reports", "presentation.analysis_supported"),
            ),
            "clear": (
                "No known repair was triggered. This does not confirm a normal exit.",
                spanish("reports", "presentation.no_trigger"),
            ),
        }[r["status"]],
    )


def stage(msg):
    s = msg.casefold()
    for key, terms in [
        ("repair", (spanish("reports", "presentation.revision"),)),
        (
            "compatibility",
            (
                spanish("reports", "presentation.compatibility"),
                spanish("reports", "presentation.auto_engine"),
                spanish("reports", "presentation.imports"),
                spanish("reports", "presentation.pending_functions"),
            ),
        ),
        (
            "check",
            (
                spanish("reports", "presentation.validation"),
                "port ·",
                spanish("reports", "presentation.verified"),
            ),
        ),
        ("pack", (spanish("reports", "presentation.package"),)),
        ("link", (spanish("reports", "presentation.linking"),)),
        ("compile", ("arm64", spanish("reports", "presentation.library"))),
        (
            "translate",
            (
                spanish("reports", "presentation.translate"),
                spanish("reports", "presentation.c_code"),
                spanish("reports", "presentation.functions"),
            ),
        ),
        (
            "verify",
            (
                spanish("reports", "presentation.integrity"),
                "sha-256",
                spanish("reports", "presentation.files_stage"),
            ),
        ),
        (
            "logs",
            (
                spanish("reports", "presentation.session"),
                spanish("reports", "presentation.sessions"),
            ),
        ),
        (
            "extract",
            (
                spanish("reports", "presentation.conversion"),
                spanish("reports", "presentation.extract"),
                "wud",
                "wux",
                "wua",
                "wup",
                "zip",
                "7z",
                "rar",
            ),
        ),
    ]:
        if any(t in s for t in terms):
            return key
    return "detect"


STAGES = {
    "detect": (
        "Identifying the game",
        spanish("reports", "presentation.identifying_game"),
    ),
    "extract": (
        "Reading the container",
        spanish("reports", "presentation.reading_container"),
    ),
    "verify": (
        "Checking game files",
        spanish("reports", "presentation.checking_game_files"),
    ),
    "translate": (
        "Translating PowerPC code",
        spanish("reports", "presentation.translating_powerpc_code"),
    ),
    "compile": (
        "Compiling for ARM64",
        spanish("reports", "presentation.compiling_for_arm64"),
    ),
    "compatibility": (
        "Checking game compatibility",
        spanish("reports", "presentation.checking_game_compatibility"),
    ),
    "link": (
        "Building the executable",
        spanish("reports", "presentation.building_executable"),
    ),
    "pack": (
        "Building SD packages",
        spanish("reports", "presentation.building_sd_packages"),
    ),
    "check": (
        "Verifying packages",
        spanish("reports", "presentation.verifying_packages"),
    ),
    "logs": (
        "Reading console sessions",
        spanish("reports", "presentation.reading_console_sessions"),
    ),
    "repair": (
        "Checking known fixes",
        spanish("reports", "presentation.checking_known_fixes"),
    ),
}


ZIP_STAGES = {
    "source": (
        "Checking game files",
        spanish("reports", "presentation.checking_source"),
    ),
    "write_update": (
        "Writing update ZIP",
        spanish("reports", "presentation.writing_update_zip"),
    ),
    "write_full": (
        "Writing full ZIP",
        spanish("reports", "presentation.writing_full_zip"),
    ),
    "verify_update": (
        "Checking update contents",
        spanish("reports", "presentation.checking_update_contents"),
    ),
    "verify_full": (
        "Checking full ZIP contents",
        spanish("reports", "presentation.checking_full_zip_contents"),
    ),
    "hash_update": (
        "Checking update ZIP checksum",
        spanish("reports", "presentation.checking_update_zip_checksum"),
    ),
    "hash_full": (
        "Checking full ZIP checksum",
        spanish("reports", "presentation.checking_full_zip_checksum"),
    ),
    "copy_update": (
        "Copying update ZIP",
        spanish("reports", "presentation.copying_update_zip"),
    ),
    "copy_full": (
        "Copying full ZIP",
        spanish("reports", "presentation.copying_full_zip"),
    ),
    "export_update": (
        "Checking exported update",
        spanish("reports", "presentation.checking_exported_update"),
    ),
    "export_full": (
        "Checking exported full ZIP",
        spanish("reports", "presentation.checking_exported_full_zip"),
    ),
}
_ZIP_EN = {es: en for en, es in ZIP_STAGES.values()}


class ZipMeter:
    """Track bytes within one operation and count only fully closed game files."""

    def __init__(self, log, stage, total, files=0):
        self.log = log
        self.label = ZIP_STAGES[stage][1]
        self.total = total
        self.files = files
        self._buffer = None
        self.done = self.closed = 0
        self.next_tick = 0
        self._show()

    def advance(self, size):
        self.done += size
        self._show()

    def file_done(self):
        self.closed += 1
        if self.closed < self.files:
            self._show()

    def digest(self, stream, cancelled):
        """Check cancellation within large files while preserving SHA-256 checks."""
        h = hashlib.sha256()
        if self._buffer is None:
            self._buffer = memoryview(bytearray(2 << 20))
        while size := stream.readinto(self._buffer):
            if cancelled():
                raise InterruptedError(spanish("reports", "presentation.verify_prefix"))
            h.update(self._buffer[:size])
            self.advance(size)
        return h.hexdigest()

    def finish(self):
        # The ZIP's central directory or the last checksum can still fail after
        # all payload bytes were processed. Only the caller can confirm success.
        self._show(complete=True)

    def _show(self, complete=False):
        if self.log is None:
            return
        now = time.monotonic()
        if not complete and now < self.next_tick:
            return
        self.next_tick = now + 0.25
        total = self.done if complete else self.total
        tenths = 1000 if complete else min(999, self.done * 1000 // max(1, total))
        percentage = (
            f"{tenths // 10},{tenths % 10}%" if tenths % 10 else f"{tenths // 10}%"
        )
        for unit, name in [(1 << 30, "GiB"), (1 << 20, "MiB"), (1 << 10, "KiB")]:
            if total >= unit:
                size = f"{self.done / unit:.2f}/{total / unit:.2f} {name}".replace(
                    ".", ","
                )
                break
        else:
            size = f"{self.done}/{total} B"
        counts = (
            spanish("reports", "presentation.files_prefix", self.closed, self.files)
            if self.files
            else ""
        )
        self.log(f"{self.label} · {percentage} · {size}{counts}")


def zip_step(text):
    """Return the localized phase and progress in tenths of a percent for Qt."""
    label, _, details = text.partition(" · ")
    if label not in _ZIP_EN and label not in _ZIP_EN.values():
        return None
    percent = re.match(r"(\d{1,3})(?:[,.](\d))?% · ", details)
    if percent:
        return label, int(percent[1]) * 10 + int(percent[2] or 0)
    return None


def short_progress(msg, lang):
    title, _, detail = msg.partition(" · ")
    if title == "ARM64":
        if detail == "archive":
            return tr(
                lang,
                "Creating the ARM64 library",
                spanish("reports", "presentation.arm64_archive"),
            )
        if detail == "verify":
            return tr(
                lang,
                "Verifying the ARM64 library",
                spanish("reports", "presentation.arm64_verify"),
            )
        active = re.fullmatch(
            r"(\d+/\d+) · (code_\d+\.c|table\.c) · (\d+)s · (\d+) active", detail
        )
        if active:
            count, filename, seconds, workers = active.groups()
            minutes, seconds = divmod(int(seconds), 60)
            elapsed = f"{minutes:02d}:{seconds:02d}"
            return tr(
                lang,
                f"ARM64 · {workers} active · {filename} · {elapsed} elapsed · {count}",
                spanish(
                    "reports",
                    "presentation.arm64_active",
                    workers,
                    filename,
                    elapsed,
                    count,
                ),
            )
    if title == spanish("reports", "presentation.services_prefix") and detail.isdigit():
        return tr(lang, f"Missing Wii U functions · {detail}", msg)
    if title == "Shaders":
        if pc := re.fullmatch(r"PC (\d+)/(\d+) · DKSH (\d+)", detail):
            return tr(
                lang,
                f"Switch 2 shaders · {pc[1]}/{pc[2]} processed · {pc[3]} compiled on PC",
                spanish("reports", "presentation.switch_shaders", pc[1], pc[2], pc[3]),
            )
        if shaders := re.fullmatch(
            r"GFD (\d+) · PS (\d+) · VS (\d+) · SD \+\d+ B", detail
        ):
            return tr(
                lang,
                f"Shader sources for Switch 2 · {shaders[1]} GFD records · Pixel {shaders[2]} · Vertex {shaders[3]}",
                spanish(
                    "reports",
                    "presentation.shader_sources",
                    shaders[1],
                    shaders[2],
                    shaders[3],
                ),
            )
        return "Shaders · " + detail.replace(
            "GPU runtime",
            tr(lang, "On demand", spanish("reports", "presentation.demand")),
        )
    if msg == spanish("reports", "presentation.file_list"):
        return tr(
            lang, "File index too large for preloading. Files will load on demand.", msg
        )
    if title in _ZIP_EN:
        if lang == "es":
            return msg
        return (
            _ZIP_EN[title]
            + " · "
            + detail.replace(",", ".").replace(
                spanish("reports", "presentation.game_files"), "Game files"
            )
        )
    if msg.startswith(
        (
            spanish("reports", "presentation.install_progress"),
            spanish("reports", "presentation.install_done"),
            spanish("reports", "presentation.verified_packages"),
        )
    ):
        return tr(
            lang,
            "ZIP packages verified",
            spanish("reports", "presentation.zip_packages"),
        )
    kind = stage(msg)
    detail = re.search(r"(\d+(?:\.\d+)? GiB · )?\d+/\d+", msg)
    if msg.startswith(spanish("reports", "presentation.analysis_only")):
        return tr(
            lang,
            "Analysis only · CoffeePort will save any code it can generate for this edition.",
            msg,
        )
    if msg.startswith(
        (
            spanish("reports", "presentation.skipped"),
            spanish("reports", "presentation.pending_stage"),
        )
    ):
        return readable(msg.partition(" · ")[2], lang)
    return tr(lang, *STAGES[kind]) + ("  ·  " + detail[0] if detail else "")


def make_report(path, lang):
    """Render a localized summary without depending on the language used at build time."""
    root = path.parent
    esc = lambda text: html.escape(str(text), quote=True)
    t = lambda a, b: tr(lang, a, b)

    def link(target, label):
        return '<a href="' + quote(target) + '">' + esc(label) + "</a>"

    items = []
    if (root / "sesion.json").is_file():
        data = read(root / "sesion.json")
        title = t("Session report", spanish("reports", "presentation.session_report"))
        if (root / "Revision.json").is_file():
            for check in read(root / "Revision.json")["checks"]:
                items.append(
                    "<article><h2>"
                    + esc(
                        check["profile"]
                        or t("Review", spanish("reports", "presentation.review"))
                    )
                    + "</h2><p>"
                    + esc(review_text(check, lang))
                    + "".join("</p><p>" + esc(s) for s in memory.notes(check, lang))
                    + "</p></article>"
                )
        for s in data["sessions"]:
            branch = s["branch"] or {}
            fields = [
                (
                    t("Result", spanish("reports", "presentation.result")),
                    state_text(s["status"], lang),
                ),
                (
                    t("Version", spanish("reports", "presentation.version")),
                    s.get("engine_version") or s.get("nexo_version") or s.get("build"),
                ),
                *graphics_fields(s, lang),
                (
                    "FPS · "
                    + t(
                        "mean / final samples",
                        spanish("reports", "presentation.mean_final_samples"),
                    ),
                    str(s["fps"]["mean"] or "—")
                    + " / "
                    + str(s["fps"]["tail_mean"] or "—"),
                ),
                (
                    t(
                        "Peak pause (ms)",
                        spanish("reports", "presentation.peak_pause_ms"),
                    ),
                    s["hitches"]["peak_ms"],
                ),
                (
                    t(
                        "Audio gaps (ms)",
                        spanish("reports", "presentation.audio_gaps_ms"),
                    ),
                    s["audio"]["gaps_ms"],
                ),
                ("GX2", ", ".join(s["gx2_formats"])),
                (
                    t(
                        "Unavailable dynamic functions or data",
                        spanish(
                            "reports",
                            "presentation.unavailable_dynamic_functions_or_data",
                        ),
                    ),
                    ", ".join(s.get("dynamic_imports", [])),
                ),
                (
                    t("Jump target", spanish("reports", "presentation.jump_target")),
                    branch.get("target"),
                ),
                ("LR", branch.get("lr")),
                ("CTR", branch.get("ctr")),
            ]
            items.append(
                "<article><h2>"
                + esc(s["name"])
                + "</h2>"
                + "".join(
                    "<div>"
                    + esc(k)
                    + "<strong>"
                    + esc(v if v is not None and v != "" else "—")
                    + "</strong></div>"
                    for k, v in fields
                )
                + "</article>"
            )
        items.append(
            t(
                "Averages include loading. The final interval covers up to three samples.",
                spanish(
                    "reports", "presentation.averages_include_loading_final_interval"
                ),
            )
        )
    else:
        d = read(root / "manifest.json")
        title = d["title"]
        info = report.port_summary(d, root)
        status = project_state(d, root)
        fields = [
            (
                t("Status", spanish("reports", "presentation.status")),
                state_text(status, lang),
            ),
            ("Title ID", d["title_id"]),
            (
                t("Game version", spanish("reports", "presentation.game_version")),
                d["version"],
            ),
            (t("Files", spanish("reports", "presentation.files")), d["files"]),
            (
                t("Size", spanish("reports", "presentation.size")),
                report._size(d["bytes"]).replace(",", t(".", ",")),
            ),
        ]
        if status == "ready":
            detail = d["port"]
            if detail.get("author"):
                fields.append(
                    (
                        t(
                            "Port author",
                            spanish("reports", "presentation.port_author"),
                        ),
                        detail["author"],
                    )
                )
            if detail.get("version"):
                fields.append(
                    (
                        t(
                            "Port version",
                            spanish("reports", "presentation.port_version"),
                        ),
                        detail["version"],
                    )
                )
            if shader := report.shader_summary(detail):
                gfd, pixel, vertex = shader
                fields.extend(
                    [
                        (
                            t(
                                "GFD records found",
                                spanish("reports", "presentation.gfd_records_found"),
                            ),
                            gfd,
                        ),
                        (
                            t(
                                "Pixel sources in the port",
                                spanish("reports", "presentation.pixel_sources_port"),
                            ),
                            pixel,
                        ),
                        (
                            t(
                                "Vertex sources in the port",
                                spanish("reports", "presentation.vertex_sources_port"),
                            ),
                            vertex,
                        ),
                    ]
                )
                if (native := report.native_count(detail)) is not None:
                    fields.append(
                        (
                            t(
                                "Switch 2 shaders compiled on PC",
                                spanish(
                                    "reports", "presentation.switch_shaders_compiled_pc"
                                ),
                            ),
                            native,
                        )
                    )
        functions = (d.get("translation") or {}).get("functions")
        if functions is not None:
            fields.append(
                (
                    t(
                        "Translated functions",
                        spanish("reports", "presentation.translated_functions"),
                    ),
                    functions,
                )
            )
        if (d.get("port") or {}).get("engine") == "generic":
            fields.append(
                (
                    t("Build method", spanish("reports", "presentation.build_method")),
                    t("Automatic", spanish("reports", "presentation.automatic")),
                )
            )
        if status in (
            "unsupported_edition",
            "missing_imports",
            "resume_port",
        ) and d.get("translation", {}).get("arm64"):
            fields.append(
                (
                    "ARM64",
                    t(
                        "Library built",
                        spanish("reports", "presentation.library_built"),
                    ),
                )
            )
            fields.append(
                (
                    "Switch 2",
                    t("No package", spanish("reports", "presentation.no_package")),
                )
            )
        items.append(
            "<article>"
            + "".join(
                "<div>"
                + esc(k)
                + "<strong>"
                + esc(v if v is not None else "—")
                + "</strong></div>"
                for k, v in fields
            )
        )
        detail = d.get("port") or {}
        if status == "ready":
            from .build_review import describe

            items.append(describe(detail, lang))
            services = detail.get("adapted_services")
            if isinstance(services, dict) and services:
                labels = {
                    "audio": t(
                        "Shared audio mixer", spanish("reports", "compat.audio")
                    ),
                    "device": t(
                        "Device disconnected", spanish("reports", "compat.device")
                    ),
                    "keyboard": t(
                        "Foreground keyboard on channel 0", spanish("reports", "compat.keyboard")
                    ),
                    "accessory": t(
                        "Accessory unavailable", spanish("reports", "compat.accessory")
                    ),
                    "community": t(
                        "Miiverse offline", spanish("reports", "compat.community")
                    ),
                    "network": t(
                        "Network offline", spanish("reports", "compat.network")
                    ),
                    "avatar": t(
                        "Mii conversion unavailable",
                        spanish("reports", "compat.avatar"),
                    ),
                    "system": t(
                        "System service unavailable", spanish("reports", "compat.system")
                    ),
                    "fixed_memory": t(
                        "Fixed memory map", spanish("reports", "compat.fixed_memory")
                    ),
                    "foreground": t(
                        "No system overlays", spanish("reports", "compat.foreground")
                    ),
                    "filesystem": t(
                        "Filesystem operation unavailable", spanish("reports", "compat.filesystem")
                    ),
                    "foreign_save": t(
                        "Other saves isolated",
                        spanish("reports", "compat.foreign_save"),
                    ),
                    "acp": t(
                        "System operation unavailable", spanish("reports", "compat.acp")
                    ),
                    "compression": t(
                        "LZMA and LZMA2 compression", spanish("reports", "compat.compression")
                    ),
                    "daemons": t(
                        "Local service pauses", spanish("reports", "compat.daemons")
                    ),
                    "registers": t(
                        "Game contexts and CPU counters", spanish("reports", "compat.registers")
                    ),
                    "graphics_local": t(
                        "Limited GX2 display and debug services", spanish("reports", "compat.graphics_local")
                    ),
                    "profiling": t(
                        "Software markers only", spanish("reports", "compat.profiling")
                    ),
                    "graphics_state": t(
                        "Partial rasterizer state", spanish("reports", "compat.graphics_state")
                    ),
                    "stream": t(
                        "Direct vertex exports only", spanish("reports", "compat.stream")
                    ),
                }
                items.append(
                    "<details><summary>"
                    + t("Compatibility", spanish("reports", "compat.title"))
                    + '</summary><ul class="symbols">'
                )
                for name, policy in sorted(services.items()):
                    if policy == "device" and name in {
                        "imp_nsyskbd_KBDGetChannelStatus", "imp_nsyskbd_KBDGetKey",
                    }:
                        policy = "keyboard"
                    if isinstance(policy, str) and policy in labels:
                        items.append(
                            "<li>"
                            + esc(labels[policy])
                            + " · <code>"
                            + esc(name)
                            + "</code></li>"
                        )
                items.append("</ul></details>")
            if report.shader_summary(detail):
                items.append(
                    "<p>"
                    + t(
                        "GFD files may contain duplicate records. The pixel count also includes programs from SHARCFB archives. The console reuses matching shaders and compiles other variants as needed.",
                        spanish("reports", "presentation.one_file_can_contain_many"),
                    )
                    + "</p>"
                )
            items.extend(
                "<p>" + esc(s) + "</p>"
                for s in knowledge.describe(detail.get("knowledge"), lang)
            )
        libraries = detail.get("guest_libraries", [])
        if isinstance(libraries, list) and libraries:
            items.append(
                "<p>"
                + t(
                    "Additional Wii U libraries cannot be linked yet.",
                    spanish(
                        "reports", "presentation.additional_wii_u_libraries_cannot"
                    ),
                )
                + " "
                + esc(", ".join(str(x) for x in libraries))
                + "</p>"
            )
        if status == "ready":
            if detail.get("engine") == "generic":
                items.append(
                    "<p>"
                    + t(
                        "One player offline. GamePad mode reads motion on supported controllers. Network services and the camera are unavailable.",
                        spanish(
                            "reports", "presentation.one_player_offline_gamepad_mode"
                        ),
                    )
                    + "</p>"
                )
            items.append(
                "<p>"
                + package_note(lang)
                + "</p><p>"
                + esc(install_note(info, lang))
                + "</p>"
            )
        elif status == "homebrew":
            items.append(
                "<p>"
                + t(
                    "CoffeePort extracted this Wii U homebrew app and inspected its RPX. WUHB analysis does not create a Switch 2 NRO.",
                    spanish(
                        "reports", "presentation.coffeeport_extracted_wii_u_homebrew"
                    ),
                )
                + "</p>"
            )
        elif status == "resume_port":
            items.append("<p>" + resume_note(lang) + "</p>")
        elif status == "missing_imports":
            items.append("<p>" + missing_note(d, lang) + "</p>")
            symbols = report.missing_functions(d)
            if symbols:
                items.append(
                    "<details><summary>"
                    + t(
                        "Functions to implement",
                        spanish("reports", "presentation.functions_implement"),
                    )
                    + f' · {len(symbols)}</summary><ul class="symbols">'
                    + "".join(
                        "<li><code>" + esc(symbol) + "</code></li>"
                        for symbol in symbols
                    )
                    + "</ul></details>"
                )
            items.append(
                "<p>"
                + t(
                    "When an update adds these functions, open this project and choose Resume port.",
                    spanish("reports", "presentation.when_update_adds_these_functions"),
                )
                + "</p>"
            )
        elif status == "error" and info.get("trace"):
            message = report.build_failure(root, info["trace"], lang)
            items.append(
                '<p class="failure">'
                + esc(message or readable(info["message"], lang))
                + "</p>"
            )
        elif not libraries:
            items.append("<p>" + esc(readable(info.get("message", ""), lang)) + "</p>")
        for key, label in (
            (
                "zip",
                t(
                    "Full installation",
                    spanish("reports", "presentation.full_installation"),
                ),
            ),
            ("update_zip", t("Update", spanish("reports", "presentation.game_update"))),
            (
                "diagnostic",
                t("Diagnostics", spanish("reports", "presentation.diagnostics")),
            ),
            (
                "trace",
                t("Translation log", spanish("reports", "presentation.translation_log"))
                if info.get("trace") == "traductor.log"
                else t("Build log", spanish("reports", "presentation.build_log")),
            ),
        ):
            if info.get(key):
                items.append(link(info[key], label))
        items.append("</article>")
        modules = d.get("modules", [])
        if modules:
            items.append(
                "<h2>"
                + t(
                    "Module inventory",
                    spanish("reports", "presentation.module_inventory"),
                )
                + "</h2><p>"
                + t(
                    "These lists show names found in the modules. Some may be optional. CoffeePort lists confirmed missing functions separately in the build result above.",
                    spanish("reports", "presentation.these_lists_show_names_found"),
                )
                + "</p>"
            )
        for mod in modules:
            items.append("<article><h3>" + esc(mod["name"]) + "</h3>")
            libraries = {
                lib: names for lib, names in mod.get("imports", {}).items() if names
            }
            if mod.get("built_in_exports"):
                items.append(
                    "<p>"
                    + t(
                        "CoffeePort provides this system library. Verified exports",
                        spanish(
                            "reports",
                            "presentation.coffeeport_provides_system_library_verified",
                        ),
                    )
                    + " · "
                    + esc(mod["built_in_exports"])
                    + "</p>"
                )
                libraries = {}
            total = sum(len(names) for names in libraries.values())
            declared = mod.get("declared_import_count")
            if declared is not None:
                items.append(
                    "<p>"
                    + t(
                        "Declared names",
                        spanish("reports", "presentation.declared_names"),
                    )
                    + " · "
                    + esc(declared)
                    + "</p>"
                )
            hints = mod.get("dynamic_modules")
            if isinstance(hints, list) and hints:
                items.append(
                    "<p>"
                    + t(
                        "References to libraries loaded at runtime (some may be optional)",
                        spanish(
                            "reports",
                            "presentation.references_libraries_loaded_runtime_some",
                        ),
                    )
                    + " · "
                    + esc(", ".join(str(s) + ".rpl" for s in hints))
                    + "</p>"
                )
            if libraries:
                items.append(
                    "<details><summary>"
                    + t(
                        "Imported names",
                        spanish("reports", "presentation.imported_names"),
                    )
                    + f" · {total}</summary>"
                )
            for lib, functions in libraries.items():
                items.append(
                    "<details><summary>"
                    + esc(lib)
                    + " · "
                    + str(len(functions))
                    + '</summary><ul class="symbols">'
                    + "".join(
                        "<li><code>" + esc(name) + "</code></li>" for name in functions
                    )
                    + "</ul></details>"
                )
            if libraries:
                items.append("</details>")
            if mod.get("sha256"):
                items.append(
                    "<small>SHA-256 · <code>" + esc(mod["sha256"]) + "</code></small>"
                )
            items.append("</article>")
    out = root / ("Report.html" if lang == "en" else "Resumen.html")
    write(
        out,
        f"""<!doctype html><html lang="{lang}"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
    <meta http-equiv="Content-Security-Policy" content="default-src 'none';style-src 'unsafe-inline';base-uri 'none'">
    <title>{esc(title)} · CoffeePort</title><style>body{{background:#0b1019;color:#edf4fd;max-width:850px;margin:6vh auto;padding:24px;font:16px/1.6 'Segoe UI',sans-serif;overflow-wrap:anywhere}}b,code,summary{{color:#6be4d0}}article{{background:#131e2d;border:1px solid #253549;padding:24px;border-radius:16px;margin:18px 0}}h2,h3{{margin:0 0 14px}}div{{display:flex;justify-content:space-between;gap:14px;border-bottom:1px solid #293546;padding:8px 0;color:#acbed1}}strong{{color:#edf4fd}}a{{color:#072726;background:#62e1ce;display:inline-block;padding:8px 16px;margin:8px 10px 0 0;border-radius:8px;text-decoration:none}}details{{margin:12px 0}}
    .failure{{border-left:3px solid #f2b66f;padding:12px 16px;background:#302822;color:#ffddbb}}
    small,small code{{color:#acbed1}}summary{{cursor:pointer}}details details{{margin-left:18px}}
    .symbols{{max-height:18rem;overflow:auto;list-style:none;padding:12px;background:#0b1019;border-radius:8px}}
    </style></head>
    <body><b>CoffeePort &nbsp; / &nbsp; Wii U → Switch 2</b><h1>{esc(title)}</h1>{"".join(items)}</body></html>""",
    )
    return out
