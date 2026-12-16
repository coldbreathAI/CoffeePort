"""Record a tested CoffeePort fix and seal the release catalog for packaging.

Run without arguments to verify the current release. Use --seal after editing
the catalog, or --register entry.json --seal to append a single new entry.
Referenced tests must exercise the change before a new seal is available.
"""

import argparse
import ast
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT))

from core import knowledge, knowledge_stamp, ports

STAMP = ROOT / "core/knowledge_stamp.py"


def logic_hash():
    """Track actual Python logic for import, build and diagnosis, excluding formatting."""
    digest = hashlib.sha256()
    for path in sorted((ROOT / "core").glob("*.py")):
        if path.name in {"knowledge_stamp.py", "edition.py"}:
            continue
        tree = ast.parse(path.read_bytes(), filename=path.name)
        digest.update(path.name.encode() + b"\0" + ast.dump(tree).encode() + b"\0")
    return digest.hexdigest()


def atomic_write(path, data):
    temp = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as handle:
            temp = Path(handle.name)
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temp, path)
    finally:
        if temp is not None:
            temp.unlink(missing_ok=True)


def unique_fields(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError("Duplicate JSON field.")
    return obj


def append_entry(raw, path):
    if not path.is_file() or path.is_symlink() or path.stat().st_size > 2 << 20:
        raise ValueError("Expected a single JSON file up to 2 MiB.")
    entry = json.loads(path.read_bytes(), object_pairs_hook=unique_fields)
    if not isinstance(entry, dict) or not isinstance(entry.get("id"), str):
        raise TypeError("Expected a single catalog entry with an id.")
    catalog = json.loads(raw, object_pairs_hook=unique_fields)
    if any(item["id"] == entry["id"] for item in catalog["entries"]):
        raise ValueError(f"Existing entry: {entry['id']}")
    if not entry.get("test"):
        raise ValueError("Register a regression test with each new fix.")
    catalog["entries"].append(entry)
    return (json.dumps(catalog, indent=2, ensure_ascii=False) + "\n").encode()


def check_history(entries, engines):
    previous = knowledge_stamp.FIXES
    for key, old in previous.items():
        if key not in entries:
            raise ValueError(f"Missing previous entry: {key}")
        current = entries[key]["since"]
        before = old if isinstance(old, dict) else {"single": old}
        after = current if isinstance(current, dict) else {"single": current}
        if before.keys() != after.keys() or any(
            knowledge.version(after[k]) < knowledge.version(before[k]) for k in before
        ):
            raise ValueError(f"Changed version scope or rolled back: {key}")
    if not knowledge_stamp.ENGINES:
        return  # Bootstrap the original release, including historical notes.
    for key in entries.keys() - previous.keys():
        if not entries[key]["test"]:
            raise ValueError(f"A new entry needs a regression test: {key}")
    baseline = getattr(knowledge_stamp, "APP_LOGIC", "")
    if (
        baseline
        and baseline != logic_hash()
        and not any(
            k not in previous
            and e["test"]
            and e["scope"] == "app"
            and e["since"] == knowledge.edition.VERSION
            for k, e in entries.items()
        )
    ):
        raise ValueError(
            "CoffeePort logic changed. Record the change and its test before packaging."
        )
    releases = {knowledge.scope(s): s["release"] for _, s in ports.engines()}
    for scope, digest in engines.items():
        if digest == knowledge_stamp.ENGINES.get(scope):
            continue
        if not any(
            key not in previous
            and item["scope"] in (scope, "all")
            and knowledge.since(item, scope) == releases[scope]
            and item["test"]
            for key, item in entries.items()
        ):
            raise ValueError(f"New {scope} engine requires a new entry and test.")


def local_tests(references):
    """Only pass test methods declared in local files to unittest's name loader."""
    methods = set()
    for path in (ROOT / "tests").glob("test_*.py"):
        if path.is_symlink() or not path.is_file():
            continue
        module = "tests." + path.stem
        if not any(ref.split(".")[:2] == ["tests", path.stem] for ref in references):
            continue
        bases = {"TestCase", "IsolatedAsyncioTestCase"}
        for cls in ast.parse(path.read_bytes(), filename=str(path)).body:
            if not isinstance(cls, ast.ClassDef) or not any(
                ast.unparse(base).removeprefix("unittest.") in bases
                for base in cls.bases
            ):
                continue
            bases.add(cls.name)
            for node in cls.body:
                if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)) and (
                    node.name.startswith("test_")
                ):
                    methods.add(f"{module}.{cls.name}.{node.name}")
    selected = set()
    for ref in references:
        matches = {m for m in methods if m == ref or m.startswith(ref + ".")}
        if not matches:
            raise ValueError(f"Unknown local unittest: {ref}")
        selected.update(matches)
    if not selected:
        raise ValueError("No regression tests found.")
    return sorted(selected)


def run_tests(entries):
    methods = local_tests({e["test"] for e in entries.values() if e["test"]})
    env = dict(
        os.environ, QT_QPA_PLATFORM="offscreen", PYTHONUTF8="1", PYTHON_COLORS="0"
    )
    env.pop("PYTHONPATH", None)
    # Keep command lines below the Windows limit as the catalog grows.
    for offset in range(0, len(methods), 60):
        batch = methods[offset : offset + 60]
        result = subprocess.run(
            [sys.executable, "-B", "-m", "unittest", *batch],
            cwd=ROOT,
            env=env,
            check=False,
            stderr=subprocess.PIPE,
            encoding="utf-8",
            errors="replace",
        )
        sys.stderr.write(result.stderr)
        if (
            result.returncode
            or not re.search(
                rf"^Ran {len(batch)} tests? in ", result.stderr, re.MULTILINE
            )
            or not re.search(r"^OK$", result.stderr, re.MULTILINE)
        ):
            raise ValueError("A regression test failed, was skipped or did not run.")


def stamp_bytes(raw, engines, fixes, logic):
    lines = [
        '"""Generated by tools/learn.py."""',
        "",
        f'CATALOG_SHA256 = "{hashlib.sha256(raw).hexdigest()}"',
        f'APP_LOGIC = "{logic}"',
        "ENGINES = " + json.dumps(engines, sort_keys=True, indent=4),
        "FIXES = " + json.dumps(fixes, sort_keys=True, indent=4),
    ]
    return ("\n".join(lines) + "\n").encode()


def process(seal=False, register=None):
    if register and not seal:
        raise ValueError("--register requires --seal")
    catalog = knowledge.CATALOG
    if catalog.is_symlink() or catalog.stat().st_size > 2 << 20 or STAMP.is_symlink():
        raise ValueError("Invalid catalog or seal path.")
    original, old_stamp = catalog.read_bytes(), STAMP.read_bytes()
    raw = append_entry(original, register) if register else original
    if register:
        atomic_write(catalog, raw)
    try:
        engines = knowledge.validate_release(sealed=not seal)
        entries = knowledge.load(sealed=not seal)
        logic = logic_hash()
        fixes = {key: item["since"] for key, item in entries.items()}
        check_history(entries, engines)
        if not seal:
            if (
                fixes != knowledge_stamp.FIXES
                or engines != knowledge_stamp.ENGINES
                or getattr(knowledge_stamp, "APP_LOGIC", "") != logic
            ):
                raise ValueError("The release history does not match the catalog.")
            print(f"Verified {len(entries)} entries and {len(engines)} engines.")
            return
        run_tests(entries)
        if catalog.read_bytes() != raw or STAMP.read_bytes() != old_stamp:
            raise ValueError("Catalog or seal changed during testing. Retry.")
        if knowledge.validate_release(sealed=False) != engines or logic_hash() != logic:
            raise ValueError(
                "Engines or CoffeePort logic changed during testing. Retry."
            )
        atomic_write(STAMP, stamp_bytes(raw, engines, fixes, logic))
    except BaseException:
        if register and catalog.read_bytes() == raw:
            atomic_write(catalog, original)
        raise
    print(f"Sealed {len(entries)} entries and {len(engines)} engines.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--seal", action="store_true", help="Test and seal the catalog."
    )
    parser.add_argument(
        "--register", type=Path, help="Append one new fix before sealing."
    )
    args = parser.parse_args()
    try:
        process(args.seal, args.register)
    except (
        OSError,
        ValueError,
        TypeError,
        KeyError,
        RecursionError,
        SyntaxError,
    ) as exc:
        parser.exit(1, f"CoffeePort: {exc}\n")


if __name__ == "__main__":
    main()
