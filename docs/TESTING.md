# Testing on Switch 2

[CoffeePort](../README.md) · [Compatibility](COMPATIBILITY.md#tested-games) · [Reporting issues](../CONTRIBUTING.md)

For checks that run on a PC, see the [build guide](BUILD.md#source-checks) and [native test harness](../native/test/README.md).

## Gameplay checks

Use a separate copy of the title folder when comparing builds, and back up your saves. Note the game edition, runtime version, launcher version and handheld or docked mode. The port's custom menu label is separate from its runtime version.

1. Start the game and reach gameplay. Record any failed starts or unusually long loading screens.
2. Check graphics, sound, controls and the GamePad view where the game uses it.
3. Change areas or levels and try the action affected by the change being tested.
4. Save, exit normally, restart and load the save.

Report the route and result, including where a problem occurs and whether it happens every time.

## Performance comparisons

Keep the scene, save point, console mode and output settings the same. Change one option at a time and repeat the route for each configuration. Record the first launch separately from runs with populated caches.

Enable **Session report** and exit normally to write `logs/metrics-*.json`. A forced close may leave only the text log. For a loading comparison, start with **Balanced**, then repeat with **Max preload**. Test the FPS overlay separately if you are measuring its cost.

Useful measurements include:

- Time to gameplay and the number of failed starts.
- Presentation frame times, p95/p99 values and spikes above 50 ms.
- Reads from the microSD and RAM cache, and shader preparation time.

Keep the individual runs so a change can be checked against the same scene later.

## Logs and measurements

The `[dk]` text counter reports a periodic GX2 frame rate. It does not measure the same thing as average presented FPS. Use the session JSON for presentation frame times and state which counter you are reporting.

If **Last run** shows an older result after a rescan, reopen the launcher and check the report on the card. Settings in an existing report describe that session, even if the current profile has changed.

Include the relevant excerpt when [reporting an issue](../CONTRIBUTING.md). Remove personal paths and keep game files and saves out of the report.

## Preload regression case

The [preload reselection check](../native/tests/check_preload_reselection.cpp) reproduces a cache-selection issue on the host: after the memory budget shrinks, the second pass can ignore a smaller file discarded by the first. The cache may then be empty even though that file would fit.

To investigate its effect on the console, compare **Balanced** and **Max preload** using the same scene and save. Record startup time, memory use and microSD reads.
