# Compatibility and troubleshooting

[CoffeePort](../README.md) · [Getting started](START.md) · [Hardware testing](TESTING.md)

<a id="hardware-reports"></a>

## Tested games

These games are working on Switch 2:

| Game | Status |
| --- | --- |
| DuckTales Remastered | Working |
| Disney Epic Mickey 2 | Working |
| Batman: Arkham Origins | Working |
| Deus Ex: Human Revolution – Director's Cut | Working |

Results can vary by game edition and runtime version.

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
