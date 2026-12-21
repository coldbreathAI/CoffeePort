"""Read the same message catalogs from a source checkout or a frozen build."""

import json
from functools import lru_cache
from pathlib import Path

DIRECTORY = Path(__file__).resolve().parents[1] / "resources" / "es"
MESSAGE_FILES = ("desktop", "diagnostics", "reports")


@lru_cache(maxsize=len(MESSAGE_FILES))
def _messages(group: str) -> dict[str, str]:
    if group not in MESSAGE_FILES:
        raise ValueError(f"Unknown message group: {group}")
    return json.loads((DIRECTORY / f"{group}.json").read_text(encoding="utf-8"))


def spanish(group: str, key: str, *values: object) -> str:
    """Format positional fields only in templates with arguments."""
    message = _messages(group)[key]
    return message.format(*values) if values else message
