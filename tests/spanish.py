"""Spanish test inputs and expected results independent of the product catalogs."""

import json
from pathlib import Path

_FIXTURE = Path(__file__).with_name("fixtures") / "es" / "expectations.json"
ES: dict[str, str] = json.loads(_FIXTURE.read_text(encoding="utf-8"))
