"""Bind a verified local runtime to the guest ABI. No executable recipes in input data."""

import re

from core.locales import spanish

from . import sd_layout

# Initialised by main.cpp and by zeroed data slots in the RPX loader.
_DATA = {
    "MEMAllocFromDefaultHeap",
    "MEMAllocFromDefaultHeapEx",
    "MEMFreeToDefaultHeap",
    "__gh_FOPEN_MAX",
    "environ",
    "__atexit_cleanup",
    "__cpp_exception_cleanup_ptr",
    "__cpp_exception_init_ptr",
    "__stdio_cleanup",
    "_iob",
}


def required(module):
    functions, unknown_data = set(), set()
    for library, names in module.get("imports", {}).items():
        lib = library.removesuffix(".rpl")
        data = set(module.get("data_imports", {}).get(library, []))
        for name in names:
            if name in data:
                if lib != "coreinit" or name not in _DATA:
                    unknown_data.add(f"data_{lib}_{name}")
            else:
                functions.add(f"imp_{lib}_{name}")
    return functions, unknown_data


# Names are scoped to a system library. A same-named export in another
# library (including a different audio ABI) is not a substitute.
_SYSTEM = frozenset(
    [
        "coreinit",
        "dmae",
        "erreula",
        "gx2",
        "h264",
        "mic",
        "nlibcurl",
        "nn_ac",
        "nn_acp",
        "nn_act",
        "nn_aoc",
        "nn_boss",
        "nn_fp",
        "nn_ndm",
        "nn_olv",
        "nn_save",
        "nsysnet",
        "padscore",
        "proc_ui",
        "snd_core",
        "snd_user",
        "swkbd",
        "sysapp",
        "vpad",
        "vpadbase",
        "zlib125",
    ]
)
_MODULE = re.compile(r"([a-zA-Z0-9_]+)(?:\.([rR][pP][lL]))?\Z")
_IDENTIFIER = re.compile(r"[a-zA-Z0-9_]+\Z")


def resolve_imports(spec, module):
    """Plan a link against actual exports, before translating any game code.

    Keep both spellings: the PPC translator emits the original case and
    removes only a literal .rpl. Only a known library can be case-folded.
    The symbol itself, including any C++ signature, must match exactly.
    """
    exports = set(spec["exports"])
    resolved, aliases, blocked = set(), {}, set()
    for library, names in module.get("imports", {}).items():
        raw = library.removesuffix(".rpl")
        parsed = _MODULE.fullmatch(library)
        lib = parsed[1].lower() if parsed else ""
        data = set(module.get("data_imports", {}).get(library, []))
        for name in names:
            if name in data:
                if raw != "coreinit" or name not in _DATA:
                    blocked.add(f"data_{raw}_{name}")
                continue
            original = f"imp_{raw}_{name}"
            if not parsed or not _IDENTIFIER.fullmatch(name):
                blocked.add(original)
                continue
            if original in exports:
                resolved.add(original)
                continue
            canonical = f"imp_{lib}_{name}"
            emitted = original.replace(".", "_")
            if (
                lib not in _SYSTEM
                or canonical not in exports
                or emitted in exports
                or aliases.get(emitted, canonical) != canonical
            ):
                blocked.add(original)
                continue
            aliases[emitted] = canonical
            resolved.add(canonical)
    return resolved, dict(sorted(aliases.items())), sorted(blocked)


def alias_flags(spec):
    """Only permit module case and the translator's literal RPL suffix."""
    exports = set(spec["exports"])
    flags = []
    for alias, target in spec.get("import_aliases", {}).items():
        if (
            target not in exports
            or alias in exports
            or not _IDENTIFIER.fullmatch(alias)
            or not _IDENTIFIER.fullmatch(target)
            or not any(
                target.startswith(prefix := f"imp_{lib}_")
                and re.fullmatch(
                    rf"imp_(?i:{lib}(?:_rpl)?)_" + re.escape(target[len(prefix) :]),
                    alias,
                    re.ASCII,
                )
                for lib in _SYSTEM
            )
        ):
            raise ValueError(spanish("diagnostics", "automatic.invalid_name"))
        flags.append(f"-Wl,--defsym,{alias}={target}")
    return flags


def missing(spec, module):
    return resolve_imports(spec, module)[2]


def guest_libraries(spec, data, module):
    """Only substitute a known system library when its full ABI is registered."""
    dynamic = set(spec.get("dynamic_exports", ())) & set(spec.get("exports", ()))
    loaded = set(module.get("dynamic_modules", ()))
    pending = []
    for candidate in data.get("modules", ()):
        name = candidate.get("name", "")
        if not name.lower().endswith(".rpl"):
            continue
        lib = name[:-4].lower()
        exports = candidate.get("function_exports")
        if (
            lib in {"erreula", "swkbd"}
            and lib in loaded
            and exports
            and all(f"imp_{lib}_{fn}" in dynamic for fn in exports)
        ):
            continue
        pending.append(name)
    return pending


def bind(spec, data, module):
    if data.get("kind") != "base" or not module:
        return None
    tid, v, sha, rpx = (
        data.get("title_id"),
        data.get("version"),
        module.get("sha256"),
        module.get("name"),
    )
    if not (
        isinstance(tid, str)
        and re.fullmatch(r"[0-9A-F]{16}", tid)
        and type(v) is int
        and 0 <= v <= 0xFFFFFFFF
        and isinstance(sha, str)
        and re.fullmatch("[0-9a-f]{64}", sha)
        and isinstance(rpx, str)
        and re.fullmatch(r'[^/\\\x00-\x1f:*?"<>|]{1,200}\.rpx', rpx, re.IGNORECASE)
        and module.get("architecture") == "PowerPC 32-bit big-endian"
    ):
        return None
    if guest_libraries(spec, data, module):
        return None  # Additional guest modules require relocation and execution.
    functions, aliases, unknown = resolve_imports(spec, module)
    if unknown:
        return None
    if not any(n.startswith("imp_gx2_GX2") for n in functions):
        return None
    name = f"Wii U {tid} v{v}"
    title = " ".join(str(data.get("title", "")).split())
    title = "".join(c for c in title if c.isprintable())[:100]
    if not title:
        title = "Game " + tid
    # Avoid exceeding nacptool's title buffer even with non-Latin characters.
    title = title.encode("utf-8")[:248].decode("utf-8", errors="ignore")
    region = str(data.get("region", ""))
    mask = int(region, 16) & 0x77 if re.fullmatch("[0-9A-Fa-f]{1,8}", region) else 0
    return dict(
        spec,
        title_id=tid,
        version=v,
        sha256=sha,
        rpx=rpx,
        region=mask or 4,
        controller=(
            int("imp_vpad_VPADRead" in functions)
            | (
                2
                if any(
                    f in functions
                    for f in (
                        "imp_padscore_WPADRead",
                        "imp_padscore_KPADReadEx",
                        "imp_padscore_KPADRead",
                    )
                )
                else 0
            )
        ),
        title=title,
        name=name,
        log_profile=name,
        folder=tid,
        functions=data.get("translation", {}).get("functions"),
        imports=len(required(module)[0]),
        import_aliases=aliases,
        required_files=["meta/iconTex.tga", "code/" + rpx],
    )


def source(spec):
    """Emit byte arrays only. No filename can turn into a compiler directive."""
    parts = []
    for symbol, value in (
        ("rpx_name", spec["rpx"]),
        ("base_path", "sdmc:/" + sd_layout.prefix(spec).rstrip("/")),
        ("edition", spec["log_profile"]),
    ):
        payload = ",".join(str(b) for b in value.encode("utf-8") + b"\0")
        parts.append(f"const char nexo_{symbol}[]={{" + payload + "};")
    parts.append(f"const unsigned nexo_region={int(spec['region'])}u;")
    parts.append(
        f"const unsigned nexo_code_end={int(spec.get('code_end', 0x04000000))}u;"
    )
    parts.append(f"const unsigned nexo_controller={int(spec.get('controller', 1))}u;")
    title_number = int(spec["title_id"], 16)
    parts.append(f"const unsigned long long nexo_title_id={title_number}ULL;")
    return "\n".join(parts) + "\n"
