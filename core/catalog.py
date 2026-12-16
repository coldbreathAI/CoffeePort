"""Identificación por contenido, recorridos de bibliotecas y metadatos de Cafe."""

import os
import re
import tarfile
import xml.etree.ElementTree as ET
from pathlib import Path

from .rpx import compare_hle, inspect_rpx
from .volumes import RAW_EXTENSIONS, identify, part_candidate

_EXTS = tuple("." + ext for ext in (*RAW_EXTENSIONS, "rar", "rpx", "rpl"))
_WUP_METADATA = ("title.tmd", "title.tik", "title.cert")
_WUP_DATA = (".app", ".h3")
_XML_DIR = {"app.xml": "code", "cos.xml": "code", "meta.xml": "meta"}
INPUT_PATTERNS = (
    *("*" + ext for ext in _EXTS),
    *_WUP_METADATA,
    *("*" + ext for ext in _WUP_DATA),
    *_XML_DIR,
    "*.0",
    "*.1",
    "*.0?",
    "*.0??",
    "*.z??",
    "*.r??",
    "*.wua.*",
    "*.wuhb.*",
    "*.wud.*",
    "*.wux.*",
    "*.7z.*",
    "*.zip.*",
)
_KINDS = {
    "00050000": "base",
    "0005000E": "update",
    "0005000C": "dlc",
    "00050002": "demo",
}


def linked(path):
    return path.is_symlink() or getattr(path, "is_junction", lambda: False)()


def ordered(root):
    return sorted(root.iterdir(), key=lambda x: x.name.casefold())


def _tar_header(head):
    if len(head) != 512:
        return False
    if head[257:263] in (b"ustar\0", b"ustar "):
        return True
    # V7 has no magic. Require a real header, including the checksum, to
    # avoid mistaking arbitrary binary files for a TAR stream.
    if head[0] and head[257:263] == bytes(6) and head[148:156].strip(b"\0 ").isdigit():
        try:
            tarfile.TarInfo.frombuf(head, "utf-8", "surrogateescape")
        except tarfile.HeaderError:
            return False
        return True
    return False


def _lzma_header(head, suffix):
    # The .lzma format has no magic. Check lc/lp/pb, the dictionary and
    # the range decoder's first byte. Only infer it on unrelated extensions
    # with the usual properties and the streaming length marker.
    if len(head) < 18 or head[0] >= 225 or head[13] != 0:
        return False
    if head[0] % 9 + (head[0] // 9) % 5 > 4:
        return False
    dictionary = int.from_bytes(head[1:5], "little")
    if not (4096 <= dictionary <= 256 << 20):
        return False
    if dictionary not in (
        1 << (dictionary.bit_length() - 1),
        3 << (dictionary.bit_length() - 2),
    ):
        return False
    return suffix in (".lzma", ".tlz") or (
        head[0] == 0x5D and head[5:13] == b"\xff" * 8
    )


def _sniff(parts):
    path = parts.name
    if parts.spanned_zip:
        return "ZIP"
    with parts.open() as f:
        head = f.read(512)
        if head.startswith(b"WUHB"):
            if len(head) < 80 or int.from_bytes(head[4:8], "big") != 80:
                raise ValueError(f"{path.name} tiene una cabecera WUHB no válida.")
            return "WUHB"
        f.seek(0, 2)
        n = f.tell()
        if n >= 144:
            f.seek(-8, 2)
            if f.read() == bytes.fromhex("61bf3a01169f52d6"):
                return "WUA"
        if head[:4] == b"WUX0":
            return "WUX"
        if n >= 65540:
            f.seek(65536)
            if f.read(4) == bytes.fromhex("cc549eb9"):
                return "WUD"
    if head.startswith((b"PK\x03\x04", b"PK\x05\x06")):
        return "ZIP"
    if head.startswith(b"7z\xbc\xaf\x27\x1c"):
        return "7z"
    if head.startswith(b"Rar!\x1a\x07"):
        return "RAR"
    if head.startswith(b"\x1f\x8b\x08"):
        return "GZip"
    if head.startswith(b"BZh") and b"1" <= head[3:4] <= b"9":
        return "BZip2"
    if head.startswith(b"\xfd7zXZ\x00"):
        return "XZ"
    if head.startswith(b"\x28\xb5\x2f\xfd"):
        return "Zstandard"
    if head.startswith(b"\x7fELF\x01\x02"):
        return "RPL" if path.suffix.lower() == ".rpl" else "RPX"
    if _tar_header(head):
        return "TAR"
    if _lzma_header(head, path.suffix.casefold()):
        return "LZMA"
    raise ValueError(
        f"{parts.primary.name} no es un contenedor reconocido. Comprueba que la copia esté completa. También puedes abrir la carpeta code/content/meta."
    )


def sniff(path):
    return _sniff(identify(path))


def _title_root(root):
    """Avoid hiding an entire library because two generic folders exist."""
    code = root / "code"
    has_code = code.is_dir() and not linked(code)
    if has_code and any(
        p.suffix.casefold() == ".rpx" and p.is_file() and not linked(p)
        for p in code.iterdir()
    ):
        return True
    content = root / "content"
    if not content.is_dir() or linked(content):
        return False
    for name, folder in _XML_DIR.items():
        file = root / folder / name
        if not linked(file.parent) and file.is_file() and not linked(file):
            return True
    return False


def _wup_component(path):
    return path.name.casefold() in _WUP_METADATA or path.suffix.casefold() in _WUP_DATA


def _game_module(path):
    if (
        path.suffix.casefold() not in (".rpx", ".rpl")
        or path.parent.name.casefold() != "code"
    ):
        return False
    root = path.parent.parent
    if linked(path.parent) or not (root / "content").is_dir():
        return False
    if path.suffix.casefold() == ".rpl":
        return True
    rpx = [
        p
        for p in path.parent.iterdir()
        if p.suffix.casefold() == ".rpx" and p.is_file() and not linked(p)
    ]
    return (
        len(rpx) == 1
        or (_main_module(root, rpx) or "").casefold() == path.name.casefold()
    )


def _component(path):
    if _wup_component(path):
        return "WUP", path.parent
    xml_folder = _XML_DIR.get(path.name.casefold())
    if xml_folder == path.parent.name.casefold() or _game_module(path):
        return "Carpeta", path.parent.parent
    return None


def _title_subfolder(path):
    return path.name.casefold() in ("code", "content", "meta") and _title_root(
        path.parent
    )


def grouped_selection(jobs, cancelled=lambda: False):
    """Coalesce drag-and-drop selections on the worker, never on the GUI thread."""
    seen = set()
    components = {}
    for src, mode, game in jobs:
        if cancelled():
            return
        if not isinstance(src, Path) or mode not in (
            "port",
            "prepare",
            "arm64",
            "c",
            "wud",
            "rebuild",
        ):
            yield src, mode, game
            continue
        if (src, mode, game) in seen:
            continue
        try:
            root = None
            if not linked(src):
                if src.is_file():
                    if part_candidate(src.name):
                        seen.update((part, mode, game) for part in identify(src).parts)
                    elif component := _component(src):
                        if component not in components:
                            kind, folder = component
                            valid = (
                                (folder / "title.tmd").is_file()
                                and (folder / "title.tik").is_file()
                                if kind == "WUP"
                                else _title_root(folder)
                            )
                            # A lone .app or XML file should never hide the
                            # user's separate selection of an entire library.
                            components[component] = folder if valid else component
                        root = components[component]
                elif src.is_dir():
                    root = src.parent if _title_subfolder(src) else src
            if root is not None:
                if (root, mode, game) in seen:
                    continue
                seen.add((root, mode, game))
        except (OSError, ValueError):
            # Keep invalid selections so the normal task can explain the issue.
            pass
        # A standalone module or single-volume image has no group root.
        seen.add((src, mode, game))
        yield src, mode, game


def discover(path, ignore=None, strict=True, warn=lambda msg: None):
    """Stop at a title root so that its in-game ZIPs do not become new inputs."""
    if not path.exists():
        raise ValueError(f"No se encuentra {path}.")
    if linked(path) or ignore == path:
        return
    if path.is_file():
        if component := _component(path):
            yield component
        else:
            try:
                parts = identify(path)
                kind = _sniff(parts)
            except (OSError, ValueError) as exc:
                if strict:
                    raise
                warn(str(exc))
                return
            yield kind, parts.primary
        return
    if strict and _title_subfolder(path):
        yield "Carpeta", path.parent
        return
    entries = ordered(path)
    names = {f.name.lower() for f in entries if f.is_file() and not linked(f)}
    folders = {f.name.lower() for f in entries if f.is_dir() and not linked(f)}
    if (
        "title.tmd" in names
        and ("title.tik" in names or any(n.endswith(".app") for n in names))
    ) or (
        any(re.fullmatch(r"[a-f0-9]{8}\.app", n) for n in names)
        and "title.tik" in names
    ):
        yield "WUP", path
        return
    if ("code" in folders or "meta" in folders) and _title_root(path):
        yield "Carpeta", path
        return
    seen = set()
    for f in entries:
        name = f.name.lower()
        if (
            f in seen
            or linked(f)
            or f == ignore
            or name.startswith(".")
            or name == "__macosx"
        ):
            continue
        if f.is_dir():
            try:
                yield from discover(f, ignore, False, warn)
            except OSError as exc:
                warn(str(exc))
        elif f.suffix.lower() in _EXTS or part_candidate(name) or not f.suffix:
            try:
                parts = identify(f)
                seen.update(parts.parts)
                yield _sniff(parts), parts.primary
            except (OSError, ValueError) as exc:
                if f.suffix.lower() not in ("", ".bin", ".img", ".rom"):
                    warn(str(exc))


def parse_xml(path):
    if not path.exists():
        return {}
    if linked(path) or not path.is_file():
        raise ValueError(f"{path.name} no es un archivo normal.")
    if path.stat().st_size > 4 * 1024**2:
        raise ValueError(f"{path.name} es demasiado grande.")
    return parse_xml_bytes(path.read_bytes(), path.name)


def parse_xml_bytes(raw, name):
    """Use the same bounded metadata parser for local files and archive previews."""
    if len(raw) > 4 * 1024**2:
        raise ValueError(f"{name} es demasiado grande.")
    try:
        # Trim padding only after decoding wide characters. A byte-level
        # rstrip would remove the last half of the UTF-16LE closing bracket.
        if raw.startswith((b"\xff\xfe", b"\xfe\xff", b"<\x00", b"\x00<")):
            codec = (
                "utf-16-le" if raw.startswith((b"\xff\xfe", b"<\x00")) else "utf-16-be"
            )
            if len(raw) % 2 and raw.endswith(b"\0"):
                raw = raw[:-1]
            xml = raw.decode(codec).lstrip("\ufeff").rstrip("\0")
            check = xml.upper()
        else:
            xml = raw.rstrip(b"\0")
            check = xml.decode("latin-1").upper()
        if "\0" in check or "<!DOCTYPE" in check or "<!ENTITY" in check:
            raise ValueError(
                f"El XML de {name} contiene declaraciones no admitidas."
            )
        tree = ET.fromstring(xml)
    except (ET.ParseError, UnicodeError, LookupError) as exc:
        raise ValueError(f"No se pudo interpretar {name}.") from exc
    fields = {}
    for f in tree:
        tag = f.tag.split("}")[-1]
        if tag in fields and tag in ("title_id", "title_version", "argstr"):
            raise ValueError(f"{name} contiene más de un campo {tag}.")
        text = f.text or ""
        fields[tag] = text.strip() if tag == "argstr" else " ".join(text.split())
    return fields


def _main_module(root, rpx_files):
    """Pick only a unique, already inspected file named by Cafe's launch metadata."""
    if len(rpx_files) < 2:
        return None
    try:
        args = parse_xml(root / "code/cos.xml").get("argstr", "")
    except ValueError:
        return None
    normalized = args.replace("\\", "/")
    match = re.match(r"""^(?:"([^"]+)"|'([^']+)'|([^'"\s]+))(?:\s|$)""", normalized)
    if not match:
        return None
    target = next(value for value in match.groups() if value).casefold()
    for prefix in ("/vol/code/", "/code/", "./code/", "code/"):
        if target.startswith(prefix):
            target = target[len(prefix) :]
            break
    target = target.removeprefix("./")
    possible = [p.name for p in rpx_files if p.name.casefold() == target]
    return possible[0] if len(possible) == 1 else None


def inventory(root):
    if root.is_file():
        return [root]
    files = []
    for parent, folders, names in os.walk(
        root, onerror=lambda e: (_ for _ in ()).throw(e)
    ):
        base = Path(parent)
        for name in folders + names:
            if linked(base / name):
                raise ValueError(f"Se encontró un enlace en la entrada. Revisa {name}.")
        files.extend(base / name for name in names)
    return sorted(files, key=lambda x: str(x).casefold())


def inspect(root, fmt):
    files = inventory(root)
    single = root.is_file()
    homebrew = not single and (
        "WUHB" in fmt.split(" → ")
        or (
            (root / "code/root.rpx").is_file()
            and (root / "meta/meta.ini").is_file()
            and not (root / "code/app.xml").exists()
            and not (root / "meta/meta.xml").exists()
        )
    )
    app = {} if single or homebrew else parse_xml(root / "code/app.xml")
    meta = {} if single or homebrew else parse_xml(root / "meta/meta.xml")
    ids = {x["title_id"].upper() for x in (app, meta) if x.get("title_id")}
    title_id = app.get("title_id", "").upper() or meta.get("title_id", "").upper()
    if title_id and not re.fullmatch("[0-9A-F]{16}", title_id):
        raise ValueError("Identificador de título incorrecto.")
    kind = "module" if single else _KINDS.get(title_id[:8], "unknown")
    try:
        app_ver = int(app["title_version"], 16) if app.get("title_version") else None
        meta_ver = int(meta["title_version"]) if meta.get("title_version") else None
    except ValueError as exc:
        raise ValueError(
            "El campo title_version del juego no tiene un número válido."
        ) from exc
    ver = app_ver if app_ver is not None else meta_ver
    if len(ids) > 1:
        # A patch can retain the base title ID in meta.xml. Require corroborating
        # metadata so a mixed folder can never be classified as a runnable base.
        patch_pair = (
            kind == "update"
            and app.get("app_type", "").upper() == "0800001B"
            and meta["title_id"].upper() == "00050000" + title_id[8:]
            and re.fullmatch("[0-9A-Fa-f]{8}", app.get("group_id", ""))
            and app["group_id"].upper() == meta.get("group_id", "").upper()
            and app_ver is not None
            and 0 < app_ver == meta_ver
        )
        if not patch_pair:
            raise ValueError(
                "Los identificadores de app.xml y meta.xml no coinciden. Comprueba la carpeta."
            )
    title = next(
        (
            meta[k]
            for k in (
                "longname_es",
                "longname_en",
                "shortname_es",
                "shortname_en",
                "longname_ja",
                *sorted(k for k in meta if k.startswith(("longname_", "shortname_"))),
            )
            if meta.get(k)
        ),
        None,
    )
    warn = []
    if app_ver is not None and meta_ver is not None and app_ver != meta_ver:
        warn.append(
            "Las versiones de app.xml y meta.xml no coinciden. Verifica si hay archivos de una actualización mezclados con la base."
        )
        ver = None
    if homebrew:
        from . import wuhb

        kind = "homebrew"
        title = wuhb.title(root)
        warn.append(
            "WUHB de Wii U. El análisis de esta aplicación homebrew no genera un NRO para Switch 2."
        )
    if single:
        mods = [root]
        warn.append("Módulo suelto. Faltan los datos de la carpeta de juego.")
    else:
        mods = [
            p
            for p in files
            if p.parent == root / "code" and p.suffix.lower() in (".rpx", ".rpl")
        ]
        if not homebrew and not (root / "content").is_dir():
            warn.append("Falta la carpeta content.")
        if not homebrew and not meta:
            warn.append("No se ha encontrado meta.xml.")
        if not any(p.suffix.lower() == ".rpx" for p in mods) and kind not in (
            "update",
            "dlc",
        ):
            raise ValueError("La carpeta no contiene un RPX de juego reconocible.")
        if kind in ("update", "dlc"):
            warn.append(
                "Este contenido complementario queda separado. Necesita el juego base correspondiente."
            )
    modules = []
    mods.sort(key=lambda p: (p.suffix.lower() != ".rpx", p.name.casefold()))
    for mod in mods:
        m = inspect_rpx(mod)
        m["name"] = mod.name
        m["hle"] = compare_hle(m)
        modules.append(m)
    main = (
        "root.rpx"
        if homebrew
        else _main_module(root, [p for p in mods if p.suffix.lower() == ".rpx"])
    )
    return {
        "main_module": main,
        "title": title
        or meta.get("product_code")
        or (Path(main).stem if main else None)
        or (mods[0].stem if mods else title_id or root.name),
        "title_id": title_id,
        "version": ver,
        "product_code": meta.get("product_code", ""),
        "kind": kind,
        "region": meta.get("region", ""),
        "format": fmt,
        "files": len(files),
        "bytes": sum(p.stat().st_size for p in files),
        "warnings": warn,
        "modules": modules,
    }
