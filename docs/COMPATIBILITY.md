# Compatibility and troubleshooting

[CoffeePort](../README.md) · [Getting started](START.md) · [Hardware testing](TESTING.md)

<a id="hardware-reports"></a>

## Tested games

The following games ran on Switch 2 in earlier tests. These are historical results. Each runtime and game edition needs its own check.

| Game | Status |
| --- | --- |
| New Super Mario Bros. U | Working |
| DuckTales Remastered | Working |
| Disney Epic Mickey 2 | Working |
| Batman: Arkham Origins | Working |
| Deus Ex: Human Revolution – Director's Cut | Working |

Two issues reported with runtime 0.4.32 still need a console retest.

| Game | Retest |
| --- | --- |
| Super Mario 3D World | Finish World 1 and enter the next world. The previous build closed during the transition. |
| Ninja Gaiden 3: Razor’s Edge | Enter gameplay from the menu. The menu renders, but the game scene was black. |

## Input formats

| What you have | What to select |
| --- | --- |
| Extracted base game | The parent of `code/`, `content/` and `meta/`. Keep the original RPX and metadata together. |
| WUA or ZArchive v1 | The `.wua`, `.zar` or `.zarchive` file. CoffeePort separates base games, updates and DLC. |
| WUD or WUX | A compatible image or numbered volume. If the local reader cannot open it, use an extracted game folder. |
| WUP or NUS | The installation folder with its complete metadata and content files. |
| ZIP, 7z, RAR, TAR or compressed stream | The complete archive or first volume. GZip, BZip2, XZ, LZMA and Zstandard are supported for compatible inputs. Keep each numbered part in the same folder. |
| Standalone RPX, RPL or WUHB | Use for inspection. An RPX can start translation. A standalone module or WUHB alone cannot produce a complete port. |

Updates and DLC require the matching base game.

## Why a build stops

Open **View report** to find out what stopped the build.

| Result | Meaning |
| --- | --- |
| **Missing functions** | Required functions or modules could not be resolved. Their names and the build stage appear in the report. |
| **ARM64 library** | Translation produced an intermediate library, not a launchable port. |
| **Package built** | The port is ready to copy to the microSD card. |

Use **Diagnostics** to scan a project or your library. After updating CoffeePort, scan again to check whether the missing dependencies are now available. Some games still need runtime support or changes to the recompiler.

## Controls and display

In the desktop **GamePad** page, select a supported title and choose TV, GamePad, picture in picture or side by side. Export the layout and merge its `switch/` folder into the microSD root. A layout chosen in the launcher takes precedence; **Game default** uses the desktop export.

| During gameplay | Action |
| --- | --- |
| **L3 + R3** | Toggle the full GamePad view |
| Handheld touchscreen | Touch the GamePad image |
| Right stick and **R3** | Aim and tap; hold R3 to drag |
| Hold **L3** in a dual view | Return the right stick to gameplay |

Support varies by title. The automatic runtime targets offline, single-player use. Camera input, Wii Remote infrared tracking, active tessellation and Nintendo online services are unavailable. Some audio effects are approximate.

## Startup and performance

The first launch checks the game files and prepares known shaders. Later launches reuse the shader cache and prioritize previously accessed files. New graphics states may still need shader compilation during play.

**Balanced** is the default. **Max preload** uses more available RAM for game files, which can reduce microSD reads at the cost of a longer startup. Files that do not fit continue to stream from the card. The benefit varies by game. See [profiles and loading](START.md#profiles-and-loading) to change the setting.

To compare modes, use the same scene and console mode. Enable **Session report**, exit the game normally, then open **Last run** in the launcher. If the result has not refreshed, rescan or reopen the launcher. The [testing guide](TESTING.md) covers more detailed comparisons.

## Diagnose a problem

1. Note the game, edition, runtime version, handheld or docked mode, and what happened. The runtime version can differ from the custom version label on a port.
2. On Windows, choose **Diagnostics → Read only** and open the latest `.log` from `switch/CoffeePort/games/<title>/logs/` to generate a report.
3. Choose **Open logs**, or drop a log into the window, to enter the repair flow. If a repair is available, review it and keep the previous build until the updated port works. Repairs can use an update or rebuild from your existing game data or Full ZIP.
4. If the issue remains, include the report and steps to reproduce it when opening an issue. Remove personal paths and keep game files, keys and saves private.

## Shared runtime

Desktop links the same runtime, service registry and shader compiler for every profile. The European combo edition also loads a small module for its exact executable checksum. Its existing content mapping and save directories stay in place. A new desktop installation leaves existing console binaries unchanged.

For an earlier **Missing functions** result, open **Library**, refresh the project and choose **Resume port** when available. Builds still validate the translated archive, dependencies and symbols before creating a package.

Run `python tools/service_coverage.py` with the pinned runtime installed in the source tree to review pending functions by library. Add `--json` for names and available declarations. This offline inventory reads no game or project files. It counts exact function matches in the bundled WUT index. Aliases, disconnected services and partially implemented calls can match. The counts do not measure playable games.

Coroutines resume on the same thread. Rollback discards open staged writes for the requested volume. Already committed files are unchanged. The local diary reports this session only. Online accounts and scheduled network jobs are unavailable. AX compression uses a host curve without writing an undocumented table into guest memory.

## Checking a missing import

The linker compares both the module and the exact symbol. Direct bindings, audio aliases and
adapters all satisfy the linker. The build report identifies adapters that can return a device,
system, network or filesystem error. A linked import alone says nothing about frame rate or stability.

The local profile has one title, fixed memory windows and no external application switcher.
Guest idle preferences and display settings last for the current process. The GamePad LED is
virtual. Raw device requests cannot open host devices. Background callbacks are registered
but never fired during foreground play. Video boundary detection covers Annex B streams and
does not reconstruct all interlaced picture boundaries. An untimed MP queue wait has a
30-second safety limit. The mixer uses a shared CPU renderer at 32 or 48 kHz.

To investigate unresolved names without any game files, run
`python tools/service_research.py references path/to/runtime.json evidence.json`.
Place the three pinned public source archives in the references folder using the names in
the script. The report distinguishes explicit WUT linker labels, candidate host signatures,
registrations, mentions and names without matches. A host argument count is a lead only.
Where the qualified name can be parsed, the decoded field records explicit parameters.
A method can also have an implicit object or output pointer. Verify the return convention,
guest argument layout, output widths and error behavior before registering a symbol.

## Build checks

Before writing either ZIP, CoffeePort compares the shader sources, native programs and
preload index in the linked executable with the build inputs. A mismatch stops the build.
Standalone GFD checks inspect dimensions and payload sizes. Unsupported layouts and
incomplete scans appear as warnings. A failed shader compiler batch can be split once
and retried, subject to the time and memory limits.

The report summarizes imported sessions with the same profile and executable digest.
Session averages describe earlier builds. Check actual frame pacing, transitions,
lighting and texture rendering on the target hardware.

## Local services

The memory pool supports one active mapping per physical page. Configuration changes,
network profiles and permission overrides are process-local. There is no physical
network lease, external IOS peer or remote speaker transport. SMD queues accept guest
buffers and check bounds. Devices and launch requests outside the local environment
may still return an error. User configuration callbacks run on the calling thread.
OSScreen uses independent TV and GamePad buffers and a built-in ASCII font.

## In-game compression and service limits

Games can compress and decompress LZMA and LZMA2 data in one call or through
streams. The runtime keeps up to 32 live decoders. Dictionaries must fit in
mapped guest memory. Probability trees use the guest's big-endian layout.
A copied record can move an active decoder or resume a matching snapshot in
an independently allocated decoder. Restoring arbitrary private state after
the source session ends remains unsupported.

The single-threaded encoder uses native working memory with a shared 512 MiB
budget. Guest callbacks provide the stream buffers and receive progress and
cancellation requests. The guest layout follows the [LZMA SDK](https://www.7-zip.org/sdk.html)
9.20 interface. The codec in `native/src/hle/lzma_sdk` uses Igor Pavlov's
public-domain [25.01 C sources](https://github.com/ip7z/7zip/tree/25.01/C).
An explicit handle cast in `LzmaEnc.c` allows compilation as C++.

The keyboard uses channel 0 in the foreground. Printable text uses a basic
US layout. Switching away clears queued events and suppresses keys held on
return. The KPR queue accepts direct 16-bit text. Regional
composition is unavailable. The scheduler tracks independent pause reasons.
Socket buffer registration supports waiting, cancellation and shutdown. An offline socket
session consumes no packet buffers and sends no network traffic.

Translated calls can restore a saved continuation on the same thread while
its caller is live. Known import pointers and direct tail calls can use the
same path. Arbitrary jumps and cross-thread restores remain unsupported.
Counters report selected translated operations and estimated cycles. The mixer exposes the most recent TV
audio frame and applies software effects on three auxiliary buses. Its timing
and effect parameters can differ from the hardware.

Stream-out supports float32 and 8-bit attributes, instancing and independent
step rates for point, line and triangle lists of up to 65,536 total vertices.
Shader arithmetic, branches, geometry stages and primitive restart are outside
that path. Scan-buffer queries track configured surfaces. Capture callbacks
report events without recording a hardware command stream.

## Shader preparation

The Windows build looks for reusable shaders in GFD files and pixel programs in SHARCFB archives. Scanning has time, size and nesting limits. A prepared shader is a candidate until it matches the exact variant requested on the console. New effects may still pause on first use.

The shared engine keeps existing compatible cache entries. If a translation record is incomplete or its layout exceeds the renderer limits, the engine translates that variant again. Raster outputs and stream-out buffers use separate locations when they would otherwise overlap. The renderer still cannot write captured vertices back to guest memory.

A desktop upgrade leaves existing ports on their original engine. Check the engine version in the launcher after applying a port update. When investigating a crash, check whether the session report contains an exception. A slow final frame on its own does not identify a cause.
