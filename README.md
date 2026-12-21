<img align="right" width="82" alt="" src="coffee_assets/marca/CoffeePort.svg">

# CoffeePort

Build a Switch 2 homebrew application from a Wii U game on Windows. CoffeePort translates PowerPC code to ARM64 and links it with a runtime for graphics, audio, input and saves. The optional launcher organizes the resulting ports on your microSD.

[Español](docs/ES.md) · [Installation](docs/START.md) · [Game reports](docs/COMPATIBILITY.md) · [Build guide](docs/BUILD.md) · [Changelog](CHANGELOG.md)

| Desktop 0.4.23 · Windows x64 | Launcher 1.3.0 · Switch 2 |
|:---|:---|
| [![Desktop showing the drop area, output folder and build fields](docs/images/desktop.png)](docs/images/desktop.png) | [![Launcher showing the Max preload setting for a sample title](docs/images/launcher.png)](docs/images/launcher.png) |

*The desktop capture uses an empty workspace. The launcher was rendered on a PC with a sample title.*

## What you can do with this checkout

**This is a source snapshot.** The Windows installer, prepared runtime kits and console SDK are separate. A fresh checkout supports [29 checks with Python 3.13](docs/BUILD.md#source-checks). Building the installer requires the [maintainer environment](docs/BUILD.md#release-inputs).

- **Already have the installer?** [Build a first port](docs/START.md#first-installation) with a complete base game. Keep Full and Update packages private.
- **Updating an existing port?** [Check the edition and back up the title folder](docs/START.md#updating-a-port). The launcher and the game executable update separately.
- **Investigating a failure?** [Read the log without starting a repair](docs/START.md#diagnostics) or [report a reproducible issue](CONTRIBUTING.md).

## Compatibility

The automatic runtime is **0.4.23**. A dedicated runtime, **0.1.10**, matches one edition of New Super Mario Bros. U + New Super Luigi U. Compatibility depends on the executable and the services it calls. A successful build still needs a hardware test.

Earlier runs reached gameplay in five titles. Two have reports of major slowdowns, and one has an unresolved crash during an area change. [See the observations by title and engine](docs/COMPATIBILITY.md#hardware-reports) before choosing a test case. Comparable measurements for the current runtimes are pending.

## Development

[Architecture](docs/ARCHITECTURE.md) · [Testing on hardware](docs/TESTING.md) · [Credits and third-party notices](docs/CREDITS.md)

CoffeePort builds on OunceWakerHD, NSMBU-Recomp, Cemu and the devkitPro and homebrew communities. The repository excludes games, keys, saves and generated ports.
