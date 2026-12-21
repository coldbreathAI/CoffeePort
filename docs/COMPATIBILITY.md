# Compatibility and troubleshooting

[Back to CoffeePort](../README.md)

CoffeePort checks three different things. The importer must be able to read a complete game, the compiler must resolve its dependencies, and the resulting port must run correctly on the console. The desktop report covers the first two. Hardware testing covers the third.

## Hardware reports

**Evidence boundary.** The measurements below are from earlier engines. The current automatic 0.4.23 and dedicated 0.1.10 still need comparable runs on a Switch 2. None of these reports establishes full completion.

| Title | Engine and observed behavior | Next check |
| --- | --- | --- |
| New Super Mario Bros. U + New Super Luigi U | Dedicated 0.1.9. Gameplay reported. Median 59.9 across 35 samples. | Profiles, transitions and checkpoints on 0.1.10 |
| DuckTales Remastered | Automatic 0.4.22. Gameplay reported. Median 59.9 across 47 samples. | Save, exit, reload and play a longer section |
| Batman: Arkham Origins | Automatic 0.4.22. Medians 20.15 and 21.0 across 82 and 73 samples. One run recorded repeated worker creation failures. | Repeat one route and compare frame pacing and worker counts |
| Deus Ex: Human Revolution – Director's Cut | Automatic 0.4.22. An early sample fell to 4.5. A separate start failed before the first frame. The final run had a median of 27.95 across 78 samples. | Count cold-start failures and compare the same scene |
| Disney Epic Mickey 2 | Earlier builds reached gameplay. Missing scenery improved in the tested edition. A later area transition crashed. | Reproduce the same transition on a current build |

Values are periodic text-log rates in frames per second from the GX2 counter. They are medians of intervals, not average displayed FPS. The sessions had different settings and scenes. No final presentation JSON was available for these runs. Use the [hardware test protocol](TESTING.md) to compare builds.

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

In the desktop **GamePad** page, select a supported title and choose TV, GamePad, picture in picture or side by side. Export the layout and merge its `switch` folder into the SD root. A specific launcher layout takes precedence. Choose **Game default** to use the desktop export.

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

**Known limitation.** When shader preparation reduces the available memory, the second selection only considers files retained in the first pass. An earlier discarded file could still fit. A synthetic [C++ example](https://github.com/coldbreathAI/CoffeePort/blob/review/coffeeport-0.4.23/native/tests/check_preload_reselection.cpp) reproduces a zero-byte reservation in both cold and warm plans. This is a host observation. Its effect on console performance is unknown.

To compare settings, use the same scene in the same console mode and change one option at a time. Enable **Session report** and exit normally. **Last run** shows a recent valid report. Reopen the launcher if a rescan still shows an older result. A forced close can prevent the final report from being written.

## Diagnose a problem

1. Note the title, edition, runtime version, console mode and the last action before the issue. The custom port version can differ from the runtime version.
2. On Windows, open **Diagnostics** and select the latest `.log` from `switch/CoffeePort/games/<title>/logs/`. Choose **Read only** before selecting the log to avoid starting a repair. This can still write a diagnostic report to the workspace.
3. If CoffeePort recognizes a known issue, review the offered repair. It can use an existing verified update or rebuild from saved game data or a verified Full ZIP. Keep your previous version until you confirm the result.
4. For an unknown issue, save a short reproduction and a redacted excerpt. Remove personal paths and identifying details. Keep complete logs, saves, executable files, keys and game data private.

The fix history matches known conditions against the installed catalog. New solutions arrive with updates to CoffeePort. A log alone cannot add an unimplemented service.
