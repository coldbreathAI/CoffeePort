"""Audit the entire reference index against the shared runtime without a game."""

import argparse
import json
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from core import census, compatibility, ports
from core import wut_reference as reference


def audit(spec):
    declarations = defaultdict(list)
    for (library, symbol), (kind, header, signature) in reference._index().items():
        if kind == "function":
            declarations[library].append((symbol, header, signature))
    registrations = set(spec["exports"])
    if len(registrations) != len(spec["exports"]):
        raise ValueError("Duplicate service in runtime manifest")
    counts = Counter()
    libraries = {}
    for library, functions in sorted(declarations.items()):
        module = {"imports": {library: [item[0] for item in functions]}}
        plan = compatibility.plan(spec, module)
        stats = Counter()
        missing = []
        for name, header, signature in sorted(functions):
            key = f"imp_{library}_{name}"
            label = f"{library}.{name}"
            if key not in plan.resolved:
                state = "pending_declared" if signature else "pending_name_only"
                missing.append({"name": name, "header": header, "signature": signature})
            elif key in plan.providers or label in census._SERVICE_LIMITS:
                state = "adapter_or_limited"
            elif label in census._TESTS:
                state = "test_reference"
            elif label in census._PROVISIONAL:
                state = "provisional"
            else:
                state = "registered"
            stats[state] += 1
        counts.update(stats)
        libraries[library] = {
            "counts": dict(sorted(stats.items())),
            "pending": missing,
        }
    return {
        "runtime": spec["release"],
        "reference": reference.VERSION,
        "registered_exports": len(registrations),
        "reference_functions": sum(counts.values()),
        "matched": sum(counts.values())
        - counts["pending_declared"]
        - counts["pending_name_only"],
        "counts": dict(sorted(counts.items())),
        "libraries": libraries,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--json", action="store_true", help="Include every unresolved declaration"
    )
    args = parser.parse_args()
    folder, spec = next(
        (p, s) for p, s in ports.engines() if s.get("type") == "automatic"
    )
    ports.verify_kit(folder, spec)
    result = audit(spec)
    if args.json:
        print(json.dumps(result, indent=2))
        return
    print("Runtime", result["runtime"], " /  reference", result["reference"])
    print(
        "Exact function matches", result["matched"], "/", result["reference_functions"]
    )
    print("A registered function may be partial, offline or untested.")
    print("Module               With signature   Name only")
    for library, info in sorted(
        result["libraries"].items(),
        key=lambda pair: (-pair[1]["counts"].get("pending_declared", 0), pair[0]),
    ):
        if info["pending"]:
            counts = info["counts"]
            print(
                f"{library:<20} {counts.get('pending_declared', 0):>14} {counts.get('pending_name_only', 0):>11}"
            )


if __name__ == "__main__":
    main()
