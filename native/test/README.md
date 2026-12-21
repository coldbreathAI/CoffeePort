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

## Historical tests for Mario + Luigi U

These notes describe the Nexo prototype. The original tests used local files outside this repository. In particular, `check_release.py` depends on the missing `bundle.py`. For current builds, follow the [build guide](../../docs/BUILD.md).

### Acorn Plains-1 crash in 0.1.0

Both console crashes had the same target (`02836388`) and link register (`02836334`). A table of 16 branch instructions followed `02836380`. The low-immediate relocation was 46 bytes before the table, beyond the original 40-byte search window. The revised detector recognizes an address formed earlier and checks how `mtctr` and `bctr` use it. It preserves call entry points and independent pointers.

The corrected translation was stored in `local/native/regen-011`. The prototype reused unchanged objects from 0.1.0. Its `port.py prep` step verified both translations and replaced `code_059.o`, `table.o` and the units containing hooks. The function count fell to 86,431 because all 16 branches now belong to `028362A8`. The NRO retained all 456 function imports.

The original WSL run of [`branch_4136.sh`](branch_4136.sh) used Bash, the Linux SDK in `DEVKITPRO` and `devkitA64/bin` on `PATH`. The environment variables `W`, `CODE` and `BUILD` pointed to the `WiiU-Switch2` project, the original translation and the test directory respectively.

The script compared the old object with the ARM64 object from 0.1.1. Each QEMU run used test registers and memory and executed the function up to its first external call. Stubs checked the target and return address for each case, along with PC, LR, CTR, r3 and r4 on the old path. The original run saved 32 results in `local/native/qa/branch_4136.log` for `--traces`.

### Linux loading and save tests

The WSL Ubuntu 24.04 harness ran in `~/.local/share/nexo/mario/host`. Its `host.a` contained the x86-64 translations, six adjusted units and `table.c`. The entry point in `head.cpp` used the RPX startup code, scheduler, file and save services, GX2 commands and surface calculations. Command processing stopped in `null_render.cpp`. Audio and controller input were simulated. The NRO excluded the host test files.

1. The first run used `headless.cpp` and `null_render.cpp`. Simulated A and + presses created a separate test save in `pilot`.
2. The second run used `headless_level.cpp` and `null_render_level.cpp` under the same build names. From `nextlevel`, it loaded a copy of `rp_savedata.dat` from the first run. A, Right and Y tested the transition into gameplay. The WSL copy of `hle/fs.cpp` recorded file opens with `LOG`. The NRO logged fewer details to limit microSD writes.

The WSL binary `run/test` was configured for the second run. To repeat it in that environment, create a fresh test directory, link `game` to the extracted game directory, copy the test save from `pilot` to `save/common` and run the binary there. Keep console saves separate. The files `cc`, `ccgx` and `lnk` record the original build options. The result is a count of processed swaps, with no measurement of console FPS, image quality or sound.
