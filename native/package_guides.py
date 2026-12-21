"""Assemble localized help text without changing the archived engine layout."""

from pathlib import Path

RESOURCES = Path(__file__).resolve().parents[1] / "resources"
GUIDES = {"LEEME.txt": "install", "ACTUALIZAR.txt": "update"}


def runtime_guide(engine, name):
    """Preserve the order and CRLF bytes expected by the two engine manifests."""
    file = f"{engine}-{GUIDES[name]}.txt"
    english = RESOURCES / "en"
    spanish = RESOURCES / "es"
    title, body = (english / file).read_text("utf-8").split("\n\n", 1)
    sections = [
        title,
        (english / "startup.txt").read_text("utf-8").rstrip("\n"),
        (spanish / "startup.txt").read_text("utf-8").rstrip("\n"),
        body.rstrip("\n"),
        (spanish / file).read_text("utf-8").rstrip("\n"),
    ]
    return ("\n\n".join(sections) + "\n").replace("\n", "\r\n").encode("utf-8")
