# Architecture

How the runtime is put together, from the game's calls to the path-traced frame. This page is an overview with links
into the code. The feature documents in the Features tab and the Internals group explain the parts in depth.

## The pieces

```text
32-bit D3D9 game ──► bridge client (32-bit d3d9.dll) ──► bridge server (64-bit) ──┐
64-bit D3D9 game ──────────────────────────────────────────────────────────────────┤
                                                                                   ▼
                                              runtime: d3d9.dll (x64), built on DXVK
                                               ├─ D3D9 frontend ────────┐
Remix API host ──► remix_c.h calls ───────────►├─ API: D3D9 device ─────┤
D3D11 game + plugin ──► d3d11.dll / dxgi.dll ─►├─ API: D3D11 host ──────┤
                                               │                        ▼
                                               │          scene interface (API-neutral)
                                               │                        ▼
                                               └─ backend: retained scene, ray tracing, lighting,
                                                  denoising and upscaling, post-processing, NUMOS sky
```

The runtime is one 64-bit `d3d9.dll`. Like upstream `dxvk-remix`, it is built on [DXVK](https://github.com/doitsujin/dxvk),
so D3D9 calls become Vulkan work, and the renderer path-traces the scene with Vulkan ray tracing. Everything that
reaches the renderer goes through one API-neutral scene interface.

## Backend and frontends

The code is split into a **backend**, which knows nothing about graphics APIs, and **frontends**, which turn one API's
calls into scene content.

- **The backend** is `src/dxvk` (with `src/util`, `src/vulkan`, `src/spirv` and `src/lssusd`). The renderer lives in
  [`src/dxvk/rtx_render/`](../../src/dxvk/rtx_render/).
- **The scene interface** is the one door between them:
  [`rtx_frontend_interface.h`](../../src/dxvk/rtx_render/rtx_frontend_interface.h) holds the types a frontend hands
  over (instances, cameras, frame events), and nothing in it names a graphics API.
  [`rtx_scene_interface.h`](../../src/dxvk/rtx_render/rtx_scene_interface.h) holds the scene commands of the API path.
- **The frontends** live in [`src/frontends/`](../../src/frontends/):
  - `d3d9/`: the D3D9 frontend's camera, its draw record and the raster replay of draws it does not trace;
  - `translator/`: a shared toolkit for frontends that translate draw calls (camera classification, instance
    matching, change tests, decal ranking, the material translator, sky rules);
  - `api/`: the Remix API's D3D9 device, the D3D11 host and the color grading exports.
- **A build check keeps the boundary.** At configure time,
  [`check_frontend_deps.py`](../../scripts-common/check_frontend_deps.py) fails the build if a backend file includes
  frontend code or an API module's headers, or names a D3D9, D3D10, D3D11 or DXGI type. There is no allowlist.

Each frontend checks the data it reads from the application before it hands anything over, and the scene interface
checks what crosses it: a bad value is rejected or fixed, and counted in the `[SceneInput]` log line.
[Frontend conformance](../../docs/frontend-conformance.md) lists every check and the test cases every frontend passes.

## The D3D9 frontend

The original `dxvk-remix` path. A D3D9 game loads the runtime as its `d3d9.dll`, DXVK runs its calls, and the D3D9
frontend reads each draw, decides whether to ray trace it, and hands it to the scene. The draw capture is in
[`src/d3d9/d3d9_rtx.cpp`](../../src/d3d9/d3d9_rtx.cpp) and the `d3d9_rtx_*` files next to it, and the frontend itself
in [`src/frontends/d3d9/`](../../src/frontends/d3d9/).

D3D9 draws go into the same retained scene as API instances: an unchanged object costs almost nothing per frame, and a
moving one is updated in place. A draw the frontend cannot read safely, such as one whose indices reach past a vertex
buffer, is still drawn with plain rasterization instead of being dropped.

`meson -Denable_d3d9_frontend=false` (`scripts/build.ps1 -ApiOnly`) builds the runtime without the D3D9 frontend. D3D9
draws are then only rasterized, and the Remix API is the only way into the path tracer.

## API hosts

Games, emulators and plugins can call the [Remix API](../api/index.md) instead of relying on D3D9 draws. The
implementation is in [`rtx_remix_api.cpp`](../../src/dxvk/rtx_render/rtx_remix_api.cpp) and
[`rtx_fork_api_entry.cpp`](../../src/dxvk/rtx_render/rtx_fork_api_entry.cpp). A host renders through one of two
devices: the API's own D3D9 device (made by `Startup`, or a D3D9 device registered with `dxvk_RegisterD3D9Device`), or
a D3D11 game's own device (`remixapi_RegisterD3D11Device`), which needs the D3D11 and DXGI modules
(`-Denable_d3d11=true -Denable_dxgi=true`). Only one device is registered at a time.

API calls are recorded into DXVK's command stream and run on the render thread in the order they were made, so calls
from several threads are ordered. Retained-instance commands go to a lock-free queue instead, and apply where they were
made relative to the host's other calls. The API recorder
([`rtx_fork_api_recorder.cpp`](../../src/dxvk/rtx_render/rtx_fork_api_recorder.cpp)) can write every call to disk for
replay (see [Testing](testing.md#api-recording-and-replay)).

## The retained scene

Remix keeps the scene from frame to frame and only updates what changed. Retained API instances are created once and
updated only when they move or change. Per-frame draws (`DrawInstance` and D3D9 draws) are matched to the same object
in the previous frame, so a skinned character keeps its geometry and is refit rather than rebuilt. Static geometry is
grouped by area into clusters that share acceleration structures. The code is in
[`rtx_retained_scene.cpp`](../../src/dxvk/rtx_render/rtx_retained_scene.cpp),
[`rtx_scene_manager.cpp`](../../src/dxvk/rtx_render/rtx_scene_manager.cpp) and
[`rtx_scene_transient.cpp`](../../src/dxvk/rtx_render/rtx_scene_transient.cpp). The
[API performance guide](../../docs/RemixApi-Performance.md) explains what keeps an instance on the fast paths.

## The bridge

The renderer is 64-bit only, so a 32-bit game reaches it through the bridge in [`bridge/`](../../bridge/):

- The **bridge client** is a 32-bit `d3d9.dll` in the game folder. It intercepts the game's D3D9 calls and sends them
  over shared memory. `NvRemixLauncher32.exe` can inject it into games that do not load it on their own.
- The **bridge server** is a 64-bit process in the `.trex` folder. It replays the calls on the runtime's `d3d9.dll`,
  which sits next to it.
- Each side writes its own log, `bridge32.log` and `bridge64.log`, next to `remix-dxvk.log`.
- With `exposeRemixApi = True` in `bridge.conf`, a 32-bit plugin can use a subset of the Remix API over the same
  channel.

While the Remix menu is open, the client hides mouse and keyboard input from the game; see
[bridge input neutralization](../../documentation/BridgeInputNeutralization.md). The bridge is built separately, with
Visual Studio 2019, or 2022 with the "MSVC v142 - VS 2019 C++ x64/x86 build tools" component (see
[Building on Windows](building-windows.md#the-bridge)).

## Shaders

- **Source.** The ray tracing and compute shaders are [Slang](https://github.com/shader-slang/slang) files in
  [`src/dxvk/shaders/rtx/`](../../src/dxvk/shaders/rtx/). Headers ending in `.h` there are often shared with C++.
  The [shader guide](../../src/dxvk/shaders/rtx/README.md) covers the layout and conventions.
- **Variants.** An entry file declares its variants in a `//!variant` or `//!variant-matrix` block, and the build
  compiles one SPIR-V blob for each. Optional features are compile-time variants, not unconditional defines, so the
  common shaders stay small; see [shader variants](../../docs/ShaderVariants.md). Each frame runs slim variants that
  leave out features the scene does not use, and falls back to the full ones when needed.
- **Build.** [`compile_shaders.py`](../../scripts-common/compile_shaders.py) compiles them with slangc and the SPIR-V
  tools, keeps the results in a shader cache shared by every build dir, and the build links the SPIR-V into
  `d3d9.dll` from one generated object file. Release builds add a spirv-opt pass.
- **At run time.** A shader prewarm with a progress screen compiles the pipelines a game needs before play, and a
  persistent pipeline cache keeps them across launches.

## Options, config layers and presets

- **Options.** Every setting is an RTX option, declared with `RTX_OPTION` in the class of the feature that owns it
  (for example `RTX_OPTION("rtx.category", type, name, default, "Description.")`). Options register themselves by
  name. [`RtxOptions.md`](../../RtxOptions.md) is generated from these declarations.
- **Layers.** An option's value comes from a stack of sparse layers. From the bottom: built-in defaults, `dxvk.conf`,
  `rtx.conf`, environment variables, derived values, then dynamic layers (Remix Logic graphs and host config layers),
  the user's `user.conf`, and the selected quality preset on top. Higher layers win. [Remix Config](../../documentation/RemixConfig.md) describes the stack and
  the code that runs it (`rtx_option*.cpp` in `src/dxvk/rtx_render/`).
- **Presets.** `RtxOptions::updateGraphicsPresets` in
  [`rtx_options.cpp`](../../src/dxvk/rtx_render/rtx_options.cpp) sets each preset's values (Ultra, High, Medium, Low, Very Low).
  Auto picks one from the GPU and its memory, and Custom leaves the user's values alone. A new option that trades
  quality for performance is set by the presets in the same change (`AGENTS.md`, "Graphics Presets").

## NUMOS

The sky, atmosphere, clouds, haze and weather renderer is [NUMOS](https://github.com/Kim2091/numos-sky), a separate
project under the Apache License 2.0, used as the `submodules/numos` submodule and never edited here. The runtime side
(settings, weather presets, the GPU passes and the menus) is in the `rtx_numos*.cpp` files of
[`src/dxvk/rtx_render/`](../../src/dxvk/rtx_render/). It is on with `rtx.skyMode = 1`. Games drive it through the
conventions in the [Sky API](../../docs/RemixSkyAPI.md).

## Other parts

- **Mods and USD.** Replacement assets are USD layers in `rtx-remix/mods/`. The USD loading is in
  [`src/lssusd/`](../../src/lssusd/), and the schema plugins in [`src/usd-plugins/`](../../src/usd-plugins/).
- **Remix Logic.** Graphs and their components are in
  [`src/dxvk/rtx_render/graph/`](../../src/dxvk/rtx_render/graph/); see [Remix Logic](../../documentation/RemixLogic.md).
- **Menus.** The Alt+X menu and the developer menu are Dear ImGui code in [`src/dxvk/imgui/`](../../src/dxvk/imgui/).
- **Third-party SDKs.** RTXDI, SHaRC, NRC, NRD, RTXCR, DLSS, XeSS and the AMD FidelityFX SDK are submodules under
  `submodules/`, used unmodified. Prebuilt dependencies (USD, Slang, the SPIR-V tools and others) are downloaded into
  `external/` on the first configure.
