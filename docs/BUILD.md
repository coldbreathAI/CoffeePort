# Build guide

[CoffeePort](../README.md) · [Architecture](ARCHITECTURE.md) · [Contributing](../CONTRIBUTING.md)

Desktop development uses Windows x64 and Python 3.13. You can run the Python source checks from a fresh checkout. Native builds and release packaging also need a prepared SDK, runtime kits and compiled helpers that are not included in this repository.

## Source checks

Run this from the repository root:

```powershell
py -3.13 -B -S -m unittest tests.test_wua tests.test_sd_layout tests.test_report tests.test_source_checkout tests.test_packaged_guides tests.test_locales
```

This subset uses the standard library and synthetic inputs. It covers archives, SD layout, reports, packaged guides, locale resources and build-tool inventory without requiring a game, SDK or console.

## Desktop environment

Create a virtual environment, install the dependencies and open the desktop:

```powershell
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
.\.venv\Scripts\python.exe -B nexo.py
```

`nexo.py` opens the interface when run without arguments. Creating a port also needs the runtime kits and tools listed under [Release inputs](#release-inputs).

Full test discovery includes native tests and tests of the prepared release environment. Use the source-check command above when those dependencies are not installed.

## Prepare the native toolchain

The native scripts use a prepared OunceWakerHD checkout and reference build. Set `NEXO_REFERENCE` to its root. With `CoffeePort` and `OunceWakerHD` in the same parent directory:

```powershell
$env:NEXO_REFERENCE = (Resolve-Path -LiteralPath '..\OunceWakerHD').Path
```

The scripts expect these paths relative to that reference checkout:

| Path | Used for |
| --- | --- |
| `runtime/third_party/` | Reference headers and third-party sources |
| `build/switch2-dk/compile_commands.json` | Compiler settings from the prepared reference build |
| `../Switch2-SDK/msys64/opt/devkitpro/` | devkitA64, libounce and Switch tools |
| `../Switch2-SDK/host/llvm-mingw-*/bin/` | Windows host compiler |

### Build the launcher

The launcher also needs PowerShell 7 (`pwsh.exe`), Pillow, `stb_image.h` from the reference checkout and the CoffeePort artwork already in this repository.

Place `DejaVuSans.ttf` and its license, named `DejaVu-LICENSE.txt`, in `local/qa64/`. When the font is absent, the build script tries to copy both files from an Ubuntu 24.04 WSL installation.

```powershell
.\.venv\Scripts\python.exe -B native\launcher\build.py
.\.venv\Scripts\python.exe -B native\launcher\check_ui.py
.\.venv\Scripts\python.exe -B native\launcher\package.py
```

`check_ui.py` runs the launcher on the host with simulated input. The package is written under `../outputs/` and includes the launcher, an empty library folder, guides and notices.

## Release inputs

| Input | Location and source |
| --- | --- |
| Automatic and dedicated runtime kits | `local/engines/<manifest SHA-256>/`; accepted manifests are listed in [core/edition.py](../core/edition.py) |
| Runtime rebuild baseline | The existing game-free kit identified by the `BASE` constants in [auto_engine.py](../native/auto_engine.py) and [dedicated_engine.py](../native/dedicated_engine.py) |
| Portable compiler and libraries | `local/portable/`, including its `manifest.json` and license texts |
| Windows helpers | The archive, conversion and shader tools expected by [tools/pack.py](../tools/pack.py), with their notices |

The runtime rebuild scripts use the baseline and the reference build's compilation database. The source checkout alone cannot regenerate that baseline. For a runtime update, rebuild the affected kit and update the accepted manifest in `core/edition.py`.

Shader helpers use matching Cemu sources, LLVM-MinGW, glslang and prepared UAM2 and Mesa host dependencies; see [native/shader_host](../native/shader_host/README.md). The automatic runtime also needs a target build of OpenH264, described in [native/H264.md](../native/H264.md).

To assemble a portable toolchain, first stage both runtime kits and the notices used by [tools/portable_kit.py](../tools/portable_kit.py). These include files under `local/portable-notices/` and `Switch2-SDK/src/`. Choose a new destination; the default is `local/portable/`.

```powershell
.\.venv\Scripts\python.exe -B tools\portable_kit.py --sdk '..\Switch2-SDK\msys64\opt\devkitpro'
.\.venv\Scripts\python.exe -B -c "from core import portable; print(portable.verify())"
```

Use `--output` to build a separate candidate. The verification command above checks the default `local/portable/` kit.

Desktop and runtime 0.4.36 ship alongside Launcher 1.4.2.
The EU profile must reference the exact manifest of the shared runtime.
Desktop 0.4.36 checks both runtime manifests against these digests.

| Runtime | Manifest SHA-256 |
| --- | --- |
| Shared | `99057d289cd16de8002f61be459ff3663396c521227cd92f6c962885a5a9da0f` |
| EU profile | `3208d2f65e6a3a9755c979eb73d8c9fee77b71843ad0dbeaae41fca60c318c78` |

## Verify and package

Windows setup uses the .NET Framework x64 C# compiler, targets .NET Framework 4.8 and packages the desktop with PyInstaller. With the release inputs in place:

```powershell
$env:QT_QPA_PLATFORM = 'offscreen'
.\.venv\Scripts\python.exe -B tools\learn.py
.\.venv\Scripts\python.exe -B -m unittest discover -s tests
.\.venv\Scripts\ruff.exe check nexo.py studio.py gui.py coffee_home.py coffee_views.py coffee_theme.py tests core tools
.\.venv\Scripts\python.exe -B tools\setup\smoke.py
.\.venv\Scripts\python.exe -B tools\pack.py --installer
```

`tools/learn.py` checks the diagnostic catalog and its source hashes. When preparing a release with intentional catalog or runtime changes, update the seal with `tools/learn.py --seal`. For an unexpected mismatch in a Windows checkout, check line endings with `git ls-files --eol core/knowledge_catalog.json resources/es/catalog.json`; both files use LF.

The installer is written to `local/candidateCoffee/CoffeePort-Setup-<version>.exe`. Packaging checks that the desktop and setup versions agree and keeps an existing installer intact. See [the installer guide](../tools/setup/README.md) for its build and smoke-test options and [Hardware testing](TESTING.md) for testing on Switch 2.
