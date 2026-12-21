# Contributing

[CoffeePort](README.md) · [Build guide](docs/BUILD.md) · [Architecture](docs/ARCHITECTURE.md)

Contributions to the desktop app, runtime, launcher, documentation and translations are welcome. Bug reports and game testing are useful too.

## Where to start

| Area | Start here |
| --- | --- |
| Desktop interface | [gui.py](gui.py), [coffee_home.py](coffee_home.py), [coffee_views.py](coffee_views.py) and [coffee_theme.py](coffee_theme.py) |
| Importing, building and diagnostics | [core/](core/) |
| Runtime and game compatibility | [native/src/](native/src/) |
| Console launcher | [native/launcher/](native/launcher/) |
| Documentation and translations | [docs/](docs/) and [resources/](resources/) |

The [build guide](docs/BUILD.md) covers running the desktop and the Python source checks. Native work also needs the prepared SDK and runtime kits described there.

## Proposing a change

Open an issue to describe a bug or suggest a feature. For a larger change, outline the approach so we can discuss how it fits the project before you spend time implementing it.

Keep pull requests focused and explain the problem, the change and how you checked it. Follow the surrounding code and add a regression test when changing behavior. Run the tests relevant to your change; mention any console testing separately. The [hardware guide](docs/TESTING.md) is available for performance comparisons and game testing.

Write documentation and commit messages in English. Application translations live under `resources/`; keep their existing IDs and update the matching language entries together. If you change project or save locations, include a migration for existing installations.

Keep local builds, game data and personal logs out of commits, and preserve third-party notices.

## Reporting a bug

Include the CoffeePort version, the steps to reproduce the problem and what you expected to happen. A short error excerpt or screenshot often helps more than a full log.

For a game issue, include the title and edition, the runtime version inside the port, and whether you were playing handheld or docked. For a failed build, include the first error and any missing function names. For a performance problem, describe the scene and settings used.

Remove personal paths from logs and screenshots. Please keep game files, keys, saves and generated ports out of issue attachments.
