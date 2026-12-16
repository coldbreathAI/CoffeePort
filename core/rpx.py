"""Inspección estática de ejecutables y bibliotecas de Wii U, sin ejecutarlos."""

import hashlib
import itertools
import os
import re
import struct
import zlib
from pathlib import Path
from typing import BinaryIO, NamedTuple


class RPXError(ValueError):
    """Formato de RPX/RPL no reconocido, incompleto o fuera de los límites."""


_ELF = struct.Struct(">16sHHIIIIIHHHHHH")
_SH = struct.Struct(">10I")
_SYM = struct.Struct(">IIIBBH")
_RELA = struct.Struct(">IIi")
_SHT_RELA = 4
_SHT_REL = 9
_SYMTAB, _STRTAB, _NOBITS, _DYNSYM = 2, 3, 8, 11
_ZLIB = 0x08000000
_MIB = 1024 * 1024
_MAX_FILE = 512 * _MIB
_MAX_EXPANDED = 1024 * _MIB
_MAX_TABLES = 64 * _MIB
_MAX_SYMBOLS = 1_000_000
_MAX_RELOCATIONS = 3_000_000
_MAX_NAMES = 8 * _MIB


class _Section(NamedTuple):
    name: int
    kind: int
    flags: int
    addr: int
    offset: int
    size: int
    link: int
    info: int
    align: int
    entsize: int


def _read(stream: BinaryIO, size: int) -> bytes:
    data = stream.read(size)
    if len(data) != size:
        raise RPXError("Archivo RPX/RPL truncado.")
    return data


def _headers(stream: BinaryIO, size: int) -> tuple[int, list[_Section], int]:
    if size > _MAX_FILE:
        raise RPXError("El archivo RPX/RPL supera el límite de 512 MiB.")
    (
        ident,
        kind,
        machine,
        version,
        entry,
        _,
        offset,
        _,
        header_size,
        _,
        _,
        stride,
        count,
        names,
    ) = _ELF.unpack(_read(stream, _ELF.size))
    if (
        ident[:7] != b"\x7fELF\x01\x02\x01"
        or machine != 20
        or version != 1
        or header_size != _ELF.size
    ):
        raise RPXError("Se esperaba un ELF PowerPC de 32 bits en orden big-endian.")
    if kind != 0xFE01 and not (kind in (2, 3) and ident[7:9] == b"\xca\xfe"):
        raise RPXError("El ELF no tiene el formato de un módulo de Wii U.")
    if (
        stride != _SH.size
        or not 1 < count <= 4096
        or not 0 < names < count
        or offset < header_size
        or offset + count * stride > size
    ):
        raise RPXError("Tabla de secciones RPX/RPL inválida o truncada.")
    stream.seek(offset)
    sections = [_Section(*_SH.unpack(_read(stream, stride))) for _ in range(count)]
    if sections[0].kind != 0 or sections[names].kind != _STRTAB:
        raise RPXError("Cabecera de sección o índice de nombres inválido.")
    ranges = [(0, header_size), (offset, offset + count * stride)]
    for section in sections:
        if section.kind == _NOBITS or not section.size:
            continue
        end = section.offset + section.size
        if end > size:
            raise RPXError("Una sección del RPX/RPL queda fuera del archivo.")
        ranges.append((section.offset, end))
    ranges.sort()
    if any(right > start for (_, right), (start, _) in itertools.pairwise(ranges)):
        raise RPXError("Hay secciones superpuestas en el RPX/RPL.")
    return entry, sections, names


def _inflate(stream: BinaryIO, packed: int, expected: int, keep: bool) -> bytes:
    """Valida también el código comprimido, sin conservarlo entero en memoria."""
    inflater = zlib.decompressobj()
    result = bytearray()
    remaining = expected
    try:
        while packed:
            block = _read(stream, min(_MIB, packed))
            packed -= len(block)
            while block:
                chunk = inflater.decompress(block, min(remaining + 1, _MIB))
                remaining -= len(chunk)
                if remaining < 0 or inflater.unused_data:
                    raise RPXError("Sección zlib con datos sobrantes.")
                if keep:
                    result.extend(chunk)
                block = inflater.unconsumed_tail
    except zlib.error as exc:
        raise RPXError("Sección zlib dañada en el RPX/RPL.") from exc
    if remaining or not inflater.eof:
        raise RPXError("La longitud de la sección zlib no coincide con la declarada.")
    return bytes(result)


def _tables(stream: BinaryIO, sections: list[_Section]) -> dict[int, bytes]:
    tables = {}
    expanded = retained = symbols = relocations = 0
    for index, section in enumerate(sections):
        if section.kind == _NOBITS:
            # .bss ocupa memoria al cargar el juego, pero no bytes en disco.
            continue
        compressed = section.flags & _ZLIB
        keep = section.kind in (_SYMTAB, _DYNSYM, _STRTAB)
        size = section.size
        stream.seek(section.offset)
        if compressed:
            if size < 4:
                raise RPXError("Cabecera zlib incompleta.")
            size = int.from_bytes(_read(stream, 4), "big")
        expanded += size
        retained += size if keep else 0
        if expanded > _MAX_EXPANDED or retained > _MAX_TABLES:
            raise RPXError("El contenido descomprimido excede el límite de análisis.")
        if section.kind in (_SYMTAB, _DYNSYM):
            if section.entsize not in (0, _SYM.size) or size % _SYM.size:
                raise RPXError("Longitud incorrecta de la tabla de símbolos.")
            if section.link >= len(sections) or sections[section.link].kind != _STRTAB:
                raise RPXError("La tabla de símbolos no apunta a una tabla de cadenas.")
            symbols += size // _SYM.size
            if symbols > _MAX_SYMBOLS:
                raise RPXError("Demasiados símbolos en el RPX/RPL.")
        if section.kind == _SHT_RELA:
            if section.entsize not in (0, _RELA.size) or size % _RELA.size:
                raise RPXError("Longitud incorrecta de la tabla de reubicaciones.")
            if (
                section.link >= len(sections)
                or sections[section.link].kind not in (_SYMTAB, _DYNSYM)
                or section.info >= len(sections)
            ):
                raise RPXError("Índices incorrectos en la tabla de reubicaciones.")
            relocations += size // _RELA.size
            if relocations > _MAX_RELOCATIONS:
                raise RPXError("Demasiadas reubicaciones en el RPX/RPL.")
            # Separate cap. Don't consume the string/symbol table allowance.
            keep = True
        if compressed:
            raw = _inflate(stream, section.size - 4, size, keep)
        elif keep:
            raw = _read(stream, size)
        if keep:
            tables[index] = raw
    return tables


def _name(table: bytes, offset: int) -> str:
    end = table.find(b"\0", offset, offset + 4097)
    if end == -1:
        raise RPXError(
            "Nombre fuera de la tabla de cadenas, demasiado largo o sin terminador."
        )
    return table[offset:end].decode("utf-8", errors="replace")


def _references(sections, tables, libraries):
    """Cafe linkers sometimes leave every SDK export in the import sections."""
    used = {}
    whole_sections = set()
    uncertain = set()
    for index, section in enumerate(sections):
        if section.kind == _SHT_REL:
            # The translator uses RELA. Never infer absence from a partial map.
            uncertain.add(section.link)
        if section.kind != _SHT_RELA:
            continue
        syms = tables[section.link]
        count = len(syms) // _SYM.size
        marked = used.get(section.link)
        for _, info, _ in _RELA.iter_unpack(tables[index]):
            symbol = info >> 8
            if symbol >= count:
                raise RPXError("Una reubicación apunta a un símbolo inexistente.")
            if not symbol or not (info & 0xFF):
                continue  # STN_UNDEF or R_PPC_NONE.
            if marked is None:
                marked = used[section.link] = bytearray(count)
            if marked[symbol]:
                continue
            marked[symbol] = 1
            name, _, _, flags, _, target = _SYM.unpack_from(syms, symbol * _SYM.size)
            if target in libraries and (not name or flags & 0xF == 3):
                # Section + addend. Do not lose a slot whose identity is indirect.
                whole_sections.add(target)
    for index in uncertain:
        used.pop(index, None)
    return used, whole_sections


def _imports(
    sections: list[_Section], tables: dict[int, bytes], names: int, *, inventory=False
) -> dict:
    libraries = {}
    imports: dict[str, set[str]] = {}
    data: dict[str, set[str]] = {}
    for index, section in enumerate(sections):
        name = _name(tables[names], section.name)
        if name.startswith((".fimport_", ".dimport_")):
            library = name.split("_", 1)[1]
            if not library or len(library) > 256:
                raise RPXError("Nombre inválido de biblioteca importada.")
            libraries[index] = (library, name[1] == "d")
            imports.setdefault(library, set())
    used, whole_sections = _references(sections, tables, libraries)
    declared = set()
    evidence = {}
    budget = _MAX_NAMES
    for index, section in enumerate(sections):
        if section.kind not in (_SYMTAB, _DYNSYM):
            continue
        strings = tables[section.link]
        marked = used.get(index)
        for ordinal, (offset, _, _, info, _, target) in enumerate(
            _SYM.iter_unpack(tables[index])
        ):
            if len(sections) <= target < 0xFF00:
                raise RPXError("Un símbolo apunta a una sección inexistente.")
            if target not in libraries or not offset or info & 0xF == 3:
                continue  # STT_SECTION y los símbolos anónimos no son importaciones.
            library, is_data = libraries[target]
            symbol = _name(strings, offset)
            budget -= len(symbol) + 1
            if budget < 0:
                raise RPXError("Se ha superado el límite de nombres importados.")
            if symbol:
                declared.add((library, symbol))
                if inventory:
                    key = (library, symbol, "data" if is_data else "function")
                    if marked is not None and marked[ordinal]:
                        evidence[key] = "relocation"
                    elif target in whole_sections or marked is None:
                        if evidence.get(key) != "relocation":
                            evidence[key] = (
                                "section" if target in whole_sections else "uncertain"
                            )
                    else:
                        evidence.setdefault(key, "declaration")
                if (
                    marked is not None
                    and not marked[ordinal]
                    and target not in whole_sections
                ):
                    continue
                imports[library].add(symbol)
                if is_data:
                    data.setdefault(library, set()).add(symbol)
    count = sum(map(len, imports.values()))
    return {
        "imports": {
            lib: sorted(imports[lib])
            for lib in sorted(imports)
            if imports[lib] or not used
        },
        "import_count": count,
        **(
            {
                "import_evidence": [
                    (*key, level) for key, level in sorted(evidence.items())
                ]
            }
            if inventory
            else {}
        ),
        **({"declared_import_count": len(declared)} if len(declared) != count else {}),
        "data_imports": {lib: sorted(data[lib]) for lib in sorted(data)},
    }


def _named_modules(stream, sections, imports):
    """Find literal module references. They may be optional, so never block on a string."""
    if not any(
        "OSDynLoad_FindExport" in names
        for lib, names in imports.items()
        if lib.removesuffix(".rpl") == "coreinit"
    ):
        return []
    budget = 32 * _MIB
    names = set()
    pattern = re.compile(
        rb"(?<![A-Za-z0-9_])([A-Za-z0-9_]{2,64})\.rpl\x00", re.IGNORECASE
    )
    for section in sections:
        # Inspect ordinary allocated data, never debug tables or instructions.
        if (
            section.kind != 1
            or section.flags & 6 != 2
            or not section.size
            or not 0x02000000 <= section.addr < 0x50000000
        ):
            continue
        stream.seek(section.offset)
        packed = section.flags & _ZLIB
        size = int.from_bytes(_read(stream, 4), "big") if packed else section.size
        if size > budget:
            continue
        budget -= size
        data = (
            _inflate(stream, section.size - 4, size, True)
            if packed
            else _read(stream, size)
        )
        for match in pattern.finditer(data):
            names.add(match[1].decode("ascii"))
            if len(names) >= 64:
                return sorted(names)
    return sorted(names)


def _function_exports(stream, sections, names):
    """Return a complete Cafe function ABI or decline automatic substitution."""
    found = []
    for section in sections:
        if section.kind != 0x80000001:
            continue
        if _name(names, section.name) != ".fexports" or found:
            return []  # Data exports and ambiguous tables need a real RPL loader.
        stream.seek(section.offset)
        if section.flags & _ZLIB:
            size = int.from_bytes(_read(stream, 4), "big")
            if size > 1 << 20:
                return []
            raw = _inflate(stream, section.size - 4, size, True)
        else:
            if section.size > 1 << 20:
                return []
            raw = _read(stream, section.size)
        count = int.from_bytes(raw[:4], "big")
        first = 8 + 8 * count
        if not 0 < count <= 4096 or first > len(raw):
            return []
        for i in range(count):
            off = struct.unpack_from(">I", raw, 12 + i * 8)[0]
            if not first <= off < len(raw):
                return []
            symbol = _name(raw, off)
            if not re.fullmatch(r"[a-zA-Z0-9_]{1,512}", symbol):
                return []
            found.append(symbol)
    return sorted(found) if len(set(found)) == len(found) else []


def preinit_symbol(raw: bytes, entry: int) -> int:
    """An RPX may export a startup function without a direct caller or relocation."""
    if len(raw) < 8 or len(raw) > 16 * _MIB:
        raise RPXError("Tamaño incorrecto de la tabla de funciones exportadas.")
    count = int.from_bytes(raw[:4], "big")
    names = 8 + 8 * count
    if names > len(raw):
        raise RPXError("Tabla de funciones exportadas incompleta.")
    result = 0
    for i in range(count):
        address, offset = struct.unpack_from(">II", raw, 8 + 8 * i)
        if offset & 0x80000000:
            continue
        if not names <= offset < len(raw):
            raise RPXError("Nombre fuera de la tabla de exportaciones.")
        if raw.startswith(b"__preinit_user\0", offset):
            if (
                result
                or address == entry
                or address & 3
                or not 0x02000000 <= address < 0x10000000
            ):
                raise RPXError("Entrada de inicialización no válida o duplicada.")
            result = address
    return result


def _preinit(stream, sections, entry):
    result = 0
    for section in sections:
        if section.kind != 0x80000001 or not section.flags & 4 or not section.size:
            continue
        stream.seek(section.offset)
        size = section.size
        compressed = section.flags & _ZLIB
        if compressed:
            size = int.from_bytes(_read(stream, 4), "big")
        if not size:
            continue
        if size > 16 * _MIB:
            raise RPXError(
                "La tabla de funciones exportadas supera el límite de análisis."
            )
        raw = (
            _inflate(stream, section.size - 4, size, True)
            if compressed
            else _read(stream, size)
        )
        found = preinit_symbol(raw, entry)
        if result and found:
            raise RPXError("Inicialización duplicada en el ejecutable.")
        result = result or found
    return result


def translated_startup(code: Path, address: int) -> bool:
    """A trusted legacy translation can be reused if it already emitted this export."""
    if not address:
        return True
    marker = (f"{{0x{address:08X}u, f_{address:08X}}}").encode("ascii")
    try:
        with (code / "table.c").open("rb") as stream:
            return any(line.lstrip().startswith(marker) for line in stream)
    except FileNotFoundError:
        return False


def inspect_rpx(path: Path, *, inventory=False) -> dict:
    """Devuelve metadatos serializables. La huella identifica los bytes originales."""
    with Path(path).open("rb") as stream:
        before = os.fstat(stream.fileno())
        entry, sections, names = _headers(stream, before.st_size)
        tables = _tables(stream, sections)
        imports = _imports(sections, tables, names, inventory=inventory)
        exports = (
            _function_exports(stream, sections, tables[names])
            if Path(path).suffix.lower() == ".rpl"
            else []
        )
        del tables
        startup = (
            _preinit(stream, sections, entry)
            if Path(path).suffix.lower() == ".rpx"
            else 0
        )
        named = _named_modules(stream, sections, imports["imports"])
        stream.seek(0)
        digest = hashlib.sha256()
        for offset in range(0, before.st_size, _MIB):
            digest.update(_read(stream, min(_MIB, before.st_size - offset)))
        after = os.fstat(stream.fileno())
        if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
            raise RPXError("El archivo cambió durante el análisis.")
    return {
        "sha256": digest.hexdigest(),
        "size": before.st_size,
        "architecture": "PowerPC 32-bit big-endian",
        "entry": entry,
        "section_count": len(sections),
        "compressed_sections": sum(bool(s.flags & _ZLIB) for s in sections),
        **({"function_exports": exports} if exports else {}),
        **({"preinit_user": startup} if startup else {}),
        **({"dynamic_modules": named} if named else {}),
        **imports,
    }


_HLE = re.compile(r"^[ \t]*HLE\(\s*(\w+)\s*,\s*(\w+)\s*\)\s*\{", re.MULTILINE)
_ALIAS = re.compile(
    r"^[ \t]*#define\s+(\w+)\((\w+)\)\s+HLE\(\s*(\w+)\s*,\s*\2\s*\)", re.MULTILINE
)


def reference(runtime_src: Path) -> set:
    """Busca macros declaradas en el código fuente local de referencia de OunceWakerHD."""
    root = Path(runtime_src)
    declarations = set()
    for folder in (root, root / "hle", root / "gx2"):
        for source in folder.glob("*.cpp"):
            code = source.read_text(encoding="utf-8", errors="replace")
            code = re.sub(r"/\*.*?\*/|//[^\n]*", " ", code, flags=re.DOTALL)
            declarations.update(_HLE.findall(code))
            for macro, _, library in _ALIAS.findall(code):
                pattern = rf"^[ \t]*{re.escape(macro)}\(\s*(\w+)\s*\)\s*\{{"
                declarations.update(
                    (library, name) for name in re.findall(pattern, code, re.MULTILINE)
                )
    if not declarations:
        raise RPXError(
            "No se encontraron declaraciones HLE en el directorio de referencia."
        )
    return declarations


def compare_hle(report: dict, runtime_src: Path | None = None) -> dict:
    exports = None
    if runtime_src:
        declarations = reference(runtime_src)
    else:
        # Compare with the pinned automatic engine that will actually be linked.
        # The source macro inventory omits many generated and indirect services.
        from .ports import engines

        exports = next(
            (
                set(spec["exports"])
                for _, spec in engines(strict=False)
                if spec.get("type") == "automatic" and "exports" in spec
            ),
            None,
        )
        if exports is None:
            import json

            path = Path(__file__).resolve().parents[1] / "vendor/hle.json"
            declarations = {
                tuple(pair) for pair in json.loads(path.read_text(encoding="utf-8"))
            }
    data = report.get("data_imports", {})
    unmatched = {}
    if exports is not None:
        from .automatic import resolve_imports

        blocked = set(resolve_imports({"exports": exports}, report)[2])
    count = 0
    for library, symbols in report["imports"].items():
        functions = set(symbols).difference(data.get(library, []))
        count += len(functions)
        # Match the spelling used by the recompiler's imp_name for Cafe modules.
        lib = library.removesuffix(".rpl")
        if exports is not None:
            missing = sorted(fn for fn in functions if f"imp_{lib}_{fn}" in blocked)
        else:
            missing = sorted(fn for fn in functions if (lib, fn) not in declarations)
        if missing:
            unmatched[library] = missing
    missing_count = sum(map(len, unmatched.values()))
    return {
        "function_count": count,
        "matched_count": count - missing_count,
        "unmatched_count": missing_count,
        "unmatched": unmatched,
        "data_imports": data,
        "note": (
            "La comparación usa los símbolos del motor automático incluido. "
            if exports is not None
            else "La comparación usa las declaraciones de referencia. "
        )
        + "Las coincidencias no garantizan que el juego funcione.",
    }
