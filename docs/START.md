# Getting started

[CoffeePort](../README.md) · [Compatibility](COMPATIBILITY.md) · [Building from source](BUILD.md)

## Requirements

- A Windows x64 PC with .NET Framework 4.8 for the installer.
- A complete base game in a [supported format](COMPATIBILITY.md#input-formats).
- A Switch 2 homebrew environment that supports application mode.
- Enough free space on the PC and microSD card for the game and its generated port.

Download the Windows installer and optional launcher ZIP from the [latest release](https://github.com/coldbreathAI/CoffeePort/releases/latest). The compiler is included in the installer. GitHub's source archives are for development.

## First installation

1. Run the **CoffeePort Desktop** installer. Keep the default folder, choose **Browse…**, or enter a full path. Use an empty folder for a new copy or select an existing installation to repair it.
2. Open CoffeePort and choose your language in **Settings → Language**. For offline use on your PC, set **Settings → Game artwork → Local only** before importing. Automatic artwork may query Nintendo's catalog when a local image is missing.
3. In **New port**, select the folder containing `code/`, `content/` and `meta/`, or another supported input. Keep multipart archives together. Choose an output folder separate from the source and workspace.
4. Select **Create port**. CoffeePort identifies the edition and selects a runtime. Author and port version are optional labels for the homebrew menu.
5. When the result is **Package built**, open the output folder and extract the **Full** ZIP on your PC. If using the launcher, extract its ZIP as well. Merge the `switch/` folders into the microSD root.

If the build stops, open **View report** and follow [build troubleshooting](COMPATIBILITY.md#why-a-build-stops).

The resulting layout is:

| Path on the microSD card | Contents |
| --- | --- |
| `switch/CoffeePort/CoffeePort.nro` | Optional library launcher |
| `switch/CoffeePort/games/<title>/<title>.nro` | The game's executable |
| `switch/CoffeePort/games/<title>/game/` | Matching `code/`, `content/` and `meta/` folders |

Open CoffeePort in **application mode**. Press **R3** to refresh the library and **A** to launch the selected title. If direct launch is unavailable, open the game's own NRO in application mode.

The first launch may take longer while the game files are checked and known shaders are prepared.

## Updating a port

Back up the **whole title folder**, including `save/`, outside the library. Match the game's edition before applying an update: different editions can produce the same folder name.

| What you are installing | Package to use |
| --- | --- |
| A game for the first time, or missing game data | **Full** ZIP |
| A new runtime for the same game edition | **Update** ZIP; keep the existing data, saves and settings |
| A new launcher | Replace `switch/CoffeePort/CoffeePort.nro` from the launcher ZIP; keep `games/` |

Updating the desktop application or launcher does not replace the runtime inside existing ports. Create and install a matching game update when you want a newer runtime.

### Older layouts

- **Update needed:** create an update from the same edition on Windows. Move the entire title folder under `switch/CoffeePort/games/`, using the title directory from the new ZIP, then apply the update. Keep the old executable with your backup outside the library and check that an existing save loads.
- **Check folder:** compare the displayed directory with the package's expected path and verify the edition before renaming it.
- **Empty library:** check for an unextracted ZIP, an extra directory level, or an NRO without its matching game data.

## Profiles and loading

The launcher stores separate handheld and docked profiles. The game uses the profile for the console's physical mode at launch.

| Control | Action |
| --- | --- |
| **L / R** | Select the handheld or docked profile |
| **ZL / ZR** | Change tabs |
| **X** | Edit the selected profile |
| **A / B** | Save / cancel an edit |
| **−** | Change language |

To try **Max preload**, select the active profile, open **Startup**, press **X**, and change **Load** one step right from **Balanced**. Press **A** to save. This requires automatic runtime **0.4.23** or dedicated runtime **0.1.10** in the game.

See [startup and performance](COMPATIBILITY.md#startup-and-performance) for loading options, [controls and display](COMPATIBILITY.md#controls-and-display) for GamePad layouts, or the [launcher manual](../resources/en/launcher.txt) for all settings.

## Returning to the library

Save in the game and wait for the save indicator to disappear. Hold the buttons on one controller. Release early to cancel. The launcher reopens with the same game selected. Any unsaved progress is lost.

| Runtime in the game | Shortcut |
| --- | --- |
| 0.4.36 | Hold **Plus and Minus** for **2 seconds** |
| 0.4.31–0.4.34 | Hold **L, R, Plus and Minus** for **3 seconds** |

Launcher 1.4.2 shows the shortcut supported by the selected game. The four-button shortcut still works on the new runtime. To use the shorter shortcut on an older port, install a matching [game update](#updating-a-port).

Start the game through the launcher with NextLoad available. Starting the game directly keeps its original controls. If the microSD is busy, release the buttons and try again once saving finishes.

## Starting over

In **Library**, open the project menu and choose **Delete project**. You can
prepare a fresh build before confirming. To undo the move, open **Deleted projects**
and select **Restore**. This keeps the original game, saves and exported packages
in place and does not free disk space.

## Diagnostics

Use **Diagnostics** on Windows to scan compatibility, read logs and apply available repairs. Follow the [troubleshooting steps](COMPATIBILITY.md#diagnose-a-problem) for a failed build or a problem on the console.

[Desktop manual](../resources/en/desktop.txt) · [Input reference](../resources/en/formats.txt)
