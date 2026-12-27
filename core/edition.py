"""Versioned app preferences are independent of project folders and portable binaries."""

import os
from pathlib import Path

VERSION = "0.4.36"
DATA = (
    Path(os.environ.get("LOCALAPPDATA") or Path.home() / "AppData" / "Local")
    / "CoffeePort"
)
WORKSPACE = Path.home() / "CoffeePort" / "Workspace"
CONFIG = DATA / "settings.json"
# Digests of built-in runtime manifests, each pinning all of its components.
ALLOWED = frozenset(
    {
        "99057d289cd16de8002f61be459ff3663396c521227cd92f6c962885a5a9da0f",
        "3208d2f65e6a3a9755c979eb73d8c9fee77b71843ad0dbeaae41fca60c318c78",
    }
)
