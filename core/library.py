"""A local index of converted titles. Preserve every variant instead of patching base data."""

import re
from html import escape
from pathlib import Path

from core.locales import spanish

from .build import read, store, write
from .report import _KINDS, _STYLE, _downloads, _port_version, _size, port_summary


def update(output: Path):
    groups = {}
    for f in sorted((output / "Proyectos").glob("*/manifest.json")):
        if not re.fullmatch(
            r"(?:[0-9A-F]{16}|Modulo)-v(?:x|\d+)-[a-f0-9]{12}(?:-port02(?:-r[a-f0-9]{12})?)?",
            f.parent.name,
        ):
            continue
        if not (f.parent / "Informe.html").is_file():
            continue
        try:
            meta = read(f)
            title = meta["title"]
            tid = meta["title_id"]
            kind = meta["kind"]
            version = meta["version"]
            if (
                not isinstance(title, str)
                or not isinstance(tid, str)
                or not isinstance(kind, str)
                or not isinstance(version, (int, type(None)))
            ):
                continue
            key = (
                "00050000" + tid[8:]
                if kind in ("base", "update", "dlc")
                and re.fullmatch("[A-F0-9]{16}", tid)
                else f.parent.name
            )
            tr = meta.get("translation") or {}
            stage = spanish("reports", "library.prepared")
            if tr.get("arm64") and (f.parent / "Codigo/libgamecode.a").is_file():
                stage = spanish("reports", "library.arm64")
            elif tr.get("files") and (f.parent / "Codigo/funcs.h").is_file():
                stage = spanish("reports", "library.generated_code")
            port = port_summary(meta, f.parent)
            if port:
                if port["status"] != "ready":
                    port["progress"] = stage
                stage = port["stage"]
                for field in ("zip", "update_zip", "diagnostic", "trace"):
                    if port[field]:
                        port[field] = (
                            (f.parent / port[field]).relative_to(output).as_posix()
                        )
            notices = meta.get("warnings") or []
            if not isinstance(notices, list):
                notices = []
            # Validate before creating a group. A partial manifest must not
            # leave an empty group that would break the entire library.
            size = int(meta["bytes"])
            groups.setdefault(key, []).append(
                {
                    "title": title,
                    "title_id": tid,
                    "kind": kind,
                    "version": version,
                    "stage": stage,
                    "port": port,
                    "warnings": [
                        n
                        for n in notices
                        if isinstance(n, str) and n != port.get("message")
                    ],
                    "bytes": size,
                    "report": f.with_name("Informe.html")
                    .relative_to(output)
                    .as_posix(),
                }
            )
        except (
            OSError,
            ValueError,
            TypeError,
            KeyError,
            AttributeError,
            OverflowError,
        ):
            continue
    for group in groups.values():
        group.sort(
            key=lambda t: (
                {"base": 0, "update": 1, "dlc": 2}.get(t["kind"], 3),
                -(t["version"] or 0),
            )
        )
    store(output / "Biblioteca.json", groups)
    blocks = []
    for group in sorted(groups.values(), key=lambda g: g[0]["title"].casefold()):
        main = group[0]
        rows = []
        for t in group:
            version = f" · v{t['version']}" if t["version"] is not None else ""
            port = t["port"]
            state = {"ready": "ok", "pending": "attention", "error": "error"}.get(
                port.get("status"), ""
            )
            stage = t["stage"]
            if port.get("version"):
                stage += " · " + _port_version(port["version"])
            detail = ""
            if port.get("author"):
                detail += spanish("reports", "library.author", escape(port["author"]))
            if port.get("progress"):
                detail += spanish(
                    "reports", "library.last_stage", escape(port["progress"])
                )
            if port.get("message"):
                detail += f'<p class="hint">{escape(port["message"])}</p>'
            if t["warnings"]:
                count = len(t["warnings"])
                label = (
                    spanish("reports", "library.warning")
                    if count == 1
                    else spanish("reports", "library.warnings", count)
                )
                notes = "".join(f"<li>{escape(text)}</li>" for text in t["warnings"])
                detail += (
                    f'<details class="advice"><summary class="attention">{label}</summary>'
                    f'<ul class="hint">{notes}</ul></details>'
                )
            rows.append(
                spanish(
                    "reports",
                    "library.item",
                    _KINDS.get(t["kind"], spanish("reports", "library.other_content")),
                    version,
                    escape(t["title_id"]),
                    _size(t["bytes"]),
                    state,
                    stage,
                    t["report"],
                    detail,
                    _downloads(port),
                )
            )
        extra = (
            spanish("reports", "library.missing_game")
            if main["kind"] in ("update", "dlc")
            else ""
        )
        blocks.append(
            f'<article class="panel"><h2>{escape(main["title"])}</h2>{extra}{"".join(rows)}</article>'
        )
    css = """
.item{display:flex;align-items:center;gap:14px;flex-wrap:wrap;border-top:1px solid var(--line);
      padding-top:14px;margin-top:14px;color:var(--muted)}
.item strong{color:var(--ink)}
.item span{margin-left:auto;font-size:14px;font-weight:600}
.advice{border:0}
.advice summary{font-size:14px;justify-content:flex-start;gap:3px;padding-bottom:0}
@media(max-width:550px){.item span{margin-left:0}.item>div{flex-basis:100%}}
"""
    write(
        output / "Biblioteca.html",
        spanish("reports", "library.page", _STYLE, css, "".join(blocks)),
    )
