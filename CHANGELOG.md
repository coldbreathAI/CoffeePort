# CoffeePort development history

[Project](README.md) · [Compatibility reports](docs/COMPATIBILITY.md) · [Build guide](docs/BUILD.md)

These milestones describe private builds. The original source import was a single snapshot. Earlier milestones are reconstructed from build notes and the [versioned change catalog](core/knowledge_catalog.json).

## Repository documentation

- Use English throughout the repository guides and keep application translations in separate resource files.
- Separate project credits from component notices and verify that the packaged guides retain their expected names and versions.

## Under review

- Preserve the exact bytes of the catalog on Windows. Keep Bash fixtures in LF format for WSL.
- Assemble the portable SDK from the two verified engine manifests. Stage the generated C header before asking GCC for dependencies.
- Use one Python interpreter when exporting the launcher icon without a local virtual environment.
- Add five source checks and separate the installer guide, development prerequisites, hardware reports and test protocol.

These changes do not replace the runtime or the installed applications.

## 0.4.23 · Launcher 1.3.0 · 16 December 2026

- Added Max preload for automatic 0.4.23 and dedicated 0.1.10. The latter gained launcher profiles. Older dedicated ports show which update they need.
- Spaced out failed attempts to create workers and checked shader compiler startup before launching helpers.
- Separated the on-screen FPS counter from the session report and refreshed the counter twice a second.
- Aligned the desktop, installer and launcher icons. [Hardware comparisons](docs/TESTING.md) are still pending.

## 0.4.20–0.4.22 · Launcher 1.0.0–1.2.1

- Introduced the standalone library, handheld and docked profiles, loading modes and optional session reports.
- Added safe mode, compatible scaling, filtering and presentation controls. Added optional overlapping reads.
- Moved installations to `switch/CoffeePort/games/<Title>/`. The library distinguishes a legacy executable from a renamed folder. [Migration guide](docs/START.md#updating-a-port).

## 0.4.17–0.4.19

- Expanded the common services for audio, files, threads, profile, video and offline use.
- Added preflight checks, library-wide dependency analysis and reports for dynamic lookups.
- Registered 87 additional functions covering atomics, GX2 state and zlib. The automatic runtime reached 1,010 exports.

## 0.4.11–0.4.16

- Improved ARM64 code generation, partial texture uploads, worker reuse, video startup, audio processing and shader preparation.
- Reduced redundant work in index conversion, GX2 submission and PowerPC translation. CPU measurements from development hosts do not establish console frame rates.

## 0.4.4–0.4.10

- Refined the bilingual desktop, optional artwork, output selection and port metadata.
- Added local diagnostic history, GPU reports, file verification and a cache informed by past reads.
- Addressed missing scenery in a specific edition of Disney Epic Mickey 2. A later area-transition crash remains open.

## Earlier work

The project began as Nexo with one dedicated integration. A common runtime enabled automatic matching for other titles. CoffeePort added a redesigned interface, batch import, broader startup support and handling of larger translations.
