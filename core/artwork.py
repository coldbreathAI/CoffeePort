"""Read-only game previews. Run detect() on a worker, never on the UI thread."""

import io
import json
import os
import re
import struct
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile
import zlib
from dataclasses import dataclass, field
from http.client import HTTPException
from pathlib import Path
from tempfile import NamedTemporaryFile

from PIL import Image

from . import catalog, edition, sd_layout

_PRODUCT = re.compile(r"WUP-[A-Z0-9]-[A-Z0-9]{4}")
_TITLE_ID = re.compile(r"[0-9A-F]{16}")
_ICON = "meta/iconTex.tga"
_TV = "meta/bootTvTex.tga"
_PAD = "meta/bootDrcTex.tga"
_META = "meta/meta.xml"
_APP = "code/app.xml"
_FILES = {_ICON: 2 << 20, _TV: 8 << 20, _PAD: 4 << 20, _META: 4 << 20, _APP: 4 << 20}
_CACHED = ("icon.png", "background.jpg")
_REPORTS = {"manifest.json", "resumen.html", "report.html", "informe.html"}
_CATALOG = "https://search.nintendo-europe.com/"
_MEDIA = re.compile(
    r"https://www\.nintendo\.com/eu/media/images/[\w./%-]+\.(?:jpe?g|png)",
    re.ASCII | re.IGNORECASE,
)
_IO_ERRORS = (
    ValueError,
    OSError,
    RuntimeError,
    EOFError,
    struct.error,
    zipfile.BadZipFile,
    zlib.error,
    HTTPException,
    OverflowError,
)


@dataclass(frozen=True)
class Artwork:
    title: str = ""
    title_id: str = ""
    product_code: str = ""
    icon: bytes = field(default=b"", repr=False)
    background: bytes = field(default=b"", repr=False)
    source: str = ""


def _read(path, limit):
    try:
        if (
            catalog.linked(path.parent)
            or catalog.linked(path)
            or not path.is_file()
            or path.stat().st_size > limit
        ):
            return b""
        with path.open("rb") as stream:
            data = stream.read(limit + 1)
        return data if len(data) <= limit else b""
    except OSError:
        return b""


def _json(raw):
    try:
        data = json.loads(raw)
        return data if isinstance(data, dict) else {}
    except (ValueError, RecursionError):
        return {}


def _zip(stream, cancelled):
    # zipfile normally loads the entire central directory into RAM. Check its
    # declared byte and entry counts first, including the ZIP64 extensions.
    end = zipfile._EndRecData(stream)
    if (
        not end
        or end[zipfile._ECD_ENTRIES_TOTAL] > 100_000
        or end[zipfile._ECD_SIZE] > 12 << 20
    ):
        return {}
    with zipfile.ZipFile(stream) as z:
        by_name = {s.casefold(): s for s in _FILES}
        root = None
        found = {}
        for item in z.infolist():
            if cancelled():
                return {}
            parts = item.filename.replace("\\", "/").split("/")
            name = by_name.get("/".join(parts[-2:]).casefold())
            if not name or ".." in parts or "__MACOSX" in parts:
                continue
            if any(part.casefold() == "content" for part in parts[:-2]):
                continue
            folder = tuple(parts[:-2])
            # A multi-game archive needs individual previews after conversion.
            if (root is not None and root != folder) or name in found:
                return {}
            root = folder
            found[name] = item
        result = {}
        for name, item in found.items():
            limit = _FILES[name]
            if (
                cancelled()
                or item.flag_bits & 1
                or max(item.file_size, item.compress_size) > limit
                or item.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)
            ):
                continue
            try:
                with z.open(item) as src:
                    result[name] = src.read(limit + 1)
            except _IO_ERRORS:
                continue
        return result


def _project_input(folder, manifest):
    """A project may only direct unattended previews to its own data area."""
    relative = _field(manifest.get("data_path"))
    if not relative or Path(relative).anchor or folder.parent.name != "Proyectos":
        return None
    data = folder.parent.parent / "Datos"
    if catalog.linked(data):
        return None
    candidate = (folder / relative).resolve()
    return candidate if candidate.is_relative_to(data.resolve()) else None


def _project_zip(source, manifest, cancelled):
    """A completed project may have its own ZIP even when the input was external."""
    project = source.parent if source.name.casefold() in _REPORTS else source
    port = manifest.get("port")
    if not isinstance(port, dict) or port.get("status") != "ready":
        return {}
    name = Path(_field(port.get("zip"))).name
    if not sd_layout.archive_name(name) or not name.endswith("-completo-privado.zip"):
        return {}
    target = project / "Switch2" / name
    try:
        if (
            catalog.linked(target.parent)
            or catalog.linked(target)
            or not target.is_file()
        ):
            return {}
        with target.open("rb") as stream:
            return _zip(stream, cancelled)
    except _IO_ERRORS:
        return {}


def _inputs(path, cancelled):
    manifest = {}
    if catalog.linked(path):
        return {}, manifest
    if path.name.casefold() in _REPORTS:
        path = path.parent
    if path.is_file():
        if path.parent.name.casefold() in (
            "meta",
            "code",
        ) and path.suffix.casefold() in (".xml", ".tga", ".rpx", ".rpl"):
            path = path.parent.parent
        elif path.name.casefold() in (
            "title.tmd",
            "title.tik",
            "title.cert",
        ) or path.suffix.casefold() in (".app", ".h3"):
            path = path.parent
        else:
            with path.open("rb") as stream:
                head = stream.read(32)
                if head[:4] == b"PK\x03\x04":
                    return _zip(stream, cancelled), manifest
                if head.startswith(b"WUX0"):
                    from .disc import _wux_layout

                    stream.seek(0)
                    _, sector, base, index = _wux_layout(stream)
                    stream.seek(base + sector * index[0])
                    head = stream.read(32)
                if head.startswith(b"WUP-"):
                    manifest["product_code"] = head[:10].decode("ascii", "ignore")
            return {}, manifest
    if (
        path.name.casefold() in ("meta", "code", "content")
        and not (path / "meta").is_dir()
    ):
        path = path.parent
    if catalog.linked(path):
        return {}, manifest
    if not (path / "meta").is_dir():
        manifest = _json(_read(path / "manifest.json", 8 << 20))
        if manifest:
            path = _project_input(path, manifest)
            if not path:
                return {}, manifest
    if catalog.linked(path):
        return {}, manifest
    files = {
        key: _read(path / key, limit)
        for key, limit in _FILES.items()
        if not cancelled()
    }
    if not any(files.values()) and not manifest:
        tmd = _read(path / "title.tmd", 8 << 20)
        if len(tmd) >= 0xB04:
            manifest["title_id"] = tmd[0x18C:0x194].hex()
    return files, manifest


def _field(value):
    return value if isinstance(value, str) else ""


def _metadata(files, manifest, lang):
    parsed = {}
    for key in (_META, _APP):
        if files.get(key):
            try:
                parsed[key] = catalog.parse_xml_bytes(files[key], key)
            except ValueError:
                pass
    meta, app = parsed.get(_META, {}), parsed.get(_APP, {})
    # A moved source may now be a different title. Never attach that art.
    old = _field(manifest.get("title_id")).upper()
    tid = (app.get("title_id") or meta.get("title_id") or old).upper()
    code = (meta.get("product_code") or _field(manifest.get("product_code"))).upper()
    old_code = _field(manifest.get("product_code")).upper()
    if (old and old != tid) or (old_code and old_code != code):
        files.clear()
        return _metadata({}, manifest, lang)
    locales = (lang, "en", "es", "ja")
    keys = [f"{size}name_{locale}" for locale in locales for size in ("long", "short")]
    keys.extend(k for k in meta if k.startswith(("longname_", "shortname_")))
    title = next((meta[k] for k in keys if meta.get(k)), _field(manifest.get("title")))
    return (
        title,
        tid if _TITLE_ID.fullmatch(tid) else "",
        code if _PRODUCT.fullmatch(code) else "",
    )


def _image(raw, icon, *, local=False, cached=False):
    """Bound decoding, normalize TGA orientation and strip arbitrary metadata."""
    if not raw:
        return b""
    try:
        with Image.open(
            io.BytesIO(raw), formats=["TGA"] if local else ["JPEG", "PNG"]
        ) as img:
            width, height = img.size
            if min(img.size) < 1 or max(img.size) > 4096 or width * height > 9_000_000:
                return b""
            bounds = (384, 384) if icon else (1280, 720)
            if cached and width <= bounds[0] and height <= bounds[1]:
                img.load()
                return raw
            pix = img.convert("RGBA" if icon else "RGB")
            if icon and not pix.getchannel("A").getbbox():
                pix.putalpha(255)
            pix.thumbnail(bounds, Image.Resampling.LANCZOS)
            pix.info.clear()
            out = io.BytesIO()
            if icon:
                pix.save(out, "PNG")
            else:
                pix.save(out, "JPEG", quality=92)
            return out.getvalue()
    except (
        *_IO_ERRORS,
        Image.DecompressionBombError,
        SyntaxError,
        LookupError,
        TypeError,
    ):
        return b""


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


def _fetch(url, limit, deadline, cancelled):
    remaining = deadline - time.monotonic()
    if remaining <= 0 or cancelled():
        return b""
    request = urllib.request.Request(
        url, headers={"User-Agent": "CoffeePort (Wii U artwork)"}
    )
    try:
        with urllib.request.build_opener(_NoRedirect).open(
            request, timeout=min(2.5, remaining)
        ) as reply:
            kind = reply.headers.get_content_type()
            if (
                reply.status != 200
                or int(reply.headers.get("Content-Length", 0)) > limit
            ):
                return b""
            if kind not in ("application/json", "image/png", "image/jpeg"):
                return b""
            data = bytearray()
            while (
                len(data) <= limit and not cancelled() and time.monotonic() < deadline
            ):
                chunk = reply.read1(min(65536, limit + 1 - len(data)))
                if not chunk:
                    return bytes(data)
                data.extend(chunk)
    except urllib.error.HTTPError as exc:
        exc.close()
    except _IO_ERRORS:
        pass
    return b""


def _art_url(url):
    return (
        len(url) <= 1024
        and _MEDIA.fullmatch(url)
        and ".." not in url
        and "%" not in url.replace("%20", "")
    )


def _lookup(code, lang, deadline, cancelled):
    # Nintendo's public EU catalog keys titles by product code. Never submit
    # game contents, user-supplied names, paths, or device identifiers.
    game = code[-4:]
    terms = [game]
    if game[-1] in ("E", "J"):
        terms.append(game[:3] + "P")
    query = urllib.parse.urlencode(
        {
            "q": "product_code_txt:(" + " OR ".join("WUP?" + s for s in terms) + ")",
            "fq": "type:GAME",
            "wt": "json",
            "rows": 4,
            "fl": "title,product_code_txt,image_url_sq_s,image_url_tm_s,image_url,image_url_h2x1_s",
        }
    )
    response = _json(
        _fetch(_CATALOG + lang + "/select?" + query, 65536, deadline, cancelled)
    ).get("response")
    if not isinstance(response, dict) or not isinstance(response.get("docs"), list):
        return None
    for term in terms:
        matches = []
        for doc in response["docs"]:
            codes = doc.get("product_code_txt") if isinstance(doc, dict) else None
            if isinstance(codes, list) and any(
                re.fullmatch("WUP[A-Z0-9]" + term, _field(k).strip()) for k in codes
            ):
                matches.append(doc)
        if len(matches) == 1:
            return matches[0]
        if len(matches) > 1:
            break
    return {}


def _store(path, data):
    try:
        if catalog.linked(path.parent) or catalog.linked(path):
            return
        path.parent.mkdir(parents=True, exist_ok=True)
        with NamedTemporaryFile(dir=path.parent, delete_on_close=False) as pending:
            pending.write(data)
            pending.close()
            os.replace(pending.name, path)
    except OSError:
        pass


def _cached_art(folder, images, sources, *, save=False):
    for idx, name in enumerate(_CACHED):
        path = folder / name
        if images[idx]:
            if save and _read(path, 4 << 20) != images[idx]:
                _store(path, images[idx])
        else:
            data = _image(_read(path, 4 << 20), idx == 0, cached=True)
            if data:
                images[idx] = data
                sources.add("cache")


def _download(cache, code, lang, title, images, sources, online, cancelled):
    budget = time.monotonic() + 7.5
    folder = cache / (code + "-" + lang)
    _cached_art(folder, images, sources)
    record = folder / "catalog.json"
    previous = _json(_read(record, 65536))
    if previous:
        title = title or _field(previous.get("title"))
    if all(images) or not online or cancelled():
        return title
    if previous and time.time() - record.stat().st_mtime < 24 * 3600:
        item = previous
    else:
        item = _lookup(code, lang, budget, cancelled)
        if item is None or cancelled():
            return title
        item["checked"] = True
        _store(record, json.dumps(item).encode("utf-8"))
    title = title or _field(item.get("title"))
    for idx, keys in enumerate(
        (("image_url_sq_s", "image_url_tm_s", "image_url"), ("image_url_h2x1_s",))
    ):
        for key in keys:
            if images[idx] or cancelled():
                break
            url = _field(item.get(key))
            if not _art_url(url):
                continue
            if idx == 1 and "_image500w." in url:
                urls = (url.replace("_image500w.", "."), url)
            else:
                urls = (url,)
            for link in urls:
                image = _image(_fetch(link, 4 << 20, budget, cancelled), idx == 0)
                if image and not cancelled():
                    sources.add("online")
                    images[idx] = image
                    _store(folder / _CACHED[idx], image)
                    break
    return title


def _local_images(files):
    return [
        _image(files.get(_ICON), True, local=True),
        _image(files.get(_TV), False, local=True)
        or _image(files.get(_PAD), False, local=True),
    ]


def detect(source, lang="en", online=True, cancelled=lambda: False, *, cache=None):
    """Read the selected title only. Return empty fields if no preview is available.

    icon and background are encoded PNG and JPEG bytes, ready for QPixmap.loadFromData.
    Multi-game containers and other formats are read via their prepared manifests.
    """
    if not source or cancelled():
        return Artwork()
    lang = "es" if lang == "es" else "en"
    try:
        files, manifest = _inputs(Path(source), cancelled)
        title, tid, code = _metadata(files, manifest, lang)
    except _IO_ERRORS:
        return Artwork()
    if cancelled():
        return Artwork()
    images = _local_images(files)
    sources = {"local"} if any(images) else set()
    root = edition.DATA / "artwork" if cache is None else Path(cache)
    try:
        if not catalog.linked(root) and not cancelled():
            if tid and tid != "0" * 16:
                local = root / f"local-{tid}-{code}"
                _cached_art(local, images, sources, save=not manifest)
                if manifest and not files and not all(images) and not cancelled():
                    packed = _project_zip(Path(source), manifest, cancelled)
                    if packed:
                        title, _, _ = _metadata(packed, manifest, lang)
                        for idx, data in enumerate(_local_images(packed)):
                            if data and not images[idx]:
                                images[idx] = data
                                sources.add("local")
                                _store(local / _CACHED[idx], data)
            if code and code[-4:] not in ("ABCD", "XXXX", "0000") and not all(images):
                title = _download(
                    root,
                    code,
                    lang,
                    title,
                    images,
                    sources,
                    online,
                    cancelled,
                )
    except _IO_ERRORS:
        pass
    if cancelled():
        return Artwork()
    title = " ".join(title.split())[:256]
    return Artwork(
        title,
        tid,
        code,
        *images,
        "mixed" if len(sources) > 1 else next(iter(sources), ""),
    )
