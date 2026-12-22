"""Generate an optional, local launcher table from reviewed build receipts."""

import json
import re
from pathlib import Path


def generate(manifest: Path) -> str:
    records = json.loads(manifest.read_text(encoding="utf-8-sig"))
    if not isinstance(records, list) or not 1 <= len(records) <= 64:
        raise ValueError("Expected 1 to 64 local update receipts")
    seen_ids, seen_files = set(), set()
    rows = []
    for row in records:
        if not isinstance(row, dict) or set(row) != {
            "title_id", "original_sha256", "update_sha256", "rpx_name", "rpx_sha256"
        } or not all(isinstance(v, str) for v in row.values()):
            raise ValueError("Invalid local update fields")
        title = row["title_id"].upper()
        before, after, guest = (row[k].lower() for k in ("original_sha256", "update_sha256", "rpx_sha256"))
        if not re.fullmatch(r"[0-9A-F]{16}", title) or title in seen_ids:
            raise ValueError("Expected unique 16-digit title IDs")
        if not all(re.fullmatch(r"[0-9a-f]{64}", s) for s in (before, after, guest)):
            raise ValueError("Expected SHA-256 digests")
        if before == after or before in seen_files or after in seen_files:
            raise ValueError("Ambiguous executable pair")
        seen_ids.add(title)
        seen_files.update((before, after))
        name = row["rpx_name"]
        if not re.fullmatch(r'[^<>:"/\\|?*\x00-\x1f\x7f]+\.rpx', name, re.I) or \
                name[0] in " ." or len(name.encode()) > 255:
            raise ValueError("Expected an RPX leaf filename")
        # No untrusted characters become C++ source, even inside a literal.
        encoded = "".join(f"\\{c:03o}" for c in name.encode())
        rows.append(f'{{"{title}", "{before}", "{after}", "{encoded}", "{guest}"}},')
    return "\n".join(rows) + "\n"
