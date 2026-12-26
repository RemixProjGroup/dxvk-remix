# Surfaces mixed from several textures (shader layers)

Many shader games draw ground, roads and similar surfaces with a pixel shader that mixes several tiling textures by a
mask, by the textures' own alpha, or by a detail texture. The world-space capture used to hand such a draw to the
ground bake, which renders the mix into a texture of limited resolution. With `rtx.worldSpaceCapture.shaderLayers`, the
D3D9 frontend instead reads the mix as a recipe and gives the material the game's own textures, and the path tracer
mixes them at every hit at full resolution. This page describes how that works. The options are in `RtxOptions.md`
(`rtx.worldSpaceCapture.shaderLayers`, `layersFromVertexWeights`, `logShaderLayers`, `checkShaderLayerKeys`,
`orderCoplanarSurfaces`).

The pieces:

- `src/dxso/dxso_layer_recipe.*` reads a pixel shader as a layer recipe and fits each texture read's coordinates to
  what a ray hit knows.
- `D3D9Rtx::prepareShaderLayers`, `routeShaderLayers`, `routeBlendedLayers`, `layerMaps` and `describeShaderLayers`
  (`src/d3d9/d3d9_rtx.cpp`) decide per draw whether the draw is shown with its layers, and build the `LayeredSurfaceDesc`
  (`rtx_materials.h`).
- `SceneManager::trackShaderLayers` turns the description into layer entries in the surface material extension table.
- `opaqueSurfaceMaterialApplyShaderLayers` (`opaque_surface_material_interaction.slangh`) mixes the albedo at the hit.

## The recipe

The pixel shader's colour output is read as `Light x (Detail x Mix) + Added`. Mix is up to four paint textures, mixed
either over each other (`colour = lerp(colour, paint, share)`, the bottom layer first with a share of 1) or summed
(`colour += paint x share`). A layer's share is `saturate(dot(mask texel, m) + a x paint alpha + b)`. Detail is an
optional texture channel per colour lane, scaled as `(scale + scaleByGain x g) x texel + offset + offsetByGain x g`,
where `g` is one lane of an interpolant, such as a lot imposter's `normal.y`, or 0. Light textures, the game's
lighting and fog are not part of the albedo: the path tracer lights the surface.

The derivation and its proof against the shader at many points are described in the comments of
`dxso_layer_recipe.h`. A shader that fails any step gets no recipe, and its draws are handled as before.

## Coordinates

The path tracer knows four things at a hit that the game's coordinates can be built from: the captured texture
coordinate, the captured position, the normal and, on a draw that needs it, a second captured texture coordinate. `dxsoLayerHitCoordinate` replays the draw's vertex shader on the
CPU with the replay's constants (the ones that make the captured position the world position) at 32 random vertices,
and fits the coordinate each texture read takes as an affine map of one of them:

- a map over the captured texture coordinate (u, v) is tried first;
- then a map over the captured position;
- then a map over the second captured texture coordinate, on a draw that has one;
- a value that follows none of them, such as a detail gain, may be fitted over the normal.

A fit must reproduce the shader's value within 2e-4 of its largest size, or the draw gets no layers. Each texture keeps
its map. At most four distinct maps fit in a record. The fitted numbers are rounded, the coefficients to 20 significant
bits and the constant to 1/65536, so that draws whose fits differ only in their last bits share one record.

A road shader can read its asphalt with one coordinate and a strip of painted lines with another one, so that no single
captured coordinate gives both. When a fit fails on a read that takes an interpolant as it comes, and capturing that
interpolant would give the draw all its maps (`dxsoLayerSecondCoordinate`), the capture writes it as a second coordinate from
then on (`captureMissingCoordinate`):

- It goes where a texture cutout's coordinate goes in `CapturedVertex`, so a draw with a cutout has no room for it.
- The choice is kept per vertex shader, pixel shader and first coordinate. It is made once and does not change again.
- It is made when the same maps lacked the coordinate in two different frames. Maps are stored by the constants that reach
  the coordinates, so a coordinate the game moves in every frame is never captured. It would capture the surface again in
  every frame.
- The surface is captured once more, one or two frames after it was first drawn, and stays in the ground bake until then.
- The vertex shaders are compiled for it when the device is created with `shaderLayers` or `opacitySamplers` on. After
  `shaderLayers` is turned on in the menu, it needs a restart.

At the hit, a texture coordinate map reads `SurfaceInteraction::textureCoordinates` or `textureCoordinates1`, a position map the hit in object
space (`objectPosition`), which equals the captured position because captured draws are placed by a translation at
most. The footprint of each read comes from the ray cone, as the material's own texture reads do: the texture
coordinate gradients for a texture coordinate map, and the same ellipse in object space (`positionGradientX` and
`positionGradientY`, computed only on surfaces with `hasShaderLayers`) for a position map. The reads use `SampleGrad`
with the game's sampler state, patched with Remix's anisotropic filtering and mip bias, so a distant road keeps its
detail along the view direction.

The position footprint is not clamped to the triangle as the texture gradients are in `kFootprintFromRayOriginClamped`.
That mode is used only where NEE samples an emissive triangle, whose emission is read and whose albedo is not, so the
layered albedo never meets it.

A map over the normal undoes how the vertex format stores the normal (`dxsoNormalStorage`): a byte format such as
D3DCOLOR or UBYTE4N holds (n + 1) / 2, which the game's shader turns back into n. Floats and formats with a sign hold n
itself. Without this step the grain of a distant lot, which must fade out on its walls, would show there at full strength.

A map over the normal reads the hit's shading normal (`geometryNormal`). It differs from the game's interpolated vertex
normal only where the shading normal is bent towards the triangle's at a grazing view, or where the capture has no
normals. Ground pieces are nearly flat, and a detail gain such as a lot imposter's `normal.y` changes by less than
1 - cos of the bend there.

## Cache keys

A recipe and its maps cost milliseconds to work out, so they are stored, and a draw that matches a stored key reuses
them. The keys hold only what the results depend on, so that a moving camera or a turning sun does not make new ones.

The recipe is keyed per family, one pixel shader under one state: the stages bound to render targets and light, each
stage's sRGB decode, the sRGB write and the shader's bools. Within a family, the key holds the values of the constants
that `dxsoLayerKeyConstants` finds the recipe depending on. It walks the colour's expression graph from the textures
the recipe varies, its paints, mask and detail, and the interpolant its detail gain reads:

- A constant that meets those only in a sum or a product with a value that also reads another interpolant or texture is
  light, camera or fog to the recipe. The derivation divides the light out and takes the added part away, so such a
  constant is left out. The camera position, the fog and, once the light textures are known, the sun are of this kind.
- Every other constant on the way counts: one that weighs the mask's channels, scales a detail, or meets a varied
  texel through a comparison, a minimum or a power.

`DxsoLayerKeyFamily` learns the varied textures from the family's valid recipes. Until one is valid, every texture the
derivation probes counts as varied, which keeps the sun in the key of a lit shader whose normal map could still be a
paint. When a valid recipe changes the key constants, the family's stored recipes are dropped and keyed again.

Some constants stay in a key although they never change the recipe: the sun in a family that has no valid recipe, or a
light that reaches the texels without an interpolant. A sun that moves a little every frame then made a new key per
frame for each such shader. `DxsoLayerKeyFamily::settle` finds them. When a new key has the same outcome as an earlier
draw, a recipe or none, the few components that differ between the two are moved clearly up and down. If the outcome
stays the same both times, these components count only in coarse steps from then on: their sign, their power of two and
its half, with everything below 1/16 as one step. A constant that does change the recipe, such as a share's weight,
fails this test and stays exact.

The maps are fitted only when the route needs them: to decide a draw with several paints and no mask, or a blended
ground piece, and for every layered draw. They are keyed by the recipe's textures and gain interpolant, the vertex
shader, the captured coordinates' selectors, and the vertex constants that reach the position, the captured coordinates
and the outputs the maps read (`dxsoLayerMapConstants`, from the capture's output analysis). Those constants are hashed
as the capture hashes them (`hashVertexShaderConstants`): the registers the replay patches are left out, and the
replay's rounded placement stands in for them.

Whether the derivation succeeds can still depend on a left-out constant: a white paint can saturate in very bright
light, and a layer can stay hidden under a light of zero. The probe multiplies as D3D9 shaders do, where a zero factor
gives zero even against an infinite one, so a light of zero direction does not make the shader's value undefined.

A valid recipe stands for every draw of its key, also for one whose own derivation would fail under its light. A
recipe that failed at a step that evaluates the shader under the draw's constants (`DxsoLayerRecipe::step` 3 and
later) is worked out again for later draws under other pixel constants, at most eight times per key, and replaced when
one succeeds. Each frame allows four such tries for families with a valid recipe under another key and one for
families without, so shaders that are no layer mix at all cost little.

The test that rejects a recipe when a texture outside the mix follows the mix's light also reads that texture's
constants, which the key leaves out once the texture is known not to be the mix's.

A constant wrongly left out of a key would reuse a stale result. `rtx.worldSpaceCapture.checkShaderLayerKeys` works
each reused result out again from the draw's own constants and logs a difference, unless the fresh derivation failed
under a valid stored recipe. The `[ShaderLayers]` census line counts the new recipe keys, the failed recipes tried
again, the recipes worked out under moved constants and the new coordinate keys of each 300 frames, with the time they
took.

## Colour space

Each texture is read through the view the game reads it with: the sRGB view for a stage with `D3DSAMP_SRGBTEXTURE`,
the plain view otherwise. The mix therefore runs on the same numbers the game's shader sees. The result is saturated,
and the material's own albedo conversion is skipped for it.

Other surfaces turn a colour texture linear exactly once, whatever the draw does when it writes. A layered albedo follows
the same rule, so ground keeps its brightness next to a road or a wall:

- A mix that reads a paint through an sRGB view is linear and is used as it is.
- A mix of paints read without sRGB is linear as well when the game lights in linear space. Such a paint can be a picture
  the game made with its own shaders, as a distant lot's picture is. `voteColourSpace` takes this from the frame before:
  most mixes read a paint through an sRGB view, counted when the frame had at least 16 mixes.
  Until a frame has had that many, such a mix is taken for a gamma encoded one and is converted once too often. This
  corrects itself, also on objects that are kept from frame to frame: every draw describes its layers anew in each frame,
  the description holds this conversion, and a changed description reaches the kept object at the end of the frame.
- In every other game the mix is gamma encoded and is converted once.

`D3DRS_SRGBWRITEENABLE` does not decide this. A game that lights in linear space and writes without it shows a darker
picture as a whole, which is its tone curve and not the colour of its ground.

## Routes

`routeShaderLayers` runs for every captured draw with a recipe and decides:

- An opaque draw (depth test and depth write, no blend) with two or more paints is layered when its recipe has a mask,
  when a paint's coordinate follows the position, or when the draw is ground (the bake took it, or its surface has a
  ground or line verdict). The verdict (`decideGroundDraw`) runs with the material probe whenever the bake, the shader
  layers or the same-plane order is on, so it does not need the bake. Otherwise the draw is layered when its surface
  lies like ground (`upFacing`, the bounds read back for the ground bake). Until that read-back arrives, the draw is
  shown with its colour texture only.
- An opaque draw with one paint is layered when its detail's gain follows the normal (it fades itself on walls) or when
  it is ground.
- An opaque ground draw whose shader reads one texture alone, which is also the material's colour texture, gets no
  layers. It leaves the bake and is shown with that texture, as the game shows it up to its tone curve.
- A layered draw leaves the ground bake: its Terrain category and ground share are removed. A mix that the bake hid as
  a repeated pass is shown again.

Draws that get no recipe, no maps or no route stay as they were, including in the bake.

Once some ground has left the bake, a blended pass over a mesh of its own stays out of it as well, such as a stain or a
painted line (`decideGroundDraw`). The bake holds no ground below it there, so it would show a black sheet.

## Blended passes

Some games paint more ground over a layered surface with blended passes: lot paint on the lot's own mesh, or pieces of
blended terrain on the opaque terrain. A blended draw with a recipe is such a pass when its mesh or its plane has a layered
surface below it, or when it is a ground piece (depth test without depth write, with a mask, a position map or a ground
verdict) while any surface is layered. `routeBlendedLayers` joins it to the surface below, shows it as a decal, or hides it.

How a pass covers what is below comes from its blend and its alpha. The alpha must be the coverage of the pass's own mix,
which the recipe proves (`DxsoLayerRecipe::coverageInAlpha`): `1 - product of (1 - share)` for paints laid over each other,
the sum of the shares for a sum.

| Mode (`SHADER_LAYERS_MODE_*`) | Source, destination factor | Colour below becomes |
|---|---|---|
| `OVER` | source alpha, inverse source alpha | `below x (1 - coverage) + mix x coverage` |
| `PREMULTIPLIED` | one, inverse source alpha | `below x (1 - coverage) + mix` |
| `ERASE` | zero, inverse source alpha | `below x (1 - coverage)` |
| `ADD_SCALED` | source alpha, one | `below + mix x coverage` |
| `ADD` | one, one | `below + mix` |

The result is kept within 0 to 1 after each pass, as the game's render target does. The passes are blended in the space the
game blends in, before the end conversion of "Colour space".

### Joined to the surface below

A pass over the same mesh as a layered opaque draw of the frame becomes a further group of that surface's record, up to
three passes per surface, and its own draw is not traced. The hit then costs one surface and no decal. The pass must give at
a hit on that surface what it gives on its own:

- its mix and the surface's are in the same colour space, since the stack is turned linear once;
- textures that follow a captured texture coordinate need the same captured coordinate (`capturedCoordinateKeys`: vertex
  shader, selector and the constants that reach it, for each of the two). Maps over the position need nothing more.

A later opaque pass over the mesh takes the surface's place and drops the passes before it, unless it cuts pixels out.

The game draws the passes after the surface, which the scene can have by then. `D3D9Rtx` therefore collects a stack per
surface (`LayerStack`) and compares it at the end of the frame with the layers the scene has
(`D3D9FrontendApp::setLayers`). A different one goes into the frame's batch (`FrameBatch::layers`), and the scene builds the
surface again with it before the frame is traced. While the passes stay the same nothing is sent, and a surface that is
handed over again keeps the passes it had.

A new surface is therefore built twice in its first frame. An instance takes its material at its first update of a frame, and
later updates only merge into it, so `RetainedScene` binds the material of the second build itself
(`SceneManager::rebindSurfaceMaterial`).

`rtx.worldSpaceCapture.skipRepeatPasses` keeps later passes over a mesh out of the scene. A pass that could join the
layers of its mesh is let through for them.

### Shown as decals

A pass over another mesh is a static decal with a layered material of its own, and so is a pass that cannot join. Its
opacity is the coverage, and its colour is the mix without it, since the hit multiplies the two. Passes over a mesh that
come after such a decal are decals too, so they stay above it. Decals at one hit are ordered by their draw order.

- A decal of this kind has no opacity micromap, because its opacity is not the alpha of its colour texture.
- `orderCoplanarSurface` lifts it as high as the opaque surfaces of its plane that were drawn before it.
- The ray that collects decals ends 0.1 % behind the opaque hit, some centimeters at a distance. A decal of this kind that
  lies more than half a millimeter below the hit's surface is left out, so terrain paint does not show on a road above it.

### Hidden

- No mode says the blend, such as a subtracting one or a colour write mask.
- The alpha is not the mix's coverage, such as a texture's own alpha with a fade.
- The textures' coordinates cannot be found at a hit.
- A texture was uploaded in two frames in a row (`TextureRewrites`). A game does that with the mask of ground that is being
  painted. The ground shows without that pass until the texture has rested for 8 frames.
- The layers cannot hold its textures: one is a render target, a cube map or a volume, the mask or the detail has none, or
  they need more than four coordinate maps.
- The pass only adds light and is not over a layered mesh. A decal cannot add.

A paint alone may lack a texture. A game that paints in batches of four textures binds none to the samplers its last batch
does not need. Such a sampler reads as opaque black in D3D9, and so does the paint at the hit, where the mask gives it a
share. This holds for opaque draws as well. A mix without any texture among its paints is not shown.

The `[ShaderLayers]` census line counts the passes of each way, the hidden ones by reason, and the surfaces that were built
again for their passes. With `rtx.worldSpaceCapture.logShaderLayers`, the first hidden pass of each shader pair and reason is
named with its textures.

## Paints mixed by vertex weights

Some games keep the mix of their terrain in the vertices: each vertex holds a weight for each of the piece's textures, and
the pixel shader writes `sum of paint x weight`, times a vertex tint, times the light. With
`rtx.worldSpaceCapture.layersFromVertexWeights`, on top of `shaderLayers`, such a draw becomes a layered surface too. It has
a recipe, a route and a record of its own, because it has up to seven paints, one coordinate for all of them, and neither a
mask nor a detail texture.

- **Recipe** (`dxsoWeightedPaintsRecipe`): finds the paints, the interpolant component that weighs each of them, and the
  textures that act only together with one paint, which are its normal map and the like. The recipe is taken only when the
  shader's colour follows the sum at many random points and when all paints are read at the same coordinate. It depends on
  the shader alone, so it is worked out once per shader.
- **Capture** (`findWeightSelector`): the one or two vertex shader outputs that hold the weights are captured as two vectors
  of four 8-bit values. They take the place of the second texture coordinate (`D3D9RtxVertexCaptureData::weightSelector`), so
  a draw with a texture cutout or a second coordinate has no room for them. The vertex shaders are compiled for it when the
  device is created with `shaderLayers` on.
- **Route** (`routeWeightedPaints`): every opaque draw that writes depth and has the recipe is layered and leaves the ground
  bake. It needs no verdict that it is ground, since weights in the vertices say so. This route does not need the automatic
  camera (`autoDetect`), which the other recipes do.
- **Tint:** when the capture took the shader's tint as the vertex colour (`vertexColorFromShader`), the mix is multiplied by
  it as the shader does, without the brightness correction of `rtx.vertexColorIsBakedLighting`.
- **Relief:** a paint without a replacement material shows the game's own normal map of that paint, once the capture has
  proven which way the draw's normal maps point (`normalMapsFollowShader`). The normals are summed by their weights and turned
  into the surface's space once. Hits after the first bounce read the colours only.
- **Replacement materials** work as described below, for each paint alone.

Blended passes are not joined to such a surface. They are shown with their own material, as a decal where they are one.

## Replacement materials

A paint whose texture has a replacement material (a mod's `mat_<hash>`, looked up by the game texture's hash as for any
other surface) is mixed from that material (`SceneManager::trackReplacedPaint`). The game's shares, coordinates and detail
stay as they are:

- **Colour:** the replacement's albedo takes the paint's place. The game's shader often reads its paints without sRGB, so
  the linear texel is turned into a display value there before it is mixed. A replacement that is still loading already
  counts, since a surface is not built again when its textures arrive. One whose file fails to load does not.
- **Blend height:** many games keep the height that decides where two paints meet in the paint's alpha
  (`a` in "The recipe"). The replacement's albedo has to carry it in its alpha too, or the borders move. Its opacity is not
  used for anything else on opaque ground.
- **Relief:** the normal map and the roughness (texture or constant) of each replaced paint are read with the paint's own
  coordinates and weighed by its share. The slopes of the normal maps are added to the surface normal in world space, so
  paints with different coordinates mix correctly. A pass that covers the paint below also covers its relief. A paint
  without a replacement counts as flat with the surface's roughness.
- **Not used:** height (parallax), metallic and emissive maps.
- **Sharpness:** primary hits report the mips they read of each replaced paint, so its textures are streamed like others.

The mask and the detail texture are not replaced. The surface's own replacement material, found by its colour texture, gives
a layered surface no relief of its own, because its maps would be read with the mesh's coordinates.

## Surfaces in the same plane

A layered surface is no longer flattened into one bake, so two opaque surfaces in the same plane, such as a road over
the terrain, both reach the ray tracer and the hit between them is decided by precision. With
`rtx.worldSpaceCapture.orderCoplanarSurfaces`, `orderCoplanarSurface` lifts surfaces along the up axis in the game's
order:

- An opaque, measured draw (a layered draw, or a draw on a ground surface) in the plane of an earlier draw of the frame
  is lifted one step above the highest of them, at most four steps. Two draws lie in one plane (`liesInSamePlane`) when
  both are flat, at one height and overlap, or when one is the other's mesh drawn again. Two pieces of uneven ground can
  share their bounds without sharing a triangle, so equal bounds are not enough.
- An opaque draw with a depth bias towards the camera (`D3DRS_DEPTHBIAS` or `D3DRS_SLOPESCALEDEPTHBIAS` below 0) is
  lifted five steps, above every other lifted surface. Roads are drawn that way. The ground can stand a little above a road
  in places, which the bias hides in the game and the lift hides here.

A step is 1 mm in scene units (`rtx.sceneScale`), and planes agree within 0.25 mm. The lift moves the instance's
transform, not its vertices, so the textures do not move with it.

## The record

A layered material's extension entry has `SURFACE_MATERIAL_EXTENSION_FLAG_SHADER_LAYERS` (bit 14). Its layer entries
follow the extension entry, and its BSDF entry when it has one. A group, which is what one pass of the game mixes, takes two
to four 64-byte entries: the flags, up to six texture and sampler indices (paints 0-3, mask 4, detail 5), each texture's
map, the shares, the detail and the maps. The passes joined to a surface follow it as further groups, bottom first, up to
four groups in all. Each group's flags hold its mode and whether another group follows. A group with replaced paints ends with
one more entry, which holds their normal and roughness textures. A mix by vertex weights (`SHADER_LAYERS_FLAG_WEIGHTED`) always
takes two entries, which hold the colour, normal and roughness textures of its paints and the weight each of them takes. The word layout is in `shader_layers_record.h`, which both the CPU and the shaders include.
`RtSubsurfaceMaterial::setShaderLayers` keeps the entries with entry A, `SceneManager::trackSurfaceExtension` stores
them after it with `trackWithSuccessors`, and `forEachTextureIndex` reports their textures, so they are retained and
released with the material.

The layer code is in the `paints` twins and, with the clear coat, in the `layers` twins (`OPAQUE_MATERIAL_SHADER_LAYERS`, see
`docs/ShaderVariants.md`). The scene bit `kSceneShaderLayers` switches the `paints` twins on: from the first frame while `rtx.worldSpaceCapture.shaderLayers` is on, so that the shaders prepared at the start are the ones the game uses, otherwise from the first frame that creates a layered material.

## Debug views

- **Shader Layers: Layer Count** shows the number of layers of a layered surface, those of all its passes added up.
- **Shader Layers: Coverage** shows the shares of the second, third and fourth layers in red, green and blue. Of a surface
  with passes over it, they are those of the lowest.

Other surfaces are left black in both views.

## Known limits

- Some blended passes over layered ground are hidden (see "Hidden"). The ground a player paints shows without the new paint
  until its mask rests.
- A surface shows at most three passes over it as layers. Further ones are decals, and a hit after the first bounce shows
  only the topmost decal.
- A decal's colour is kept in 8 bits without gamma (`decal_material_interaction.slangh`), so very dark ground has coarser
  steps in a decal than in a joined pass: at a linear value of 0.02 a step is a fifth of the value.
- A decal's colour without its coverage ends at 1. A premultiplied pass whose detail makes it brighter than that loses the
  rest.
- A draw has two captured texture coordinates at most, and one when it has a texture cutout. Its paints, mask and detail
  must follow those or the position.
- Without replacement materials only the albedo is layered. Normals, roughness and the other inputs come from the draw's own
  material. A mix by vertex weights also shows the game's normal maps.
- The weights of a mix are kept in 8 bits per vertex, as games store them.
