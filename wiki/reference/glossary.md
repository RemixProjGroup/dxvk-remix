# Glossary

Terms used across the wiki, in alphabetical order.

**Asset hash**
:   The number Remix computes for a game's mesh, texture or light to recognise it across frames and sessions. Mods name
    what they replace by hash, written as 16 hex digits (`mat_<HASH>`, `mesh_<HASH>`, `light_<HASH>`). See
    [RemixModOrder.md](../../documentation/RemixModOrder.md).

**Auto (preset)**
:   The default graphics preset. It picks Medium on NVIDIA RTX 30, 40 and 50 series GPUs, and Low on RTX 30 cards with
    8 GB or less, RTX 20 and older GPUs and other vendors. It never picks above Medium. See
    [What Auto picks](../players/presets-and-performance.md#what-auto-picks).

**BLAS, TLAS**
:   The ray tracing structures: a BLAS (bottom-level acceleration structure) holds one mesh or group of meshes, and the
    TLAS (top-level) holds all of them for a frame.

**Bridge**
:   The part that lets a 32-bit game use the 64-bit runtime: a 32-bit `d3d9.dll` in the game folder sends the game's
    D3D9 calls to a 64-bit server, `NvRemixBridge.exe`, which runs the runtime. See [Install](../players/install.md).

**Capture**
:   A snapshot of a game scene saved as USD in `rtx-remix/captures/`, taken from the developer menu's Enhancements tab.
    Mod authors build replacements on top of it. See [captures and replacements](../modders/captures-and-replacements.md).

**Color grade**
:   A look applied before the tone curve. Picked in the Alt+X menu; files in `rtx-remix/colorgrade/`. See
    [HDR, color and screenshots](../players/hdr-color-screenshots.md#color-grade).

**Denoiser**
:   The pass that turns the noisy path-traced image into a clean one: NVIDIA's NRD, or DLSS Ray Reconstruction.

**Developer menu**
:   The full settings window, opened with **Developer Settings Menu** at the bottom of the Alt+X menu. Its tabs hold
    every renderer setting, the game setup, mod tools and host settings. Most of its settings save to `rtx.conf`. See
    [The developer menu](../players/alt-x-menu.md#the-developer-menu).

**DLSS-NR**
:   DLSS 3D-Guided Neural Generation, an optional neural enhancement of the final image on NVIDIA RTX GPUs.

**Frame generation**
:   Inserting generated frames between rendered ones: DLSS Frame Generation or FSR Frame Generation. See
    [Presets and performance](../players/presets-and-performance.md#frame-generation).

**Frontend**
:   A way game draws reach the runtime's scene: the D3D9 frontend for D3D9 games, or the Remix API for hosts. See
    [Architecture](../developers/architecture.md).

**Game setup**
:   A game's Remix configuration in its `rtx.conf`: which textures belong to which [texture
    category](../modders/texture-categories.md), the scene scale and other options. It is edited in the developer menu's
    Game Setup tab.

**Game value**
:   A named text value a game plugin publishes with `remixapi_SetGameValue(key, value)`. Remix Logic graphs, RemixFX
    effect parameters and the runtime's own `__<ns>.*` keys (such as `__sky.*`) read them. See
    [Remix Logic](../modders/remix-logic.md#inputs-from-the-game-and-from-options).

**Host**
:   A game, emulator or plugin that calls the Remix C API instead of drawing through D3D9. A D3D11 host renders from its
    own D3D11 device.

**Host settings**
:   A plugin's own options, registered with `remixapi_RegisterHostSetting`. They show as live controls in the developer
    menu's Host Settings tab, and chosen ones in the Alt+X menu. See [Remix Plus extensions](../api/extensions.md).

**Layer**
:   Two meanings. A **USD layer** is one file of a mod or capture; layers stack, and stronger layers override weaker
    ones. An **option layer** is one source of settings (`dxvk.conf`, `rtx.conf`, `user.conf`, and others); the
    runtime resolves them in a fixed order. See [Remix Config](../../documentation/RemixConfig.md).

**Light BVH**
:   An optional light selection (`rtx.lightSampling.mode = 1`) that picks lights by their bounds, power and direction,
    for scenes with very many lights. RTXDI is the default.

**Mod**
:   A folder in `rtx-remix/mods/` with a `mod.usda`, `mod.usd` or `mod.usdc` that replaces game materials, meshes or
    lights. See [Installing Remix mods](../../documentation/RemixModsForPlayers.md).

**NRC**
:   RTX Neural Radiance Cache: an AI cache of bounced light, trained while the game runs. NVIDIA GPUs only, chosen by
    hand with the Custom preset.

**NUMOS**
:   The physically based sky, clouds, haze and weather renderer, a separate project used by Remix Plus. On with
    `rtx.skyMode = 1`. See [Sky and weather](../players/sky-and-weather.md).

**OMM (opacity micromap)**
:   A precomputed cut-out mask that lets rays skip transparent texels in hardware. See
    [OpacityMicromap.md](../../documentation/OpacityMicromap.md).

**Path tracing**
:   Rendering by tracing rays of light through the scene, with shadows, reflections and bounced light from the same
    rays. Remix replaces the game's own rendering with it.

**Path Tracing: Performance**
:   The cheaper path tracing mode the Medium, Low and Very Low presets use. See
    [PtPerformance.md](../../documentation/PtPerformance.md).

**Plugin**
:   A game-specific add-on that drives Remix through the Remix API: it can report the camera, lights, weather and game
    state. See [Plugins and frontends](../developers/plugins-and-frontends.md).

**Pre-exposure**
:   Scaling the light to the current exposure before it is stored, so dark and bright scenes keep their precision.

**Preset**
:   A graphics preset (Ultra, High, Medium, Low, Very Low, Custom, or Auto, which picks one for your GPU). See
    [Presets and performance](../players/presets-and-performance.md). Not to be confused with a weather preset or a
    color grade preset.

**Problem notice**
:   A small on-screen notice, when a game's setup turns it on, that names a crash in the previous session or a problem
    the game's plugin found. See [Troubleshooting](../players/troubleshooting.md#the-problem-notice).

**Ray Reconstruction (DLSS-RR)**
:   NVIDIA's AI denoiser, part of DLSS. On by default on NVIDIA RTX GPUs, and needed for sparse rendering.

**Remix Logic**
:   Node graphs in mods that drive a mod's assets from inputs such as game values and time. See
    [Remix Logic](../modders/remix-logic.md).

**RemixFX**
:   File-based post-processing effects that run in the effect stack. See [RemixFx.md](../../docs/RemixFx.md).

**Replacement**
:   A mod's material, mesh or light that takes the place of the game's own, matched by asset hash.

**ReSTIR GI, RTXDI**
:   NVIDIA's resampling methods: ReSTIR GI for bounced light, used where SHaRC is not available, and RTXDI (ReSTIR DI)
    for picking which lights to sample, the default light selection.

**`rtx.conf`**
:   The game's Remix configuration in the game folder: texture categories, scene scale and other settings from the game
    setup or a mod. Developer menu changes save here.

**Runtime**
:   The 64-bit Remix `d3d9.dll` and the files beside it: the renderer itself. For 32-bit games it lives in `.trex`.

**SCCR**
:   Silhouette Curvature-Corrected Cone Relief, the default displacement mode for height-mapped surfaces. See
    [SccrDisplacement.md](../../documentation/SccrDisplacement.md).

**SHaRC**
:   Spatially Hashed Radiance Cache: a world-space cache of bounced light, the default indirect lighting. See
    [SharcRadianceCache.md](../../documentation/SharcRadianceCache.md).

**Sparse rendering**
:   Tracing lighting for only a share of the pixels and letting Ray Reconstruction fill in the rest.

**`.trex`**
:   The folder next to a 32-bit game's executable that holds the runtime. The bridge also accepts `trex`, for mod
    managers that skip folders starting with a dot.

**Upscaler**
:   Renders at a lower resolution and scales up to the output: DLSS, FSR, XeSS, NIS or TAA-U.

**`user.conf`**
:   Your own settings from the Alt+X menu, in the game folder. Deleting it resets them.

**Weather preset**
:   A file in `rtx-remix/weather/` that sets the NUMOS sky for one kind of weather. See
    [Sky and weather](../players/sky-and-weather.md#weather).
