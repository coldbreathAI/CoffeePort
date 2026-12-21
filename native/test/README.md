# Automatic runtime tests

[`smoke_auto.py`](smoke_auto.py) rebuilds a trusted CoffeePort translation for Linux x86-64 and counts draw commands and buffer swaps. It uses simulated input and temporary saves. The Windows installer does not include this development harness.

## Run the Linux smoke test

Use Python 3.11 or later, Clang 21, g++, zlib and the reference source tree used to build the runtime. Set the following shell variables to directory paths and run the command from the repository root.

| Variable | Required contents |
| --- | --- |
| `PROJECT` | A project for the automatic runtime with `manifest.json` and `Codigo/` |
| `GAME` | The matching game with `code/` and `content/` |
| `REFERENCE` | The reference checkout containing `runtime/third_party/` |

```sh
python3 native/test/smoke_auto.py "$PROJECT" "$GAME" "$REFERENCE" --swaps 600 --jobs 4
```

The script checks the title ID, RPX digest and generated source files before compiling. It uses a temporary copy of the runtime with the Switch work queue and 16 MiB stacks. It reads the game from the supplied directory and removes temporary saves when the test ends. Use fresh saves, identical game data and the same swap count when comparing builds.

## Interpret the result

Choose a positive multiple of 60 for `--swaps`. The test requires draw commands and the requested number of swaps. It fails on an early exit, an invalid user surface or a thread creation failure.

If the draw count stays constant for at least half the sample, the script reports `INDETERMINATE`. A stable menu can produce the same pattern. With `--require-progress`, this result returns exit code 3.

The harness counts commands without rendering the image. Verify graphics, sound, physical controls, game progress, performance and stability separately using the [hardware test protocol](../../docs/TESTING.md).

## Other checks

| Check | Purpose and inputs |
| --- | --- |
| [`check_port.py`](check_port.py) | Validates the dedicated Mario + Luigi U build, its executable and package layout. Takes a prepared project and optional earlier Full ZIPs for comparison. |
| [`check_csv.py`](check_csv.py) | Tests the dedicated CSV reader with a synthetic fixture. An optional translated `code_013.c` also exercises the original reader. Requires a C compiler. |
| [`h264_guest.py`](h264_guest.py) | Drives a compiled decoder test with generated clips. See the [H.264 build and test guide](../H264.md). |
| [`gx2_copy_surface.sh`](gx2_copy_surface.sh) | Checks surface copies with the reference graphics sources. Set `WW` to the reference checkout and provide the Linux C++ build dependencies. |

The Python tests in [`tests/`](../../tests/) also build selected fixtures from [`native/tests/`](../tests/). Follow the [build guide](../../docs/BUILD.md) to choose checks that match the available environment.

## Retained regression fixtures

The original Mario + Luigi U integration exposed an indirect-branch bug when entering Acorn Plains-1. The relocation describing a 16-entry branch table was 46 bytes before the table, beyond the former 40-byte search window. The corrected detector follows the address and control flow while preserving independent call targets.

[`tests/test_jump_tables.py`](../../tests/test_jump_tables.py) exercises this case and related edge cases with synthetic input. Use it for current translator regression checks.

[`branch_4136.c`](branch_4136.c) and [`branch_4136.sh`](branch_4136.sh) retain the original comparison against the 0.1.0 and 0.1.1 ARM64 objects. The dedicated headless sources retain the earlier loading and save fixtures. These require legacy translations, binaries and a prepared host environment that are not distributed here; they are reference fixtures, not a reproducible fresh-checkout test suite.
