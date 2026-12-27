# <img src="docs/images/icon.png" width="48" height="48" align="middle" alt=""> CoffeePort

CoffeePort builds Wii U game ports for Switch 2 from a Windows PC. It translates PowerPC code to ARM64 and provides a runtime for graphics, audio, input and saves. The optional launcher manages your game library and per-game settings on the console.

## Downloads

**[Desktop 0.4.36](https://github.com/coldbreathAI/CoffeePort/releases/download/v0.4.36/CoffeePort-Setup-0.4.36.exe)** · **[Launcher 1.4.2](https://github.com/coldbreathAI/CoffeePort/releases/download/v0.4.36/CoffeePort-Launcher-1.4.2.zip)** · [Release notes and checksums](https://github.com/coldbreathAI/CoffeePort/releases/tag/v0.4.36)

| Windows desktop | Switch 2 launcher |
|:---:|:---:|
| <a href="docs/images/desktop.png"><img src="docs/images/desktop.png" width="520" alt="CoffeePort desktop"></a> | <a href="docs/images/launcher.jpg"><img src="docs/images/launcher.jpg" width="520" alt="CoffeePort Launcher 1.4.1 game library on Switch 2"></a> |

## Quick start

You need Windows x64 with .NET Framework 4.8, your own game files and a Switch 2 homebrew environment that supports application mode. The installer includes the compiler.

1. Install CoffeePort and open **New port**.
2. Select a complete base game in a [supported format](docs/COMPATIBILITY.md#input-formats), choose an output folder and select **Create port**.
3. When **Package built** appears, extract the **Full** package on your PC. Merge its `switch/` folder into the microSD root. Install the launcher ZIP the same way, then open CoffeePort in application mode.

To return to the library on runtime 0.4.36, save first and hold **Plus and Minus** together on one controller for **two seconds**. Launcher 1.4.2 shows the shortcut for the selected game. For existing ports, [update the game’s runtime](docs/START.md#updating-a-port) to enable the shorter shortcut.

See [Getting started](docs/START.md) for the SD layout, controls and updating an existing library. If a build stops, open **View report** and check [Troubleshooting](docs/COMPATIBILITY.md#why-a-build-stops).

## Compatibility

Tested games include **New Super Mario Bros. U**, **DuckTales Remastered**, **Disney Epic Mickey 2**, **Batman: Arkham Origins** and **Deus Ex: Human Revolution – Director's Cut**. Compatibility varies by game edition and runtime version.

[Game compatibility and known limitations](docs/COMPATIBILITY.md#tested-games) · [Changelog](CHANGELOG.md)

## Development

Both build profiles share runtime 0.4.36. See [runtime coverage](docs/COMPATIBILITY.md#shared-runtime) and [open hardware checks](docs/COMPATIBILITY.md#tested-games).

The project includes the desktop app, native runtimes and launcher. Start with the [build guide](docs/BUILD.md) to run the app from source and prepare the development tools. The source checks can run without an SDK or game files; building a release requires the native toolchain and runtime kits described there.

- **[Architecture](docs/ARCHITECTURE.md)** — code layout and the build pipeline.
- **[Contributing](CONTRIBUTING.md)** — where to help, reporting problems and submitting changes.
- **[Testing](docs/TESTING.md)** — gameplay checks and performance comparisons on Switch 2.

## Credits

CoffeePort builds on [OunceWakerHD](https://github.com/PalindromicBreadLoaf/OunceWakerHD), [NSMBU-Recomp](https://github.com/nsmbu-recomp/nsmbu-recomp) and [Cemu](https://github.com/cemu-project/Cemu). See [Credits](docs/CREDITS.md) for their roles and the third-party notices.

[<img src="docs/images/ko-fi.svg" width="223" height="30" alt="Support CoffeePort on Ko-fi">](https://ko-fi.com/marcos21769)
