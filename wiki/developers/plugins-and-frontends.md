# Plugins and frontends

A game reaches the Remix Plus renderer in one of three ways: its D3D9 calls run on the runtime directly, a plugin
describes its scene through the Remix API, or both at once. This page explains each way, how the pieces load, and the
known integrations. [Architecture](architecture.md) shows where each frontend sits in the code.

## D3D9 games

| Game | What loads | Where the files go |
| :-- | :-- | :-- |
| 64-bit D3D9 | The runtime's `d3d9.dll` | Next to the game's executable, with every other file of the runtime |
| 32-bit D3D9 | The bridge client's `d3d9.dll`, which starts the 64-bit bridge server, which loads the runtime | The bridge files next to the executable, the runtime in the `.trex` folder |

The D3D9 frontend reads each draw call and decides what to ray trace. This needs no code from the game, but it only
sees what D3D9 calls carry: games that draw everything with shaders, or that hide their scene structure, need help
from game setup in `rtx.conf` (texture categories and other options) or from an API plugin.

## Remix API plugins

A plugin is code loaded into the game (a script extender plugin, an injected DLL, a D3D9 or D3D11 proxy) or into an
engine, which describes the scene through [`remix_c.h`](../../public/include/remix/remix_c.h): meshes, materials,
lights, a camera and instances. It knows what the engine knows (which objects are static, where the camera cuts,
which lights exist), so it can give Remix a more complete and more stable scene than draw calls can.

Common shapes of a plugin:

- **Beside the game's D3D9 device.** A 64-bit D3D9 game already runs on Remix. The plugin registers the game's device
  with `dxvk_RegisterD3D9Device` and adds API content to the game's own frame.
- **Through the bridge.** The same for a 32-bit game. The plugin is 32-bit, gets the API from the bridge client
  (`exposeRemixApi = True` in `bridge.conf`) and has a subset of the calls.
- **A D3D9 wrapper.** A proxy `d3d9.dll` loads the Remix runtime (or the bridge) behind itself under another name. It
  decides per draw call what goes to Remix through the API and what stays plain D3D9, such as the HUD and menus.
  A much smaller proxy can leave every draw to [world-space capture](../../documentation/WorldSpaceShaderCaptureGuide.md)
  and only give the shaders their constant names back. See the [capture proxy guide](../../documentation/WorldSpaceCaptureProxyGuide.md).
- **A D3D11 host.** A D3D11 game keeps its own device. The plugin registers it with `remixapi_RegisterD3D11Device`,
  imports the game's textures on the GPU, passes the UI as overlay layers and ends each frame with
  `remixapi_RenderD3D11`. The game must load the runtime's `d3d11.dll` and `dxgi.dll` forwarders, so the plugin's
  install steps copy them next to `d3d9.dll`. See [the `d3d11-forwarders` folder](../players/install.md#the-d3d11-forwarders-folder).
- **Its own window.** A tool or an engine without a D3D9 renderer calls `Startup` with its window and `Present` each
  frame.

How to write one, step by step: the [plugin guide](../../documentation/RemixApi-Plugin-Guide.md). Which mode to pick:
[Ways to render](../api/index.md#ways-to-render).

### What a plugin ships

- **The runtime it was built against, or a compatible one.** A plugin built against a newer API minor version is
  rejected by an older runtime. A plugin that uses the bridge needs the bridge client and server from the same build
  as the runtime.
- **A `rtx.conf`** with the game's settings. Game-specific values belong there, never in the runtime.
- **Host settings** for the plugin's own options, so players can change them in the developer menu, and chosen ones in
  the Alt+X menu (`remixapi_RegisterHostSetting`, `REMIXAPI_HOST_SETTING_FLAG_USER_MENU`).
- **Stable asset keys** (`remixapi_AssetKeyEXT`) before mods start replacing the plugin's meshes and materials, so
  mods keep matching across plugin versions.

## Known integrations

This public integration uses Remix Plus. It has its own repository, release packages and issue tracker for
game-specific problems.

### New Vegas RTX

[New Vegas RTX](https://github.com/Kim2091/New-Vegas-RTX) renders Fallout: New Vegas, a 32-bit D3D9 game, through
Remix. It has two parts:

- **A D3D9 wrapper** (`d3d9.dll`), built on xoxor4d's
  [remix-comp-base](https://github.com/xoxor4d/remix-comp-base). It loads the Remix bridge behind itself and sends
  every ray-traced draw through the Remix API. D3D9 carries only what is never traced: the HUD, menus and offscreen
  passes.
- **An xNVSE plugin**, which tells the wrapper what the engine is doing: loaded cells and references, camera cuts,
  loading screens, lights, and the menu state.

Its [design note on API-only draws](https://github.com/Kim2091/New-Vegas-RTX/blob/main/docs/fnv-api-only.md) is a
worked example of the D3D9 wrapper shape: which draws go through the API, which stay D3D9, and how to check that in
the log. New Vegas RTX ships its own runtime and bridge build, so install them from its release package.

### Examples and test hosts in this repository

| Program | What it shows |
| :-- | :-- |
| [`examples/remixapi/first_frame.c`](../../examples/remixapi/first_frame.c) | The plugin guide's complete example: one window, one material, one mesh, one light, `Startup` and `Present`. |
| [`examples/world_space_capture_proxy/`](../../examples/world_space_capture_proxy/README.md) | A template for a world-space capture proxy: a `d3d9.dll` that loads Remix behind itself, adds constant names to shaders and logs what the game draws with. It keeps the game's shaders and does not convert draws to fixed function. |
| [`tests/rtx/apps/RemixAPI_C/`](../../tests/rtx/apps/RemixAPI_C/) and [`tests/rtx/apps/RemixAPI/`](../../tests/rtx/apps/RemixAPI/) | Small hosts in C and in C++ with `remix.h`, built with the runtime. |
| [`tools/remix_replay/remix_testhost.cpp`](../../tools/remix_replay/remix_testhost.cpp) | The conformance test host: API scenes (retained, per-frame, GPU-instanced, skinned, D3D11) and D3D9 scenarios. See [Testing](testing.md). |

## Choosing a path for a new game

| The game | Start with |
| :-- | :-- |
| 32-bit or 64-bit D3D9 with a fixed-function or simple shader pipeline | The runtime alone and a game setup in `rtx.conf`. Add a plugin only for what draw calls cannot tell. |
| D3D9 that draws everything with shaders | A plugin or wrapper that sends the scene through the API, with D3D9 for the UI. |
| D3D11 | A D3D11 host plugin. |
| Your own engine, emulator or tool | The API with `Startup` and `Present`, or a D3D11 host if it already renders with D3D11. |

Report runtime bugs that a plugin runs into in the Remix Plus issue tracker, with the log and, if you can, an API
recording (see [Testing](testing.md#api-recording-and-replay)).
