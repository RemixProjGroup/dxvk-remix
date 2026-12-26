# Texture cutouts

A texture cutout cuts holes into a ray traced surface where a mask texture says so, independent of the albedo's alpha. Games use such masks to open walls for windows and doors, or to cut terrain under a building. This document describes how the ray tracing side works. Any producer can feed it: the world-space shader capture is the first one (see [WorldSpaceShaderCapture.md](WorldSpaceShaderCapture.md#texture-cutouts)).

## The contract

A draw's cutout has three parts.

- **The mask.** `OpacityCutoutDesc` (`rtx_materials.h`) holds the mask texture, the sampler state to read it with, the channel (0-3), and a negate flag. A producer sets it on `SceneDraw::cutout`, or on `frontend::SceneInstanceDesc::cutout` for a frontend.
- **The mask coordinates.** They are the geometry's second texture coordinate set (`RasterGeometry::texcoord1Buffer`, `R32G32_SFLOAT`).
- **Two terms per vertex.** `RasterGeometry::cutoutTermsBuffer` holds two half floats (`R16G16_SFLOAT`): the mask term's offset and the gate term. Both are interpolated linearly over the triangle.

A hit is cut away where both of these are below zero:

```
mask term = (negate ? -1 : 1) * mask[channel] + terms.x
gate term = terms.y
```

This is a D3D9 `texkill` of `max(mask term, gate term)`. A producer without a gate writes a gate term below zero everywhere, so the mask term alone decides.

## Surface record

The cutout uses the spare bits of the 256-byte surface record (`surface_shared.h` has the exact layout):

- Buffer flags (`data0b.z`): bit 8 marks a cutout, bit 9 negates the mask channel, bits 10-13 hold the terms' offset from the first texture coordinates in dwords (signed, -8 to 7), and bit 14 marks a cutout of an opaque draw. Bit 15 is the last spare bit of this word.
- Texture flags (`data13.z`): bits 19-20 hold the channel. The mask's sampler index takes 11 bits, because the bindless sampler table holds 2048 samplers: its low 10 bits are bits 21-30, and its high bit is bit 16. That uses up the spare texture flag bits.
- `data15.w`: the high 16 bits hold the mask's texture index. The low 16 bits stay the SCCR shell slot, which `SccrShellManager::patchSurfaceRecord` rewrites without touching the high half.

The terms share the first texture coordinate set's buffer and stride, like the second set does (`texcoord1DwordOffset`). A surface only gets a cutout when both its second set and its terms lie in that buffer.

## Geometry

Both the copy path and the interleaver keep the cutout's streams:

- Interleaved vertices that are copied whole keep the second set and the terms where they are.
- `RtxGeometryUtils::interleaveGeometry` writes the second set right after the first texture coordinates, and the terms after it, 4 dwords past the first set. A draw with a cutout is always interleaved on the GPU (`interleaveCutout` in `interleave_geometry.h`).
- The exact decode of Remix API meshes writes no cutout streams, so its layout has none.
- A pass that corrects positions in place, such as the view model correction, writes only the first three dwords of each vertex and leaves the terms alone.

A geometry without a cutout keeps the layout it had before.

## Shading

`surfaceCutoutCuts` (`opaque_surface_material_interaction.slangh`) reads the mask with the second set's coordinates and footprint, through the producer's sampler, without a material's mip bias. A sampler without mip levels (`mipmapLodMax` 0, a D3D9 mip filter of NONE) reads the mask's first level at every distance, because a producer that never reads the smaller levels can leave them without the holes. It skips the read where the gate term keeps the hit. `surfaceApplyCutout` sets a cut hit's opacity to 0. Where the draw was opaque (buffer flag bit 14), it sets a kept hit's opacity to 1, so the albedo's alpha does not cut anything the game kept.

It runs at the end of `opaqueSurfaceMaterialApplyTextureOperations`, which every opacity evaluation of an opaque material goes through: the resolver's material evaluation, `opaqueSurfaceMaterialInteractionCalcOpacity` (the raster first hit and the alpha test paths), and the core-material visibility rays, which pass their own geometry surface (`coreVisibilityCalcOpacity`).

`SURFACE_OPACITY_CUTOUT` (`shared_constants.h`, default 1) compiles the test in. A kernel can compile it out with 0.

## Instances

- `InstanceManager::updateInstance` makes a cutout of an opaque draw alpha tested (not fully opaque, blending off), so its hits are evaluated instead of taken as opaque. It does so only when the mask has an image and the geometry kept the cutout's streams.
- `RtSurface::gpuAlphaState` writes such a surface as fully opaque again if it has no cutout in the end, for example when its mask index does not fit the record. Alpha testing it would otherwise take its opacity from the albedo's alpha. Such a surface still costs the alpha-tested path, so `SceneManager::updateCutout` counts these updates and logs the count at 1, 10, 100, 1000 and every 10000.
- `SceneManager::updateCutout` tracks the mask texture and sampler, holds a texture manager reference to the mask per instance, and releases it when the mask changes or the instance goes away. Copies the renderer makes (view model, player model and portal copies) hold no reference, like their surface material: they take the mask index from their original on every update and go away with it.
- Decals and particles are not cut (`OpacityCutoutDesc::appliesTo`), since their blending and sorting assume the draw's own alpha.
- Opacity micromaps bake the albedo's opacity alone, so instances with a cutout get none.

## Blended cutouts

D3D9 games often draw leaves, signs and other cut-out surfaces with an alpha test and an alpha blend at once. The alpha test makes the holes, and the blend only softens the edges. Ray traced as a blended surface, such a mesh is slow: every ray stops at every layer it passes, also where the opacity micromap already knows the leaf to be solid, and dense leaves can turn dark.

With `rtx.solidBlendedCutouts` (off by default, **Trace Blended Cutouts as Solid** in the D3D9 settings) `D3D9Rtx::keepBlendedCutoutSolid` turns the blend of such a draw off. The draw keeps its alpha test, with a reference raised so that the surface covers as much as the blend did (`material_probe::solidAlpha`): of the texels the game's test keeps, as many stay solid as their alphas add up to. For a leaf with a hard outline that is about one half. Thin twigs, whose alpha seldom reaches one half, are cut lower and keep their area. It applies where all of these hold:

- The blend is source alpha over inverse source alpha, and the draw tests and writes depth.
- The alpha test keeps what lies above its reference.
- The opacity is the colour texture's alpha alone. A factor from the vertex colour or from a constant is a fade, such as a soft edge painted on a mesh or an object that the game fades out, and stays blended.
- At most half of what the texture shows is half transparent. `material_probe::alphaShares` measures this once per upload, from up to 32 by 32 blocks of the largest level: of the texels with an alpha of at least 1/8, the share below 7/8. Leaves, signs and wrecks lie below one half. Panes, smoke and glows lie above four fifths. Dry twigs, as on a tumbleweed, can lie as high. They take part as well where at least a quarter of the texture is clear, which a pane is not, and the game's test cuts at 32 of 255 or higher, which smoke is not. Other formats than DXT1, DXT3, DXT5, A8R8G8B8, A4R4G4B4 and A1R5G5B5, and textures that the game refills as dynamic ones, stay blended.

The log names each texture once (`[BlendedCutouts]`). Textures loaded before the option was turned on are not measured, so set it in the configuration file.

## Light through cutouts

A game lights a leaf evenly from all sides. Path traced as an opaque surface, a plant with the sun behind it is nearly black, because leaves are painted dark and the side the camera sees gets only what the sky and the ground send there. With `rtx.cutoutTransmission` above 0 (off by default, **Light Through Cutouts** in the D3D9 settings) `D3D9Rtx::letLightThroughCutout` marks the draw's material, and `LegacyMaterialData::as<OpaqueMaterialData>` gives it the thin-walled transmission of [FoliageSystem.md](FoliageSystem.md).

- The share w is relative to the reflected light. At 1, light that falls on one side leaves equally on both.
- The texture is the colour of the lit side. Thin-walled transmission splits the albedo between both sides, so the albedo is raised to 1 + w times the texture and w / (1 + w) of it is transmitted. The lit side keeps its brightness.
- A draw takes part when it is alpha tested, writes depth, is not blended (a blended cutout counts once `rtx.solidBlendedCutouts` has made it solid), glows with no colour of its own, and at least a quarter of its texture is clear (`material_probe::alphaShares`). Broken walls and wrecks have fewer holes. Fences and gratings take part, since a texture does not tell them from leaves.
- The first such material switches the ray tracing passes to their `layers` kernels ([ShaderVariants.md](../docs/ShaderVariants.md)), which cost a little more GPU time.

## Limits

- The second texture coordinate set carries the mask coordinates. A surface with a cutout does not use a real second set for secondary texture coordinate layers ([SecondaryTexcoordLayers.md](SecondaryTexcoordLayers.md)); those read the first set instead. A Remix API mesh with its own second set cannot carry a cutout.
- A mask texture index above 65534 or a sampler index above 2047 does not fit the record. Such a surface is not cut, and the log says so once.
- Only the opaque material applies the cutout. A replacement material that is translucent or a ray portal ignores it.
- The terms are interpolated linearly, as the game's rasterizer does. A producer whose terms are not linear in screen space and object space at the same time can differ from the game near triangle edges.
