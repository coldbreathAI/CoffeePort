"""Verified ARM64 linking and SD packages for the local Windows builder."""

import concurrent.futures
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path, PurePosixPath

from core.locales import spanish

from . import (
    automatic,
    codegen,
    engine_verify,
    identity,
    knowledge,
    memory,
    portable,
    sd_layout,
)
from .build import CREATE, ROOT, digest, read, store
from .catalog import linked
from .delivery import zip_digest
from .edition import ALLOWED, DATA
from .presentation import ZipMeter

KITS = ROOT / ("engines" if getattr(sys, "frozen", False) else "local/engines")
CFLAGS = codegen.CFLAGS


def checkpoint(cancelled):
    if cancelled():
        raise InterruptedError(spanish("diagnostics", "ports.cancelled"))


def _shared(folder, spec):
    """Resolve the pinned sibling. Profiles can only add their own hook object."""
    runtime = spec["shared_engine"]
    if runtime not in ALLOWED or runtime == folder.name:
        raise ValueError(spanish("diagnostics", "ports.damaged_engine"))
    base = folder.parent / runtime
    common = engine_verify.validate(base, ALLOWED)
    if (
        common.get("type") != "automatic"
        or common["hooks"]
        or common["release"] != spec["release"]
        or set(spec["files"]) != {"nexo_profile.o", "nexo_csv.h", "LEEME.txt", "ACTUALIZAR.txt"}
        or not spec["hooks"]
    ):
        raise ValueError(spanish("diagnostics", "ports.damaged_engine"))
    return base, common


def _compose(folder, profile):
    _, common = _shared(folder, profile)
    if profile["link"] != ["@KIT@/nexo_profile.o"]:
        raise ValueError(spanish("diagnostics", "ports.damaged_engine"))
    flags = [x.replace("@KIT@", "@RUNTIME@") for x in common["link"]]
    flags.insert(flags.index("automatic.o"), profile["link"][0])
    return dict(
        profile,
        link=flags,
        exports=common["exports"],
        dynamic_exports=common["dynamic_exports"],
        service_providers=common["service_providers"],
        layouts=common["layouts"],
    )


def uses_runtime(spec):
    return spec.get("type") == "automatic" or "shared_engine" in spec


def engines(root=None, *, strict=True):
    """Only use components shipped with this build, regardless of earlier user preferences."""
    for fingerprint in sorted(ALLOWED):
        folder = (root or KITS) / fingerprint
        try:
            spec = engine_verify.validate(folder, ALLOWED)
            yield folder, _compose(folder, spec) if "shared_engine" in spec else spec
        except (ValueError, OSError) as exc:
            if strict:
                raise ValueError(
                    spanish("diagnostics", "ports.invalid_engine")
                ) from exc


def find_profile(data, module, root=None):
    """Use only the builder's profiles. Never run a script provided by an input."""
    if data["kind"] != "base" or not module:
        return None
    fallback = None
    for folder, spec in engines(root):
        if spec.get("type") == "automatic":
            fallback = folder, spec
            continue
        if (
            spec.get("format") == 1
            and spec["title_id"] == data["title_id"]
            and spec["sha256"] == module["sha256"]
            and spec["version"] == data["version"]
            and spec["rpx"] == module["name"]
        ):
            if not re.fullmatch(r"[a-zA-Z0-9_-]+", spec["folder"]) or not re.fullmatch(
                r"\d+\.\d+\.\d+", spec["release"]
            ):
                raise ValueError(spanish("diagnostics", "ports.damaged_engine"))
            if "shared_engine" in spec:
                bound = automatic.bind(spec, data, module)
                if not bound:
                    return None
                # Preserve the verified source count, scan unit, log identity,
                # required resources and SD folder from the exact profile.
                spec = dict(
                    spec,
                    controller=bound["controller"],
                    region=bound["region"],
                    import_aliases=bound["import_aliases"],
                    adapted_services=bound["adapted_services"],
                )
            return folder, spec
    if fallback and (candidate := automatic.bind(fallback[1], data, module)):
        return fallback[0], candidate
    return None


def unavailable(module):
    """Match the automatic engine selected by find_profile, never a project kit."""
    fallback = None
    for _, spec in engines():
        if spec.get("type") == "automatic":
            fallback = spec
    return automatic.missing(fallback, module) if fallback else []


def diagnose(dest, data, module, error=None):
    """Conserve the partial work and inventory when a title lacks a complete runtime."""
    arm = dest / "Codigo/arm64.json"
    tr = data.get("translation", {})
    pending = read(arm).get("pending", []) if tr.get("arm64") and arm.is_file() else []
    libraries = {
        lib.removesuffix(".rpl").casefold()
        for m in data["modules"]
        for lib in m.get("imports", {})
    }
    components = {
        "video": ["gx2", "gsh2"],
        "gamepad": ["vpad", "vpadbase"],
        "controllers": ["padscore"],
        "audio": ["sndcore2", "sndcore", "snduser2", "snduser", "snd_core", "snd_user"],
        "movies": ["h264", "avm"],
        "microphone": ["mic"],
        "accounts": ["nn_act", "nn_fp"],
        "avatars": ["nn_ffl", "nn_ffl_data"],
        "network": ["nsysnet", "nn_ac", "nlibcurl", "nn_olv"],
        "saves": ["nn_save"],
    }
    detected = {
        k: sorted(libraries.intersection(v))
        for k, v in components.items()
        if libraries.intersection(v)
    }
    result = {
        "title_id": data["title_id"],
        "edition": data["version"],
        "rpx_sha256": module["sha256"] if module else None,
        "modules": [m["name"] for m in data["modules"]],
        "executable": {
            "format": 1,
            "title_id": data["title_id"],
            "version": data["version"],
            "sha256": module["sha256"],
            "rpx": module["name"],
        }
        if module
        else None,
        "stage": "arm64" if tr.get("arm64") else "c" if tr else "inventory",
        "functions": tr.get("functions"),
        "unhandled": tr.get("unhandled"),
        "detected_import_groups": detected,
        "imports_to_review": {
            m["name"]: m.get("hle", {}).get("unmatched", {}) for m in data["modules"]
        },
        "unresolved_in_static_library": pending,
        "requires": [
            spanish("diagnostics", "ports.runtime"),
            spanish("diagnostics", "ports.integration"),
            spanish("diagnostics", "ports.console_test"),
        ],
    }
    from .report import UNSUPPORTED_MESSAGE

    message = UNSUPPORTED_MESSAGE
    issue = "unsupported_edition"
    result["import_comparison"] = {
        "system_calls_in_arm64": sum(s.startswith("imp_") for s in pending),
        "unmatched_by_name": sum(
            len(apis)
            for libs in result["imports_to_review"].values()
            for apis in libs.values()
        ),
    }
    if data["kind"] in ("update", "dlc"):
        message = spanish("diagnostics", "ports.content")
        result["requires"] = [spanish("diagnostics", "ports.base_game")]
        issue = "base_required"
    elif not module:
        issue = "ambiguous_entry"
        message = spanish("diagnostics", "ports.missing_input")
    elif data["kind"] == "module":
        issue = "module_only"
        message = spanish("diagnostics", "ports.requirements")
    missing = []
    dependencies = []
    if data["kind"] == "base" and module and error is None:
        for _, spec in engines(strict=False):
            if spec.get("type") == "automatic":
                dependencies = automatic.guest_libraries(spec, data, module)
                if dependencies:
                    result["guest_libraries"] = dependencies
                    result["requires"] = [
                        spanish("diagnostics", "ports.binary_loader"),
                        spanish("diagnostics", "ports.console_test"),
                    ]
                    message = spanish("diagnostics", "ports.unsupported")
                binding = automatic.plan(spec, module)
                resolved, aliases, missing = (
                    binding.resolved,
                    binding.aliases,
                    binding.blocked,
                )
                # A title-owned dependency needs the guest loader, not a Cafe stub.
                if dependencies:
                    local = {name[:-4].casefold() for name in dependencies}
                    owned = {
                        lib: names
                        for lib, names in module.get("imports", {}).items()
                        if re.sub(r"(?i)\.rpl$", "", lib).casefold() in local
                    }
                    if owned:
                        result["guest_imports"] = owned
                        filtered = {
                            lib: names
                            for lib, names in module["imports"].items()
                            if lib not in owned
                        }
                        binding = automatic.plan(spec, dict(module, imports=filtered))
                        resolved, aliases, missing = (
                            binding.resolved,
                            binding.aliases,
                            binding.blocked,
                        )
                if binding.providers:
                    result["adapted_services"] = binding.providers
                result["service_check"] = {
                    "engine_release": spec.get("release"),
                    "resolved": len(resolved),
                    "aliases": aliases,
                    "unavailable": len(missing),
                }
                if missing:
                    result["missing_imports"] = missing
                    issue = "missing_imports"
                    message = (
                        spanish("diagnostics", "ports.missing_function")
                        if len(missing) == 1
                        else spanish(
                            "diagnostics", "ports.missing_functions", len(missing)
                        )
                    ) + spanish("diagnostics", "ports.saved")
                    result["requires"] = [
                        spanish("diagnostics", "ports.pending_functions"),
                        spanish("diagnostics", "ports.console_test"),
                    ]
                break
    if error is not None:
        message = str(error)
        result["error"] = message
        if isinstance(error, LinkFailure):
            result["link_failure"] = error.detail
        issue = "build_failed"
    result["issue"] = issue
    result["message"] = message
    store(dest / "Diagnostico-port.json", result)
    return {
        "status": "error" if error is not None else "pending",
        "message": message,
        "diagnostic": "Diagnostico-port.json",
        "issue": issue,
        **({"missing_imports": missing, "engine": "generic"} if missing else {}),
        **({"guest_libraries": dependencies} if dependencies else {}),
    }


def tools():
    if os.name == "nt" and (portable.SDK.exists() or getattr(sys, "frozen", False)):
        portable.verify()
        return portable.SDK, None
    config_file = DATA / "local-build.json"
    cfg = read(config_file) if config_file.is_file() else {}
    sdk = Path(
        os.environ.get("NEXO_DKP") or cfg.get("sdk") or os.environ.get("DEVKITPRO", "")
    )
    ffmpeg = Path(
        os.environ.get("NEXO_FFMPEG")
        or cfg.get("ffmpeg")
        or shutil.which("ffmpeg")
        or ""
    )
    if (
        not (sdk / "devkitA64/bin/aarch64-none-elf-g++.exe").is_file()
        or not (sdk / "libounce/switch.specs").is_file()
    ):
        raise RuntimeError(spanish("diagnostics", "ports.sdk_not_found"))
    if not ffmpeg.is_file():
        raise RuntimeError(spanish("diagnostics", "ports.ffmpeg_missing"))
    return sdk, ffmpeg


def verify_kit(kit, spec):
    if "shared_engine" in spec:
        base, common = _shared(kit, spec)
        expected = _compose(kit, engine_verify.validate(kit, ALLOWED))
        for key in ("link", "files", "exports", "dynamic_exports", "service_providers",
                    "shared_engine", "release", "hooks", "scan", "csv_unit"):
            if spec[key] != expected[key]:
                raise ValueError(spanish("diagnostics", "ports.damaged_engine"))
        verify_kit(base, common)
    for name, h in spec["files"].items():
        if (
            not re.fullmatch(r"[A-Za-z0-9._-]+\.(?:a|o|h|txt)", name)
            or digest(kit / name) != h
        ):
            raise ValueError(spanish("diagnostics", "ports.sdk_missing"))
    if len(set(spec["hooks"])) != len(spec["hooks"]) or any(
        not re.fullmatch(r"[A-F0-9]{8}", s) for s in spec["hooks"]
    ):
        raise ValueError(spanish("diagnostics", "ports.invalid_addresses"))


def hooks(code, work, spec, kit):
    found = set()
    pattern = re.compile(
        rb"void f_("
        + b"|".join(s.encode() for s in spec["hooks"])
        + rb")\(Cpu\* __restrict c\) \{"
    )

    def replace(m):
        key = m[1].decode()
        if key in found:
            raise ValueError(spanish("diagnostics", "ports.entry_point"))
        found.add(key)
        return b"void f_" + m[1] + b"_orig(Cpu* __restrict c) {"

    files = []
    for src in sorted(code.glob("code_*.c")):
        if not re.fullmatch(r"code_\d+\.c", src.name):
            raise ValueError(spanish("diagnostics", "ports.invalid_source"))
        raw = src.read_bytes()
        if spec.get("csv_unit") == src.name:
            from .scan_patch import patch_unit

            scan = spec.get("scan", {})
            patched = patch_unit(
                raw.decode("utf-8"), scan.get("sha256"), scan.get("counts")
            ).encode("utf-8")
            if patched == raw:
                raise ValueError(spanish("diagnostics", "ports.wrong_code"))
            shutil.copyfile(kit / "nexo_csv.h", work / "nexo_csv.h")
            raw = patched
        patched, n = pattern.subn(replace, raw)
        if n or spec.get("csv_unit") == src.name:
            (work / src.name).write_bytes(patched)
            files.append(src.stem)
    if spec.get("csv_unit") and Path(spec["csv_unit"]).stem not in files:
        raise ValueError(spanish("diagnostics", "ports.wrong_code"))
    if found != set(spec["hooks"]):
        raise ValueError(spanish("diagnostics", "ports.source_mismatch"))
    return files


def validate_nro(nro, nacp, icon, spec):
    with nro.open("rb") as f:
        h = f.read(0x80)
        if len(h) < 0x80 or h[16:20] != b"NRO0":
            raise ValueError(spanish("diagnostics", "ports.nro_header"))
        offset = struct.unpack_from("<I", h, 0x18)[0]
        f.seek(offset)
        asset = f.read(0x38)
        if len(asset) != 0x38 or asset[:4] != b"ASET":
            raise ValueError(spanish("diagnostics", "ports.missing_app_info"))
        for pos, source in [(8, icon), (24, nacp)]:
            start, n = struct.unpack_from("<QQ", asset, pos)
            f.seek(offset + start)
            if n != source.stat().st_size or f.read(n) != source.read_bytes():
                raise ValueError(spanish("diagnostics", "ports.resources"))
    meta = nacp.read_bytes()
    if not identity.valid_nacp(
        meta, spec["title"], spec["author"], spec.get("port_version", spec["release"])
    ) or not icon.read_bytes().startswith(b"\xff\xd8"):
        raise ValueError(spanish("diagnostics", "ports.invalid_artwork"))


def _icon(source, target):
    from PIL import Image

    with Image.open(source, formats=["TGA"]) as img:
        if max(img.size) > 4096:
            raise ValueError(spanish("diagnostics", "ports.bad_icon"))
        out = img.convert("RGB").resize((256, 256), Image.Resampling.LANCZOS)
        out.save(target, "JPEG", quality=95, subsampling=0)


class LinkFailure(ValueError):
    """Preserve the failing stage instead of suggesting another system stub."""

    def __init__(self, message, stage, symbols):
        super().__init__(message)
        self.detail = {"stage": stage, "symbols": sorted(symbols)[:1024]}


def verify_linked_services(spec, names, symbols):
    """OSDynLoad can call services with no static reference in the RPX table."""
    if not uses_runtime(spec):
        return
    expected = set(spec["exports"])
    dynamic = set(spec.get("dynamic_exports", ()))
    # The bundled GCC leaves one local HleReg object per service, even with
    # section GC. A function without a registration is invisible to hle_find.
    registered = {
        "imp_" + name
        for name in re.findall(r" [bBdD] _ZL\d+hle_reg_(\w+)\r?$", names, re.MULTILINE)
    }
    missing = (expected | dynamic) - (symbols & registered)
    if missing or not dynamic.issubset(expected):
        symbol = min(missing or dynamic - expected)
        raise LinkFailure(
            spanish("diagnostics", "ports.missing_symbol", symbol),
            "registration",
            missing | (dynamic - expected),
        )


def link(code, work, kit, spec, game, log, cancelled, entries):
    sdk, ffmpeg = tools()
    prefix = (sdk / "devkitA64/bin/aarch64-none-elf-").as_posix()
    env = dict(
        os.environ,
        DEVKITPRO=sdk.as_posix(),
        DEVKITA64=(sdk / "devkitA64").as_posix(),
        PATH=os.pathsep.join(
            map(
                str,
                [
                    sdk / "devkitA64/bin",
                    sdk / "tools/bin",
                    sdk.parent.parent / "usr/bin",
                    os.environ.get("PATH", ""),
                ],
            )
        ),
    )
    if sdk == portable.SDK:
        env = portable.environment(sdk)

    def invoke(tool, *args):
        checkpoint(cancelled)
        cmd = ([prefix + tool + ".exe"] if isinstance(tool, str) else [tool]) + list(
            args
        )
        with tempfile.TemporaryFile() as output:
            proc = subprocess.Popen(
                cmd,
                cwd=work,
                env=env,
                stdout=output,
                stderr=subprocess.STDOUT,
                creationflags=CREATE,
            )
            try:
                while proc.poll() is None:
                    checkpoint(cancelled)
                    time.sleep(0.15)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    proc.wait()
            output.seek(0)
            if proc.returncode:
                raise RuntimeError(
                    spanish("diagnostics", "ports.command_failed", Path(cmd[0]).name)
                    + output.read(1400).decode(errors="replace")
                )
            return output.read()

    from . import boot_files, shader_prep, visibility

    codegen.prepare(work)
    spec["shader_sources"] = shader_prep.prepare(
        game, work, log, lambda: checkpoint(cancelled)
    )
    if uses_runtime(spec):
        from . import shader_native

        shader_native.embed(
            work, spec["shader_sources"], log, lambda: checkpoint(cancelled)
        )
    boot_files.embed(game, entries, work, lambda: checkpoint(cancelled), log)
    invoke("gcc", "-c", "coffee.s", "-o", "coffee.o")
    log(spanish("diagnostics", "ports.linking"))
    if uses_runtime(spec):
        (work / "automatic.c").write_text(automatic.source(spec), encoding="ascii")
        invoke("gcc", *CFLAGS, "-c", "automatic.c", "-o", "automatic.o")
    if spec.get("type") == "automatic":
        files = visibility.stage(code, work, spec, lambda: checkpoint(cancelled))
    else:
        files = hooks(code, work, spec, kit)
    shutil.copyfile(code / "libgamecode.a", work / "game.a")
    if files:
        invoke("ar", "d", "game.a", *[n + ".o" for n in files])

    def compile_unit(n):
        staged = work / (n + ".c")
        codegen.stage_unit(staged, staged, code)
        invoke("gcc", "-I" + code.as_posix(), *CFLAGS, "-c", n + ".c", "-o", n + ".o")

    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        list(pool.map(compile_unit, files))
    flags = automatic.alias_flags(spec) if uses_runtime(spec) else []
    runtime = _shared(kit, spec)[0] if "shared_engine" in spec else kit
    for x in spec["link"]:
        if x == "-Wl,--start-group":
            flags.append("coffee.o")
            flags.extend(n + ".o" for n in files)
        arg = (
            x.replace("@SDK@", sdk.as_posix())
            .replace("@KIT@", kit.as_posix())
            .replace("@RUNTIME@", runtime.as_posix())
        )
        if any(c in arg for c in ("\n", "\r", '"')):
            raise ValueError(spanish("diagnostics", "ports.invalid_path"))
        flags.append(arg)
    log(spanish("diagnostics", "ports.creating_arm64_executable"))
    # GCC's frontend and linker disagree on the encoding of response files
    # under Windows. Pass paths natively so accented directories survive.
    if len(subprocess.list2cmdline(flags)) < 30000:
        invoke("g++", *flags)
    else:
        (work / "link.rsp").write_text(
            "\n".join('"' + arg + '"' for arg in flags), encoding="utf-8"
        )
        invoke("g++", "@link.rsp")
    log(spanish("diagnostics", "ports.validation"))
    names = invoke("nm", "nexo.elf").decode(errors="replace")
    symbols = set(re.findall(r" [tT] (\w+)\r?$", names, re.MULTILINE))
    if visibility.applies(spec) and "coffee_visible_store" not in symbols:
        raise ValueError(spanish("diagnostics", "ports.visibility_link"))
    verify_linked_services(spec, names, symbols)
    if aliases := spec.get("import_aliases"):
        addresses = {
            name: int(addr, 16)
            for addr, name in re.findall(
                r"^([0-9a-fA-F]+) [tT] (imp_\w+)\r?$", names, re.MULTILINE
            )
        }
        if any(
            not addresses.get(name) or addresses[name] != addresses.get(target)
            for name, target in aliases.items()
        ):
            raise ValueError(spanish("diagnostics", "ports.link_failed"))
    table = (code / "table.c").read_text(encoding="utf-8")
    guest = set(re.findall(r"\bf_[0-9A-F]{8}\b", table))
    imports = set(re.findall(r"\bimp_\w+", table))
    if (
        len(guest) != spec["functions"]
        or len(imports) != spec["imports"]
        or not (guest | imports) <= symbols
        or re.search(r" [wW] imp_| U | ppc_unimplemented\b", names)
    ):
        raise LinkFailure(
            spanish("diagnostics", "ports.unresolved"),
            "link",
            ((guest | imports) - symbols)
            | set(re.findall(r" [wWU] (\w+)\r?$", names, re.MULTILINE)),
        )
    icon, nacp, nro = (
        work / "icon.jpg",
        work / "nexo.nacp",
        work / "app.nro",
    )
    if ffmpeg is None:
        _icon(game / "meta/iconTex.tga", icon)
    else:
        invoke(
            ffmpeg,
            "-v",
            "error",
            "-nostdin",
            "-i",
            game / "meta/iconTex.tga",
            "-vf",
            "scale=256:256:flags=lanczos",
            "-pix_fmt",
            "yuvj420p",
            "-q:v",
            "2",
            "-frames:v",
            "1",
            icon.name,
        )
    identity.write_nacp(
        invoke,
        sdk / "tools/bin/nacptool.exe",
        nacp,
        spec["title"],
        spec["author"],
        spec.get("port_version", spec["release"]),
    )
    invoke(
        sdk / "tools/bin/elf2nro.exe",
        "nexo.elf",
        nro.name,
        "--icon=icon.jpg",
        "--nacp=nexo.nacp",
    )
    validate_nro(nro, nacp, icon, spec)
    if uses_runtime(spec):
        from .build_review import check_image

        spec["image_check"] = check_image(
            nro, names, work, spec["shader_sources"], lambda: checkpoint(cancelled)
        )
    # Keep user titles and Unicode out of the platform SDK's argv parser.
    named = work / (sd_layout.game_name(spec) + ".nro")
    return nro if named.name == nro.name else nro.rename(named)


def inventory(index, game):
    """Package verified files only, with one canonical SD path per file."""
    entries = {}
    seen = set()
    for line in index.read_text(encoding="utf-8").splitlines():
        h, separator, name = line.partition("  ")
        path = PurePosixPath(name)
        if (
            not separator
            or not re.fullmatch(r"[a-f0-9]{64}", h)
            or not path.parts
            or path.as_posix() != name
            or path.parts[0] not in ("code", "content", "meta")
            or ".." in path.parts
            or "\\" in name
            or ":" in name
            or name.casefold() in seen
        ):
            raise ValueError(spanish("diagnostics", "ports.invalid_game_path", name))
        src = game / name
        if (
            not src.is_file()
            or src.stat().st_size >= 2**32
            or src.is_symlink()
            or game.resolve() not in src.resolve().parents
        ):
            raise ValueError(spanish("diagnostics", "ports.invalid_file", name))
        entries[name] = h
        seen.add(name.casefold())
    if (
        not any(n.startswith("content/") for n in entries)
        or "meta/iconTex.tga" not in entries
    ):
        raise ValueError(spanish("diagnostics", "ports.missing_directory"))
    return entries


def verify_zip(file, nro, prefix, entries, help_text, cancelled, log=None):
    expected = {
        "LEEME.txt": hashlib.sha256(help_text).hexdigest(),
        prefix + nro.name: digest(nro),
    }
    game_root = prefix + "game/"
    expected.update((game_root + name, h) for name, h in entries.items())
    with zipfile.ZipFile(file) as z:
        if len(z.infolist()) != len(expected) or set(z.namelist()) != set(expected):
            raise RuntimeError(spanish("diagnostics", "ports.invalid_layout"))
        total = sum(member.file_size for member in z.infolist())
        progress = ZipMeter(
            log, "verify_full" if entries else "verify_update", total, len(entries)
        )
        for path, h in expected.items():
            checkpoint(cancelled)
            with z.open(path) as f:
                if progress.digest(f, cancelled) != h:
                    raise RuntimeError(
                        spanish("diagnostics", "ports.read_failed", path)
                    )
            if path.startswith(game_root):
                progress.file_done()
    progress.finish()


def package_help(source, spec):
    """Keep bundled instructions, licenses and SD paths while labeling this port."""
    header = spanish(
        "diagnostics",
        "ports.automatic_port",
        spec.get("title", spec["folder"]),
        spec["author"],
        spec["port_version"],
        sd_layout.prefix(spec),
    )
    text = source.read_text(encoding="utf-8-sig")
    # Migrate old templates while leaving third-party credits intact.
    text = re.sub(r"^NEXO [A-Z0-9 -]+ \d+\.\d+\.\d+ +/ +", "", text)
    text = re.sub(
        r"switch/(Nexo-[A-Za-z0-9_-]+)/(\1\.nro)?",
        lambda match: (
            sd_layout.prefix(spec)
            + (sd_layout.game_name(spec) + ".nro" if match[2] else "")
        ),
        text,
    )
    text = re.sub(r"\bNexo(?: Studio| 0\.3)?\b", "CoffeePort", text)
    return (header + text).encode("utf-8")


def package(stage, game, entries, nro, spec, kit, log, cancelled, *, game_bytes=None):
    def add(archive, progress, src, archive_name, compress=False):
        checkpoint(cancelled)
        member = zipfile.ZipInfo.from_file(src, archive_name, strict_timestamps=False)
        if compress:
            member.compress_type = zipfile.ZIP_DEFLATED
            member.compress_level = 5
        with src.open("rb") as stream, archive.open(member, "w") as target:
            while block := stream.read(2 << 20):
                checkpoint(cancelled)
                target.write(block)
                progress.advance(len(block))

    prefix = sd_layout.prefix(spec)
    title = sd_layout.game_name(spec)
    if nro.name != title + ".nro":
        raise ValueError(spanish("diagnostics", "ports.invalid_name"))
    name = title + "-Switch2-" + spec["port_version"]
    full = stage / (name + "-completo-privado.zip")
    update = stage / (name + "-actualizacion.zip")
    if game_bytes is None:
        game_bytes = sum((game / path).stat().st_size for path in entries)
    for patch, dest in ((True, update), (False, full)):
        help_text = package_help(
            kit / ("ACTUALIZAR.txt" if patch else "LEEME.txt"), spec
        )
        files = {} if patch else entries
        total = nro.stat().st_size + len(help_text) + (0 if patch else game_bytes)
        progress = ZipMeter(
            log, "write_update" if patch else "write_full", total, len(files)
        )
        with zipfile.ZipFile(dest, "x", allowZip64=True) as z:
            z.writestr("LEEME.txt", help_text)
            progress.advance(len(help_text))

            add(z, progress, nro, prefix + nro.name, compress=True)
            for path in files:
                add(z, progress, game / path, prefix + "game/" + path)
                progress.file_done()
        progress.finish()
        verify_zip(dest, nro, prefix, files, help_text, cancelled, log)
    return full, update


def result(dest, spec, receipt):
    return {
        "knowledge": receipt.get("knowledge", {}),
        **({"quality": receipt["quality"]} if receipt.get("quality") else {}),
        **(
            {"shader_sources": receipt["shader_sources"]}
            if receipt.get("shader_sources")
            else {}
        ),
        "status": "ready",
        "engine": "generic" if spec.get("type") == "automatic" else "integrated",
        "profile": spec["name"],
        "author": spec["author"],
        "version": spec["port_version"],
        "engine_release": spec["release"],
        "sd_prefix": sd_layout.prefix(spec),
        "message": spanish("diagnostics", "ports.installation"),
        "zip": str(dest / receipt["full"]),
        "update_zip": str(dest / receipt["update"]),
        "nro_sha256": receipt["nro_sha256"],
        "functions": spec["functions"],
        "imports": spec["imports"],
        **(
            {"adapted_services": spec["adapted_services"]}
            if spec.get("adapted_services")
            else {}
        ),
        **(
            {"import_aliases": spec["import_aliases"]}
            if spec.get("import_aliases")
            else {}
        ),
    }


def previous_build(root):
    """Only reuse or archive a directory CoffeePort created for these two packages."""
    manifest = root / "compilacion.json"
    if not root.exists() and not linked(root):
        return None
    msg = spanish("diagnostics", "ports.existing_folder")
    if linked(root) or not manifest.is_file() or linked(manifest):
        raise ValueError(msg)
    receipt = read(manifest)
    if (
        not isinstance(receipt, dict)
        or not isinstance(receipt.get("signature"), dict)
        or set(receipt["signature"])
        not in (
            {"library", "kit", "files"},
            {"library", "kit", "files", "identity"},
            {"library", "kit", "files", "identity", "sd_prefix"},
        )
    ):
        raise ValueError(msg)
    for key in ("full", "update"):
        filename = receipt.get(key)
        if not sd_layout.archive_name(filename):
            raise ValueError(msg)
        if not (root / filename).is_file() or linked(root / filename):
            raise ValueError(msg)
    expected = {"compilacion.json", "Simbolos", receipt["full"], receipt["update"]}
    if len(expected) != 4 or {p.name for p in root.iterdir()} - expected:
        raise ValueError(msg)
    if any(
        not re.fullmatch("[a-f0-9]{64}", str(receipt.get(k + "_sha256", "")))
        for k in ("full", "update", "nro")
    ):
        raise ValueError(msg)
    return receipt


def build_port(game, dest, data, module, log, cancelled):
    pair = find_profile(data, module)
    if not pair:
        return diagnose(dest, data, module)
    kit, spec = pair
    labels = identity.resolve(spec)
    spec = dict(spec, author=labels["author"], port_version=labels["version"])
    log(
        spanish("diagnostics", "ports.compatibility")
        + spec["name"]
        + " · "
        + spec["release"]
    )
    code = dest / "Codigo"
    tr = data["translation"]
    if (
        tr["sha256"] != spec["sha256"]
        or tr["functions"] != spec["functions"]
        or not tr.get("arm64")
        or tr.get("has_unimplemented")
    ):
        raise ValueError(spanish("diagnostics", "ports.translation"))
    if not game.is_dir() or digest(game / "code" / spec["rpx"]) != spec["sha256"]:
        raise ValueError(spanish("diagnostics", "ports.executable"))
    if uses_runtime(spec):
        from . import rpx_memory
        from .rpx import translated_startup

        if module.get("preinit_user") and not translated_startup(
            code, module["preinit_user"]
        ):
            raise ValueError(spanish("diagnostics", "ports.initialization"))
        spec["code_end"] = rpx_memory.plan(game / "code" / spec["rpx"])
        pending = set(read(code / "arm64.json")["pending"])
        internal = {s for s in pending if re.fullmatch(r"f_[0-9a-fA-F]{8}", s)}
        if internal:
            raise LinkFailure(
                spanish("diagnostics", "ports.missing_game_function", min(internal)),
                "internal",
                internal,
            )
        aliases = spec.get("import_aliases", {})
        allowed = set(spec["exports"]) | aliases.keys()
        missing = sorted(
            s for s in pending if s.startswith("imp_") and s not in allowed
        )
        if missing:
            raise LinkFailure(
                spanish(
                    "diagnostics",
                    "ports.additional_services_required",
                    len(missing),
                    missing[0],
                ),
                "archive",
                missing,
            )
        if not aliases.keys() <= pending:
            raise ValueError(spanish("diagnostics", "ports.service_list"))
        spec["imports"] = len({s for s in pending if s.startswith("imp_")})
    verify_kit(kit, spec)
    entries = inventory(dest / "Archivos.sha256", game)
    missing = set(spec.get("required_files", ())) - set(entries)
    if missing:
        raise ValueError(
            spanish("diagnostics", "ports.incomplete_copy", len(missing), min(missing))
        )
    signature = {
        "kit": digest(kit / "runtime.json"),
        "library": tr["library_sha256"],
        "files": data["files_sha256"],
        "identity": labels,
        "sd_prefix": sd_layout.prefix(spec),
    }
    from . import build_review

    history = None
    applied = knowledge.snapshot(spec, signature["kit"])
    if applied:
        history = memory.Journal(dest.parent.parent, cancelled)
        prior = history.summary(spec)
        for field in ("matched", "repeated"):
            applied[field] = sorted(set(prior[field]).intersection(applied["rules"]))
    root = dest / "Switch2"
    previous = previous_build(root)
    if previous:
        if previous["signature"] == signature:
            for key in ["full", "update"]:
                checkpoint(cancelled)
                expected = previous[key + "_sha256"]
                if (
                    zip_digest(
                        root / previous[key], cancelled, log, "hash_" + key, expected
                    )
                    != expected
                ):
                    raise RuntimeError(spanish("diagnostics", "ports.package_changed"))
            log(spanish("diagnostics", "ports.verified_packages"))
            reuse = dict(previous, knowledge=applied)
            if build_review._read(previous):
                reuse["quality"] = dict(
                    previous["quality"], history=build_review.observations(history, spec)
                )
            return result(root, spec, reuse)
        # Keep previous builds and never clobber any directory or saved game.
        log(spanish("diagnostics", "ports.preserving_previous_build"))
    if shutil.disk_usage(dest).free < data["bytes"] + (900 << 20):
        raise RuntimeError(spanish("diagnostics", "ports.insufficient_space"))
    with tempfile.TemporaryDirectory(dir=dest, prefix=".port-") as temp:
        work = Path(temp)
        stage = work / "salida"
        stage.mkdir()
        assets = build_review.inspect_assets(game, entries, lambda: checkpoint(cancelled))
        nro = link(code, work, kit, spec, game, log, cancelled, entries)
        full, update = package(
            stage,
            game,
            entries,
            nro,
            spec,
            kit,
            log,
            cancelled,
            game_bytes=data["bytes"],
        )
        symbols = stage / "Simbolos"
        symbols.mkdir()
        for extension in ("elf", "map"):
            (work / f"nexo.{extension}").rename(symbols / f"CoffeePort.{extension}")
        receipt = {
            "knowledge": applied,
            "quality": build_review.make(spec, assets, history),
            "shader_sources": spec.get("shader_sources"),
            "signature": signature,
            "adapted_services": spec.get("adapted_services", {}),
            "profile": spec["name"],
            "release": spec["release"],
            "full": full.name,
            "update": update.name,
            "nro_sha256": digest(nro),
            "full_sha256": zip_digest(full, cancelled, log, "hash_full"),
            "update_sha256": zip_digest(update, cancelled, log, "hash_update"),
        }
        store(stage / "compilacion.json", receipt)
        checkpoint(cancelled)
        old = None
        if previous_build(root) != previous:
            raise RuntimeError(spanish("diagnostics", "ports.output_changed"))
        if previous:
            old = dest / ("Switch2-anterior-" + str(time.time_ns()))
            root.rename(old)
        try:
            stage.rename(root)
        except OSError:
            if old and not root.exists():
                old.rename(root)
            raise
    log(spanish("diagnostics", "ports.installing"))
    return result(root, spec, receipt)
