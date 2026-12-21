# Working on CoffeePort

[Project overview](README.md) · [Source checks](docs/BUILD.md#source-checks) · [Hardware testing](docs/TESTING.md)

## Report a problem

Describe one reproducible issue at a time. Include the following details where relevant.

- Desktop version, **runtime version inside the game**, launcher version and physical console mode.
- Title, region and edition, or the smallest synthetic input that reproduces the problem.
- Last successful stage, reproducible steps, expected behavior, observed result and frequency.
- For performance, include the scene, settings, cache state, sample count and measurement source.
- For a failed build, include the first unresolved service or first error and a short redacted excerpt.

Remove user names, paths and device identifiers. Keep game data, executable code, keys, saves, raw logs, SDKs and generated packages out of reports. Even an Update ZIP can contain translated code.

## Make a change

Write repository documentation and commit messages in English. Keep translated application guides in the matching language directory under `resources/`.

1. Reproduce the issue with a synthetic fixture where possible. Identify whether the change belongs in the desktop, the launcher, the automatic runtime, the dedicated runtime or both runtimes.
2. Fix the source that produces the behavior. Preserve existing project files, imports and save locations. Include a migration plan for any layout change.
3. For an engine change, rebuild the affected kit and inspect its manifest before updating [edition pins](core/edition.py). Match a repair rule to specific evidence. A generic GPU failure or pause alone cannot establish a cause.
4. For a tracked fix, retain prior IDs, state the affected version and scope, and pair the [English entry](core/knowledge_catalog.json) with its [Spanish translation](resources/es/catalog.json) using the same ID. Add a regression test. Use `repair`, `diagnostic` or `improvement` to reflect what the code does.
5. Follow the [build guide](docs/BUILD.md). Resealing is a release operation for reviewed changes. Never reseal just to hide a checkout mismatch. Report which checks ran in a source checkout, a prepared environment and on hardware.

Do not commit local build directories, personal diagnostics or media from a game. Use a sample workspace for screenshots and retain third-party notices.
