# How a port is built

[CoffeePort](../README.md) · [Build guide](BUILD.md) · [Compatibility](COMPATIBILITY.md)

CoffeePort does most of the work on a Windows PC. The launcher selects an application. The runtime inside each game executable provides the services that application uses.

## Desktop pipeline

| Stage | Key sources | Result |
| --- | --- | --- |
| Identify a title | [catalog](../core/catalog.py), [pipeline](../core/pipeline.py), [artwork](../core/artwork.py) | A base title, edition and executable. Images are optional. |
| Select a runtime | [ports](../core/ports.py), [automatic](../core/automatic.py), [edition](../core/edition.py) | A verified kit. The dedicated path matches title ID, version, module name and digest. |
| Check services | [census](../core/census.py), [wut reference](../core/wut_reference.py) | Dependencies and unresolved symbols. A declaration gives the signature, while the implementation lives in the runtime. |
| Translate and build | [translate](../core/translate.py), [codegen](../core/codegen.py), [portable](../core/portable.py) | PowerPC translation, ARM64 objects and a linked application when dependencies are satisfied. |
| Prepare and export | [shaders](../core/shader_prep.py), [layout](../core/sd_layout.py), [delivery](../core/delivery.py) | A verified package or a report explaining the first blocker. |
| Investigate a session | [review](../core/review.py), [memory](../core/memory.py), [knowledge](../core/knowledge.py) | A local report and, when supported, a specific repair. |

The desktop is implemented in [PySide6](../gui.py). The historical name in [nexo.py](../nexo.py) and `NEXO_REFERENCE` remains part of the development interface. A port's editable menu version is independent of the runtime release.

## What runs on the console

- The [library scanner](../native/launcher/library.h) checks the NRO and expected path. [main.cpp](../native/launcher/main.cpp) handles navigation, settings and the request to launch.
- The [runtime profile](../native/src/coffee_launch.h) selects handheld or docked settings at startup. [Input](../native/src/platform/input_switch.cpp) reads the screen configuration and applies an explicit profile override.
- [Boot code](../native/src/gfx/deko/coffee_boot.inc) verifies the inventory. [Memory policy](../native/src/coffee_usage.h) sets a budget and the [file cache](../native/src/coffee_files.h) chooses whole files. Uncached reads still use the microSD.
- The [graphics backend](../native/src/gfx/deko/backend.cpp) records periodic GX2 statistics. [Session metrics](../native/src/coffee_metrics.h) track presentation intervals. The [launcher reader](../native/launcher/reports.h) displays the latest eligible JSON report.

## What a diagnosis means

The catalog contains 139 entries in this snapshot. **102 improvements** describe changes already incorporated, **31 diagnostics** help classify an observation and **6 repairs** describe known repair paths. Rules may depend on the precise edition and engine. A new log cannot implement a missing service.

The automatic engine registers 1,010 function exports. This count includes limited implementations and explicit unavailable responses. It measures the size of the interface. Runtime behavior needs separate tests.

See [how to record a change](../CONTRIBUTING.md) and [what a hardware result establishes](TESTING.md).
