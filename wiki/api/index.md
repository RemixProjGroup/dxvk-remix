# Remix API

The Remix API lets a game, an emulator, an engine plugin or a tool hand its scene to the Remix Plus renderer
directly, instead of having the runtime guess the scene from D3D9 draw calls. This page says what the API is, how its
versions work, which ways there are to render with it, and which page to read next.

## What the API is

- **A C header.** [`remix_c.h`](../../public/include/remix/remix_c.h) is the whole contract: every function pointer
  type, struct, enum, handle and macro. It needs only `<stdint.h>` and, unless you define `REMIX_WINAPI_NO_INCLUDE`,
  `<windows.h>`.
- **An optional C++ wrapper.** [`remix.h`](../../public/include/remix/remix.h) is a thin RAII layer over the same
  calls, with default-initialized structs and a `Result` type.
- **The implementation is the runtime's `d3d9.dll`.** You do not link against it. You load the DLL at run time, call
  `remixapi_InitializeLibrary` (or the header's inline loader, `remixapi_lib_loadRemixDllAndInitialize`), and get
  back a table of function pointers, `remixapi_Interface`.
- **Extensions chain on `pNext`.** Like Vulkan, each info struct starts with an `sType` and a `pNext` pointer. Optional
  data, such as a material's clear coat or a mesh's stable asset key, is a separate struct chained on `pNext`. A
  runtime that does not know an `sType` skips that struct.
- **Newer calls are named exports.** Most Remix Plus additions are not slots in `remixapi_Interface`. You look them up
  with `GetProcAddress` on the loaded DLL. A null pointer means the runtime you loaded does not have that feature, so
  you can keep a fallback.

Vendor `remix_c.h` (and `remix.h` if you use it) from the runtime you ship with, and build every module that shares
the table against that one copy. [Consuming the header](../../docs/RemixApi.md#consuming-the-header) shows a build
setup and the defines that change the header.

!!! warning "Not NVIDIA's table"
    Remix Plus and NVIDIA's `dxvk-remix` share struct and function names, but not the order of the slots in
    `remixapi_Interface`, and some `sType` values differ. Never call through a table that a runtime filled for another
    header. The version check below exists to stop that.

## Versions

The header's `REMIXAPI_VERSION_MAJOR`, `_MINOR` and `_PATCH` give the version you build against, and
`remixapi_InitializeLibrary` checks it against the runtime's own. The Remix Plus API is **1.0.0**, first released with
Remix Plus v2.0.0.

| Rule | What it means for you |
| :-- | :-- |
| Major 1 is the Remix Plus line | NVIDIA's `dxvk-remix` uses major 0 (0.6.x). Other forks use their own 0.x minors. Both are rejected with `REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION`. |
| Same major, your minor at most the runtime's | A plugin built against 1.0 runs on any later 1.x runtime. A plugin built against a newer minor is rejected by an older runtime. |
| The patch is not compared | Patch releases never break a plugin. |
| 0.1000.x is accepted | Plugins built for the earlier Remix Plus releases (API 0.1000.x) keep working without a rebuild, because their table and structs are the same as 1.0's. |
| Additions bump the minor, layout changes bump the major | A new struct, `sType`, named export or appended table slot is an addition. Changing an existing struct or slot is a layout change. |

The runtime writes only the part of `remixapi_Interface` that your version knows, so a slot appended in a later minor
never writes past an older plugin's table.

Features that arrived after a release are listed with their status in [Remix Plus extensions](extensions.md). Probe for each one (its named export, or its version query) rather
than reading the version number.

The full rules, with a table of which header works with which runtime, are in
[Version and compatibility](../../docs/RemixApi-Migration.md#2-version-and-compatibility).

## Ways to render

Remix needs a device to record its work on, and only one device can be registered at a time. Pick the mode that fits
your program.

| Mode | Set up with | The frame ends with | Use it when |
| :-- | :-- | :-- | :-- |
| **The API's own D3D9 device** | `Startup` with your window | `Present` | Your program owns the window and draws nothing itself: a viewer, a wrapper that replaces an engine's renderer, a test tool. |
| **Your D3D9 device through Remix** | `dxvk_CreateD3D9`, `CreateDeviceEx`, then `dxvk_RegisterD3D9Device` | `Present`, or the device's own `Present` | You need the D3D9 device yourself, for example to draw with it too. |
| **Beside a game's D3D9 device** | `dxvk_RegisterD3D9Device` with the game's device (64-bit), or the bridge (32-bit) | The game's own `Present` | A D3D9 game already runs on Remix, and your plugin adds API content to its frame. |
| **D3D11 host** | `remixapi_RegisterD3D11Device` with the game's device | `remixapi_RenderD3D11`, then the game's own `Present` | A D3D11 game: Remix records on the game's device, imports its textures on the GPU and renders into its back buffer. |

Any of these can also share the finished frame with another process or Vulkan device: the **external frame**
(`remixapi_ConfigureExternalFrame`) copies each presented frame into an exported image with no CPU readback, for an
editor viewport. See [External frame](../../docs/RemixApi.md#external-frame).

Two practical notes:

- **The D3D11 host needs the D3D11 and DXGI modules.** The x64 development builds ship them as `d3d11.dll` and `dxgi.dll`
  in a `d3d11-forwarders` folder; the v2.0.0 release does not have them. Your plugin's install steps copy them next to
  `d3d9.dll`. Any D3D11
  game that finds them in its folder runs its D3D11 calls through Remix.
- **32-bit games reach the API through the bridge**, with a subset of the calls. Set `exposeRemixApi = True` in the
  game's `bridge.conf` and build the plugin against
  [`bridge_remix_api.h`](../../public/include/remixapi/bridge_remix_api.h). What the bridge forwards is listed in
  [the migration guide's FAQ](../../docs/RemixApi-Migration.md#7-faq-and-traps).

## Reading order

1. [Plugin guide](../../documentation/RemixApi-Plugin-Guide.md): from loading the runtime to a first frame, then
   materials, skinning, lights, debugging and threading. The complete example is
   [`examples/remixapi/first_frame.c`](../../examples/remixapi/first_frame.c).
2. [Remix Plus extensions](extensions.md): every Remix Plus addition in one table, with its status.
3. [API reference](../../docs/RemixApi.md): every call, grouped by purpose. The
   [generated API surface](../../RemixApiSurface.md) lists every type in the header.
4. [Host path performance](../../docs/api-host-path-migration.md) and
   [API performance](../../docs/RemixApi-Performance.md): retained instances, the D3D11 host path, and how to measure.
5. [Migrating to the Remix Plus API](../../docs/RemixApi-Migration.md), if you have a plugin for an older Remix Plus
   release or for NVIDIA's runtime.
6. The convention pages: the [Sky API](../../docs/RemixSkyAPI.md) (weather and the NUMOS sky) and the
   [Grade API](../../documentation/RemixGradeAPI.md) (a game's own color grade).
7. [API changelog](../../documentation/RemixApiChangelog.md): the dated list of API changes.

[SDK setup](../../documentation/RemixSDK.md) describes the basic mental model: init, resources and the per-frame calls.

For how games and plugins that use the API are put together, and for the known integrations, see
[Plugins and frontends](../developers/plugins-and-frontends.md).
