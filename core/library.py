"""A local index of converted titles. Preserve every variant instead of patching base data."""

import re
from html import escape
from pathlib import Path

from .build import read, store, write
from .report import _KINDS, _STYLE, _downloads, _port_version, _size, port_summary


def update(output: Path):
    groups = {}
    for f in sorted((output / "Proyectos").glob("*/manifest.json")):
        if not re.fullmatch(r"(?:[0-9A-F]{16}|Modulo)-v(?:x|\d+)-[a-f0-9]{12}(?:-port02(?:-r[a-f0-9]{12})?)?", f.parent.name):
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
                if kind in ("base", "update", "dlc") and re.fullmatch("[A-F0-9]{16}", tid)
                else f.parent.name
            )
            tr = meta.get("translation") or {}
            stage = "Datos preparados"
            if tr.get("arm64") and (f.parent / "Codigo/libgamecode.a").is_file():
                stage = "Biblioteca ARM64"
            elif tr.get("files") and (f.parent / "Codigo/funcs.h").is_file():
                stage = "Código C"
            port = port_summary(meta, f.parent)
            if port:
                if port["status"] != "ready":
                    port["progress"] = stage
                stage = port["stage"]
                for field in ("zip", "update_zip", "diagnostic", "trace"):
                    if port[field]:
                        port[field] = (f.parent / port[field]).relative_to(output).as_posix()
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
                    "warnings": [n for n in notices if isinstance(n, str) and n != port.get("message")],
                    "bytes": size,
                    "report": f.with_name("Informe.html").relative_to(output).as_posix(),
                }
            )
        except (OSError, ValueError, TypeError, KeyError, AttributeError, OverflowError):
            continue
    for group in groups.values():
        group.sort(key=lambda t: ({"base": 0, "update": 1, "dlc": 2}.get(t["kind"], 3), -(t["version"] or 0)))
    store(output / "Biblioteca.json", groups)
    blocks = []
    for group in sorted(groups.values(), key=lambda g: g[0]["title"].casefold()):
        main = group[0]
        rows = []
        for t in group:
            version = f" · v{t['version']}" if t["version"] is not None else ""
            port = t["port"]
            state = {"ready": "ok", "pending": "attention", "error": "error"}.get(port.get("status"), "")
            stage = t["stage"]
            if port.get("version"):
                stage += " · " + _port_version(port["version"])
            detail = ""
            if port.get("author"):
                detail += f'<p class="hint">Autor del port · {escape(port["author"])}</p>'
            if port.get("progress"):
                detail += f'<p class="hint">Última etapa completada · {escape(port["progress"])}</p>'
            if port.get("message"):
                detail += f'<p class="hint">{escape(port["message"])}</p>'
            if t["warnings"]:
                count = len(t["warnings"])
                label = "1 aviso" if count == 1 else f"{count} avisos"
                notes = "".join(f"<li>{escape(text)}</li>" for text in t["warnings"])
                detail += (
                    f'<details class="advice"><summary class="attention">{label}</summary>'
                    f'<ul class="hint">{notes}</ul></details>'
                )
            rows.append(
                f'<div class="item"><div><strong>{_KINDS.get(t["kind"], "Otro contenido")}{version}</strong>'
                f'<div class="meta"><code>{escape(t["title_id"])}</code> {_size(t["bytes"])}</div></div>'
                f'<span class="{state}">{stage}</span><a href="{t["report"]}">Ver informe ↗</a></div>'
                f"{detail}{_downloads(port)}"
            )
        extra = (
            '<p class="attention">Falta el juego base en esta biblioteca.</p>'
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
        f"""<!doctype html><html lang="es"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'">
<title>Biblioteca · CoffeePort</title><style>{_STYLE}{css}</style></head>
<body><main><header><div class="brand">CoffeePort<span>Wii U → Switch 2</span></div><a href="Biblioteca.json">Ver índice JSON ↗</a></header>
<div class="kicker">Procesamiento local</div><h1>Biblioteca</h1>
<p class="hint">Cada versión se conserva por separado. Los ports listos ofrecen un ZIP para la microSD.
La biblioteca ARM64 es una fase intermedia de compilación.</p>
{"".join(blocks)}</main></body></html>""",
    )
