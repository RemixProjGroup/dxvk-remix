# Features

Remix Plus rendering features at a glance, each with a link to the page that explains how it works and to the page
where you set it. The full list of changes is in the [changelog](../../docs/CHANGELOG.md), and the README's
["What's new"](../../README.md#whats-new-in-remix-plus-v2) tables summarise them.

## Lighting and path tracing

| Feature | What it does | How it works | Where you set it |
| :-- | :-- | :-- | :-- |
| **Path Tracing: Performance** | Path tracing at a lower cost: one cached indirect bounce, a first hit that is traced or rasterized, and sparse shading with Ray Reconstruction. The Medium, Low and Very Low presets use it. | [PtPerformance.md](../../documentation/PtPerformance.md) | [Presets and performance](../players/presets-and-performance.md#path-tracing-performance) |
| **SHaRC radiance cache** | A world-space cache of bounced light that lets indirect paths end early. The default indirect lighting on every GPU with the features it needs. | [SharcRadianceCache.md](../../documentation/SharcRadianceCache.md) | The graphics presets |
| **Light gobos** | Spot lights project a texture, like a slide projector: window frames, foliage shadows, flashlight lenses. Authored in mods. | [LightGobos.md](../../documentation/LightGobos.md), setup in [docs/LightGobos.md](../../docs/LightGobos.md) | [Lights](../modders/lights.md) |
| **Foliage** | Light that passes through thin leaves and grass, from RTX Remix's subsurface model. | [FoliageSystem.md](../../documentation/FoliageSystem.md) | Materials in mods |

## Geometry and surfaces

| Feature | What it does | How it works | Where you set it |
| :-- | :-- | :-- | :-- |
| **SCCR displacement** | The default displacement mode: deep, stable relief on height-mapped surfaces, with an optional shell-tracing mode that keeps relief connected across triangle edges. | [SccrDisplacement.md](../../documentation/SccrDisplacement.md) | The graphics presets set its quality; materials in mods |
| **Opacity micromaps** | Precomputed cut-out masks that let rays skip the transparent parts of foliage and fences in hardware. Their detail follows each texture's resolution. | [OpacityMicromap.md](../../documentation/OpacityMicromap.md) | On by default |
| **Anti-culling** | Keeps objects the game culled outside the view in the ray traced scene, so shadows and bounced light do not flicker. From RTX Remix. | [AntiCullingSystem.md](../../documentation/AntiCullingSystem.md) | A game's `rtx.conf` |
| **Terrain** | Bakes the game's layered terrain into one material for ray tracing. From RTX Remix. | [TerrainSystem.md](../../documentation/TerrainSystem.md) | A game's `rtx.conf` |
| **Energy-conserving BSDF** | The opaque material model after OpenPBR Surface: rough metals keep their brightness, no material reflects more light than it receives, and materials can opt in to a coat with colour and per-pixel weight, a fuzz (sheen) layer, a thin-film IOR and a metal tint. On for all opaque materials by default; a project can set mode 0 (Legacy) in its `rtx.conf` for the earlier look. | [EnergyConservingBsdf.md](../../documentation/EnergyConservingBsdf.md) | [Using the energy-conserving BSDF](../../documentation/EnergyConservingBsdfGuide.md); materials in mods or the Remix API |

## D3D9 shader games

!!! info "On `dev`, not in a release yet"

| Feature | What it does | How it works | Where you set it |
| :-- | :-- | :-- | :-- |
| **World-space capture** | Path traces D3D9 games that place their geometry with vertex shaders, by replaying each draw with its camera constants replaced. Materials come from the pixel shaders' samplers; lights from shader constants, light volumes and baked vertex colors. Off by default. | [WorldSpaceShaderCapture.md](../../documentation/WorldSpaceShaderCapture.md), [ShaderLightingCapture.md](../../documentation/ShaderLightingCapture.md) | [Setting up a game](../../documentation/WorldSpaceShaderCaptureGuide.md); developer menu, Game Setup > Step 2 > Shader Support (Experimental) |

## Image and post-processing

| Feature | What it does | How it works | Where you set it |
| :-- | :-- | :-- | :-- |
| **RemixFX effects** | File-based post-processing effects in an ordered stack, with access to depth, motion vectors and normals. | [RemixFx.md](../../docs/RemixFx.md) | [Post-processing](../modders/post-processing.md) |
| **Post-processing stack** | The order and color domains the effects run in: depth of field, motion blur, bloom, tone mapping, NTSC/VHS and others. | [PostProcessingStack.md](../../docs/PostProcessingStack.md) | [Alt+X > Graphics > Post Effect Settings](../players/alt-x-menu.md#post-effect-settings) |
| **NTSC/VHS** | A composite video and tape look, run after tone mapping. | [NTSC.md](../../NTSC.md) | [Post-processing](../modders/post-processing.md) |
| **HDR10, tone curve and color grades** | HDR output that follows Windows, one tone curve, and editable looks. | [HDR, color and screenshots](../players/hdr-color-screenshots.md) | Alt+X > Graphics |

## Sky

| Feature | What it does | How it works | Where you set it |
| :-- | :-- | :-- | :-- |
| **NUMOS sky** | A physically based atmosphere, volumetric clouds, haze, sun, moons, night sky and weather presets. | [Remix Sky API](../../docs/RemixSkyAPI.md) | [Sky and weather](../players/sky-and-weather.md) |

## Frame pacing

| Feature | What it does | How it works | Where you set it |
| :-- | :-- | :-- | :-- |
| **Frame rate limit** | Caps the frame rate by holding the game before its next frame, for steady pacing and low input latency. | [FrameRateLimit.md](../../documentation/FrameRateLimit.md) | [The top of the Alt+X menu](../players/presets-and-performance.md#frame-rate-limit) |
