# Compatibility and troubleshooting

[Back to CoffeePort](../README.md)

CoffeePort checks three different things. The importer must be able to read a complete game, the compiler must resolve its dependencies, and the resulting port must run correctly on the console. The desktop report covers the first two. Hardware testing covers the third.

## What has run on Switch 2

These are observations from individual sessions reported by the project tester. The measured sessions used the **0.4.22 automatic runtime** or **0.1.9 dedicated runtime**. The figures describe samples collected during those runs. Different scenes, startup work and settings can change them substantially. The new 0.4.23 and 0.1.10 runtimes still need comparable hardware runs.

| Title | Observations | What still needs checking |
| --- | --- | --- |
| New Super Mario Bros. U + New Super Luigi U | Median of the recorded FPS samples was 59.9 on the dedicated runtime. | More levels, transitions and checkpoints. |
| DuckTales Remastered | The tester reported successful play. Median of the recorded FPS samples was 59.9. | Longer sessions, saving and returning to the game. |
| Batman: Arkham Origins | Two sessions had median FPS samples of 20.15 and 21.0. The first also recorded worker exhaustion. | Frame pacing and whether the worker issue recurs during longer play. |
| Deus Ex: Human Revolution – Director's Cut | One launch dipped to 4.5 FPS in an early sample. A separate launch stopped during shader compiler startup. The latest reported run settled near 30 FPS. | Repeat startup from a cold cache and compare the same gameplay section. |
| Disney Epic Mickey 2 | Earlier builds reached gameplay. A tester reported that scenery stopped disappearing after a fix, then reported a crash during an area change. | Confirm the affected transition on a current build. |

These reports cover parts of each game. No row establishes full completion or equivalent performance on another edition.

## Input formats

| What you have | What to select |
| --- | --- |
| Extracted base game | The parent of `code/`, `content/` and `meta/`. Keep the original RPX and metadata together. |
| WUA or ZArchive v1 | The `.wua`, `.zar` or `.zarchive` file. CoffeePort separates base games, updates and DLC. |
| WUD or WUX | A compatible image or numbered volume. If the local reader cannot open it, use an extracted game folder. |
| WUP or NUS | The installation folder with its complete metadata and content files. |
| ZIP, 7z, RAR, TAR or compressed stream | The complete archive or first volume. GZip, BZip2, XZ, LZMA and Zstandard are supported for compatible inputs. Keep each numbered part in the same folder. |
| Standalone RPX, RPL or WUHB | Use for inspection. An RPX can start translation. A standalone module or WUHB alone cannot produce a complete port. |

An update or DLC requires a base game. A different file extension does not convert an image. The desktop application checks the underlying data.

## Why a build stops

The automatic runtime implements a set of Wii U system functions. If a game requires an unsupported function or an additional executable module that cannot be loaded, CoffeePort records that dependency in the report. An entry in a reference index tells the compiler a symbol exists. The runtime still needs an implementation.

In **Diagnostics**, scan one project or the entire library. Check the first confirmed blocker and its module. You can scan the same project again after installing an updated engine. The compatibility scan leaves the original game and earlier builds intact.

## Controls and display

In the desktop **GamePad** page, select a supported title and choose TV, GamePad, picture in picture or side by side. Export the layout and merge its `switch` folder into the SD root. Compatible launcher profiles also offer screen layout settings.

| During gameplay | Action |
| --- | --- |
| L3 + R3 | Toggle the full GamePad view. |
| Handheld touchscreen | Touch the GamePad image. |
| Right stick and R3 | Aim and tap. Hold R3 to drag. |
| Hold L3 in a dual view | Return the right stick to gameplay. |

Support varies by title. The automatic runtime targets offline, single-player use. Camera input, Wii Remote infrared tracking, active tessellation and Nintendo online services are unavailable. Some audio effects are approximate.

## Startup and performance

Start with **Balanced**. On the first run, allow the file check to finish. Later runs can reuse the shader cache and prioritize previously accessed files. The PC can prepare known shaders ahead of time. A new combination of graphics states can still require compilation during gameplay.

To try **Max preload** on a compatible port, select the game, choose handheld or docked with **L/R**, open **Startup** and press **X**. On the **Load** row, press **Right** once from **Balanced** to select **Max preload**, then press **A** to save. Updating the launcher alone leaves an older port's runtime unchanged.

Max preload considers all content files for preloading and checks the available memory again after preparing shaders. If the planned cache would be too large, the runtime reduces it. Only complete files are cached. If the available heap is at most 2.5 GiB, maximum mode skips the content cache. On larger heaps, the reserve grows to 4.5 GiB. If allocation fails, the runtime retries with a smaller selection. Remaining data streams from the microSD. This can trade a longer startup for fewer reads during play. Choose **Balanced** to return to the default.

To compare settings, use the same scene in the same console mode and change one option at a time. Enable **Session report** and exit normally. **Last run** shows the most recent valid report. A forced close can prevent the final report from being written.

## Diagnose a problem

1. Note the title, edition, runtime version, console mode and the last action before the issue. The custom port version can differ from the runtime version.
2. On Windows, open **Diagnostics** and select the latest `.log` from `switch/CoffeePort/games/<title>/logs/`. Use **Read only** to inspect it first.
3. If CoffeePort recognizes a known issue, review the offered repair. It can use an existing verified update or rebuild from saved game data or a verified Full ZIP. Keep your previous version until you confirm the result.
4. For an unknown issue, save a short reproduction and a redacted excerpt. Remove personal paths and identifying details. Keep complete logs, saves, executable files, keys and game data private.

The fix history matches known conditions against the installed catalog. New solutions arrive with updates to CoffeePort. A log alone cannot add an unimplemented service.
