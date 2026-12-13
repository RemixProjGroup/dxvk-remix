# Hiding texture repetition (hex tiling)

A ground, rock or plaster texture that repeats many times shows its repetition as a grid of the same stones and stains.
Hex tiling breaks the texture into irregular patches. Each patch shows the texture from another place in it, and patches
fade into each other, so the grid disappears. No new textures are needed.

## Using it

1. Open the developer menu, **Game Setup** tab, **Step 1: Categorize Textures**.
2. Click a ground, rock or dirt texture and tick **Hide Texture Repetition**. This adds it to `rtx.hexTilingTextures`.
3. Tune it under **PBR Material Modifiers**, **Opaque**, **Hide Texture Repetition**.

Nothing changes on surfaces whose texture is not tagged.

| Option | Default | What it does |
| :-- | :-- | :-- |
| `rtx.hexTiling.enable` | on | Switches the effect for every tagged surface at once, to compare. It is on because the tag is what opts a texture in. |
| `rtx.hexTiling.cellSize` | 0.5 | The size of a patch, in repeats of the texture. Smaller hides more, larger keeps big shapes whole. |
| `rtx.hexTiling.blendSharpness` | 16 | How narrow the borders between patches are. Low values look washed out, high values can show as lines. |
| `rtx.hexTiling.heightInfluence` | 32 | How strongly the height map decides which patch shows at a border. Stones and twigs then mostly stay whole instead of half see-through. 0 ignores the height map, and materials without one are not affected. |
| `rtx.hexTiling.enableRotation` | off | Also turns every patch by a random angle. Only for textures without a direction. |
| `rtx.hexTiling.blendPrimarySurfaces` | on | Mixes the patches smoothly on directly visible surfaces and in mirrors instead of picking one at random. |

**Good textures:** ground, gravel, dirt, grass, rock, plaster, rust, snow.

**Bad textures:** bricks, planks, tiles, fabric weaves, text, and anything else with lines that must continue. The lines
break at the patch borders. Textures that hold several unrelated images (atlases) do not work either, because a patch
can show a neighbouring image.

**Rotation** also turns what is painted into the texture, such as shadows, wood grain and sand ripples. Where the texture
is stretched more in one direction than in the other, the turned patches look sheared.

Other ways to put an object in the category:

- USD mods: `bool remix_category:hex_tiling = 1` on the mesh, like the other categories.
- Remix API: `REMIXAPI_INSTANCE_CATEGORY_BIT_HEX_TILING` on the instance (API 1.13), or
  `AddTextureHash("rtx.hexTilingTextures", "0x...")`.

### Where it does not apply

The tag is ignored on: cutouts and blended surfaces, decals, particles and beams, animated water, world-space UI, sky,
hair cards, eyes, screens that show another camera, sprite sheets, generated texture coordinates, baked terrain, terrain drawn as
decals, materials with the subsurface diffusion profile, translucent and portal materials, and textures that are clamped instead of
repeated.

### Known limits

- The patches follow the texture coordinates. Where two meshes meet and their coordinates do not continue into each other,
  or jump by whole repeats, the patches do not line up and the border can show as a line.
- A seam zone mixes two or three unrelated parts of the texture, so contrast is a little lower there.
- Large shapes of the same height, such as dense cobbles, can still merge at a border. The height map also favours raised
  parts, so a texture with dark gaps between bright stones can get a few percent brighter.
- With displacement, the patches are mixed with the parallax of one patch, picked at random. Strong relief can look
  slightly doubled or grainy in the borders.
- Displaced silhouettes (`rtx.displacement.shell.enable`) are off for tagged surfaces. They keep the other SCCR features.
- The coat weight texture and the detail layers of a material take one random patch, also on primary surfaces.

## How it works

The shared maths is in `src/dxvk/shaders/rtx/utility/hex_tiling.h` (unit test: `test_hex_tiling`). The texture plane is
covered by a grid of equilateral triangles. Each corner is the centre of a hexagonal cell with a random offset into the
texture, and an optional random angle, both hashed from the cell's integer coordinates. A point gets the three cells at
its triangle's corners, weighted by its barycentric coordinates raised to `blendSharpness` and normalised. The grid is the
one of Heitz and Neyret 2018, "High-Performance By-Example Noise using a Histogram-Preserving Blending Operator".

**One read.** `surfaceInteractionApplyHexTiling` picks one of the three cells at random with its weight as the probability
and moves the hit's texture coordinates into it. It runs once per hit, before the displacement march, so the height,
albedo, normal, roughness, metallic and emissive maps all come from the same cell. The average over many samples is the
three-cell mix. The texture gradients stay those of the unmoved coordinates, so the mip level does not jump at a border.
With rotation, the gradients, the tangent frames and SCCR's base surface turn along.

**Three reads on primary surfaces.** The denoiser guides (albedo, normal, roughness) must be free of noise: DLSS Ray
Reconstruction takes them as the truth about the surface, and the composite multiplies the denoised light with the albedo
of this frame. With `blendPrimarySurfaces` the G-buffer passes therefore read the other cells too and mix them. Cells with a
weight below 1/256 are skipped, so the larger part of a surface still takes one read. Light bounces always take one read,
since their noise is averaged with the rest of the path's.

**Height at the borders.** On primary surfaces whose material has a height map, the three cells' heights are read first
and each weight is multiplied by `exp(heightInfluence * (height - highest))`. The border then follows the relief instead of
a straight line. The parallax pick uses the same weights, so the relief mostly comes from the patch that is seen.
It costs one read of the height map per cell. Light bounces keep the plain weights. Brightness or
colour are not used in place of a missing height map: on leaves and cracked mud that gave specks and torn edges, and
it made the borders up to 10% brighter.

**Random numbers.** The pick is a hash of the frame, the hit's barycentrics, its primitive and its surface. It takes nothing
from the path's random sequences, so other effects see the same numbers with and without it, and code that evaluates
the same hit twice in a frame gets the same cell.

**Opacity** never sees the moved coordinates: it is not applied in `visibility.slangh`, the opacity-only material path, the
opacity micromap bakers, the raster first hit or the unordered resolves, and surfaces with opacity are not eligible
(`isHexTilingEligible`, `rtx_instance_manager.cpp`).

**Emissive triangles.** NEE cache light samples (`nee_cache_light.slangh`) apply the same function, so a light sample and a
bounce that hits the same triangle have the same average radiance. The candidate weights read the unmoved texture, which
only affects the noise.

**Storage.** The surface flag is bit 31 of `Surface::data13.z`, and the settings take two former padding words of
`OpaqueMaterialArgs`. No GPU record or ray payload grows.

## Supporting baked terrain

Baked terrain is excluded: its texture is one atlas of cascades that covers the world once around the camera, so there is
no repetition left to hide in it and moved coordinates would leave the cascade. The repetition is baked in earlier, where
the terrain baker draws the game's tiled textures into the cascades. Supporting it means applying the cells there:

- The baker knows the tiled coordinates there, and can read all three cells, since the result is kept over frames.
- Every texture of a draw (albedo, normal, roughness, height) needs the same cells, and the height range used for the
  displacement must not change.
- The albedo is drawn with the game's own pixel shader, which would need the moved coordinates injected. That is the
  hard part. The other textures of shader model 2 and later draws go through a preprocessing compute pass
  ([TerrainSystem.md](TerrainSystem.md)), which is simple to extend, but must agree with the albedo.
- The tag would have to reach the bake (`TerrainBaker`), and changing a setting would have to re-bake.
