# Testing

The ways to check a runtime change, from the fastest to the closest to a real game: unit tests, the conformance suite,
API recordings replayed without the game, the settings sweep, and a game run. Most of the tools are Windows programs;
on Linux, see [Building on Linux](building-linux.md#unit-tests).

## Unit tests

Unit tests are small programs in [`tests/rtx/unit/`](../../tests/rtx/unit/) that call the code under test directly and
return 0 on success. A new test file is added to [`tests/rtx/unit/meson.build`](../../tests/rtx/unit/meson.build).
They cover math and SSE helpers, the option system and its layers, the Remix API's version check and input checks,
material and texture updates, graph components, light gobos, the shader variant tables and more.

Build and run them in their own build dir, not in a game build dir:

```powershell
# In a shell with the Visual Studio x64 environment (vcvarsall.bat x64):
meson setup --buildtype release --backend ninja _Comp64UnitTest
cd _Comp64UnitTest
meson compile unit_tests
meson install --tags unit      # copies the DLLs the tests load next to them
meson test --verbose           # or: meson test --verbose <test name>
```

The [`run-unit-tests` skill](../../.agents/skills/run-unit-tests/SKILL.md) has the exact commands and the rules for
writing a test. [Unit tests](../../documentation/UnitTest.md) has the guidelines.

Some tests take arguments, such as the path of `d3d9.dll` or of a USD plugin. `meson test` passes them. If you start a
test by hand, take its command line from `meson introspect --tests`.

## The conformance suite and test host

Every frontend, the D3D9 frontend and the Remix API alike, must pass the same cases: broken values, calls in unexpected
orders, several output windows, calls from several threads, objects streamed through reused buffers, and more.
[Frontend conformance](../../docs/frontend-conformance.md) lists every case and what passes. The checks read only the
backend's log lines (`[SceneInput]`, `[SceneCheck]`, `[SceneStats]`, device loss), so the same check holds for every
frontend.

- **The test host**, [`remix_testhost`](../../tools/remix_replay/remix_testhost.cpp), is a small Remix API host:
  a textured ground, per-frame, GPU-instanced and retained cubes, a sphere and a light under an orbiting camera.
  Options add skinned meshes, particles, a USD mod with hot reload, light updates, streaming clusters, a VRAM budget
  test, the D3D11 host path, and each conformance case. `--d3d9 <scenario>` draws a D3D9 scenario through a D3D9
  device instead.
- **Build it** with [`tools/remix_replay/build.bat`](../../tools/remix_replay/build.bat), which also builds
  `remix_replay`. It uses the Visual Studio 18 Build Tools and writes to `tools/remix_replay/bin/`.
- **Run the suite** with [`d3d9v2_scenarios.sh`](../../tools/remix_replay/d3d9v2_scenarios.sh):
  `RT=<runtime folder> ./d3d9v2_scenarios.sh` runs every scenario (or `d3d9`, `api`, or named ones) and prints PASS or
  FAIL per expectation. `RT` is a folder that holds the whole `_output/`. A full run takes about 18 scenarios of 30 to
  40 seconds each.
- **Stress mode.** `STRESS=1 SEEDS="1 2 3"` runs every case with random delays in the worker threads, the command
  stream and the scene command drains, and with early slot reuse, so the render thread lags its caller by varying
  amounts and timing bugs show up. The options are `rtx.debug.stress.*` (off by default), and the seed is logged so a
  failure can be repeated.

A run that is not a conformance case should log no `[SceneInput]` line at all.

## API recording and replay

The runtime can record every Remix API call a host makes, with its data, and replay it later without the game. This
makes a bug in an API game reproducible on any machine, and makes A/B comparisons repeatable.

- **Record.** Set `rtx.apiRecord.enable = True`, or use **Dev Settings > Developer Options > Remix API Recording** in
  the developer menu. A recording goes into a new `recording-<date>-<time>` folder under `rtx-remix/recordings`
  (`rtx.apiRecord.directory` moves it). While recording, Ctrl+Shift+M (`rtx.apiRecord.markerHotkey`) adds a scene
  marker.
- **Replay.** `remix_replay <recording-dir> --runtime <dir>` plays it on the runtime in `<dir>`, which becomes the
  working directory, so its `rtx.conf` applies and the logs land there. `--set key=value` changes an option for the
  run, `--marker N` replays up to a marker and measures from there to the next one, `--list-markers` lists them, and
  `--screenshot` saves the tone-mapped frame. `remix_replay --compare a.dds b.dds`
  compares two images.
- **Benchmark.** [`bench.py`](../../tools/remix_replay/bench.py) replays a marker, holds the last frame, and reports
  per-pass GPU times and a PSNR check against a saved baseline.
- **Same sky every run.** A NUMOS sky starts its clouds at a random place each session
  (`rtx.atmosphere.cloudRandomStart`, on by default). For image comparisons, pin it with
  `--set rtx.atmosphere.cloudRandomStart=False` or the same option in the runtime's `rtx.conf`; `bench.py` pins it
  by itself.

A recording holds the game's assets. Share it only privately, for example with a maintainer for a bug report.
Replays can underestimate gains that depend on how long a session runs; the
[API performance guide](../../docs/RemixApi-Performance.md#repeatable-ab) explains how to measure.

## The settings sweep

A test mode in the developer menu: **Dev Settings > Settings Sweep > Run Settings Sweep**. It steps through the main
rendering settings (integrators, ray tracing modes, feature toggles, upscalers, frame generation and presets), holds
each step, measures it, and restores the user's settings at the end.

| Output | What is in it |
| :-- | :-- |
| `rtx-remix/logs/sweep-perf.csv` | Performance per step. |
| `rtx-remix/logs/validation-sweep.log` | The Vulkan validation messages per step, when a validation layer is on (see [Debugging](debugging.md#vulkan-validation)). |
| `remix-dxvk.log` | The steps and their results. |

[`validation_sweep_report.py`](../../scripts-common/validation_sweep_report.py) groups the validation messages by step.
The options are `rtx.sweep.stepSeconds` (10), `rtx.sweep.startDelaySeconds` (5), `rtx.sweep.steps` (a filter on step
names) and `rtx.sweep.loop`, with controls in the same section. Run it on AMD or Intel GPUs too: they reject invalid
Vulkan usage that NVIDIA drivers tolerate.

## Test applications

[`tests/rtx/apps/`](../../tests/rtx/apps/) holds small Remix API programs in C and C++ (`RemixAPI_C`, `RemixAPI`),
built with the runtime. `meson -Denable_tests=true` also builds DXVK's own test programs under `tests/`.

## Shader register check

`scripts/build.ps1 -RegCheck` runs [`tools/regprobe/regcheck.py`](../../tools/regprobe/regcheck.py) after a build. It
measures the register use of the hot compute shaders on an NVIDIA GPU and fails when a shader loses an occupancy tier,
gains spills or disappears. `--spirv-only` needs no GPU, and `--amd` reports AMD RDNA targets from the CPU.

## In-game checks

Unit tests and replays do not replace a game run for rendering changes. The
[`deploy-and-test-game` skill](../../.agents/skills/deploy-and-test-game/SKILL.md) covers deploying through
`gametargets.conf` and launching. After a run, read `remix-dxvk.log`: the `[Perf]` line says what limits the frame, and
[Debugging](debugging.md) lists the lines to look for. Compare captures with the game's own raster frame.

## Continuous integration

| Workflow | Runs on | Does |
| :-- | :-- | :-- |
| [`build.yml`](../../.github/workflows/build.yml) | Pushes and pull requests to `dev`, `main` and `release/**`, published releases, by hand | Builds the runtime with D3D11 and DXGI, runs the unit tests of each flavor, builds the bridge, and uploads the packages. Pushes, releases and manual runs build three flavors (debug, debugoptimized, release). Pull requests build debugoptimized and release, measure the compile time of the changed shaders on Mesa lavapipe, and cancel their older runs on a new push. |
| [`shader-compile-gpu.yml`](../../.github/workflows/shader-compile-gpu.yml) | The `run-gpu-checks` label on a pull request, by hand | Measures the compile time of every shader on an NVIDIA GPU, on a self-hosted runner ([setup](../../docs/ci-gpu-runner.md)). |
| [`pr-checks.yml`](../../.github/workflows/pr-checks.yml) | Pull requests to `dev`, `main` and `release/**`, pushes to `dev` and `main`, by hand | Checks that the generated docs are current, the changelogs are updated, line endings are kept, and commits carry no AI attribution and use GitHub noreply emails. |
| [`pages.yml`](../../.github/workflows/pages.yml) | Pull requests to `dev` and `main`, pushes to `main`, by hand | Builds this website with `mkdocs build --strict`, and publishes it from `main` when the `PAGES_PUBLISH` variable is `true`. |

[Pull request checks](../../docs/CONTRIBUTING.md#pull-request-checks) says what each check does and how to fix a failure.
CI runs no conformance cases or game runs. Run them yourself before a change goes to `dev`.
