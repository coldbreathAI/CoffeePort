"""Build a self-contained CoffeePort installer for the current Windows user."""

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[1]
TEMP = Path(tempfile.gettempdir())
VERSION = "0.4.24"
ASSETS = PROJECT / "coffee_assets"
ASSET_FILES = (
    "design.json",
    "lucide/LICENSE.txt",
    "nunito/OFL.txt",
    "brand/CoffeePort-light.svg",
    "brand/CoffeePort-dark.svg",
    *(f"nunito/Nunito-{weight}.ttf" for weight in (600, 700, 800, 900)),
    *(
        f"lucide/{icon}.svg"
        for icon in (
            "arrow-right",
            "check",
            "chevron-down",
            "chevron-left",
            "chevron-right",
            "clock-3",
            "ellipsis",
            "folder-open",
            "folder",
            "hammer",
            "history",
            "layout-grid",
            "list",
            "plus",
            "settings",
            "terminal",
        )
    ),
)
ASSET_FILES_FROZEN = {f"_internal/coffee_assets/{name}" for name in ASSET_FILES}
ENGINE_FILE = re.compile(
    r"_internal/engines/([0-9a-f]{64})/(runtime\.json|[A-Za-z0-9._-]+\.(?:a|o|h|txt))"
)
CSC = (
    Path(os.environ.get("WINDIR", "C:/Windows"))
    / "Microsoft.NET/Framework64/v4.0.30319/csc.exe"
)
REJECTED = {
    ".log",
    ".bak",
    ".ini",
    ".db",
    ".sqlite",
    ".sqlite3",
    ".dmp",
    ".html",
    ".htm",
    ".lnk",
    ".url",
    ".tmp",
    ".pdb",
    ".app",
    ".tik",
    ".h3",
    ".key",
    ".tmd",
    ".wua",
    ".wuhb",
    ".wud",
    ".wux",
    ".wup",
    ".rpx",
    ".rpl",
    ".nro",
    ".szs",
    ".sarc",
    ".iso",
    ".elf",
}
ROOT_FILES = {
    "coffeeport.exe",
    "readme.txt",
    "leeme.txt",
    "terceros.txt",
    "formatos.txt",
    "fuentes.zip",
}
LOCAL_FOLDERS = {
    "logs",
    "proyectos",
    "projects",
    "sesiones",
    "sessions",
    "gamepad",
    "saves",
    "cache",
    "backups",
    "history",
    "__pycache__",
}


def local_data(name):
    p = PurePosixPath(name.replace("\\", "/").casefold())
    return (
        p.suffix in REJECTED
        or p.name in {"game.a", "base.a", "libgamecode.a"}
        or not LOCAL_FOLDERS.isdisjoint(p.parts[:-1])
        or ".." in p.parts
        or p.is_absolute()
        or any(ord(c) < 32 or c in ':*?"<>|' for c in name)
    )


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def check_assets(files):
    """Only UI assets go into the package. Exclude samples, mock-ups and prompts."""
    assets = {k for k in files if k.casefold().startswith("_internal/coffee_assets/")}
    if assets != ASSET_FILES_FROZEN:
        raise ValueError(
            f"Unexpected CoffeePort assets: {sorted(assets ^ ASSET_FILES_FROZEN)}"
        )
    for name in ASSET_FILES:
        original = ASSETS / name
        bundled = files["_internal/coffee_assets/" + name]
        if not original.stat().st_size or sha(bundled) != sha(original):
            raise ValueError(f"CoffeePort resource changed: {name}")
    ico = files.get("_internal/tools/coffeeport.ico")
    if not ico or sha(ico) != sha(PROJECT / "tools/coffeeport.ico"):
        raise ValueError("The application and installer must have the same icon.")


def inventory(source):
    if not (source / "CoffeePort.exe").is_file() or not (source / "_internal").is_dir():
        raise ValueError(f"{source} must contain CoffeePort.exe and _internal")
    files = {}
    seen = {"uninstall.exe"}
    engines = set()
    for path in sorted(source.rglob("*")):
        if path.is_symlink() or getattr(path, "is_junction", lambda: False)():
            raise ValueError(f"Cannot package a link: {path}")
        if path.is_dir():
            continue
        name = path.relative_to(source).as_posix()
        key = name.casefold()
        engine = ENGINE_FILE.fullmatch(name)
        if (
            key in seen
            or not (key in ROOT_FILES or key.startswith("_internal/"))
            or local_data(name)
            or (
                key.startswith("_internal/coffee_assets/")
                and name not in ASSET_FILES_FROZEN
            )
            or (key.startswith("_internal/engines/") and not engine)
            or (
                key.endswith(".json")
                and not engine
                and key
                not in {
                    "_internal/portable/manifest.json",
                    "_internal/vendor/hle.json",
                    "_internal/core/knowledge_catalog.json",
                    "_internal/resources/es/desktop.json",
                    "_internal/resources/es/diagnostics.json",
                    "_internal/resources/es/reports.json",
                    "_internal/resources/es/catalog.json",
                    "_internal/coffee_assets/design.json",
                }
            )
            or (
                key.endswith(".zip")
                and key
                not in {
                    "fuentes.zip",
                    "_internal/base_library.zip",
                }
            )
            or not path.is_file()
        ):
            raise ValueError(f"Unexpected distribution file: {name}")
        if engine:
            fingerprint, filename = engine.groups()
            engines.add(fingerprint)
            if filename == "runtime.json" and sha(path) != fingerprint:
                raise ValueError(f"Engine manifest digest does not match: {name}")
        if key == "fuentes.zip":
            with zipfile.ZipFile(path) as archive:
                for item in archive.namelist():
                    if local_data(item) or item.casefold().endswith(".zip"):
                        raise ValueError(f"Unexpected source archive entry: {item}")
        seen.add(key)
        files[name] = path
    for fingerprint in engines:
        if f"_internal/engines/{fingerprint}/runtime.json" not in files:
            raise ValueError(f"Missing engine manifest: {fingerprint}")
    check_assets(files)
    return files


def manifest(files, target):
    target.write_text(
        "".join(
            f"{sha(path)}\t{path.stat().st_size}\t{name}\n"
            for name, path in files.items()
        ),
        encoding="utf-8",
        newline="\n",
    )


def render_brand(target):
    """Use the supplied vector wordmark without loading Qt in the installer."""
    from PySide6.QtCore import Qt
    from PySide6.QtGui import QImage, QPainter
    from PySide6.QtSvg import QSvgRenderer

    svg = QSvgRenderer(str(ASSETS / "brand/CoffeePort-dark.svg"))
    if not svg.isValid():
        raise ValueError("Invalid CoffeePort wordmark")
    image = QImage(svg.defaultSize() * 3, QImage.Format_ARGB32_Premultiplied)
    image.fill(Qt.transparent)
    with QPainter(image) as painter:
        svg.render(painter)
    if not image.save(str(target), "PNG"):
        raise OSError("Could not export the setup wordmark")


def compile_exe(work, name, index, env, payload=None, *, smoke=False):
    target = work / name
    args = [
        str(CSC),
        "/nologo",
        "/target:winexe",
        "/platform:x64",
        "/optimize+",
        "/checked+",
        "/codepage:65001",
        "/utf8output",
        "/r:System.dll",
        "/r:System.Core.dll",
        "/r:System.Drawing.dll",
        "/r:System.Windows.Forms.dll",
        "/r:System.IO.Compression.dll",
        "/r:System.IO.Compression.FileSystem.dll",
        "/win32manifest:" + str(HERE / "setup.manifest"),
        "/resource:" + str(index) + ",coffeeport.contents",
        "/resource:" + str(work / "wordmark.png") + ",coffee.wordmark",
        "/out:" + str(target),
    ]
    icon = PROJECT / "tools/coffeeport.ico"
    args.append("/win32icon:" + str(icon))
    if payload is None:
        args.append("/define:REMOVE")
    else:
        if smoke:
            args.append("/define:SMOKE")
        digest = work / "BundleHash.cs"
        digest.write_text(
            'internal static class BundleHash { internal const string Value = "'
            + sha(payload)
            + '"; }',
            encoding="ascii",
        )
        args.extend(["/resource:" + str(payload) + ",coffeeport.package", str(digest)])
    args.extend(str(HERE / item) for item in ["Engine.cs", "Shell.cs", "Setup.cs", "FolderPicker.cs"])
    args.append(str(PROJECT / "resources/es/SetupStrings.cs"))
    result = subprocess.run(
        args,
        cwd=work,
        env=env,
        capture_output=True,
        creationflags=subprocess.CREATE_NO_WINDOW,
        check=False,
    )
    info = (result.stdout + result.stderr).decode("utf-8", errors="replace")
    if result.returncode:
        raise RuntimeError(info)
    if info:
        print(info, flush=True)
    return target


def build(source, destination, *, smoke=False):
    source, destination = source.resolve(), destination.resolve()
    if not CSC.is_file():
        raise RuntimeError(f"Windows .NET Framework compiler not found: {CSC}")
    if (
        destination.exists()
        or destination.suffix.lower() != ".exe"
        or destination.is_relative_to(source)
    ):
        raise ValueError("Choose a new .exe path outside the source directory.")
    files = inventory(source)
    TEMP.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=TEMP, prefix="pack-") as temp:
        work = Path(temp)
        env = dict(os.environ, TEMP=temp, TMP=temp)
        print(f"CoffeePort {VERSION} · {len(files)} application files", flush=True)
        render_brand(work / "wordmark.png")
        index = work / "contents"
        manifest(files, index)
        files["Uninstall.exe"] = compile_exe(work, "Uninstall.exe", index, env)
        with index.open("a", encoding="utf-8", newline="\n") as out:
            uninstaller = files["Uninstall.exe"]
            out.write(
                f"{sha(uninstaller)}\t{uninstaller.stat().st_size}\tUninstall.exe\n"
            )
        payload = work / "application.zip"
        with zipfile.ZipFile(payload, "x", zipfile.ZIP_DEFLATED, compresslevel=5) as z:
            for name, path in files.items():
                z.write(path, name)
        print(
            f"CoffeePort {VERSION} · {payload.stat().st_size:,} compressed bytes",
            flush=True,
        )
        exe = compile_exe(work, "CoffeePortSetup.exe", index, env, payload, smoke=smoke)
        # Same extraction and SHA-256 checks as a real install, without touching
        # the user's installed programs, desktop, registry or output folders.
        subprocess.run(
            [str(exe), "--verify"],
            cwd=work,
            env=env,
            check=True,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        destination.parent.mkdir(exist_ok=True, parents=True)
        with destination.open("xb") as dst, exe.open("rb") as src:
            shutil.copyfileobj(src, dst, 1 << 20)
        digest = sha(exe)
        if digest != sha(destination):
            raise OSError("The installer changed during the final copy.")
    print(f"Verified installer · {destination}\nSHA-256 · {digest}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    ns = parser.parse_args()
    build(ns.source, ns.output)
