# Texture categories

A D3D9 game tells Remix nothing about what a draw is: a sky, a piece of the interface, a decal or a puff of smoke all
arrive as textured triangles. **Texture categories** fill that gap. Each category is a list of texture hashes; a draw
that uses a listed texture is handled the way its category says. Setting the categories is the first step of making
a game work well with Remix, and most of a game's `rtx.conf` is these lists.

## How to assign them

- **In the menu.** Developer menu (Alt+X, then **Developer Settings Menu**), **Game Setup** tab,
  **Step 1: Categorize Textures**. Each category is a section with a grid of the textures the game drew; click a
  texture to open its menu and tick the categories it belongs to. **Preserve discarded textures** keeps textures in the grid after the game
  stops drawing them. Save the result to `rtx.conf` from the save controls at the bottom of the developer menu.
- **In `rtx.conf`.** Each category is a hash list option:

  ```ini
  rtx.skyBoxTextures = 0x8DD6F568BD126398, 0xEEF8EFD4B8A1B2A5
  ```

  A higher-priority config layer can remove a hash that a lower one added, with a leading `-`
  (`rtx.ignoreTextures = -0x8DD6F568BD126398`). See [Remix Config](../../documentation/RemixConfig.md#value-types).
- **From a Remix API plugin.** `AddTextureHash(category, hash)` and `RemoveTextureHash(category, hash)` add and remove
  a hash at run time. The category is the option's full name, such as `rtx.skyBoxTextures`. Plugins that draw
  through the API set categories per instance instead, with the `remixapi_InstanceCategoryBit` flags
  ([API reference](../../docs/RemixApi.md)).

## The categories

The menu name comes first, then the option. Some names end in "(optional)" in the menu. The descriptions in
[`RtxOptions.md`](../../RtxOptions.md) are the full reference.

| Menu name | Option | What it does |
| :-- | :-- | :-- |
| UI Texture | `rtx.uiTextures` | Screen-space interface. Rasterized on top of the ray traced image. The first UI texture drawn in a frame starts the ray traced frame, so a UI texture drawn too early has side effects. |
| World Space UI Texture | `rtx.worldSpaceUiTextures` | Interface that sits in the 3D scene, such as markers and in-world screens. |
| World Space UI Background Texture | `rtx.worldSpaceUiBackgroundTextures` | A workaround for world-space UI with a coplanar background: pushes the background back. |
| Sky Texture | `rtx.skyBoxTextures` | The sky and anything meant to be infinitely far away. Rendered as sky, not as geometry. |
| Ignore Texture | `rtx.ignoreTextures` | Skipped entirely: not ray traced. For effects or geometry unsuited to ray tracing. The cheapest choice. |
| Hide Texture Instance | `rtx.hideInstanceTextures` | Hidden from rendering but still captured. A development tool while you replace something; use Ignore in a release. |
| Lightmap Textures | `rtx.lightmapTextures` | Baked lighting in older games. Ignored when Remix picks a draw's material texture. |
| Ignore Lights | `rtx.ignoreLights` | Game lights (by light hash) that are not ray traced. |
| Particle Texture | `rtx.particleTextures` | Blended billboard particles. Rendered with cheaper, approximate lighting that usually looks better too. |
| Particle: Always Rasterize | `rtx.rasterParticleTextures` | Drawn over the ray traced image instead of ray traced: much cheaper, but lights nothing, casts no shadows and is missing from reflections ([Raster particles](../../documentation/RasterParticles.md)). Remix Plus only. |
| Particle: Always Path Trace | `rtx.pathTracedParticleTextures` | Stays ray traced when `rtx.rasterParticles.taggedParticles` rasterizes the other particles. For particles that should light the scene. Remix Plus only. |
| Hair Cards Texture | `rtx.hairCardTextures` | Alpha-tested hair cards: kept as cutouts with fine detail and no backface culling. |
| Hide Texture Repetition | `rtx.hexTilingTextures` | Breaks a tiled texture into random patches so that its repetition does not show. For ground, rock and dirt, not for bricks, planks or tiles ([Hex tiling](../../documentation/HexTiling.md)). Remix Plus only. |
| Beam Texture | `rtx.beamTextures` | Particles or emissive blends shaped like beams (a laser), which must not turn like a billboard in reflections. |
| Add Light to Textures | `rtx.lightConverter` | Spawns an effect light at the draw's center. Use it for textures that are few on screen. |
| Decal Texture | `rtx.decalTextures` | Decals: blended over the surface below, with a small offset against coplanar geometry. |
| Terrain Texture | `rtx.terrainTextures` | Terrain albedo textures that the game blends; Remix bakes them into one terrain texture ([Terrain](../../documentation/TerrainSystem.md)). |
| Water Texture | `rtx.animatedWaterTextures` | Static water planes whose normals Remix animates (with `rtx.opaqueMaterial.layeredWaterNormalEnable`). |
| Anti-Culling Texture | `rtx.antiCulling.antiCullingTextures` | Objects kept by anti-culling ([Anti-culling](../../documentation/AntiCullingSystem.md)). |
| Motion Blur Mask-Out Textures | `rtx.postfx.motionBlurMaskOutTextures` | Excluded from motion blur. |
| Player Model Texture, Player Model Body Texture | `rtx.playerModelTextures`, `rtx.playerModelBodyTextures` | The third-person player model: in shadows and reflections, not in the primary view. |
| Opacity Micromap Ignore Texture | `rtx.opacityMicromapIgnoreTextures` | Gets no opacity micromap. Rarely needed. |
| Ignore Baked Lighting Textures | `rtx.ignoreBakedLightingTextures` | Drops lighting the game baked into texture factors and vertex colors. |
| Ignore Alpha Channel of Textures | `rtx.ignoreAlphaOnTextures` | Renders fully opaque, ignoring the texture's alpha. |
| Raytraced Render Target Textures | `rtx.raytracedRenderTargetTextures` | Screens that show another camera's view (by descriptor hash). |
| Particle Emitters | `rtx.particleEmitterTextures` | Objects that emit Remix particles with their own material. |
| Smooth Normals | `rtx.smoothNormalsTextures` | Geometry that gets smooth normals computed on the GPU, for meshes without good normals. |

Apart from those marked as Remix Plus only, these categories are the same as upstream RTX Remix's, so the categories of an upstream `rtx.conf` carry over.

## Common mistakes

- **UI drawn early.** Tagging a texture as UI that the game draws before the 3D scene starts the ray traced frame too
  early. Tag only true screen-space UI.
- **Ignore vs Hide.** Hide keeps the draw in the scene and in captures and costs more. Use Ignore in a released
  setup.
- **Particles left untagged.** Untagged blended particles are treated as regular geometry and look and cost worse.
- **Sky not tagged.** An untagged sky box is ray traced as nearby geometry and blocks light. With the NUMOS sky
  (`rtx.skyMode = 1`) the game's sky is replaced; see [Weather presets](weather-presets.md).
- **Decals without the category.** Untagged decals fight with the surface below (z-fighting in ray traced form).

For the performance side of each choice, see the
[D3D9 performance guide](../../docs/D3D9-Performance.md#categorize-textures).
