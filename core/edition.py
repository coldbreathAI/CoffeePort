"""Versioned app preferences are independent of project folders and portable binaries."""

import os
from pathlib import Path

VERSION = "0.4.23"
DATA = (
    Path(os.environ.get("LOCALAPPDATA") or Path.home() / "AppData" / "Local")
    / "CoffeePort"
)
WORKSPACE = Path.home() / "CoffeePort" / "Workspace"
CONFIG = DATA / "settings.json"
# Digests of built-in runtime manifests, each pinning all of its components.
ALLOWED = frozenset(
    {
        "db36a2a753fd1c831ae19c15ad4da4deb38fe47ac9dead17e31fc38e1e8135a5",
        "62ee4e18c0539c66475c167369d42e23085a430c8741a6962a318f2cbaa2f8da",
    }
)
