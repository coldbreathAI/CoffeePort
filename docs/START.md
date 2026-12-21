# Installation and updates

[CoffeePort](../README.md) · [Input formats](COMPATIBILITY.md#input-formats) · [Building from source](BUILD.md)

You need the Windows x64 installer, a complete base game you supply, a Switch 2 homebrew environment that supports application mode and enough free space for the extracted game. Get the installer and optional launcher ZIP from [Releases](https://github.com/coldbreathAI/CoffeePort/releases/tag/v0.4.24). The source archives contain the code only.

## First installation

1. Run the **CoffeePort Desktop** installer. Windows needs .NET Framework 4.8. Keep the default folder, use **Browse…** or type a full path such as `D:\Apps\CoffeePort`. Choose an empty folder for a new copy or select the existing folder to repair it. The compiler is included. Select your preferred language in **Settings → Language**.
2. If you want to work entirely offline, select **Settings → Game artwork → Local only** before importing. Automatic artwork is enabled by default. It can look up the product code in Nintendo's catalog when local images are missing.
3. In **New port**, select the directory containing `code/`, `content/` and `meta/` or a [supported input](COMPATIBILITY.md#input-formats). Keep multipart archives together. Select an output directory separate from the source and workspace.
4. Choose **Create port**. Author and port version are optional menu labels. CoffeePort selects a runtime. If the result is **Missing functions** or **ARM64 library**, open **View report** to find the blocker.
5. For **Package built**, open the output folder. Extract **Full** on your PC. Extract the launcher ZIP separately if you use it. Merge their `switch/` directories into the microSD root. Preserve the existing contents.

```text
switch/CoffeePort/
├── CoffeePort.nro
└── games/
    └── Example Title/
        ├── Example Title.nro
        └── game/
            ├── code/
            ├── content/
            └── meta/
```

Open CoffeePort in application mode. **R3** scans the library and **A** starts the selected title. If the host lacks NextLoad support, start the game's own NRO directly. The first run may take longer while files are verified and known shaders are prepared.

## Updating a port

Desktop 0.4.24 installs alongside 0.4.23. Both versions use the same preferences and workspace. To update the launcher alone, replace `switch/CoffeePort/CoffeePort.nro` with the one from the new launcher ZIP. Leave `games/` in place.

Back up the **whole title folder**, including `save/`, outside the library. Compare the edition and folder names first. Two editions can produce the same name. When in doubt, keep the installations separate and stop before merging files.

| What changed | What to install |
| --- | --- |
| First installation or missing game data | The Full ZIP, with a matching executable and data |
| New game runtime for the same edition | Its Update ZIP, keeping data, saves and settings |
| Launcher only | The launcher ZIP. Existing ports keep their own runtime |
| Older layout or an unexpected folder name | Follow the migration instructions below before applying an update |

**Update needed** indicates a legacy path. Create an update from the same edition on Windows. With a backup already made, move the entire installation under `switch/CoffeePort/games/`, use the exact title directory from the new ZIP, then apply the update. Keep the old executable with the backup outside the library. Verify that an existing save loads before retiring that backup.

**Check folder** shows the directory expected by the executable. Verify the edition before renaming anything. For an empty library, look for a nested ZIP, an extra directory level or a loose NRO without its data.

## Profiles and loading

Use **L/R** to select the handheld or docked profile, **ZL/ZR** to change tabs, **X** to edit, **A** to save and **B** to cancel. **−** changes language. The game reads the profile for the physical mode at launch. A specific screen layout overrides the PC export. Select **Game default** to use the exported layout.

Start with **Balanced**. To try **Max preload**, select the active profile and open **Startup → X → Load**. Move one step right from Balanced and save with **A**. This needs automatic 0.4.23 or dedicated 0.1.10 in the game. [Read the memory limits](COMPATIBILITY.md#startup-and-performance) before comparing modes. The [launcher manual](../resources/en/launcher.txt) covers all presets, controls and cache backups.

## Diagnostics

Use **Diagnostics → Read only** to review a log without initiating a repair. CoffeePort may still write a report to the workspace. Dropping a log into the window or choosing **Open logs** can start the repair flow. An update or rebuild can apply a known fix. Unknown dependencies still require engineering work.

For a hardware report, follow the [test protocol](TESTING.md). Share a short redacted excerpt. Both package types can contain translated code and artwork from your own copy.

[Desktop manual](../resources/en/desktop.txt) · [Input reference](../resources/en/formats.txt) · [Troubleshooting](COMPATIBILITY.md)
