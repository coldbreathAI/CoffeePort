# <img src="docs/images/icon.png" width="48" height="48" align="middle" alt=""> CoffeePort

Build Switch 2 homebrew ports of Wii U games on Windows. CoffeePort translates PowerPC code to ARM64 and links it with a runtime for graphics, audio, input and saves. The optional launcher manages your library on the microSD card.

**[Download for Windows](https://github.com/coldbreathAI/CoffeePort/releases/download/v0.4.24/CoffeePort-Setup-0.4.24.exe)** · **[Download the launcher](https://github.com/coldbreathAI/CoffeePort/releases/download/v0.4.24/CoffeePort-Launcher-1.3.1.zip)** · [Release notes and checksums](https://github.com/coldbreathAI/CoffeePort/releases/tag/v0.4.24)

| Desktop 0.4.24 · Windows x64 | Launcher 1.3.1 · Switch 2 |
|:---|:---|
| <a href="docs/images/desktop.png"><img src="docs/images/desktop.png" alt="Desktop with the drop area, output folder and build fields" width="520"></a> | <a href="docs/images/launcher.jpg"><img src="docs/images/launcher.jpg" alt="CoffeePort Launcher on Switch 2 in handheld mode, showing the library and startup settings" width="520"></a> |

## Getting started

1. Install CoffeePort on a Windows x64 PC. The installer includes the compiler. You supply a complete base game in a [supported format](docs/COMPATIBILITY.md#input-formats).
2. In **New port**, choose the game and a separate output folder, then select **Create port**. If the build stops, use **View report** to identify the missing dependency.
3. Extract the **Full** package and the launcher ZIP on your PC. Merge their `switch/` folders into the microSD root. Launch CoffeePort in application mode.

Already have a library? [Back up the title folder and check the edition](docs/START.md#updating-a-port) before applying an update. Replacing the launcher leaves each game's runtime unchanged.

[Installation and controls](docs/START.md) · [Diagnostics](docs/START.md#diagnostics) · [Changelog](CHANGELOG.md)

## Compatibility

Earlier builds reached gameplay in five titles. Two showed major slowdowns and one crashed during an area transition. The [game reports](docs/COMPATIBILITY.md#hardware-reports) list the tested versions and remaining issues.

The current runtimes are **0.4.23** for automatic ports and **0.1.10** for a specific edition of New Super Mario Bros. U + New Super Luigi U. Both still need comparable tests on hardware.

## Development

A fresh checkout supports [33 checks with Python 3.13](docs/BUILD.md#source-checks). Building the installer also requires the [prepared SDK and runtime kits](docs/BUILD.md#release-inputs).

[Architecture](docs/ARCHITECTURE.md) · [Hardware testing](docs/TESTING.md) · [Contributing](CONTRIBUTING.md) · [Credits](docs/CREDITS.md) · [Third-party notices](resources/THIRD_PARTY_NOTICES.txt)

Keep game data, keys, saves and generated ports private.

[<img src="docs/images/ko-fi.svg" width="223" height="30" alt="Support me on Ko-fi">](https://ko-fi.com/marcos21769)
