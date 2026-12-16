<img src="coffee_assets/marca/CoffeePort.svg" alt="CoffeePort" width="72">

# CoffeePort

CoffeePort builds Switch 2 homebrew ports from a Wii U game you supply. The Windows app translates the game's PowerPC code to ARM64, links it with a runtime that provides Wii U services, and checks the resulting files. The Switch 2 launcher finds installed ports on your microSD and lets you manage their settings.

**Start with a complete base game.** CoffeePort checks each edition separately. A successful build confirms that the package passed the PC checks. [See the hardware reports and known limitations](docs/COMPATIBILITY.md) before choosing a title.

| Component | Version | Runs on |
| --- | --- | --- |
| CoffeePort Desktop | 0.4.23 | Windows x64 |
| CoffeePort Launcher | 1.3.0 | Switch 2 |
| Automatic runtime | 0.4.23 | Included in compatible ports |
| Dedicated runtime | 0.1.10 | Included for one matching game edition |

This repository contains source code and documentation. Games, keys, generated ports and personal libraries stay outside the repository. [Building from source](docs/BUILD.md) requires additional development files.

## Create your first port

You need a Windows x64 PC, a Switch 2 set up to run homebrew in application mode, and a microSD with room for the extracted game. The packaged Windows app includes its compiler. The interface opens in English. Choose **Settings → Language** for Spanish.

1. In **New port**, select the folder containing `code`, `content` and `meta`, or choose a [supported input](docs/COMPATIBILITY.md#input-formats). Keep multipart archives together.
2. Choose an **Output folder** outside the source game. Author and port version are optional labels for the console menu. CoffeePort selects the runtime automatically.
3. Select **Create port**. If the result stops at **Missing functions** or **ARM64 library**, open **View report** to see what prevented packaging.
4. When you see **Package built**, open the output folder. For a first installation, extract the **Full** ZIP on your PC. It already contains the executable and game data. Use **Update** only for an existing installation of the same edition.
5. Extract the launcher ZIP separately. Merge the `switch` folder from each extracted package into the **root of the microSD**. Keep the existing contents of the card.

The launcher ships with an empty `games` directory. After one installation, the layout should look like this.

```text
switch/
└── CoffeePort/
    ├── CoffeePort.nro
    └── games/
        └── Example Title/
            ├── Example Title.nro
            └── game/
                ├── code/
                ├── content/
                └── meta/
```

Open **CoffeePort** from homebrew. The library scans `switch/CoffeePort/games/` on startup. Press **R3** to rescan, then **A** to play. If your homebrew host lacks NextLoad support, open the game's own NRO directly. The first launch can take longer while the runtime checks files and prepares shaders.

## Manage games and saves

Keep the title folder name chosen by CoffeePort. Each executable expects its own directory. Back up the entire folder before updating, especially `save/`. Keep different editions separate even if their folder names match.

- **Update needed** means an older executable still expects a different SD location. Generate an update for the same edition on Windows, move the complete installation into `games/`, match the folder name inside the new ZIP, then apply the update. Keep the previous NRO with your backup outside the library.
- **Check folder** shows the name the executable expects. Check the edition before renaming the whole folder.
- **Empty library** usually means a ZIP, an extra enclosing directory or a loose NRO was copied into `games/`. Check the example above. Each title needs its executable and the `game/` directory together.

For compatible games, use **L/R** to select a handheld or docked profile, **X** to edit it, **ZL/ZR** to change tabs and **A** to save. The runtime reads the profile for the console's physical mode at launch. Press **−** to switch the launcher's language.

**Balanced** is the default loading option. To try keeping more game data in RAM, open **Startup**, press **X**, move **Load** one step right to **Max preload** and press **A**. This option needs a compatible runtime in the game itself. It may increase startup time.

## What changed in this build

- The launcher now shows loading choices and hides controls that older dedicated builds cannot use. The Windows application, installer and homebrew menu share one original icon.
- The automatic runtime spaces out failed worker creation attempts to prevent a busy retry loop. Both runtimes check the shader compiler before starting its helpers.
- The FPS display samples presented frames twice a second. Session reporting and the counter can be switched on separately.
- The local catalog tracks tested changes by runtime and version. A new log can identify a known issue. Adding an implementation still requires code, a regression test and a verified build.

## Where to go next

- [Compatibility and troubleshooting](docs/COMPATIBILITY.md) covers supported formats, GamePad controls, preload settings and how to interpret a log.
- [Build and test guide](docs/BUILD.md) explains what you can run from a source checkout and which steps need a prepared build environment.
- [Credits and third-party components](docs/CREDITS.md) traces the compiler, renderer, platform libraries and interface assets.

Keep both Full and Update packages private. Even an update can contain translated game code and artwork from your copy.
