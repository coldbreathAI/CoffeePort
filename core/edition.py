"""Versioned app preferences are independent of project folders and portable binaries."""

import os
from pathlib import Path

VERSION = "0.4.35"
DATA = (
    Path(os.environ.get("LOCALAPPDATA") or Path.home() / "AppData" / "Local")
    / "CoffeePort"
)
WORKSPACE = Path.home() / "CoffeePort" / "Workspace"
CONFIG = DATA / "settings.json"
# Digests of built-in runtime manifests, each pinning all of its components.
ALLOWED = frozenset(
    {
        "b4edc275b4a30544eda5f548203c6776aafe3215e8c8ec8c1aa6709bde5d38c4",
        "118e57d3ad59dc2ee87e5fe6fff6fa0c84514a88c92781e1e6aa8f6ea20546ab",
    }
)
