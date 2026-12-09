# Presets and performance

The graphics presets, what Auto picks, and how to trade quality for frame rate: upscalers, frame generation, the frame
rate limit and video memory.

## Graphics presets

The preset is the first setting to choose: Alt+X > Graphics > **Graphics Preset**. It sets the path tracing,
lighting, volumetrics and post effect settings together. **Custom** keeps every setting as you set it, and is the only
preset that lets you change them one by one.

### What Auto picks

**Auto** is the default (`rtx.graphicsPreset = 5`). At startup it picks a preset from the GPU and stores it in your
settings:

| GPU | Auto picks |
| :-- | :-- |
| NVIDIA RTX 30, 40 and 50 series | Medium |
| NVIDIA RTX 30 series with 8 GB of video memory or less | Low |
| NVIDIA RTX 20 series, older NVIDIA GPUs, AMD, Intel and other GPUs | Low |

Auto never picks High or Ultra. On GPUs other than NVIDIA it also sets the FSR, XeSS, NIS and TAA-U presets to
Performance (half resolution). The logic is `RtxOptions::updateGraphicsPresets` in
[`rtx_options.cpp`](../../src/dxvk/rtx_render/rtx_options.cpp).

### What each preset does

| | Ultra | High | Medium | Low and Very Low |
| :-- | :-- | :-- | :-- | :-- |
| Path Tracing: Performance | Off | Off | On | On |
| Light bounces (min to max) | 1 to 4 | 1 to 4 | 0 to 2 | 0 to 1 |
| Indirect lighting cache update (SHaRC) | Ultra | High | Medium | Medium |
| Sparse rendering (needs Ray Reconstruction) | Off | On | On, fewer pixels | On, fewest pixels |
| Volumetrics | Ultra | Ultra | Medium | Low |
| Relief displacement quality | High | High | Medium | Low |
| Particles and blended surfaces in reflections and bounces | On | On | Off | Off |
| Post effects | On | On | Off | Off |
| DLSS Frame Generation model | Standard | Standard | Lightweight | Lightweight |
| DLSS Auto mode | As below | As below | One step faster | Two steps faster |

Very Low uses Low's values.
[D3D9-Performance.md](../../docs/D3D9-Performance.md#what-the-presets-do) has more detail.

Indirect lighting uses the SHaRC radiance cache on every GPU that has the features it needs (64-bit buffer atomics,
16-bit storage and ray queries), and ReSTIR GI on the others. The log line `[RTX] Graphics preset indirect lighting:`
says which one runs.

!!! note "A preset wins over `rtx.conf`"
    The values a preset sets replace the same settings in a game's `rtx.conf`. If a setting seems to have no effect,
    this is usually why. Switch to Custom to change them yourself.

## Path Tracing: Performance

Path Tracing: Performance (`rtx.ptPerformance.enable`) is path tracing at a lower cost. Indirect light takes one
bounce that ends in the SHaRC cache, the first surface of each pixel is traced or rasterized, whichever is cheaper, and
with Ray Reconstruction only part of the pixels are shaded each frame. Shadows, reflections and indirect light are
still ray traced. Medium, Low and Very Low turn it on, Ultra and High turn it off, and the checkbox under the preset
switches it by hand. Turning it off restores the preset's own settings. How it works:
[PtPerformance.md](../../documentation/PtPerformance.md).

## Sparse rendering

With Ray Reconstruction on, the High, Medium, Low and Very Low presets trace lighting for a share of the pixels and let
Ray Reconstruction fill in the rest. The share depends on the preset and the render resolution, and sparse rendering
turns itself off when it would be close to full rate. It costs some detail and stability in motion. Ultra turns it
off, and with Custom you set it yourself in the developer menu. Details: [D3D9-Performance.md](../../docs/D3D9-Performance.md#sparse-rendering).

## Upscalers

Pick one in Alt+X > General > **Upscaler Type**. On NVIDIA RTX GPUs the **DLSS Preset** must be **Custom** to choose
something other than DLSS.

| Upscaler | GPUs | Notes |
| :-- | :-- | :-- |
| DLSS | NVIDIA RTX | The default. **Ray Reconstruction** (on by default) replaces the denoiser and is needed for sparse rendering. |
| FSR | Any | AMD FSR. The ML version runs on AMD GPUs that offer it; the menu says which version runs and why. |
| XeSS | Any GPU XeSS supports | Intel XeSS. |
| NIS, TAA-U | Any | Simpler upscalers. |

On a GPU without DLSS, a saved DLSS choice is replaced by FSR, or by XeSS, or by TAA-U, in that order of availability.
If the FSR picked this way cannot start on the GPU, the runtime moves on to XeSS, then TAA-U, and says so in the log.

**DLSS Mode Auto** picks from the output height: Quality up to 1080p, Balanced below 2160p, Performance below 4320p,
Ultra Performance above. Medium shifts it one step toward performance, and Low and Very Low two steps.

!!! tip "A driver override can undo the DLSS mode"
    A DLSS override set in the NVIDIA driver renders at the size it chooses, whatever the menu says. The log warns
    about it on the `[DLSS]` line, and the `[Perf]` line says when DLSS renders at the full output size.

## Frame generation

Alt+X > General > **Frame Generation**: Off, DLSS or FSR. Frame generation runs after the frame rate limit, so the
displayed rate is a multiple of the cap.

- **DLSS Frame Generation** runs on GPUs that support it. It has a standard model (preset A) and a lightweight model
  with a lower cost per generated frame (preset C), which Medium, Low and Very Low pick.
- **FSR Frame Generation** is offered on GPUs that support it, including GPUs without DLSS Frame Generation. Turn on **Interpolate HUD** if generated frames look like repeats of
  the real frame.
- V-Sync is off while frame generation runs.

## Frame rate limit

The **Frame Rate Limit** box at the top of the Alt+X menu caps the frame rate (`rtx.frameRateLimit`, 0 = off, up to
1000). It holds the game *before* it starts its next frame, which keeps input latency low, and evens out the moments
the frames reach the screen. For 32-bit games the wait happens in the game's own process. It is saved to `user.conf`
and the presets do not change it. How it works: [FrameRateLimit.md](../../documentation/FrameRateLimit.md).

## Video memory

Remix Plus manages video memory on its own (`rtx.vramBudget.enable`, on by default). When the game and its mods come
close to the driver's budget, it frees idle ray tracing memory, lowers the texture streaming budget of replacement
textures and drops unused mips, and undoes it when memory frees up again. It also releases memory after a level change.
The **Video Memory** bar in the Alt+X menu shows the use, and `[VramBudget]` lines in the log show the pressure level.
Details: [D3D9-Performance.md](../../docs/D3D9-Performance.md#7-vram).

## Reading the `[Perf]` line

Every 30 seconds of ray traced frames, `rtx-remix/logs/remix-dxvk.log` gets a `[Perf]` line. It starts with what
limits the frame rate:

| The line starts with | What it means | What helps |
| :-- | :-- | :-- |
| `GPU-bound` | The GPU is busy at least 90% of the time. It names the largest GPU stage. | A lower preset, a faster upscaler mode, sparse rendering. |
| `the Remix render thread (CPU) holds the frame rate` | Remix's own CPU work is the limit. | Graphics settings will not help much. |
| `the GPU waits for frames` | The game or, for 32-bit games, the bridge is the limit. | Graphics settings will not help much. |
| `V-Sync holds the frame rate` or `the frame rate limit ... holds the frame rate` | The GPU has time to spare. | Nothing is wrong. |

The rest of the line has the frame times, the render and output size, the upscaler, the heaviest GPU stages and the
scene size. [D3D9-Performance.md](../../docs/D3D9-Performance.md#the-perf-line) explains every part. Attach the log to
a performance bug report.
