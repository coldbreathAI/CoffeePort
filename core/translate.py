"""Build a neutral per-RPX PowerPC → C profile. Never load another game's address map."""

import contextlib
import json
import os
import re
import shutil
import sys
from pathlib import Path

from core.locales import spanish

ROOT = Path(__file__).resolve().parents[1]
VENDOR = ROOT / "vendor"
LIMITS = {
    "file": 96 << 20,
    "section": 192 << 20,
    "inflated": 384 << 20,
    "name_bytes": 24 << 20,
    # Local debug symbols are not emitted. Retain the undefined-call marker
    # and keep the aggregate memory limit for names used by the translator.
    "translation_names": True,
    "sections": 4096,
    "symbols": 1250000,
    "relocations": 3000000,
}


def select_imports(rpx):
    """Keep dynamic services in the runtime and emit statically referenced slots."""
    used = set()
    uncertain = set()
    tables = set()
    for _, _, kind, symbol, _ in rpx.relocs:
        if not kind or not getattr(symbol, "ordinal", 1):
            continue
        tables.add(getattr(symbol, "table", 0))
        if not symbol.import_lib:
            continue
        if symbol.type == 3 or getattr(symbol, "anonymous", False) or not symbol.name:
            uncertain.add(symbol.shndx)
        else:
            used.add(id(symbol))
    for section in getattr(rpx, "sections", ()):
        if section.type == 9:  # SHT_REL is not decoded by the RELA translator.
            tables.discard(section.link)
    if not tables:
        return
    for symbol in rpx.symbols:
        if (
            symbol.import_lib
            and getattr(symbol, "table", 0) in tables
            and symbol.shndx not in uncertain
            and id(symbol) not in used
        ):
            symbol.import_lib = None


def seed_startup(program):
    from .rpx import preinit_symbol

    found = 0
    for section in program.rpx.sections:
        if section.type != 0x80000001 or not section.flags & 4 or not section.data:
            continue
        fn = preinit_symbol(section.data, program.entry)
        if not fn:
            continue
        if found or not program.in_text(fn):
            raise ValueError(spanish("diagnostics", "translate.initialization"))
        program.code_refs.setdefault(fn, [])
        found = fn
    return found


def generate(path: Path, dest: Path, title_id: str, expected: str):
    if not re.fullmatch("[0-9A-Fa-f]{16}", title_id):
        raise ValueError(spanish("diagnostics", "translate.invalid_title_id"))
    for key in list(os.environ):
        if key.startswith("WWHD_RECOMP_"):
            del os.environ[key]
    os.environ["WWHD_RECOMP_PLAIN"] = "1"
    sys.path[0:0] = [str(VENDOR / "recomp"), str(VENDOR)]
    import builds
    import fork_passes
    import recomp
    from analyze import Program

    class CheckedProgram(Program):
        def __init__(self, path):
            super().__init__(path, rpx_limits=LIMITS)
            if self.rpx.buffer_sha256 != expected:
                raise ValueError(spanish("diagnostics", "translate.rpx_changed"))
            if self.entry % 4 or not self.in_text(self.entry):
                raise ValueError(spanish("diagnostics", "translate.invalid_entry"))
            self.preinit_user = seed_startup(self)
            select_imports(self.rpx)
            for symbol in self.rpx.symbols:
                if symbol.import_lib and symbol.type != 3:
                    for part in (symbol.import_lib, symbol.name):
                        if not re.fullmatch(r"[-A-Za-z0-9_.$@?]+", part):
                            raise ValueError(
                                spanish("diagnostics", "translate.invalid_module")
                            )

    recomp.Program = CheckedProgram
    builds.hook_files = list
    fork_passes.load_hot_functions = list
    # A local identity map with no patched addresses and no optimization profiles.
    profile = builds.Build(
        {"name": builds.CANONICAL, "title_id": title_id, "rpx_sha256": expected}
    )
    profile.name = "RPX-" + expected[:12]
    dest.mkdir(parents=True, exist_ok=True)
    if any(dest.iterdir()):
        raise RuntimeError(spanish("diagnostics", "translate.directory"))
    with (
        (dest / "generation.log").open("w", encoding="utf-8") as stream,
        contextlib.redirect_stdout(stream),
        contextlib.redirect_stderr(stream),
    ):
        engine = recomp.Recompiler(str(path), build=profile, preserve_registers=True)
        if engine.hooks or engine.sites:
            raise RuntimeError(spanish("diagnostics", "translate.translator"))
        engine.run(str(dest), 36000)
    from . import jump_context

    os_context = any(
        kind == "f" and jump_context.os_load(lib, name)
        for lib, name, kind in engine.imports.values()
    )
    monitor = any(
        kind == "f" and jump_context.os_monitor(lib, name)
        for lib, name, kind in engine.imports.values()
    )
    indirect, wrappers = jump_context.context_routes(engine.p, engine.entries) if os_context else (frozenset(), {})
    adapted = jump_context.adapt(
        dest, jump_context.identify(engine.p), os_context=os_context, monitor=monitor,
        indirect=indirect, wrappers=wrappers,
    )
    for header in ("ppc.h", "guest_addr.h", "recomp_table.h"):
        shutil.copyfile(VENDOR / "include" / header, dest / header)
    info = {
        "sha256": expected,
        "title_id": title_id,
        "functions": len(engine.sorted_entries),
        "files": len(list(dest.glob("*.c"))),
        "unhandled": sum(engine.unhandled.values()),
        "hooks": 0,
        "entry": engine.p.entry,
        **({"preinit_user": engine.p.preinit_user} if engine.p.preinit_user else {}),
        "imports_used": len(engine.used_imports),
        "arm64": False,
        **({"os_continuations": jump_context.OS_CONTINUATIONS} if os_context or monitor else {}),
        **({"jump_units": adapted} if adapted else {}),
    }
    (dest / "translation.json").write_text(json.dumps(info, indent=2), encoding="utf-8")
    return info
