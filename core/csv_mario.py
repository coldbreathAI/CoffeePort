"""Accelerate only the verified European v0 course-select string scans."""

from .scan_patch import patch_unit as _apply

_SHA256 = "bbcc608954577a53e413ed3f9e66639f07c59e493d8c488ff9744cb69e33a617"

_SCANS = {
    "021CC418": 8,
    "021CD124": 2,
    "021CD250": 10,
    "021CE590": 11,
    "021CED28": 17,
    "021CF8A8": 13,
    "021D0258": 2,
    "021D0B00": 2,
    "021D1200": 1,
    "021D1648": 9,
    "021D20D8": 4,
}


def patch_unit(text: str) -> str:
    """Patch code_013.c after validating the exact original generated translation."""
    return _apply(text, _SHA256, _SCANS)
