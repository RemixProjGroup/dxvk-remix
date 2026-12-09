# Supported games and setups

Which games, frontends, GPUs and drivers Remix Plus runs on, and what each setup gets.

## Games

Remix Plus path-traces games in three ways:

| Setup | How it works | What to install |
| :-- | :-- | :-- |
| **32-bit D3D9 games** | Through the bridge: a 32-bit `d3d9.dll` in the game folder starts a 64-bit server, `NvRemixBridge.exe`, which runs the runtime from the `.trex` folder. Most D3D9 games are 32-bit. | The zip's `game folder`: the bridge and `.trex` |
| **64-bit D3D9 games** | The runtime's `d3d9.dll` sits next to the game's executable. | The contents of the zip's `game folder/.trex` |
| **Remix API hosts** | Games, emulators and plugins that call the Remix C API instead of drawing through D3D9. A host can render through the API's own D3D9 device, from its own D3D11 device, or share the finished frame with an editor. | As the plugin says |

A D3D9 game works without any game-specific code, but most need a game setup (an `rtx.conf` that sorts the game's
textures into categories and sets the scene scale) and Remix mods to look their best. Remix Plus has no list of
supported games: a game that works with RTX Remix is a good candidate, and game plugins and mods say which version they
need.

**Game plugins** describe a game to Remix Plus through the Remix API: they can report the camera, lights, weather and
game state, add settings to the Alt+X menu and report problems to the [problem notice](troubleshooting.md#the-problem-notice).
A D3D11 game reaches Remix Plus only through such a plugin, with the `d3d11.dll` and `dxgi.dll` forwarders (see
[The `d3d11-forwarders` folder](install.md#the-d3d11-forwarders-folder)). How plugins work:
[Plugins and frontends](../developers/plugins-and-frontends.md).

## GPUs

Remix Plus needs a GPU and driver with Vulkan 1.3 and Vulkan ray tracing (ray tracing pipelines, acceleration
structures and ray queries).

| | NVIDIA RTX | AMD and Intel |
| :-- | :-- | :-- |
| Path tracing, NUMOS sky, all graphics presets | Yes | Yes |
| Indirect lighting | SHaRC radiance cache | SHaRC where the GPU has the features it needs (64-bit buffer atomics, 16-bit storage, ray queries), otherwise ReSTIR GI |
| Upscaling | DLSS, FSR, XeSS, NIS, TAA-U | FSR, XeSS, NIS, TAA-U |
| DLSS Ray Reconstruction (and sparse rendering, which needs it) | Yes | No |
| DLSS Frame Generation | On GPUs that support it | No |
| FSR Frame Generation | Where supported | Where supported. The ML version needs an AMD Radeon RX 9000 series GPU or later. |
| DLSS-NR (Neural Generation) | With a driver that supports it | No |
| RTX Neural Radiance Cache | Yes | No |
| Auto preset | Medium (Low on RTX 20 series and on RTX 30 series with 8 GB or less) | Low, at half resolution |

Remix Plus fixed several startup crashes on AMD and Intel GPUs and runs the startup shader prewarm there too. After a
GPU crash on those GPUs, the log has `[DeviceFault]` lines that say what the GPU was doing. Some AMD drivers take much
longer to compile the shaders on the first launch.

SHaRC on AMD and Intel GPUs is new and has had little testing on that hardware. The log line
`[RTX] Graphics preset indirect lighting:` says which method runs; include it in a report.

## Drivers

- **NVIDIA**: the runtime checks the driver version at startup. Below the minimum (610.47 on Windows,
  `dxvk.nvidiaMinDriver`), it shows "Your GPU driver needs to be updated" with both versions and exits. Under Wine or
  Proton the minimum is 525.60 (`dxvk.nvidiaLinuxMinDriver`).
- **All GPUs**: a driver without the Vulkan extensions Remix needs gets a message naming the problem, and the log lists
  the missing extensions. Update the driver.

## Windows, Linux and Proton

Remix Plus is built and tested on x64 Windows. On Linux, the Windows build runs in games under Wine or
Proton; see [Linux and Proton](linux-proton.md).
