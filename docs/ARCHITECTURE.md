# Architecture

[CoffeePort](../README.md) · [Build guide](BUILD.md) · [Contributing](../CONTRIBUTING.md)

CoffeePort builds ports on Windows and runs them as separate applications on Switch 2. The desktop translates game code and packages it with a runtime. The optional launcher provides a library and per-game settings on the console.

## Code map

| Location | Responsibility |
| --- | --- |
| [nexo.py](../nexo.py) | Desktop and command-line entry point |
| [gui.py](../gui.py), `coffee_*.py`, [studio.py](../studio.py) | PySide6 interface, widgets and theme |
| [core/](../core/) | Title discovery, build pipeline, packaging and diagnostics |
| [vendor/recomp/](../vendor/recomp/) | PowerPC-to-C translator and analysis passes |
| [native/src/](../native/src/) | Runtime linked into each port |
| [native/launcher/](../native/launcher/) | Console library, settings and launcher UI |
| [native/shader_host/](../native/shader_host/) | Windows shader helpers |
| [resources/](../resources/) | Translations, packaged guides and notices |
| [tools/](../tools/) | Desktop packaging, installer and development utilities |
| [tests/](../tests/), [native/tests/](../native/tests/) | Python tests and C++ runtime checks |

## From game files to a port

Both the desktop and command line dispatch work through [core/tasks.py](../core/tasks.py). [core/pipeline.py](../core/pipeline.py) coordinates the build:

1. **Identify the title.** [catalog.py](../core/catalog.py) reads metadata and executable modules. The pipeline creates or reuses the project for that game edition.
2. **Choose a runtime and check dependencies.** [ports.py](../core/ports.py) selects a runtime kit and checks the services the game needs. The automatic path handles different titles; the dedicated path matches a specific edition.
3. **Translate and compile.** [build.py](../core/build.py) and [translate.py](../core/translate.py) run the PowerPC translator, then compile the generated C into ARM64 objects using the portable tools.
4. **Link and package.** [ports.py](../core/ports.py) prepares shaders through [shader_prep.py](../core/shader_prep.py), links the game and runtime, and creates the NRO and Full/Update packages. [sd_layout.py](../core/sd_layout.py) defines the destination paths.

The accepted runtime manifests are listed in [core/edition.py](../core/edition.py). Their contents describe the files, libraries and services available to the build. The [compatibility census](../core/census.py) provides a separate project or library scan using those implementations and the [Wii U reference index](../core/wut_reference.py).

## Runtime

Each port contains its translated game code and a runtime for system services, graphics, audio, input and file access. Useful starting points are:

| Area | Sources |
| --- | --- |
| Wii U system services | [native/src/hle/](../native/src/hle/) |
| GX2 and rendering | [native/src/gx2/](../native/src/gx2/), [native/src/gfx/deko/](../native/src/gfx/deko/) |
| Console integration and input | [native/src/platform/](../native/src/platform/), [input_switch.cpp](../native/src/platform/input_switch.cpp) |
| Startup settings | [coffee_launch.h](../native/src/coffee_launch.h) |
| File caching and memory budget | [coffee_files.h](../native/src/coffee_files.h), [coffee_usage.h](../native/src/coffee_usage.h) |
| Session measurements | [coffee_metrics.h](../native/src/coffee_metrics.h) |

A runtime change takes effect when the affected kit and port are rebuilt. Updating the desktop or launcher alone leaves existing game executables unchanged.

## Launcher

[main.cpp](../native/launcher/main.cpp) handles navigation and launches the selected application. [library.h](../native/launcher/library.h) discovers ports and reads their metadata; [reports.h](../native/launcher/reports.h) reads recent session reports. The launcher and runtime share profile settings through [coffee_launch.h](../native/src/coffee_launch.h), with separate handheld and docked configurations.

## Diagnostics and compatibility

[review.py](../core/review.py) and the report modules in `core/` turn build and session information into diagnostic reports. [knowledge.py](../core/knowledge.py) loads the [catalog](../core/knowledge_catalog.json), whose entries describe an incorporated `improvement`, a `diagnostic` or an available `repair`. Repair rules can be tied to a game edition or runtime version.

Keep catalog IDs aligned with [resources/es/catalog.json](../resources/es/catalog.json). Other Spanish interface and report strings live under `resources/es/`; application guides have matching `resources/en/` and `resources/es/` files. Existing project filenames and log markers are part of the stored format and remain literal across translations.
