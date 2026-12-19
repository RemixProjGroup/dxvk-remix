# Legacy material protocol

A game wrapper that turns a shader-based D3D9 game into fixed-function draws loses what the game's pixel shaders knew:
which texture is the normal map, where the glow map sits, how glossy the surface is. The legacy material protocol lets
the wrapper pass that on through D3D9 render states that the D3D9 spec leaves unused. The D3D9 frontend reads them per
draw when `rtx.fnvProtocol.enable` is on (default off).

The values and their meanings are those of the New Vegas RTX runtime, so a wrapper written for it works unchanged.

## Render states

Both `0` (the D3D9 default) and `0xFEFEFEFE` mean "absent", for every state.

| State | Meaning |
|---|---|
| 42 | Extra instance categories for the draw, as a bit mask in the runtime's `InstanceCategories` order (`rtx_scene_types.h`, bit 0 = World UI, 3 = Ignore, 9 = Hidden, 10 = Particle, 12 = Decal Static, 18 = Animated Water). They are added to the categories of the draw's texture, and only for draws with a texture at the first stage. Bits past the last category are ignored. |
| 149 | Bits 0-3: the diffuse texture's stage. Bits 4-7: the normal map's stage. Bits 8-11: the glow map's stage. Bits 12-15: the height map's stage. `0xF` means none. Bit 16: the normal map is an RGB tangent-space map (X and Y in red and green, 0.5 = flat). Bit 17: the normal map's alpha is a gloss or specular mask. Bit 18: bits 24-31 hold the metallic constant (0-255 for 0-1). |
| 169 | The Blinn-Phong glossiness exponent, as the bits of an IEEE float. |
| 177 | The glow tint, as a `D3DCOLOR`. |

Render states 169 and 177 are read only while 149 is set. A draw without 149, or whose diffuse stage holds no 2D
texture, keeps the standard legacy material. The textures are read from the device state at the named stages, so they
need no fixed-function stage of their own. The albedo stays the texture of the draw's first stage: the wrapper binds
the diffuse texture there too.

Bit 31 of render state 42 (keep this draw on the per-draw path) is not part of this reader. A wrapper that uses it
sets `rtx.d3d9v2.perDrawRenderState = 42`, `rtx.d3d9v2.perDrawRenderStateBit = 31` and
`rtx.d3d9v2.perDrawRenderStateUnmarkedValue = 0xFEFEFEFE`.

## The material a protocol draw gets

- **Normal map:** the texture at the normal stage. With bit 16 it is read as unsigned tangent-space X and Y with Z
  rebuilt (the `NormalTangentXY` host encoding). Without it, it is read as Remix's own octahedral encoding.
- **Roughness:** from the glossiness exponent `n`, the perceptual roughness `sqrt(sqrt(2 / (n + 2)))`. Without 169 the
  draw keeps `rtx.legacyMaterial.roughnessConstant`.
- **Gloss in the normal map's alpha** (bit 17, `rtx.fnvProtocol.normalAlphaMode = 1`, and a normal map format with at
  least 4 bits of alpha, such as DXT3, DXT5 or A8R8G8B8): a view of the normal map whose red channel reads its alpha is
  the material's roughness texture, read as smoothness. The roughness is `max(1 - alpha, rtx.fnvProtocol.glossRoughnessMin)`.
  Normal maps without alpha (DXT1, X8R8G8B8) keep the roughness of the glossiness exponent.
- **Metallic:** bits 24-31 with bit 18, else 0.
- **Glow map:** the texture at the glow stage is the emissive texture, with intensity
  `rtx.fnvProtocol.glowEmissiveIntensity` times the brightest channel of the tint (177). A draw without a glow stage
  keeps whatever emissive map it had, such as one from `rtx.glowTextures`.
- **Height map:** the texture at the height stage, with `rtx.fnvProtocol.heightDisplaceIn` as its parallax depth and no
  outward displacement.

The protocol needs no change to the GPU material records: everything above maps onto inputs the opaque material
already has.

## Differences from the New Vegas RTX runtime

- **Specular mask** (bit 17 with `normalAlphaMode = 0`): that runtime made texels with a low alpha fully rough
  (`roughness = lerp(1, r, alpha)`). Remix Plus ignores the alpha in this mode and keeps the roughness of the
  glossiness exponent. Set `normalAlphaMode = 1` for gloss maps.
- **`rtx.fnvProtocol.glossRoughnessMax` below 1:** applies to terrain layers only. On D3D9 draws, gloss 0 is always
  roughness 1, and `glossRoughnessMin` is a floor rather than the low end of a linear range. At the defaults (0 and 1)
  both give the same roughness.
- **Glow tint hue:** the tint scales the glow map by its brightest channel, and its hue is not applied. A white glow map
  with a coloured tint glows white. The opaque material has no input that colours an emissive texture without also
  colouring the albedo.
- **Default:** `rtx.fnvProtocol.enable` is off, so a game's `rtx.conf` turns it on.
- Not carried over: `rtx.fnvProtocol.apiGlowTint` and the `rtx.fnvProtocol.logMaterials*` diagnostics.
