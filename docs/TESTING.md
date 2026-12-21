# Hardware test protocol

[CoffeePort](../README.md) · [Existing observations](COMPATIBILITY.md#hardware-reports) · [Issue reports](../CONTRIBUTING.md)

A result belongs to one game edition, one executable and one scene. Preserve the previous installation and use separate backups for data and saves. Never merge two identically named editions.

## Compare one change

1. Record the title, region, revision, runtime version, launcher version, physical mode, active profile, output settings and test route. Check the actual runtime in the game. A custom menu version can be misleading.
2. Run the same route at least three times per configuration. Keep the scene, save point, console mode, duration and FPS overlay setting constant. Alternate configurations. Report first starts separately from runs with caches already populated.
3. Start with **Balanced**. To evaluate loading, change only **Load** to **Max preload**. To measure overlay cost, make a separate pair of runs with identical loading settings.
4. Enable **Session report** for both sides. Exit normally and verify the new `logs/metrics-*.json` file. Record missing reports and failed starts. A forced exit can leave only a text log.
5. Compare time to play, presentation intervals, p95 and p99 in milliseconds, spikes above 50 ms, bytes read from SD and RAM, shader work and whether a previous save reloads. Report how many runs finished. Keep the individual values.

| Title | Most useful next check |
| --- | --- |
| Mario + Luigi U | Test profiles on 0.1.10. Enter a level, cross a checkpoint and reload a save. |
| DuckTales Remastered | Test 0.4.23 through a level change, a normal exit and a restart. |
| Batman: Arkham Origins | Repeat the same route. Compare presentation spikes and failed worker creation attempts. |
| Deus Ex: Human Revolution | Separate a cold first start from subsequent starts. Count compiler failures even before the first frame. |
| Disney Epic Mickey 2 | Repeat the reported area transition. Record missing scenery and crashes as separate outcomes. |

## Read the evidence correctly

The text line beginning with `[dk]` reports a periodic GX2 frame rate. A median of these rates is different from mean presented FPS. Frames held back by the presentation policy can affect the two counters differently. A missing JSON report leaves presentation percentiles unknown.

The launcher considers up to 64 recent report candidates, each at most 32 KiB. If a rescan shows stale data, reopen the launcher and confirm the file on the card. The displayed profile may differ from the profile used for an earlier report.

Share the settings, route and redacted measurements only. [Report an issue](../CONTRIBUTING.md) with the smallest reproducible case.
