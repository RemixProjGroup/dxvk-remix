# Debugging

The tools for finding a runtime bug: the log, the developer menu's debug views, GPU printing, Vulkan validation, GPU
fault reports, crash dumps and frame captures. Most of them are in the developer menu, which opens with Alt+X.

## The log

The runtime writes `remix-dxvk.log` to the game's `rtx-remix/logs/` folder. A 32-bit game also writes `bridge32.log`
and `bridge64.log` there. When the game starts again, the previous session's logs become the `*.prev.log` files, so
read those after a crash and a relaunch.

| Environment variable | Effect |
| :-- | :-- |
| `DXVK_LOG_LEVEL` | The log level: `trace`, `debug`, `info`, `warn`, `error` or `none`. `remix-dxvk.log` treats `none` as `info` and is always written, because Proton sets `none` for every game. |
| `DXVK_LOG_PATH` | Moves the log folder. |

The log starts with the build tag and the commit that was built. After that, look for these tagged lines:

| Line | When | What it says |
| :-- | :-- | :-- |
| `[Perf]` | Every 30 seconds | Frame time and what limits the frame. The first line to read after a game run. |
| `[PerfSlow]`, `[PerfSummary]` | Slow stretches, and a summary every 10 minutes and at exit | Where a long session spent its time. |
| `[SceneInput]` | Every 300 frames, only when something is wrong | Invalid input a frontend sent: bad values, unknown handles, calls in the wrong order. A clean run has none. |
| `[SceneCheck]` | When `rtx.scene.selfCheckFrames` is set | The backend's own consistency checks on the scene. |
| `[SceneRetained]` | Every 600 frames, and after a mod hot reload or an option change | The retained scene's instance counts, and what was rebuilt. |
| `[SceneStats]`, `[PerfFrame]`, `[PerfGpu]`, `[PerfCpu]`, `[PerfApi]`, `[Spike]` | With `rtx.profile.detailedLogging` | Per-frame scene sizes, GPU and CPU pass times, API call costs, and frame-time spikes. |
| `[SpikeRest]` | After each `[Spike]` line | Where the time of the slow frame went that no timed part covers. See [slow frames](../../documentation/PerformanceTools.md#slow-frames). |
| `[AccelMem]` | Every `rtx.accelMemoryLogIntervalFrames` frames (300 by default, 0 turns it off) | Acceleration structure builds and memory. |
| `[VramBudget]` | When the VRAM budget controller acts | Trims and pressure levels. |
| `[MaterialUpdate]`, `[TextureUpdate]` | On API updates | Results of `UpdateMaterial` and `UpdateTexture` calls. |
| `[DeviceFault]`, `[GpuStall]` | On a device loss or a long GPU wait | What the GPU was doing. See [GPU faults](#gpu-faults). |

The [conformance suite](testing.md#the-conformance-suite-and-test-host) checks the same lines, so a failure there and
a line in a game's log mean the same thing.

## Debug views

**Rendering > Debug > Debug Views** in the developer menu replaces the final image with one internal buffer or
property. Pick a view from the list, or set `rtx.debugView.debugViewIdx`. Examples:

- **Is Opaque** and **Cutout Diagnosis** for alpha and cutout problems.
- **Shading Normal** for normal maps and tangent space.
- **Vertex Color** for what a game or plugin sends as vertex colors.
- **Geometry Hash** for hash stability: a mesh that changes color between frames gets a new hash, so replacements and
  mods stop matching it.
- **Screen-Space Motion Vector** for ghosting and smearing in denoisers and upscalers.

The display type below the list shows the value as a standard image, as BGR, in EV100 or as an HDR waveform. The view
can also accumulate over frames, to show a noisy buffer without noise.

The **ray views** are separate from these. They show where rays are expensive and why, for example cutouts without a
micromap. See [PerformanceTools.md](../../documentation/PerformanceTools.md#the-ray-views).

## GPU printing

GPU printing prints a value from a shader for one pixel to the log.

1. In a shader, include `rtx/utility/gpu_printing.slangh` and call `GpuPrint::write(...)` with the value.
2. In the developer menu, turn on **Rendering > Debug > Enable GPU Printing On Press CTRL**.
3. Hold Ctrl in the game. The value for the pixel under the mouse is printed. The **GPU Print** section picks
   another pixel instead (**Use Mouse Position** off, then **Pixel Position**).

[GPU printing](../../documentation/GpuPrint.md) has the details.

## Vulkan validation

The Vulkan validation layer catches invalid API use, which NVIDIA drivers often tolerate and other GPUs do not. It
needs the Vulkan SDK.

| Option | Environment variable | Effect |
| :-- | :-- | :-- |
| `rtx.enableValidationLayers` | `DXVK_ENABLE_VALIDATION_LAYERS` | Turns the layer on. Read only at startup. Always on in debug builds. |
| `rtx.enableValidationLayerExtendedValidation` | `DXVK_ENABLE_VALIDATION_LAYER_EXTENDED_VALIDATION` | Adds the slower checks: synchronization and GPU-assisted validation. |
| `rtx.logCallstacksOnValidationLayerErrors` | | Logs the CPU call stack with each error. On by default. Needs the PDBs, so use a development build. |

With validation on, the [settings sweep](testing.md#the-settings-sweep) collects the messages per step.

## GPU faults

After a device loss, the log says what the GPU was doing.

- **On AMD and Intel GPUs** the diagnostics are always on: `[DeviceFault]` lines give the driver's fault description,
  each faulting GPU address, the buffer that holds or recently held that address, and the pass the GPU was in.
- **On NVIDIA GPUs** turn them on with `rtx.deviceFaultDiagnostics` (environment variable
  `DXVK_DEVICE_FAULT_DIAGNOSTICS`), then restart. It costs a little time per GPU pass. Use it for a device loss that
  does not happen with Aftermath on.
- **`dxvk.enableAftermath = True`** in `dxvk.conf` turns on NVIDIA Nsight Aftermath. A fault then writes an
  `_aftermath.nv-gpudmp` file to open in Nsight Graphics, whose path is in the log, and the log names the last GPU
  checkpoints the command buffer passed.

`[GpuStall]` lines come from a watchdog on GPU waits: a warning while a wait keeps going, and an error when the GPU
made no progress for `rtx.gpuStallTimeoutSeconds`.

## Crash dumps

A crash writes a minidump to `rtx-remix/logs/.sentry-native/reports/`. Crash reports are never uploaded. On the next
start the runtime shows a notice that opens that folder. Open the `.dmp` file in Visual Studio or WinDbg with the
matching PDBs, which only development builds install.

To catch a crash that the game's own handler hides, run the game under
[`tools/dbgrun/dbgrun.py`](../../tools/dbgrun/dbgrun.py):

```powershell
python tools\dbgrun\dbgrun.py <dump dir> <symbol path> -- <game exe> [args]
```

It runs the game under a small debugger. On an exception the game does not handle, it writes a minidump, prints a
symbolized stack for every thread, faulting thread first, and ends the game.

## Frame captures and profilers

- **RenderDoc and Nsight Graphics** can capture a Remix frame. The developer menu has an **Nsight Graphics Capture**
  section (the `rtx.nsight.graphicsCapture*` options) that starts a capture from inside the game, including one on
  launch. It works only in x64 builds. RemixFX effects show up in captures as labeled regions.
- **The DXVK HUD** shows frame times and memory on screen: Alt+H, **Show DXVK HUD (Alt+H)** in the menu,
  `rtx.showDxvkHud`, or the `DXVK_HUD` environment variable.
- **Tracy** gives CPU and GPU timelines. Build with `-EnableTracy` (see
  [Building on Windows](building-windows.md#the-runtime-scriptsbuildps1)).

## A bug in an API game

Record the plugin's API calls and replay them without the game: see
[API recording and replay](testing.md#api-recording-and-replay). A replay runs the same calls every time, so you can
attach a debugger, turn on validation or change one option at a time. The plugin guide's debugging section
([Plugin guide](../../documentation/RemixApi-Plugin-Guide.md)) lists the common plugin mistakes.
