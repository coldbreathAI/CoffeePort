"""Freeze CoffeePort for Windows. Pass --installer for a verified setup EXE."""

import argparse
import json
import os
import shutil
import subprocess
import sys
from hashlib import sha256
from importlib.metadata import distribution
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CANDIDATE = ROOT / "local/candidateCoffee"
sys.path.insert(0, str(ROOT))


def check_dynamic_services(spec):
    """Keep implicitly loaded services independent of one game's static link map."""
    if spec.get("type") != "automatic":
        return
    declarations = json.loads((ROOT / "vendor/hle.json").read_text("utf-8"))
    required = {f"imp_{lib}_{name}" for lib, name in declarations}
    if not required.issubset(spec.get("exports", ())):
        raise ValueError("The automatic engine lacks declared services.")
    for lib in ("erreula", "swkbd"):
        symbols = {name for name in required if name.startswith(f"imp_{lib}_")}
        obj = f"hle_{lib}.o"
        if (
            not symbols
            or not symbols.issubset(spec.get("dynamic_exports", ()))
            or obj not in spec["files"]
            or spec["link"].count("@KIT@/" + obj) != 1
        ):
            raise ValueError(f"The automatic engine is missing dynamic service {lib}.")


def stage_guides(dist):
    """Keep installed filenames compatible with setup and the desktop help button."""
    resources = ROOT / "resources"
    for language, filename in (("en", "README.txt"), ("es", "LEEME.txt")):
        shutil.copyfile(resources / language / "desktop.txt", dist / filename)
    shutil.copyfile(resources / "THIRD_PARTY_NOTICES.txt", dist / "TERCEROS.txt")
    guides = [
        (resources / language / "formats.txt").read_text("utf-8")
        for language in ("en", "es")
    ]
    (dist / "FORMATOS.txt").write_text("\n".join(guides), encoding="utf-8")


def create_icon():
    """Render the same symbol at each Windows DPI from the local SVG."""
    from tools.brand import ico_bytes

    (ROOT / "tools/coffeeport.ico").write_bytes(ico_bytes())


def version_file(version):
    """Use CoffeePort in Explorer, process properties and crash reports."""
    numbers = tuple(map(int, version.split("."))) + (0,)
    out = CANDIDATE / "version.txt"
    out.write_text(
        f"""VSVersionInfo(
    ffi=FixedFileInfo(filevers={numbers!r}, prodvers={numbers!r},
        mask=63, flags=0, OS=0x40004, fileType=1, subtype=0, date=(0, 0)),
    kids=[
        StringFileInfo([StringTable('040904B0', [
            StringStruct('FileDescription', 'CoffeePort'),
            StringStruct('ProductName', 'CoffeePort'),
            StringStruct('FileVersion', '{version}'),
            StringStruct('ProductVersion', '{version}'),
            StringStruct('InternalName', 'CoffeePort'),
            StringStruct('OriginalFilename', 'CoffeePort.exe'),
        ])]),
        VarFileInfo([VarStruct('Translation', [1033, 1200])])
    ]
)""",
        encoding="utf-8",
    )
    return out


def main():
    os.chdir(ROOT)
    from tools.setup.build import ASSET_FILES, VERSION, build, inventory

    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--icon-only", action="store_true")
    mode.add_argument("--installer", action="store_true")
    options = parser.parse_args()
    destination = CANDIDATE / f"CoffeePort-Setup-{VERSION}.exe"
    if options.installer and destination.exists():
        raise FileExistsError(destination)
    create_icon()
    if options.icon_only:
        return
    from core import knowledge
    from core.edition import VERSION as app_version
    from tools import learn

    if VERSION != app_version:
        raise ValueError("The setup and application versions differ.")
    learn.process()
    learn.run_tests(knowledge.load())
    CANDIDATE.mkdir(parents=True, exist_ok=True)
    args = [
        sys.executable,
        "-m",
        "PyInstaller",
        "--noconfirm",
        "--onedir",
        "--windowed",
        "--noupx",
        "--log-level",
        "WARN",
        "--name",
        "CoffeePort",
        "--icon",
        str(ROOT / "tools/coffeeport.ico"),
        "--version-file",
        str(version_file(VERSION)),
        "--distpath",
        str(CANDIDATE / "dist"),
        "--workpath",
        str(CANDIDATE / "build"),
        "--specpath",
        str(CANDIDATE),
        "--paths",
        str(ROOT / "vendor"),
        "--paths",
        str(ROOT / "vendor/recomp"),
        "--hidden-import",
        "Crypto.Cipher.AES",
        "--hidden-import",
        "zstandard",
        "--hidden-import",
        "wudextract",
    ]
    for src, dst in [
        *(
            (f"coffee_assets/{name}", (Path("coffee_assets") / name).parent.as_posix())
            for name in ASSET_FILES
        ),
        ("core/knowledge_catalog.json", "core"),
        *(
            (f"resources/es/{name}.json", "resources/es")
            for name in ("catalog", "desktop", "diagnostics", "reports")
        ),
        ("tools/coffeeport.ico", "tools"),
        ("tools/build_a64.py", "tools"),
        ("tools/cdecrypt", "tools/cdecrypt"),
        ("tools/7zip", "tools/7zip"),
        ("tools/shaders", "tools/shaders"),
        ("vendor/include", "vendor/include"),
        ("vendor/hle.json", "vendor"),
        ("vendor/LICENSE", "vendor"),
        ("vendor/recomp/*.py", "vendor/recomp"),
        ("vendor/*.py", "vendor"),
    ]:
        args += ["--add-data", str(ROOT / src) + ";" + dst]
    # PyInstaller reports the script basename in startup error dialogs.
    entrypoint = CANDIDATE / "CoffeePort.py"
    shutil.copyfile(ROOT / "nexo.py", entrypoint)
    subprocess.run(args + ["--paths", str(ROOT), str(entrypoint)], check=True)
    dist = CANDIDATE / "dist/CoffeePort"
    from core import ports

    for folder, spec in ports.engines():
        ports.verify_kit(folder, spec)
        check_dynamic_services(spec)
        out = dist / "_internal/engines" / folder.name
        out.mkdir(parents=True)
        for name in ("runtime.json", *spec["files"]):
            shutil.copyfile(folder / name, out / name)
    sdk = ROOT / "local/portable"
    bundle = dist / "_internal/portable"
    index = json.loads((sdk / "manifest.json").read_text("utf-8"))
    for name, checksum in index["files"].items():
        src = sdk / name
        if (
            not src.resolve().is_relative_to(sdk.resolve())
            or sha256(src.read_bytes()).hexdigest() != checksum
        ):
            raise ValueError(f"Invalid build tool: {name}")
        dst = bundle / name
        dst.parent.mkdir(exist_ok=True, parents=True)
        if name == "licenses/README.txt":
            body = (
                src.read_text("utf-8")
                .replace("Nexo", "CoffeePort")
                .replace("Private build, Windows", "Windows")
                .replace("the bundled runtime", "the built-in engine")
                .replace("this private kit", "the bundled tools")
            )
            dst.write_text(body, encoding="utf-8")
            index["files"][name] = sha256(dst.read_bytes()).hexdigest()
        else:
            shutil.copyfile(src, dst)
    (bundle / "manifest.json").write_text(json.dumps(index, indent=2), encoding="utf-8")

    stage_guides(dist)
    licenses = dist / "_internal/licenses"
    licenses.mkdir(exist_ok=True)
    artwork = licenses / "artwork"
    artwork.mkdir()
    for source in (
        ROOT / "resources/artwork/NOTICE.txt",
        ROOT / "resources/artwork/COPYING",
        ROOT / "coffee_assets/brand/CoffeePort.svg",
    ):
        target = artwork / source.name
        shutil.copyfile(source, target)
        if not source.stat().st_size or target.read_bytes() != source.read_bytes():
            raise ValueError(f"Missing or changed artwork file: {source.name}")
    for package in (
        "zstandard",
        "pycryptodome",
        "pyinstaller",
        "PySide6-Essentials",
        "shiboken6",
        "Pillow",
    ):
        pkg = distribution(package)
        for item in pkg.files:
            if "licenses" in item.parts:
                target = (
                    licenses
                    / package
                    / Path(*item.parts[item.parts.index("licenses") + 1 :])
                )
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(pkg.locate_file(item), target)
    shutil.copyfile(Path(sys.base_prefix) / "LICENSE.txt", licenses / "Python.txt")
    for path in (Path(sys.base_prefix) / "tcl").glob("*/license.terms"):
        shutil.copyfile(path, licenses / (path.parent.name + ".txt"))
    if options.installer:
        from tools.release import audit

        audit(dist, ())
        build(dist, destination)
    else:
        inventory(dist)
        print(dist)


if __name__ == "__main__":
    main()
