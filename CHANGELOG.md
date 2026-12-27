# Changelog

[Project](README.md) · [Compatibility reports](docs/COMPATIBILITY.md) · [Build guide](docs/BUILD.md)

## [Desktop 0.4.36 and Launcher 1.4.2](https://github.com/coldbreathAI/CoffeePort/releases/tag/v0.4.36) · 27 December 2026

- Hold **Plus and Minus** on one controller for two seconds to return to the library. Release either button to cancel. The launcher shows the shortcut supported by the selected game.
- The four-button shortcut still works. To use the shorter shortcut with an existing game, [update its runtime](docs/START.md#updating-a-port).
- Both runtime profiles passed the host tests. The new shortcut still needs a check on Switch 2.

## [Desktop 0.4.35 and Launcher 1.4.1](https://github.com/coldbreathAI/CoffeePort/releases/tag/v0.4.35) · 22 December 2026

- Desktop can move projects out of the library, restore them or start a fresh build. The launcher adds a channel grid, light and dark themes and a [return shortcut](docs/START.md#returning-to-the-library).
- The compiler checks imports for both profiles against one shared runtime. Build reports separate missing functions from limited services.
- Runtime 0.4.34 fixes texture and depth views, refreshes feedback copies after writes and supports instanced vertex exports. Two [hardware checks](docs/COMPATIBILITY.md#tested-games) remain open.
- Exiting workers release recursive locks. Known import pointers can resume a live context on the same thread. Guest settings preserve the requested field width.
- The mixer drops stale audio when effect callbacks change. Moved compression records retain their allocations and dictionary headers follow SDK 9.20.
- Local sessions track the current player's activity and keyboard state. The runtime keeps online features disconnected. See [service limits](docs/COMPATIBILITY.md#in-game-compression-and-service-limits).

## [Desktop 0.4.24 and Launcher 1.3.1](https://github.com/coldbreathAI/CoffeePort/releases/tag/v0.4.24) · 21 December 2026

- Windows setup now accepts a custom installation folder. Each copy can be repaired or removed independently. The application files are unchanged.
- Windows and Switch 2 now share a new [application icon](resources/artwork/NOTICE.txt). Desktop installs alongside 0.4.23.
- Windows checkouts preserve the catalog and shell scripts. The portable toolchain builder now finds the runtime manifests and generates the header GCC needs to resolve dependencies.
- The launcher icon exporter now selects a single Python interpreter when there is no local virtual environment.
- Package guides are stored by language. The build checks their names, versions and layout.

The automatic and dedicated runtimes remain at 0.4.23 and 0.1.10. Existing ports need no rebuild for this release.

See [Compatibility](docs/COMPATIBILITY.md#tested-games) for current game status.

## 0.4.23 · Launcher 1.3.0 · 16 December 2026

- Added Max preload for automatic 0.4.23 and dedicated 0.1.10. The latter gained launcher profiles. Older dedicated ports show which update they need.
- Spaced out failed attempts to create workers and checked shader compiler startup before launching helpers.
- Separated the on-screen FPS counter from the session report and refreshed the counter twice a second.
- Aligned the desktop, installer and launcher icons.

## 0.4.20–0.4.22 · Launcher 1.0.0–1.2.1

- Introduced the standalone library, handheld and docked profiles, loading modes and optional session reports.
- Added safe mode, compatible scaling, filtering and presentation controls. Added optional overlapping reads.
- Moved installations to `switch/CoffeePort/games/<Title>/`. The library distinguishes a legacy executable from a renamed folder. [Migration guide](docs/START.md#updating-a-port).

## 0.4.17–0.4.19

- Expanded the common services for audio, files, threads, profile, video and offline use.
- Added preflight checks, library-wide dependency analysis and reports for dynamic lookups.
- Added support for more atomics, GX2 state and zlib services.

## 0.4.11–0.4.16

- Improved ARM64 code generation, partial texture uploads, worker reuse, video startup, audio processing and shader preparation.
- Reduced redundant work in index conversion, GX2 submission and PowerPC translation.

## 0.4.4–0.4.10

- Refined the bilingual desktop, optional artwork, output selection and port metadata.
- Added local diagnostic history, GPU reports, file verification and a cache informed by past reads.
- Addressed missing scenery in a specific edition of Disney Epic Mickey 2.

## Earlier work

The project began as Nexo with one dedicated integration. A common runtime enabled automatic matching for other titles. CoffeePort added a redesigned interface, batch import, broader startup support and handling of larger translations.
