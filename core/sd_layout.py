"""Shared location for the launcher's per-title folders on the microSD."""

import re
import unicodedata

GAMES = "switch/CoffeePort/games"
_FORBIDDEN = re.compile(r'[<>:"/\\|?*\x00-\x1f\x7f]')
_DEVICE = re.compile(
    r"^(?:CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³]|CONIN\$|CONOUT\$) *(?:\.|$)",
    re.IGNORECASE,
)


def game_name(spec):
    """Derive a single stable UTF-8 component without the port author or version."""
    title = spec.get("title") or ""
    tid = spec.get("title_id") or ""
    if not isinstance(title, str) or not isinstance(tid, str):
        raise TypeError("Nombre de juego incorrecto.")
    if tid and re.fullmatch(r"[a-fA-F0-9]{16}", tid):
        title = re.sub(rf"\s*\[{tid}\]\s*$", "", title, flags=re.IGNORECASE)
    text = unicodedata.normalize("NFC", title)
    text = "".join(
        c for c in text if c not in "™®©" and (c.isprintable() or c.isspace())
    )
    text = " ".join(_FORBIDDEN.sub(" ", text).split()).strip(" .")
    if not text:
        if not re.fullmatch(r"[a-fA-F0-9]{16}", tid):
            raise ValueError("Falta el nombre o identificador del juego.")
        return "Game " + tid.upper()
    if _DEVICE.match(text):
        text = "_" + text
    return text.encode("utf-8")[:64].decode("utf-8", errors="ignore").rstrip(" .")


def prefix(spec):
    """Keep package names independent of SD paths and use ZIP separators on Windows."""
    return f"{GAMES}/{game_name(spec)}/"


def archive_name(value):
    """Receipts may contain old ASCII names or current titles with spaces and accents."""
    return (
        isinstance(value, str)
        and value.endswith(".zip")
        and not value.startswith((" ", "."))
        and value.isprintable()
        and not _FORBIDDEN.search(value)
        and not _DEVICE.match(value)
        and len(value.encode("utf-8")) <= 255
    )


def installed_path(value):
    """Only show a valid current layout in reports from previously saved projects."""
    if isinstance(value, str) and value.startswith(GAMES + "/") and value.endswith("/"):
        folder = value[len(GAMES) + 1 : -1]
        if folder and folder.isprintable() and not _FORBIDDEN.search(folder):
            try:
                if game_name({"title": folder}) == folder:
                    return value
            except ValueError:
                pass
    return ""


def instructions(info, lang):
    path = installed_path(info.get("sd_prefix"))
    if not path:
        return ""
    if lang == "es":
        note = f"El ZIP completo instala el juego en «{path}»."
        if info.get("update_zip"):
            note += (
                " Para actualizar la misma edición, respalda las partidas. "
                f"Si el juego está directamente en switch, mueve su carpeta completa a {GAMES} "
                f"y renómbrala exactamente «{path.split('/')[-2]}». Sustituye solo el .nro "
                "anterior por el del ZIP de actualización. Conserva los demás archivos."
            )
    else:
        note = f"The full ZIP installs the game in “{path}”."
        if info.get("update_zip"):
            note += (
                " To update the same edition, back up your saves. "
                f"If the game is directly inside switch, move its entire folder into {GAMES} "
                f"and rename it exactly “{path.split('/')[-2]}”. Replace only the old .nro "
                "with the one from the update ZIP. Keep the remaining files."
            )
    return note
