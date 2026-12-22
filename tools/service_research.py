"""Index public leads for missing Cafe exports. Never generates runtime bindings.

Run with a directory containing latest.zip, decaf.zip and cemu.zip from
https://codeload.github.com/{repository}/zip/{revision}. All reads stay in
memory. A match, even a typed one, needs manual ABI and behavior review.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from core import wut_reference
from tools.cafe_names import decode
from tools.index_wut import declarations

SOURCES = {
    "latest": (
        "devkitPro/wut",
        "e278713e089927d330f52955db1fa53507bbed72",
        "a62fac0127b9e907fadd73ac3e4ae9ae7c34939e41bac9237b91b8cf4a008221",
        "include/",
    ),
    "decaf": (
        "decaf-emu/decaf-emu",
        "e6c528a20a41c34e0f9eb91dd3da40f119db2dee",
        "8498279dc61bf33be6bb42d9bcfe29d54f9ae140582d9f93d27c74d6544a2e3d",
        "src/libdecaf/src/cafe/libraries/",
    ),
    "cemu": (
        "cemu-project/Cemu",
        "cf79c58637cdac3b136f975d8141a925cd706095",
        "484e06956f5085fcc65d30a55887e7d8112b4a27b65ad3408fc0cdaf36e94f4f",
        "src/Cafe/OS/libs/",
    ),
}


def files(folder, name):
    _, revision, digest, root = SOURCES[name]
    path = folder / (name + ".zip")
    if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError(f"Unexpected {name} archive")
    with zipfile.ZipFile(path) as source:
        if source.comment.decode() != revision:
            raise ValueError(f"Unexpected {name} revision")
        for item in source.namelist():
            rel = item.partition("/")[2]
            if rel.startswith(root) and rel.endswith((".cpp", ".h", ".hpp")):
                yield rel, source.read(item).decode("utf-8", "replace")


REGISTRATION = re.compile(
    r"\b(?:RegisterFunctionExport(Name)?|cafeExportRegister(?:Func)?|osLib_addFunction)\s*\(([^;()]+)\)\s*;"
)
DEFINITION = re.compile(
    r"^[ \t]*(?!return\b|if\b|else\b|while\b|switch\b)(?:[\w:*<>]+[ \t*&]+)*"
    r"[\w:*<>]+[\s*&]+(?:\w+::)*(\w+)\s*\(([^{};()]*)\)\s*(?:const\s*)?\{",
    re.MULTILINE,
)
WORD = re.compile(r"[A-Za-z_]\w*", re.ASCII)


def registrations(text, module):
    """Preserve the external name even if the implementation has a different name."""
    for match in REGISTRATION.finditer(text):
        args = [v.strip() for v in match[2].split(",")]
        if match[0].startswith("RegisterFunctionExport"):
            export, implementation = args[0], args[-1]
        elif len(args) >= 3 and match[0].startswith("cafeExportRegisterFunc"):
            implementation, owner, export = args[:3]
            if owner != f'"{module}"':
                continue
        elif len(args) >= 3 and args[0] == f'"{module}"':
            export = args[1]
            implementation = args[2] if match[0].startswith("osLib") else export
        else:
            continue
        yield (
            export.strip('"'),
            implementation.split("::")[-1].strip("& "),
            match.start(),
        )


def leads(path, module, source, wanted):
    clean = re.sub(
        r"/\*.*?\*/|//[^\n]*",
        lambda m: "\n" * m[0].count("\n") + " ",
        source,
        flags=re.DOTALL,
    )
    matches = {}

    def record(symbol, kind, pos, **fields):
        matches[symbol] = dict(
            kind=kind, path=path, line=clean.count("\n", 0, pos) + 1, **fields
        )

    for word in WORD.finditer(clean):
        symbol = word[0]
        if (module, symbol) in wanted and symbol not in matches:
            record(symbol, "mention", word.start())
    functions = {}
    for match in DEFINITION.finditer(clean):
        functions.setdefault(match[1], []).append(match)
    for symbol, impl, pos in registrations(clean, module):
        if (module, symbol) not in wanted:
            continue
        defs = functions.get(impl, [])
        if len(defs) != 1 or "stub" in impl.lower():
            record(symbol, "registration", pos)
            continue
        signature = defs[0]
        params = signature[2].strip()
        if re.search(
            r"\b(?:PPCInterpreter_t|PPCInterpreter|OSContext_t)\b|\.\.\.", params
        ):
            record(symbol, "registration", pos)
            continue
        # Count top-level host arguments as a research hint only. Hidden
        # return storage, this pointers and FPR arguments still need review.
        flat = re.sub(r"<[^<>]*>", "", params)
        if "<" in flat or ">" in flat:
            record(symbol, "registration", pos)
            continue
        count = 0 if flat in ("", "void") else flat.count(",") + 1
        record(symbol, "candidate", signature.start(), host_parameters=count)
    return matches


def research(folder, exports):
    pending = {
        key: k
        for key, (k, h, _) in wut_reference._index().items()
        if k == "function" and not h and "imp_" + "_".join(key) not in exports
    }
    result = {key: {} for key in sorted(pending)}
    headers = dict(files(folder, "latest"))
    for key, (path, _) in declarations(headers, pending).items():
        result[key]["latest"] = {"kind": "declaration", "path": path}
    # The conservative C index deliberately omits C++ declarations with
    # asm labels. An explicit linker label still offers direct ABI evidence.
    for path, text in headers.items():
        parts = path.split("/")
        if len(parts) < 3:
            continue
        module = "nn_" + parts[2] if parts[1] == "nn" else parts[1]
        clean = re.sub(
            r"/\*.*?\*/|//[^\n]*",
            lambda m: "\n" * m[0].count("\n") + " ",
            text,
            flags=re.DOTALL,
        )
        for label in re.finditer(
            r'\)\s*(?:const\s+)?asm\s*\(\s*"(\w+)"\s*\)\s*;', clean
        ):
            key = module, label[1]
            if key in pending:
                result[key]["latest"] = {
                    "kind": "label",
                    "path": path,
                    "line": clean.count("\n", 0, label.start()) + 1,
                }
    rank = ["mention", "registration", "candidate", "label", "declaration"]
    for name in ("decaf", "cemu"):
        for path, text in files(folder, name):
            module = path.removeprefix(SOURCES[name][3]).partition("/")[0].lower()
            module = {"h264_avc": "h264"}.get(module, module)
            for symbol, entry in leads(path, module, text, pending).items():
                row = result[module, symbol]
                if name not in row or rank.index(entry["kind"]) > rank.index(
                    row[name]["kind"]
                ):
                    row[name] = entry
    rows = []
    for (module, symbol), row in result.items():
        for name, entry in row.items():
            repo, rev = SOURCES[name][:2]
            line = f"#L{entry['line']}" if "line" in entry else ""
            entry["url"] = f"https://github.com/{repo}/blob/{rev}/{entry['path']}{line}"
        kind = max(
            (v["kind"] for v in row.values()), key=rank.index, default="unresolved"
        )
        entry = {"module": module, "symbol": symbol, "kind": kind, "references": row}
        # A readable name does not upgrade the evidence or establish an ABI.
        if (decoded := decode(symbol)) is not None:
            entry["decoded"] = decoded
        rows.append(entry)
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("runtime", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    baseline = json.loads(args.runtime.read_bytes())
    rows = research(args.folder, set(baseline["exports"]))
    args.output.write_text(
        json.dumps({"sources": SOURCES, "rows": rows}, indent=2) + "\n",
        encoding="utf-8",
    )
    print(
        len(rows),
        "symbols reviewed,",
        sum(bool(row["references"]) for row in rows),
        "with leads",
    )
