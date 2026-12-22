"""Versioned CoffeePort fixes. Only a shipped engine can supply executable repairs."""

import hashlib
import json
import re
from pathlib import Path

from . import edition, visibility
from .knowledge_stamp import CATALOG_SHA256, ENGINES
from .locales import spanish

CATALOG = Path(__file__).with_name("knowledge_catalog.json")
SPANISH_CATALOG = CATALOG.parents[1] / "resources" / "es" / "catalog.json"
ERR = spanish("diagnostics", "knowledge.invalid_catalog")


def scope(spec):
    return "auto" if spec.get("type") == "automatic" else "mario"


def version(value):
    if not isinstance(value, str) or not re.fullmatch(
        r"[0-9]{1,5}\.[0-9]{1,5}\.[0-9]{1,5}", value
    ):
        raise ValueError(ERR)
    return tuple(map(int, value.split(".")))


def since(entry, engine):
    return entry["since"][engine] if entry["scope"] == "all" else entry["since"]


def valid_vertex_rule(rule, engine):
    """Only these two builds emitted the GPU signature before the fix."""
    affected, fixed = ("0.4.5", "0.4.7") if engine == "auto" else ("0.1.4", "0.1.5")
    return (
        engine in ("auto", "mario")
        and rule.get("id") == "vertex_commands"
        and rule.get("gpu") == "vertex_size_index_header"
        and rule.get("fixed") == fixed
        and rule.get("affected") == [affected]
    )


def read_catalog(path):
    if path.is_symlink() or path.stat().st_size > 2 << 20:
        raise ValueError(ERR)
    return path.read_bytes()


def catalog_hash(raw, translated):
    """Seal both documents in order, separated by a byte forbidden in UTF-8 JSON."""
    return hashlib.sha256(raw + b"\0" + translated).hexdigest()


def unique_fields(pairs):
    fields = dict(pairs)
    if len(fields) != len(pairs):
        raise ValueError("Duplicate JSON field.")
    return fields


def _text(value):
    return isinstance(value, str) and value.strip() and len(value) <= 700


def _document(raw):
    data = json.loads(raw.decode("utf-8"), object_pairs_hook=unique_fields)
    if (
        set(data) != {"schema", "labels", "entries"}
        or data["schema"] != 2
        or set(data["labels"]) != {"included", "matched", "repeated"}
        or not all(_text(label) for label in data["labels"].values())
    ):
        raise ValueError(ERR)
    return data


def _load_catalog(*, sealed):
    try:
        raw = read_catalog(CATALOG)
        translated = read_catalog(SPANISH_CATALOG)
        if sealed and (
            catalog_hash(raw, translated) != CATALOG_SHA256
            or set(ENGINES.values()) != edition.ALLOWED
        ):
            raise ValueError(ERR)
        data = _document(raw)
        es = _document(translated)
        translations = es["entries"]
        if (
            not isinstance(data["entries"], list)
            or not data["entries"]
            or not isinstance(translations, dict)
            or len(translations) != len(data["entries"])
        ):
            raise ValueError(ERR)
        entries = {}
        for e in data["entries"]:
            key = e["id"]
            if (
                not re.fullmatch("[a-z][a-z0-9_]{1,79}", key)
                or key in entries
                or e["scope"] not in ("app", "all", "auto", "mario")
                or e["kind"] not in ("repair", "diagnostic", "improvement")
                or set(e) != {"title", "detail", "test", "kind", "id", "scope", "since"}
                or (
                    e["test"] is not None
                    and not re.fullmatch(
                        r"tests\.test_\w+(?:\.\w+)*", e["test"], re.ASCII
                    )
                )
            ):
                raise ValueError(ERR)
            text = translations[key]
            if not isinstance(text, dict) or set(text) != {"title", "detail"}:
                raise ValueError(ERR)
            for field in ("title", "detail"):
                if not _text(e[field]) or not _text(text[field]):
                    raise ValueError(ERR)
                e[field] = {"en": e[field], "es": text[field]}
            if e["scope"] == "all" and set(e["since"]) != {"mario", "auto"}:
                raise ValueError(ERR)
            for engine in ("mario", "auto") if e["scope"] == "all" else [e["scope"]]:
                version(since(e, engine))
            entries[key] = e
        return entries, {"en": data["labels"], "es": es["labels"]}
    except (
        OSError,
        ValueError,
        TypeError,
        KeyError,
        AttributeError,
        RecursionError,
    ) as exc:
        raise ValueError(ERR) from exc


def load(*, sealed=True):
    """Return bilingual entries keyed by the original, language-independent IDs."""
    entries, _ = _load_catalog(sealed=sealed)
    return entries


def validate_release(*, sealed=True):
    """The installer may not ship unrecorded runtime changes or dangling advice."""
    from . import ports

    entries = load(sealed=sealed)
    engines = {}
    versions = {"app": edition.VERSION}
    for path, spec in ports.engines():
        engine = scope(spec)
        if engine in engines or (sealed and ENGINES.get(engine) != path.name):
            raise ValueError(ERR)
        engines[engine] = path.name
        versions[engine] = spec["release"]
        rules = {}
        for r in spec.get("repairs", []):
            key = r["id"]
            if key in rules:
                raise ValueError(f"Duplicate rule: {key}")
            rules[key] = r["fixed"]
            if sum(bool(r.get(k)) for k in ("dynamic", "format", "branch", "gpu")) != 1:
                raise ValueError(f"Missing or ambiguous recognition rule: {key}")
            if ("gpu" in r or key == "vertex_commands") and not valid_vertex_rule(
                r, engine
            ):
                raise ValueError(f"Unsupported graphics repair: {key}")
            if r.get("format") and not re.fullmatch("0x[0-9A-F]{1,8}", r["format"]):
                raise ValueError(f"Invalid surface format: {key}")
            if "affected" in r and (
                not isinstance(r["affected"], list) or not r["affected"]
            ):
                raise ValueError(f"Expected affected engine releases: {key}")
            if "rpx_sha256" in r and not re.fullmatch("[0-9a-f]{64}", r["rpx_sha256"]):
                raise ValueError(f"Invalid executable binding: {key}")
            # Raw addresses are only meaningful inside one bound executable.
            if r.get("branch") and (
                not re.fullmatch("[0-9A-F]{8}", r.get("lr", ""))
                or not re.fullmatch("[0-9A-F]{8}", r["branch"])
                or engine == "auto"
                and not re.fullmatch("[0-9a-f]{64}", r.get("rpx_sha256", ""))
            ):
                raise ValueError(f"Unscoped address: {key}")
            if r.get("dynamic"):
                symbol = re.fullmatch(r"(\w+)\.(\w+) \(func\)", r["dynamic"], re.ASCII)
                if (
                    not symbol
                    or f"imp_{symbol[1]}_{symbol[2]}" not in spec.get("exports", [])
                    or not (r.get("affected") or key == "erreula_dynamic")
                ):
                    raise ValueError(f"Missing service or affected releases: {key}")
            if r.get("affected") and any(
                version(v) >= version(r["fixed"]) for v in r["affected"]
            ):
                raise ValueError(f"Invalid source versions: {key}")
        described = {
            e["id"]: since(e, engine)
            for e in entries.values()
            if e["kind"] == "repair" and e["scope"] in (engine, "all")
        }
        if rules != described:
            raise ValueError(
                f"Mismatch between {engine} repairs and catalog: {rules} / {described}"
            )
        if not any(
            e["scope"] in (engine, "all") and since(e, engine) == spec["release"]
            for e in entries.values()
        ):
            raise ValueError(
                f"Undocumented runtime revision: {engine} {spec['release']}"
            )
    if set(engines) != {"auto", "mario"} or "game_data" not in entries:
        raise ValueError(ERR)
    for e in entries.values():
        for key in ("mario", "auto") if e["scope"] == "all" else [e["scope"]]:
            if version(since(e, key)) > version(versions[key]):
                raise ValueError(f"Future entry: {e['id']}")
        if e["kind"] == "repair" and not e["test"]:
            raise ValueError(f"Missing regression test: {e['id']}")
    return engines


def snapshot(spec, kit):
    """Describe what actually ships. This does not claim each game hit each fault."""
    engine = scope(spec)
    if ENGINES.get(engine) != kit:
        if kit in edition.ALLOWED:
            raise ValueError(ERR)
        return {}  # Isolated development kits do not inherit production annotations.
    items = load()
    scoped_out = {
        r["id"]
        for r in spec.get("repairs", [])
        if r.get("rpx_sha256") and r["rpx_sha256"] != spec.get("sha256")
    }
    active = [
        k
        for k, e in items.items()
        if (
            e["scope"] in (engine, "all")
            or ("shared_engine" in spec and e["scope"] == "auto" and e["kind"] == "improvement")
        )
        and k not in scoped_out
        and (k != "scene_occlusion" or visibility.applies(spec))
        and version(since(e, engine)) <= version(spec["release"])
    ]
    return {
        "catalog": CATALOG_SHA256,
        "app": edition.VERSION,
        "engine": engine,
        "release": spec["release"],
        "kit": kit,
        "included": active,
        "rules": [
            r["id"]
            for r in spec.get("repairs", [])
            if not r.get("rpx_sha256") or r["rpx_sha256"] == spec.get("sha256")
        ],
    }


def _titles(items, ids, lang):
    if not isinstance(ids, list):
        return []
    return [items[k]["title"][lang] for k in ids if isinstance(k, str) and k in items]


def titles(ids, lang):
    try:
        return _titles(load(), ids, lang)
    except ValueError:
        return []


def describe(record, lang):
    """Only show the snapshot from this build, never today's whole catalog."""
    if not isinstance(record, dict) or not isinstance(record.get("included"), list):
        return []
    try:
        items, labels = _load_catalog(sealed=True)
    except ValueError:
        return []
    result = []
    for key in ("included", "matched", "repeated"):
        names = _titles(items, record.get(key), lang)
        if names:
            result.append(labels[lang][key] + " · " + ", ".join(names))
        elif key == "included":
            return []
    return result
