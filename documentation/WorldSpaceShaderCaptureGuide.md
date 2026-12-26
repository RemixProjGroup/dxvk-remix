# Using world-space capture

World-space capture lets Remix ray trace D3D9 games that place their geometry with vertex shaders and give Remix no usable world or camera matrices. [WorldSpaceShaderCapture.md](WorldSpaceShaderCapture.md) explains how it works; this page explains how to set it up for a game.

All controls are in the developer menu, **Game Setup → Step 2: Parameter Tuning → Shader Support (Experimental)**. Every option is off by default.

## Before you start

- The game must create its D3D9 device with hardware vertex processing. A device with software or mixed vertex processing is not captured, and the log says so once with a `[WorldSpaceCapture]` warning.
- Keep a copy of the game's `rtx.conf`.
- Capture finds constants and textures by the names in each shader's constant table. If the game ships its shaders without one, matrices are still traced by register, but the options that take a texture name find nothing. A small [capture proxy](WorldSpaceCaptureProxyGuide.md) can put the names back.

## Set up a new game

1. Add these lines to the game's `rtx.conf`:

   ```
   rtx.worldSpaceCapture.enable = True
   rtx.worldSpaceCapture.autoDetect = True
   ```

   `enable` is read when the game starts, because it changes how the game's vertex shaders are compiled. Turning it on in the menu logs one warning and does nothing until the next start.

2. Start the game and play into a 3D scene. Camera detection needs a few seconds of 3D frames; menus and loading screens do not count. Watch `remix-dxvk.log`:
   - `[AutoCamera] view ... projection ...` or `[AutoCamera] combined view and projection ...` names the camera constants that were found.
   - `[AutoCamera] classified: ...` lists the other matrices compared with the camera.
   - `[AutoCamera] no view and projection matrix found yet` repeats while no 3D camera has been seen.

3. Check the result with the camera moving: the scene must be path traced and stay in place while you turn and walk. Geometry that follows the camera, or swims when it moves, means a camera constant was missed or misclassified.

4. Keep what was found. Discovery runs again at every start unless the bindings are saved. Either:
   - turn on **Save Discovered Bindings to rtx.conf** (`rtx.worldSpaceCapture.saveDiscoveredBindings`) before discovery runs. The runtime then saves the `rtx.conf` layer when it finds the camera, including any unsaved changes you made in that layer from the menu. It can also turn on `rtx.viewModel.enable` when it finds a second camera at the same place with another field of view, such as a first-person weapon camera, unless that option is already set somewhere;
   - or copy the constant names from the log lines into `rtx.conf` yourself (`rtx.worldSpaceCapture.cameraConstants`, `sharedCameraConstants`, and `worldToViewConstant` and `viewToProjectionConstant`, or `worldToProjectionConstant`).

   With the option off, the found bindings last for the running session only. They never reach `rtx.conf`, not even through a later save from the menu.

## When auto-detection is not enough

- **Manual camera constants.** With `autoDetect` off, set the constant names under **Camera and Transform Constants**, or in the game's `rtx.conf`. The names are the ones in each vertex shader's constant table. The `[WorldSpaceCapture] vertex shader` log lines list each shader's matrices with their registers. Detection decides by what a matrix does, never by its name (the rules are in [WorldSpaceShaderCapture.md](WorldSpaceShaderCapture.md)), so naming the constants is the way to override a wrong pick. For an engine with a separate view and projection (the names here are examples):

  ```
  rtx.worldSpaceCapture.enable = True
  rtx.worldSpaceCapture.autoDetect = False
  rtx.worldSpaceCapture.worldToViewConstant = g_mView
  rtx.worldSpaceCapture.viewToProjectionConstant = g_mProj
  rtx.worldSpaceCapture.cameraConstants = g_mView, g_mProj
  ```

  For an engine with one combined camera constant, set `worldToProjectionConstant` and list it in `cameraConstants`; a combined object-to-projection constant that each object sets for itself goes in `sharedCameraConstants`. For an engine that sends a world-to-view matrix and a projection to some shaders and only object-to-view or view-space bones plus the projection to others, naming the view and the projection is enough: shaders with the projection but without the view are placed through the main camera's view-to-world matrix.
- **Known camera, unknown materials.** `autoDetect` off also turns off the material analysis: each draw then takes the first textures it binds, so normal maps can show as colour. When the camera comes from named constants or `fixedFunctionCamera`, turn on **Auto-Detect Materials Only** (`rtx.worldSpaceCapture.autoDetectMaterials`) to keep the analysis without the camera search. The material probe below works with it too. Restart after a change.
- **Geometry that lags while the camera turns.** When only some shaders have a camera constant and the rest are placed through `sharedCameraConstants`, turn on **Place Shared Camera Draws With the Game's View and Projection Transforms** (`rtx.worldSpaceCapture.fixedFunctionCamera`) if the game also sets the fixed-function view and projection. The log says once whether those transforms match the camera constants; see [WorldSpaceShaderCapture.md](WorldSpaceShaderCapture.md#the-camera-from-the-games-view-and-projection-transforms).
- **Geometry placed relative to the camera.** When trees, bushes or fences are missing from the path traced scene, or slide along with the camera while the rest stays in place, set `rtx.worldSpaceCapture.relativeClipMatrices = True` in `rtx.conf` (**Ray Trace Camera-Relative Geometry** in the menu) and restart the game, so that camera detection runs with it. If the sky then appears as a shell around the camera, add its texture to `rtx.skyBoxTextures`. Drop shadows that the game blends over the ground this way disappear, since Remix casts its own.
- **Materials.** The **Shader Materials** section picks the samplers for albedo, normal, gloss and emissive maps when the automatic sampler roles are wrong. `rtx.useVertexCapturedTexcoords` and `rtx.worldSpaceCapture.captureVertexColor` keep the vertex shader's UVs and color; check both in a playable scene, since vertex color can hold baked lighting.
- **Cutouts.** When walls stay solid where the game shows windows or doors, the game likely cuts them with a mask texture. Put that sampler's name (from the pixel shader's constant table, for example `CutoutMap`) in **Cutout Mask Samplers**, or `rtx.worldSpaceCapture.opacitySamplers` in `rtx.conf`, and restart the game. Shaders whose cut test the capture cannot read stay solid, and the log lists them. How it works: [OpacityCutout.md](OpacityCutout.md).
- **Stains and second layers.** A half see-through layer on a surface, such as a stain on a wall or the texture pass of skin, takes its light from the fog around it or from a random neighbour pixel. When it looks too dark or has the colour of the fog, set `rtx.stochasticAlphaBlendBackingDistance` in `rtx.conf` (**Backing Surface Distance** under Stochastic Alpha Blend) to slightly more than the gap between such layers and their surfaces, in world units. Window panes keep their own light as long as nothing solid lies that close behind them.
- **Effects and passes.** **Draw Selection** decides which draws are ray traced: repeated lighting passes, draws without a plan or an albedo texture, and blended effects.
- **Lights and emission.** See [ShaderLightingTools.md](ShaderLightingTools.md).
- **Diagnostics.** `rtx.worldSpaceCapture.logChangingConstants` logs per-constant statistics and candidate matrices. It costs memory and CPU time; leave it off for play.

## Find colour textures by measuring them

Shaders whose colour the analysis cannot read take the first proven or large 2D texture as their albedo, which can be a light map, a mask or a detail texture. The material probe measures each pair of shaders instead: it replays a few of their draws into a small off-screen target with one texture's colour forced at a time and stores which texture is the surface colour. How it works: [ShaderMaterialProbe.md](ShaderMaterialProbe.md).

1. Leave `rtx.worldSpaceCapture.albedoSamplers` and `materialColorConstants` empty, since named samplers take precedence. The other sampler options (`opacitySamplers`, `normalSamplers`, `glossSamplers`, `emissiveSamplers`) stay as they are.
2. Turn on **Find Colour Textures by Measuring Shader Draws** under **Material Probe**, or in `rtx.conf`:

   ```
   rtx.worldSpaceCapture.enable = True
   rtx.worldSpaceCapture.autoDetect = True
   rtx.materialProbe.enable = True
   rtx.materialProbe.logCensus = True
   ```

3. Walk through the scene. Each new pair of shaders is answered within a few frames of being drawn; two pairs are measured per frame at most. The menu line says how many pairs have an answer.
4. Read the census line in the log (`[ShaderMaterialProbe] census`). It shows how many draws took each kind of answer, how many answers still wait for a second measurement, and any shader pair where the measurement and the shader analysis disagree. A disagreement is a bug in one of them; please report it with the line.
5. Ground painted in several passes (a base, overlays, painted lines, a shadow multiply) can be baked into the terrain cascades as surface colour without the game's lighting: turn on **Bake Measured Ground Without Its Lighting** (`rtx.materialProbe.bakeGround`) together with the terrain baker (`rtx.terrainBaker.enableBaking = True`). Shader pairs whose measurements show layers mark their surfaces; surfaces that lie flat and cover at least **Smallest Ground Surface** (`groundMinFootprint`) bake every colour pass drawn over them. Score it with the albedo debug view and `rtx.legacyMaterial.metallicConstant = 0`. The `[ShaderMaterialProbe] ground` and `[TerrainBaker] ground` census lines show which surfaces bake and what it costs. How it works: [ShaderMaterialProbe.md](ShaderMaterialProbe.md), "Ground composites".

6. To see the right texture before a surface is measured, turn on **Find Colour Textures From the Game's Shaders Before Measuring** under the capture's options (`rtx.worldSpaceCapture.textureRolesFromShader = True`). Where a pixel shader's instructions prove which texture is the colour, the surface shows it from its first frame and is not measured for it; the rest is measured as before. **Check Colour Textures Found From Shaders by Measuring Them (slow)** measures those surfaces too and logs every difference. How it works: [ShaderTextureRoles.md](ShaderTextureRoles.md).

Turn **Log How Draws Were Decided** off for play. Answers are kept for the running session only.

## Replace trees and bushes with models

Many games draw several plants in one draw, and their vertex shader looks up the place of each in a table. A normal mesh replacement cannot be attached to such a draw. This is how to replace them:

1. Turn on **Log Copies Placed from a Table and Their Textures** (`rtx.worldSpaceCapture.logTableCopies = True`) and look at the plants in the game. The log names each mesh once with each of its colour textures: `[TableCopies] mesh_5B638FEDDBC62667 (mesh_9EEDAF75991057EE with any colour texture): 16 triangles, ... textures: ...`. The texture hashes are the ones the texture menu shows, so they tell which plant it is.
2. A plant is often made of several meshes: a trunk and its leaves, and each again for every level of detail. Reference the same model file, with the same transform, from all of them:

   ```
   over "RootNode"
   {
       over "meshes"
       {
           over "mesh_AAAAAAAAAAAAAAAA"
           {
               custom int preserveOriginalDrawCall = 0
               def Xform "model" (prepend references = @./models/oak.usda@)
               {
               }
           }
           over "mesh_BBBBBBBBBBBBBBBB"
           {
               custom int preserveOriginalDrawCall = 0
               def Xform "model" (prepend references = @./models/oak.usda@)
               {
               }
           }
       }
   }
   ```

   All meshes with the same model at the same place make one object, so the model is shown once, and it stays the same object when the game changes the level. Do not put the model on the trunk alone: a game can leave out the trunks of far plants while it still draws their leaves. The model uses the space of the mesh it replaces, whose size the log gives. The game's place, turn and scale are applied to it.
   Which of the two names to use:

   - The first name holds for the mesh with this texture only, and it is looked up first. Use it when the game shows the same mesh in several looks, such as two kinds of trees with one shape, or a tree whose leaves change with the season. In a look without an entry, the game's own plant is shown. The hash is the exclusive or of the mesh hash and the texture hash, so names for other textures can be worked out without the game.
   - The second name, in brackets, holds for the mesh with every texture.

   The parts of a plant, such as its trunk and its leaves, are replaced together or not at all. When only the leaves have several looks, the trunk therefore follows them. When two plants with different models share a trunk in the same bark, give that trunk an entry without a model, as in step 3. The leaves then decide which model is shown.
3. To remove a mesh without a model, give it `custom int preserveOriginalDrawCall = 0` and nothing else.
4. Replace every mesh of a draw and every part of a plant. The log warns when the game's own plants are kept because one mesh has no replacement.
5. Turn off the game's cutout in the materials of the model, as described below.
6. Turn on **Replace Copies Placed from a Table with Models** (`rtx.worldSpaceCapture.replaceTableCopies = True`).

**Solid models need `use_legacy_alpha_state` off.** The material of a replacement takes the alpha test and the blending of the draw it replaces, unless it says otherwise. A solid model in the place of a cutout card is then still tested for holes by every ray that meets it, and an opacity micromap is baked for it, although nothing in it is cut out. Set this input in the shader of each material whose surface has no holes:

```
bool inputs:use_legacy_alpha_state = 0
```

`[SceneStats]` in the log counts the surfaces: with solid models, `geomOpaque` rises and `geomNonOpaque` does not.

All plants with the same model share its geometry in memory. Leaves modelled as geometry with an opaque material need no look at a texture where a ray meets them. How it works: [WorldSpaceShaderCapture.md](WorldSpaceShaderCapture.md#models-for-copies-placed-from-a-table).

## Replace furniture, props and buildings with models

A mesh replacement also works for a captured mesh that is drawn as one object, or as many instances in one draw:

1. Turn on **Log Each Captured Mesh Once** (`rtx.worldSpaceCapture.logMeshIdentity = True`) and look at the object. `rtx.worldSpaceCapture.pickPixels` tells which mesh lies under a pixel. The second line of a mesh gives two hashes: `geometry hash 0x...` belongs to the mesh with the texture it has now, and `without the colour texture 0x...` to the mesh in every look. Use the second for objects the game recolours.
2. Add the replacement as `mesh_` and the hash with 16 digits, as shown above for plants. The model uses the space the game stores the mesh in, before its shader places it.
3. Replace each part of an object, and each level of detail: they are meshes of their own. Give a part whose shape the model already contains `custom int preserveOriginalDrawCall = 0` and nothing else, which hides it.
4. Turn off the game's cutout in the materials of a solid model, as described above for plants (`use_legacy_alpha_state`).
5. Turn on **Place Mesh Replacements Where the Game Draws the Object** (`rtx.worldSpaceCapture.placeMeshReplacements = True`).

The log warns when a mesh has a replacement that cannot be placed. These are parts the game bends or moves with bones, such as doors of a cabinet, curtains and characters. They keep the game's look. How it works: [WorldSpaceShaderCapture.md](WorldSpaceShaderCapture.md#models-for-ordinary-objects).

## Capture a scene to build models on

A normal scene capture writes a captured mesh where it stands in the world. For the two kinds of replacement above, capture each mesh in the space its model needs:

1. Turn enhanced assets off, as for every scene capture.
2. Turn on **Write each captured mesh in its own space** under **USD Scene Capture** (`rtx.capture.meshesInOwnSpace = True`). Leave the game running for a few seconds with the scene in view.
3. Capture the scene, and turn the option off again.

The capture then has each mesh once, at the place, turn and scale of every object, and also the single plants of a draw that holds several. The meshes have the hashes their replacements are found under, so a replacement made on the capture needs no change of its place or name. Turn on **Place Mesh Replacements Where the Game Draws the Object** and **Replace Copies Placed from a Table with Models** to see it in the game.

Use a capture folder of its own: captures share their mesh files, and one made without the option would overwrite them. Characters, curtains and other meshes the game bends are written as before. How it works: [WorldSpaceShaderCapture.md](WorldSpaceShaderCapture.md#scene-captures-for-the-toolkit).

## Known limits

- Alpha-tested foliage and decal cards are not fully translated from arbitrary pixel shaders, so some cutouts render solid or stay raster.
- Engines that subtract the camera position from everything they draw give camera-relative positions. Orientation and placement work, but world lighting is not stable while the camera moves.
- Pixel shader translation covers recognized products and sampler roles only.
- Instanced draws (stream frequency instancing) stay raster. The log names each such shader once.
- Geometry placed in view space by the game, such as bones already moved into view space, gets a new identity in every frame the camera moves, so it is rebuilt each frame instead of reused.
- Software and mixed vertex processing devices are not captured.
