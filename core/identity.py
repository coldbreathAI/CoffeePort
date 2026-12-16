"""User-facing port metadata, independent of game edition and runtime release."""

import re
import unicodedata
from contextlib import contextmanager
from contextvars import ContextVar

_selection = ContextVar("port_identity", default=("", ""))
DEFAULT_AUTHOR = "CoffeePort"


def validate_identity(author="", version="", lang="en"):
    """Keep NACP strings terminated and the version safe as a filename component."""
    if not all(isinstance(value, str) for value in (author, version)):
        raise ValueError(
            "El autor y la versión deben ser texto."
            if lang == "es"
            else "Author and version must be text."
        )
    author = unicodedata.normalize("NFC", author.strip(" "))
    version = version.strip(" ")
    if not author.isprintable() or len(author.encode("utf-8")) > 255:
        raise ValueError(
            "El autor debe ocupar como máximo 255 bytes en UTF-8, sin saltos de línea ni caracteres de control."
            if lang == "es"
            else "Use at most 255 UTF-8 bytes for the author, with no line breaks or control characters."
        )
    if version and not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9._-]{0,14}", version):
        raise ValueError(
            "Usa hasta 15 caracteres para la versión. Empieza por una letra de A a Z o un número. Se admiten puntos, guiones y guiones bajos."
            if lang == "es"
            else "Use up to 15 characters for the version. Start with A–Z or a digit. Dots, hyphens and underscores are allowed."
        )
    return author, version


@contextmanager
def port_identity(author="", version="", lang="en"):
    """Apply the selection to this build, including any nested repair workflow."""
    token = _selection.set(validate_identity(author, version, lang))
    try:
        yield
    finally:
        _selection.reset(token)


def resolve(spec):
    author, version = _selection.get()
    return {"author": author or DEFAULT_AUTHOR, "version": version or spec["release"]}


def matches(signature, spec):
    """Old receipts without custom metadata remain usable for default repairs."""
    if "identity" not in signature:
        return _selection.get() == ("", "")
    return signature["identity"] == resolve(spec)


def _nacp_record(title, author):
    title = title.encode("utf-8")
    author = author.encode("utf-8")
    if (
        not title
        or len(title) >= 0x200
        or b"\0" in title
        or not author
        or len(author) >= 0x100
        or b"\0" in author
    ):
        raise ValueError("El título o el autor exceden el formato de la consola.")
    return title.ljust(0x200, b"\0") + author.ljust(0x100, b"\0")


def write_nacp(invoke, tool, path, title, author, version):
    """The Windows tool converts argv to the local ANSI code page. Give it
    ASCII placeholders, then encode the text in each active locale in UTF-8.
    Keep the SDK's language mask, flags and all other fields intact.
    """
    invoke(tool, "--create", "Game", "Author", version, path.name)
    meta = bytearray(path.read_bytes())
    marker = _nacp_record("Game", "Author")
    record = _nacp_record(title, author)
    if len(meta) != 0x4000 or not meta.startswith(marker):
        raise ValueError(
            "Los metadatos de la aplicación tienen un formato desconocido."
        )
    for offset in range(0, 0x3000, 0x300):
        if meta.startswith(marker, offset):
            meta[offset : offset + 0x300] = record
    path.write_bytes(meta)


def valid_nacp(meta, title, author, version):
    """Validate all populated locale entries, including the first one."""
    record = _nacp_record(title, author)
    return (
        len(meta) == 0x4000
        and meta.startswith(record)
        and meta[0x3060:0x3070] == version.encode("ascii").ljust(16, b"\0")
        and all(
            meta[offset : offset + 0x300] in (record, bytes(0x300))
            for offset in range(0x300, 0x3000, 0x300)
        )
    )
