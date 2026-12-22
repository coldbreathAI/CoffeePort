"""Plan Cafe service bindings from the verified engine, independent of title."""

import re
from dataclasses import dataclass


@dataclass
class Plan:
    resolved: set[str]
    aliases: dict[str, str]
    blocked: list[str]
    providers: dict[str, str]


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
        "avm",
        "camera",
        "coreinit",
        "nfc",
        "nsysuhs",
        "ntag",
        "sndcore2",
        "snduser2",
        "tve",
        "dmae",
        "erreula",
        "gx2",
        "h264",
        "mic",
        "lzma920",
        "nlibcurl",
        "nn_ac",
        "nn_acp",
        "nn_act",
        "nn_aoc",
        "nn_boss",
        "nn_fp",
        "nn_dlp",
        "nn_uds",
        "nn_nfp",
        "nn_sl",
        "nn_spm",
        "nn_ndm",
        "nn_nets2",
        "nn_olv",
        "nn_save",
        "nn_ccr",
        "nn_cmpt",
        "nn_hpad",
        "nn_pdm",
        "nn_temp",
        "nsysccr",
        "nsyshid",
        "nsyskbd",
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


def plan(spec, module):
    """Plan a link against actual exports, before translating any game code.

    Keep both spellings: the PPC translator emits the original case and
    removes only a literal .rpl. Only a known library can be case-folded.
    The symbol itself, including any C++ signature, must match exactly.
    """
    exports = set(spec["exports"])
    resolved, aliases, blocked = set(), {}, set()
    owners = {}
    providers = spec.get("service_providers", {})
    adapted = {}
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
            emitted = original.replace(".", "_")
            # Linker spellings flatten underscores. Two distinct (module,
            # symbol) pairs must never share the same import slot.
            if owners.setdefault(emitted, (lib, name)) != (lib, name):
                blocked.add(original)
                continue
            canonical = f"imp_{lib}_{name}"
            if providers and lib not in _SYSTEM:
                blocked.add(original)
                continue
            if original in exports:
                resolved.add(original)
                if original in providers:
                    adapted[original] = providers[original]
                continue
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
            # Only a strong, registered export can supply an adapter.
            if canonical in providers:
                adapted[canonical] = providers[canonical]
    return Plan(
        resolved,
        dict(sorted(aliases.items())),
        sorted(blocked),
        dict(sorted(adapted.items())),
    )
