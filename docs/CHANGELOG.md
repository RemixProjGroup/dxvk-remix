# Remix Plus changelog

The record of major Remix Plus changes on the trunk, newest first.

**What counts as major:**
- a new or removed feature or subsystem;
- an option added or removed, or a default flipped;
- a measured performance change (with the numbers);
- a Remix API change;
- a change in behavior users can see, or a fix for one.

**Rules:**
- The entry goes in the same commit as the change.
- Remix API surface changes also go in `documentation/RemixApiChangelog.md`.
- One entry per change, not per commit. Losers that were built, measured and deleted get one line each in a "Tried and removed" entry for their date.
- Entries are dated by the day the change landed on the trunk.
- History before 2026-10-03 is in the git log.

**Measurements:** unless noted, "scene A" and "scene B" are two open-world test scenes recorded from an API host and replayed, measured as an in-run A/B (option on minus off within one replay) on an RTX 5080 Laptop. Image numbers are PSNR against the option-off run. Code defaults are as in the code; several winners were on only through a game's `rtx.conf` until the P5 default flip.

Entry format:
```
### <Title>
<What changed and why, 1-2 sentences.>
- Options: added `rtx.x.y` (default off) / removed `rtx.a.b` / default flipped `rtx.c` → true.
- Measured: scene A −1.12 ms, scene B −0.46 ms (in-run A/B).   (only if measured)
- Commits: abc1234, def5678.
- Docs: [RemixApi.md](RemixApi.md)   (only if a public doc covers it)
```

## 2026-12-26

The entries of this day bring the world-space capture work of December to the trunk. World-space capture ray traces D3D9 games that draw with vertex shaders. [WorldSpaceShaderCaptureGuide.md](../documentation/WorldSpaceShaderCaptureGuide.md) is the way to set up a game, and [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md) is the reference. Every option named here is off by default unless the entry says otherwise, and `rtx.worldSpaceCapture.enable` is off by default as before. "Quiet mode" in the measurements is an RTX 5080 Laptop at reduced power.

### World-space capture: more draws find their place
Instanced draws were left as raster and are now ray traced, each instance with vertices of its own. Vertices that a shader hides, such as terrain cut off at the edge of a region, are left out instead of stretching triangles across the scene. Camera-relative draws (`rtx.worldSpaceCapture.relativeClipMatrices`) use the camera of their own draw and stay exact far from the world's origin. The camera can also come from the view and projection transforms (`SetTransform`) that a game or its proxy sets, and weapons and hands with a field of view of their own are placed as view models.
- Options: added `rtx.worldSpaceCapture.fixedFunctionCamera` and `rtx.worldSpaceCapture.unprojectedCapture` (0).
- Commits: 3ece05e3ce4, cbcbfe8eebc.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)

### World-space capture: colour textures and tints are read from the game's shaders
A new analysis follows a pixel shader's instructions, with branches, loops and projected reads, and finds which texture is the surface's colour, which constants and vertex colours tint it, how opaque it is and which texture is a normal map. Before, a game's textures had to be named one by one, or were measured, and dust, tinted ground, skin and hair came out in the wrong colour.
- Options: added `rtx.worldSpaceCapture.autoDetectMaterials`, `textureRolesFromShader`, `vertexColorFromShader`, `vertexFades`, `opacityFromShader`, `constantSheetOpacity`, `secondTextureTint`, `brightenedLayers`, `flatPaintOutlines` and `litPremultipliedLayers`.
- Measured: of one game's 1,366 pixel shaders the analysis follows 1,349 (1,090 before), finds the normal map in 777 of 878 (688) and the vertex tint in 614 of 651 (362). No answer was wrong (offline).
- Commits: cbcbfe8eebc, 3ece05e3ce4.
- Docs: [ShaderTextureRoles.md](../documentation/ShaderTextureRoles.md)
- Tests: `test_colour_form.cpp`, `test_shader_math.cpp`, `test_texture_roles.cpp`.

### World-space capture: normals of captured surfaces
Captured surfaces take the mesh's own normals where the shader passes them on, and generated smooth normals where it does not. The generated ones weight each face by its angle at the vertex and keep edges sharper than 60 degrees hard. Normal maps can follow the direction in which each game shader uses them, since games mix the directions.
- Options: default flipped `rtx.worldSpaceCapture.smoothNormals` → true. Added `rtx.worldSpaceCapture.meshNormals`, `meshNormalsOfPlacedCopies`, `normalMapsFollowShader` and `smoothNormalsUprightFacesYield`.
- Commits: 1954ee1e7e7, 3ece05e3ce4, cbcbfe8eebc.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)

### Cutouts follow the game's own alpha test and masks
The alpha test of a shader draw compares the shader's output, not the colour texture's alpha. The runtime now reads which channel that is, how it is scaled and which mask cuts the surface, and keeps a mask as a cutout of its own beside the colour texture. Leaves, fences and walls with window holes are cut where the game cuts them.
- Options: removed `rtx.worldSpaceCapture.alphaTestFromShader`, whose first version of this is now always on. Added `rtx.worldSpaceCapture.opacitySamplers`, `skipSoftEdgePasses`, `solidFadingObjects` and `rtx.solidBlendedCutouts`, which traces surfaces that a game alpha tests and blends at once as solid cutouts.
- Measured: with 235 such draws in an outdoor scene traced as cutouts, about 1.8 ms less per frame outside the raster work (quiet mode).
- Commits: cbcbfe8eebc, 1954ee1e7e7, 3ece05e3ce4.
- Docs: [OpacityCutout.md](../documentation/OpacityCutout.md)
- Tests: `test_cutout.cpp`, `test_surface_cutout.cpp`.

### The material probe measures what a shader does not say
Some shaders do not show which texture is the surface's colour. `rtx.materialProbe.enable` replays such a pair of shaders a few times into a small picture with its textures changed, and takes the colour texture, the opacity and the strength of the glow from the difference. The answer is kept, so the cost ends once every surface is known.
- Options: added `rtx.materialProbe.enable`, `measureEmission`, `measureSmallEmission`, `emissionPattern`, `guessPaint`, `guessGroundPaint`, `logCensus` and `rtx.worldSpaceCapture.checkTextureRoles`.
- Commits: 1954ee1e7e7, 3ece05e3ce4.
- Docs: [ShaderMaterialProbe.md](../documentation/ShaderMaterialProbe.md)
- Tests: `test_material_probe.cpp`.

### Ground mixed from several textures keeps all of them
Terrain, roads and painted lots mix up to seven textures in one shader or in several passes. The path tracer can now mix them itself at every ray hit, each with its own coordinates, share, normal map and replacement material, so the ground is as sharp as in the game. Kernels with this code run only while a scene has such a surface.
- Options: added `rtx.worldSpaceCapture.shaderLayers`, `layersFromVertexWeights`, `paintedLayersAsDecals`, `orderCoplanarSurfaces`, `logShaderLayers` and `checkShaderLayerKeys`.
- Commits: cbcbfe8eebc, 1954ee1e7e7, 3ece05e3ce4.
- Docs: [ShaderLayers.md](../documentation/ShaderLayers.md)
- Tests: `test_layer_recipe.cpp`.

### Stains and pools over ground keep their own see-through material
A stain, a painted line or the water of a small pool can be a see-through sheet a little above the ground. Such a sheet was painted into the ground bake and then drawn solid with the baked ground, and it cast a shadow. With `rtx.worldSpaceCapture.shaderLayers` the ground itself leaves the bake, so the sheet turned black. A see-through sheet that writes depth now always keeps its own material, and any other one does once some ground shows its own layers.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [ShaderLayers.md](../documentation/ShaderLayers.md), [ShaderMaterialProbe.md](../documentation/ShaderMaterialProbe.md)

### Ground that cannot be layered is baked with all its paints
Where the mix is not found in the shader, the terrain baker can paint the game's own passes into its cascades without their lighting. The cascades snap to a grid, keep the paint of levels that did not change, and bake only the edge a move uncovered. A replacement texture in an sRGB format no longer comes out too dark.
- Options: added `rtx.materialProbe.bakeGround`, `groundFromShaderLayers`, `groundVertexWeights`, `groundWeightedPaints` (default **on**, acts only with `groundFromShaderLayers`), `groundNeedsOpaqueBase`, `groundWholeMesh`, `groundKeepsRoute`, `groundBeforeAnswer`, `groundFlipDelayFrames` (0), `groundMinFootprint` (1), `groundStackGap` (0.3), `groundStackByTriangles`, `groundSkirtHeight` (0), `groundDebugOutput` (0) and `logGroundOutside`. Added `rtx.terrainBaker.bakeOnlyChangedLevels`, `keepBakingBounds`, `maxGroundTilesPerFrame` (0), `bakeOnlyUncoveredTexels` (default **on**) and `maxLevelBakesPerFrame` (default **2**). The last two act only with `bakeOnlyChangedLevels` and do not change the picture.
- Commits: 1954ee1e7e7, 3ece05e3ce4.
- Docs: [ShaderMaterialProbe.md](../documentation/ShaderMaterialProbe.md), [TerrainSystem.md](../documentation/TerrainSystem.md)
- Tests: `test_material_probe.cpp`.

### Water, glass and mirrors of D3D9 games
Games draw water and glass as solid surfaces whose shader mixes in a copy of the scene, and mirrors from a cube map. They are now found by that and traced as a body of water with the ripples of the game's normal map, as thin tinted glass and as mirrors. Untextured panes are glass with the opacity the shader gives them.
- Options: added `rtx.worldSpaceCapture.sceneCopyWater`, `waterNormalStrength` (0.5), `waterTransmittanceColor` (0.55, 0.75, 0.75), `waterTransmittanceDistance` (2), `waterWithoutWalls`, `waterColorConstants`, `waterColorShareConstant`, `sceneCopyGlass`, `sceneCopyPaint`, `translucentBlends` and `cubeMapMirrors`.
- Commits: cbcbfe8eebc, 1954ee1e7e7, 3ece05e3ce4.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)
- Tests: `test_water_normals.cpp`.

### Lamps, signs and screens of D3D9 games glow
A surface that a game shows without any light on it, such as a bulb, a neon tube, a lit window or a screen the game renders itself, was an ordinary surface that stayed dark at night. It can now glow with its own texture, in the strength the shader's constants, the material's emissive colour or a measurement give. Lamps whose vertex shader adds a lamp colour get a light.
- Options: added `rtx.worldSpaceCapture.unlitTextures`, `unlitColorIntensity` (0), `unlitBrightLayers`, `unlitFirstPersonLayers`, `emissiveColorConstants`, `materialGlowIntensity` (0), `clearColorIntensity` (0) and `renderedPictures`. Added `rtx.lampLights.enable`, `colorConstant`, `intensity` (1) and `logFrames`.
- Commits: cbcbfe8eebc, 1954ee1e7e7, 3ece05e3ce4.
- Docs: [LampLights.md](../documentation/LampLights.md), [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)
- Tests: `test_shader_light.cpp`.

### The game's screen effects and interface work on the ray traced image
The ray traced image covered every full-screen effect of a game: tints, blurs, fades to black, and the picture of the world behind a menu. It can now go into the picture the game draws its scene into, before the game reads it, so those effects work as in the game. Scene geometry no longer slips over the ray traced image as raster.
- Options: added `rtx.worldSpaceCapture.gameScreenEffects`, `objectsOverLivePicture`, `rasterOnlyUi` and `untexturedUi`. Added `rtx.undoGameGammaRamp`, which keeps a game's gamma ramp off the ray traced picture.
- Commits: 1954ee1e7e7, 3ece05e3ce4.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)

### The sun, the moon and the sky of a D3D9 game
The sky's sun and moon can follow the direction and the clock that a game hands its own shaders. A game can also report the light and fog of its original sky, and players then choose between that sky and NUMOS in the menu. The fog of the water around the camera and a value added to a sky setting (`key+=value`) can be reported too.
- Options: added `rtx.gameSky.enable`, `sunDirectionConstant`, `moonDirectionConstant`, `moonSwitchConstant`, `timeOfDayConstant` and `timeOfDayScale` (24). Added `rtx.skyGammaEncoded`, `rtx.worldSpaceCapture.farPlaneSky` and `rtx.numos.logLights`.
- Commits: 1954ee1e7e7, 3ece05e3ce4.
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md)

### Passes that only make sense in raster can be left out
A game draws fog sheets, mirror views, light passes and glows that are switched off, which show as shapes in a ray traced scene. Each kind has an option that leaves it out. One-sided see-through surfaces can stay hidden from behind.
- Options: added `rtx.worldSpaceCapture.skipDistanceFog`, `skipDrawsThatAddNothing`, `skipWindowViews` and `rtx.enableCullingOfBlendedObjects`.
- Commits: 3ece05e3ce4, 1954ee1e7e7.

### World-space capture: still objects keep their captured vertices
A captured draw ran its vertex shader again whenever any constant changed, such as the camera position or the time. The runtime now knows which constants reach the vertices of a mesh, tests on the processor whether a change moves them, and keeps the capture when it does not. Kept captures need no vertex work and no new acceleration structure. Self-checks compare kept captures with new ones.
- Options: added `rtx.worldSpaceCapture.reuseUnmovedCaptures`, `reuseReachedRegisters`, `reuseRoundedPlacements`, `reuseLightingInstructions`, `reuseUnsampledCoordinates`, `reuseAcrossMaterialChanges`, `reuseMovementPixels` (0), `keepEveryCopy`, `recapturesPerFrame` (0), `poolCaptureBuffers`, `reuseUnmovedCheckInterval` (0) and `reuseUnmovedChecksPerFrame` (0).
- Commits: cbcbfe8eebc, 3ece05e3ce4.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)
- Tests: `test_capture_reuse.cpp`, `test_output_constants.cpp`.

### World-space capture: unchanged draws are not prepared again
Each captured draw read its material, vertices and constants again in every frame, which held the D3D9 thread for most of the frame in scenes with many still objects. A draw whose inputs equal the last frame's is now matched with its object at once. What the capture asks about a shader is worked out once per shader.
- Options: added `rtx.worldSpaceCapture.skipUnchangedDraws`, `skipUnchangedCheckInterval` (0) and `checkCapturePlans`. The graphics presets do not set them, since the picture stays the same.
- Measured: in an outdoor scene of 1,250 draws the D3D9 thread's draw work fell from 11.1 to 9.0 ms per frame in one view and from 9.8 to 5.7 ms in another, once a drifting ambient light no longer counted as a change (quiet mode).
- Commits: 3ece05e3ce4, cbcbfe8eebc.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)
- Tests: `test_capture_plan.cpp`, `test_unchanged_draw.cpp`.

### World-space capture: raster work that nobody sees is left out
Captured draws still went through the whole raster pipeline into a picture that the ray traced image then covers. They can now run without pixels, and the game's shadow maps, reflections and other targets are left out when nothing reads them.
- Options: added `rtx.worldSpaceCapture.captureWithoutPixels`, `skipReplacedRaster` and `skipUnreadTargets`.
- Commits: 1954ee1e7e7, 3ece05e3ce4.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)
- Tests: `test_capture_no_pixels.cpp`, `test_target_use.cpp`.

### Less time on the D3D9 thread and fewer waits
The lists of a frame's draws, the shader tables and the texture lookups of the D3D9 frontend are kept in flat arrays. A buffer that a game fills in place frame after frame no longer waits for the render thread, a picture the game reads back is waited for alone and not with the whole frame, and the wait for NVIDIA Reflex ends when the graphics card has nothing left to do. The hints on which DXVK sends a part of the frame to the graphics card early can be held back in ray traced frames.
- Options: added `rtx.present.holdGameSubmits` and `rtx.present.maxQueuedCommandLists` (0).
- Measured: Reflex wait, one view of New Vegas on an RTX 5080 Laptop, three rounds of 18 s: 14 frames of more than twice the usual time before, 1 after. `holdGameSubmits` in an outdoor scene limited by the graphics card (quiet mode): 11 submits per frame became 7, 62.5 fps became 63.8 in one view and 63.0 became 63.8 in another.
- Commits: 3ece05e3ce4, 1954ee1e7e7.
- Tests: `test_wait_limit.cpp`.

### Fewer waits on the graphics card before the ray traced passes
Each captured mesh that moved wrote its normals and its last positions behind a wait of its own. The writes of one frame now go out together. Capture buffers are cleared only where the capture leaves gaps, and the scratch tables of smooth normals no longer ask the driver for memory in the middle of a frame.
- Options: none added. `rtx.deferVertexUploads` now also covers the smooth normals.
- Measured: three places of one game at 1920x1200, DLSS Quality: 52.2 / 50.8 / 59.1 fps before the shared writes, 55.5 / 53.6 / 60.2 fps with them. Clearing only the gaps: 1.39 → 1.18, 1.11 → 0.82 and 1.39 → 1.10 ms of work before the ray tracing at three outdoor places with 80 to 150 captures per frame. Requests for graphics memory in the second half of a five minute run took 8 ms in all, the longest 2.4 ms, instead of 2170 ms and 66 ms.
- Commits: 1954ee1e7e7, 3ece05e3ce4.

### Mesh replacements stand where the game draws a captured object
A captured mesh is turned into world-space triangles, so it has no place of its own, and a mod's model for it stood at the world's origin. The place, turn and scale now come from the game's vertex shader and its constants, also for each instance of an instanced draw and for each plant of a draw that places many from a table. Both options cost nothing until a mod replaces a mesh.
- Options: added `rtx.worldSpaceCapture.placeMeshReplacements`, `replaceTableCopies` and `logTableCopies`. Added `rtx.capture.meshesInOwnSpace`, which writes each captured mesh of a scene capture once in the space the game stores it in.
- Measured: 23,787 places compared at 2,234,417 vertices with the game's own shader, at most 0.0063 units apart. 2.3 microseconds per place on one thread (offline).
- Commits: cbcbfe8eebc, 1954ee1e7e7, 3ece05e3ce4.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)
- Tests: `test_mesh_place.cpp`, `test_table_copies.cpp`.

### Mesh replacements follow the colours of the game's variants
A game can draw one mesh in several colours that differ only in the vertices. One replacement for all of them now takes the colour of each variant. A replacement can also use its own vertex colours, and plants can differ a little from place to place.
- Options: added `rtx.replacementMeshVertexColor` and `rtx.replacementFoliageColorVariation` (0).
- Commits: 1954ee1e7e7, 3ece05e3ce4.
- Docs: [MeshReplacementTints.md](../documentation/MeshReplacementTints.md)
- Tests: `test_vertex_color_tint.cpp`, `test_foliage_tint.cpp`.

### Light through leaves
A cut-out surface can pass a share of the light that falls on it to its other side, in the colour of the leaf including its vertex colours. Leaves no longer select the slow kernels for layered materials or for shadows through glass.
- Options: added `rtx.cutoutTransmission` (0).
- Measured: one thin-walled material cost 1.0 to 1.5 ms per frame before, with the kernels for shadows through glass, and 0.8 to 1.5 ms with the layered ones. After it, five places of one game took 15.22 / 15.25 / 15.63 / 16.05 / 11.40 ms with leaves that let light through (quiet mode).
- Commits: 1954ee1e7e7, 3ece05e3ce4.

### Effects that add light look right by day and by night
An additive effect no longer has to darken what is behind it, and it can keep its brightness on the screen at noon and at midnight as in a game's own picture. Faint effects keep their shading in dark places, and strong signs keep their colour instead of turning white.
- Options: added `rtx.wboitAdditiveBlending`, `rtx.wboitAdditiveBackgroundLevel` (0), `rtx.hostCalibration.emissiveBlendsKeepShading`, `rtx.hostCalibration.emissiveBlendsFollowExposure` and `rtx.hostCalibration.seenEmissiveDisplayLevel` (0).
- Commits: 1954ee1e7e7.

### Smoke, dust and stains take the right light
Blended particles beyond the range of the volumetric light cache are lit by the sun, a game's own particles can take the sky's light, and a half see-through layer can take the light of the surface behind it. Ray Reconstruction can drop the history of pixels where smoke passed in front of an open sky, which kept smudges there for seconds.
- Options: added `rtx.particles.skyLitGameParticles`, `rtx.stochasticAlphaBlendBackingDistance` (0) and `rtx.rayreconstruction.clearSkyHistoryBehindParticles`.
- Commits: 1954ee1e7e7.

### Lamps are no longer lost behind a sun that is blocked
RTXDI ranks its light candidates without a shadow test, so a sun that is blocked everywhere, as in a room, won against the lamps in many pixels and made their light sparse and noisy. The distant light can now be tested first, with at most one shadow ray per pixel.
- Options: added `rtx.di.distantLightVisibility`.
- Measured: a lamp-lit room at the Medium preset, option off, on, and the light BVH: mean brightness 24.5, 27.4, 27.9; change from frame to frame (p99) 1.7, 1.0, 1.0.
- Commits: 1954ee1e7e7.

### View models: lamps in the hand and scopes
A light right beside a held object can light it as from a chosen distance, so a lamp in the player's hand no longer turns the weapon white or the dust around it into fog. The empty parts of a scope's see-through layers can be passed without a full surface evaluation.
- Options: added `rtx.viewModel.minLightDistance` (0) and `rtx.viewModel.passSeeThroughLayers`.
- Measured: while aiming through a scope, 5 surface evaluations per pixel of the lens become 1, the G-buffer pass goes from 6.2 to 5.6 ms and the frame rate from 39.2 to 40.4 (quiet mode, 2560x1440, DLSS Quality, Medium preset).
- Commits: 1954ee1e7e7, 3ece05e3ce4.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)

### Smaller shader kernels, and a split SHaRC query for AMD GPUs
Displacement extras, particles along indirect rays and mixed ground are now compiled out of the default kernels, and kernels with them run only while a scene or an option needs them. The composition has one shader per haze. The query of the radiance cache can run as a small pass that finishes most pixels, followed by the full shader for the rest. The idea of the split comes from Matheus (pull request 163).
- Options: added `rtx.integrateIndirect.splitSharcQuery`.
- Measured: the composition takes 0.20 to 0.28 ms less in five places of New Vegas on an RTX 5080 Laptop. Compiler statistics only for the others: the displaced first hit kernel goes from 45,298 to 26,545 instructions on RADV (RDNA2), and the SHaRC query kernel's spilled registers from 1710 to 611. Cold compile times on the RTX 5080 Laptop in quiet mode, against dev before this change: the 23 kernels a default start binds take 102.1 s instead of 131.4 s (median of three runs). Part of that is the composition, 1.7 s instead of 18.1 s, because each haze has its own kernel now and the one for haze v3 (17.0 s) compiles only when it is used; without the composition it is 100.4 s instead of 113.3 s. The SHaRC query goes from 14.9 to 11.6 s, the SHaRC update from 14.3 to 11.8 s, the displaced PSR kernels from about 11 to about 8.5 s. The largest increase among the 23 is 0.7 s (first hit without displacement, 2.6 to 3.3 s). Slower are the kernels that have everything compiled in: ray generation, NRC, debug views and the full fallback of the slim kernels. They always carry the mixed ground and the texture cutout, so that every mode draws the same materials without another set of kernels. The 100 kernels whose code grew most take 874 s instead of 785 s together (+11 %, one run each), single ones up to 3.1 s more. Seven of them take over 30 s, and all seven did before (47 to 66 s, now 47 to 68 s). With default settings a frame binds the large ones only when the scene holds something the slim kernels leave out, such as a clear coat, skin with a diffusion profile, thin film or a ray portal. The first start compiles the full fallback kernels as well, to have them ready for that case. All 708 kernels that both versions have are 6.7 % larger together.
- Commits: 1954ee1e7e7.
- Docs: [ShaderVariants.md](ShaderVariants.md)

### Moving meshes are updated instead of built again
Geometry with an opacity micromap cannot be updated, so swaying plants and people with cut out hair were built in full in every frame. Geometry whose vertices keep changing can go without a micromap. A skinned or captured object also keeps its geometry when only its material changes.
- Options: added `rtx.opacityMicromap.changingGeometryFrames` (0).
- Measured: before the change, full builds rose from 8 to 32 per frame and the BLAS pass from 0.5 to 1.3 ms while the micromaps were baked, in one outdoor scene with the camera standing still.
- Commits: 1954ee1e7e7.

### Scenes with many dense models keep their light samples
The NEE cache numbers the triangles of a scene, and every copy of a model counted, so a landscape of real geometry plants passed the limit and lights could be sampled in the wrong place. Only surfaces that can emit light take numbers now. The numbers are counted again in every frame, since a material's glow can change while the scene stays the same.
- Options: none.
- Commits: 1954ee1e7e7.

### Sky and cloud work that nothing reads is gone
Several tables of the NUMOS sky were baked in every frame although the sun and the air had not changed. The cloud reflection table built blurred levels that nothing reads, and the clouds ran their setup where walls or ground cover them. With a fast day, two levels of the cloud shadow maps were never baked again; the level that is due the longest now goes first.
- Options: added `rtx.profile.splitSkyStages`, which times the parts of the sky one by one.
- Measured: the clouds take 0.04 to 0.16 ms less in five places of New Vegas on an RTX 5080 Laptop.
- Commits: 1954ee1e7e7.

### The bridge answers as Direct3D does, and costs less
The 32-bit side of the bridge answers many questions of a game itself, and some answers differed from Direct3D's, which broke mods that save and restore the device's state. Lookups of a game's objects use a flat table, the messages between the two sides are timed with fewer system calls, and the message queue is searched for latency pings only while a tool asks for them.
- Options: none.
- Measured: before the change the lookups took 0.7 ms and the timer 0.3 to 0.5 ms per frame of the D3D9 thread in one outdoor scene with many mods. Not measured after it.
- Commits: ed84ff75ba3, 1954ee1e7e7.
- Tests: `bridge/test/rtx/unit/test_object_table.cpp`.

### Tools to see what the capture did with each draw
The capture report lists per shader how its draws ended and why some stayed raster. Other tools write the material each draw of a frame was given, name the surface under a pixel, write captured meshes to files, compare captured positions with the game's own, and tell scripts when all shaders are compiled. `tools/shader_answers` runs the shader analysis on a file of shaders without a game.
- Options: added `rtx.worldSpaceCapture.reportIntervalFrames` (0), `drawListIntervalFrames` (0), `pickPixels`, `pickIntervalSeconds` (5), `logMeshIdentity`, `logPairTextures`, `logRecaptureRegisters`, `dumpMeshes`, `dumpMeshesPerKey` (8), `checkCaptures`, `checkShaders` and `checkIntervalMoving` (0). Added `rtx.depthCheck.enable`, `rtx.accel.logParticles` and `rtx.automation.writeShaderStatus`. Added `rtx.log.maxSizeMB` (20, the limit the log already had).
- Commits: cbcbfe8eebc, 1954ee1e7e7, 3ece05e3ce4.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md), [DepthSelfCheck.md](../documentation/DepthSelfCheck.md)
- Tests: `test_draw_list.cpp`, `test_shader_status.cpp`.

### Very dark paint can turn matte
Some games paint grass, asphalt and roofs with a base colour of only about 0.02, and the usual 4 % reflection of non-metals covers that colour with white.
- Options: added `rtx.opaqueMaterial.fullReflectivityAlbedo` (0).
- Commits: 1954ee1e7e7.

### Fixes for all games
- Cells no longer crash on loading with light anti-culling on: a matrix was read at an address the processor instructions did not allow.
- Acceleration structures wait for the compute passes that write their meshes.
- Rain no longer falls through roofs with cut-out textures and does not darken below the horizon.
- "Discard Changes" and other reloads of the settings no longer stop the game, and dropdowns without tooltips no longer crash the developer menu.
- Bounce hits follow `rtx.displacement.enableIndirectHit` on every GPU.
- The decal pass does no work without decals, and RTXDI gradients are only computed when something reads them.
- Under sparse rendering the light cache no longer takes light from pixels that were not shaded, which made corners glow.
- Options: none.
- Commits: 1954ee1e7e7, 3ece05e3ce4.

### Tried and removed
- Reading the sun's direction from the draws into a game's shadow maps, and its strength from the game's lit ground. `rtx.gameSky` reads the sun, the moon and the clock from the game's own constants instead.
- Merging captured geometry that stopped changing into shared acceleration structures: with 666 of 1,100 instances of an outdoor scene merged and standing still, camera rays took 3.20 → 3.52 ms and all passes 15.22 → 15.84 ms. A captured mesh keeps a structure of its own.
- Material probe: taking a texture whose removal keeps much of the output for an added highlight. It rejected four real colour layers and missed most highlight masks.
- Material probe: leaving out every texture that bends another one's coordinates. It dropped real colour layers, such as an overlay texture.
- Material probe: giving a surface without a colour texture the colour the game drew it in. That colour holds the game's lighting, so a surface measured in shade came out darker than one measured in sun.
- Ground bake: baking roads laid close above the terrain as layers over it. Beside a tall terrain tile every raised floor counted as lying on the ground.
- Ground bake: judging ground as a height field seen from above. It added one small strip to the bake.
- Commits: 3ece05e3ce4, 1954ee1e7e7.

## 2026-12-24

### Fix: distant fog is no longer black from high above
Seen from far above the fog, about 2 km up in clear weather and 5 km up in fog, the distant fog turned black. The fog's thickness along a ray that goes down through more than about 87 fog scale heights overflowed. It is now worked out from the ray's denser end, so it stays finite at any height, and far fog samples from high up sit at the right depth. At normal camera heights the picture differs by at most one 8-bit level on a few dozen pixels (NUMOS viewer, ten scenes, measured on the Fallout 4 line).
- Options: none.
- Commits: NUMOS 0ff98fd (from 48518c5 on the Fallout 4 line; pass table regenerated), and this commit.
- Docs: NUMOS `docs/aerial-perspective-v2.md`

### NUMOS: a different sky each session
Every session started the clouds' wind drift and evolution at zero, so each launch opened on the same clouds in the same places. The first frame now moves both to a random place within 200 km. Switching the option off returns the clouds to the fixed start, and switching it on picks a new place, so a test route can pin the sky after loading. A seed with clocks still sets the clouds' place, and a GPU device reset no longer moves the clouds back to the start. Replays: `tools/remix_replay/bench.py` pins the start by itself; other image comparisons pass `--set rtx.atmosphere.cloudRandomStart=False` (or set it in `rtx.conf`).
- Options: added `rtx.atmosphere.cloudRandomStart` (default on: changes the clouds of every NUMOS game at each start; `rtx.atmosphere.cloudRandomStart = False` in a game's `rtx.conf`, or the default `false` in NUMOS `include/numos/settings_fields.inl`, restores the fixed start). In the user menu: Cloud Settings > New Clouds Each Session. It costs nothing, so no graphics preset sets it.
- Commits: NUMOS d227161, 1cf43ec, 1458ed0 (from efa7bcb, 82f70b1, 3ef633f on the Fallout 4 line), and this commit.
- Docs: `wiki/developers/testing.md`, "API recording and replay"

### Fix: no bands or stripes on backlit cumulus flanks at a low sun
At a low sun, sunlit cumulus flanks showed horizontal bands about 50-100 m apart and, after a first fix, faint stripes one shadow map slice apart: the far part of the sun path was read between two of the shadow map's stored depths, which lie over a kilometre apart at a low sun, and the gap to the next stored depth was marched with two taps. The map is now read at a stored depth and the gap is marched with evenly spaced taps every 0.2 km (1 to 16). Cloud render (NUMOS viewer, 1080p, 3 km altitude, median of 8 runs, measured on the Fallout 4 line): 2.79 to 3.10 ms at a 4-degree sun, unchanged at 45 degrees.
- Options: none.
- Commits: NUMOS 031c791, fddb73f, a4f899c (from 95b7c2d, 141953e on the Fallout 4 line; pass table regenerated), and this commit.

### Fix: no square blocks in the clouds after an instant weather switch
The weather-jump reset capped the cloud filter's history at 2 samples, so a pixel kept two thirds of the old sky per march, and at the quarter and sixteenth march rates a pixel not marched in a still view took nothing new: the old clouds stayed for a second or more as flat square patches. During a jump the history now counts at most half a sample and every pixel's fresh value counts as a full one. A gradual weather ease is unchanged.
- Options: none (the `rtx.atmosphere.cloudWeatherJumpResetFrames` description follows).
- Commits: NUMOS f33f054, a4f899c (from dbe9141 on the Fallout 4 line), and this commit.

### Fix: the glow around the sun no longer lights clouds the sun does not reach
The disk aureole dimmed the sunlight by the cloud along the view ray only, so thin gaps in a cloud deck far from the sun got bright, hard-edged, sun-coloured patches. It now follows the light from the sun to each point in the cloud and on to the camera, and takes the cloud's tint. The glow right at the sun behind a thin veil is about 10% dimmer.
- Options: none.
- Commits: NUMOS 5f84f3b, a4f899c (from c18a922 on the Fallout 4 line), and this commit.
- Docs: NUMOS `docs/night-sky.md`, "Disk aureole"

### NUMOS haze v3: lamp glow keeps its size on screen, and reaches 5 froxels by default
With froxels smaller than the default 8 pixels, the per-pixel glow around lamps shrank with them and its hand-over to the froxels showed as a ring close around the lamp; at the old default of 3 froxels the ring showed at the default size too. Froxels smaller than 8 pixels now count as 8 for the glow's reach, and the reach is 5 froxels. Only haze v3 with lamps changes; the glow covers more pixels, so it costs somewhat more where many lamps are on screen (not measured on dev).
- Options: default changed `rtx.atmosphere.hazeGlowWindowFroxels` 3 → 5 (`rtx.atmosphere.hazeGlowWindowFroxels = 3` in a game's `rtx.conf` restores the old reach at the default froxel size; the old reach with smaller froxels needs the NUMOS `src/renderer.cpp` line that scales `hazeGlowWindowFroxels` by `8 / froxel size` taken out).
- Commits: NUMOS 930857e (from 68af8fe on the Fallout 4 line), and this commit.

### Fix: NUMOS sky LUTs could re-bake every frame
The sky LUT and voxel grid cache keys compared the whole C++ `AtmosphereArgs`, including 4 bytes of tail padding that C++ does not promise to zero or copy. Depending on the compiler's code, the keys then differed in every frame and the sky LUTs re-baked every frame (NUMOS's own `testSkyLutsStayCached` failed on dev's NUMOS pin). The keys now compare the struct up to its last member. Not measured in a game.
- Options: none.
- Commits: NUMOS 3698127 (new in this sync, not on the Fallout 4 line), and this commit.

### Shader compile times can be measured on a busy PC
`scripts/measure_shader_compile.py` counted only the wall time, so other programs made a compile look several times slower and two runs of one shader differ by tens of seconds. A run now counts the wall time or the processor time of the compile, whichever is shorter, and a changed shader is compiled side by side with its base in every run, so both see the same load. A base shader that does not compile is named in the report, and its pipeline is left out of the comparison and the total.
- Options: none.
- Measured: four runs of `composite_sky_provider` on an RTX 5080 beside builds and renders: wall time 33.8 to 51.7 s, counted 25.6 to 33.9 s.
- Commits: the commit that adds this entry.
- Docs: `.agents/skills/shader-compile-time/SKILL.md`

## 2026-12-23

### Point instancers out of range cost nothing on the GPU
The culling pass hides every copy of a point instancer beyond `rtx.pointInstancer.cullingRadius`, but each hidden copy still had a surface record, a material record and an acceleration structure entry, written again every frame. An instancer whose copies are all out of range is now left out as a whole. It leaves at 1.10 times the radius and returns at 1.05 times, decided with the camera position of the same frame, so the picture is the same also after a camera jump. Instancers from the Remix API are only left out with `rtx.pointInstancer.cullHostInstancers`.
- Options: added `rtx.pointInstancer.skipFarInstancers` (default on).
- Measured: a field of 1,079,750 copies in 1,234 instancers with a culling radius that leaves about a fifth of them: 1,079,756 → 218,756 surfaces, GPU 8.2 → 6.3 ms. The two pictures match (mean difference 0.11 of 255). One run each on an RTX 5080, with other programs running.
- Commits: the commit that adds this entry.
- Tests: `tests/rtx/unit/test_slot_ranges.cpp`.

### Scenes with more than two million surfaces are safe
A frame can have 2,097,150 surfaces, and every copy of a point instancer counts as one. Past that, surface numbers used to run over: ordinary objects placed after a large instancer took the number of another surface, or the one that means "none". Now ordinary objects come first, and the point instancers share what they leave. When not all fit, the farthest instancers are left out as a whole, and only an instancer that is too large on its own loses some of its copies. The log says how many copies are missing, and again when the number changes. The triangle numbers of the NEE cache stop at their own limit of 134 million instead of running over, so triangles past it are not cached as lights.
- Options: none.
- Measured: 3,208,400 copies in 1,234 instancers render without a device loss. The log names 1,128,400 copies as left out, and the render thread takes 4.7 ms per frame.
- Commits: the commit that adds this entry.
- Tests: `tests/rtx/unit/test_slot_ranges.cpp`.

### The CPU cost of point instancers follows their number, not the number of copies
Every copy of a point instancer has a slot in the surface table, and the render thread went through all of them several times a frame: to build and compare the surface, material, core material and opacity tables, to refresh the parts the GPU writes, and to copy the transforms. A scene of a million small rocks spent most of its frame there. The tables now keep one entry per instancer, compare whole ranges and upload only what changed, so a frame in which the instancers stay as they are does no work per copy. The data on the GPU is the same. Transforms from the Remix API are still compared once per frame, because the host sends a new list with every draw.
- Options: none added. `rtx.incrementalSurfaceUpload`, `rtx.incrementalSurfaceMaterialUpload` and `rtx.pointInstancer.skipUnchangedUploads` turned off upload everything again each frame, and `rtx.accelIncrementalSelfCheckFrames` checks the new tables against ones built slot by slot.
- Measured: 1,079,750 copies in 1,234 instancers, moving camera: render thread 158.7 → 3.6 ms per frame, GPU 11.3 → 8.2 ms. The self-checks found no difference. One run each on an RTX 5080, with other programs running.
- Commits: the commit that adds this entry.
- Tests: `tests/rtx/unit/test_slot_ranges.cpp`.

### Fix: a rare crash when options change while the game runs
The presenting thread and the render thread both look for changed options, to prepare the shaders for them. Both took and cleared the list of changed names without a lock, while a third place filled it. A game or plugin that changes options all the time, such as those of the sky, could crash with a damaged heap. The list, its counter and the shader preparation now have a lock.
- Options: none.
- Commits: the commit that adds this entry.
- Tests: `tests/rtx/unit/test_rtx_option.cpp`.

## 2026-12-22

### Fix: a shader compile or a capture no longer waits forever for a sleeping worker thread
The thread pool that finishes ray tracing pipelines and writes a capture's buffers and textures woke a worker before it counted the new task. A worker that looked in between saw no work and slept again, so the task stayed in the queue until another one was scheduled. When none followed, the last compile of a start, a frame that needed the pipeline, a quit or a capture waited forever. The task is now counted first.
- Options: none.
- Measured: with one task at a time, 3 of 41 to 788 tasks were not started within a second before (Wine, 1 and 8 workers, idle and busy processor), 0 of 9.9 million after.
- Commits: the commit that adds this entry.
- Tests: `tests/rtx/unit/test_util_threadpool.cpp`.

### Fix: DLSS runs when only Ray Reconstruction is missing
On a system that supports DLSS but not DLSS Ray Reconstruction, for example without `nvngx_dlssd.dll`, no upscaler ran while `rtx.enableRayReconstruction` was on, until the user opened the upscaler settings. The runtime now turns Ray Reconstruction off for the session, so DLSS upscales and NRD denoises with its own lighting settings. The log says so, and the saved user settings stay as they are.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: a DLSS, Ray Reconstruction or XeSS that cannot start no longer leaves the picture unwritten
A failed start of DLSS or DLSS Ray Reconstruction, which mostly happens when video memory is nearly full, was only written to the log: the runtime kept the empty context, so the final image stayed unwritten on every frame. Both now report a failed start and a failed frame, and the runtime switches once to FSR, then XeSS, then TAA-U, whichever works. The DLSS quality mode is not lowered. The frame that fails shows the rendered image stretched to the output size. There is no new attempt on every frame, because each failed start keeps memory inside NGX. DLSS starts again when the user changes the DLSS preset or restarts the game. The log and both menus say which feature failed, what runs instead, and whether video memory was nearly full. XeSS had the same gap: when it could not start or stopped working, the image was copied unscaled into a corner of the output on every frame. It now switches once to TAA-U in the same way. Port of part of upstream `f664a3e9fc8`; the XeSS part is ours.
- Options: none.
- Commits: the commit that adds this entry.
- Tests: `tests/rtx/unit/test_upscaler_fallback.cpp`.

### Capture says when it cannot write to its folder
When the capture folder is not writable, as in Program Files, a capture ended without files and without a reason. The Remix menu and the log now say so and name the folder.
- Options: none.
- Commits: the commit that adds this entry, after NVIDIA dxvk-remix 9db40d7d136.

### Bridge: no crash when the runtime's API does not start
With `exposeRemixApi` on, the 64-bit process crashed at device creation when the runtime had not initialized its API, for example with a bridge and a runtime from different releases. The game now runs without the API, and `remixapi_InitializeLibrary` returns the runtime's error instead of success.
- Options: none.
- Commits: the commit that adds this entry, partly after NVIDIA dxvk-remix 57bba448d.
- Docs: [RemixApi.md](RemixApi.md)

### Fewer ways for bad input or low video memory to break a session
A light with a NaN value from a mod file or the Remix API is no longer rendered with it, which could turn the picture black. A mod's NaN takes the default of its attribute, and the API refuses the light. A buffer or image whose video memory cannot be allocated no longer leaves its Vulkan object behind, and a host that presents through an external swapchain can present before the first rendered frame.
- Options: none.
- Commits: the commit that adds this entry.

### API lights: no crash with light replacements, no lost lights
A light that a mod's light replacement hid, or that the host did not draw for a while, kept its old place in the light buffer. When it came back in a scene with fewer lights, the runtime wrote past the end of the light mapping and could crash. A light that the host destroyed and created again in one frame disappeared. It is now replaced and keeps its history.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md)

### Saving settings from the menu keeps what you wrote into the file by hand
The menu's save rewrote `rtx.conf` or `user.conf` from the runtime's own options. Comments, DXVK settings (`d3d9.*`, `dxgi.*`), sections for other executables, settings from another Remix version, and hand-written options that the runtime never saves by itself (such as `rtx.isReflexEnabled`) were deleted. Saving now only changes the lines of settings that changed, and says in the log when the file cannot be written. A bad entry in a texture hash list no longer stops the game from starting: it is skipped with a line in the log.
- Options: none.
- Commits: the commit that adds this entry. The part for options that are never saved follows NVIDIA dxvk-remix e26315c91.
- Docs: [RemixConfig.md](../documentation/RemixConfig.md)

### Remix API: `SetConfigVariable` rejects bad values and keeps early ones
A malformed value set through the API could end the process or set the option to 0, and values set before start-up were dropped without an error. Bad values are now refused, early values are applied once the config files have loaded, and a value set from another thread is no longer lost when the render thread applies options at that moment.
- Options: none.
- Commits: the commit that adds this entry, partly after NVIDIA dxvk-remix 728699bcba5.
- Docs: [RemixApi.md](RemixApi.md)

### One texture that fails to load no longer stops all texture loading
The threads that load replacement textures, with and without RTX IO, ended at the first exception, such as a file that could not be opened or an image that found no memory. Every texture after it stayed blurry or missing until the game was restarted. Now only the texture that failed is affected. It keeps the detail it already has, and is asked for again when the failure may be temporary. The same holds for textures that are uploaded on the render thread, where running out of memory threw out of the frame.
- Options: none.
- Commits: the commit that adds this entry, the first part ported from NVIDIA dxvk-remix f044dbafcd4.

### Specular occlusion texture map
Opaque materials can now supply a per-pixel linear micro-occlusion map via USD `inputs:specular_occlusion_texture` (declared in `AperturePBR_Opacity.mdl`) or `remixapi_MaterialInfoSpecularOcclusionEXT` revision 2 (`occlusionTexture`). Its red channel multiplies `specular_occlusion_constant` per pixel in the shader (carried in BSDF entry word 29, `SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION_TEXTURE`), letting mixed-surface materials such as soil with rocks vary specular occlusion per texel while keeping existing material keys unchanged when unset.
- Options: none (gated by `rtx.specularOcclusion.enable`).
- Commits: PR #115.
- Docs: [RemixApi.md](RemixApi.md)

### Remix API 1.19: a light's bounce light
API lights can scale the light they add after a bounce with `remixapi_LightInfoIndirectEXT`, so a host can keep a light's direct light on the surfaces the camera sees while dropping or weakening its bounce light, for games whose lights never lit their surroundings indirectly. The factor (default 1) is packed as a half float into spare bits of the light's flag word, so the light stays 64 bytes, and the indirect integrator multiplies the light sample by it before the light is evaluated; ReSTIR GI, SHaRC, NRC and the NEE cache take their light from those vertices and see the scaled value.
- Options: none. The factor is per light API data, so there is no menu control.
- Commits: PR #131.
- Docs: [RemixApi.md](RemixApi.md)

### First-person glow can follow the exposure (`rtx.hostCalibration.exposureRelativeViewModelEmissive`)
Glowing view model surfaces (a wrist computer's screen and lamps, a weapon's lights) emit at a fixed level, so when auto exposure lifts a dark scene by several stops they are lifted too and a lit screen becomes a flat, clipped colour (Fallout 4's Pip-Boy). With the option on, their emission is multiplied by `viewModelEmissiveReferenceExposure / exposure`, so they look on screen as at the reference exposure whatever the scene, as a game draws them. The light they cast on the hands follows. Off by default: the scale is then 0 and the resolve multiplies nothing, so other games are unchanged.
- Options: added `rtx.hostCalibration.exposureRelativeViewModelEmissive` (default off), `rtx.hostCalibration.viewModelEmissiveReferenceExposure` (default 1).
- Commits: ported from the Fallout 4 line, aa1f6098cfa.

### Games can switch the night exposure off indoors (`__sky.nightCompensation`)
The Halo Meter darkens dim scenes so that nights look like night. It did the same to dim interiors, which a game may show at normal brightness. The game can now report how much of it applies (`SetGameValue`, 0 to 1). Read only while `rtx.weather.gameSky` is on; without the value the factor is exactly 1, so games that do not send it are unchanged.
- Options: none new (gated by `rtx.weather.gameSky`).
- Commits: ported from the Fallout 4 line, 423847d060a.
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md)

### The Halo Meter can weigh saturated light (`rtx.autoExposure.halo.saturatedLightWeight`)
The meter takes the plain channel average, so a scene lit by one strong hue (red lamp light in a game's night town) meters like a neutral one, and that hue is driven about 2x over the target and clips. The new weight meters part of the way towards the strongest channel; neutral scenes do not change. At the default 0 the shader takes the plain average through a branch, so metering is exactly as before for every game.
- Options: added `rtx.autoExposure.halo.saturatedLightWeight` (default 0, the old behaviour; 0.5 is a good value for games with strongly coloured lamps). It changes the metering, not quality.
- Commits: ported from the Fallout 4 line, 522bab59313.

### Trees and grass sway in the wind (Remix API 1.15, opt-in)
Ported from the Fallout 4 alpha runtime. Trees and grass in the path-traced scene stood still while the game's raster moved them with its vertex-shader wind. A host can now chain `remixapi_InstanceInfoWindEXT` on `DrawInstance`. Trees (`REMIXAPI_WIND_MODEL_FO4_TREE`): a compute pass moves the instance's vertices with Fallout 4's tree wind and the instance's own BLAS is refit, so shadows, reflections and motion vectors follow. Grass (`REMIXAPI_WIND_MODEL_FO4_GRASS`, revision 2): the instancing pass leans each GPU-instanced placement's ray-tracing transform toward the wind, with no geometry copies or refits. Both options are off by default; off, or without the struct, the runtime renders and costs exactly as before. The API version stays 1.17; 1.15 is the version this struct has on both lines, and 1.14 and 1.16 still have no struct on dev.
- Known limit: a wind tree's own BLAS is built without an opacity micromap, so its leaf cutouts are alpha tested while tracing. Dev never refits a BLAS that holds a micromap (the device-loss guard of PR #93, kept), so with one every swaying tree would be fully rebuilt every frame. The Fallout 4 alpha line refits wind BLASes with their micromaps. Refitting them on dev behind an option that is off by default is left for a decision after a device-loss test. Wind BLASes are also not rebuilt by `rtx.rebuildParticleBlas`.
- Options: added `rtx.windDeform.enable` (default off, "Trees Sway in the Wind") and `rtx.windDeform.instanceShear` (default off, "Grass Sways in the Wind"), under Host Integration (API).
- Commits: the commit that adds this entry (Fallout 4 line 81f74907699, c68d7bc5a02).
- Docs: [RemixApi.md](RemixApi.md), "Instance wind (1.15)" and "Version numbers shared with the Fallout 4 line"

### Zones: fog places from a mod's USD
A mod can mark out boxes and ellipsoids with a soft edge under `/RootNode/zones` that add fog, keep fog out or replace the fog there, through NUMOS's v3 haze fog volumes. Zones are in world coordinates (the render origin is subtracted every frame), reload when the USD file is saved, can be tied to one world with the new `__world.id` game value, and the developer menu lists them and draws their outlines. NUMOS now keeps the fog volumes within its budget: it culls them to the view, keeps at most 8 per 8 x 8 froxel block (the highest priority first) and fades them out toward the end of the near range.
- Measured (NUMOS viewer, 1920x1080, froxel size 4, RTX 5080 Laptop; haze lit pass plus the new mask pass): no volume in view 2.97 ms before and after; an outdoor scene with 24 volumes 4.38 to 2.98 ms; 64 volumes spread through the view 7.44 to 3.04 ms; 16 stacked volumes that each fill the view 5.81 to 3.90 ms (the cap). Each stacked view-filling volume costs 0.118 ms, so the cap of 8 keeps fog volumes within 1 ms.
- Options: added `rtx.zones.enable` (default off) and `rtx.zones.showOutlines` (default off, not saved). Preset-independent: zones are mod content, not a quality setting.
- Commits: the commits of branch `feat/20261215-zones-1a`.
- Docs: [RemixZones.md](../documentation/RemixZones.md), [RemixWorldAPI.md](../documentation/RemixWorldAPI.md)

### World-space capture: guide and template for a proxy
World-space capture finds textures, and more reliably the camera, by the constant names in a game's shaders, and some games ship shaders without them. A new guide explains when a game needs a small `d3d9.dll` of its own in front of Remix and how to find the names. `examples/world_space_capture_proxy` is the code to start from: it loads Remix behind itself, builds the missing constant tables from a text file and logs which shaders the game draws with. It keeps the game's shaders and is not a proxy that converts draws to fixed function. The runtime is unchanged. A unit test reads the template's tables with the runtime's own reader.
- Options: none.
- Commits: this commit.
- Docs: [WorldSpaceCaptureProxyGuide.md](../documentation/WorldSpaceCaptureProxyGuide.md), [the template's README](../examples/world_space_capture_proxy/README.md)

### CI: the shader compile time check finishes when a change touches every shader
A new field in a constant buffer that every shader includes changes over 600 shaders. The lavapipe job compiled each of them six times, ran into its 2 hour limit and gave no result. It now stops after 45 minutes and starts with the shaders most likely to be slower: those whose code grew the most, one per shader family at a time. Shaders that differ only in constants, offsets or names are left out. Each shader is compiled once for the base and once for the change, side by side, and three times when it is close to a limit. The report says how many were not reached, and the check fails when one of them has over 5 % more instructions. The GPU check still measures every shader.
- Options: none. `scripts/measure_shader_compile.py` takes `--time-limit-minutes` and `--jobs`.
- Commits: this commit.
- Docs: [CONTRIBUTING.md](CONTRIBUTING.md#shader-compile-time)

### ESC closes the Remix menu
ESC closes the open Remix menu, like the menu hotkey, unless a text field, key binding field or popup in the menu is using it, in which case ESC cancels that first. ESC on the first-use guide closes it and, like its Never Show This Again button, keeps it from showing on later launches. The menu hotkey still closes the guide for this session only. Through the bridge, DirectInput keys that are still down when the menu closes stay hidden from the game until they are released, so the closing key does not also reach the game as a new press.
- Options: none. The `rtx.remixMenuKeyBinds` description now mentions ESC.
- Commits: this commit.
- Docs: [BridgeInputNeutralization.md](../documentation/BridgeInputNeutralization.md)

### Tone curve toe
Grade presets take a toe, `grade.toe` (0 to 0.9, default 0), that darkens the shadows below the curve's anchor and leaves the anchor and the shoulder unchanged, for games whose path-traced shadows look lifted against the original. A toe of 0 is the old curve bit for bit. The preset editor has a Curve Toe field, the tone curve chart a toe handle left of the contrast handle, and the chart's CPU mirror follows the toe. The Remix API's grade struct has no toe field yet, so `SetColorGrade` sets a toe of 0.
- Options: none (a preset key, `grade.toe`).
- Commits: the commits of branch `feat/20261210-tonemap-toe`.
- Docs: [RemixApi.md, Color grading](RemixApi.md)

### Fix: GPU particle emitters with different particle materials on one draw no longer share a system
Particle systems were keyed by the game draw's material and the particle description only, so USD replacement prims on one draw whose particle materials differ (for example a sky-lit and a plain emitter) shared one system and all rendered with the first emitter's material. The key now also includes the material the particles render with, mixed so that equal hashes cannot cancel, and the system stores the same key, so a spawn context whose emitter was destroyed finds its system again.
- Options: none.
- Commits: the commits of branch `fix/20261210-usd-particle-system-key`.

### USD mods: second texture coordinate set and detail layers
A USD mod can now use the detail normal and masked layer that only the Remix API could set: a mesh's `primvars:st1` is read as its second texture coordinate set, and an opaque shader's 15 `inputs:detail_*` / `inputs:layer_*` inputs fill the same layers as `remixapi_MaterialInfoOpaqueDetailLayersEXT` and its weights struct, under the names the toolkit already writes. The first set's lookup order is unchanged, so `st1` is the second set only next to `st`, `uv` or `st0`, and a mesh with `UVMap` and `st1` keeps reading `st1` first and logs a warning. Materials and meshes without them keep their hashes.
- Options: none.
- Commits: the commits of branch `feat/20261210-usd-detail-layers`.
- Docs: [SecondaryTexcoordLayers.md](../documentation/SecondaryTexcoordLayers.md#from-usd)

### Fix: menu tooltips, greyed-out rows and labels from the ImGui review
Bug fixes from a review of the menus before v2.1.
- Tooltips that a menu row adds after an option control now show over the whole row (label and control), with the option name and layer details under them. Before, about 60 rows showed them only over the reset dot, where they also hid "Reset to default". NUMOS rows no longer cover the reset dot with their description.
- Sky > Clouds: the deprecated "Layer 2 Color" row is gone (it was not saved and snapped back; "Layer 2 Albedo" is the setting). "Cloud Detail LOD" offers Off / On instead of Off / Always.
- Sky > Haze: "Reference Lights" is a choice of All / Sun Only / Sky Only instead of a number from 0 to 2.
- Sky: rows that do nothing in the current state are greyed out: "Day Length" while the time cycle is off, "Layer 2 Altitude" or "Layer 2 Camera Offset" (whichever "Layer 2 Follows Camera" does not use), "Test Medium" and "Test Emission" in Legacy haze, and "Shadow Beyond Froxel Range" without "Scene Shadows".
- Sky detection: "Force Auto-Detected Sky to Reproject" and "Sky Auto-Detect Unique Camera Search Distance" are greyed out while Sky Auto-Detect is Off, and the search distance moved from "Sky capture & reflections" to "Sky detection".
- FSR: the preset list has a "Custom" entry, as XeSS does, so the FSR "Resolution Scale" slider can be reached from the menu.
- Dev Settings: "Problem Notice Report Channel" and "Problem Notice Help Link" stay editable with "Problem Notice" off, since the player menu's Help section uses them either way.
- Player menu: "DoF Auto Focus" is a sub-row of "Enable Depth of Field" and greyed out while depth of field is off, as in the developer menu.
- Player menu: the "Frame Rate Limit" box follows changes made elsewhere (developer menu, a preset, a config reload, "Delete All User Settings") instead of keeping the first value it showed, which "Set" then wrote back.
- Player menu: "Haze World Scale" is no longer on the Graphics tab. It is a calibration value that the mod author sets, and a player edit was saved to user.conf over it. It stays in the developer menu (Sky > Haze and Setup).
- Player menu: with FSR frame generation, the counters ("Presents: ...", jitter, back buffer format) and the "Frame Generation Debug Overlay" checkbox are shown only in the developer menu.
- Commits: the commits of branch `fix/20261211-imgui-bugs`.

### Sky menu: Sun Size stays editable while Shadow Softness is set
Sun Size was greyed out whenever Shadow Softness was above 0, although it still sets the visible sun disc then. Both rows can now always be edited, with a line saying what each one does. No default changes.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: GPU stage timing could write past an array
A frame records up to 80 GPU stage timestamps, but they were read back into an array of 64. With GPU stage timing on, a frame with more than 64 wrote past its end. Both sides now use one constant.
- Options: none.
- Commits: the commit that adds this entry.

### Start-up log times the GPU listing
The start-up log now writes "Listing the GPUs (vkEnumeratePhysicalDevices)..." before the runtime lists the GPUs and "Listed N usable GPUs after X ms." after it. Implicit layers and dual-GPU drivers do much of their work in that call, so a log of a game that hangs at start-up and ends after the first line names it as the step that never returned. Log only.
- Options: none.
- Commits: port of the GPU listing part of 539db8fb2fc (Fallout 4 line); its layer-name fix is already on dev.

### `[HistoryReset]` log line names why temporal history restarted
After a restart of the temporal history the image darkens and blurs for about a second, and the log did not say why. The runtime now writes one `[HistoryReset]` line per restart (a run of reset frames counts once) with the reasons: start, resolution or mode change, a camera jump and its distance, an invalidated view history, an indirect mode change, a sparse rendering rate change or a neural radiance cache reset. A pre-exposure step, DLSS-RR being created again and a light cache (SHaRC) clear each log their own `[HistoryReset]` line with their values. Log only; rendering is unchanged.
- Options: none.
- Commits: port of a7c6be4a137 (Fallout 4 line).

### Fix: present-wait pacing no longer locks the frame rate under Wine and Proton
`rtx.present.presentWaitPacing = 1` waits for the previous present before a frame's ray tracing work. Under Wine a compositor can complete a present only when a screen refresh shows it, so every frame took a whole number of refreshes (on a 165 Hz screen: 82, 55 or 33 fps). 1 now does nothing under Wine and Proton, and says so once in the log; Windows is unchanged. The default stays 0 (off).
- Options: `rtx.present.presentWaitPacing` gained the value 2, which also waits under Wine. A game that sets 1 no longer waits under Wine.
- Commits: port of 25603b349c1 (Fallout 4 line).
- Docs: [RemixApi-Performance.md](RemixApi-Performance.md)

### Fix: the log no longer fills with "Unknown interface query"
The D3D11 and DXGI front ends wrote two warning lines for every QueryInterface call with an interface they do not know. A game that queries the same unknown IID all the time fills the log: Fallout 4 queries two such IIDs on the DXGI device and on 1D textures, about 145,000 lines that reached the 20 MB log cap in 6.5 minutes, after which every later line was dropped. Each interface and IID pair is now logged once (`logUnknownInterfaceQuery`, `src/util/com/com_query_log.h`); the calls return what they returned before. The D3D9 front end is unchanged.
- Options: none.
- Commits: port of 4da499f85aa (Fallout 4 line).

### Fix: an old Remix API plugin no longer turns off a newer one's structs behind the bridge
The 32-bit bridge client kept one client version, the one from the last `remixapi_InitializeLibrary` call. When a game loaded a plugin built against an old Remix API header after a newer one (seen with New Vegas RTX: third-party plugins built for New Vegas RTX 1.3 next to the 1.4 wrapper), the bridge dropped the newer plugin's material extensions and answered 0 to its `QueryStructSupport` questions, so every API surface lost its normal maps. The client now forwards structs and answers for the newest version any caller passed, reads the one struct whose layout changed (0.1000.0 `remixapi_MaterialInfoOpaqueEXT`) as the oldest caller's, and logs every init with the calling module and its version.
- Options: none.
- Commits: this change.
- Docs: [RemixApi-Migration.md](RemixApi-Migration.md)

### World-space capture of geometry placed relative to the camera
Trees, bushes and fences that a game draws relative to the camera can now be ray traced at their place in the world. Before, they stayed raster or followed the camera. They keep their identity while the camera moves, so their geometry is reused and not rebuilt. With automatic camera detection, the main camera then also follows a fast first step, a moved near plane and views in which no draw holds the whole camera. The option is off by default and needs `rtx.worldSpaceCapture.enable`; no graphics preset sets it, since it decides what is captured, not quality.
- Options: added `rtx.worldSpaceCapture.relativeClipMatrices` (default off).
- Commits: the commit that adds this entry.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md), "Camera-relative clip matrices" to "Identity of camera-relative draws"

### World-space capture: alpha tests follow the pixel shader
D3D9's alpha test compares the alpha the pixel shader writes, but captured draws were tested on the color texture's own alpha. Trees whose shader writes `1 - 2 * alpha` or `limit - alpha` kept their transparent texels and lost the leaves. The shader is now read and the test changed to match.
- Options: added `rtx.worldSpaceCapture.alphaTestFromShader` (default off).
- Commits: the commit that adds this entry.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md), "Alpha tests"

### World-space capture: leaves no longer stretch
The capture takes texture coordinates from the vertex shader when the mesh's own have a format ray tracing cannot read, as packed foliage has. It then used TEXCOORD0 unless the color was a plain product of one texture, so trees whose shader keeps a light direction there showed stretched leaves. It now uses the coordinate the pixel shader reads the color texture with, also in shader model 2.
- Behavior change: needs `rtx.worldSpaceCapture.autoDetect`. The affected draws get new geometry hashes, also those with `rtx.useVertexCapturedTexcoords` on whose coordinate was not recognized before, so replacement assets keyed on them need new hashes. Meshes with readable texture coordinates keep them while that option is off.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md#unlit-material-products-and-linked-texture-coordinates)

### World-space capture: objects no longer get another object's motion
Copies of one mesh, such as trees, got each other's last positions when one of them left the view, and batches got them when their list of trees shifted, which showed as ghosting. Captured objects are now matched by the place their shader draws them at, a batch whose list changed takes its motion from the camera alone, and an object whose vertex shader changes in place keeps its history. Draws that are not captured in world space and the Remix API are not affected.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md), "Motion of captured objects"

## 2026-12-20

### Fix F.E.A.R. 2 running out of address space during level loading
The 32-bit bridge releases full static texture uploads and stages write-only geometry by locked range for F.E.A.R. 2. This lets the Interval 01 checkpoint load past 92% while keeping video planes available for incremental decoding, and surfaces the game reads back keep their copy.
For every game, a buffer or surface lock that cannot get memory now returns an error to the game, a buffer lock that starts past the end of the buffer is refused, and buffers follow the shared heap settings for their own usage.
- Options: none.
- Commits: the commit that adds this entry.

## 2026-12-19

### Raster particles: rain and snow drawn over the path-traced frame
Rain and snow drawn as blended scene geometry cost every ray that crosses them and are smeared by the denoisers and the upscaler. Raster particles are GPU-simulated emitters drawn in linear HDR after the upscaler and DLSS-NR and before the post-processing stack: lit by the volumetric radiance cache and the sky, depth-tested against the scene at render resolution, kept out under cover by shelter rays that alpha-test cut-out roofs and stop at glass, inside the haze like the scene around them, and hidden at the view model. Rain and snow amounts come from the weather presets (`weather.rain`, `weather.snow`, blended like the sky) or the `__precip.*` game values. They are not seen in reflections, refractions or shadows. Ported from the Fallout 4 alpha line without its surface wetness, which is not on dev.
- Options: added `rtx.rasterParticles.*` (`enable` default off; budget, spawn budget, rain and snow amounts and looks, shelter, light gain, background light, ambient, anisotropy, minimum width, view-model hiding, debug view). Graphics presets set the particle budget and spawn budget. With `enable` off nothing changes.
- Measured: Fallout 4, rain at noon, 1920x1080 output, DLSS Performance, RTX 5080: the `RasterParticles` stage takes 0.06 ms (about 27,000 drops), where the game's own rain traced as blended sheets cost about 3.8 ms (two runs, not an in-run A/B).
- Commits: this PR.
- Docs: [RasterParticles.md](../documentation/RasterParticles.md), [RemixPrecipAPI.md](../documentation/RemixPrecipAPI.md)

### Host particles drawn without ray tracing (Remix API 1.17)
A host's own particles (smoke, dust, steam) could only be drawn as scene geometry, so every camera ray through them ran up to 128 any-hit steps with a material and lighting evaluation each, and their BLASes were rebuilt every frame. `remixapi_DrawParticleBatch` hands already simulated, textured quads to the raster particle pass instead: sorted back to front, lit like the traced particles (the volumetric radiance cache read per pixel, the sky provider's light scaled by the haze froxels' sky visibility), fogged by the haze, depth-tested against the scene with a soft fade, and drawn after the upscaler. A host can keep them in mirrors, glass and water by also drawing the same quads with `remixapi_InstanceInfoRayVisibilityEXT` (`REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY`): camera rays skip that copy, reflection, refraction and indirect rays see it, and it gets no opacity micromaps. Hosts that call neither see no change. Raster particles are also tested against mirrors and glass without a sky provider (the geometry resolver now writes the PSR surface distance in world units then; the composite without a sky provider does not read it). Batches sent while no frame is ray traced (ray tracing off, shaders still compiling) are dropped at the end of their frame.
This changes the picture in every game with a first-person view model: what is seen reflected in or refracted through it (a scope lens, polished metal) now counts as part of the view model, so motion blur and depth of field leave it sharp like the rest of the weapon.
- Options: added `rtx.unorderedResolve.psrMaxSteps` (default 128, the previous limit): the most particle and decal hits a PSR ray walks; 32 matches indirect rays.
- API: 1.17. Dev goes from 1.13 to 1.17 so that the version and the new slot mean the same as on the Fallout 4 alpha line; 1.14 to 1.16 are that line's versions and append no slot ([RemixApi.md](RemixApi.md), "Version numbers shared with the Fallout 4 line").
- Commits: this PR.
- Docs: [RemixApi.md](RemixApi.md), [RasterParticles.md](../documentation/RasterParticles.md)

### Cheaper ray tracing through particles
Every place a primary or PSR ray crossed a particle ran the full material, the froxel lighting and the fog attenuation, even where the particle is fully see-through, such as the empty corners and soft edges of smoke sprites. With the option on, the hit's opacity (texture alpha, vertex alpha, soft-particle fade) is read first and a hit that adds nothing is skipped. At the default threshold of 0 the image is the same. Glowing materials whose emission does not follow their opacity, parallax and eye materials are always fully evaluated.
- Options: added `rtx.unorderedResolve.skipTransparentHits` (default off) and `rtx.unorderedResolve.skipOpacityThreshold` (default 0; a small value such as 0.004 skips nearly see-through hits too, a quality trade-off).
- Commits: this PR.

### Cheaper per-frame mesh refreshes and particle BLASes
Meshes refreshed every frame with `remixapi_MeshInfoRefreshGeometryEXT` (game particles, effect meshes) allocated new vertex and index buffers on every refresh, and particle BLASes were refit from a tree built for positions the particles had long left. A same-size refresh can now write into the surface's own buffers (a rotation of physical slices, as D3D9 discards a dynamic buffer), and particle BLASes can be rebuilt each frame into a spare BLAS, so neither allocates per frame. The image is the same.
- Options: added `rtx.hostImport.refreshGeometryInPlace` (default off) and `rtx.rebuildParticleBlas` (default off).
- Logs: `[MeshRefresh]` counts surfaces written in place and allocated; `[AccelMem]` counts particle rebuilds and spare reuses.
- Commits: this PR.
- Docs: [RemixApi-Performance.md](RemixApi-Performance.md)

### Fix: per-frame API draws of a mesh with a USD replacement drew nothing
A `DrawInstance` (not retained) of a mesh that a mod replaces in `/RootNode/meshes/mesh_<hash>` showed neither the replacement nor the kept original: its replacement instance was never marked seen, so the unseen-instance collection destroyed it and all its prims before the frame's TLAS build, every frame. The draw now marks its instance seen with its categories and skinning, as D3D9 draws do, and a plain API draw records its categories and skinning too, so anti-culling exempts skinned and `IgnoreAntiCulling` API objects as it does D3D9 ones. A replaced draw that the host GPU-instances is never kept unseen by anti-culling, because its bounding box covers the base transform only, not the host's placements. `remix_testhost --usd-mod` also draws the replaced cube as a plain per-frame `DrawInstance`.
- Options: none.
- Commits: this branch (fix/20261219-api-replacement-lifetime).

### Fix: more DXGI start-up hangs go to the system DXGI
Builds on the start-up hang fix below (#126). The system dxgi.dll is now loaded from System32 (never the game folder's forwarder) before the Vulkan instance is created, so a driver's DXGI call under the Windows loader lock never has to load it while another thread waits. CreateDXGIFactory, CreateDXGIFactory1 and CreateDXGIFactory2 each call the matching system export, and CreateDXGIFactory2 calls with the driver-internal flag `0x80000000` always go to the system DXGI, which the log says once.
- Options: none.
- Commits: PR #118.

### Fix: picking parts of API meshes and API meshes without a picking value
Object picking (the Remix menu and `pick_RequestObjectPicking`) now works on retained (`CreateRetainedInstances`, `DescribeInstances`), transient (`DrawInstance`) and multi-part API instances. Every part of a mesh keeps the host's `objectPickingValue`, so picking any part returns it and `pick_HighlightObjects` with it highlights the whole mesh. API instances the host gave no value get one made by the runtime, with the high bit set, outside editor mode. Instances that share a value no longer log a warning, and the Remix menu finds the textures of all of them.
- Options: none.
- Commits: PR #118.
- Docs: [RemixApi.md](RemixApi.md), "Object picking values"

### Texture lists now apply to API draws (check your rtx.conf)
API draws now take every texture category the D3D9 path takes, such as `rtx.ignoreBakedLightingTextures`, `rtx.ignoreAlphaOnTextures`, `rtx.opacityMicromapIgnoreTextures`, the decal, hair card, player model, particle emitter and smooth normals lists, from the albedo texture of opaque materials and now also the transmittance texture of translucent ones. `rtx.lightConverter` now also matches an API draw's texture hash, not only its material hash, and retained draws follow a change of it while the game runs. This changes what existing API games look like: texture hashes already in their `rtx.conf` that did nothing for API draws before now take effect, so game authors should check their texture lists and `rtx.lightConverter` entries. Light conversion of meshes whose vertices stay on the GPU places the light at the centre of the bounding box.
- Options: none (existing texture lists now also apply to API draws).
- Commits: PR #118.

### Fix: 32-bit indices read as 16-bit in CPU geometry reads
`GeometryBufferData::getIndex32` read only the low 16 bits of each 32-bit index. Meshes with more than 65,535 vertices got wrong vertices in the paths that read indices on the CPU: the light conversion centre, opacity micromaps and ray portals.
- Options: none.
- Commits: PR #118.

### Fix: API games report the Remix UI as open during the first-use welcome screen
`remixapi_GetUIState` returns `REMIXAPI_UI_STATE_BASIC` while the first-use welcome screen is shown, instead of `REMIXAPI_UI_STATE_NONE`. Hosts that release the mouse or stop game input while the Remix UI is open now do so for the welcome screen too, so it can be clicked.
- Options: none.
- Commits: PR #118.
- Docs: [RemixApi.md](RemixApi.md)

### Fix: start-up hang when a Vulkan layer or driver asks for DXGI
On some Windows PCs D3D11 games that use the game-folder dxgi.dll forwarder hung with a black window at start, often with no log. (D3D9 games have no such forwarder and were not affected.) While the shared Vulkan instance is created, a Vulkan layer or driver can create a DXGI factory on the same thread: the NVIDIA present layer does it from vkEnumeratePhysicalDevices, and Intel's Vulkan driver loads IntelControlLib.dll during vkCreateInstance, which does it when an Intel integrated GPU is enabled. The game folder's dxgi.dll forwards that call to this module, whose DXGI factory then waited forever for the instance it was part of. Such a call now goes to the system dxgi.dll, and the log says so once.
- Options: none.
- Commits: the commit of branch `fix/20261219-dxgi-reentry`.

### Multicore scaling for CPU worker pools and particle emitter spawn prep (opt-in)
The processor count the runtime sizes its worker pools from now counts the logical processors of all Windows processor groups (`GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)`), instead of only the group the process started in, and the worker pools clamp it to 255 so 256 or more threads cannot wrap to 0. `rtx.numGeometryProcessingThreads = 0` picks the D3D9 geometry worker count from the processor count (one worker per three logical processors, at least 2, at most 4, since each worker busy-waits, where 0 used to mean 1 worker), and `rtx.particles.parallelSpawnContextPrep` prepares emitter spawn data on several threads in frames with 256 or more spawning emitters. The ray-tracing pipeline finalizer keeps `cores / 4` workers (now capped at 16) until a larger pool is measured, and `fast::parallel_memcpy` copies one contiguous stripe of chunks per task (at most one per logical processor, up to 32) instead of leaving the split to PPL's default partitioner.
- Options: added `rtx.particles.parallelSpawnContextPrep` (default off); `rtx.numGeometryProcessingThreads` gains the value 0 for an automatic count (default stays 2). Both are preset-independent: the best thread count depends on the CPU, not on the quality preset.
- Measured: not measured yet. By default the geometry pool keeps 2 workers and spawn prep stays on one thread until a before/after measurement shows a gain.
- Commits: the commits of PR #119 (branch `pr/119-murray`).

## 2026-12-14

### Fix: lamp-lit surfaces boil in performance mode
Performance mode's reduced direct light no longer turns off RTXDI's initial visibility ray. With only 2 initial candidates and 1 spatial sample, a lamp hidden behind a wall or inside its shade won the pick on its unshadowed weight, the shadow ray then left the pixel dark, and walls and tables lit by lamps boiled on the Medium and Low presets. It still lowers the sample counts and the bias correction.
- Options: none (`rtx.ptPerformance.reducedDirectLight` keeps its default; its description changed).
- Measured: New Vegas Prospector Saloon, standing still, 1080p at render scale 0.75, Ray Reconstruction, RTX 5080: mean frame-to-frame change of the shown image 0.95 → 0.64 (0.60 with performance mode off); frame rate 131.7 fps both ways (3 alternating 8 s windows each).
- Commits: the commit of branch `fix/20261214-reduced-direct-light-visibility`.
- Docs: [PtPerformance.md](../documentation/PtPerformance.md)

## 2026-12-11

### Fix: no picture after turning on DLSS frame generation
A presenter that recreates its own swap chain (a resize, a lost swap chain, or the DLSS frame generation presenter matching its image count to the frame multiplier) now passes the current swap chain as `oldSwapchain` instead of destroying it first. On a tester's RTX 5070 Ti, a window whose swap chain had been destroyed after showing frames stayed in use for the rest of the session: every later create failed with `VK_ERROR_NATIVE_WINDOW_IN_USE_KHR` and the game showed no picture. The presenter switch from the 2026-12-10 fix already retired the old swap chain this way, and that create succeeded on the same machine.
- Options: none.
- Commits: the commits of branch `fix/20261211-recreate-retires-swapchain`.

### Crash fix: the texture list of the Remix menu is locked
The list of game textures that the Remix menu shows had no lock, so a texture added on one thread while another thread released one or the menu read the list could crash the runtime. It happened in New Vegas while a save loaded, when the plugin imported textures through the Remix API. Every read and change of the list now takes one lock.
- Commits: the commit that adds this entry.

## 2026-12-13

### MathLib matrices are copied, not cast
The camera, the sky rules, the terrain baker and the light debug view passed `Matrix4` values to MathLib by casting them to `float4x4`. `float4x4` is 16-byte aligned and `Matrix4` is not, and clang loads `float4x4` with aligned SSE moves, so the clang-cl build crashed in the light anti-culling frustum on the first world frame in New Vegas. They now go through `toFloat4x4` and `toMatrix4` in `rtx_matrix_helpers.h`, which copy the matrix. MSVC builds were not affected.
- Commits: the commit that adds this entry.

### Fix: SHaRC cells in view of the camera keep the light of emissive surfaces
The SHaRC update also fills the cell of the surface the camera sees. Light its bounce found on an emissive surface counted only in part, because the NEE cache adds the rest on screen, but that rest never reached the cell. Such cells were too dark near emissive surfaces, and a cell's brightness depended on whether the camera saw it. The bounce now counts in full there.
- Options: none. Only with `rtx.sharc.updatePrimaryVertex` (on by default) and the NEE cache on. `rtx.sharc.maxDepositRatio` still limits single samples, so cells lit mainly by a very small emitter stay darker than they should be.
- Commits: this commit.
- Docs: [SharcRadianceCache.md](../documentation/SharcRadianceCache.md)

### Fix: emissive surfaces seen in or through glass keep all of their light
Light that a bounce ray finds on an emissive surface is shared with the NEE cache, which samples the same surface directly, so each side adds only its part. The bounce's part was also reduced where the NEE cache takes no sample: on the second surface of a glass or mirror pixel, behind glass or a cutout that the camera looks through, in reflections on glass that a bounce ray hits, and in the picture of a raytraced render target. Most of the light of small emitters was missing there. It now counts in full. A ray that goes on through glass or a cutout after a bounce is still shared with the sample of the surface it came from, because that sample's shadow ray goes through them too.
- With `rtx.neeCache.enableModeAfterFirstBounce` at its default (specular only), light from emissive surfaces behind glass reached diffuse surfaces nearly twice. Part of the excess is gone, so such spots can be darker.
- NRC training no longer adds the NEE cache sample of a pixel's first surface to a path that starts on its second one.
- Options: none. Only with `rtx.neeCache.enable`. Small emitters that only bounce rays find are brighter and noisier.
- Commits: the commits of branch `fix/20261213-pathtracer-foundations`.

### Fix: bounce light on surfaces seen in or through glass and water
A glass or water pixel picks at random between the surface it reflects and the surface behind it, and that surface then picks its diffuse or specular bounce. Both picks used the same random number, so on the reflected surface the diffuse bounce was too dark and the specular one too bright, and the surface behind lost specular bounces. The pick between the two surfaces, and between a raytraced render target's screen and its picture, now has its own random numbers.
- Options: none. Visible mostly with the first bounce lobe dithering off (`rtx.enableFirstBounceLobeProbabilityDithering`), which the DLSS Ray Reconstruction preset and sparse rendering do.
- Commits: this commit.

### Bridge: GetUIState answers, and the client reports its CPU copies
`GetUIState` through the 32-bit bridge says whether a Remix menu is open instead of always saying none. The client exports `BridgeClient_GetMemoryStats`, the size and number of its CPU copies of surfaces and buffers, for hosts that watch the address space of a 32-bit game.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Bridge: GPU instancing, albedo tints, geometry refreshes and mesh asset keys
The 32-bit bridge forwards `remixapi_InstanceInfoGpuInstancingEXT`, `remixapi_MaterialInfoOpaqueAlbedoTintEXT`, `remixapi_MeshInfoRefreshGeometryEXT` and the `remixapi_AssetKeyEXT` of a mesh. They were dropped before, so a 32-bit host could not instance on the GPU, tint a shared texture, morph a mesh in place or name its meshes for replacements.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Remix API 1.13: D3D9 textures sampled in place; batched meshes and VRAM stats through the bridge
- `ImportD3D9TextureVNext` takes three more flags: sample the game's own image instead of a copy, read it as sRGB, and read alpha as 1. A host that will not rewrite a texture saves its second copy in VRAM.
- The 32-bit bridge forwards `CreateMeshBatched` and `GetVramStats`.
- The bridge client gives a mesh hash that is still live its existing handle, so refreshing a mesh no longer adds a handle on the server each time. It refuses skinning arrays that are too short instead of reading past them.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Bridge: 32-bit games can show their own settings in the developer menu
The host-settings calls now reach the runtime through the 32-bit bridge, so a 32-bit plugin's options get live controls in the developer menu. Checking for changes costs no wait in a frame where nothing changed. From New Vegas RTX.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Bridge: 32-bit games can keep instances on the runtime side
The retained-instance calls now reach the runtime through the 32-bit bridge. A 32-bit plugin registers an instance once and sends one draw call per frame for all of them, instead of one message per object per frame. From New Vegas RTX.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Bridge: 32-bit games can set the camera through the Remix API
`SetupCamera` and `SetCameraMediumMaterial` now reach the runtime through the 32-bit bridge, where both were missing. A 32-bit plugin can send its own camera, with camera cuts and origin shifts, and say what the camera is inside, such as water. From New Vegas RTX.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Hide texture repetition on ground, rock and walls (hex tiling)
Textures tagged "Hide Texture Repetition" are shown as random patches that fade into each other, so a texture that repeats many times no longer shows a grid. Light bounces read one patch picked at random; directly visible surfaces and mirrors mix the patches, so the denoiser guides stay free of noise. Not for bricks, planks or tiles. Works on opaque surfaces only and leaves opacity alone. Baked terrain is excluded.
- Options: added `rtx.hexTilingTextures` (empty, so nothing changes), `rtx.hexTiling.enable` (default on: the tag is the opt-in, and this is the switch to compare with), `rtx.hexTiling.cellSize` (0.5), `rtx.hexTiling.blendSharpness` (16), `rtx.hexTiling.heightInfluence` (32: the height map, where there is one, decides which patch shows at a border, so stones mostly stay whole), `rtx.hexTiling.enableRotation` (off), `rtx.hexTiling.blendPrimarySurfaces` (on). Not set by the graphics presets: the extra texture reads happen only near the patch borders of tagged surfaces, and the low presets need the noise-free guides most.
- API: 1.13.0 adds `REMIXAPI_INSTANCE_CATEGORY_BIT_HEX_TILING`. USD category `remix_category:hex_tiling`.
- Measured: offline only. SPIR-V of 16 variants: G-buffer +1.9 to 2.3% (19 to 20 KB), indirect integration +0.4 to 0.5% (6 KB), NEE integration +1.6%, NEE cache update +3.0% (5 KB), direct integration, ray generation and raster first hit unchanged. No GPU record or payload grows. Frame time and pipeline compile time are not measured yet.
- Commits: this commit.
- Docs: [HexTiling.md](../documentation/HexTiling.md), [RtxOptions.md](../RtxOptions.md), [RemixApi.md](RemixApi.md)
### Fix: a failed texture read no longer shows uninitialized memory
When a mip could not be read from disk, the texture manager still swapped in a new image with nothing copied into it. The texture now keeps the mips it has and asks again later, and the log names up to 64 such files instead of one. From New Vegas RTX 1.2.0.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: turning replacements off no longer leaves replacement instances on API draws
When a mesh replacement went away, an external draw kept the replacement's prim slots. With a different number of submeshes, instances had no slot and were never collected, so the game slowed down over time. External draws now start over when the replacement is gone or the submesh count changed. From New Vegas RTX 1.2.0; the other direction was already handled.
- Options: none.
- Commits: the commit that adds this entry.

### VRAM: game textures leave the texture cache when the game releases them, and an allocation trace
The texture cache let go of a game texture only at a scene clear, and dev keeps the scene through camera cuts, so every render target or texture a ray traced D3D9 draw had sampled stayed in VRAM for the whole session (in New Vegas about 16 MiB per pause-menu opening at 2560x1600, and about 9 GB over an hour in one tester's log). When the game releases a D3D9 texture, its cache entry is now freed a few frames later, once no instance's material uses it, and resource slots that still hold its views let go of them. Host imports are left to `remixapi_DestroyTexture`. From New Vegas RTX.

`rtx.debug.allocationTrace` logs `[AllocTrace]` lines: the creation, release and freeing of the game's render targets, depth stencils and textures of at least 8 MiB, changes of the back buffers and of the screen-sized render targets, and at intervals a summary of the live game images grouped by shape. For each image still alive after the game released it, the summary lists what in Remix references it (texture cache, draw-call cache, retained scene, context bindings, bindless tables, pending releases, host imports), and one `held by` line sums them per holder. A `[MeshMem]` line next to `[AccelMem]` lists the Remix API meshes and their buffers, the BLAS entries of the draw-call cache and the retained scene, and the allocator's used bytes per category.
- Options: added `rtx.debug.allocationTrace` (default off) and `rtx.debug.allocationTraceSummarySeconds` (10), under Rendering, VRAM Budget, Allocation Trace. Preset-independent: diagnostics. The cache release has no option: it is a memory lifetime fix.
- Commits: the commit that adds this entry.

### Legacy specular level and Fresnel for API materials
With `rtx.legacyMaterial.applyToApiMaterials`, materials a host creates through the Remix API (and replacement materials) use `rtx.legacyMaterial.specularLevel` and `rtx.legacyMaterial.fresnelGrazing` too, so a game that sends some draws through D3D9 and converts others to API materials gets one look for both. From New Vegas RTX. Off by default, so other games are unchanged.
- Options: added `rtx.legacyMaterial.applyToApiMaterials` (default off). Preset-independent: a look setting, not a quality trade.
- Commits: the commit that adds this entry.

### Fix: haze and clouds no longer jump when the ground height is measured late
With Ground Level: Auto the first measurement can take seconds, for example when a level starts in a cave. Until then the v3 haze ignored a configured Ground Level, and everything else stood at height 0 when none was set, so the haze popped in when the measurement came. A configured level now counts for the v3 haze too, the ground under the camera stands in when none is set, and a late first measurement fades in over 2 seconds.
- Options: none. `rtx.atmosphere.groundLevelWorldUnits` at 0 now starts Auto from the ground under the camera instead of height 0.
- Commits: this commit; NUMOS `fix/20261213-ground-start` (unit test `testGroundStandIn`).
- Docs: NUMOS `docs/DESIGN.md`, "Ground level"

### Haze v3: a clear zone around the camera
Haze Near Clear Zone fades the v3 fog and haze in from nothing at the camera to full density at a chosen distance, so the surroundings stay readable in thick fog. Fog Near Clear Zone only ever applied to the legacy haze and cloud layer 2; its description now says so.
- Options: added `rtx.atmosphere.hazeNearFadeMeters` (default 0, off).
- Commits: this commit (and the NUMOS submodule).
- Docs: NUMOS `docs/DESIGN.md`, "Haze Near Clear Zone", [RtxOptions.md](../RtxOptions.md)

### Fix: the gaps in rolling fog keep their shape as the camera moves
The wisps' fine octaves were faded out by distance before the noise was cut into wisps and gaps, so the gaps' borders moved as one walked toward them. The shape is now the same from every distance and only softens and fades.
- Options: none.
- Commits: this commit (NUMOS submodule).
- Docs: NUMOS `docs/DESIGN.md`, "Rolling fog"

### Fix: fog dims the sun on surfaces
The sun's and moon's direct light on surfaces took the clouds' shadow but not the haze v3 fog's, so a wet road glittered in the sun through fog the sun could not be seen through. It is now multiplied by the fog's transmittance toward the light; the light the fog scatters already reached surfaces through the sky rays.
- Options: none; only with `rtx.atmosphere.hazeMode` 1 or 2.
- Commits: this commit (and the NUMOS submodule).

### Fix: rolling fog no longer turns to noise while the camera moves
A haze v3 froxel is about four times deeper than it is wide, but its rolling fog was one sample at its middle, so walking made each slice catch or miss the small wisps by chance. The fog is now averaged over the slice's depth (up to 6 samples) and band-limited to what those samples resolve.
- Options: none.
- Commits: this commit (NUMOS submodule).
- Docs: NUMOS `docs/DESIGN.md`, "Rolling fog"

### Fix: no red, green and blue flicker on walls in rolling fog
Where a gap in the rolling fog cleared, the haze v3 lookup divided by an optical depth that was only rounding, in one color channel before the others, and drew one-frame single-color blobs up to several times the fog's brightness. The ratio is now bounded and all channels fall back together.
- Options: none.
- Commits: this commit (NUMOS submodule).
- Docs: NUMOS `docs/aerial-perspective-v2.md`, "Near-half rule"

### Haze v3: trees, cliffs and roofs shadow the sun in the haze
Under the v3 haze (`rtx.atmosphere.hazeMode` 1 or 2) the near-field haze was lit by the sun as if nothing in the scene blocked it. The sun shadow volume in v3's plan was never written, and v3 turns off Remix's volumetrics, which had the scene's shadows. So a low sun behind trees, palms or a cliff lit the air in front of them like open air: a flat orange sun glow lay over shadowed foliage and tree trunks, and there were no light shafts, where Legacy shows them. With Scene Shadows (`rtx.atmosphere.aerialPerspectiveSceneShadow`, already on by default, "Sun Shafts" in the user menu) v3 now traces the sun's visibility per froxel with Legacy's froxel lighting pass, sun only, and the v3 lit medium multiplies the sun's light (the beam and the light the fog diffuses from it) by it. Sky light and lamp glow are unchanged. Open, sunlit air is unchanged, and with Scene Shadows off v3 is unchanged. Legacy is unchanged.
- Options: none added. `rtx.atmosphere.aerialPerspectiveSceneShadow` now also applies to the v3 haze (sun only); turn it off to get the old unshadowed v3 look.
- Cost: v3 with Scene Shadows now runs Legacy's AP tile depth and froxel lighting passes (one sun ray per froxel per frame, no sky or lamp rays), about what Legacy's Sun Shafts already cost. The `composite_sky_provider` shader is unchanged; the NUMOS lit medium pass adds one texture read.
- Commits: NUMOS bump to the fix commit on numos-sky `main`, and this branch's commit.
- Docs: NUMOS `docs/aerial-perspective-v2.md` (Haze v3 paragraph), [RtxOptions.md](../RtxOptions.md)

### Haze v3: no sun glow over far hills and mountains
The fix above shadowed the sun in the haze out to the near field's range (`rtx.atmosphere.aerialPerspectiveFroxelRangeMeters`, 1 km by default). Past it, a low sun behind a hill or mountain more than a kilometer away still lit the haze in front of its shaded face as open air, and v3's strong forward scattering drew that as a bright glow over the mountain. Legacy is also unshadowed there (Shadow Beyond Froxel Range is off by default), but it caps that forward scattering, which hides the glow. With Scene Shadows on, v3 now also traces the sun's visibility past the near field: a few sun rays per screen tile, out to 32 times the range, in front of the tile's farthest surface. The composite takes the sun's light out of the distant haze and air in front of a surface wherever the scene hides the sun. Sky, clouds and open sunlit views are unchanged, bit for bit.
- Options: none added. `rtx.atmosphere.aerialPerspectiveSceneShadow` covers it; off gives the old look.
- Cost: one new NUMOS pass, `haze_v3_far_sun`: one thread per froxel column, up to 16 sun rays each (none for a column whose surfaces lie within the range). The composite reads up to nine more texels per pixel past the range.
- Commits: NUMOS bump to the far-sun commit on numos-sky `main`, and this branch's commit.
- Docs: NUMOS `docs/aerial-perspective-v2.md` (Haze v3 paragraph), [RtxOptions.md](../RtxOptions.md)

### Haze v3: walls and furniture shadow the lamps in the haze
Under the v3 haze (`rtx.atmosphere.hazeMode` 1 or 2) lamps, fires and other local lights lit the haze as if nothing in the scene blocked them: a lamp behind a wall lit the haze on the other side, and light through a doorway cast no shaft, where Legacy shows the shadow. With Local Light Shadows (`rtx.atmosphere.aerialPerspectiveLocalLightShadows`, already on by default) v3 now traces the lamps' visibility per froxel with Legacy's froxel lighting pass (one shadow ray per froxel toward a lamp of its cluster, as Legacy does) and multiplies both the haze's lamp light and the glow around each lamp by it. The sun path from the two fixes above is unchanged. Without lamps in view, with the option off, or without ray-traced scene geometry, v3 is unchanged. Legacy is unchanged.
- Options: none added. `rtx.atmosphere.aerialPerspectiveLocalLightShadows` now also applies to the v3 haze; turn it off to get the old unshadowed lamps.
- Cost: while lamps are in view, Legacy's froxel lighting pass also picks a lamp and traces one shadow ray per froxel the lamps reach (and runs with Scene Shadows off too), and Legacy's lamp visibility filter runs. Offline on an RTX 5080 (64x32x96 froxels, one lamp per cluster): v3 lit medium +0.0006 ms, the lamp pick in the lighting pass +0.002 ms; the shadow ray itself was not measured offline, about the cost of the sun ray Sun Shafts already traces. The glow reads one more texel per lamp per pixel.
- Compile time (RTX 5080, cold, median of 5): `composite_sky_provider` 18.92 -> 18.95 s, `composite_sky_provider_haze_check` 32.31 -> 30.86 s, `haze_v3_lit_medium` 0.34 -> 0.35 s, all NUMOS passes 25.41 -> 24.59 s.
- Commits: NUMOS bump to the local-shadows commit on numos-sky `main`, and this branch's commit.
- Docs: NUMOS `docs/aerial-perspective-v2.md` (Haze v3 paragraph), [RtxOptions.md](../RtxOptions.md), [Sky and weather](../wiki/players/sky-and-weather.md)

### Haze v3: daylight indoors as measured, no fog through thin walls, the game's fog in the haze
The v3 haze (`rtx.atmosphere.hazeMode` 1 or 2) lit the air of rooms, caves and street canyons with the whole open sky, blurred the sky and lamp shadowing across walls (fog showing through thin geometry between a lit and an unlit space), and took the sun and sky out of every interior cell even though games show the sky through interior windows. With Sun Shafts (`rtx.atmosphere.aerialPerspectiveSceneShadow`) v3 now traces how much sky each froxel sees and lights its fog by it, the froxel shadow filter skips neighbours behind a nearer surface, and `__sky.interior` only switches to the indoor fog: sun and sky still come in through windows and doors as measured. The new optional game value `__sky.sealed` takes them out for a space the plugin knows is closed; with Sun Shafts off or no scene to trace, interiors keep the old answer. PSR reflections light their fog with the sun and sky visibility at the reflecting surface. `rtx.numos.gameFogInHaze` adds the game's fixed-function fog to the v3 haze (the denser of the haze's fog and the game's), which v3 otherwise drops along with Remix's volumetrics and depth fog.
- Options: added `rtx.numos.gameFogInHaze` (default off), added `rtx.atmosphere.aerialPerspectiveEdgeAwareFilter` (NUMOS, default on: it fixes a leak and costs nothing measurable). Preset-independent. `rtx.atmosphere.aerialPerspectiveSceneShadow` now also measures the sky under v3.
- Cost (estimates where marked): the sky ray on alternate frames next to the sun ray, about +0.5 ray per froxel per frame plus 4 for each fresh froxel (estimate, not measured offline: the harness has no ray tracing). Offline on an RTX 5080 (64x32x96 froxels): v3 lit medium 0.0407 -> 0.0418 ms, froxel filter 0.022 ms.
- Compile time (RTX 5080, cold, median of 5, against the lamp-shadow commit): `composite_sky_provider` 15.13 -> 12.82 s, `composite_sky_provider_haze_check` 26.36 -> 27.22 s, `haze_v3_lit_medium` 0.34 -> 0.35 s, all NUMOS passes 16.93 -> 17.00 s. No budget breach. The NUMOS header change also rebuilds the sky-provider path tracing pipelines by a few instructions each; measured on the int build only: the `integrate_direct` ray-query variants, already 32-38 s at base, change by -1.0 to +5.2 s (+14 % at most).
- Offline checks: sky visibility 1 and the sky trace off are bit-identical to the base lit medium; sky visibility 0 removes the sky term exactly; the thin-wall filter case keeps the dark room at 0 behind the wall (the old filter leaked 11 % into it).
- Commits: NUMOS bump to numos-sky `main`, and this branch's commits.
- Docs: NUMOS `docs/aerial-perspective-v2.md`, [RemixSkyAPI.md](RemixSkyAPI.md) "Interiors", [RtxOptions.md](../RtxOptions.md), [Sky and weather](../wiki/players/sky-and-weather.md)

### Log: Vulkan instance creation names the offered layers and its duration
The log now lists the Vulkan layers the loader offers just before `vkCreateInstance`, and how long the call took after it. A tester's game hung at startup inside `vkCreateInstance` and the log ended at "Enabled Layer Names:", with no word on which overlay or driver was being loaded.
- Options: none.
- Commits: the commits of branch `fix/20261211-instance-create-log`.

### World-space capture: objects placed by a shared camera constant no longer lag the camera
A draw whose shared camera constant (object times camera) was divided by the frame camera used the previous frame's camera when it came before the first camera draw of a frame. While the camera moved, such objects lagged behind the rest of the scene and changed identity every frame, so they flickered. When the shader also has the `objectToWorldConstant` named in `substituteConstants` as a full affine transform, the draw now takes its own camera from the two matrices and its exact placement from the game. Other shared-camera draws wait for this frame's camera while the camera moves, as view-space draws do.
- Options: none (applies with `rtx.worldSpaceCapture.sharedCameraConstants`, `substituteConstants` and `objectToWorldConstant` set).
- Commits: the commits of branch `feat/20261210-wsc-output-identity`.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)

### World-space capture: UI drawn with per-window vectors is recognized as UI
`rtx.worldSpaceCapture.autoCategories` marked a draw as UI only by its matrix (orthographic, or perspective without a depth test). Some games place UI with vectors instead, such as one transform per window in a constant array read with relative addressing, so their UI was ray traced out of sight. A textured draw without a depth test whose vertex shader's constant table names no matrix is now UI too. Shaders without a constant table behave as before.
- Options: none (extends `rtx.worldSpaceCapture.autoCategories`).
- Commits: the commits of branch `feat/20261210-wsc-output-identity`.

### World-space capture: re-capture only when constants that reach the captured outputs change
Vertex shaders often read constants that feed only outputs the capture does not keep, such as fog, shadow-map coordinates or view-dependent lighting, and each change of one replayed the capture although the geometry was the same. With the new option, each vertex shader is read once to find the float constants that can reach position, the captured texture coordinate, normal and color, and only those decide whether a capture is replayed. The geometry hash and the frontend's draw identity take the same registers, so a skipped capture keeps its object when only a left-out constant changes. Otherwise the object was dropped every other frame and blinked. Shaders the reader does not understand keep hashing every constant. `rtx.d3d9v2.log` reports skipped captures and the ones the scene could not keep. In a still The Sims 3 living room (headless, 1024x768), turning it on skipped 183 of 194 captured draws per frame, cut in-place geometry rebuilds from about 44,000 to 5,900 per 600 frames, and took 600 frames from 2.6 s to 1.9 s.
- Options: added `rtx.worldSpaceCapture.hashCapturedConstantsOnly` (default off). Preset-independent: it changes which draws are re-captured, not image quality.
- Commits: the commits of branch `feat/20261210-wsc-output-identity`.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md#constants-that-reach-the-captured-outputs)

### Texture streaming: less CPU time per frame, and the budget counts the mips that are really loaded
The streaming pass no longer calls `requestMips` and `scheduleTextureLoad` for textures whose request is unchanged and already queued or uploaded, which is most of them on most frames. Textures keep their asset's mip limits, so the per-frame mip checks do not read the asset, and the low-memory option is read once per pass instead of once per texture. The sampler feedback readback buffer is host-cached, since the CPU copies it out every frame. The budget now sizes the mips the loader actually uploads: at least the asset's minimum mip tail, and with `rtx.lowMemoryGpu` the smallest mips instead of a range shifted by one. Ported from upstream `a3d5ced12ba`; we already sorted by precomputed weights and cached the mip sizes.
- Options: none.
- Commits: the commits of branch `port/20261210-texture-budget`.

### Fix: two use-after-free cases in the scene and BLAS lifetimes
Turning the view model on or off cleared the scene at once, while the GPU could still be rendering the earlier frames with resources no command list keeps alive, such as the bindless textures. The option now only requests the clear, which runs right after the option update with a flush and a wait for the GPU, before the next frame. A geometry entry that ages out of the cache now hands its dynamic BLAS and its micromaps to the current command list: with `rtx.trackDynamicBlasOnChange` off, no command list after the entry's last frame held them, while the next frame could still trace that frame's TLAS. This covers both the D3D9 draw call cache and the Remix API's retained geometry (freed after `rtx.numFramesToKeepGeometryData` unused frames, or at the frame after a scene clear). Port of upstream `715255f3170`; its other part, tracking the pooled BLASes on frames without instances, comes with the change that clears the acceleration structures on those frames (branch `port/20261210-bucket-cache-v2`).
- Options: none.
- Commits: the commits of branch `port/20261210-vram-use-after-free`.

### Less CPU time per draw: draw call cache index, game light conversions once per frame
A draw that matched a cached BLAS entry exactly before now finds it through a hash index instead of walking its geometry bucket, and the bucket walk itself stops at the bucket's end instead of collecting the whole `equal_range` first. D3D9 games set the same fixed-function lights again for every model draw; each distinct light is now converted, and its replacement looked up, once per frame, and a replaced light already applied this frame is not applied again. Ported from upstream `da24666752a`. Its other two parts were already covered here: the legacy material defaults are cached and rebuilt only when an option they read changes, and the opacity micromap request statistics are advanced incrementally (`rtx.ommIncrementalBookkeeping`).
- Options: none.
- Commits: the commits of branch `port/20261210-cpu-lookups`.

### Fix: opacity micromap overflows, refits with micromaps, and draws without geometry
Several crash causes under VRAM pressure and on unusual input. A per-geometry (dynamic) BLAS that has an opacity micromap bound before or after a refit is now fully built instead, because refitting a BLAS with micromaps caused sporadic device loss; animated alpha-tested meshes with micromaps therefore build instead of refitting. A micromap's subdivision level is lowered (with a one-time warning) until its micro-triangle count fits in 32 bits, which also keeps its per-triangle data offsets and its micromap buffer size within 32 bits; the triangle array and index buffer sizes are computed in 64 bits. Very large meshes no longer overflow them. A draw without positions or vertices is checked before it changes its cached geometry, is dropped with an error instead of reaching ray tracing, and a cache entry created for it is removed again. Terrain baking skips a material whose albedo texture has no image yet. Port of part of upstream `1b1c24bf787`. Not taken: upstream's BLAS-to-micromap pins and their cache bookkeeping, which `rtx.ommHoldBoundMicromaps` and `rtx.mergedBlasNoRefitOfOmmBlas` already cover in our accel manager, and its dynamic BLAS tracking in the unchanged-scene path, which `rtx.trackDynamicBlasOnChange` covers.
- Options: none.
- Commits: the commits of branch `port/20261210-omm-geometry-guards`.

### Scene clears release the instance, surface and TLAS buffers
A scene clear (level change, mod reload, view model toggle) kept the Vulkan instance buffer, the surface buffer and all TLASes at their largest size, so their VRAM stayed in use after the scene was gone. A clear now releases them and the next frame with a scene allocates them again at the size it needs. Context slots that still bind them are unbound, at once when the clear has a context and at the end of the frame otherwise. Frames skip ray tracing while there is no opaque TLAS, which also covers scenes whose surfaces all have a zero instance mask. The previous-frame scene is not available after a clear, and the TLAS refit and unchanged-build state is reset with the TLASes. Also from the same change: the intersection BLAS allocates its scratch buffer before its barrier uses it, frames that build BLASes or micromaps without TLAS instances release the build scratch, GPU point-instancer batches get an instance buffer without CPU instances, and the micromap bake no longer binds the surface buffer, which it does not read. Port of upstream `ed6755759df`.
- Options: none.
- Commits: the commits of branch `port/20261210-free-scene-buffers-on-clear`.

### Option: keep recently changed geometry out of static merged BLASes
A merged BLAS is rebuilt whenever any of its geometry changes. `rtx.splitBlasBucketsByVolatility` keeps geometry refit this frame apart from static geometry, but geometry that changes only every few frames went back into the static buckets on its quiet frames, so each change rebuilt a static bucket and its clutter. With the new option, geometry whose vertex data changed within the last N frames stays in the volatile buckets; a volatile bucket folds back into its static cluster no sooner than N frames after its last build (and only while `rtx.accel.clusterYoungFrames` is above 0), and the fold schedule waits the same N frames, so the full-skip fast path stays on in a static scene meanwhile. The first upload of new geometry does not count (the young-instance clusters already keep new geometry apart). Adapted from upstream `d5e548ac0e0` (`rtx.mergedBlas.separateChangingFrames`, default 30 there), on top of our volatility split rather than as a new bucket key. Not measured yet: needs a scene with geometry that deforms on some frames and not others.
- Options: added `rtx.accel.volatileGeometryFrames` (default 0 = off). Not set by the graphics presets: it changes BLAS build cost, not image quality.
- Commits: the commits of branch `port/20261210-changing-blas`.

### Fix: broken D3D9 draws and API meshes are no longer read past their data
A D3D9 draw whose index range reaches past its index buffer, whose first vertex does not fit in 32 bits, or whose vertex count no bound vertex stream limits is now rasterized without ray tracing it, instead of having its indices or vertices read past their buffers or sizing copies by a corrupt index. These are counted as `indexRange` and `vertexRange` in the `[SceneInput]` log line. `CreateMesh` and `CreateMeshBatched` skip, and count as `data`, a surface with a vertex or index count of `UINT32_MAX` or more and a skinned surface with more than 256 bones per vertex. Unlike upstream, an unindexed surface whose vertex count is not a multiple of 3 is still built: its one or two vertices past the last whole triangle are part of no triangle, as before, and the runtime logs one warning per mesh handle naming the mesh. Port of part of upstream `1b1c24bf787`.
- Options: none.
- Commits: the commits of branch `port/20261210-d3d9-api-invalid-input`.
- Docs: [frontend-conformance.md](frontend-conformance.md)

### Fix: upscalers, NRC and frame generation fall back instead of crashing when they fail
Under VRAM pressure or a failing NGX call, several features crashed the game instead of stepping aside. DLSS and DLSS Ray Reconstruction now switch upscaler when their NGX context cannot be created, in the same order as for an unsupported DLSS: FSR, then XeSS, then TAA-U, whichever works (upstream goes straight to TAA-U). They use the display size as render size when NGX cannot report one. NRC switches to SHaRC (or ReSTIR GI where SHaRC is not supported) when its context fails, instead of importance sampling. These fallbacks, the existing one for a DLSS the device does not support, and SHaRC's fallback to ReSTIR GI when its cache cannot be allocated are written to the quality preset layer, which is never saved, instead of the user settings: a short failure such as a VRAM spike no longer turns DLSS or NRC off for good when the user saves the settings later. A fallback lasts until the next start, or until the user changes the DLSS preset in the user menu, which applies that preset's upscaler again; with the DLSS preset on Custom, picking an upscaler there replaces it too. The indirect mode is only in the developer menu, where the fallback blocks an edit like any quality preset value. When the graphics preset switches to Custom, which also happens when the user changes any preset-controlled setting in the user menu, the quality layer's values move into the user settings but fallbacks are dropped, so they are never saved and the failed feature is tried again. The user menu now applies the DLSS preset only when it changes, not on every frame while the menu is open, which wrote DLSS over its fallback so a DLSS that could not start failed every frame. DLSS frame generation turns itself off when a GPU submission fails, with the reason shown where frame generation's status is. NGX feature contexts are only handed out with valid parameters, and NRD and XeSS wait for the GPU to finish before they destroy objects it may still use. A failed Vulkan call or check no longer stops at a breakpoint without a debugger attached, so the error is thrown and handled. Port of part of upstream `1b1c24bf787`.
- Options: none added; the descriptions of `rtx.integrateIndirectMode` (NRC falls back to SHARC) and `rtx.upscalerType` (the fallback order) changed.
- Commits: the commits of branch `port/20261210-upscaler-failure-fallbacks`.

### Fix: point instancer motion vectors on unchanged frames, and a surface buffer barrier
On a frame where the scene had not changed, the point instancer batches of the last rebuild were reused with that frame's previous transform, so the instances the GPU culling pass writes got motion vectors from an old frame while the first instance had the current ones. The batches now take the previous transform from their surface every frame. The surface buffer now declares the compute-shader reads and writes of the culling pass, so its barriers cover them. Ported from upstream `34d14756ebb`; its third change, accel writes in the TLAS build barrier, was already in our trunk.
- Options: none.
- Commits: the commits of branch `port/20261210-point-instancer-mv-barriers`.

### Fix: alpha-tested surfaces keep their subsurface scattering
Subsurface rays (the diffusion-profile disk probes, transmission and single scattering rays) never commit a candidate hit, so they missed every alpha-tested triangle. An alpha-tested subsurface surface lost its subsurface light, while direct lighting still dropped its diffuse lobe for it, so it came out too dark. The rays now treat every hit as opaque. Ported from upstream `a85ca176f64`.
- Options: none.
- Commits: the commits of branch `port/20261210-sss-alpha-tested-hits`.

### Fix: subsurface scattering on first-person view models
Diffusion-profile subsurface scattering did not work on view-model geometry such as first-person hands. Its subsurface rays only looked for opaque world geometry, but view-model instances carry their own instance mask, so every ray missed. The rays now also look for the shaded surface's view-model or player-model mask. View models are also shrunk around the camera by the view-model perspective correction, so their subsurface radius and the probe ray length are now shrunk by the same mean scale. Ported from upstream `fbde127dd16`.
- Options: none.
- Commits: the commits of branch `port/20261210-viewmodel-sss`.

### Eye reflectivity option
The eye surface's reflectivity at normal incidence was a fixed 0.04, the value of other non-metal materials. It is now the option `rtx.eye.baseReflectivity` with the same default, so eyes look the same unless it is changed; larger values make the eye's reflections brighter. The material's specular level still scales it. The control is in the developer menu under Eyes. Ported from upstream `2341b1cc0b4`.
- Options: added `rtx.eye.baseReflectivity` (default 0.04, today's value).
- Commits: the commits of branch `port/20261210-eye-reflectivity`.

### Free camera: screenshot keys and moved render origins
When a key of the free camera is also a screenshot key, only the screenshot happens, so the view does not jump while the picture is taken. The key list says so. Glides, camera paths and recordings keep their place when the game moves its render origin, also when Remix learns of the move after the frame's camera.
- Options: none.
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### Free camera: gamepad
A gamepad can move the free camera, its lens and its speed. It is read through XInput, whose library is only loaded once the option is on and the camera is moving. The game still gets the gamepad's input, too.
- Options: added `rtx.freeCam.useGamepad` (default off).
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### Free camera: framing, lenses and a clean picture
The camera window has guides for the thirds, the center, the safe area and the shape of the finished picture, buttons for common lenses, a dolly zoom that keeps the subject's size, and fields for the exact position, angles and field of view. One key hides everything that Remix draws over the picture, the DXVK HUD included, and brings it back. Guides are not in screenshots.
- Options: added `rtx.freeCam.guideThirds`, `guideCenter`, `guideSafeArea` and `guideFrameShape` (all default off) and `keyHideInterface` (H, which only acts while you move the free camera).
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### Free camera: camera paths
The camera window has a **Path** tab. A path moves the camera through keys that hold a time, a place, a view direction and a lens. Keys are added at the current view or come from a recording of your own movement, and a timeline plays, scrubs, selects and drags them. The camera passes every key on a smooth curve without overshooting, in a straight line, or with a cut, which restarts the temporal effects. A path can slow down at keys, move at one speed, and repeat without a jump. Changes can be undone. The path is drawn over the picture while you edit it, but not in screenshots. Paths are saved as `.campath` text files in the `CameraPaths` folder.
- Options: added `rtx.freeCam.keyPlayPath` (P), `keyAddPathKey` (N), `keyRecordPath` (M), `secondsBetweenKeys` (3 s) and `showPathInWorld` (default on, only while the camera window is open). The keys only act while you move the free camera.
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### Copy a screenshot to the clipboard
**Copy Screenshot to Clipboard** stands beside **Take Screenshot** in the graphics settings menu, in Dev Settings and in the camera window. It copies the image that the screenshot would save, at full output resolution and without Remix menus, and saves no file. With HDR output, the copy is the SDR version. The image is on the clipboard as PNG and as a bitmap. The camera window warns when a key of the free camera also does something else in Remix.
- Options: added `rtx.screenshot.copyHotkey` (no key by default). When one screenshot key combination contains the other, such as Ctrl + F12 and F12, only the longer one acts.
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### Free camera: saved positions
The camera window keeps named positions with their view direction and lens. The camera can jump or glide to each of them. They are stored in a `CameraPaths` folder next to the game's executable.
- Options: added `rtx.freeCam.glideSeconds` (1.5 s) and `rtx.freeCam.folder`.
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### Free camera: a window of its own
All controls of the free camera moved from the developer menu into a small window that can be moved and resized and keeps its place. Opening it hides the developer menu, and a button brings the menu back beside it. The keys move the camera while the window is open, and the right mouse button, held outside of the window, turns it. The developer menu keeps a button that opens the window and a sentence about the camera. While the menu is open, the right mouse button now turns the camera instead of the left one.
- Options: added `rtx.freeCam.keyToggleWindow` (Ctrl + Alt + C).
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### Free camera: smooth movement, lean, lens, and input that stays out of the game
The free camera now starts and stops softly, can lean or turn without limits, can follow the game camera's movement, and can glide back when it is turned off. The mouse wheel changes its speed. The mouse turns it without a held button, and the game gets no keyboard and mouse input meanwhile; the middle mouse button hands them to the game and back. Holding back input works through the bridge. Games that load Remix in their own process also need `rtx.holdGameInputInNativeHosts`, which the menu says. The camera has a field of view of its own and can be focused by hand. The first-person weapon is hidden while it is on. The game's own field of view still decides what anti-culling keeps. FSR frame generation now gets the view that is on the screen. It got the game camera's.
- Options: added `rtx.freeCam.keepHorizonLevel` (default on), `moveForwardLevel`, `movementSmoothing` (default 0.08 s), `turnSmoothing`, `followGameCamera`, `blendBackSeconds`, `hideViewModel` (default on), `holdGameInput` (default on), `keySwitchControls`, `keyMoveSlower`, `keyRollLeft`, `keyRollRight` and `keyLevelHorizon`. The ones that default on only act while the free camera is on. Key options can now name a mouse button, such as `MBUTTON`.
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### New free camera
The free camera turned in the frame of the game's camera, so the horizon rolled when the game's camera looked up or down, and it was dragged along whenever the game's camera moved. It is now a camera of its own in world space: it starts where the game's camera is with a level horizon, turns around the world's up direction, stops before it looks straight up or down, and stays where you leave it. Mouse turning is measured per pixel instead of per second, so it no longer depends on the frame rate. A click of the right mouse button no longer moves the camera back; a button and the Home key do that. Camera sequences that were recorded earlier play back as before. New sequences record the free view as the camera's own view.
- Options: added `rtx.freeCam.mouseSensitivity`, `rtx.freeCam.worldUp` and `rtx.freeCam.keyJumpToGameCamera`; removed `rtx.camera.freeCameraViewRelative` (a leftover line in a config is ignored). `rtx.camera.freeCameraPosition`, `freeCameraYaw` and `freeCameraPitch` now set where the free camera starts and no longer change while you fly.
- Commits: this commit.
- Docs: [FreeCamera.md](../documentation/FreeCamera.md)

### Fix: crash when opening dropdowns in the developer menu
Dropdowns built from a plain list, such as "Primaries" of the tone mapping, have no tooltip for their entries and read an uninitialized tooltip pointer, which crashed depending on what was left on the stack.
- Options: none.
- Commits: this commit.

### Fix: the sky tables are no longer rebuilt every frame
NUMOS keeps its transmittance, multiple scattering and sky view tables while a copy of the sky settings stays the same. The rolling fog's wind offset (Haze v3) was part of that copy and moves every frame, also with rolling fog off, so all three tables were rebuilt every frame and the interleaved cloud dome update was reset each time. The haze settings, which those tables do not read, are now left out of the comparison.
- Options: none.
- Measured: sky step 4.24 ms to 0.38 ms, GPU frame time 12.9 ms to 8.9 ms (one open-world scene from an API host, 1080p, RTX 5080, before and after runs on a branch with Haze v3 on).
- Commits: this commit; NUMOS 176a52c (unit test `testSkyLutsStayCached`).

## 2026-12-10

### SCCR wall projection of the normal map (opt-in)
Steep walls in SCCR relief (stone sides, brick edges, roots) stretch the top-down normal map, so they are lit like flat ground. With `rtx.displacement.wallProjection` a camera hit also reads the normal map from its two side views and blends the three by the relief normal (triplanar), on plain SCCR and shell pixels alike. Colour, roughness and metallic keep the top-down read.
- Options: added `rtx.displacement.wallProjection` (default 0, off; 3 = on; SCCR menu, Relief Look, "Wall Projection"). No graphics preset sets it; the Max SCCR quality level sets 3, and High, Medium or Low picked in the SCCR Quality combo set 0. Two more height reads and up to two more normal map reads per camera hit while on; no cost while off.
- Commits: the commits of branch `feat/20261210-sccr-creo-balanced`.
- Docs: [SccrDisplacement.md](../documentation/SccrDisplacement.md#the-march)

### SCCR shell tracing: opt-in carved outlines, flat skip, distortion limit and depth mode; the Max quality level
A round of look and cost work on shell tracing, all opt-in: nothing changes with shell tracing off or on, or under any graphics preset, unless the new Max quality level or one of the new options is chosen. A view ray that leaves the relief again through the mesh surface, or past an open mesh edge, can carry on into the scene, so outlines are carved. Two tests hand pixels to plain SCCR where it looks the same or better: the flat skip (an on-screen error bound, in pixels) and the distortion limit (triangles whose spreading shell directions would smear the texture). Views along the surface can get a larger step budget, which lets Max run at 32 shell steps. The shell's depth can follow `rtx.displacement.enableWorldUnitDepth` like plain SCCR, so switching the shell on does not change the relief depth.
- Options: added, each with a default that leaves shell tracing as it was: `rtx.displacement.shell.continueAtExits` (off), `rtx.displacement.shell.grazingMaxSteps` (0, off) and `grazingAngle` (20), `rtx.displacement.shell.flatSkipMaxErrorPixels` (0, off) with `flatSkipShadows` (on) and `flatSkipShellFrame` (on), `rtx.displacement.shell.distortionLimit` (0, off) and `distortionKeepAngle` (20), `rtx.displacement.shell.minDepthPixels` (1, the former fixed value), `rtx.displacement.shell.followWorldUnitDepth` (off). `rtx.displacement.shell.enable` stays off by default.
- Quality levels: High, Medium and Low and the graphics presets that set them are unchanged. Added the level Max to the SCCR Quality combo, the one switch for every opt-in SCCR option: shell tracing on at 32 steps with Medium's march budgets and the shell out to 3,500 units, `continueAtExits` on, `grazingMaxSteps` 128, `flatSkipMaxErrorPixels` 1, `distortionLimit` 1.2 (`distortionKeepAngle` 0), `minDepthPixels` 8, `followWorldUnitDepth` on, `rtx.displacement.coneMap.replacementTextures` on, soft self-shadows 3, soften steep edges and smooth wall faces on, the stable frame on and world-unit depth off. No graphics preset sets it, and while its options are all on the graphics presets leave the SCCR budgets alone, so it holds over a restart and a preset change.
- Behavior change (SCCR Quality combo only): High, Medium or Low picked in the combo now switch all of that off again. They put every new option back to its default and switch `rtx.displacement.shell.enable` and `rtx.displacement.enableStableFrame` off; before, a level picked there did not touch those two. The graphics presets still do not touch them. For shell tracing as it was, tick SCCR Shell Tracing after picking the level.
- Fix: a level picked in the SCCR Quality combo did nothing when a stronger option layer held the values (for example a host that set them through the API); the combo stayed on Custom. A level picked in the menu now removes those options' values from stronger layers first, as the option edit popup does.
- Menu: the SCCR block of the Displacement settings is split into collapsible sections (Shell Tracing, Shell Flat Skip and Distortion, Cone Maps, Relief Look, Depth, Advanced), with a control for every new option.
- Measured: in a terrain test scene with a scanned forest-floor material, handing relief smaller than 10 pixels to plain SCCR (`minDepthPixels` 10) saved 0.5 to 1.5 ms without a visible change. There is no in-run A/B of Max against the default shell march.
- Commits: the commits of branch `feat/20261210-sccr-creo-balanced`.
- Docs: [SccrDisplacement.md](../documentation/SccrDisplacement.md#quality-levels)

### SCCR: soft self-shadows and a distance fade (opt-in)
Two opt-in additions to plain SCCR. Soft self-shadows add a penumbra that widens with the occluder's distance and stays sharp at contact. The distance fade flattens relief once the parallax it can show is only a few camera pixels, which saves march time and shimmer far away.
- Options: added `rtx.displacement.shadowSoftness` (default 0, hard; degrees), `rtx.displacement.distanceFadeStartPixels` (default 0, off) and `rtx.displacement.distanceFadeEndPixels` (7). No graphics preset sets them; the Max SCCR quality level sets the softness to 3 and leaves the fade off.
- Commits: the commits of branch `feat/20261210-sccr-creo-balanced`.
- Docs: [SccrDisplacement.md](../documentation/SccrDisplacement.md#the-march)

### SCCR cone maps: softened steep edges, smoothed wall faces and cone maps for replacement textures (all opt-in)
Tall, steep edges in a height map stretch the texture into streaks down the relief's walls. Two opt-in edits change the height once, when its cone map is made, at no cost per frame: softening raises the ground next to such an edge into a ramp, and wall smoothing merges per-texel grooves down a wall into one face. The march, cones, shadows and shading all read the edited height. A third option gives replacement (streamed) height textures cone maps, which they did not get before. With all three off, cone maps are made and used exactly as before.
- Options: added `rtx.displacement.coneMap.softenSteepEdges` (default off) with `softenMaxAngle` (35), `softenMinHeight` (0), `softenCurve` (0.7) and `softenCut` (0); `rtx.displacement.coneMap.smoothWallFaces` (default off) with `smoothWallAngle` (12) and `smoothWallRadius` (8); `rtx.displacement.coneMap.worldUnitsPerUv` (0 = the reference density). Changing one makes every cone map again. The Max SCCR quality level turns both on.
- Options: added `rtx.displacement.coneMap.replacementTextures` (default off). On: a replacement height texture is loaded at its full size and kept there (its video memory is no longer streamed), and its cone map is made once the whole texture has loaded. Off: replacement heights are marched in linear steps, as before. The two edits above reach replacement heights only with it on. The Max SCCR quality level turns it on.
- While one of these options is on, live API materials are built again in place when their height's cone map arrives later, when one of the options changes, and when the displacement mode changes to or from SCCR. With all of them off, nothing is built again.
- Fix: a changed `rtx.displacement.displacementFactor` (or in/out factor) reaches the material tables in an unchanged scene too. It changes no picture at fixed settings.
- Commits: the commits of branch `feat/20261210-sccr-creo-balanced`.
- Docs: [SccrDisplacement.md](../documentation/SccrDisplacement.md#cone-maps)

### Fix: the bridge no longer crashes on a failed create or an unknown handle
The bridge server checks every object it looks up for a command, so a command naming an object whose create failed, or a handle it does not know, is skipped instead of crashing the server; a volume lock still reads its rows from the queue. A failed `CreateAdditionalSwapChain` drops the link the client made to the implicit swap chain, so destroying the client's swap chain no longer destroys the implicit one. With create responses on, a create that the server reports as failed releases the client's object and returns a null pointer with the error. Port of part of upstream `1b1c24bf787`.
- Options: none.
- Commits: the commits of branch `port/20261210-bridge-invalid-input`.

### Less CPU time in bridge locks and the worker thread pool; 64 queued command buffers
The bridge client's shared command mutex and the IPC writer channel mutex are now a light recursive mutex: one atomic operation to lock and one to unlock when uncontended, and a waiting thread sleeps in `WaitOnAddress`, instead of `std::recursive_mutex` / `std::mutex` bookkeeping on every D3D9 call. Idle thread pool workers check their queue without taking the pool lock, and the counters the scheduler and the workers write sit on separate cache lines. A Vulkan queue may hold 64 submitted command buffers instead of 18, so the CS thread no longer waits on the submit thread while the GPU is busy. Ported from upstream `f99c7ddf3d6`. Upstream's merging of each D3D9 setter's two locked sections into one was already done here (`SetterLock`, which also skips the lock on devices without `D3DCREATE_MULTITHREADED`).
- Options: none.
- Commits: the commits of branch `port/20261210-bridge-locks`.

### The energy-conserving BSDF is on by default
`rtx.opaqueMaterial.energyConservingBsdf.mode` now defaults to 2 (All opaque materials) instead of 0 (Legacy). The BSDF is a clear improvement overall: rough metals keep their brightness and no material reflects more light than it receives. A project that wants the earlier look sets mode 0 in its `rtx.conf`.

**Look change for projects that set no mode.** Every project that does not set `rtx.opaqueMaterial.energyConservingBsdf.mode` gets the new shading without opting in:
- every opaque material is shaded by the energy-conserving BSDF: Lambert diffuse instead of the legacy rough diffuse, multiple-scattering compensation, and diffuse reduced by the specular albedo; the denoisers' specular albedo guide comes from the new table;
- OpenPBR inputs that materials already carry and that were ignored until now apply: any `specular_*` input, `base_diffuse_roughness` above 0, fuzz, or an authored `thin_film_ior` makes a material OpenPBR;
- thin-film materials switch to the new Airy thin film, and thin-opaque subsurface materials with a Lambert distance of 0.05 or less switch to thin-walled transmission. Both select the `layers` shader kernels, so a scene that never ran them before runs them from its first such material on: a GPU cost change, not only a look change.

To keep the earlier look, set `rtx.opaqueMaterial.energyConservingBsdf.mode = 0` in the project's `rtx.conf`.
- Options: flipped `rtx.opaqueMaterial.energyConservingBsdf.mode` from 0 to 2. Preset-independent: it changes how materials look, not quality for speed.
- Commits: the commits of branch `feat/20261210-bsdf-default-on`.
- Docs: [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md), [EnergyConservingBsdfGuide.md](../documentation/EnergyConservingBsdfGuide.md).

### Fix: hidden geometry leaves its merged BLAS, and an empty scene frees cached merged BLASes
A merged BLAS whose members were all unchanged was kept, even when one of them had been hidden without a mask change (a duplicate ray portal, a particle emitter that hides itself), so the hidden geometry stayed in the traced scene. The merged-bucket dirty check now treats a hidden member as a change. Frames without any instances returned before the merge, so the merged-bucket cache kept its BLASes in video memory, for example during a load screen. Those frames now clear the acceleration structures, as upstream does: the pooled BLASes are tracked by the frame's command list and released, and the bucket cache, the instance and surface buffers and the TLASes go with them, so ray tracing skips those frames instead of tracing last frame's TLAS. The scene that comes back after frames without instances (a load screen, a menu with no world draws) is made of new instances, so its merged BLASes are built anyway; the extra cost is that the first frame with a scene again allocates its BLAS storage, TLASes and instance and surface buffers anew instead of reusing them. Ported from upstream `3526ce7e4cd` and the empty-frame part of `715255f3170`. Upstream's other half, invalidating only the bucket that held a removed instance instead of every bucket, was already in our trunk.
- Options: none.
- Commits: the commits of branch `port/20261210-bucket-cache-v2`.

### Fix: primary and reflection rays no longer skip or re-hit surfaces far from the world origin
When a G-buffer ray passed through a surface (alpha-tested or clipped texels, translucent approximations, decals, inactive portals), the next segment started from a point pushed off that surface. Far from the world origin the push is coarse, so the new segment could start past a surface just behind the hit, or before the hit itself. The next segment now keeps the original ray and starts one float step past the hit distance, so every surface behind the hit is still found. Hit distances stay measured from the previous hit. Portal teleports, the raster first hit and the integrator's indirect rays still start a new ray. While the software opacity-micromap skip (`rtx.alphaBake.softwareOmmResolveSkip`) is on, the TraceRay G-buffer passes keep starting new rays, since that skip moves the ray's start too. Ported from upstream `f4efb1f258f`.
- Options: none.
- Commits: the commits of branch `port/20261210-continuation-ray-precision`.

### Fix: crash at exit after loading the runtime on Windows Server 2022
A process that loaded `d3d9.dll` crashed with an access violation when it exited on Windows Server 2022 (the GitHub Actions runner), in the cleanup of the input hooks that the input hold for native hosts installs. The check for process exit initialized a function-local static on DLL detach, and that initialization reads the module's thread-local storage. The check now keeps no static, and the cleanup does nothing when the hooks were never installed.
- Options: none.
- Commits: the commits of branch `fix/20261210-ci-windows-unit-tests`.

### Fix: Remix Logic token values such as "true" or "hello" read as numbers
A graph property of a flexible type (Any) set from a USD token took the token for a number when it contained a period or the letter e, so "true", "false" and words such as "hello" became Float. The node then failed to match its String or Bool variant, and the value failed to parse, which also stopped debug builds on an assert. A token is a Float now only when all of it parses as a number. The `test_graph_usd_parser` unit test found it in the Windows CI build.
- Options: none.
- Commits: the commits of branch `fix/20261210-ci-windows-unit-tests`.

### Fix: Remix Logic option writes lost their own strength at random
An option layer's flag for a pending blend strength change was never initialized, so in some builds (seen in MSVC builds) a layer could start with it set and reset every value's own blend strength and threshold to the layer's on the next update. Option write components of Remix Logic store their strength per value, so their writes could blend at the wrong strength. The flag now starts cleared. The `test_option_write_components` unit test found it in the Windows CI build.
- Options: none.
- Commits: the commits of branch `fix/20261210-ci-windows-unit-tests`.

### Fix: RTX IO textures released or shown before their reads finished
A texture loaded through RTX IO (`rtx.io.enabled`) whose read failed to enqueue halfway, or whose RTX IO timeline could not be queried, could be published while reads were still writing it, or released while RTX IO still wrote into it. A texture is now published only after all of its reads complete, and a failed load keeps its image referenced until the reads it did enqueue are done, then is dropped. The failed texture keeps its previous image and is retried only by a forced load (hot reload), and the failure is logged. A timeline query that fails counts as not complete, and the RTX IO thread no longer flushes after RTX IO was released. Port of part of upstream `1b1c24bf787`.
- Options: none.
- Commits: the commits of branch `port/20261210-rtxio-read-completion`.

### Fix: hangs and crashes after failed GPU submissions, presents and allocations
Out of video memory, several failures left the runtime waiting forever or recording on null handles. Every failed queue submission or fence wait now goes through the GPU crash handling and exits with the crash dialog: a dropped command list never signals its fence or semaphores, so the old path for errors other than device loss could hang later waits. A present that throws discards its half-recorded command list and still signals the frame latency fence, in the regular and the external (API host) presenter, so the next frame does not wait forever. A swap chain that keeps failing to hand out an image is recreated at most three times, then the frame skips its present with a warning. Query pools that cannot be created skip their queries instead of recording on a null pool, a compressed clear allocates its zero buffer before it records barriers on the image, and an allocation that requires dedicated memory (exported or imported memory) keeps that requirement in the out-of-memory retries. Port of part of upstream `1b1c24bf787`; our descriptor set allocation already threw on failure.
- Options: none.
- Commits: the commits of branch `port/20261210-queue-failure-handling`.

### Option: chunk size of resizable BAR video memory
`dxvk.hostVisibleDeviceLocalMemoryChunkSizeMB` sets the chunk size of memory that is both video memory and CPU-writable (resizable BAR), which otherwise uses `dxvk.deviceLocalMemoryChunkSizeMB` (128 MiB). Smaller chunks there leave less allocated but unused VRAM; small allocations use the smaller of it and 16 MiB. The chunk size options also no longer overflow above 4095 MiB. The three chunk size options are now described in `dxvk.conf`. Port of upstream `4d26122a04a`; its unit test change is for a memory diagnostics test Remix Plus does not have.
- Options: added `dxvk.hostVisibleDeviceLocalMemoryChunkSizeMB` (default 0, which keeps the current sizes; a `dxvk.conf` setting read at startup, so it has no menu control).
- Commits: the commits of branch `port/20261210-host-visible-chunk-size`.

### Fix: asset packages with USD layers or unknown entry types
Upstream's newer packager stores USD layers in asset packages as raw files, an entry type the runtime did not know. Looking such an entry up as a texture or buffer hit the "Unknown asset type" assert, and a release build handed out an asset without a type. The lookup now skips entries that are not stored as an image or buffer (raw files and any type this runtime does not know) and logs an error, or a warning with `rtx.automation.suppressAssetLoadingErrors`, so a loose file or an older package can still provide the asset. Port of upstream `7ee7768344d`; its USD resolver side (USDG) is not in Remix Plus.
- Options: none.
- Commits: the commits of branch `port/20261210-package-raw-file-entries`.

### Fix: crash on map load with Remix Logic graphs on replacements whose meshes were not drawn
A replacement's slots were allocated only when its first mesh was drawn. A graph of a replacement whose meshes were hidden or not drawn yet attached to a slot that did not exist, so the replacement never knew about it: each submission created another graph, and when map teardown freed the replacement, the graph kept a pointer to it. A replacement now allocates every slot when it installs its bucket, before any mesh, light or graph attaches, and its first drawn mesh becomes the root without resetting the slots. Replacements without a mesh root stay on the dynamic path, and a new root gets one more dynamic update, so a graph reset right after it is recovered. A slot count that does not match the bucket is logged once (with the mesh hash) and the draw is skipped. The external-draw and retained-scene replacement paths install the bucket the same way. Port of upstream `5367af62e4c` with the CPU half of its unit test (`test_replacement_graph_lifetime`); the GPU submission half was not ported, it depends on upstream's scene submission API.
- Options: none.
- Commits: the commits of branch `port/20261210-graph-slots-up-front`.

### CI: the Windows build reuses compiled shaders
Compiling the shaders took about 50 of the Windows build's 75 minutes, even when a pull request changed no shader. The build now keeps the existing content-checked shader cache in the GitHub Actions cache, saved by each push to `dev` and restored by every build, so it only compiles the shader variants whose sources, tools or commands changed.
- Options: none.
- Commits: the commits of branch `fix/20261210-ci-windows-unit-tests`.
- Docs: [CONTRIBUTING.md, Build and unit tests](CONTRIBUTING.md#build-and-unit-tests)

### CI: fewer Windows builds per pull request
Each Windows build takes over an hour, and every push to a pull request queued three of them. A new push to a pull request now cancels its older runs, and pull requests build only the release and debugoptimized flavours. Pushes to `dev`, `main` and `release/` branches, releases and manual runs still build all three, so a debug-only failure shows up after the merge instead.
- Options: none.
- Commits: the commits of branch `fix/20261210-ci-windows-unit-tests`.
- Docs: [CONTRIBUTING.md, Build and unit tests](CONTRIBUTING.md#build-and-unit-tests)

### CI: the lavapipe shader compile check finds its driver
The shader compile time check on Mesa lavapipe stopped at its first step, because Mesa 25 (Ubuntu 24.04's current package) names lavapipe's driver manifest `lvp_icd.json` instead of `lvp_icd.x86_64.json`. The job now uses whichever of the two the package installed. It had never run before, because it waits for the Windows builds, which always failed until this branch.
- Options: none.
- Commits: the commits of branch `fix/20261210-ci-windows-unit-tests`.

### CI: the Windows unit tests run on the hosted runner
The unit test step failed on `dev` itself, so every pull request was red. Two causes: in the debug and debugoptimized builds, a test's logger asked for the log folder before anything set it up and failed an assert (release builds skip asserts), and the tests that link the runtime need `vulkan-1.dll`, which only a GPU driver installs and the GPU-less runner does not have. A logger made before the runtime's folders are set up now writes to the current directory in every build, and the job installs the Vulkan loader (pinned version and hash) before the tests. No test was skipped. Behind those, seven tests read options without marking the option system as set up, and the graph parser asserted on a graph with a cycle, which it already reports and skips. The tests now mark the option system as set up, and the cycle is only logged, also in debug builds.
- Options: none.
- Commits: the commits of branch `fix/20261210-ci-windows-unit-tests`.
- Docs: [CONTRIBUTING.md, Build and unit tests](CONTRIBUTING.md#build-and-unit-tests), [UnitTest.md](../documentation/UnitTest.md)

### CI: pull request checks, unit tests and shader compile time
Pull requests into `dev` now get the Windows build, which also runs the unit tests of each flavour, and new checks: the generated docs (`RtxOptions.md`, the Remix Logic catalogue, `RemixApiSurface.md`) must match the source, a Remix API header change needs a `RemixApiChangelog.md` entry, committed line endings must stay as they are, commits must carry no AI attribution and use GitHub noreply emails (or `@nvidia.com` ones, which commits cherry-picked from upstream keep), and the changed shaders' cold compile time on Mesa lavapipe must stay within its budgets. Maintainers can run the compile time check over every shader on an NVIDIA GPU, on a self-hosted runner, with the `run-gpu-checks` label. A change to `src/` or to an option without a `docs/CHANGELOG.md` entry gets a warning that does not fail the run. The checks catch mistakes that review missed, such as a catalogue that still lists an option's old default.
- Options: none.
- Commits: the commits of branch `ci/20261210-pr-checks`.
- Docs: [CONTRIBUTING.md, Pull request checks](CONTRIBUTING.md#pull-request-checks), [ci-gpu-runner.md](ci-gpu-runner.md)

### Docs: precision in large worlds
A guide to jitter far from the world origin: how to recognize it, where float precision is lost, how a host renders relative to a render origin and tells Remix about it, and what the runtime has to re-express when the origin moves.
- Options: none.
- Commits: the commits of branch `feat/20261123-precision-guide-dev`.
- Docs: [LargeWorldPrecision.md](LargeWorldPrecision.md)

### Fix: turning on frame generation no longer loses the game's picture
Switching between the normal, DLSS frame generation and FSR frame generation presenters destroyed the window's swap chain and created the next one right away. The window can stay in use for a while after its swap chain is destroyed, so the driver refused the new swap chain with `VK_ERROR_NATIVE_WINDOW_IN_USE_KHR` and no frame was shown again (seen with FSR frame generation in a D3D11 game on an RTX 5070 Ti, Windows 11). Presenter switches now hand the window's surface and swap chain to the next presenter, which passes the old swap chain as `oldSwapchain`, so the window always has a swap chain that owns it. A swap chain refused with that error is retried for up to 0.5 s. A presenter whose constructor fails no longer leaves its surface behind.
- Options: none.
- Commits: the commits of branch `fix/20261210-framegen-window-in-use`.

### Haze v3: the sky provider composite compiles in about 20 s instead of 12 minutes
`composite_sky_provider` took 723 s to compile cold on an RTX 5080 (538 to 725 s in game runs), so the first start and every start after a driver or runtime update waited about ten minutes in the shader prewarm. Slang inlines every call, and the composite called the aerial perspective at 16 sites, the cloud composite and the PSR segment haze twice each, and the haze check views evaluated the haze six more times: one copy of NUMOS's haze each time. The composite now runs the aerial perspective of every layer (primary and secondary path, main, alpha blend, each with its sky layer part) through one copy, in a loop over the layers the pixel has. The foreground's aerial perspective, the cloud composite and the segment haze each run their radiance and sky layer part through one copy, in a loop of one or two passes. The PSR split stays before the layer loop: inside it, the driver used all 255 registers and the pass took about 25 % longer. The haze check views moved to their own variant, `composite_sky_provider_haze_check`, which only those debug views bind, so the prewarm does not compile it. NUMOS's far fog no longer asks the driver to unroll its two-node loop (NUMOS 755b03f). Each layer gets the same inputs and the same code as before.
- Options: none.
- Measured (cold pipeline compile, empty pipeline cache, driver disk cache off, `scripts/measure_shader_compile.py`, RTX 5080, driver 620.85, Linux): `composite_sky_provider` 723 s -> about 20 s on a quiet machine (29 to 33 s at a load average of 25 to 40, where the dev shader's time was not measured); SPIR-V 8.5 MB -> 2.0 MB (508,733 -> 122,459 instructions); plain `composite` 0.25 s, unchanged. The haze check variant compiles in about 1 minute when its view is first chosen.
- GPU time of the pass (960x540, offline harness, median of 200 dispatches): random inputs that take every path 0.483 -> 0.467 ms; a scene without PSR, alpha blend or foreground 0.353 -> 0.331 ms. The driver allocates 168 registers, as before.
- Commits: the commits of branch `perf/20261210-haze-v3-compile-time`.

## 2026-12-09

### Fix: the ray traced world no longer vanishes while the game window is inactive
With the window inactive, every scene past the last presented frame's scene count ended the frame without injection. A game that keeps presenting with a varying scene count per frame lost its ray traced world in each longer frame and showed only what came after the split. A present now always clears the state, and an inactive window ends frames without a present only once far more scenes than a presented frame's have passed. The frame length a present records is the scenes since the previous present divided by the frames in between, counting the frames ended without a present, so a device reset or one long frame while the window is inactive does not keep later frames split.
- Options: none.
- Commits: the commits of branch `fix/20261202-inactive-window-world`.
- Credit: penkaty.

### World-space capture: camera detection for split view and projection engines
Camera auto-detection found no camera in D3D9 shader games that send a three-register world-to-view matrix and a separate projection, and that draw much of the scene with object-to-view matrices or view-space bones: it took an inverse projection for a combined camera instead, and the scene was not ray traced. Inverse projections are now rejected as cameras, named matrices take their row or column layout from how the shader's code reads them, and shaders that project view-space positions have their projection replaced with the main camera's view-to-world matrix, so their geometry lands in world space.
- Options: none.
- Commits: the commits of branch `fix/20261209-wsc-camera-detect`.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)

### World-space capture: per-object combined matrices
Engines that draw each object with one object-view-projection constant and no view constant had their objects captured in object space, each reporting its own object-times-view matrix as a camera, so the ray traced view tilted and skewed whenever such an object was drawn first (often while turning). Those constants are now divided by the frame's camera, like traced camera registers, so every draw writes world positions and shares one camera. Shaders without a combined or view constant have their projection replaced with view-to-world and keep their object-to-view or view constants, and projections are told apart by value. Instanced draws still stay raster: capturing each instance into its own range of one mesh was tried and drew stretched, misplaced geometry in the test game, so it was taken out again.
- Options: none.
- Commits: the commits of branch `fix/20261209-wsc-camera-detect`.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)

### Fix: bridge window sizes under display scaling
With display scaling, the bridge client made the game process DPI aware only when it started the server, after many games had created their window. A window keeps the awareness its thread had when it was created, so the game's window, and the swap chain the server sizes from it, could take the scaled-down size. The client now makes the process per-monitor DPI aware when it loads, before the game's own code runs, and measures full-screen window placement in physical pixels. The log says whether the process was made per-monitor aware, or that the executable's manifest or a compatibility setting decides it.
- Behavior change: with display scaling, a bridge game's window and swap chain size can change. A game that loads `d3d9.dll` after creating its window keeps the old behavior.
- Options: none added. It follows the existing `client.enableDpiAwareness` (default on). `client.enableDpiAwareness = False` in `bridge.conf` leaves the DPI awareness of the game process to the game and places full-screen windows as before. The server process is per-monitor aware through the runtime's `d3d9.dpiAware` in `dxvk.conf`, which this change does not touch.
- Commits: the commits of branch `fix/20261208-bridge-dpi-awareness`.

### NUMOS haze v3 (opt-in)
NUMOS moves from 41842c6 to 4496718, which adds haze v3: a physically based height fog that stands on the ground level NUMOS measures from the scene, lit every frame by the sun, the sky and the scene's lamps (with their gobos), with rolling fog that breaks into drifting wisps and gaps. `rtx.atmosphere.hazeMode` picks it: 0 Legacy (the default, unchanged look apart from the NUMOS fixes below), 1 v3, 2 a slow reference to check v3 against. Under v3 the haze owns the air in front of every pixel, so Remix's volumetrics (except the consumer cache) and the depth fog are off; indirect and PSR rays that leave the scene add the fog between their last surface and the sky. Ground Level: Auto now counts only ground the camera sees, follows the low land, and stands on water surfaces (the ground probes count translucent instances, `FrameInputs::groundSurfaceMask`). Weather presets can carry `v3.rtx.atmosphere.<key>` lines that apply only under v3. The composite runs the haze check views once per pixel; without that, `composite_sky_provider` grew past the SPIR-V id limit with this NUMOS (6.7M ids against 4,194,303) and spirv-opt rejected it.
- Options: added `rtx.atmosphere.hazeMode` (default 0, Legacy), the `rtx.atmosphere.haze*` v3 settings (among them `hazeGroundFromCamera` default off, `hazeRollFeatureMeters` default 0 = sized from the fog's visibility, `hazeRollWispGaps` default 1, `hazeFogDiffusion` default 0.95), `fogDropletSizeMicrons`, `fogTint`, `fogMultipleScattering` (default off), `sunGroundColor` (default 0, off), `aerialPerspectiveFarCarryVisibility` (default off); `aerialPerspectiveDebugView` reaches 11.
- Seen in Legacy too: below the horizon the sky continues the horizon color instead of a dark ground, and Ground Level: Auto measures differently (see above).
- Debug views: 930-937 (haze in-scatter, transmittance, reference error, haze only, sky gate, far envelope, far profile, far identity).
- API: `__sky.interior` game value (cloud layer 2 off indoors); `v3.` lines in weather presets. No interface change.
- Commits: the NUMOS bump and the haze v3 commits of this change.
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md)

### Remix menu can hold the game's input in games without the bridge; menu cursor fixes
- **Input hold, opt-in.** With `rtx.holdGameInputInNativeHosts` on, a game that loads the runtime in its own process (64-bit games and Remix API hosts) gets no mouse or keyboard input while the Remix menu is open. The game's `GetCursorPos`, `SetCursorPos`, `GetAsyncKeyState`, `GetKeyState` and `GetKeyboardState` are hooked with Microsoft Detours and answer as if nothing moved or was pressed, and its window procedure gets no key presses, mouse messages or `WM_INPUT`, while the menu reads the real state. Key and button releases still reach the window procedure, so a key held when the menu opened is not stuck after it closes. DirectInput and `GetRawInputBuffer` are not held, so games that read input through them still react while the menu is open (the bridge client holds DirectInput for 32-bit games; this hold does not). The hooks are removed when the runtime unloads, so an API host can unload Remix with the option on. The overlay then registers raw keyboard input without `RIDEV_NOLEGACY`, which otherwise suppresses the game's own keyboard messages even with the menu closed. Off, nothing is hooked or held.
- **Menu cursor, every game.** The menu replaces the system cursor with its own only while the cursor is over the game window, so the process's other windows keep their cursor. It counts every `ShowCursor` call it makes, keeps the display count at the first hidden or shown value instead of moving it further every frame, and undoes exactly its own calls when the menu closes or the cursor leaves the game window. A cursor the game shows comes back, and a cursor the game hides stays hidden.
- Options: added `rtx.holdGameInputInNativeHosts` (default off, read at start; on the Remix Logic write deny list, so a graph cannot change it). The cursor handling has no option.
- Commits: the commits of branch `feat/20261208-hold-game-input`.

### Remix API 1.12: OpenPBR material parameters
A host can now opt a material in to the energy-conserving BSDF and give it the OpenPBR inputs through the API, as USD materials can with the `AperturePBR_Opacity` inputs: `remixapi_MaterialInfoOpenPbrEXT` (flat struct, `0x4E56100A`, revision 1) carries the opt-in flag, the diffuse roughness, the specular weight, colour (which also tints metals at grazing angles, the F82 tint) and IOR, the coat's colour, IOR, darkening, weight texture and roughness ramp, the fuzz, and the thin-film IOR. The coat weight and roughness stay in `remixapi_MaterialInfoOpaqueClearCoatEXT`, which is unchanged. Field groups are read only with their flag, so a zero-initialised struct with the opt-in flag is a plain opt-in. Nothing existing changes: no struct, field, slot or sType is changed or removed, and a 1.11 caller gets the same behaviour. `0x4E561005` stays reserved for the deferred layered materials.
- API: `remixapi_MaterialInfoOpenPbrEXT` (`0x4E56100A`, revision 1), version 1.12.0. No interface slot. The bridge forwards it as a flat struct.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md) ("OpenPBR material parameters (1.12)"), [RemixApi-Migration.md](RemixApi-Migration.md), [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md)

### Energy-conserving BSDF: split coat PSR
Coated pixels where only one specular lobe is a mirror (a mirror coat over a rough or diffuse base, or a rough coat over a base mirror) can take reflection PSR: the mirror lobe leaves as a PSR ray whose surface is the primary surface, and the first hit with its other lobes stays as a secondary surface, one of the two integrated per frame. Wet surfaces, lacquer over wood and clear coat over rough paint get the mirror quality of PSR instead of none, and the energy matches PSR off. Pixels whose mirror lobe carries less than a quarter of the light are not split. The code is in the `layers` kernels only, so the default kernels are unchanged; the option costs one 8-byte-per-pixel image while it is on.
- Options: added `rtx.opaqueMaterial.energyConservingBsdf.enableSplitCoatPsr` (default off; preset-independent, since it changes what a material looks like rather than trading quality for speed).
- Commits: the commit that adds this entry.
- Docs: [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md) ("Split coat PSR")

### Energy-conserving BSDF: thin-walled diffuse transmission for leaves
Thin-opaque materials (`remixapi_MaterialInfoOpaqueSubsurfaceEXT` with no diffusion profile) at a measurement distance of 0.05 or less now get OpenPBR's thin-walled diffuse transmission wherever the energy-conserving BSDF shades them: the base diffuse energy is split between reflection and transmission by a share, light sampling and indirect rays see the same lobe, the transmission is scaled by what the specular lobe leaves and passes the coat and the fuzz on both faces, and such surfaces cast cutout shadows. Before, the two estimators disagreed (indirect rays halved the reflection and transmitted the albedo, light sampling saw the full reflection and almost no transmission), so sun through a leaf was nearly absent. The single-scattering albedo is the transmission colour and is multiplied by its texture; when that texture is the albedo texture it is read like the albedo (`rtx.subsurface.transmittanceFollowsAlbedo`). Outside Legacy, the first thin-opaque material selects the `layers` kernels. Legacy shading and the Hanrahan model above 0.05 are unchanged. New furnace debug view 924 checks the energy; `scripts/verify_thin_transmission.py` checks the formulas on the CPU.
- Options: none added; `rtx.subsurface.transmittanceFollowsAlbedo` also covers the thin-opaque single-scattering albedo texture under the energy-conserving BSDF.
- Commits: the commit that adds this entry.
- Docs: [FoliageSystem.md](../documentation/FoliageSystem.md) ("Thin-walled transmission"), [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md) ("Furnace debug view")

### Energy-conserving BSDF: F82-tint metal Fresnel and authored thin-film IOR
Metals shaded by the energy-conserving BSDF now take OpenPBR's `specular_color` as the tint of their Fresnel (Hoffman's F82-tint model), so gold, copper and brass get their coloured grazing reflection, with the energy compensation, lobe probabilities, light weights, reflection PSR and the denoiser guide following the tinted Fresnel. It is opt-in per material, like the coat and the fuzz: a material with a non-white `specular_color` that can have a metal texel gets it; there is no global switch. A white tint is Schlick's Fresnel exactly. The new USD input `thin_film_ior` (default 1.5, hashed only when set) sets the OpenPBR thin film's IOR. The per-pixel metalness travels in the third channel of the layer images, which grow from RG8 to RGBA8 and are allocated once a metal-tinted material or a per-pixel coat weight exists. Kernels without the layer code are unchanged. Debug view 923 (BSDF Furnace, metal tint) checks the energy.
- Commits: the commit that adds this entry.
- Docs: [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md), "Metal tint (F82)", "Thin film"

### Energy-conserving BSDF: OpenPBR thin film, and its energy fix
Where the energy-conserving BSDF shades a thin-film material, the film is now an Airy sum integrated over the spectrum as Belcour and Barla do (the CIE matching functions' Gaussian fits in linear sRGB; IOR 1.5 or the authored `thin_film_ior`, base IOR per channel from F0, the coat as the medium above it, with the light refracted by the coat) instead of the legacy film, and the energy terms use the film's reflectance: before, they used the Schlick F0 while the lobe used the film, so a white dielectric with a film reflected more than 1. Legacy mode and non-OpenPBR materials in Opt-in keep the legacy film. The film is in the `layers` kernels only; a thin-film material selects them outside Legacy, so the default kernels stay identical. Debug view 922 (BSDF Furnace, thin film) checks the energy.
- Commits: the commit that adds this entry.
- Docs: [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md)

### Energy-conserving BSDF: OpenPBR fuzz
Where the energy-conserving BSDF shades a material, it can now have OpenPBR's fuzz: a sheen layer of fibres over the coat and the base, for cloth, velvet and dust (Zeltner, Burley and Chiang 2022, with MaterialX's fits). Everything under the fuzz gets what it lets through, so a white fuzz over a white base still reflects 1. It is opt-in per material, like the coat; there is no global switch. Materials without a fuzz keep their keys, and the default kernels do not change.
- USD inputs `fuzz_weight`, `fuzz_color`, `fuzz_roughness` on `AperturePBR_Opacity` (also declared in its MDL); hashed only when set. Under "All opaque materials" a fuzz alone makes a material OpenPBR.
- The fuzz goes to the diffuse signal. The `layers` twin of demodulation writes a diffuse albedo guide that includes the fuzz back to the albedo image (composite and DLSS-RR read it), and the specular albedo guide includes the fuzz's transmission.
- Debug views 919 and 920 (furnace with a fuzz, and with coat and fuzz) and 921 (the primary albedo guide after demodulation).
- Commits: the commit that adds this entry.
- Docs: [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md#fuzz), [SurfaceMaterialExtension.md](../documentation/SurfaceMaterialExtension.md)

### Energy-conserving BSDF: OpenPBR coat
Where the energy-conserving BSDF shades a material with a clear coat, the coat is now OpenPBR's coat: a lobe of its own layered by albedo scaling, which tints, roughens, darkens and rescales the base under it and takes part in light selection, NEE caching and reflection PSR. The legacy BSDF keeps the existing clear coat. Materials without a coat keep their keys, and the default kernels do not change.
- USD inputs `clear_coat_color`, `clear_coat_ior`, `clear_coat_darkening` on `AperturePBR_Opacity` (also declared in its MDL); hashed only when set. `clear_coat_weight` and `clear_coat_roughness` (from #62) drive both coats.
- Debug view 918, the coat's furnace test.
- The PSR prepare pass now has a `layers` twin.
- More `layers` twins for kernels the default settings bind and that shade or weigh materials: the SHaRC miss kernels, the slim decal prepare kernels, ReSTIR GI temporal and spatial reuse, the light BVH selection, the NEE cache update and the RTXDI gradients. Without them these kernels carried the coat code in every scene; their bases are now 0 to 4 percent smaller than before the coat. See [ShaderVariants.md](ShaderVariants.md#twins-one-variant-axis-for-a-scene-feature).
- Coat weight sources, under the energy-conserving BSDF only: USD inputs `clear_coat_weight_texture` with `clear_coat_weight_texture_channel` (a texture channel multiplies the coat weight) and `clear_coat_roughness_ramp_min` / `_max` (the coat fades out over a range of base roughness); hashed only when set, declared in the MDL. The G-buffer keeps the per-pixel coat weight in two RG8 layer images, allocated only once a material uses these inputs. See [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md#coat-weight-sources).
- The specular albedo guide of demodulation includes the OpenPBR coat (`base x (1 - w E_coat) x mix(1, coat colour, w) + w E_coat`), so a mirror coat is not divided by the base's small specular albedo. Demodulation gets a `layers` twin for it; the base kernel is unchanged.
- Commits: the commit that adds this entry.
- Docs: [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md#coat), [ClearCoatMaterial.md](../documentation/ClearCoatMaterial.md)

## 2026-12-08

### Fix: crash in D3D9 games after switching away from the game
A draw that sampled a texture used as a render target crashed the renderer when that texture had no image, as while the device is lost after the game loses focus. Such textures are now skipped when checking for ray traced render targets.
- Options: none.
- Commits: the commit that adds this entry.

### Path Tracing: Performance next to the upscaler settings
In the developer menu its settings took up the top of General. The toggle now follows the upscaler and sharpness settings in General, with its settings in a collapsed section below it. In the Alt+X menu the toggle moves from the Graphics tab to the General tab, under Preset Settings, below the DLSS preset.
- Options: none.
- Commits: the commit that adds this entry.

### Energy-conserving BSDF: per-material opt-in and OpenPBR base inputs
A material can now opt in to the energy-conserving BSDF and carry OpenPBR inputs: with the new mode "Opt-in materials only" it is shaded by the new BSDF while its neighbours stay legacy. Its `specular_weight`, `specular_color` and `specular_ior` become its dielectric F0 and `base_diffuse_roughness` its EON diffuse roughness, only where the new BSDF shades it; the legacy BSDF ignores them, and materials without them keep their keys and look. The opt-in code is in the `layers` kernels, so scenes without such materials run the kernels they ran before.
- USD inputs `bsdf_model`, `specular_weight`, `specular_color`, `specular_ior`, `base_diffuse_roughness` on `AperturePBR_Opacity` (also declared in its MDL); other runtimes ignore them. The Remix API struct follows in a later change.
- Options: `rtx.opaqueMaterial.energyConservingBsdf.mode` 1 (Opt-in materials only). Changing the mode now rebuilds the materials and re-translates every draw, so instances the Remix API retains pick it up.
- Commits: the commit that adds this entry.
- Docs: [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md), [SurfaceMaterialExtension.md](../documentation/SurfaceMaterialExtension.md)

### Energy-conserving opaque BSDF
The legacy opaque BSDF loses the light that scatters more than once between microfacets (a white rough metal keeps 31 to 64 percent) and its diffuse lobe ignores the material's real F0, so a white non-metal can reflect more light than it receives. A new mode compensates the specular lobe for multiple scattering (Turquin 2019) and couples an energy-preserving Oren-Nayar diffuse (EON, the base diffuse of OpenPBR 1.1) to the specular energy, from a 32 x 32 table baked into the shaders, so a white material reflects exactly 1. It uses the same material data and needs no new binding. Legacy, the default, renders as before.
- Options: added `rtx.opaqueMaterial.energyConservingBsdf.mode` (0: Legacy, the default; 2: all opaque materials; 1 is kept for a per-material opt-in) and `rtx.opaqueMaterial.energyConservingBsdf.diffuseRoughnessScale` (0, Lambert).
- Debug view 917 (BSDF furnace) measures the BSDF in the engine. It has a kernel of its own, `integrate_direct_furnace_rayquery`, so the other kernels carry no furnace code.
- Commits: the commit that adds this entry.
- Docs: [EnergyConservingBsdf.md](../documentation/EnergyConservingBsdf.md)

### Shader twins; the clear coat moves behind the `layers` twins
A `//!twin` line in a shader file builds each named variant twice: the variant itself with a feature compiled out, and `<name>_layers` with it in. `ShaderManager::setTwinSuffix` swaps every lookup of a base name to its twin, so no call site changes. The first user is the clear coat (`remixapi_MaterialInfoOpaqueClearCoatEXT`): its code now sits behind `OPAQUE_MATERIAL_BSDF_LAYERS` in the kernels the default settings bind, and the `layers` twins are bound from the first frame on which a material with a clear coat exists (sticky). Scenes without a clear coat run kernels without its code; scenes with one render as before.
- Kernels: 582 to 673 (91 twins). Each twin's SPIR-V is byte-identical to the kernel of the same name before this change, and so is every kernel without a twin (491). The 91 base kernels lose the coat code (1.9 percent less SPIR-V).
- Build: d3d9.dll 270.0 MB to 326.7 MB; cold shader compile (12 jobs, shader cache off) 218 s to 248 s (+14 percent).
- The first frame with a coated material compiles the twins it binds, as for any variant seen for the first time.
- Commits: the commit that adds this entry.
- Docs: [ShaderVariants.md](ShaderVariants.md), "Twins"; [ClearCoatMaterial.md](../documentation/ClearCoatMaterial.md)

### D3D9 shader lab
`tools/shader_lab` is a standalone SM3 test program, a procedural fir tree with lights, ornaments and alpha-cutout or dense needles, drawn only with anonymous compiled shaders and no fixed-function transforms, so automatic shader capture can be tested without a game. It has live camera and material variants, shader reload, raster and ray traced switching, deterministic effect stepping and saved reproductions. The `test_shader_math` unit test compiles its shaders with the D3D compiler, so it runs on Windows.
- Options: none. The tool is not part of the runtime.
- Commits: the commit that adds this entry.
- Docs: [ShaderLab.md](../documentation/ShaderLab.md)

### World-space capture for D3D9 shader games
D3D9 games that keep their transforms in vertex shader constants can be path traced without forcing fixed function. Each draw is replayed with its camera constants replaced, so the game's own vertex shader writes world-space positions and nothing is un-projected. With auto-detection the camera constants are found from the shaders' constant tables, traced position registers and cross-shader value consensus, including combined, object-to-view and packed affine matrices.
- Draws whose inputs equal the last frame's skip their capture and keep their scene geometry, and only the replay writes the captured vertices.
- Scene-sized offscreen targets receive the ray traced image when the game draws its scene there, light prepass buffers are skipped, and repeated, blended, albedo-less and screen passes can stay raster.
- Shadow-map draws keep the ray traced objects they cast, so walls behind the camera keep blocking sunlight.
- `rtx.worldSpaceCapture.enable` is read when the game starts, because the capture's code is compiled into the game's vertex shaders. Turned on in the menu, it logs once and takes effect at the next start. While it is off, no capture code is compiled into the shaders, no shader is analyzed, buffers refilled in place are not reclassified, and no draw is replayed.
- Devices created with software or mixed vertex processing are not captured, with one log line, since their vertex constants live in buffers the replay cannot patch.
- With `autoDetect` on, the camera constants it finds stay in memory for the session. With `saveDiscoveredBindings` also on, they and view-model handling (when a second coincident camera is found) are written to `rtx.conf`, which saves the whole `rtx.conf` layer.
- Known limits: alpha-tested cards are not fully translated, engines that subtract the camera position before the vertex shader give camera-relative positions, pixel shader translation covers recognized products only, and instanced draws stay raster.
- Options: added `rtx.worldSpaceCapture.enable`, `autoDetect`, `saveDiscoveredBindings`, `cameraConstants`, `substituteConstants`, `sharedCameraConstants`, `ignoredConstants`, `unprojectConstants`, `objectToViewConstants`, `objectToWorldConstant`, `boolGatedConstants`, `cameraResiduals`, `worldToViewConstant`, `viewToProjectionConstant`, `worldToProjectionConstant`, `singleCamera`, `offscreenScene`, `skipUnplannedDraws`, `skipRepeatPasses`, `skipAlbedoLessDraws`, `rasterizeBlendedEffects`, `shadowPassKeepsObjects` and `logChangingConstants`, all off or empty by default. Preset-independent: they decide which draws are ray traced and how they are placed, not quality.
- Commits: the commit that adds this entry.
- Docs: [WorldSpaceShaderCaptureGuide.md](../documentation/WorldSpaceShaderCaptureGuide.md) (how to use), [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md) (how it works)

### Materials from D3D9 pixel shaders
World-space captured draws take their base color, normal, gloss and emissive textures from the roles their pixel shader gives each sampler, found by data-flow analysis of the shader's instructions, and recognize simple texture, tint and vertex-color products, so shader games get textured materials instead of the fixed-function stage state they never set. Specular maps with gloss in alpha are repacked once per texture into the spec/gloss layout by a compute pass, and texture categories can be assigned automatically from the shader.
- Options: added `rtx.worldSpaceCapture.albedoSamplers`, `materialColorConstants`, `normalSamplers`, `normalOutput`, `smoothNormals`, `normalMapLayout`, `emissiveSamplers`, `emissiveIntensity` (1), `glossSamplers`, `glossInAlpha`, `specularMetalStrength` (0), `captureVertexColor`, `recoverLitMaterials`, `autoCategories` and `autoTagTextures`, off or empty by default. Preset-independent.
- Commits: the commit that adds this entry.
- Docs: [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)

### Lights from D3D9 shaders and baked vertex colors
Point lights that a vertex or pixel shader computes from uniform light positions, colors and falloff are recovered as Remix lights after their coordinates are checked against the captured world positions. Deferred light volumes can replace the game's lighting passes, a tagged pixel shader's output can become emission, and warm baked vertex lighting can place point lights where the game only baked its torches and lamps.
- Options: added `rtx.shaderLights.enable`, `vertexShaderLights`, `pixelShaderLights`, `replacePasses`, `passSamplers`, `volumeTransformConstant`, `volumeTransformColumns`, `directionConstant`, `viewSpace`, `positionConstant`, `colorConstant`, `falloffConstant`, `intensityScale` (1); `rtx.shaderEmission.enable`, `shaders`, `intensityScale` (1); `rtx.vertexColorLights.enable`, `threshold`, `minWarmth`, `cellSize`, `minVertices`, `range`, `intensity`, `worldMatrixRegister`, `colorScaleConstant`. Every feature is off or empty by default, and its tuning values do nothing until it is on. Preset-independent.
- Commits: the commit that adds this entry.
- Docs: [ShaderLightingCapture.md](../documentation/ShaderLightingCapture.md), [ShaderLightingTools.md](../documentation/ShaderLightingTools.md)

### Glow textures for light sources without emissive maps
D3D9 draws whose color texture is tagged as a glow texture emit that texture's color where its brightest channel is above a threshold, so torches, lava and lamps light the scene while their dark parts stay unlit. A compute pass bakes each tagged texture's masked copy once, optionally normalized by its brightest part, shaped by a curve and weighted toward warm colors.
- Options: added `rtx.glowTextures` (empty, "Glow Texture" in the texture tagging menu), `rtx.glow.threshold` (0.6), `softness` (0.15), `intensity` (1), `normalize` (off), `exponent` (0, off) and `warmth` (0, off). They do nothing until a texture is tagged. Preset-independent.
- Commits: the commit that adds this entry.

### Fix: crashes at fullscreen start, window close, query polling and failed swap chain recreation
- **Window hook.** The hook checked whether its swap chain was alive with an AddRef and Release pair, which destroyed a swap chain that held no reference yet, so a game starting fullscreen crashed when the display mode change in the swap chain's constructor sent its first messages. The hook now reads the reference count without changing it, and a swap chain that presented to more than one window unhooks all of them when it is destroyed.
- **Query polling.** Polling a query with `D3DGETDATA_FLUSH` takes the device lock before it considers a flush, so a game that polls its queries from another thread no longer reads the command chunk while the render thread swaps it out. A query of a device without a command chunk, such as a shut-down device, reports that its data is not ready.
- **Swap chain recreation.** A swap chain that could not be recreated, as when an overlay such as the Xbox Game Bar holds the game's window, no longer crashes the game with a division by zero at the next present. The presenter clears the failed handle and tries again at the next present.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: bridge DirectInput reads, window procedure lock and output folders
Buffered DirectInput reads honor the element size the game passes (games using the smaller DirectX 3 structure were read past their buffer) and bounds-check keyboard offsets, and the window procedure no longer takes its map lock twice on one thread.
- Behavior change: the default log, capture and mod folders resolve against the game executable's directory, not the working directory at the time the bridge loaded, and the client hands them to the renderer through `DXVK_LOG_PATH`, `DXVK_CAPTURE_PATH` and `DEFAULT_MODS_DIR`. A game that changes its working directory before creating its device no longer gets Remix folders inside its asset directory. A game whose `rtx-remix` folder sat in a working directory other than the executable's needs it moved, or one of these variables set. The variables are set in the game's process, so programs the game starts inherit them.
- Options: none.
- Commits: the commit that adds this entry.

### Specular occlusion (Remix API 1.11)
A path tracer traces the mesh and cannot see the relief a normal map stands for, so rough ground such as wood chips or packed dirt kept reflecting the sky at shallow angles where that relief would block most of it. A host can now give an opaque material an occlusion value with `remixapi_MaterialInfoSpecularOcclusionEXT` (or the USD inputs `specular_occlusion_constant` and `specular_occlusion_strength`), and the runtime multiplies the material's F0 by a cone-cone estimate (Oat and Sander 2007, Jimenez and others 2016) that grows toward grazing angles and on smoother surfaces; the grazing reflectance follows. Every path sees the same reflectance, so RTXDI, ReSTIR GI and the denoiser guides need no change. The occluded energy is lost. Lagarde and de Rousiers 2014 is selectable as a second estimator. Materials without an occlusion value, and the option off, render as before, and changing the option at runtime re-translates every draw, so retained API instances pick it up.
- API: `remixapi_MaterialInfoSpecularOcclusionEXT` (`0x4E561009`, revision 1). No interface slot. The bridge forwards it as a flat struct.
- Options: added `rtx.specularOcclusion.enable` (default off; while on it forces `rtx.opaqueMaterial.grazingFollowsBaseReflectivity` on, which the menu shows), `rtx.specularOcclusion.strength` (1) and `rtx.specularOcclusion.estimator` (0: cone-cone, 1: Lagarde), under Host Integration (API). Preset-independent: they change the look, not the cost.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md), "Specular occlusion (1.11)"; [SurfaceMaterialExtension.md](../documentation/SurfaceMaterialExtension.md); [RemixApi-Migration.md](RemixApi-Migration.md)

### Per-material dielectric specular (Remix API 1.10)
Every non-metal reflected a fixed 4% at normal incidence, while spec/gloss content authors a specular strength and colour per material: strongly painted tiles came out matte, and hair cards with almost no specular took a grey sheen on every layer. A host can now give a material its own dielectric F0 with `remixapi_MaterialInfoDielectricSpecularEXT`, scaled per texel by the specular level of a spec/gloss map. With `REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY` (revision 2) the F0 drives light-source highlights only, and sampled reflections use at most the standard 0.04, for content that draws highlights but no reflections on a material; sampled reflections that ReSTIR GI reuses are evaluated with the full F0. Materials without the struct are unchanged, and their material keys stay the same. The F0 lives in a second extension entry per material (the BSDF entry, `documentation/SurfaceMaterialExtension.md`), so a material with it uses 64 more bytes of GPU material data and one more 16-byte load at material creation; materials without it read nothing more. The clear coat's G-buffer flag moves from bit 3 to bit 5 of the material flags to make room for the highlights-only flag; coated materials render as before.
- API: `remixapi_MaterialInfoDielectricSpecularEXT` (`0x4E561008`, revision 2), `REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY`. No interface slot. The bridge forwards it as a flat struct.
- Options: added `rtx.hostImport.enableMaterialDielectricSpecular` and `rtx.hostImport.enableDielectricSpecularDirectOnly` (both default off), checkboxes under Host Integration (API). Preset-independent: they change the look, not the cost.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md), "Dielectric specular (1.10)"; [SurfaceMaterialExtension.md](../documentation/SurfaceMaterialExtension.md); [ClearCoatMaterial.md](../documentation/ClearCoatMaterial.md); [RemixApi-Migration.md](RemixApi-Migration.md)

### Distortion volumes for RemixFX (Remix API 1.9)
A host can describe screen distortion (a game's refraction and heat-haze shells, which only bend the view behind them and are solid spheres when path traced) as spheres with the new `SetDistortionVolumes`. The runtime hands them to RemixFX effects at binding 17 with their count in the frame data, and each effect decides how they bend the view; nothing is traced.
- API: `remixapi_DistortionVolume`, `REMIXAPI_MAX_DISTORTION_VOLUMES` (64), `SetDistortionVolumes` appended to `remixapi_Interface` (written for callers of 1.9 or later; not through the bridge).
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md), "Distortion volumes"; [RemixFx.md](RemixFx.md#distortion-volumes); [RemixApi-Migration.md](RemixApi-Migration.md)

### Light gobos on API lights (Remix API 1.8)
A host can now give an API sphere light a gobo by chaining the new flat struct `remixapi_LightInfoGoboEXT` (`0x4E561007`), which names an API-uploaded texture by its hash, as USD lights do with their `inputs:shaping:gobo:*` attributes. Game lights that carry a gobo texture can project it without a USD mod. `QueryStructSupport` reports it on `CreateLight` and `UpdateLightDefinition`; the 32-bit bridge does not forward it yet. `rtx.apiRecord` records it.
- API: `remixapi_LightInfoGoboEXT`, `REMIXAPI_LIGHT_GOBO_WRAP_*`. No interface slot.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md), "Light gobos (1.8)"; [LightGobos.md](../documentation/LightGobos.md), "Data flow"; [RemixApi-Migration.md](RemixApi-Migration.md).

### Light replacements for API lights; asset keys fall back to the default key
`light_<key>` prims in mods now replace, tune or turn off lights that a plugin creates through the Remix API, as they already did for D3D9 game lights; API lights never got a replacement lookup, so modders could not touch the lights of API hosts. The key is the light's hash, or the host's `remixapi_AssetKeyEXT` key and aliases when it chains one on `remixapi_LightInfo`; unauthored values come from the API light, every update is merged again, a hot reload updates live lights, and the gobo textures of replacement lights resolve. Keyed meshes and materials now also fall back to their default key (mesh hash, material content hash) after the key and aliases miss, the same order as lights, so existing `mesh_`/`mat_` replacements keep matching when a host starts sending `remixapi_AssetKeyEXT`. Part of API 1.7: `QueryStructSupport` reports `remixapi_AssetKeyEXT` on `CreateLight` and `UpdateLightDefinition`; the bridge does not forward it on lights.
- Options: none. The existing "Enable Enhanced Lights" (`rtx.enableReplacementLights`) also covers API lights. It applies mod content and costs nothing without mods.
- Logs: one `[LightReplacement]` line per matched light, and `apiLightsReplacedPerFrame` in `[PerfCpu]`.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md), "Light replacements"; [RemixApiChangelog.md](../documentation/RemixApiChangelog.md).

### Remix API 1.7: engine palette lookups, palette bands, brightest-channel alpha and named made albedos
Plugins that still converted textures on the CPU because the 1.6 material description did not match the engine can now move them to the GPU. `remixapi_MaterialInfoMappingAlbedoEXT` describes a shader's palette lookup (u from one channel, linearized, raised to a gamma, looked up in linear space and shaded by the gray value), makes a palette albedo as up to 64 bands of palette rows stacked along V (so a host can give each particle its own row through its V coordinate), and registers the made albedo under the hash the plugin's converted texture had, so texture lists, replacements and captures keep matching. `REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB` takes the opacity from the brightest channel, for masks whose background is black in every channel. Materials that give the same made hash share one texture. 1.6 mappings make the same textures under the same keys. A made albedo is an RGBA8 copy, so these cases save the plugin's decode, not memory. Layered materials, planned for 1.7, are deferred to a later version; their sType `0x4E561005` is reserved for them and not read yet.
- API: `remixapi_MaterialInfoMappingAlbedoEXT` (`0x4E561006`, revision 2 with `paletteBands`, `paletteRowEnd`), `REMIXAPI_MAX_PALETTE_BANDS`, `REMIXAPI_PALETTE_INPUT_*`, `REMIXAPI_PALETTE_FLAG_*`; mapping revision 2. No interface slot.
- Options: none.
- Commits: the commit that adds this entry, with the `--material-mapping` cubes 3 and 4.
- Docs: [api-vnext-design.md](api-vnext-design.md) (sections 7.6, 7.7), [RemixApi.md](RemixApi.md), [RemixApi-Migration.md](RemixApi-Migration.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md), [frontend-conformance.md](frontend-conformance.md)

### Remix API 1.6: material descriptions, instance tints and compressed textures as is
Plugins can describe their materials instead of converting their textures: `remixapi_MaterialInfoMappingEXT` says which channel of which texture feeds each input of an opaque material, with a scale and bias, where the opacity comes from (albedo alpha or luminance, an alpha texture, or none), how the vertex color applies, an albedo tint, floor and palette. Slots the material reads as they are use the texture itself, BC included; the others are made once, when the material is created, by a GPU pass that samples the sources as they are, so nothing is decoded on the CPU and the shared material code of the path tracer is unchanged. `remixapi_InstanceTintEXT` and `REMIXAPI_INSTANCE_UPDATE_TINT` tint an instance through its texture factor, so one material serves every tint. BC1 to BC7 in every variant upload as they are through `TextureInfoHostImportEXT::vkFormat`, which `QueryFormatSupport` reports with `REMIXAPI_FORMAT_USE_TEXTURE`, and the bridge carries the new structs and the texture's `VkFormat` for 1.6 clients. The minor version moves to 1.6 without a new slot.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [api-vnext-design.md](api-vnext-design.md) (sections 7.1 to 7.3 and 7.5, Phase 5a), [RemixApi.md](RemixApi.md), [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md), [frontend-conformance.md](frontend-conformance.md)

### Remix API 1.5: D3D9 buffers and textures
Plugins on the D3D9 path can hand the runtime the buffers and textures they created on the game's device instead of copying their contents. `ImportD3D9Buffer` names a vertex or index buffer for the buffer meshes; the mesh calls copy its ranges in the device's command stream order, and MANAGED and SYSTEMMEM buffers upload their dirty range first, as a draw does. `ImportD3D9TextureVNext` copies a D3D9 texture on the GPU into an API texture, under the plugin's hash or, with `REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH`, under the hash the D3D9 path gives the image, so replacements and `rtx.conf` texture lists made for the game's own draws name it. The texture import is written fresh, since the game-port line it was to be ported from is not on this branch. `UpdateLight` and runtime-derived D3D9 geometry keys, also planned for this phase, are not part of it (design section 4.11).
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [api-vnext-design.md](api-vnext-design.md) (section 4.11, Phase 4), [RemixApi.md](RemixApi.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### The v-next calls through the bridge
32-bit plugins get the v-next API: for clients that pass version 1.5 or later, the bridge carries `CreateBufferFromData`, `ReleaseBuffer`, `CreateMeshFromBuffers`, `CreateHostBuffer`, `BufferWritten`, `UpdateMeshFromBuffers`, `SetSceneConventions`, `DescribeInstances`, `UpdateInstances`, `DestroyInstances`, `ImportD3D9Buffer` and `ImportD3D9TextureVNext`. The game's own buffers and textures cross as bridge object ids, so their bytes never cross again; `CreateBufferFromData` sends its bytes once through the data channel, and `BufferWritten` copies a host buffer's range into the shared heap on the calling thread. All calls are asynchronous, apart from a texture import that asks for the runtime's hash. Flat extension structs are forwarded as bytes on the v-next calls, and bone palettes and material overrides on instances. `QueryFormatSupport` answers from a format table shared with the runtime, which now checks its decode against it. Clients before 1.5 keep their null slots and wire format.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [api-vnext-design.md](api-vnext-design.md) (sections 6.3 and 6.6, Phase 4), [RemixApi.md](RemixApi.md), [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Remix API 1.4: scene conventions, instances by id and instance streams
Plugins can name their instances with their own ids and the engine's object identity, change parts of them in place, declare their conventions once and place many copies from one buffer. `DescribeInstances` creates or replaces retained scene entries by id; with `remixapi_ObjectIdentityEXT`, a new generation of an engine object starts a new instance without history unless it sets `INHERIT_HISTORY`. `UpdateInstances` moves and hides instances in place and rebuilds them from a kept description for material, texture transform, category and stream changes, which keeps their history. `SetSceneConventions` declares the matrix layout, front face, texture origin and, optionally, the world's axes and units; it applies only to content made through the v-next calls, so old-path content, captures and mods keep their meaning. `remixapi_InstanceStreamEXT` reads per-copy placements (matrices or position, rotation and scale) from a host-readable buffer into the existing GPU instancing path. Buffer meshes also get an asset key from their asset name. The `[SceneRetained]` line now counts the instances made and rebuilt in place, which the new testhost cases compare. The slots stay null through the bridge, and the calls are not recorded yet.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [api-vnext-design.md](api-vnext-design.md) (sections 4.6, 4.7, 4.10 and 5, Phase 3), [RemixApi.md](RemixApi.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md), [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md), [frontend-conformance.md](frontend-conformance.md)

### Bridge: QueryFormatSupport and light struct discovery
The bridge client fills the 1.2 `QueryFormatSupport` slot, which answers 0 for every format of a known use because the bridge carries no `CreateMeshFromBuffers`, and `QueryStructSupport` reports the light structs on `UpdateLightDefinition`, which the bridge forwards as it does `CreateLight`. The bridge round-trip test now always covers a skinned surface.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md), [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Remix API 1.3: deforming and skinned meshes from buffers
Buffer meshes can now change and be skinned without leaving the engine's formats: `UpdateMeshFromBuffers` reads a vertex range again from the buffers a mesh was made from (`REMIXAPI_MESH_FLAG_UPDATABLE`), and `REMIXAPI_MESH_FLAG_DEFORMING` has the runtime read it once in each frame that draws it. Both decode on the GPU and refit through the RefreshGeometryEXT path, so instances keep their history and their previous positions. Sources are host memory the plugin keeps writing (`CreateHostBuffer` and `BufferWritten`, which copies the range on the calling thread) and DYNAMIC D3D11 buffers (`REMIXAPI_BUFFER_FLAG_HOST_WRITES`). Blend weights (float, half, UNORM, with the implied-last-weight flag) and blend indices (8-, 16- and 32-bit integers, D3DCOLOR order) are decoded by a new skin mode of the interleave pass into what GPU skinning already reads, and `remixapi_InstanceInfoBonePaletteEXT` takes the bones in the engine's matrix layout and stride. The slots stay null and the palette is dropped through the bridge.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [api-vnext-design.md](api-vnext-design.md) (sections 4.4, 4.5 and 4.9, Phase 2), [RemixApi.md](RemixApi.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md), [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md)

### Remix API 1.2: meshes from buffers
Plugins can make a mesh from their own vertex and index buffers plus a layout description, instead of converting every vertex to `remixapi_HardcodedVertex` on the CPU. `CreateMeshFromBuffers` copies the ranges the submeshes read on the command stream and decodes them on the GPU (half-float, UNORM/SNORM and packed formats, scale and bias, BGRA swizzle, 16- and 32-bit indices, submesh ranges of shared buffers), and returns an ordinary mesh handle. Buffers come from host memory (`CreateBufferFromData`) or from a registered D3D11 device (`ImportD3D11Buffer`); `QueryFormatSupport` reports the decodable formats. The interleave pass gained an exact-decode branch for this; the D3D9 decode is unchanged. Three new `[SceneInput]` reasons: `bufferRange`, `unknownBuffer` and `format`. The slots stay null through the bridge.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [api-vnext-design.md](api-vnext-design.md) (section 4, Phase 1), [RemixApi.md](RemixApi.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md), [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md)

### Remix API 1.1: struct discovery
The first step of the v-next API ("describe, don't convert", `docs/api-vnext-design.md`). Two interface slots, handed only to callers that pass 1.1, tell a plugin which chained structs each function reads (`QueryStructSupport`) and which ones were skipped (`TakeIgnoredStructs`), in the runtime and through the bridge. A new inline loader retries with `REMIXAPI_VERSION_BASELINE` on 1.0 runtimes, so a 1.1 plugin still loads there with the new slots null. The 1.0 extensions (texture transform, sprite sheet, detail layers, clear coat, second texture coordinates, decal order) are listed as read.
- Tests: `test_remix_api_discovery` (new), `test_remix_api_version` (1.1 interface size).
- Docs: [RemixApi.md](RemixApi.md), [api-vnext-design.md](api-vnext-design.md)

### Docs: website and wiki
A documentation website built from the repository with MkDocs Material: wiki pages for players, modders and developers, with the existing documents in `documentation/` and `docs/` under their repository paths. Features on `dev` that are not in a release are marked as such. The Pages workflow builds with `--strict`, deploys versioned docs with mike (dev docs from `dev`), and publishes only when the repository variable `PAGES_PUBLISH` is true.
- Options: none.
- Docs: [contributing-docs.md](../wiki/contributing-docs.md)

### Dead "Highlight Legacy Materials" option removed
The developer menu's "Highlight Legacy Materials (flash red)" checkbox wrote `rtx.useHighlightLegacyMode`, which nothing in the renderer read, so it had no effect. The option and the checkbox are gone.
- Options: removed `rtx.useHighlightLegacyMode`. A stale value in a config file is ignored, and the next save of that file drops it.

### Docs: Linux build and support page
[`documentation/Linux.md`](../documentation/Linux.md) collects what the Linux cross-build is and is not (x64 `d3d9.dll` for Wine/Proton, no bridge), the packages, xwin and Wine setup, the `build-linux.sh` options, running the unit tests under Wine, running games with the build, and the known differences from MSVC builds. The README's Linux section is shortened to a pointer.
- Options: none.
- Docs: [Linux.md](../documentation/Linux.md)

### Remix API: every pNext walk stops at 64 structs
A cyclic pNext chain from an API plugin, such as one through a struct whose stack slot was reused while still linked, hung the runtime or the 32-bit bridge client in an endless walk. Every walk now stops after `remixapi_discovery::kMaxChainLength` (64) structs and logs a warning once per walk: `pnext::find`, the asset key lookup, the host texture import lookup in `CreateTexture`, the API recorder's chain, and the bridge client's material, mesh, instance and light chains.
- A cut chain counts as not containing the struct. `CreateTexture` returns `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` for one. The recorder still writes the chain terminator, and the bridge client still sends the closing marker, so recordings and bridge messages stay well-formed.
- Options: none.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Fix: a fallback FSR that cannot start moves on to XeSS, then TAA-U
The DLSS fallback picks FSR when its DLLs are found, but whether FSR starts is known only once it has tried to create its context. Where that failed (a GPU or driver that FFX rejects), the frame rendered at the output resolution with no upscaler. The runtime now remembers that it, not the user, picked FSR, and if FSR then cannot start, the upscaler moves on to XeSS, then TAA-U, with one log line. An FSR the user picked stays, with a warning in the log.
- Options: none.
- Tests: `tests/rtx/unit/test_upscaler_fallback.cpp`.

### Build: NUMOS shaders rebuild after any NUMOS shader change
The `numos_shaders` build step depended only on NUMOS's committed pass table, so after a NUMOS update that changed only `.slang` files an incremental build kept the old SPIR-V. `scripts-common/numos_shaders.py` now writes a depfile listing every file under NUMOS's `shaders/` (and the directories, so added or removed files count), NUMOS's tools, the pass table, the script and slangc, and meson hands it to Ninja.

### Remix API: sky-lit particle materials
API particles could not take the sky provider's light, because the API always created materials without the sky-lit particle flag. A material that chains `remixapi_MaterialInfoOpaqueSkyLitParticleEXT` with `skyLitParticle` true now carries it, so particles drawn with it are lit by the sky, scaled by `rtx.particles.skyAmbientScale`. It is opt-in per material, so existing API materials keep their hash, and indoor particles stay unlit by the sky. The 32-bit bridge forwards the struct.
- Options: none. The named export `remixapi_GetSkyLitParticleMaterialVersion` returns 1.
- Docs: [RemixApi.md](RemixApi.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Fix: sky light on particles
`resolve.slangh` adds the sky provider's light to sky-lit particle materials only under `RESOLVE_SKY_LIT_PARTICLES`, and nothing defined it, so such particles took only the froxel radiance cache and rendered dark against a bright sky. The geometry resolver defines it again.
- Options: added `rtx.particles.skyAmbientScale` (default 1, the sky's own light; 0 turns it off), in place of a fixed 1.0. Preset-independent: it scales an existing term and costs nothing.

### Sharpening no longer draws a black ring around the sun
The sharpening pass after DLSS, DLSS Ray Reconstruction, XeSS and TAA-U runs on the linear HDR image before tone mapping. Next to very bright pixels such as the sun, its overshoot went far below zero, which tone mapped to a black ring, and at the sun itself it could overflow the half float target. The pass now sharpens on a reversibly compressed copy of each tap, with the compression knee at the mean brightness of the 3x3 so the strength and edge detection are the same at any exposure. Undershoot is limited to an eighth of the darkest tap and overshoot to a sixteenth of the remaining headroom, NaN and infinite input taps are sanitized, and the result stays finite. HDR values, including the sun's, pass through unclamped. Sharpening of ordinary texture detail is about the same strength as before.
- Options: none changed (`rtx.sharpening`).

### Anti-culling keeps running with the free camera
Anti-culling stopped whenever the free camera was on, so everything it kept was dropped and the free camera showed only what the game drew that frame. It now stays on and still judges objects and lights against the game camera's frustum, so the free camera can look at what the game culled. With the free camera off nothing changes.
- Options: added `rtx.antiCulling.enableWithFreeCamera` (default on, a strict fix: it only acts while the free camera is on).
- Docs: [anticulling-rewrite.md](anticulling-rewrite.md), [AntiCullingSystem.md](../documentation/AntiCullingSystem.md#free-camera)

### Software OMM: one switch for GPUs without VK_EXT_opacity_micromap
`rtx.alphaBake.softwareOmmAuto` turns on software opacity micromaps on GPUs without the extension (AMD, Intel) together with the two consumers that reproduce the hardware micromap image and measured neutral on NVIDIA: visibility rays and the primary/PSR resolve skip. It does nothing on GPUs with the extension, so NVIDIA renders as before. The Opacity Micromap menu section is now shown without the extension too, with the switch in it. The gating rules moved into `rtx_software_omm.h` with a unit test (`test_software_omm`). No shader changes.
- Options: added `rtx.alphaBake.softwareOmmAuto` (default off; preset-independent, since it only acts without the extension and trades no quality).
- Measured: not on AMD/Intel yet. On NVIDIA the same consumer set under `softwareOmm=2` was scene A +0.08 ms against plain alpha testing (in-run A/B).
- Docs: [OpacityMicromap.md](../documentation/OpacityMicromap.md#gpus-without-vk_ext_opacity_micromap)

### Path Tracing: Performance: denoiser history options and the SHARC deposit limit bias
Performance mode on the NRD path trails moving shadows and lighting changes, settles too dark where bounce light is rare, and accumulates slowly after disocclusions. Three opt-in options tune the primary NRD instances in performance mode for an in-game A/B, and the SHARC option descriptions now state that the deposit limit pins cells whose bright samples are rarer than one in `maxDepositRatio` deposits near that share of the ceiling, which darkens rooms lit only through a gap. Defaults are unchanged and no shader changed.
- Options: added `rtx.ptPerformance.denoiserHistoryMs` (0, off), `rtx.ptPerformance.denoiserMinHistoryFrames` (8, applies only with the history cap), `rtx.ptPerformance.denoiserFastHistoryClampSigma` (0, off), `rtx.ptPerformance.denoiserSkipAntiFirefly` (off). Preset-independent until the A/B picks values. Descriptions of `rtx.sharc.maxDepositRatio` and `rtx.sharc.minSampleCount` corrected.
- Docs: [pt-performance-ghosting.md](pt-performance-ghosting.md), [PtPerformance.md](../documentation/PtPerformance.md)

### SCCR displacement depth matches the other modes
The same material depth and displacement factors now give the same relief depth in SCCR as in RaymarchPOM and QuadtreePOM: material depth times the world size of one texture repeat. SCCR's world-unit depth rescaled every surface to the depth it would have at `rtx.displacement.referenceWorldUnitsPerUv` (256), so a surface tiled 4 times as densely got relief 4 times as deep as in the other modes, and a stretched one shallower relief. The derivation is in [SccrDisplacement.md](../documentation/SccrDisplacement.md#depth-across-modes), and `scripts/check_pom_depth_mapping.py` checks it.
- Options: default flipped `rtx.displacement.enableWorldUnitDepth` → false. Preset-independent: it changes what a depth means, not quality.
- Migration: content tuned in SCCR mode on the old default looks different on surfaces whose texture density is not 256 world units per repeat. Add `rtx.displacement.enableWorldUnitDepth = True` to the game's `rtx.conf` to keep the old SCCR depths. Shell tracing (`rtx.displacement.shell.enable`) still always uses world-unit depth, so it matches the other modes only at the reference density.
- No shader change. With the new default, SCCR's depth scale constant is 1.
- Docs: [SccrDisplacement.md](../documentation/SccrDisplacement.md#depth-across-modes)

### Subsurface shadow rays can stop at the first hit (A/B switch)
The three shadow rays of diffusion-profile subsurface scattering searched for the closest hit, although their callers read only occlusion and attenuation; with `rtx.shadowRays.firstHitSubsurface` they stop at the first confirmed opaque hit, which should give the same image for less GPU time on occluded rays. It is a switch for a timing and screenshot A/B, after which the losing behaviour is deleted. From vidrug's pull request "Subsurface shadow rays stop at the first opaque hit".
- Options: added `rtx.shadowRays.firstHitSubsurface` (default off; dev menu Shadow / Visibility Rays, "Subsurface Shadow Rays Stop at First Hit"). Not set by the graphics presets: it trades no quality, and it is decided by the A/B.
- Cost while off: kernels without the diffusion-profile path are unchanged; the Full direct kernels read one constant per subsurface shadow ray (+0.04 % SPIR-V, no second traversal).
- Docs: [SubsurfaceShadowRays.md](../documentation/SubsurfaceShadowRays.md) (with the A/B procedure)

### Fix: decal prims of a D3D9 mesh replacement no longer share draw orders with the next decals
A D3D9 object whose USD mesh replacement has several decal prims numbered them from the object's decal rank, one step per prim, but the frontend reserved only one rank, so the prims tied with the next decals of the frame; decal prims on an object whose own draw is not a decal took a creation order outside the frame's draw order. The scene now reports the replacement's decal instances to the frontend, which reserves one rank per decal prim in draw order. The replacement itself was already built whole (2026-12-04 entry); this makes its decals stack correctly against the game's.
- Options: none.
- Tests: `tests/rtx/unit/test_decal_rank.cpp`.
- Docs: [MeshReplacementDecals.md](../documentation/MeshReplacementDecals.md)

### Fix: the pipeline cache is rewritten only when it can have changed
The background save ran whenever pipelines had been created, and a pipeline built from a cache hit counts as created, so every burst of hits rewrote the whole `.remix-pipeline-cache` file (about 158 MB in one D3D9 game, at most once per 30 s) without adding anything to it: about 3 GB of writes in a 47-minute session. The background save and the shutdown save now run only when, since the last save, a pipeline missed the cache or was created without creation feedback, when the last save failed (retried up to three times in a row at the 30 s spacing, and at shutdown), or once to restamp a file another runtime build saved (`rtx.pipelineCache.keepAcrossBuilds`). Until the cache holds data from a file this run loaded or saved, cache hits count as changes too, so a driver that reports hits on a cache that started empty still gets its file written. A cache over `rtx.pipelineCache.maxSizeMB` is still removed on purpose and not retried. The first save that changes the file still runs at once, and the per-burst summary line is unchanged.
- Options: none.
- Measured (a D3D9 game, by vidrug, different sessions): before, 14 sessions saved 68 times, 53 of them after bursts of hits only; after, 3 sessions of 19-34 minutes saved once each while 271-485 more pipelines came from the cache.
- Credit: Anton Putrin (vidrug).

### Fix: opacity micromaps are still baked late in a long session
The request filter's statistics table lost an entry only when its request passed the filter. A hash whose instances were destroyed first (a batch rebuilt with new geometry, a mesh sent again) stayed for good, and once `rtx.opacityMicromap.buildRequests.maxRequests` entries (5000) had piled up every new request was refused: no micromap was baked for the rest of the session. Entries that no candidate has asked for in 600 traced frames are now dropped, checked every 256 frames. `[OmmChurn]` reports the table's size against its cap, the entries dropped and the requests refused at the cap.
- Options: none (the `rtx.opacityMicromap.buildRequests.maxRequests` description mentions the purge).
- Measured (a D3D9 game, by vidrug, before and after in different sessions): with the table full after about 86 minutes in a vegetation exterior, micromap coverage 0 % and 55 ms a frame. With the fix the table peaked at 651 of 5000 entries in a 76-minute session that dropped 5943 stale ones, and coverage averaged 98 %.
- Credit: Anton Putrin (vidrug).

### Fix: the bridge sends every subsurface material field
The bridge serialized only the first 7 of the 12 fields of `remixapi_MaterialInfoOpaqueSubsurfaceEXT`, leaving out `subsurfaceDiffusionProfile`, `subsurfaceRadius`, `subsurfaceRadiusScale`, `subsurfaceMaxSampleRadius` and `subsurfaceRadiusTexture`. The server deserializes into an uninitialized struct, so those fields reached the runtime as stack garbage: the garbage `subsurfaceRadiusTexture` was read as a texture path, the CS thread threw ("No mapping for the Unicode character exists in the target multi-byte code page") and the game hung. Any 32-bit API host that chained the extension hit it; upstream dxvk-remix has the same serializer. The bridge now sends all five fields and frees the radius texture path, and the bridge's Remix API round-trip test checks them. Client and server ship as a pair, so the wire format change needs nothing else.
- Options: none.
- Credit: Anton Putrin (vidrug).

### VRAM diagnostics: game textures Remix still holds
The `[VramBudget]` figure "images Remix holds after the game released them" now counts D3D9 textures too; only the D3D11 frontend fed it before, so it read 0 in a D3D9 game. A D3D9 game's log now shows, without a debugger, whether app texture memory grows because Remix keeps game textures after the game released them. Images in flight count for a few frames, so the figure should stay small and flat. The D3D9 frontend also counts the textures the game holds, for the `[VramGrowth]` line.
- Options: none.

### VRAM diagnostics: a growth line the log's repeat limit does not hide
`[VramGrowth]` lines in remix-dxvk.log give the driver's device-local usage (VK_EXT_memory_budget) next to the allocator's allocated, dedicated and used bytes, every memory category, how much of the driver's usage lies outside the allocator, the D3D9 textures the game holds, and the images still alive after the game released them, with the change since the last line. A line is written whenever usage or the allocator's used bytes moved by 128 MiB, at most every 5 seconds, and once a minute otherwise. The `[VramBudget]` and `[AccelMem]` lines carry the same figures but fall to one line every 5 minutes after the first minute, so a short session that grew by gigabytes, such as one D3D9 game's 3 GB over 50 pause-menu openings, logged no category figures at all. The line needs `rtx.vramBudget.enable` (on by default) and VK_EXT_memory_budget.
- Options: none.
- Docs: [D3D9-Performance.md](D3D9-Performance.md), [RemixApi-Performance.md](RemixApi-Performance.md)

### Remix Logic: global graphs
`OmniGraph` prims under a mod's `/RootNode/logic` run as global graphs: one instance each while the mod is loaded, instead of one per replaced mesh or light. Hot reload treats `/RootNode/logic` as its own section, so adding, editing and removing a global graph takes effect without touching the rest of the mod. A global graph that targets a prim is refused, and the developer menu lists the instances as `Global: ...`.
- Options: added `rtx.graph.enableGlobalGraphs` (default off), with the checkbox Run Global Graphs in the Option Layers section.
- Docs: [RemixLogic.md](../documentation/RemixLogic.md#global-graphs)

### Remix Logic: graphs write RTX options
New components Rtx Option Write Bool, Number, Vector2, Vector3, Color3 and Color4 set one RTX option each while their graph runs, with a per-node strength and priority. The values go into in-memory layers named `Remix Logic/Option Writes` that are never saved, and are removed when the node is disabled or its graph is destroyed. Options the catalogue marks `refused` (user settings, `NoSave` options, the deny list) are refused. Graph instances now also run their components' cleanup when all graphs are cleared, which before left option layers referenced and game values set.
- Options: added `rtx.graph.enableOptionWrites` (default off), with the checkbox Allow Graph Option Writes in the Option Layers section.
- Docs: [RemixLogic.md](../documentation/RemixLogic.md#option-writes), [RemixConfig.md](../documentation/RemixConfig.md)

### Remix Logic: graphs write game values
New components Game Value Write Number, Game Value Write Bool and Game Value Write String, and Game Value Read String. A graph can now drive anything that reads a game value, such as the game grade, the sky conventions and RemixFx parameters bound to a game value, and graphs can share values under `logic.*` keys. Writes happen only when the value changes, and a component removes its key on cleanup unless another writer changed it since.
- Options: none.
- Docs: [RemixLogic.md](../documentation/RemixLogic.md#game-values), the `logic.*` row in [RemixApi.md](RemixApi.md#convention-namespaces)

### Remix Logic: the catalogue
The runtime writes `remix-logic-catalogue.json`: every graph component, every RTX option with the class of write a graph may make to it, and the game values the runtime reads, so a graph editor can offer options and keys by name instead of free text. The golden copy is `src/ogn/remix-logic-catalogue.json`; `scripts/gen_logic_catalogue.py` regenerates it without a build and `test_graph_documentation` compares it.
- Options: none. `RTX_GRAPH_WRITE_OGN_SCHEMA=1` also writes the catalogue, to `RTX_GRAPH_CATALOGUE_PATH` (default `rtx-remix/remix-logic-catalogue.json`).
- Docs: [RemixLogic.md](../documentation/RemixLogic.md#the-catalogue)

### Hot reload: a sublayer added or removed rebuilds the whole mod
A resync of the stage root `/`, which USD reports when a sublayer is added or removed, did not force the full rebuild of meshes, materials and lights that hot reload intends for it, because the root's prim path is empty and never matched. The check now tests the path itself.

### Linux build: the tools from PATH, one shader pass, a checked Wine prefix
`scripts/build-linux.sh` builds the shaders in their own ninja run first, as `build.ps1` does, so a new or removed shader variant reaches `d3d9.dll` in one build, and installs with `--no-rebuild`, so the always-stale shader step no longer runs a second time during install. The wrappers in `scripts-common/xwin` run the first `clang-cl`, `lld-link` and `llvm-rc` on `PATH` instead of `/usr/bin`, so a toolchain elsewhere (for example `/usr/lib/llvm-19/bin` on `PATH`) works. Creating the Wine prefix checks for `wineboot` and `wineserver` and stops with a message when it fails, instead of exiting silently.

### Tests: Linux fixes
`test_color_grade` compares the tone curve chart with the shader within a relative 1e-5 instead of exactly (compiler rounding differs by about 3.5e-7; a 0.5 % shoulder change still fails). `test_documentation`, `test_graph_documentation`, `test_remix_categories` and `test_particle_system_schema` find their DLLs themselves when started without arguments (`tests/rtx/unit/test_dll_path.h`). `d3d11-video` includes `<algorithm>`, and the four D3D9 test programs that failed to link with an undefined `___tracy_set_thread_name` get tracy through `util_dep`.

### Remix Logic: the runtime checks that every component is registered
At startup the runtime compares the component registry with the list in `rtx_component_list.h` and logs an error when components are missing, as in the clang-cl builds that registered none. `test_graph_documentation` checks the same count first, so a broken registry fails with a direct message. `rtx_component_list.h` now holds `kComponentCount`, which must change with the list.

### Linux build: `_MSC_VER` matches the xwin headers
clang-cl reported `_MSC_VER` 1933 to headers written for the 14.44 toolset that xwin downloads, so any header testing a version between them took the old branch. The cross file and NRD's cross-build now pass `-fms-compatibility-version=19.44`. No code in the tree tests a version in that range; the 14.44 `intrin.h`/`ammintrin.h` now declare the newer SNP intrinsic signatures.

### Linux build: a switch that misses an enum case is an error, as with MSVC
MSVC builds `libdxvk` with `/we4062`, which clang-cl accepts and ignores, so a switch missing an enum case without a `default` built on Linux and failed on Windows. The clang-cl build now passes `-Werror=switch` there. The current tree has no such switch.

### Linux build: no floating-point contraction, as with MSVC
The clang-cl cross-build (runtime and NRD) now compiles with `-ffp-contract=off`. clang folded `a*b+c` of constants as one fused multiply-add but computed the same expression at run time as a multiply and an add, so a value could differ by one ulp depending on inlining, and from the MSVC build. This made `test_color_grade` fail on Linux.
- Options: `build-win64-clang.txt` and `build_nrd.py` pass `/clang:-ffp-contract=off`.

### Remix Logic components register in clang-cl builds
Builds made with clang-cl (the Linux cross-build) registered no Remix Logic components, so every graph failed to load with unknown node types. Each component's registration is now instantiated explicitly instead of relying on MSVC instantiating unused template members.

## 2026-12-05

### Materials: sprite sheets that animate only the emissive texture
A material whose sprite sheet should play on its emissive texture alone animated every texture with the sheet, because the runtime did not read `enable_emission_animated_only`. Opaque and translucent USD materials with `inputs:enable_emission_animated_only` now play the sheet on the emissive texture only, and the other textures keep the whole UV range. API materials get the same flag through the new `remixapi_MaterialInfoSpriteSheetEXT`, chained on `remixapi_MaterialInfo`.
- Options: none.
- API: `remixapi_MaterialInfoSpriteSheetEXT` (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT`, `0x4E56000C`) with `emissionAnimatedOnly`. No version bump and no interface change; a runtime without the struct ignores it and animates every texture.
- Commits: 0ba2c8409b9 (pull request #63).
- Credit: Veitaserum4.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Linux build: job count from available RAM
`scripts/build-linux.sh` without `-j` picks one ninja job per 1.5 GB of available RAM above 8 GB, at most 16 and the CPU count, instead of one job per CPU. One job per CPU could run a 32-thread machine out of memory beside a game, and the usual manual `-j 8` left half the CPU idle in the C++ step.
- Options: `build-linux.sh -j` defaults to automatic.
- Measured (Linux cross-build, 16-core / 32-thread desktop, 60 GB, C++ step only, shaders already built): 183 s at `-j 8`, 121-127 s at `-j 12`. 12 jobs took 6-9 GB of RAM.

## 2026-12-04

### Faster builds: shader cache, one linked shader object, one-pass rebuilds, job counts from the machine
- **One build, not two.** `build.ps1` builds the `rtx_shaders` target in its own ninja run before the rest, so a shader change reaches `d3d9.dll` in one build instead of two.
- **Shader cache.** Compiled SPIR-V is kept in `%LOCALAPPDATA%\remix-shader-cache`, keyed on the compile command, the tool binaries and the content of every dependency, much like ccache's direct mode. A clean build dir, a branch switch, a second checkout or a touched but unchanged file restores variants from the cache instead of recompiling them. `compile_shaders.py` prints `shader cache: N restored, M stored`.
- **One linked shader object.** The SPIR-V is linked into `d3d9.dll` from one generated COFF object, `rtx_shaders_data.obj`, instead of hundreds of MB of `nv-xxd` hex in the headers. A shader header now holds only an `extern` declaration and the size, and is rewritten only when that shader changes. A shader edit therefore recompiles one C++ file, not the files that include 380 MB of hex. The embedded bytes are identical to the `.spv` output.
- **Job counts follow the machine.** `build.ps1 -Jobs` defaults to one ninja job per 4 GB of RAM, at most 16 and the CPU count, instead of 4. The shader step defaults to one thread per 2 GB of RAM, at most the CPU count. The old cap of 4 dates from the shaders and the C++ building together.
- **Dev builds.** `build.ps1 -Dev` builds with `-Drelease_build=false` into a separate `_Comp64<Flavor>Dev` dir. It skips the spirv-opt pass list and the second validation, so the shaders are slower on the GPU: use it for iteration, never for performance numbers.
- **Fix.** `compile_shaders.py` captures tool output through temp files, so a helper process that inherits a tool's stdout can no longer hang the build after the last shader.
- Options:
  - `build.ps1`: added `-Dev`; `-Jobs` defaults to 0 (automatic).
  - `compile_shaders.py`: added `-jobs N` (env `REMIX_SHADER_JOBS`) and `-object <path>`.
  - Cache env: `REMIX_SHADER_CACHE=0` turns it off, `REMIX_SHADER_CACHE_DIR` moves it, `REMIX_SHADER_CACHE_MAX_GB` caps it (default 8, oldest entries pruned).
- Measured (Windows, MSVC, `build.ps1`, 16-core laptop with 64 GB):

  | Build | Wall time |
  |---|---|
  | Clean, empty shader cache, `-Jobs 4` (old default) | 610 s (shaders 314 s) |
  | Clean, warm cache, `-Jobs 8` | 185 s |
  | Clean, warm cache, `-Jobs 12` | 151 s |
  | Clean, warm cache, `-Jobs 16` | 142 s |
  | Clean, warm cache, automatic (16 jobs) | 148 s |
  | No-op, including `meson install` | 21 s |

  No C3859, C1076 or slangc crash at any job count. cl.exe peaked at 8.2 GB in total at 16 jobs. A no-op build on a Linux cross-build went from a full shader rebuild to 2 s, and a shader edit to 9 s.

### NUMOS: cirrus clouds, steadier cloud and haze history, depth-aware haze upsample
NUMOS moves from 3c82892 to 41842c6 (the pin of RemixProjGroup/dxvk-remix#64). d392bd3 steadies the haze history and lighting and adds a tile depth for a depth-aware upsample of the near-field haze; the runtime now binds that tile depth in the composite, so the upsample runs. 0c58803 steadies the cloud history in motion and on weather jumps and removes the aureole on surfaces. 41842c6 adds cirrus: a thin streaked ice-cloud sheet above the other layers, drawn from a baked tiling map rather than marched, with a 22-degree halo, a faint shadow and sun dimming, a `Cirrus` weather preset appended after the existing ones, and four weather fields (enable, coverage, height, optical depth) that blend between presets like layer 2. Off by default: with it off the pass does not run, and the cloud shadow map's extra layer changes renders by at most 1/255 in about 0.002% of channels.
- Options: added `rtx.atmosphere.cloudCirrusEnable` (default off), `cloudCirrusBaseHeightMeters` (9500), `cloudCirrusCoverageMean` (0.6), `cloudCirrusOpticalDepth` (0.25), `cloudCirrusStreakDirection` (30), `cloudCirrusWindScale` (2), `cloudCirrusNoiseSeed` (1), `cloudCirrusHaloStrength` (1). Preset-independent: a look, not a quality/cost trade.
- Commits: the commit that adds this entry.

### Cirrus and cloud screen pass controls in the Sky menu
The NUMOS cirrus settings get a Cirrus section under the clouds in the Sky menu, and the weather preset editor gets a Cirrus section with the four settings that blend between weathers (enable, coverage, optical depth, height), so a game's weather presets can turn cirrus on per weather. Randomize draws coverage and optical depth (0 to 1.5) and leaves the height alone. The NUMOS cloud settings that came with the cheaper cloud screen pass get their controls under Clouds > Quality & performance: Quarter March Schedule, Skip Empty Pixels, March Ray Budget, Early Exit in Thick Cloud and Lighting LOD by Distance. Controls only; the defaults and the image are unchanged.
- Options: none added; controls for the `rtx.atmosphere.cloudCirrus*` settings and for `rtx.atmosphere.cloudQuarterMarchSchedule`, `cloudEmptyPixelSkip`, `cloudMarchRayBudgetMillions`, `cloudMarchEarlyExit`, `cloudLightingLodByDistance`.
- Commits: the commit that adds this entry.

### Live sky settings from the game (`__sky.settings`)
A game whose weather system computes its look every frame can report the NUMOS settings that follow from it (fog visibility, sunlight) through `SetGameValue("__sky.settings", "key=value;key*=factor;...")` (`*=` multiplies what the presets show, `=base` restores the user's own value over a preset, for preset looks that the game's live values replace). While `rtx.weather.gameSky` is on, they are laid over the weather presets each frame, which then fill in only what the game does not report; previewing or tuning a preset shows the preset alone. The Weather Presets window has the switch and lists the settings the game set.
- Options: added `rtx.weather.gameSky` (default off). Preset-independent: it chooses where the look comes from, not a quality level.
- Commits: the commit that adds this entry.
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md#live-sky-settings-from-the-game-__skysettings)

### Game exposure bias (`__sky.exposureBias`)
Auto exposure brings every weather to about the same brightness, so an overcast or rainy day a game draws a stop darker than sunshine looked as bright as a clear one (in one D3D11 open-world game: overcast 0.65 and rain 0.58 of the clear frame's brightness in the game, about 1.0 in Remix). A game can now report an exposure bias in stops from its own light level, `SetGameValue("__sky.exposureBias", "-0.7")`, added to `rtx.tonemap.exposureBias` by the tonemappers and pre-exposure while `rtx.weather.gameSky` is on.
- Options: none new (gated by `rtx.weather.gameSky`).
- Commits: the commit that adds this entry.
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md#live-sky-settings-from-the-game-__skysettings)

### Grazing reflection follows the material's F0
Every non-metal reflected its surroundings fully at grazing angles (a Fresnel f90 of 1) whatever its F0, so a dark rough ground seen from standing height took a grey, colourless sky sheen even where the content gives it almost no specular; lowering F0 alone did not remove it. With the option the grazing reflectance is the material's largest F0 channel divided by 0.039 (times opacity), capped at 1: unchanged at the standard 0.04 and above (painted surfaces, tiles, bright metals), proportionally less below, none at zero. Computed from the F0 every path already has, so direct light, sampled reflections, RTXDI, ReSTIR GI and PSR stay consistent; the specular albedo guide for NRD and DLSS-RR follows the same rule. Near-black metals lose part of their grazing reflection. Legacy materials with `rtx.legacyMaterial.specularLevel` below 1 lose grazing reflection in proportion; leave `rtx.legacyMaterial.fresnelGrazing` at 1 with this on.
- Options: added `rtx.opaqueMaterial.grazingFollowsBaseReflectivity` (default off), a checkbox under Host Integration (API). Preset-independent: it changes the look, not the cost.
- Commits: the commit that adds this entry.

### Over-driven game effects keep their colour
A game draws its blended effects (fire, explosions, muzzle flashes, sparks) after its own exposure, so on the physical emissive scale an over-driven coloured effect (an explosion fireball whose palette orange is scaled up 39 times) blew out to white in the tone mapper. With the new option, the brightest channel of a blended surface that emits (every blend type but the multiplicative ones) is capped at a display level for the current exposure and the other channels are scaled with it, so the fireball stays orange; effects below the cap keep their physical emission.
- Options: added `rtx.hostCalibration.exposureRelativeEmissiveBlends` (default off) and `rtx.hostCalibration.emissiveBlendDisplayLevel` (default 0.5; 1.0 is display white), in the photometer's calibration section. Preset-independent: they change the look, not the cost.
- Commits: the commit that adds this entry.

### Alpha-blended particles glow only where they are opaque
A particle with standard (or reverse) alpha blending and emission glowed over its whole card, transparent texels included, because the particle opacity approximation added the emission in full, so flaming debris showed as glowing rectangles. The game adds source x alpha, and with the new option the approximation does too. Surfaces that are hit stochastically already weight their emission by the hit chance and are unchanged.
- Options: added `rtx.emissiveFollowsAlphaBlend` (default off), a checkbox in the photometer's calibration section. Preset-independent.
- Commits: the commit that adds this entry.

### Lightning strikes from the game
A game can now trigger the sky's lightning: each new `__sky.lightningStrike` game value is one strike, optionally at a render-space position, and `__sky.lightningFromGame = 1` stops the random automatic strikes. Before, the clouds flashed at random times of their own, never with the game's own lightning. NUMOS already took a strike per frame (`FrameInputs::lightningStrike`), but the runtime set it only from the Test Strike button. Game strikes and their flashes are logged, and the first game strike counts.
- Options: none (game values).
- Commits: the commit that adds this entry.
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md#lightning-from-the-game-__sky)

### RemixFx parameters follow game values
A RemixFx effect can now bind a parameter to a game value: `param.<id>.gameValue = <key>` in the effect file, and while a plugin sets that key with `SetGameValue`, its value replaces the parameter (clamped to the declared range; the panel shows it greyed out). Post effects had no input from the game, so a game's own screen effects (an explosion's flash and radial blur, damage blur and tint) could only be tuned by hand. The game specifics stay in the effect file and the plugin; the runtime only reads the key the file names. The log names each effect switch, each parameter that starts following its game value, and, once, why an enabled effect does not run (post effects off, no passes).
- Options: none (an effect-file directive).
- Commits: the commit that adds this entry.
- Docs: [RemixFx.md](RemixFx.md#binding-a-parameter-to-a-game-value)

### A game's grade on top of the color grade
A game integration can hand its own color grading (a weather's or a location's look) to the tone mapper's grade through the `__grade.saturation`, `__grade.contrast`, `__grade.brightness` and `__grade.tint` game values, applied on top of whatever grade shows, every frame. `SetColorGrade` replaces the grade, which would override the user's preset; the game grade combines with it.
- Options: added `rtx.tonemap.gameGrade` (default off), a checkbox next to the grade preset. Preset-independent: it changes the look, not the cost.
- Commits: the commit that adds this entry.
- Docs: [RemixGradeAPI.md](../documentation/RemixGradeAPI.md)

### Game-driven RemixFx effects run on every preset
The Medium and Low graphics presets turn `rtx.postfx.enable` off, which also skipped every external effect, including effects that stand in for a game's own screen effects (an explosion's flash). With the new option, an enabled effect that follows a game value the game currently sets runs even while post effects are off; the other optional effects still follow `rtx.postfx.enable`.
- Options: added `rtx.postfx.external.runGameDrivenWithPostFxOff` (default off), a checkbox in External Effect Files. Preset-independent: it is about which effects a game needs, not a quality trade.
- Commits: the commit that adds this entry.
- Docs: [RemixFx.md](RemixFx.md#binding-a-parameter-to-a-game-value)

### Frame generation on the D3D11 host path
DLSS Frame Generation and FSR Frame Generation now work for D3D11 hosts, which presented only through a normal presenter, so selecting frame generation in the menu did nothing there and the status said the D3D11 swap chain cannot present generated frames. The D3D11 swapchain that presents Remix's output switches to the DLSS or FSR frame generation presenter when that type is selected and supported, and back when it is turned off; it presents without V-Sync while frame generation runs, keeps the Reflex present markers on the submission queue as the D3D9 path does, and presents normally if the frame generation presenter fails to start. A frame generation presenter that cannot start or cannot recreate its swap chain reports that error in the frame generation status, and the D3D11 swap chain drains and releases the FSR presenter before it idles the device at shutdown, as the D3D9 one does.
- Options: none. `rtx.frameGenerationType` now also applies to D3D11 hosts.
- Commits: the commit that adds this entry.

### DLSS under Proton for games that load our DXGI
Games that load our `dxgi.dll` (D3D11 games through the D3D11/DXGI forwarders) had no DLSS or Ray Reconstruction under Proton: Proton's NVAPI (DXVK-NVAPI) needs DXVK 2.1's `IDXGIVkInteropFactory` to find the Vulkan instance, our DXGI factory lacked it, `NvAPI_Initialize` failed, and NGX reported `NVSDK_NGX_Result_FAIL_PlatformError`, so the upscaler fell back to FSR. The factory now answers that interface with the runtime's Vulkan instance. Windows is unaffected (its NVAPI never asks for it).
- Options: none.
- Commits: the commit that adds this entry.

### The NvAPI workaround is logged once
`DXGI: NvAPI workaround enabled, reporting AMD GPU` was logged on every adapter description query. Games that query every frame filled the log with it: 84,615 of about 89,000 lines in one 12-minute log. It is now logged once per process.
- Options: none.
- Commits: the commit that adds this entry.

### Linux cross-build with clang-cl
The x64 runtime builds on Linux with clang-cl, lld-link and the Microsoft CRT and Windows SDK files from xwin, so a Linux machine can produce the `d3d9.dll` and `_output/` folder a Proton install uses. Wine runs the Windows-only shader tools, and NRD.dll is cross-built with the same wrappers. `scripts/build-linux.sh` is the entry point, and the README has the setup steps. Thanks to CR (sambow23) for the original pull request.
- Options: none. A Linux build uses the new `build-win64-clang.txt` cross file.
- Commits: the commit that adds this entry (CR's "Add native Linux clang-cl build support" plus the follow-ups that cover dev's build steps and keep MSVC behavior).

### First hit Auto traces on NVIDIA GPUs without measuring
Auto no longer runs its raster measuring windows on NVIDIA GPUs, where it already started on Trace and Trace measured cheaper. One user's GPU hung inside the raster first hit draw at the start of a 5-minute re-measurement (device lost, VK_EXT_device_fault instruction pointer fault). The raster path still runs when `rtx.ptPerformance.firstHit` is set to Raster, and other vendors still measure.
- Options: the meaning of `rtx.ptPerformance.firstHit = 2` (Auto) changes on NVIDIA GPUs; no option added or flipped.
- Commits: the commit that adds this entry.

### Fix: the raster first hit's shaders are part of the prewarm
With Path Tracing: Performance and First Hit on Auto, NVIDIA GPUs prewarmed only the traced path, so the first frame of Auto's raster measurement waited for a shader compile (7.3 s in one session). The startup prewarm now covers the visibility buffer kernels whenever First Hit can pick raster.
- Options: none. Preset-independent: it follows the mode the presets already set.
- Commits: the commit that adds this entry.

### Fix: game render targets stayed in VRAM after every pause-menu opening
The D3D9 frontend's queue of draw-call states kept a full copy of each draw it passed on, because `DrawCallState` has copy operations and no move operations, so `std::move` out of the ring copied. Each slot held its draw's textures and buffers until the ring of 6144 slots wrapped around to it, which takes thousands of frames when an API host sends most draws through the Remix API. The game's screen-sized and half-sized menu render targets that a draw had sampled (16 MiB and 4 MiB each at 2560x1600, 63 MiB at 7680x2160) therefore stayed alive after the game released them, one set per pause-menu opening. The queue's consumer now clears the slot it pops.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: ray reconstruction gets the bias-current-color mask
DLSS ray reconstruction was never given the bias-current-color mask, so its Anti-Ghost toggle (on by default) and NUMOS's sky-layer share had no effect with ray reconstruction, and emissive blended surfaces that change in place, such as an in-world UI screen, a menu cursor or a flickering sprite, left trails. Ray reconstruction now takes the mask whenever DLSS already would: with Anti-Ghost on, or while NUMOS writes the mask.
- Options: none. The ray reconstruction Anti-Ghost toggle in the developer menu now applies.
- Commits: the commit that adds this entry.

### Fix: emissive surfaces fade in volumetric fog
The composite multiplies a surface's lit radiance by the volumetric fog's transmittance, but a surface's own emission reaches the composite in the shared radiance, which it adds unfogged, so glowing signs and lamps shone through `rtx.volumetrics` fog at full strength. The primary G-buffer pass now fogs the emission of the surface a camera ray hits by the volumetric transmittance up to it, as it already did for particles in front of the surface. NUMOS haze and the depth-based fallback fog already covered emission, so neither changes.
- Options: added `rtx.volumetrics.emissionIgnoresFog` (default off), the earlier behavior, under Volumetrics, Show Advanced Material Options. The presets do not set it: it is a correctness fix with no cost.
- Commits: the commit that adds this entry.

### Post-processing: bloom follows depth of field and motion blur
The default stack order is now Depth of Field, Motion Blur, Bloom, then tonemapping, the order of common engines. Bloom ran first, so the two lens blurs blurred its halos a second time and spread them by the depth and motion of whatever lay under each halo. Bloom still runs in linear HDR on the upscaled image, before tonemapping and after the exposure meter. It does not depend on exposure, because it blends the image towards its own blur without a threshold.
- Options: default changed `rtx.postfx.stackOrder` → `depth_of_field,motion_blur,bloom,tonemapping,ntsc_vhs,lens_effects,srgb_dither`. A saved order keeps its own sequence, and Reset to Default Order in the stack panel applies the new one. The presets do not set it.
- Docs: [PostProcessingStack.md](PostProcessingStack.md)
- Commits: the commit that adds this entry.

### Fix: merged BLASes that cached buckets use stay in the pool
Frames without ray tracing, such as menus, aged the merged BLASes out of the pool while cached buckets still traced them. Such a BLAS was not kept alive for frames in flight, so it was freed under the GPU when its bucket changed, which can lose the device. Pool garbage collection and the VRAM trim now leave those BLASes in the pool.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: window glass turned opaque on the Medium and Low presets
Medium and Low turned stochastic alpha blending off, so alpha-blended surfaces such as window glass resolved as opaque primary hits and hid everything behind them. Every preset now keeps it on, as the other presets and New Vegas RTX already did.
- Options: default changed `rtx.enableStochasticAlphaBlend` → true on the Medium and Low presets.
- Commits: the commit that adds this entry.

### Fix: the RTXDI notice names the pinned commit
ThirdPartyLicenses.txt named an older RTXDI commit after the submodule moved to c04c1de. The SDK's LICENSE.txt is the same at both commits.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: mesh replacement lights on GPU-instanced draws light every placement
When an API host GPU-instances a draw (one draw, many placements) and a mod's mesh replacement for it carries lights, only the first placement got the lights. Each placement now gets its own lights. A placement keeps its light while it stays put or moves, so lights do not flicker when the host's list changes, and an unchanged list costs nothing per frame. The anti-culling light bounds cover all lit placements. Past the cap, the placements nearest the camera are lit.
- Options: added `rtx.maxReplacementLightsPerInstancedDraw` (default 256, 0 = no limit).
- Commits: the commit that adds this entry.

### Animated water no longer renders black facing the camera
Blending the two animated water normal samples could tilt the normal below the surface, so every translucent lobe rejected the ray and the pixel was black; the dark water then drove auto exposure up. The blend is now kept in the upper hemisphere (translucent and layered opaque water), and a translucent shading normal facing away from the viewer falls back to the geometry normal.
- Options: none.
- Commits: the commit that adds this entry.

### The problem notice names the one file to upload
The game integration can name the one file to attach to a bug report, such as a zip of the previous session's logs. The problem notice then shows "Upload this file: <path>" in place of the log and crash dump folders, and the problem section of the user menu gets "Show File to Upload", which opens Explorer with the file selected, and a Copy Path button.
- Options: added `rtx.faultNotice.uploadFile` (default empty, not saved, set by the game integration through SetConfigVariable; no menu control). Preset-independent: it is a diagnostic path, not a quality setting.
- Commits: the commit that adds this entry.

### The user menu's problem section is short and plain
The Problems and Logs sections of the user menu General tab are now one Help section. With no problem it is a Report a problem button (opens the newest report file's folder with the file selected, or the log folder when the game integration names no report file) and, when `rtx.faultNotice.supportUrl` is set, a Get Help button. After a crash in the previous session it says in one sentence what happened, then which file to send, with Show file, Get Help and one Dismiss. Exception details, the log and crash dump folders and the virtual file system note moved into a Details section that is closed by default. A dismissal now belongs to that crash's report, so a later crash shows again. The on-screen toast shows only the short sentences. The problem list accepts an optional third field, `id|text|details`.
- Options: added `rtx.faultNotice.supportChannel` (default empty, set by the game integration); removed `rtx.faultNotice.supportText`. Both only change menu text, so the graphics presets do not set them.
- Commits: the commit that adds this entry.

### Startup log: the effective option values cut long values
The effective RtxOption dump at startup wrote long values, such as a texture hash list of 147 KB, in full. It now writes the first 160 characters and the entry count, as the merged config dump already does; rtx.conf keeps them in full.
- Options: none.
- Commits: the commit that adds this entry.

### DLSS render size line and override warning
When DLSS or DLSS-RR picks a quality profile, the log names the render size NGX returned and the range it allows. A size far above the profile's usual scale gets a warning naming a driver-level DLSS override, which renders at native resolution whatever the Remix menu says.
- Logs: `[DLSS] <upscaler> <profile> for WxH: NGX render size WxH (allowed WxH to WxH)`, a warning when overridden.
- Options: none.
- Commits: the commit that adds this entry.

### V-Sync choice is saved
The "Enable V-Sync" checkbox was never saved, so every launch fell back to the game's own V-Sync setting, which caps 60 Hz screens at 60, 30 or 20 fps. The choice is now saved with the other user settings and wins over the game's setting. Frame generation still runs with V-Sync off and leaves the saved choice unchanged. The 60 s `[Session]` status line also names the V-Sync state.
- Options: `rtx.enableVsync` is now saved (user setting; not part of the presets).
- Commits: the commit that adds this entry.

### Fix: a pipeline cache from another runtime build is discarded, and a crash while using it drops it
A new runtime build loaded the 140 MB `.remix-pipeline-cache` the previous build had saved, and the driver's shader compiler then crashed at startup on two G-buffer pipelines; the same SPIR-V compiled cleanly with the cache moved aside. The file was checked against the GPU and driver only. Its header now also holds the runtime build (version, build tag, and the module's size and write time), and a file from another build is discarded with a `[PipelineCache] discarding the saved pipeline cache (another runtime build: saved by ..., this is ...)` line. Files saved before this change carry no build stamp and are discarded once. While loaded data is in use, `<exe>.remix-pipeline-cache.loading` marks the run; it is removed when the startup prewarm finishes, after a minute without compiles, or when the device is destroyed. A marker that another process left behind means that run ended while it compiled against the cache, so the next start discards the cache instead of loading it again.
- Cost: every runtime update compiles every Remix pipeline again (minutes on NVIDIA, much longer on some AMD drivers). `rtx.pipelineCache.keepAcrossBuilds` restores the old behavior for players who update often on a stable driver; the load marker still protects them.
- Options: added `rtx.pipelineCache.keepAcrossBuilds` (default off; Dev Settings checkbox "Keep Compiled Pipelines Across Runtime Updates"). Not part of the graphics presets: it is cache policy, not quality or performance.
- Commits: the commit that adds this entry.

### Fix: mesh replacements with decals are no longer dropped in D3D9 games
The scene rejected a whole USD mesh replacement of a D3D9 object when any of its prims was a decal or an emissive blend (`rejected: replacement: unordered`), a leftover from when such objects fell back to the old D3D9 draw path. Since that path is gone, the object and every prim of its replacement disappeared. Those prims are now built with the rest of the replacement: decal prims keep the object's decal order, one step later per decal prim in prim order, and emissive-blend prims get their billboards as on any other object.
- Options: none.
- Tests: `tools/remix_replay/d3d9v2_scenarios.sh` gains the scenario `replacement-decal`.
- Commits: the commit that adds this entry.

## 2026-11-22

### Fix: color grades could flicker black with DLSS-NR
With a grade that has negative matrix terms, such as Warm Amber, the tone curve could return a channel below zero, and the DLSS-NR fast tone mapping pass turned it into NaN in the network's input. That pass and the inverse pass now clamp to 0 to 1, and a pixel whose curve output was negative keeps its original HDR color.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: replacement lights no longer stop taking updates
Externally tracked lights (mesh replacement lights, game light replacements, retained scene lights) stopped copying updates after `numFramesToKeepLights / 2` updates, whether or not the update changed anything, so a light on a moving mesh froze and edits after a hot reload were lost. A light now only sleeps after that many updates in a row that change nothing, and any change wakes it. The comparison covers every member an update copies, not the hashes, which leave out the radiance, the volumetric scale, the light flags and the gobo. A sleeping or updated light keeps its buffer index and identity, so it keeps its temporal data.
- Options: none.
- Commits: the commit that adds this entry.

### Light gobos: flipbooks, motion and filtering, and fixes from a review
Gobos gained the full attribute set of the upstream change: aspect, wrap modes, strength, invert, alpha, color space, scrolling, rotation, shake, time offsets and flipbooks with blending and four loop modes, filtered with one anisotropic fetch from the pixel or froxel footprint and the emitter size, with a short volumetric history in the cones of animated gobos. Fixes since: one channel textures show as gray, flipbook lookups stay inside their cell at every mip, textures without mips clamp at the mip they have, gobos on game lights are upright in Z-up and left-handed worlds, and the tangent decodes as the CPU encodes it. From the review: the side of the image that is right now follows the handedness of the main camera instead of `rtx.leftHandedCoordinateSystem`, so a left-handed game needs no option, and the handedness holds while the camera is missing. Child lights of a light replacement get an upright image whichever way the game light points. Each wrap mode has its own sampler, so anisotropic taps no longer wrap to the opposite edge of a clamped, extended or mirrored image. A large emitter softens the edge of a clamped image like its content. A camera at the receiver no longer gives a NaN footprint. The debug view no longer starts the clock of a gobo that plays once before it renders, and its tooltip lists every gobo option. A light's conversion no longer allocates a gobo each frame.
- Options: none. `rtx.leftHandedCoordinateSystem` no longer affects gobos.
- Commits: the commit that adds this entry.
- Docs: [LightGobos.md](LightGobos.md), [documentation/LightGobos.md](../documentation/LightGobos.md)

### Fix: RtxOptions.md matches the runtime's documentation writer again
Regenerating `RtxOptions.md` with `scripts/gen_rtx_options_md.py` gave a different header and appended environment variable names, which the runtime's writer does not, so `test_documentation` failed. The script now writes the runtime's format.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: gobos wait for a resident texture and track its mip size
A gobo whose texture was not loaded sampled the black dummy texture, which turned its light off. The light now renders without its gobo until the texture has an image, and the gobo's mip selection follows the resident top mip every frame. The light debug view shows such a gobo as not rendered.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [LightGobos.md](LightGobos.md)

### Fix: runtime packages carry the NUMOS license and notices
The install copied only NUMOS's SPIR-V and night sky data, so binary packages had no copy of its Apache-2.0 license, its NOTICE, or the MIT notice of its community contributors. The install now also copies `LICENSE`, `NOTICE`, `THIRD_PARTY_NOTICES.md` and `licenses/` into the `numos` folder and fails if one is missing. `ThirdPartyLicenses.txt` has a NUMOS section with the notice, the contributors' license and the night sky data credits.
- Options: none.
- Commits: the commit that adds this entry.

## 2026-11-21

### Fix: a `def` light override no longer resets the light
A `light_<hash>` prim written as `def` instead of `over` took schema defaults for every attribute it did not author, so a replacement that only added a gobo put the light at the world origin with no radius, unit intensity and no shaping, and the light vanished. A light named after the light it replaces is now an override whether it is a `def` or an `over`: only its authored attributes replace the game light's values. Child lights under it still take schema defaults when they are `def`.
- Options: none.
- Commits: the commit that adds this entry.

### Lights: the debug view draws every light type, spot cones and gobos
The light debug view drew every sphere light as a plain disc, so spot lights looked like point lights, and it skipped distant and dome lights. It now draws each light type in its own color with a legend: sphere and spot emitters at their true radius, spot cones with the dashed inner edge where the softness ends, rect and disk outlines with their facing arrow and shaping cone (the rect pyramid follows the legacy and ratio scaling cone options), cylinder caps with the axis, the area a gobo projects onto at the end of a spot cone, a direction gizmo with the angular diameter for each distant light, and a panel for the dome light. An optional dashed range hint shows where a light's inverse-square illuminance falls below a threshold. The hover tooltip adds the light's source (game, replacement, externally tracked, Remix API, fallback, sky provider), intensity, inner cone angle and the gobo's texture, size, index, field of view, rotation, scale and offset. The view still draws from the render thread's snapshot, built only while the view is on.
- Options: added `rtx.lights.debugShowCones` (default on), `rtx.lights.debugShowRange`, `rtx.lights.debugRangeThreshold`, `rtx.lights.debugShowDistantAndDome` (default on), `rtx.lights.debugShowSphereLights` / `SpotLights` / `RectLights` / `DiskLights` / `CylinderLights` (default on), `rtx.lights.debugColorMode`, `rtx.lights.debugLabelMode`, `rtx.lights.debugMaxDrawDistance`, `rtx.lights.debugMaxLights` (default 1024), all debug-only and not saved, under Lighting > Light Statistics. Removed `rtx.lights.debugDrawLightHashes`, which `rtx.lights.debugLabelMode` = 1 replaces. The view is off by default, and the filters inside it default to showing everything. Preset-independent: debug only.
- Commits: the commit that adds this entry.

### Lights: gobos on spot lights
Replacement sphere lights with shaping can project a texture, a gobo, like a slide projector, authored with the `inputs:shaping:gobo:file`, `:scale`, `:offset`, `:rotation` and `:fov` USD attributes. The gobo's color multiplies the light and blocks it outside the projected texture, in every path that evaluates sphere light shaping (RTXDI, LightBVH, the NEE cache, the integrators and volumetrics). Ported from our upstream change 816f427d0 (on NVIDIA's main).
- Options: added `rtx.lights.enableGobos` (default on, since it only changes lights that author a gobo), in the Light Gobos section of the light settings. Preset-independent: it costs nothing on lights without a gobo.
- Packing: the gobo uses the sphere light's spare bytes (data0.w high half, data2) and flag bit 3. Flag bits 1 and 2 (view model, distant light cloud shadow) are unchanged.
- Not applied: NUMOS froxel local-light injection evaluates the shaping cone itself and lights a gobo light as a plain spot.
- Commits: the commit that adds this entry.
- Docs: [LightGobos.md](../documentation/LightGobos.md)

### Weather Presets window redesigned
The Weather Presets window was cluttered: about twelve rows of global controls sat above the presets, every setting was listed whatever a preset overrode, and sliders stretched across the window. The window now has a one-line header (folder, unsaved count, Save, Reload, and Files & seeds, which shows the seed and file tools in tabs), a status strip (game weather, the preset bound to it, what shows, Follow game weather, Ease, the preset without a game weather, and a Look... menu for tuning and saving the current look), and a resizable split between the preset list and the editor. The editor lists only the settings the preset overrides, by section with a count in each header, as label, fixed-width value and an x that removes the override; Add setting... searches the rest, and Show all settings lists the inherited ones dimmed, where a click overrides one. The name renames on a click, the weathers show as chips, and Save as new file moved to a menu. Presentation only: the same preset data, file format and behavior.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md)

### NUMOS: separate star, moonlight and moon disc brightness
Night Gain scaled the stars, the Milky Way and the moons by one factor, and the moons and stars were lit by the sun after Sun Intensity and a weather preset's sun illuminance, so raising the stars blew out the moon and raising the sun brightened the night. The whole night sky is now lit by a fixed reference sun (the default sun), and three gains on top of Night Gain set the stars and Milky Way, the moonlight, and the visible moon discs apart. They fade in through twilight like Night Gain and leave daylight unchanged. Exposure follows the moonlight, not the discs. The look at default settings is unchanged; a config with a non-default Sun Intensity or sun illuminance gets a different night (a brighter sun no longer brightens it), which the new gains make up for.
- Options: added `rtx.atmosphere.starGainStops`, `rtx.atmosphere.moonlightGainStops`, `rtx.atmosphere.moonDiscGainStops` (stops, default 0), in the Sky > Night tab and the user menu's night page.
- Commits: the commit that adds this entry (NUMOS submodule bump and menu rows).

### Fix: D3D9 suite fails hung and crashed runs
`tools/remix_replay/d3d9v2_scenarios.sh` passed a run's "the run finishes" check whenever the testhost had printed "frames done", so a run that then hung until the timeout, was killed or exited with an error still counted as finished. The run step now records the testhost's exit code (and a timeout) in the run's `out-` file, and the check also requires exit code 0.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: NUMOS sky panel note overlapping the first control
While a weather preset was showing, the note that its settings are set by the preset was drawn inside the Sky section's tab bar, so it overlapped the first control of the open tab (Sun Intensity on the Sky tab). The note and the shader load warning now sit above the tab bar.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: weather preset Sunlight strength stuck at zero
In the weather preset editor, a color-and-strength row such as Sunlight split its value into a color and a strength, so a strength of 0 stored black and lost the color, and no later strength could bring the light back. The row now keeps its last nonzero color (white if it never had one) and builds the value from it, so raising the strength from 0 restores the light with its hue.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: bridge CreateMesh hang with a mesh extension
The bridge client's `CreateMesh` walked the `pNext` chain without advancing, so any mesh created with a non-null `remixapi_MeshInfo::pNext` hung the game. It now drops each mesh extension with a warning and sends the mesh.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md)

### Fix: bridge skinned meshes
The bridge client sized a skinned mesh's blend weights and blend indices as `count * bonesPerVertex * vertexCount`, but the API's counts are already the totals, so it read far past the plugin's arrays and could crash or send garbage. It now sends exactly `blendWeights_count` floats and `blendIndices_count` indices, so skinned meshes work through the bridge.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md)

### The frame generation dropdown is the only frame generation switch
The dropdown could show FSR while FSR frame generation stayed off with the status "selected but inactive": it wrote the hidden `rtx.fsrfg.enable` switch on the derived-settings layer, so a saved `rtx.fsrfg.enable = False` in `user.conf`, a stronger layer, won. Both hidden switches are removed, and `rtx.frameGenerationType` alone decides whether DLSS or FSR frame generation runs. Every status other than active or off now names its reason in the menu and logs it once per change as a `[FrameGen] status:` line: not supported (with the missing DLL, the NGX reason or the missing queues), failed (with the error from the log), off for the session after repeated prepare failures, waiting for the swap chain or the frame generation presenter, paused while presents have no ray-traced frame, and the D3D11 swap chain, which cannot present generated frames.
- Options: removed `rtx.dlfg.enable` (env `RTX_DLFG_ENABLE`) and `rtx.fsrfg.enable` (env `RTX_FSRFG_ENABLE`). Use `rtx.frameGenerationType` (env `DXVK_FRAMEGEN_TYPE`) instead. Stale values in a config file are ignored, and the next save of that file drops them.
- Commits: the commit that adds this entry.

### Light debug view no longer crashes
Turning on `rtx.lights.enableDebugMode` could crash at once, most often with Remix API lights. The view read lights through pointers into the light tables from the UI thread while the render thread freed and rebuilt them: garbage collection erased lights after the list was built, and the light prepare rebuilt the list and replaced API lights without the lock. The render thread now copies what the view shows into a list of plain values at the end of the light prepare, only while the view is on, and the view reads only that copy. The lock that the render thread held from the first light added in a frame until garbage collection is removed, and the light clear that a light settings change in the menu triggers is now queued for the render thread's next light prepare.
- Options: none.
- Commits: the commit that adds this entry.

### FSR frame generation no longer races device teardown at quit
About one quit in four with FSR frame generation logged `waitForIdle: Operation failed`, because the device was idled while the FFX proxy's present thread could still be presenting. The swapchain now drains and releases the FSR presenter before it idles the device, every device idle waits for the proxy's queued presents, and the frame generation object waits for them before destroying its contexts.
- Options: none.
- Commits: the commit that adds this entry.

### RemixFX effect states and parameters apply live
`rtx.postfx.external.effectEnabledStates` and `rtx.postfx.external.effectParameterValues` were read only when effects loaded, so a mod that set them through the Remix API's config call, or a config file change, did nothing until the next reload. A change now applies to the loaded effects at the end of the frame it is set in, with parameter values clamped to their bounds as at load. The unused `RtxExternalEffects::setParameter` is removed.
- Options: none added. The two options now have change callbacks.
- Commits: the commit that adds this entry.
- Docs: [RemixFx.md](RemixFx.md), [RemixFx-Shader-Guide.md](../documentation/RemixFx-Shader-Guide.md)

### FSR or XeSS instead of TAA-U where DLSS is unsupported
When DLSS is the selected upscaler (the default) but the GPU cannot run it, Remix now picks FSR, then XeSS, then TAA-U, whichever runs first, instead of always falling back to TAA-U. An upscaler the user picked other than DLSS is left alone. The Auto graphics preset on non-NVIDIA GPUs sets the FSR and XeSS presets to Performance, which matches the 0.5 resolution scale it already sets for NIS and TAA-U.
- Options: none. Auto preset on non-NVIDIA GPUs now also sets `rtx.fsr.preset` → 1 (Performance) and `rtx.xess.preset` → 1 (Performance).
- Commits: the commit that adds this entry.

### FSR frame generation turns off when its prepare pass keeps failing
A failed prepare dispatch counts as a present without inputs again, so frame generation is configured off after a few failures instead of showing every real frame twice. After 30 failures in a row it stays off for the rest of the session, with one log line and an "off" status in the frame generation menu. The user's config is not changed.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: light updates through the bridge
32-bit plugins can now update their lights in place: the bridge forwards `UpdateLightDefinition` (with every light shape, as `CreateLight` does) and `AutoInstancePersistentLights` to the server, which calls the runtime with the light's runtime handle, so the light keeps its identity instead of being destroyed and re-created. Both were client stubs, and `UpdateLightDefinition` returned `GENERAL_FAILURE`. Two bridge commands are added, so the bridge client and server must come from the same build.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md), [RemixApi-Migration.md](RemixApi-Migration.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Fix: Remix API begin-scene callback fires every frame on the D3D9 host path
When a plugin registered the game's own D3D9 device, the begin-scene callback fired only on the first frame, because only the API's `Present` and `RenderD3D11` ended the frame. The device's own `Present` now ends it too, so the callback fires on the first submission of every frame. Hosts that present through the API see no change.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Fix: Remix API Shutdown keeps the game's D3D9 device
`Shutdown` released a registered D3D9 device until it was destroyed, and its `IDirect3D9Ex` too, also when a plugin had registered the game's own device, so the game crashed on its next call. It now does that only for a device made through the API's `IDirect3D9Ex` (`Startup` or `dxvk_CreateD3D9`), and for any other device releases only the reference that registering took.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md), [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md), [RemixApiChangelog.md](../documentation/RemixApiChangelog.md)

### Release packages ship the D3D11 and DXGI forwarders
CI builds the runtime with the D3D11 and DXGI modules, and the x64 package has `d3d11.dll` and `dxgi.dll` in a `d3d11-forwarders` folder, so Remix API plugins for D3D11 games can use a release build. They are not next to `d3d9.dll`, because any D3D11 game that finds them in its folder runs its D3D11 calls through Remix, so a plugin's install copies them in on purpose. The x86 package does not have them.
- Options: none. The meson defaults stay off for local builds. `build_common.ps1`'s `PerformBuild` takes `-ExtraMesonArgs` for CI.
- Commits: the commit that adds this entry.
- Docs: [RemixApi-Migration.md](RemixApi-Migration.md#47-the-d3d11-host-path), [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md#d3d11-host)

### Fix: release packages ship the NUMOS data and the crash handler
The CI packages left out the `numos` folder (the NUMOS shaders and night sky data) and `crashpad_handler.exe`, which the runtime loads from the folder that holds `d3d9.dll`, so a release build ran without NUMOS shaders and could not write crash dumps. The x64 package has both next to `d3d9.dll`, and the x86 package has both in `.trex`.
- Options: none.
- Commits: the commit that adds this entry.

## 2026-11-18

### Remix API: second texture coordinate set and detail layers
API meshes can carry a second texture coordinate set (`remixapi_MeshInfoSecondaryTexcoordEXT`), and opaque materials can read a detail normal map and a masked albedo, roughness and metallic layer with it (`remixapi_MaterialInfoOpaqueDetailLayersEXT`), for surface detail that is mapped apart from the base material, such as tiled detail normals, wear or grime. A vertex colour channel can weight the layers per vertex (`remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT`): it scales the detail normal, and it sets a per-vertex threshold that reveals the layer mask with an adjustable soft edge, `smoothstep(t - e, t + e, m)` with `t = (1 - w)(1 + 2e) - e` and `e = layerMaskEdgeWidth / 2`, so a weight of 0 shows none of the layer and 1 shows all of it. The set rides in the vertex padding, so meshes and materials without it read no extra data and keep their hashes.
- Options: none. The named export `remixapi_GetSecondaryTexcoordVersion` returns 2.
- Commits: the commit that adds this entry.
- Docs: [SecondaryTexcoordLayers.md](../documentation/SecondaryTexcoordLayers.md), [RemixApi.md](RemixApi.md)

### Remix API: clear coat and pearlescent materials
Opaque API materials can have a clear coat, a second dielectric GGX specular lobe over the base that every lighting path samples and evaluates, and a pearlescent albedo shift towards grazing angles (`remixapi_MaterialInfoOpaqueClearCoatEXT`), for layered materials such as lacquered or coated surfaces. The coat's reflection is part of the specular signal, and the denoisers' roughness blends towards the coat's. Materials without the struct render as before: every coat path is a branch on a coat weight of exactly 0.
- Options: none. The named export `remixapi_GetClearCoatMaterialVersion` returns 1.
- Commits: the commit that adds this entry.
- Docs: [ClearCoatMaterial.md](../documentation/ClearCoatMaterial.md), [RemixApi.md](RemixApi.md)

### Best-light sampling stays on with DLSS-RR
The Ray Reconstruction path tracer preset turned off RTXDI best-light sampling (`rtx.di.enableBestLightSampling`), which feeds the previous frame's strongest nearby light into initial sampling. It now keeps the option's value (default on), so direct lighting under DLSS-RR has less noise from scenes with many lights. This changes the image with DLSS-RR, and the best-light pass and its illuminance buffers now run with RR as they do with NRD. Port of upstream `35a52d5ca`.
- Options: the Ray Reconstruction preset no longer sets `rtx.di.enableBestLightSampling` to false.
- Commits: the commit that adds this entry.

### Fix: frame generation while the window has no swap chain
With DLSS frame generation on, minimizing the window left the frame generation presenter creating backbuffers with a zero extent and an undefined format and handing them out. While the window has no swap chain it now holds no backbuffers, reports no images, and reports the swap chain out of date on acquire, like the regular presenter. Port of the frame generation part of upstream `33ef09e0e`; the rest was already in `d5fa4e2a5`.
- Options: none.
- Commits: the commit that adds this entry.

### Particle drag independent of frame rate
Drag scaled velocity by `1 - k * dt` each frame, so the same effect slowed down differently at different frame rates, and strong drag at a low frame rate stopped particles in one frame. Drag is now integrated exactly over the step (velocity retention `exp(-k * dt)`), together with gravity, turbulence and attractor acceleration, so velocity and travel are the same however the elapsed time is split into frames. Effects with strong drag may travel farther than before. Effects without drag move as before. Port of upstream `693b787e2`.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: particles gain no spurious velocity on collision
Particle collisions estimated the surface's velocity from two G-buffer reads of the same frame, which gave colliding particles velocity the surface never had. Collisions now treat the surface as static. Particles behind the previous camera, or with an invalid reprojection, skip the collision test instead of reading a wrapped pixel. Port of upstream `1541c0fd2`.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: G-buffer screenshots in scenes without subsurface materials
The debug G-buffer screenshot also wrote the two subsurface buffers, which exist only while the scene has subsurface or thin opaque materials, so it handed a null image to the screenshot code in every other scene. It now skips buffers that are not allocated. Port of upstream `07f5c6b37`.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: bridge MultiplyTransform and state block capture
The bridge client multiplied `MultiplyTransform` into its own state in the wrong order and never sent it to the server, so bridged games that use it rendered with stale transforms. The client now computes the server's product, sends the call, and forgets that transform in the sent-state cache. Like the runtime, it applies the multiply to the device state even while a state block is recorded. Also fixed: state block capture flags for sampler states were set one slot off, a reset device read its depth enable from the released swapchain, and the client's `D3DRS_POINTSIZE_MAX` default is the D3D9 default of 64. The runtime's `MultiplyTransform` now validates its arguments and marks the transform and texture transform state changed, as `SetTransform` does. Port of upstream `f963a4455`.
- Options: none.
- Commits: the commit that adds this entry.

### Remix API: interface copy sized by the caller's version
`remixapi_InitializeLibrary` copied the whole `remixapi_Interface` into the caller's table, so once a minor version appends a function pointer, an older caller's smaller table would be overrun. The runtime and the bridge client now share one version table (`src/util/util_remix_api_version.h`) and write only the prefix the caller's version knows. All accepted versions (0.1000.x and 1.0.x) know the whole current table, so nothing changes for existing callers. The bridge also zero-initializes struct fields it does not forward. Port of upstream `4ea991be3`, with our own version table.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApiChangelog.md](../documentation/RemixApiChangelog.md), [RemixSDK.md](../documentation/RemixSDK.md#extensibility)

### Fix: external presenter frame latency
The external presenter, which hands frames to an out-of-process viewer such as an editor, never waited on frame latency, so the runtime could run far enough ahead to reuse a frame's resources while the GPU still used them and crash. It now caps frames in flight one below the per-frame resource count and waits and signals like the windowed swapchain. Port of upstream `159afc39b`.
- Options: none.
- Commits: the commit that adds this entry.

### RTXDI moved to c04c1de: volumetric NEE page-fault workaround
A texture fetch in divergent control flow in the RTXDI volumetrics' `evalVolumetricNEE` page-faults the GPU in ray query compute kernels on NVIDIA drivers (NVBUGS 7020086). The SDK at `c04c1de` makes every lane fetch from a valid coordinate. The submodule stays unmodified; only its pin moves. Port of upstream `d22f9608c`.
- Options: none.
- Commits: the commit that adds this entry.

### Bridge server runs at high QoS
Windows gives the highest QoS to the process that owns the foreground window, which is the game, so the bridge server's threads could land on efficiency cores while the game waited on them. The server now opts out of execution speed throttling. Port of upstream `10b605850`.
- Options: none.
- Commits: the commit that adds this entry.

## 2026-11-15

### Cheaper NUMOS clouds
The cloud screen pass splits the quarter march into a march-only pass, a rebuild with no march compiled in, and a fallback that marches only the silhouette pixels no fresh sample covers, so the march's registers no longer set the occupancy of every resolved pixel. Empty pixels skip the history reprojection, rays with no cloud span skip the per-ray setup, the detail noise reads mips by footprint, and the lighting LOD threshold grows with distance past 20 km. Moves NUMOS to 079c035, which also brings the magnifier-lens clouds (inactive without a host that sends lenses).
- Options: added `rtx.atmosphere.cloudQuarterMarchSchedule` (default 2, the split path; its image matches the one-pass path exactly), `rtx.atmosphere.cloudEmptyPixelSkip` (default on), `rtx.atmosphere.cloudLightingLodByDistance` (default on), `rtx.atmosphere.cloudMarchRayBudgetMillions` (default 0, off) and `rtx.atmosphere.cloudMarchEarlyExit` (default off); default flipped `rtx.atmosphere.cloudDetailLodMode` → 2.
- Measured: NUMOS viewer at 2560x1600, cloud pass 12-30% cheaper across clear, storm, overcast, layer 2, under-deck, in-deck, lens and flying views; confirmed in New Vegas.
- Commits: the commit that adds this entry.

## 2026-11-14

### Fix: texture grid thumbnails that open no menu
A texture thumbnail's button took its ImGui ID from the texture's image view alone, so thumbnails that share an image view were one widget, and clicking one of them could open no texture menu. Each button is now scoped by its texture hash.
- Options: none.
- Commits: the commit that adds this entry.

### Fix: small particles in large world units are no longer dropped
The particle geometry pass dropped every particle under 0.1 authored units, assuming the authored unit is a centimetre. With `rtx.sceneScale` 1 in a game whose unit is a metre that is 10 cm, so snowflakes and raindrops never showed. The guard now drops only degenerate sizes, and the existing screen-space test decides visibility.
- Options: none.
- Commits: the commit that adds this entry.

### Particle screen-size cull as an option
Particles under a fixed 2 pixels of the render resolution were not drawn. An upscaler halves that resolution in its performance modes, so small particles such as snowflakes vanished within a few metres. The threshold is now an option with a menu control.
- Options: added `rtx.particles.minScreenSize` (default 2, the previous fixed value). Preset-independent: the right value depends on a game's particle sizes rather than on the GPU, and the default keeps the previous behaviour.
- Commits: the commit that adds this entry.

## 2026-11-11

### Weather Presets window easier to read
The preset settings are laid out as a table of override tick, label and control, with the label column as wide as the longest label, so no label is cut off. Settings a preset does not override show their value at full opacity in a secondary text color on a faint field instead of at half opacity, hints and status lines use that secondary color instead of the disabled one, the preset list sizes to its names with the share percentage in its own right-aligned column, and the color rows are spelled "color". Presentation only: the same controls, behavior and preset file format.
- Options: none.
- Commits: the commit that adds this entry.

## 2026-11-10

### Performance log: the present-wait gap is idle time, pauses close the window, present options apply from the first present
- `PresentGateGap`, the GPU idle time between the early pre-gate submit and the rest of the frame while `rtx.present.presentWaitPacing` waits for the previous present, was sorted in among the GPU stages of the `[PerfGpu]` line, so it read as Remix GPU work. It now follows the stage list as `| GPU idle, not in gpuRemixMs (p50/p95/max/avg ms): PresentGateGap=...`.
- With `rtx.profile.detailedLogging`, a gap of more than 5 s between two ray traced frames (an unfocused window, a dialog, a debugger) was booked as one frame, which turned a window's average into a few fps. Such a gap now logs `[PerfFrame] no frame for N s before frame F ...`, logs the frames before it as a short window, and starts a new window without the pause.
- The `rtx.present.*` values (pacing, queue limit, gate wait, trace CSV) and the option-read globals were copied to the present path and the submission thread only inside a ray traced frame, so menus and loading screens ran without them. The copy now runs on every Remix present.
- Options: none. The `rtx.present.presentWaitPreGateFlush` description says where the gap is reported.
- Commits: the commit that adds this entry.

### Fix: the startup prewarm compiles the SHARC pipelines the frames use
The prewarm ran before the opacity micromap support was recorded, so it registered every SHARC update and query pipeline without the micromap flag while the frames bind them with it. On a cold pipeline cache the first 3D frames then waited for some of them and compiled the rest in the background. Micromap support is now recorded before the prewarm, and the integrate indirect prewarm reads the micromap state through the same getter as the frame. A thread that loses the race to create a shader now returns the winner's object, so pipelines registered for it still match. Ray tracing pipeline creation lines name every distinct shader of the pipeline and mark micromap pipelines, and the first-frames report adds `[ShaderPrewarm] missed by the prewarm:` with the first 64 late compiles and whether the frame waited for each.
- Options: none.
- Commits: the commit that adds this entry.

### Path Tracing: Performance
A new mode, Path Tracing: Performance (`rtx.ptPerformance.enable`), runs path tracing at a lower cost: indirect paths take one bounce that ends in the SHARC radiance cache, with one more bounce on a cache miss, the first hit is traced or rasterized, whichever measures cheaper, and with DLSS Ray Reconstruction only part of the pixels are shaded each frame. Rays still trace shadows, reflections and indirect light. The mode resolves everything in code and writes no other option, so turning it off restores the preset's settings. It also turns the NEE cache off and runs lean indirect kernels (a new LeanLightSampler level for frames without the NEE cache, as ray tracing pipelines and as Ray Query compute shaders), samples direct light with fewer candidates and a local shadow cull under the sun, updates the SHARC cache at an adaptive interval, and denoises direct and indirect light with one NRD instance.
- Presets: Ultra and High switch the mode off, Medium, Low and a new Very Low preset (Low's values) switch it on, on every GPU vendor and with or without Ray Reconstruction. No preset writes the mode's tuning options. Auto selects Medium, or Low on NVIDIA GPUs older than Ampere, on other vendors' GPUs and on Ampere GPUs with 8 GB of video memory or less, so it no longer selects High. Very Low biases the DLSS Auto profile two steps toward performance, as Low does.
- Options: added `rtx.ptPerformance.enable` (default off, set by the presets, also in the user menu), `firstHit` (0 Trace, 1 Raster, 2 Auto, default 2), `samplingRate` (0.228) and `samplingRateResolutionExponent` (0.83), `indirectBounces` (1), `cacheMissExtraBounce` (on), `cacheUpdateInterval` (1), `cacheUpdateAdaptive` (on), `cacheUpdateRelaxHitRatio` (0.9), `indirectAlphaAsOpaque` (off), `indirectAlphaOpaqueDistance` (4 m, off NVIDIA only), `indirectSimpleShading` (off), `indirectRayMaxDistance` (0, off), `secondaryMipBias` (2), `lightCandidates` (2), `localShadowCullRatio` (0.02), `reducedDirectLight` (on), `reducedVolumetrics` (off), `combinedDenoiser` (on), `reducedDenoiser` (off), `rasterAlphaTest` (on), `rasterBlendedAsCutout` (on), `rasterOcclusionCulling` (on) and `rasterLogIntervalFrames` (0), all `rtx.ptPerformance.*`, and `rtx.lightSampling.bvhLocalShadowCullRatio` (default 0, off) for the shadow cull outside the mode. `rtx.graphicsPreset` gains 6: Very Low.
- Logs and debug views: `[PtPerformance]` lines for the indirect path, first hit Auto's choice and cache update interval changes. The `[SceneStats]` line gains the mode's state, the first hit path, the sparse rate, the bounce limits, and the cache hit, extra bounce and miss reason shares. Debug views 915 and 916 show the raster first hit's coverage and its validation against a traced camera ray.
- Commits: the commit that adds this entry.
- Docs: [PtPerformance.md](../documentation/PtPerformance.md)

### SHARC on every GPU vendor by default
Every graphics preset now selects the SHARC radiance cache on any GPU with its device features (`shaderInt64`, `shaderBufferInt64Atomics`, `shaderFloat16`, 16-bit storage, `rayQuery`), as upstream does, instead of on NVIDIA only. GPUs without them keep ReSTIR GI. Off NVIDIA, the SHARC update and query always run as compute kernels with inline ray queries, whatever `rtx.renderPassIntegrateIndirectRaytraceMode` says, so no ray tracing pipeline runs the cache there. On NVIDIA, Ray Query mode runs them through their ray tracing pipelines, as it already does for the indirect integration. `rtx.sharc.indirectFromCache` integrates indirect light with SHARC whatever `rtx.integrateIndirectMode` says, without writing that option, so presets and user settings keep their values.
- Options: added `rtx.sharc.indirectFromCache` (default off, "Indirect Light From Radiance Cache" in the developer menu). Default changed: the graphics presets set `rtx.integrateIndirectMode` to SHARC on AMD, Intel and other GPUs with the features. `rtx.integrateIndirect.rayQueryComputeKernel` also covers the SHARC kernels.
- Logs: the device feature dump lists `shaderBufferInt64Atomics`, `shaderFloat16`, `storageBuffer16BitAccess` and `uniformAndStorageBuffer16BitAccess`. `[RTX] SHARC is not supported: the device lacks <feature>.` names the missing feature, and `[RTX] Graphics preset indirect lighting:` names the path.
- Not covered: a 64-bit atomics fallback for GPUs without `shaderBufferInt64Atomics`. Not yet run on AMD or Intel GPUs.
- Commits: the commit that adds this entry.
- Docs: [SharcRadianceCache.md](../documentation/SharcRadianceCache.md)

### Deferred uploads for deforming geometry
Updated vertex-captured and rewritten meshes queued their vertex copy or interleave dispatch in the middle of the game's draws, and each one ended the game's render pass, so the next draw started it again. With the option on, those writes are recorded together at the start of scene preparation and again before the BLAS builds, which is before anything reads the buffers on the GPU. Smooth-normal, Remix-skinned and history-invalidating updates still write at once.
- Options: added `rtx.deferVertexUploads` (default off). Preset-independent: the traced result is the same.
- Measured: Cry of Fear (D3D9, vertex-shader skinning, ~415 updated meshes per frame) on an RTX 3080 and Ryzen 7 7700X, in-run A/B over 30 s windows: 52.7 → 82.1 fps, GPU busy 19.0 → 12.2 ms per frame, render thread 10.1 → 8.6 ms, frame time p99 22.4 → 15.9 ms.
- Commits: the commit that adds this entry.

### Cached legacy default material
`LegacyMaterialData::createDefault` ran once per legacy draw and called eleven setters, each of which re-sanitizes and rehashes the whole material. It now keeps the built material per thread and rebuilds it only when one of the `rtx.legacyMaterial.*` options it reads changes.
- Options: none.
- Measured: Cry of Fear on an RTX 3080 and Ryzen 7 7700X, separate runs in the same scene: render thread 11.8 → 11.4 ms per frame (the function held 6.3% of render-thread samples before).
- Commits: the commit that adds this entry.

### Smooth normals on skinned geometry
Geometry in the smooth-normals texture category that Remix skins itself lost its smoothing: the smooth normals were generated from the bind pose, and the skinning pass then overwrote every normal. They are now generated after skinning, on the skinning context and from the skinned positions, so they follow each new pose. Unskinned geometry is unchanged.
- Options: none.
- Commits: the commit that adds this entry.

## 2026-11-06

### Remix API plugin guide
A step-by-step developer guide for writing a game plugin or wrapper against the Remix API: the 64-bit and bridge ways in, version negotiation, the hosting modes, a first frame, materials, textures, skinning, categories, lights, retained instances, config variables, identity and history, debugging, mods and the threading and lifetime rules. A new `examples/remixapi/first_frame.c` is the guide's complete first frame. `RemixApi.md`, `RemixSDK.md`, `RemixApi-Migration.md` and `api-host-path-migration.md` now match the code on light persistence and updates, material replacement keys, `dxvk_RegisterD3D9Device`, `dxvk_GetSharedD3D11TextureHandle`, `SetConfigVariable`, the version rule and what the bridge forwards.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi-Plugin-Guide.md](../documentation/RemixApi-Plugin-Guide.md), [RemixApi.md](RemixApi.md)

### RemixFX shader guide
A developer guide for people new to RemixFX: setup, a first effect explained line by line, scene inputs, passes, history and file textures, porting from ReShade, debugging, performance, shipping precompiled SPIR-V, and control through the Remix API. A new `vignette` example is the guide's first effect. `RemixFx.md` now matches the loader on unlisted metadata failures, compiler search, defines, include paths, rebuild granularity, error prefixes and when the persisted options are read, and `lut_color_grade` states that it indexes its LUT with linear values.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixFx-Shader-Guide.md](../documentation/RemixFx-Shader-Guide.md), [RemixFx.md](RemixFx.md)

## 2026-11-03

### Device loss on the first ray-traced frame with Ray Query indirect integration on NVIDIA
With `rtx.renderPassIntegrateIndirectRaytraceMode` = 0 (Ray Query) and an indirect mode other than SHARC, the indirect integration ran as a compute shader, and that dispatch faulted the device on its first frame (a read of an invalid address, the same address every run) on an RTX 5080 Laptop, while the ray generation shader built from the same code (mode 1) runs clean. The SPIR-V of the two kernels is identical apart from the execution model, and so are their descriptor sets, so the fault is in the driver's compute path, not in the kernel. On NVIDIA GPUs, Ray Query mode now traces the same ray query kernel as a ray generation shader; other GPUs keep the compute kernel. The non-NVIDIA presets select ReSTIR GI with Ray Query, which is this path.
- Options: added `rtx.integrateIndirect.rayQueryComputeKernel` (default off; on, NVIDIA runs the compute kernel again).
- Commits: the commit that adds this entry.

### Device loss in the temporal passes: stale surface indices no longer reach the previous frame's TLAS
A hit on the previous frame's TLAS is resolved through the previous-to-current surface index mapping, which was built from each instance's stored previous index. That index goes stale while an instance is out of the surface table (hidden, culled or toggled), and when the instance returned it took over the mapping entry of the instance the previous TLAS really has at that index, so those hits read another instance's surface and material records, decoded with the wrong layout, and the garbage texture and sampler indices faulted the GPU. The mapping now accepts an index only when the previous frame's table held that instance there, a stored index is cleared on every frame the instance is out of the table, and the visibility shader reads a previous-TLAS hit's material with the record's own type. With `rtx.accelIncrementalSelfCheckFrames` on, stale indices are reported as `[SurfaceMappingCheck]`.
- Options: none added.
- Commits: the commit that adds this entry.

### The previous frame's TLAS can be kept out of the temporal passes
RTXDI temporal bias correction and the denoiser gradients trace visibility rays against the previous frame's TLAS when ray reconstruction is off; `rtx.accel.usePreviousTlas` turns that off, so those rays trace the current TLAS from the previous positions, which is what they already do with ray reconstruction on.
- Options: added `rtx.accel.usePreviousTlas` (default on, the previous behavior).
- Commits: the commit that adds this entry.

### A refit-limit rebuild never lands in a BLAS the previous TLAS references
With `rtx.maxBlasRefitsBeforeRebuild` set, a per-geometry BLAS that reached the limit was rebuilt in place, while the previous frame's TLAS, which the temporal passes still traverse, referenced it. The rebuild now goes into a fresh BLAS like every other full build. With `rtx.accelIncrementalSelfCheckFrames` on, a full build into any BLAS the previous frame's TLAS references is reported as `[AccelGuard]`.
- Options: none added; `rtx.maxBlasRefitsBeforeRebuild` keeps its default of 0.
- Commits: the commit that adds this entry.

### Device-loss diagnostics on NVIDIA without Aftermath
The VK_AMD_buffer_marker pass markers and the VK_EXT_device_fault report, which other GPUs always get, can be turned on for NVIDIA GPUs, and the report names the buffer that holds or recently held each faulting address, from a registry of buffer device addresses kept while the option is on. The `[GpuStall]` line after a long fence wait no longer calls it a recovery, since a device reset signals fences too.
- Options: added `rtx.deviceFaultDiagnostics` (default off; env `DXVK_DEVICE_FAULT_DIAGNOSTICS`; restart required).
- Logs: `[DeviceFault]` lines in remix-dxvk.log after a device loss.

### VRAM: allocator chunk figures per chunk class in the log and the dev menu
The `[VramBudget]` log line and a new "Allocator Chunks" view under VRAM Budget show how much of the allocator's chunk memory each chunk class (other, accel, OMM, app, geometry) uses and leaves free, so a long session shows where free space inside chunks builds up. This change only adds diagnostics. Allocation behavior is unchanged.
- Log: new `key=value` fields after the vkAllocateMemory figures. `alloc totals:` has `calls`, `totalMs`, `longestMs`, `chunksMade` and `chunksFreed` since start. `chunks:` has `chunkMiB`, `usedMiB`, `freeMiB` and `freePctOfUsed` over device-local heaps, then `<class>.chunks`, `.empty`, `.draining`, `.chunkMiB`, `.usedMiB`, `.freeMiB` and `.largestFreeMiB` for each class.
- Dev menu: Rendering, VRAM Budget, Allocator Chunks shows one table row per memory type and chunk class, with the same counters.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9: fixes ported from upstream DXVK
Self-contained D3D9 correctness and compatibility fixes and game config entries from upstream DXVK, which this tree forked at upstream 6a3de28f (v1.9.4, 76 commits before v1.10). The triage of all upstream D3D9 commits since then is in [dxvk-upstream-d3d9-triage.md](dxvk-upstream-d3d9-triage.md).
- Options (dxvk.conf): renamed `d3d9.apitraceMode` to `d3d9.cachedDynamicBuffers`; added `d3d9.allowDirectBufferMapping` (default on).
- Fixes, one line per Remix Plus commit, each naming its upstream commit:
  - `UpdateTexture` copies between textures with different mip counts, matching the top or the bottom mips, and handles automatic mip generation (c12cd195, b2f22d57, bfd47ec8).
  - A 5551 back buffer no longer also offers 565 swap chain formats (b2d96ee0).
  - D3DFMT_D32 is reported as unsupported, as on Windows drivers, so games pick a format they also use on real hardware (1f88ee59).
  - An invalid D3DRS_CULLMODE value disables culling instead of culling back faces (4e34c29c).
  - StretchRect returns D3DERR_INVALIDCALL instead of crashing when a surface has no image (5b7406fe).
  - Multisampled depth-stencil resolves write sample zero for stencil, since averaging stencil is invalid (e406484b).
  - CheckDeviceType accepts D3DFMT_UNKNOWN as a windowed back buffer format, and CheckDeviceFormatConversion still rejects it as a source (95995041, 64d22606).
  - GetFrontBufferData accepts a D3DPOOL_SCRATCH destination (ce48b57f).
  - Multisample counts the GPU does not support are lowered to a supported one, and CheckDeviceMultiSampleType reports the same set (9e110cd3, 5ae5476d).
  - Vertex state blocks capture the integer and bool vertex shader constants too (0462454d).
  - Restarting an occlusion query that is still running no longer underflows its reset counter, which could make GetData wait forever (ecc23023).
  - The highest constant a shader defines with def is copied to the constant buffer too, instead of being dropped by an off-by-one (9cde0b57).
  - A vertex or index buffer bound at an offset past its end binds an empty slice instead of an out-of-range one, which could fault the GPU (ea314980).
  - A light enabled without SetLight gets the D3D9 default: white diffuse with zero alpha, pointing down +Z (9e422a2b).
  - Fixed-function specular highlights no longer appear on surfaces facing away from the light (da814668).
  - IDirect3DStateBlock9::Capture leaves a captured stream's offset as recorded, as Windows does (dc3dd0f8).
  - With strict float emulation, the lrp shader instruction follows D3D9's zero-wins multiply rule (630fee59, 18a801de).
  - Pixel shader inputs load all four components regardless of the dcl mask, which upstream reports fixes shadows in Test Drive Unlimited 2 (c585ea25).
  - Shader Model 1 pixel shaders report render target 0 as written, so it is not unbound as unused (4b108460).
  - The crs instruction with a single-component destination no longer emits invalid SPIR-V (82ebc29e).
  - Color inputs of Shader Model 3 pixel shaders are interpolated at the centroid, as for earlier models (5962be44).
  - Shaders that use more than 32 temporary registers no longer throw out of range during translation (037669f7).
  - A shader without def constants reports zero defined constants instead of an uninitialized value (fed51e6c).
  - The ps_1_4 bem instruction is translated instead of being dropped (404c984f).
  - Clears with an empty viewport, scissor or rectangle are skipped instead of issuing zero-sized Vulkan clears (860237e7).
  - GetRenderTargetData fails when the source and destination sizes differ, which upstream reports fixes mouse picking in MySims (ab359318).
  - Fetch4 is turned off again when a sampler that used it gets a texture that does not support it, which upstream reports fixes lighting in Spider-Man: Shattered Dimensions (9e1ecec7).
  - INTZ is reported as unsupported for multisampled surfaces, as on Windows drivers (0fc5c84e).
  - YUV video texture conversion uses float coefficients instead of integer divisions that rounded them to 0 or 1 (9c5551cb).
  - SetLOD only affects D3DPOOL_MANAGED textures, as on Windows (098e41a3).
  - `d3d9.cachedDynamicBuffers` (formerly `d3d9.apitraceMode`) puts host-visible buffers in cached system memory, where it could fall back to uncached memory before (5fd025c5, d2759c20).
  - The Sims 2 profile enables `d3d9.cachedDynamicBuffers` and also matches The Sims 2 Content Manager and HomeCrafter Plus (fe9c875f, fb8f79e4).
  - `d3d9.allowDirectBufferMapping` off routes DEFAULT-pool dynamic buffers through a staging buffer, for game profiles that need it (6d71eea5, cf4c5c34).
  - Profiles with strict float emulation: Borderlands 2 (split from The Pre-Sequel), Sonic Adventure 2, Supreme Commander, UK Truck Simulator 1, Operation Flashpoint: Red River, Max Payne 3, Thumper, Halo Online (4f56e72d, 43b79bcb, a78c1bd6 and others in the commit message).
  - Profiles with memory tracking: The Ship, SiN Episodes: Emergence, Secret World Legends, Star Wars: Empire at War, Pirate Hunter, Alone in the Dark (2008), Blitzkrieg 2, and the Dragon Nest profile, whose key had a trailing space and never applied (fe9a24d1, 2b16134b and others in the commit message).
  - Profiles that report a specific GPU: Alien Rage, CivCity: Rome, Battle Engine Aquila, The Sims 3 (cc9266ed, d8eb4d0d, f27e3c9f, c27ef1c4).
  - Profiles with cached dynamic buffers: Tomb Raider: Anniversary and Underworld (with Legend, plus longMad), Battlestations: Midway, Codename: Panzers, Delta Force: Xtreme 1 and 2, Dragonshard, The Battle for Middle-earth II, APB: Reloaded, Battle Mages, Far Cry 2, LEGO Indiana Jones, LEGO Batman, Hammer World Editor, Sonic & All-Stars Racing Transformed (1a2e724c, a63a5753 and others in the commit message).
  - Profiles for Injustice, Drakensang, 9th Dawn II, Time Leap Paradise SUPER LIVE, Star Wars: The Force Unleashed II, Scarface, Ys Origin, Age of Empires II HD, Prince of Persia (2008), The Incredibles (9d6804e4, 5c56fa0d and others in the commit message).
  - Fixed-function draws treat a texture on the eighth stage as used (395ac388).
  - With fast float emulation, exp and expp clamp to FLT_MAX so a later multiply by zero gives zero instead of NaN (e9a0fec5).
  - SetTextureStageState and GetTextureStageState clamp an out-of-range stage or type instead of failing, as the NVIDIA driver does (1c6fc7b5).
  - Shader constant Set and Get calls whose start register plus count overflows fail instead of writing out of bounds (92523fc0).
  - MultiplyTransform during state block recording no longer writes past the state block's transform array, and applies to the device as on Windows (4f0c2176, 9c012c8e).
  - State blocks record SetLight and LightEnable and capture lights, so lights set through a state block reach both fixed function and Remix's light conversion (1a3b576d, 4796eb0b, 0d28be4a).
  - A buffer's last lock flags start at zero instead of uninitialized memory (a7977232).
- Commits: the commit that adds each fix line.

### Remix API: decal draw order for API instances
`remixapi_InstanceInfoDecalOrderEXT` (sType 0x4E560007) lets a host set a decal instance's draw order (0-255, higher on top) on `DrawInstance`, `CreateRetainedInstance(s)` and `UpdateRetainedInstance`, so overlapping API decals stack as the host intends instead of by creation or draw order, which wraps at 256. A value past 255 is rejected with `INVALID_ARGUMENTS`. The docs also note that a light's `volumetricRadianceScale` of 0 keeps it out of the volumetrics without changing its direct lighting.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md)

## 2026-11-04

### Ray tracing waits for the TLAS build
The barrier after the TLAS builds ordered them only against later acceleration structure builds, so ray tracing and compute ray queries could start reading a TLAS before its build finished. It now covers the ray tracing and compute shader stages, like the barriers after BLAS compaction. This is a candidate cause of a device loss on an AMD Radeon 610M on the first ray traced frame of a session (a read of an unmapped address in the first pass that traces); that is not yet confirmed.

### No crash or hang when the window is minimized during a present
When acquiring a swap chain image returned suboptimal or out of date while the window had a zero-sized client area, for example during alt-tab or a minimize, the present recreated a swap chain that could not exist. With suboptimal it then read the semaphores of the destroyed swap chain, and the runtime crashed with `std::out_of_range` in `Presenter::getSync`. With out of date it retried in a busy loop until the window was restored. The present now skips the frame until the window is restored, still firing its frame latency signal. A New Vegas RTX player on an Intel Arc B580 hit the crash.
- Options: none.
- Commits: the commit that adds this entry.

### NUMOS shaders compile in the background
The prewarm wait screen no longer waits for the NUMOS passes, and frames no longer skip ray tracing while they compile. On an RX 6700 XT with a cold cache the wait screen stayed up 101 minutes, and closed one second after `cloud_render` finished. The NUMOS passes still start compiling at startup, but no frame waits for them. Until NUMOS's small core passes are ready the sky has no NUMOS sky, sun or moon, as when its shaders fail to load. Until the on-screen cloud pass is ready the directly visible sky has no clouds. Until the cloud dome pass is ready reflections and indirect light have no clouds. These passes are held back by switching off, for that frame only, the NUMOS settings that dispatch them, so NUMOS restarts their temporal history when they first run. The log names each held-back pass and when it becomes ready. The pipeline cache still saves only once no compile is in flight.
- Options: none.
- Commits: the commit that adds this entry.

### The shader prewarm compiles one NUMOS cloud render variant
The startup prewarm compiled both on-screen cloud passes, `cloud_render` and `cloud_render_fast`, although a frame uses only the one `rtx.atmosphere.cloudPerformancePreset` selects. Both are very large shaders: `cloud_render` alone took 97 minutes to compile on an RX 6700 XT. The prewarm now registers only the selected variant (the reference variant while `rtx.atmosphere.cloudProfilingMode` is 9), and the other compiles when a setting change selects it.
- Options: none.
- Commits: the commit that adds this entry.

### SER SHARC update on frames with displacement
On a frame with displacement the SHARC update ran inline with displacement compiled in, so it marched the height field at every hit on a displaced surface although `rtx.displacement.enableIndirectHit` was off, and it got no SER. With the option on, such frames bind the existing Full TraceRay and SER update, whose hit shader has no displacement, as SHARC query hits already do. The launch from the primary surface keeps its displacement attenuation. The POM-kept slim levels (`rtx.integrateIndirect.slimKeepPom`) keep the inline update.
- Options: added `rtx.integrateIndirect.sharcUpdateSerWithPom` (default off). Not set by the graphics presets: screenshots so far show no difference above frame noise, from one exterior view only.
- Measured: a D3D9 open-world exterior at a low sun, 1485x835 with DLSS-RR: GPU frame 39.1 to 32.9 ms, IndirectSharcUpdate 8.3-9.5 to 2.7 ms (in-run A/B, two phases on between three off). Screenshots from one camera differ no more between on and off than between two off phases. Interiors not measured.
- Credit: Anton Putrin (vidrug), pull request #3.
- Commits: the commit that adds this entry.

### Low graphics preset traces one indirect bounce
The Low preset now traces one indirect bounce instead of two, because Low measured no faster than Medium. With SHARC, the query at the first indirect vertex still returns the cache's multi-bounce radiance and the update paths follow `rtx.sharc.updateBounces`, so only cache misses lose their second bounce. Where the presets select ReSTIR GI, Low becomes single-bounce GI.
- Options: none added. Per preset, `rtx.pathMaxBounces` is Ultra 4, High 4, Medium 2, Low 1 (was 2).
- Measured before the change (RTX 5080 Laptop, 2560x1600, DLSS Balanced, volumetrics off): Medium 20.4 ms, Low 20.6 ms GPU.
- Commits: the commit that adds this entry.

### The pipeline cache survives runtime updates
The saved `.remix-pipeline-cache` was discarded whenever the runtime DLL changed, so every update compiled every Remix pipeline again, over 90 minutes on an RX 6700 XT. The file is now checked against the GPU and driver only (vendor, device, driver version and `pipelineCacheUUID`), as the Vulkan pipeline cache data itself is: the driver keys each pipeline by its shader code and state, so an update compiles only the shaders it changed. Files saved by earlier builds load too. The `rtx.pipelineCache.maxSizeMB` cap still applies, so a cache that outgrows it across many updates is dropped and rebuilt.
- Options: none.
- Commits: the commit that adds this entry.

### Sparse rendering: RTXDI spatial reuse no longer reads inactive neighbors
With sparse rendering on and `rtx.sparseRendering.enableRtxdiReuseForInactivePixels` off, nothing writes an inactive pixel's slot in the reservoir page that spatial reuse reads, so the slot holds an older frame's reservoir, with that frame's light indices and sample count, or the transmission PSR payload the G-buffer parks in that page. Spatial reuse took those slots from neighbors as reservoirs, which can pick the wrong light and carry it forward through temporal reuse. It now reads an inactive neighbor as an empty reservoir. This is the suspected cause of colored light building up at sampling rates around 0.6, not yet confirmed in game.
- Options: none. Frames without sparse rendering, or with RTXDI reuse for inactive pixels on, are unchanged.
- Commits: the commit that adds this entry.

## 2026-11-03

### Device loss on the first ray-traced frame with Ray Query indirect integration on NVIDIA
With `rtx.renderPassIntegrateIndirectRaytraceMode` = 0 (Ray Query) and an indirect mode other than SHARC, the indirect integration ran as a compute shader, and that dispatch faulted the device on its first frame (a read of an invalid address, the same address every run) on an RTX 5080 Laptop, while the ray generation shader built from the same code (mode 1) runs clean. The SPIR-V of the two kernels is identical apart from the execution model, and so are their descriptor sets, so the fault is in the driver's compute path, not in the kernel. On NVIDIA GPUs, Ray Query mode now traces the same ray query kernel as a ray generation shader; other GPUs keep the compute kernel. The non-NVIDIA presets select ReSTIR GI with Ray Query, which is this path.
- Options: added `rtx.integrateIndirect.rayQueryComputeKernel` (default off; on, NVIDIA runs the compute kernel again).
- Commits: the commit that adds this entry.

### Device loss in the temporal passes: stale surface indices no longer reach the previous frame's TLAS
A hit on the previous frame's TLAS is resolved through the previous-to-current surface index mapping, which was built from each instance's stored previous index. That index goes stale while an instance is out of the surface table (hidden, culled or toggled), and when the instance returned it took over the mapping entry of the instance the previous TLAS really has at that index, so those hits read another instance's surface and material records, decoded with the wrong layout, and the garbage texture and sampler indices faulted the GPU. The mapping now accepts an index only when the previous frame's table held that instance there, a stored index is cleared on every frame the instance is out of the table, and the visibility shader reads a previous-TLAS hit's material with the record's own type. With `rtx.accelIncrementalSelfCheckFrames` on, stale indices are reported as `[SurfaceMappingCheck]`.
- Options: none added.
- Commits: the commit that adds this entry.

### The previous frame's TLAS can be kept out of the temporal passes
RTXDI temporal bias correction and the denoiser gradients trace visibility rays against the previous frame's TLAS when ray reconstruction is off; `rtx.accel.usePreviousTlas` turns that off, so those rays trace the current TLAS from the previous positions, which is what they already do with ray reconstruction on.
- Options: added `rtx.accel.usePreviousTlas` (default on, the previous behavior).
- Commits: the commit that adds this entry.

### A refit-limit rebuild never lands in a BLAS the previous TLAS references
With `rtx.maxBlasRefitsBeforeRebuild` set, a per-geometry BLAS that reached the limit was rebuilt in place, while the previous frame's TLAS, which the temporal passes still traverse, referenced it. The rebuild now goes into a fresh BLAS like every other full build. With `rtx.accelIncrementalSelfCheckFrames` on, a full build into any BLAS the previous frame's TLAS references is reported as `[AccelGuard]`.
- Options: none added; `rtx.maxBlasRefitsBeforeRebuild` keeps its default of 0.
- Commits: the commit that adds this entry.

### Device-loss diagnostics on NVIDIA without Aftermath
The VK_AMD_buffer_marker pass markers and the VK_EXT_device_fault report, which other GPUs always get, can be turned on for NVIDIA GPUs, and the report names the buffer that holds or recently held each faulting address, from a registry of buffer device addresses kept while the option is on. The `[GpuStall]` line after a long fence wait no longer calls it a recovery, since a device reset signals fences too.
- Options: added `rtx.deviceFaultDiagnostics` (default off; env `DXVK_DEVICE_FAULT_DIAGNOSTICS`; restart required).
- Logs: `[DeviceFault]` lines in remix-dxvk.log after a device loss.

### VRAM: allocator chunk figures per chunk class in the log and the dev menu
The `[VramBudget]` log line and a new "Allocator Chunks" view under VRAM Budget show how much of the allocator's chunk memory each chunk class (other, accel, OMM, app, geometry) uses and leaves free, so a long session shows where free space inside chunks builds up. This change only adds diagnostics. Allocation behavior is unchanged.
- Log: new `key=value` fields after the vkAllocateMemory figures. `alloc totals:` has `calls`, `totalMs`, `longestMs`, `chunksMade` and `chunksFreed` since start. `chunks:` has `chunkMiB`, `usedMiB`, `freeMiB` and `freePctOfUsed` over device-local heaps, then `<class>.chunks`, `.empty`, `.draining`, `.chunkMiB`, `.usedMiB`, `.freeMiB` and `.largestFreeMiB` for each class.
- Dev menu: Rendering, VRAM Budget, Allocator Chunks shows one table row per memory type and chunk class, with the same counters.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9: fixes ported from upstream DXVK
Self-contained D3D9 correctness and compatibility fixes and game config entries from upstream DXVK, which this tree forked at upstream 6a3de28f (v1.9.4, 76 commits before v1.10). The triage of all upstream D3D9 commits since then is in [dxvk-upstream-d3d9-triage.md](dxvk-upstream-d3d9-triage.md).
- Options (dxvk.conf): renamed `d3d9.apitraceMode` to `d3d9.cachedDynamicBuffers`; added `d3d9.allowDirectBufferMapping` (default on).
- Fixes, one line per Remix Plus commit, each naming its upstream commit:
  - `UpdateTexture` copies between textures with different mip counts, matching the top or the bottom mips, and handles automatic mip generation (c12cd195, b2f22d57, bfd47ec8).
  - A 5551 back buffer no longer also offers 565 swap chain formats (b2d96ee0).
  - D3DFMT_D32 is reported as unsupported, as on Windows drivers, so games pick a format they also use on real hardware (1f88ee59).
  - An invalid D3DRS_CULLMODE value disables culling instead of culling back faces (4e34c29c).
  - StretchRect returns D3DERR_INVALIDCALL instead of crashing when a surface has no image (5b7406fe).
  - Multisampled depth-stencil resolves write sample zero for stencil, since averaging stencil is invalid (e406484b).
  - CheckDeviceType accepts D3DFMT_UNKNOWN as a windowed back buffer format, and CheckDeviceFormatConversion still rejects it as a source (95995041, 64d22606).
  - GetFrontBufferData accepts a D3DPOOL_SCRATCH destination (ce48b57f).
  - Multisample counts the GPU does not support are lowered to a supported one, and CheckDeviceMultiSampleType reports the same set (9e110cd3, 5ae5476d).
  - Vertex state blocks capture the integer and bool vertex shader constants too (0462454d).
  - Restarting an occlusion query that is still running no longer underflows its reset counter, which could make GetData wait forever (ecc23023).
  - The highest constant a shader defines with def is copied to the constant buffer too, instead of being dropped by an off-by-one (9cde0b57).
  - A vertex or index buffer bound at an offset past its end binds an empty slice instead of an out-of-range one, which could fault the GPU (ea314980).
  - A light enabled without SetLight gets the D3D9 default: white diffuse with zero alpha, pointing down +Z (9e422a2b).
  - Fixed-function specular highlights no longer appear on surfaces facing away from the light (da814668).
  - IDirect3DStateBlock9::Capture leaves a captured stream's offset as recorded, as Windows does (dc3dd0f8).
  - With strict float emulation, the lrp shader instruction follows D3D9's zero-wins multiply rule (630fee59, 18a801de).
  - Pixel shader inputs load all four components regardless of the dcl mask, which upstream reports fixes shadows in Test Drive Unlimited 2 (c585ea25).
  - Shader Model 1 pixel shaders report render target 0 as written, so it is not unbound as unused (4b108460).
  - The crs instruction with a single-component destination no longer emits invalid SPIR-V (82ebc29e).
  - Color inputs of Shader Model 3 pixel shaders are interpolated at the centroid, as for earlier models (5962be44).
  - Shaders that use more than 32 temporary registers no longer throw out of range during translation (037669f7).
  - A shader without def constants reports zero defined constants instead of an uninitialized value (fed51e6c).
  - The ps_1_4 bem instruction is translated instead of being dropped (404c984f).
  - Clears with an empty viewport, scissor or rectangle are skipped instead of issuing zero-sized Vulkan clears (860237e7).
  - GetRenderTargetData fails when the source and destination sizes differ, which upstream reports fixes mouse picking in MySims (ab359318).
  - Fetch4 is turned off again when a sampler that used it gets a texture that does not support it, which upstream reports fixes lighting in Spider-Man: Shattered Dimensions (9e1ecec7).
  - INTZ is reported as unsupported for multisampled surfaces, as on Windows drivers (0fc5c84e).
  - YUV video texture conversion uses float coefficients instead of integer divisions that rounded them to 0 or 1 (9c5551cb).
  - SetLOD only affects D3DPOOL_MANAGED textures, as on Windows (098e41a3).
  - `d3d9.cachedDynamicBuffers` (formerly `d3d9.apitraceMode`) puts host-visible buffers in cached system memory, where it could fall back to uncached memory before (5fd025c5, d2759c20).
  - The Sims 2 profile enables `d3d9.cachedDynamicBuffers` and also matches The Sims 2 Content Manager and HomeCrafter Plus (fe9c875f, fb8f79e4).
  - `d3d9.allowDirectBufferMapping` off routes DEFAULT-pool dynamic buffers through a staging buffer, for game profiles that need it (6d71eea5, cf4c5c34).
  - Profiles with strict float emulation: Borderlands 2 (split from The Pre-Sequel), Sonic Adventure 2, Supreme Commander, UK Truck Simulator 1, Operation Flashpoint: Red River, Max Payne 3, Thumper, Halo Online (4f56e72d, 43b79bcb, a78c1bd6 and others in the commit message).
  - Profiles with memory tracking: The Ship, SiN Episodes: Emergence, Secret World Legends, Star Wars: Empire at War, Pirate Hunter, Alone in the Dark (2008), Blitzkrieg 2, and the Dragon Nest profile, whose key had a trailing space and never applied (fe9a24d1, 2b16134b and others in the commit message).
  - Profiles that report a specific GPU: Alien Rage, CivCity: Rome, Battle Engine Aquila, The Sims 3 (cc9266ed, d8eb4d0d, f27e3c9f, c27ef1c4).
  - Profiles with cached dynamic buffers: Tomb Raider: Anniversary and Underworld (with Legend, plus longMad), Battlestations: Midway, Codename: Panzers, Delta Force: Xtreme 1 and 2, Dragonshard, The Battle for Middle-earth II, APB: Reloaded, Battle Mages, Far Cry 2, LEGO Indiana Jones, LEGO Batman, Hammer World Editor, Sonic & All-Stars Racing Transformed (1a2e724c, a63a5753 and others in the commit message).
  - Profiles for Injustice, Drakensang, 9th Dawn II, Time Leap Paradise SUPER LIVE, Star Wars: The Force Unleashed II, Scarface, Ys Origin, Age of Empires II HD, Prince of Persia (2008), The Incredibles (9d6804e4, 5c56fa0d and others in the commit message).
  - Fixed-function draws treat a texture on the eighth stage as used (395ac388).
  - With fast float emulation, exp and expp clamp to FLT_MAX so a later multiply by zero gives zero instead of NaN (e9a0fec5).
  - SetTextureStageState and GetTextureStageState clamp an out-of-range stage or type instead of failing, as the NVIDIA driver does (1c6fc7b5).
  - Shader constant Set and Get calls whose start register plus count overflows fail instead of writing out of bounds (92523fc0).
  - MultiplyTransform during state block recording no longer writes past the state block's transform array, and applies to the device as on Windows (4f0c2176, 9c012c8e).
  - State blocks record SetLight and LightEnable and capture lights, so lights set through a state block reach both fixed function and Remix's light conversion (1a3b576d, 4796eb0b, 0d28be4a).
  - A buffer's last lock flags start at zero instead of uninitialized memory (a7977232).
- Commits: the commit that adds each fix line.

### Remix API: decal draw order for API instances
`remixapi_InstanceInfoDecalOrderEXT` (sType 0x4E560007) lets a host set a decal instance's draw order (0-255, higher on top) on `DrawInstance`, `CreateRetainedInstance(s)` and `UpdateRetainedInstance`, so overlapping API decals stack as the host intends instead of by creation or draw order, which wraps at 256. A value past 255 is rejected with `INVALID_ARGUMENTS`. The docs also note that a light's `volumetricRadianceScale` of 0 keeps it out of the volumetrics without changing its direct lighting.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md)

## 2026-11-02

### Bindless buffer table: updates follow the changed slots
The bindless buffer table no longer compares every slot with the descriptor sets each frame. The buffer table records the slots it changes, a CPU mirror holds the descriptors and buffer references, and each frame in flight's descriptor set receives only the slots it has not seen yet. A descriptor is now written only when its slot changes, so a registered buffer's backing is pinned: a full-buffer write through the context no longer renames it, and a rename of a pinned buffer logs an error. A material or micromap table written whole therefore reaches the current frame's bindless reads at once. Texture and sampler tables keep their comparison.
- Options: none. `rtx.trackBindlessResourcesOnChange` off still tracks every registered buffer each frame. `rtx.parallelBindlessUpdate` now covers only the texture and sampler tables.
- Measured: pending.
- Commits: the commit that adds this entry.

### Material texture scale, offset, rotation and scroll
Opaque and translucent materials can scale, mirror, rotate, offset and scroll all of their textures through the MDL parameters `texture_scale`, `texture_offset`, `texture_rotation`, `texture_scroll_rate` and `texture_scroll_angle`, with upstream's names, so mods authored for upstream work. The math runs on the CPU and ends up in the existing per-surface texture matrix, so no GPU struct changes, and a material without these parameters writes the same records and keeps its material key. A scrolling surface never gets an opacity micromap, because a micromap holds one texture position. Baked terrain, eyes, sky, animated water, ray portals and view-normal texgen ignore the parameters.
- Options: none. The parameters are authored on materials, and their defaults change nothing.
- API: new chained `remixapi_MaterialInfoTextureTransformEXT` (0x4E560006). Existing structs are unchanged. The 32-bit bridge does not forward it.
- Commits: the commit that adds this entry.
- Docs: [TextureTransforms.md](../documentation/TextureTransforms.md)

### Remix API: partial texture updates
`remixapi_UpdateTexture` writes rectangles of a `CreateTexture` texture in place and regenerates the lower mips of only the changed area, so cost follows changed pixels rather than texture size. Materials, meshes and BLASes are untouched. A patch drops the opacity micromaps baked from that texture under `rtx.opacityMicromap.rebakeOnTextureChange`.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md)

### Remix API: in-place material updates
`remixapi_UpdateMaterial` changes a live material and keeps its handle. Parameters and textures other than the albedo write the material's GPU data and rebuild nothing, so a host can drive wetness, emissive changes and tints per frame. Changes that BLAS flags or opacity micromaps depend on fall back to rebuilding the users. API materials now hold surface material slots of their own instead of sharing them by content, and the `[MaterialUpdate]` log line counts both paths. A material is written in place while it has no users too, and a write is uploaded even in a frame whose scene is unchanged.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md)

### Remix API: config layers
A host can load a sparse `.conf`, or key and value pairs from memory under a name of its own, as an option layer and fade it, for authored looks such as weather and interiors, with `remixapi_CreateConfigLayer`, `remixapi_SetConfigLayerBlends` and `remixapi_DestroyConfigLayer`. Blends persist until the host changes them, and a player's settings always win. `remixapi_GetConfigValue` reads a resolved value, and `SetConfigVariable` now writes `NoSave` options to the Derived layer, so the runtime's menus can still change them.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi.md](RemixApi.md)

## 2026-11-01

### GPU device loss when a BLAS drops an opacity micromap in flight
Rebuilding or releasing a BLAS let go of the micromaps it held while an earlier frame's TLAS could still be traced through them, so a large micromap's memory was unmapped under the GPU (page fault, then device loss). Those micromaps now stay alive until the current command list completes.
- Options: none.
- Measured: replay of an open-world recording lost the device in 5 of 7 runs before, 0 of 8 after.
- Commits: the commit that adds this entry.

### D3D9: a static object that comes into view no longer takes a look-alike's place
A draw streamed through a discarded buffer whose bytes match an object elsewhere took that object's slot, up to `rtx.uniqueObjectDistance` away. Each object entering the view while the camera moved reset a look-alike's history and opacity micromaps for a frame and removed it from its place, which can show as flicker on alpha-tested objects. Such a draw now takes no slot farther away than its own size, and prefers a slot drawn in the previous frame over a stale one.
- Options: none.
- Measured: `ring-static` scenario, per 300 frames: history resets 13 -> 0, micromap topology resets 6 -> 0. All 73 objects stay in the scene, where 63 did.
- Commits: the commit that adds this entry.

### Game sky returns at once after switching away from the NUMOS sky
While NUMOS renders the sky, the game's sky draws are rejected with a growing back-off of up to 2048 frames. After switching back to the game's sky they kept waiting that out, so the sky stayed black for up to 2048 frames. Changing the sky mode now clears every draw's back-off.
- Options: none.
- Tests: new D3D9 suite scenario `sky-fog-switch`. `sky-fog-numos` now expects the sky draw's back-off and rejection, as `sky-numos` does, and also checks that the ground and crate stay in the scene.
- Commits: the commit that adds this entry.

### VRAM: replacement-texture mips and micromaps follow the scene, one mesh cannot take the micromap budget
A ten-minute run of a modded D3D9 game went from 1.3 to 10.7 GB of driver usage with no leak: material textures grew from 1.1 to 4.2 GB, because sampler feedback keeps the sharpest mip ever sampled until a budget shortage resets it (a reset in that run showed that the same area needed 1.9 GB), and free space inside chunks grew to 2 GB around them. One mesh also reserved 850 MiB of the 1536 MiB micromap budget. Replacement textures now drop mips nothing sampled for a while, down to the largest mip sampled in that time and never below 256 pixels. Micromaps unused for a while are evicted at any pressure level. A 4-state micromap that would reserve more than 128 MiB gets a lower subdivision level. Material textures in draining chunks load again into other chunks at the same mip count. A streamed opacity texture that shrinks no longer rebakes its micromaps, since the array holds the sharper bake.
- Options: added `rtx.vramBudget.idleMipFrames` (3600; Ultra 7200, High 3600, Medium and Low 1800; 0 = never), `rtx.vramBudget.idleMicromapFrames` (1800; Ultra 3600, High 1800, Medium and Low 900; 0 = only at the cache limit), `rtx.opacityMicromap.cache.maxItemSizeMB` (128; 0 = no limit) and `rtx.vramBudget.relocateDrainingTextures` (default on). All four default on, against the default-off rule, because they are the fix.
- Image and stutter: a dropped mip loads again from disk when it is sampled, so a surface seen from up close after a long time can be blurry for a moment. An evicted micromap bakes again, and its mesh alpha-tests every ray until then. A mesh over the size limit alpha-tests more rays for good. Unknown micro-triangles keep the alpha test, so micromap changes do not alter the image.
- Measured (memory only, shared GPU, API replays at 2560x1600): in one scene with 753 micromap users, driver usage 5598 → 5193 MiB, micromap budget 1437 → 1032 MiB, and the triangles covered by ready micromaps 96.6% → 99.8%. In the other scene the cache stays at its limit (6203 → 6357 MiB, within what chunk placement moves between runs), and covered triangles go 4.0% → 7.0%. Image of the second scene: 51.7 dB against the options off.
- Log: `[VramBudget]` counts textures that dropped idle mips and textures relocated. The new `[OmmCache]` line says what fills the micromap budget.
- Not done: dropping scene geometry copies after the BLAS build, since hit shading reads them on every ray. Lowering `rtx.opacityMicromap.cache.maxBudgetSizeMB` is left at 1536, because it trades micromap coverage for memory.
- Commits: the commit that adds this entry.
- Docs: [D3D9-Performance.md](D3D9-Performance.md)

### D3D9: a view model of skinned draws always has its camera
A skinned draw set up no camera, so a view model made only of skinned draws had a view-model camera only in frames with a plain view-model draw, such as a muzzle flash. In those frames the view model moved to its corrected place (`rtx.viewModel.scale` and the field of view) with its original hidden, and after them the copies were dropped while an original that had not changed since stayed hidden, so the view model jumped when firing and could vanish. A skinned draw of the view-model class now sets up the view-model camera, and the first one in a frame stands for the frame. Main-camera skinned draws still set up no camera.
- Options: none. `[D3D9v2]` lines with `rtx.d3d9v2.log` gain `viewModelFrames` and `viewModelCameraFrames`, and a skinned draw's `changed` line names the parts of its material that changed.
- Tests: D3D9 scenario skinned-view-model-effect, and check SV2 on skinned-shared-palette.
- Commits: the commit that adds this entry.

### RTXDI denoiser confidence is off by default
Without Ray Reconstruction, RTXDI's confidence signal could swing across a whole room several times a second in a still scene, and ReLAX blurred direct shadows away each time. It is now off by default, which Ray Reconstruction's settings already did. ReLAX may respond more slowly where direct lighting changes.
- Options: default flipped `rtx.di.enableDenoiserConfidence` to False.
- Commits: this change.

### NRD 4.18 from source
NRD moves from the prebuilt 4.13 package to version 4.18.0, built from an unmodified `submodules/nrd` submodule while configuring (`scripts-common/build_nrd.py`, SPIR-V only, encodings 2 and 1, quad intrinsics off because the runtime does not enable `VK_KHR_compute_shader_derivatives`). A build needs CMake 3.30 or newer, a Vulkan SDK for its SPIR-V compiler, and network access on the first configure to fetch NRD's pinned MathLib and ShaderMake. Denoiser choices are unchanged. NRD's inputs now get their own copies, because 4.18 uses its outputs as scratch while reading its inputs, and the runtime used to pass one image as both. Switching the denoiser at runtime now recreates the NRD instance, so the ImGui switch really changes denoisers.
- Options: removed REBLUR's performance mode, hit distance D, hit distance anti-lag and specular probability thresholds, which NRD removed. Added controls for REBLUR's fast history clamp and responsive accumulation minimum.
- Memory: 2 RGBA16F full-resolution images for the input copies, shared between denoisers and allocated only while NRD denoises.
- Commits: this change.

### NRD input fixes for every denoiser
Fixes that apply to ReLAX and REBLUR alike, none of which touch Ray Reconstruction. Sampling tuned for Ray Reconstruction no longer stays active on the NRD path with FSR, XeSS, TAA-U, NIS or a GPU without DLSS, because every path without Ray Reconstruction now gets the default preset. First-bounce misses report a distant hit instead of 0, which NRD read as a skipped lobe, so reflections of the sky keep their specular tracking. History length follows a low pass filtered frame time, so one hitch no longer cuts it in half. The direct denoiser reconstructs specular hit distance, which holds zeros wherever the diffuse lobe was sampled. NRD receives camera jitter in pixels with the sign it documents, which also corrects its disocclusion threshold bonus. NRD's history now stays at a pre-exposure of its own, so an exposure step no longer clears every denoiser's history; only a drift of more than 4 stops does.
- Options: `rtx.rayreconstruction.preserveSettingsInNativeMode` now applies only while NRD is not denoising.
- Commits: this change.

### AMD FSR SDK 2.4.0: FSR 4 on Vulkan
The FSR submodule moves from FidelityFX SDK 1.1.4 to AMD FSR SDK 2.4.0, ported from `d8146a274` by KingVulpes, so `rtx.upscalerType` 5 and `rtx.frameGenerationType` 2 run the newest version the GPU supports. AMD lists the ML upscaler for RX 6000, 7000 and 9000 discrete GPUs and selected Ryzen processors, and ML frame generation for RX 9000 GPUs and later. NVIDIA, Intel and older AMD GPUs get the non-ML FSR 3.1.6 upscaler and frame generation 3.1.6 with swapchain 3.1.7. The ML path has not been run yet because the test machine has no supported GPU.
- On AMD GPUs the device enables the features AMD's Vulkan sample enables for ML (cooperative matrix, 8-bit float, compute derivatives, subgroup size control), and retries without them if device creation fails. Other vendors' devices are unchanged.
- The menus and the log say which path runs and why it is not ML. If no version can start or the DLLs are missing, the frame renders at the output resolution without upscaling, and the menus and the log say so. A version that fails to start falls back to the non-ML version.
- Frame generation now configures before its prepare dispatch, the order FSR Frame Generation requires, and passes the reset to the prepare dispatch.
- `amd_fidelityfx_vk.dll` is replaced by `amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll` and `amd_fidelityfx_framegeneration_vk.dll`, about 73 MB against 9 MB. A deploy has to copy all three.
- Options: added `rtx.fsr.forceNonMl` (default off), shown only on GPUs that offer the ML version. The `rtx.upscalerType` values are unchanged.
- Commits: the commit that adds this entry.

### D3D9: a draw that changes only its fog is no longer a repeat
A draw of a scene-owned object whose only change was its fog state was treated as unchanged, so the object kept its old fog and a fog state reached only through such draws never found its USD replacement material. Such a draw now records the new fog and keeps the draw for the replacement, without rebuilding the object.
- Options: none.
- Commits: the commit that adds this entry.

## 2026-10-30

### Remix API: repeated materials, identical transforms and the texture lock
`CreateMaterial` with a live hash and an identical description now returns before the conversion, so the material's retained users do not rebuild. With different data it now replaces the material, which was ignored before although its users rebuilt. An identical transform in `UpdateRetainedInstances` now changes nothing, where it paid for a matrix inverse and left the instance off the preserve path with no settle queued. `CreateTexture` holds the API mutex only to queue the upload, not while it creates the image and staging buffer and copies the data. The merged BLAS cell size is now derived from `rtx.sceneScale` by default, because without a cell size API hosts get overlapping merged BLASes. It also applies to D3D9 games, where the traced result is the same.
- Options: default flipped `rtx.accel.autoCellSize` → true.
- Commits: the commit that adds this entry.
- Docs: [RemixApi-Performance.md](RemixApi-Performance.md)

### D3D9 performance guide
A new guide for people who make or tune mods for D3D9 games without the Remix API: how to find what limits the frame, what the presets and costly features do, the bridge's frame latency settings, content authoring, and how to read the `[Perf]`, `[D3D9v2]`, `[VramBudget]` and `[AccelMem]` lines.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [D3D9-Performance.md](D3D9-Performance.md)

### Remix API performance guide
A new guide for plugin and host developers: how to get the best CPU and GPU performance from an integration, with the measured costs, and how to read the performance logs.
- Options: none.
- Commits: the commit that adds this entry.
- Docs: [RemixApi-Performance.md](RemixApi-Performance.md)

### Sparse rendering: sampling rate scaled by render resolution
From upstream `e14940d58`: the graphics presets set a sampling rate at a reference render resolution (4K with DLSS Auto) and an exponent, and the rate scales with the actual render resolution, so low render resolutions keep more of their pixels and high ones skip more. Sparse rendering turns off when the scaled rate exceeds `rtx.sparseRendering.maxSamplingRate` (0.75), and a quality slider tunes the rate around the scaled value. The presets use upstream's tuning one level down, since the High preset runs upstream's Ultra path settings: High 0.357 with exponent 0.69 (upstream Ultra), Medium 0.228 with 0.83 (upstream High), Low 0.125 with 0.83 (upstream Medium). The stochastic alpha blend neighbor search can be sparse-aware (more iterations at lower rates, no radius growth at inactive pixels), which High and Medium enable, and it can average up to 4 matching neighbors.
- Options: added `rtx.sparseRendering.enableAdaptiveSamplingRate`, `samplingRateResolutionExponent` (0.69), `quality` (0.5), `maxSamplingRate` (0.75), `enableSparseAwareAlphaBlendSearch`, and `rtx.stochasticAlphaBlendAverageSearchMatches` (default off). `rtx.sparseRendering.samplingRate` default 1.0 → 0.357. The High, Medium and Low presets set enableAdaptiveSamplingRate, samplingRate, samplingRateResolutionExponent and enableSparseAwareAlphaBlendSearch.
- Commits: see the merge of feat/20261029-upstream-sparse-autorate.

### Sparse rendering: dense volumetrics on primary hits by default
From upstream `3af4a39b7`: the volumetric integration at primary hits runs at every pixel again instead of only the active ones, which avoided over-sharpened, mosaic-like fog in foggy scenes. Sky pixels already ran dense.
- Options: default flipped `rtx.sparseRendering.enableSparseVolumetricsPrimaryHit` → false.
- Commits: see the merge of feat/20261029-upstream-sparse-autorate.

### Sparse rendering: history and cache resets, sky fog at inactive pixels
The bug fixes from upstream's sparse rendering commit `e14940d58`, without its sampling rate changes. A change of the sparse rendering sampling rate, or sparse rendering turning on or off, resets the denoiser history, so the image settles at the new rate at once. The RTXDI reservoir buffer is cleared when it is created, and a cleared record reads as an empty reservoir, so RTXDI reuse no longer picks up garbage from pixels that have not been active since a resolution change. The NEE cache is reset when the render resolution resources are recreated. With sparse volumetrics on sky pixels and dense sky composition, inactive sky pixels now get the fog's transmittance on a dome light sky and the aerial perspective.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-sparse-fixes.

### Sparse rendering: alpha-blended particles no longer too bright
From upstream `c4165bc3b`: under sparse rendering, alpha-blended surfaces lit by the stochastic alpha blend neighbor search took the neighbor's lighting after demodulate had scaled it by the inverse sampling rate, so particles and smoke were 1/rate too bright (1.7x at the High preset's rate of 0.6, 2x at Medium's 0.5). The neighbor's lighting is now scaled back by its sampling rate.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-sparse-fixes.

### RTXDI: best light sampling fixes
From upstream `c57f4644c`: Sample Best Lights no longer leaves block-shaped artifacts or biases direct lighting. The RTXDI submodule moves from 7835387 to NVIDIA's 639c99f (the same pin as upstream, still unmodified), where a rejected random light counts as a null sample and the best light of each block is the one with the highest target function instead of the brightest pixel; the passes jitter the previous frame's best light lookup by up to one pixel, so pixels at block edges sometimes use the neighboring block's light. Upstream's `rtx.di.enableBestLightJitter` option is not taken: the jitter is always on.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-rtxdi-best-light.

### RTXDI: per-pixel spatial reuse neighbors
From upstream `0618cab63`: RTXDI spatial reuse picks random neighbor offsets per pixel instead of one set per wave, which removes the horizontal streaks and shimmer on hard shadow edges and along the screen border that the denoiser could not resolve.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-rtxdi-best-light.

### Crash fixes: malformed shaders in the bridge, OMM candidates
From upstream `0384d427d`: the bridge client rejects a vertex or pixel shader whose bytecode it cannot walk to its end token (pixel shader 1.4's three-dword texcrd and texld instructions are now sized correctly) instead of reading past the buffer, and the opacity micromap manager no longer keeps raw pointers to renderer-created instances or keeps its candidate set across a reset, both of which left dangling pointers that crashed the next scan. Skinning also skips a draw whose blend weight stream is unbound. Upstream's change to stage all 256 bone matrices is not taken: the D3D9 path already reads bones above the highest one the game set as identity.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-crash-fixes.

### Secret replacements survive the asset load
From upstream `c8a654180`: the mod loader builds secret replacement variants (a mod's secret replacements) in its scratch table, and the merge into the live table dropped them, so they never appeared. The merge now moves them across on a full load and keeps the live list on a filtered hot reload, which does not walk secrets.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-small-fixes.

### Eyes keep their shading under the free camera
From upstream `ca69e0453`: the D3D9 frontend no longer applies the free camera's correction to an eye draw's texture transform, which holds the eye parameters, so eyes no longer disappear or distort while the free camera is on.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-small-fixes.

### Remix API: SetConfigVariable takes the option update lock
From upstream `da9aeaa35`: `remixapi_SetConfigVariable` writes the option's value under the option update mutex, which the render thread holds while it applies pending option values, so a host setting options from its own thread no longer races that pass.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-small-fixes.

### Particles: spawn direction independent of triangle shape and instance scale
From upstream `b205e8799`: the particle spawn pass normalizes the triangle normal after the object-to-world transform, so the triangle's corner angle and the instance's scale no longer change the initial speed of particles emitted along the normal, and degenerate triangles or zero-scale transforms fall back to a fixed normal instead of producing NaN.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-small-fixes.

### Developer menu: drag speed after Alt+Tab
From upstream `e675d2ef5`: the overlay reads the modifier keys from raw input instead of the window's key state, which raw keyboard input does not update, so a Shift or Alt released while the game was out of focus no longer stays held and keeps value drags slow or fast after Alt+Tab.
- Options: none.
- Commits: see the merge of fix/20261029-upstream-small-fixes.

### Depth-based fog no longer covers an authored sky
With volumetrics off, the depth-based fog was laid over every sky pixel at its full extent, so a game's rasterized sky or the NUMOS sky showed only the fog color, black under dark fog. Sky pixels are now fogged only when nothing authored the sky this frame: no game sky draw, no sky provider and no dome light.
- Options: `rtx.fogApplyToSky` (default on) now applies only to sky pixels without an authored sky.
- Tests: D3D9 suite scenarios `sky-fog` and `sky-fog-numos` check the sky's brightness in a screenshot under dark fog.

## 2026-10-29

### Bridge: query completion, upload ownership and present teardown (upstream `3f75d648b`)
Ported by hand from upstream `3f75d648b`, which corrects the bridge transport work. Event queries now report the GPU's real completion through the shared result slots instead of "the server has run the Issue", a D3DGETDATA_FLUSH sent while a request is in flight reaches the next request, and Issue and GetData are serialized under the device lock. Source games wait for create results again, so a failed create is reported to the game instead of answered with D3D_OK. Queue reads return values instead of references into the rings, and the client reads the device create result before it releases the response. With the shared heap, each buffer and surface upload sends its own copy of only the uploaded range or packed rows, so the game can write the next lock before the server has read the previous one. A discarded buffer is freed on every unlock path, a failed copy allocation returns `E_OUTOFMEMORY` from Unlock, and the allocator searches every segment, frees retired uploads before it grows the heap and waits for space at the 32-bit limit. The Present semaphore keeps a credit when the server finishes a present before the client waits for it (the maximum count is one above `presentSemaphoreMaxFrames`). Presents are serialized with window teardown: `WM_DESTROY` marks the window closing and waits for queued presents, a present to a closing window returns `D3DERR_DEVICELOST`, and device release waits for the server's acknowledgement.
- Options: the built-in default for one Source game `sendCreateFunctionServerResponses = False` is removed, so Source games use the global default (True). The setting still works in bridge.conf.
- Not taken: the module bridge's per-command read position (that bridge leaves its data ring unprotected here), the `consumeResponse` split (the client releases response data only at `pop_front()` here), the UP-draw invalidation (already present), and the tests that run a 32-bit app against a built bridge and runtime. New unit tests: `test_query_results`, `test_present_semaphore`, `test_shared_heap_allocator`.
- Also fixed: with `sendAllServerResponses`, ShowCursor left its response's value unread.
- Bridge protocol: the query block and the shared heap upload layout changed, and the server acknowledges device destruction. Deploy the client `d3d9.dll` and `NvRemixBridge.exe` together.
- Commits: see the merge of fix/20261029-upstream-bridge-correctness.

### RTXDI is the default light sampler
Light sampling defaults to RTXDI again. Across games, light BVH sampling gave clearly worse direct lighting than RTXDI in many scenes, so it stays available as a plain option for scenes with many lights.
- Options: default flipped `rtx.lightSampling.mode` 1 (LightBVH) → 0 (RTXDI). LightBVH (1) and Auto (3) are unchanged.
- Presets: not preset-driven. The mode is a plain option that a game's `rtx.conf` sets, and no preset or app profile sets it.
- Startup: the RTXDI passes are always prewarmed and their resources follow `rtx.useRTXDI`, so the default mode needs no extra warm-up. The light BVH select variants and the dedicated-sun direct variants are prewarmed only when the mode can use them, and a later switch to LightBVH or Auto queues them through the changed-settings prewarm.
- Commits: see the merge of feat/20261029-rtxdi-default.

### G-buffer: slim variant coverage check and Full fallback reporting
The RayQuery G-buffer's slim variant table now lives in `rtx_pathtracer_gbuffer_variants.h` with a list of the feature combinations that run the Full kernels on purpose, each with a one-line reason (RayGen modes, validate, WBOIT off, debug views and object picking, PSR off, raytraced render targets, the thin-film override, intersection billboards on primary rays, thin-film materials, portals, dynamic-mask billboards). A `static_assert` and the new unit test `test_gbuffer_variant_coverage` walk every combination of the indirect mode, PSR, raytraced render targets, stochastic alpha, debug view, object picking, validate, WBOIT, SSS options, thin-film override, primary billboards and scene content, and fail when one selects Full without a listed reason, so a feature that forgets its slim variant no longer falls back silently. At runtime the `[Perf]` summary names each bound slim level's share of the frames and the last Full frame's cause, a frame whose table entry is Full logs a one-time warning with its feature variant, mode key and blocking entry, and the `[GBuffer] slim level Full` line names its expected case (`expected=<name>`) or `noSlimEntry`. The D3D9 suite gains `gbuffer-nrc`, `gbuffer-pom-sss` and `gbuffer-pom-sss-nrc` (a POM ground and a thin-opaque diffusion-profile crate from a testhost mod), which fail on any `slim level Full` line outside validate runs, and every scenario fails on a Full line without an expected case. A tester's report (`featureVariant=10 nrc=1 noEntryForModeKey modeKey=0x7b`) is the debug feature set, bound while the developer menu picks or highlights objects, so it stays Full; its `blockedBy=Lean(sssProfile):pom` lines bind LeanPom, the leanest level that keeps POM. Kernels and image are unchanged.
- Options: none. Preset-independent: diagnostics and checks only.
- Measured: MEASURED_PLACEHOLDER
- Commits: see the merge of perf/20261029-gbuffer-slim-coverage.
- Docs: [ShaderVariants.md](ShaderVariants.md#slim-variant-tables)

### D3D9 frontend: fixed-function skinning and refits across topology changes
Fixes skinned meshes that stayed behind (stuck in midair, an elevator body that did not ride with its door, view-model hands that came apart from the gun while firing), skinned objects built again every frame, and stretched triangles between batched props.
- A skinned draw whose view moved relative to the camera its skinning is decomposed with is updated instead of skipped as a repeat, and a change of its world matrix alone is an update, never a move (the bones place it). The decomposition camera is one set this frame (the draw class's, else Main's) before one of the last frame, so the draws of one frame share it.
- A skinned draw's place for matching is the median of its bones, so a bone a game parks far away (some games park bones at 1e29) no longer makes a new object every frame. A draw with bones that are not finite is dropped and its object keeps its last pose.
- Geometry is refit only when its draw keeps the vertex and index counts, topology and index data it was built with. Draws without indices all share an empty index hash, so a batched prop whose vertex count changed was refit over the old topology.
- Such a draw that does not jump is rebuilt in place and keeps its history: same instance, its new positions as its previous ones, so its motion is its transform's only. A new object that takes over a stale one's history also takes its last surface index, so temporal reuse continues. The direct line counts `topologyRebuilds=`, which are not `historyResets`.
- Options: `rtx.d3d9v2.earlyChangeTestSelfCheckFrames` also prepares repeats of scene-owned objects in full and compares them with the scene's copy (`[D3D9v2] repeatMismatch`, `verified=` / `verifyMismatches=` in the direct line). The inputs line counts `skinNonFinite=`.
- Tests: D3D9 scenarios skinned-view-walk, skinned-root-motion, skinned-parked, skinned-uninit, skinned-swap, skinned-shared-palette and ring-props.
- Commits: see the merge of fix/20261029-d3d9-skinning.

### TLAS refit while the instance list is unchanged
Each TLAS is updated (refit) instead of rebuilt while its instance list keeps the same length, order, BLASes and point-instancer layout, so only transforms and masks change. A full build follows every 16 refits, on any list change, and when more than a quarter of the instances moved since the last full build. The opaque TLAS refits from the previous-frame buffer into the current one, so the previous-frame TLAS stays intact.
- Options: added `rtx.accel.tlasRefit` (default on: a same-image performance fix, preset-independent), `rtx.accel.tlasRefitRebuildFrames` (16) and `rtx.accel.tlasRefitMovedFraction` (0.25). The `[AccelMem]` build line counts the refits.
- Measured: scene B (about 600 CPU instances plus 21k point-instancer slots in two TLASes), interleaved separate runs: TlasBuild stage 0.43 → 0.05 ms in held frames, 0.26 → 0.15 ms while moving; whole frame equal or faster (moving median −0.08 / −0.13 ms, held −0.57 / +0.11 ms, noise). The trace passes did not slow down. Image 49.3 dB against trunk with trunk against itself at 49.2 dB. D3D9 suite with refit on: only the 6 known ring-static fails, and instance counts equal to trunk's.
- Commits: see the merge of perf/20261029-ptlas.

### Tried and removed: TLAS changes
- `PREFER_FAST_BUILD` for the TLAS: TlasBuild 0.43 → 0.41 ms, whole frame unchanged within noise. Removed.
- Partitioned TLAS (`VK_NV_partitioned_acceleration_structure`): not built. The TLAS costs about 0.4 ms, 97% of its instances are point-instancer slots that GPU culling rewrites every frame, and a PTLAS needs its own descriptor type through every ray tracing pipeline layout.

### NUMOS: quality level in the graphics presets
NUMOS gets a quality level that the graphics presets set, so mid-range GPUs no longer pay the full cost of the clouds and the haze: at Balanced and coarser upscaling the clouds marched every pixel, which cost about 7-10 ms per frame on an RTX 4060 Laptop. Level High is the full quality. Level Medium takes the quarter cloud march at every resolution and a coarser near-field haze grid, and level Low also uses the faster cloud sun shadows and half the cloud sample cap. The Ultra preset sets level High, the High preset sets level Medium, and the Medium and Low presets set level Low; Auto follows the preset it picks, and a user-set level overrides the preset's. The High preset therefore runs the quarter cloud march at any upscale, which cuts NUMOS from about 4.7 to 1.9 ms per moving frame at 1114x626 to 1080p with DLSS Balanced on an RTX 5080 Laptop. Seeds no longer carry the level. The far-field haze table also updates only every 8th frame while no pixel uses it, as in interiors.
- Options: added `rtx.atmosphere.qualityLevel` (0 High, the default; 1 Medium; 2 Low), set by `rtx.graphicsPreset`. Its control is "Sky Quality Level" in the developer menu's sky Clouds and Haze quality sections.
- Measured: moving frames, 1114x626 render to 1080p with DLSS-RR Balanced, RTX 5080 Laptop, CloudScreen + AtmosphereFinish. By level, Scene A: before 4.22 + 0.54 ms, High 4.34 + 0.42, Medium 1.54 + 0.43, Low 1.11 + 0.41. Scene B: before 4.19 + 0.54, High 4.26 + 0.41, Medium 1.48 + 0.41, Low 1.10 + 0.41. NUMOS viewer at the same resolution: cloud pass 2.29 ms at High, 0.85 ms at Medium, 0.72 ms at Low; in a cloud 3.16, 0.96 and 0.95 ms. High's image matches the previous build: bit-identical in the viewer, 56.8 dB (the replay noise floor) in scene A.
- Commits: 81b1d3ed6, c7a9921ab, and the submodule bump to NUMOS 6ba250d (NUMOS 7e6d70f, 424cf08, 6ba250d).

### DLSS Ray Reconstruction: CNN presets with a user-supplied older DLL
`rtx.rayreconstruction.preset` accepts the CNN presets A, B and C again (values 1-3), which cost much less than the transformer models on Turing and mobile GPUs (testers saw a flat 4.5-5.6 ms for transformer RR). The 310.9 SDK and DLL no longer have them, so they work only when the user puts an `nvngx_dlssd.dll` older than 310.4 in the runtime folder (`.trex`) in place of the shipped one. The runtime reads that DLL's file version, logs it (`[DLSS-RR] nvngx_dlssd.dll: ... CNN presets A to C are available/unavailable`), shows the CNN entries in the user menu only when the DLL accepts them (the developer menu always shows them), and falls back to the Default preset with one warning and a menu note when it does not. No DLL is shipped for this.
- Options: `rtx.rayreconstruction.preset` gains A = 1, B = 2, C = 3 (default stays Default). Not wired into the graphics presets, because it depends on a DLL the user supplies.
- Tested: a 310.2.1 `nvngx_dlssd.dll` loads with the 310.9 SDK and creates the feature with preset A (an open-world replay, no errors). D3D9 suite 370 pass, 6 fail (the 6 known ring-static fails).
- Commits: see the merge of feat/20261029-cnn-rr.

### G-buffer: slim variants for NRC with stochastic alpha
With NRC and `rtx.enableStochasticAlphaBlend` (the default), the G-buffer runs the inline PSR stochastic alpha feature set, which had no slim variants, so every such frame ran the Full primary and PSR kernels (`[GBuffer] slim level Full (full: featureSet featureVariant=6 nrc=1)`). That feature set now has Slim, Lean, SlimPom and LeanPom variants with the same predicates as the other sets, and a `rtx.frameFeatures.validate` kernel. The image is unchanged.
- Options: none. Preset-independent: the same image, chosen per frame from the frame features.
- Measured: an open-world replay with NRC, 2 interleaved runs per build: GBufferPrimaryRays p50 5.86 -> 4.48 ms (median; before 5.67, 6.05; after 4.25, 4.72), G-buffer stages 6.17 -> 4.71 ms; frame time within run-to-run noise (held frame median 27.35 -> 27.20 ms). Slim level `Full (featureVariant=6 nrc=1)` -> `Lean`. Image PSNR against the release build 54.4 / 53.1 dB, at the release self-level of 51.8 dB.
- Commits: e9afd411b, merge 56115ec95.

### G-buffer: unused material and alpha blend work skipped
The bit-identical parts of upstream's register-count commit `8e2dd3931`: a material with zero emissive intensity no longer reads its emissive texture or runs its emissive texture stage, thin-film Fresnel runs only for thin-film materials, and the primary pass keeps the initial stochastic alpha surface in registers instead of storing and reloading it for every pixel. The decal pass, PSR Prepare and the G-buffer readers load the stored view direction only when the cone radius marks one, and PSR Prepare skips its radiance read and write for pixels without a diffuse layer. The image is unchanged.
- Options: none. Preset-independent: pure performance.
- Commits: 1457b4b87, 8e2208f44, merge 56115ec95.

### Composite pass: sky provider code in its own shader variant
The composite shader now has two variants. The base one leaves out the sky provider's clouds, aerial perspective, sky disks, cloud motion vectors and bias-mask writes, and it skips the atmosphere foreground read. The sky provider variant runs only while a sky provider renders a frame. The sky code raised the whole pass to 128 registers on NVIDIA (upstream: 80), which cut occupancy even in games that never use it. The image does not change. The alpha-blend pass also takes upstream's changes: it writes its radiance only where the surface is valid, skips the geometry-hash read for the first search tap, and honors `rtx.stochasticAlphaBlendShareNeighbors`.
- Options: none. The change is preset-independent, because it only changes which code is compiled into the pass.
- Registers (RTX 5080 Laptop, driver 617.14): composite 128 -> 80 (sky provider variant 128), binary 476 KB -> 79 KB; alpha blend 55 -> 47. RDNA3 (amdllpc): 144 -> 96 VGPRs.
- Measured: scene B, sky provider off, volumetrics on, 4 interleaved runs per build: Composition p50 0.99 -> 0.67 ms (median; before 0.98, 0.99, 0.99, 0.77; after 0.65, 0.78, 0.67, 0.66). With the sky provider on, the pass is unchanged (1.23 vs 1.21 ms). Image: A vs B PSNR at the A vs A noise floor, 59.2-59.7 dB with the sky provider off and 51.6-52.0 dB with it on (A vs A 51.1-52.7 dB).
- Commits: see the merge of perf/20261029-composition.

## 2026-10-28

### Developer menu: settings search
A search field at the top of the developer menu finds any RTX option by full name or description (case-insensitive, every space-separated word must match) and lists up to 200 matches, with an editor for each, in place of the tabs. The editors use the same option widgets as the normal controls, so edits go to the user layer and show the reset button and layer tooltip; hash sets and hash lists show their entry count only.
- Options: none.
- Commits: 4c5dd103b.

### Bridge: less work per command, fewer round trips
The bridge server looks up handles without inserting and caches the last device, keeps its performance counters as plain per-thread values, and keeps its read position on its own cache line, away from the client's. The client answers ShowCursor and GetAvailableTextureMem itself (the texture memory value refreshes at most once a second and after Reset, ResetEx and EvictManagedResources), and the server reuses one buffer for query results. World matrices 250 to 255 are always sent, since hosts use repeated values there to carry the camera. GetDevice and GetDirect3D return a wrapper's outer device once it registers itself with the new `BridgeClient_SetOuterDevice` export. The bridge log adds time per command type, Present's share, and thread CPU time from the cycle counter. 
- Options: none.
- The shared-memory layout changed: the bridge client (d3d9.dll) and server (NvRemixBridge.exe) must come from the same build.
- Commits: a04b1e92e..e5e0a1552.

### High preset matches upstream RTX Remix Ultra, and is the top automatic preset
The High preset now uses upstream RTX Remix's Ultra path settings (1 to 4 bounces, separate direct and indirect denoising, NEE cache, unordered emissive particles in indirect rays, Ultra volumetrics, Ultra NRC) with the High SHaRC update, which costs about half of Ultra's. The automatic preset now picks High on Blackwell GPUs too (it picked Ultra), so High is the default on Ada and Blackwell. Ultra stays available as the heavier option.
- Options: preset values only; `rtx.graphicsPreset` default stays Auto.
- Commits: 87d1877ef.

### Sparse rendering launches direct lighting over the active pixels only
With sparse rendering and `rtx.sparseRendering.compactActivePixels` on, Integrate Direct (RayQuery mode, every slim level and both halves of the split Lean kernels) and Integrate NEE now launch one thread per entry of the active-pixel list through an indirect dispatch, instead of one per screen pixel with the inactive threads exiting at once. Each thread lights the same pixel it lit before. The RayQueryRayGen mode of Integrate Direct keeps its full-screen launch.
- Options: none new. `rtx.sparseRendering.compactActivePixels` turns it off for comparison.
- Commits: fe10cbc89, dba9dc563.

### Sparse rendering builds a list of the active pixels
With sparse rendering on, the compaction pass now also appends every active pixel to one dense list and writes indirect dispatch args for it, so later passes can launch one thread per active pixel instead of one per screen pixel. The Sparse Rendering menu shows the active pixel count. Nothing changes with sparse rendering off.
- Options: added `rtx.sparseRendering.compactActivePixels` (default on; it only acts while sparse rendering runs). It is preset-independent, because it changes how the passes launch, not what they compute.
- Commits: 72b88a2b0.

### SCCR shell tracing is off by default
`rtx.displacement.shell.enable` now defaults to off in every preset. Shell tracing keeps deep relief attached across triangle edges, but in D3D9 tests it roughly doubled the G-buffer pass. Displacement still uses SCCR; turn shell tracing on in the Displacement settings where the relief needs it.
- Options: default flipped `rtx.displacement.shell.enable` → false.
- Commits: 3fc6c709a.

### High, Medium and Low graphics presets turn on sparse rendering
The High, Medium and Low presets now turn on sparse rendering when Ray Reconstruction is on, at a per-pixel sampling rate of 0.6 (High), 0.5 (Medium) and 0.357 (Low): primary lighting is traced for that share of pixels and Ray Reconstruction fills in the rest. Ultra keeps it off for full image quality. In a GPU-bound D3D9 test, turning it on at the same settings took about 25 fps to about 60-70 fps.
- Options: presets now set `rtx.sparseRendering.enableSparseRendering` and `rtx.sparseRendering.samplingRate`; Custom is unchanged.
- Commits: 2468953be, 461016094.

### NUMOS comes from the public numos-sky repository
The `submodules/numos` submodule now points at the public NUMOS repository (`Kim2091/numos-sky`, Apache-2.0) instead of a private one, so a clone of this tree can fetch it. The pinned version contains the previous NUMOS code plus three cloud fixes for stormy weather (crease-free cloud type fields and hex-tile sampling in the vertical optical depth and light paths) and plain-language setting descriptions.
- Options: none.
- Commits: c9a0a4240.

### D3D9 v2: static draws streamed through discarded ring buffers keep their objects
A host that streams every draw through a ring of dynamic buffers, locking the next one with DISCARD and copying the same bytes, sent static geometry in a new buffer at a new offset every frame. Those draws were never repeats (their inputs held the buffer versions), passes in different ring buffers never merged, and the instance matcher told look-alikes apart only by position within 32 occurrences of draw order, so culling and order changes moved objects into each other's slots, which rebuilt them without history and reset their opacity micromaps: static meshes flickered while the camera moved. A dynamic draw's streams are now described by the bytes it draws (a hash of its drawn vertex range per dynamic stream, the range read for other streams), so an unchanged draw is a repeat, passes merge by content, and the matcher takes a slot of the same bytes first, at the same position, else the nearest, whatever the draw order. A draw whose bytes change every frame, such as a deforming look-alike, matches as before.
- Options: none (always on).
- Cost: one XXH3 pass over each dynamic draw's drawn vertex range on the D3D9 thread, the bytes the preparation just copied.
- Log: `[D3D9v2] inputs` shows `matchContentExact` and `matchContentNear` per frame. `repeat` compares a coarse-keyed draw with known bytes with the last draw of the same bytes at the same place, not the same occurrence of its key.
- Test: `ring-static` and `ring-static-precombined` in `tools/remix_replay/d3d9v2_scenarios.sh` ([frontend-conformance.md](frontend-conformance.md)).
- Commits: 0853881bd (test), 104a369e0 (fix).

### NVIDIA RTXDI/RTXCR shader files restored to upstream
`RtxdiApplicationBridge.slangh` and `rtxcr_material.slangh` carry NVIDIA's proprietary notice, so Remix Plus no longer edits them: the bridge is byte-identical to upstream `923c61528` and the RTXCR material file to upstream `b474e56b0`. Our RTXDI bridge changes moved to the new `rtxdi_application_bridge_ext.slangh`, which wraps the bridge's light-sample, ReSTIR GI reservoir and G-buffer surface functions (pre-exposure scaling, the froxel cloud shadow, the no-subsurface select path), and `visibility.slangh` gains a `traceVisibilityRay` overload for the bridge's two-component texture coordinates, so RTXDI rendering is unchanged. The RTXCR changes could not move out of NVIDIA's functions and are dropped: subsurface scattering no longer reaches view models (first-person hands and weapons) or the player model, the subsurface light samples no longer apply the view-model light filter, and a rejected subsurface sample is dropped again instead of falling back to the shaded point, so skin with diffusion-profile SSS can look darker.
- Options: removed `rtx.subsurface.acceptAnySubsurfaceHit` (was default off) and `rtx.subsurface.missFallbackToCenter` (was default on), with their menu controls and `RaytraceArgs` fields.
- Commits: 92eafd546, c58aa4bee, 187e43b80.

## 2026-10-27

### Fix: the logged version names the commit that was built
The version string (`DXVK_Remix: remix-main+<hash>` in the log, and the DLL version resources) was computed when the build directory was configured, so a build directory configured at an older commit kept printing that commit's hash (rc1 showed 527daec0). `vcs_tag` now runs `scripts-common/vcs_version.py` at every build for the runtime and the bridge, so the hash follows the commit being built without a reconfigure. The hash is left out only when the commit's tag equals the project version.
- Options: none.
- Commits: b1b98e78f.

### Developer menu: the Anti-Culling header stays visible with the free camera
With the free camera on, Rendering > Anti-Culling used to disappear, which read as a missing feature. The header now stays and shows "Off while the free camera is on." in place of its controls. Anti-culling itself stays off in free camera mode.
- Options: none.
- Commits: a3eddc758.

### Remix API 1.x accepts 0.1000.x callers
The runtime's version check (`isVersionCompatible`) and the bridge client's accept callers built against the 0.1000.x header of `rebased-9-19` and rc1 when their own major is 1, because the interface table and the structs are the same as 1.0's. Plugins built for rc1 keep working unrebuilt, and the version-gated struct reads still apply to them. Every other 0.x caller, such as NVIDIA's 0.6.x or another fork's 0.1003.x, is still rejected.
- API: version check only, `REMIXAPI_VERSION` stays 1.0.0 (see `documentation/RemixApiChangelog.md` and [RemixApi-Migration.md](RemixApi-Migration.md), section 2).
- Commits: d41d1d892.

### NGX loads the runtime's feature DLLs first
NGX now searches the runtime directory first for feature DLLs (DLSS, DLSS-RR, DLSS-G, DLSS-NR), then the game's directory, then the working directory. A game that ships its own older copies, such as Portal with RTX's nvngx_dlssg.dll, no longer replaces the runtime's DLLs, and frame generation presets that need the runtime's DLSS-G build work again. To use a different DLL build, replace the file in the runtime directory.
- Commits: eabe8adeb.

### Opacity micromaps follow in-place topology changes
Geometry an entry owns is rebuilt in place when its triangles change, but the instance kept its opacity micromap source hash, requests and staged texel footprints, keyed by the instance. Footprints were then computed under the stale hash from the new triangles, and a bake could run on a table of the other size (`[OmmBake] rejected: ... texel-density table (N)`). An in-place rebuild now drops the instance's micromap data and makes it a candidate again, footprints are only computed for the triangle count their source hash was made from, and a bake that still finds a table smaller than its triangles drops it and waits for a new one instead of being rejected.
- Options: none (always on).
- Log: `[OmmTopology] frames a-b: topologyResets=N staleTexelTables=M` every 300 frames when non-zero.
- Test: `topology-churn-omm` in `tools/remix_replay/d3d9v2_scenarios.sh` ([frontend-conformance.md](frontend-conformance.md)).
- Commits: aeecd5af2.

### D3D9: draws that read past a vertex stream are rasterized, not dropped
The vertex range check returned Ignore, which removed the draw from the frame, raster included, while the old D3D9 path drew it. A failing draw now falls back to plain rasterization and stays out of ray tracing, and the check is exact: per stream element the ray tracing copy reads, the last vertex ends at `first + stride * (n - 1) + offset + size`, so a last vertex whose stride runs past the buffer end no longer fails (its copy is zero-padded).
- Options: none (always on).
- Log: `vertexRange` moved from the rejections to a new raster-fallback group, `[SceneInput] ... rasterFallback=N ...`.
- Test: `bad-values` gains a draw whose texcoord stream is one vertex short; `vertexRange=2`, `rasterFallback=2`.
- Commits: 8efd4371e.

### D3D9 v2: look-alike dynamic draws keep their own objects
Draws from dynamic or rewritten buffers are identified by shaders, layout, material and strides only, so look-alike objects share one key and were told apart by position alone. A draw could take another object's slot, refit that object's BLAS in place and keep its old positions as motion history, which showed as stretched, smeared geometry and flicker. Such a draw now takes a slot of its own shape (material, primitive and vertex count) before distance decides, and the backend rebuilds entry-owned geometry without history, and drops the instance's previous transform, when a draw does not continue the last one: the boxes do not overlap after growing by a quarter of the object's extent, or the center moved more than the extent (skinned and vertex-shader geometry: a whole extent of growth and two extents of travel).
- Options: none (always on).
- Log: `[D3D9v2] direct` shows `historyResets=N (jumps J) refitMotionMax=M`, `[D3D9v2] inputs` shows `matchShapeRejects`, and the first 32 resets log `[SceneHistory] reset at frame ...`.
- Test: `ring-reorder` in `tools/remix_replay/d3d9v2_scenarios.sh` ([frontend-conformance.md](frontend-conformance.md)).
- Commits: 8aca7c109.

### Cloud motion vectors and depth for upscaling and frame generation
NUMOS clouds are laid over the image in the composite, but the primary depth and screen-space motion vectors still belonged to the geometry under them, so frame generation (DLSS-G, FSR) and the temporal upscalers (DLSS, ray reconstruction, XeSS, FSR, TAA-U) moved the clouds with the ground and smeared them when the camera moved above a cloud deck. The composite now writes, where a cloud's opacity passes a threshold, the cloud's depth and motion vector into those buffers, reprojecting the cloud render's transmittance-weighted mean distance as a world-fixed point with the previous view-projection. The motion vector blends from the surface's to the cloud's over ±0.15 around the threshold and the depth switches at the threshold, because frame generation and the upscalers take one layer per pixel. Linear view Z, virtual motion vectors and everything the path tracer, denoisers, SHaRC, fog and volumetrics read are unchanged, and the upscaler bias mask is as before. Wind drift is not in the motion vectors yet.
- Options: added `rtx.numos.cloudMotionVectors` (default on) and `rtx.numos.cloudMotionVectorCoverage` (default 0.5). UI: Clouds > Motion vectors.
- Debug view: added "Cloud Motion Vector Mask" (914).
- Commits: a5be9671a.

### Tone curve anchor and shoulder in the color grade
The tone curve's anchor (where the shoulder starts, 0.18) and shoulder (how late and hard it bends, 0.01) were constants in the shader. They are now grade fields, so presets, blends, mixes and the Remix API carry the curve shape with the grade, and the tone curve chart has a handle for each. The defaults are the old constants, so the built-in presets are bit-identical (unit test `test_color_grade`). The clamps (anchor 0.01..0.5, shoulder 0.001..1) keep the curve monotonic and below the peak. Contrast still pivots on mid gray.
- Options: none. Preset files gain `grade.anchor` and `grade.shoulder`, and a missing key takes the default. The Color Grade editor has Curve Anchor and Curve Shoulder fields.
- API: `remixapi_ColorGradeEXT` gains `anchor` and `shoulder`, and an exact 0 in either takes the default. `REMIXAPI_COLOR_GRADE_VERSION` stays 1, since the struct has not shipped. docs/RemixApi.md, "Color grading (named exports)".
- Bridge: the grade crosses as 16 floats instead of 14, so the client and server must come from the same build.
- Commits: in the commit that adds this entry.

### Tone curve chart: draggable handles
The tone curve chart in the developer menu's tone mapping settings has handles that edit the settings that shape the curve, each handle one setting: a triangle on the input axis for the global exposure, a dot on the curve for the edited grade preset's contrast, and, with HDR output, a dot on the peak line for the peak brightness. A drag keeps the grab offset and shows the value, a double-click resets the setting to its default, the cursor changes over a handle, and the hover readout stays. The contrast handle edits the preset as the Color Grade fields do (unsaved until Save, Revert undoes it); on a built-in preset it is a read-only ring.
- Options: none added. The handles write `rtx.tonemap.exposureBias` and `rtx.tonemap.hdrPeakNits` on the layer the developer menu edits, and `grade.contrast` of the edited preset.
- Commits: in the commit that adds this entry.

### Color grade presets: editable in game, blended, and driven through the Remix API
The grade before the tone curve is data instead of a switch in the shader: a color matrix, color balance, saturation and contrast (rtx_color_grade_math.h), folded into one matrix and a contrast that the tone map passes read as push constants. The built-in grades become read-only presets with the same values: their folded constants are the old shader matrices bit for bit, and the tone curve chart gives the same values through the old and the new path (unit test `test_color_grade`). Preset files live in `rtx-remix/colorgrade`, one `<name>.conf` per preset in `rtx.conf` syntax, like the weather presets. The developer menu's tone mapping settings edit them live (Save, Save As, Revert, Delete; built-ins only Save As), the user menu has a preset picker, and the runtime blends from the grade on screen to each new one, eased, so a new target during a blend does not jump. Games pick, set, mix and save grades through five named exports, which the bridge forwards.
- Options: added `rtx.tonemap.gradePreset` (default "None", a user setting, so a game's rtx.conf can pick a default), `rtx.tonemap.gradeBlendSeconds` (default 0) and `rtx.tonemap.gradePresetDirectory` (default `rtx-remix/colorgrade`); removed `rtx.tonemap.grade`. All three are in the developer menu; the grade is a look, so the graphics presets do not set them.
- API: `remixapi_SetColorGradePreset`, `remixapi_SetColorGrade`, `remixapi_MixColorGradePresets`, `remixapi_GetColorGrade`, `remixapi_SaveColorGradePreset` and `remixapi_ColorGradeEXT` (sType 0x4E560004). docs/RemixApi.md, "Color grading".
- Bridge: the client exports the five names (d3d9_lss.def ordinals 41-45) and the server calls the runtime's exports. The command enum changed, so the client and server must come from the same build.
- Commits: in the commit that adds this entry.

### Tone curve credits: TheGreatHmmmmm, inspired by Prism
The tone curve and color grade in `tonemap_operator.slangh` are TheGreatHmmmmm's code under the MIT license, inspired by Prism by Jon, so the file, `CREDITS.md` and `ThirdPartyLicenses.txt` name TheGreatHmmmmm as the author and keep Prism's MIT notice for the code the curve is based on. The menus and the README no longer call the curve Prism: the primaries combo is "Tone Curve Primaries" with "Primaries 1" and "Primaries 2".
- Options: none.
- Commits: in the commit that adds this entry.

### Fix: dark frames when the pre-exposure steps
Ported from a game port branch. A pre-exposure step cleared the SHaRC cache, so for a frame or two every indirect path that ended in the cache returned almost nothing and the frame went dark. This is the same failure camera cuts caused before 442eb7060. The cache now keeps radiance at the pre-exposure of its last clear and converts on every read and deposit (`SharcArgs::cacheToFrame`), so a step keeps it. It clears only when the pre-exposure drifts more than 6 stops from the cache's. The SHaRC SDK submodule is unchanged.
- Options: none.
- Commits: in the commit that adds this entry.

### Tone mapping: a tone curve chart
Ported from a game port branch. The tone mapper's settings get a collapsible Tone Curve chart: the neutral curve that reaches the screen, with the current grade, primaries and peak, against input stops from the 0.18 anchor, beside the grade alone without the shoulder and the peak. Hovering reads the values. The chart evaluates a CPU copy of `tonemap()`, which must change with the shader.
- Options: none.
- Commits: in the commit that adds this entry.

### Screenshots: hotkey and user menu button, with HDR and SDR files in HDR
Ported from a game port branch. Print Screen or the user menu's Take Screenshot button saves the frame with the game's own UI and without the Remix menu or the DXVK HUD, copied at present and written by a worker thread so the game does not hitch. SDR output saves one 8-bit PNG of the back buffer; HDR10 output saves `<exe>_<date>_<time>_HDR.png` (16-bit BT.2020 PQ, 1.0 = UI nits as the present blit encodes it, with a PQ ICC profile, cLLi, sBIT and cHRM and no cICP chunk, as the NVIDIA app and SKIV write it, so Discord and SDR viewers show it right; the profile is CC0, `rtx_screenshot_pq_icc.h`) and `_SDR.png`, mapped from it as an HDR10 image is shown on an SDR display: paper white = 1, Prism's curve with a peak of 1 per channel in BT.709, clipped, gamma 2.2. The D3D9 swap chain, the external presenter and the D3D11 path (`FinishRemixFrame`) all capture; HDR files come only from D3D9 HDR10 output.
- Options: added `rtx.screenshot.hotkey` (default Print Screen) and `rtx.screenshot.folder` (default empty: a `Screenshots` folder next to the game's executable). UI: user menu, General > Screenshots, and the developer menu's Dev Settings (Take Screenshot, Screenshot Key, Screenshot Folder). Preset-independent: neither is a quality setting.
- Removed: the developer menu's "Include G-Buffer" checkbox (DDS dumps of intermediate images); its Take Screenshot button now saves this capture. The `DXVK_DUMP_SCREENSHOT_FRAME` test capture and its `rtx.captureDebugImage` G-buffer dumps are unchanged.
- `rtx.diagnostics.screenshotRequest` (host mark screenshots, "Save Screenshot to Log Folder") is saved by the same capture, at its old path and name, now also correct in HDR (converted to SDR, and without the Remix menu, which HDR draws into the back buffer). The asset exporter's PNG writer, added for it, is removed.
- Print Screen: Windows sends only its key up, so the ImGui Win32 backend submits a key down first, as later Dear ImGui versions do.
- PNGs are encoded with the Windows Imaging Component (an OS component, no new dependency).
- License: `rtx_screenshot_pq_icc.h` is a libjxl-generated profile whose copyright tag states CC0, included unmodified; `CREDITS.md` and `ThirdPartyLicenses.txt` name it.
- Commits: in the commits that add this entry.

### HDR output can be turned off in the user menu
Ported from a game port branch. `rtx.tonemap.hdrEnabled` is in the user menu (Other Settings, "Allow HDR Output (after restart)") and in the developer menu's tone mapping settings, so players can opt out of HDR without editing a file. `hdrEnabled`, `hdrPeakNits`, `hdrPaperWhiteNits` and `hdrUiNits` describe the player's display, so they are user settings and save to `user.conf`.
- Options: none added or removed.
- Commits: in the commit that adds this entry.

### Host settings: chosen settings in the user menu
Ported from a game port branch. A host setting registered with the new `REMIXAPI_HOST_SETTING_FLAG_USER_MENU` (0x4) also appears in the user menu's General tab, under Game Settings, with the same live control as in the developer menu's Host Settings tab. The flag value goes through the bridge unchanged, so the bridge needs no rebuild.
- Options: none.
- API: `REMIXAPI_HOST_SETTING_FLAG_USER_MENU` added to `remix_c.h` (documentation/RemixApiChangelog.md).
- Commits: in the commit that adds this entry.

### Menus show the release version with the product name
Ported from a game port branch. The user menu title, the startup message, the welcome window and the About tab show the release version from the build ID (its last word, when it starts with a digit) after the product name, such as "Remix Plus 1.0.0". A build ID without such a word shows the name alone.
- Options: none.
- Commits: in the commit that adds this entry.

### Night Brightness in the user graphics menu
Ported from a game port branch. The user menu's Graphics tab has a Night Settings section with a Night Brightness slider for `rtx.atmosphere.nightGainStops` (0 to +10 stops), shown while the NUMOS sky draws. The option is now a user setting, so the player's value saves to user.conf.
- Options: `rtx.atmosphere.nightGainStops` is now a user setting.
- Commits: in the commit that adds this entry.

### Denser user graphics menu with a fixed Donate button
Ported from a game port branch. The user menu (Alt+X) wasted most of its space on margins, a large memory bar and tall rows, so it is laid out again. A fixed area at the top holds the frame rate limit, a one-line video memory bar and, when `rtx.gui.donateUrl` is set, a large Donate button that cannot be scrolled away; the tab pages fill the rest of the window, their controls share one aligned label column, and a window wider than 64 font sizes shows each tab's sections in two columns. Section titles and the frame limit status use the theme's accent color. The footer buttons are rounded and of one height, Save takes the theme's accent color only while there are unsaved changes, and the NUMOS cloud quality and resolution choices draw their label on the left like the other rows.
- Options: none (the `rtx.gui.donateUrl` description now names the user menu).
- Commits: in the commit that adds this entry.

### Optional Donate button in the welcome window, the About tab and the user menu
Ported from a game port branch. A game's `rtx.conf` can set `rtx.gui.donateUrl`; the welcome window, the About tab and the top of the user menu's General tab then show a Donate button that opens it. Only https links are shown. It is empty by default, so nothing shows.
- Options: added `rtx.gui.donateUrl` (default empty; Dev Settings > UI Options > Donate Link).
- Commits: in the commit that adds this entry.

### Configurable product name, and a Remix Plus section in the About tab
Ported from a game port branch. The startup message, the welcome window, the developer menu title and the VRAM note show `rtx.gui.productName` where they said "Remix Plus", so a game's `rtx.conf` can name its own RTX release without game names in the runtime; the license text keeps the name RTX Remix. The About tab gains a Remix Plus section that says what the fork is, lists its major additions in player terms and states that it is not an official NVIDIA product; when the product name is not "Remix Plus" it starts with "<name> is built on Remix Plus.".
- Options: added `rtx.gui.productName` (default "Remix Plus", what the menus showed before; Dev Settings > UI Options > Product Name). Not a quality setting, so not part of the graphics presets.
- Commits: in the commit that adds this entry.

### Problem notice for mod conflicts, broken installs and crashes
Ported from a game port branch. A small notice on top of the game names the problems the game integration reports, and a crash or GPU crash in the previous session, together with the real log and crash dump folders and a configured help link, so players send the right files instead of only reporting that something broke. The notice stays until the user menu is opened, where a Problems section has buttons to open both folders, open or copy the help link and hide a problem for good. The game integration reports through `SetConfigVariable`, and the help text and link come from the game's `rtx.conf`, so the runtime has no game-specific text.
- Options: added `rtx.faultNotice.enable` (default off), `rtx.faultNotice.supportUrl` and `rtx.faultNotice.supportText` (default empty), and `rtx.faultNotice.hostReport` (set by the game integration, not saved). The first three are also in the developer menu under Dev Settings > UI Options.
- Commits: in the commit that adds this entry.

### User menu: DLSS-NR, haze and clouds, a developer menu guide, and a larger, scaled layout
Ported from a game port branch. The Alt+X user menu gains the DLSS 3D-Guided Neural Generation settings (General tab), NUMOS haze and cloud settings in place of the RTX Volumetrics section (Graphics tab, only while the sky mode is NUMOS), and a Developer Menu Guide tab that explains the developer menu's tabs, what is safe to change, and how settings are saved and reset. The menu opens centered at about half the screen's width and 70% of its height, is resizable, and draws in the menu font at a size picked from the atlas to match the output height (20 px at 1080p, 28 px at 1600p, 40 px at 2160p), with spacing, padding, tooltip width and a half-width widget column scaled to match and section headers in the theme's accent color.
- DLSS-NR: the user menu shows the runtime's own DLSS-NR drawer (`DxvkNeuralUplift::showImguiSettings`) without its Advanced Settings (pass count, network preset, highlight recovery, volumetric improvement), which stay in the developer menu. Without DLSS-NR support the section says so.
- Options: none added or removed. `rtx.atmosphere.aerialPerspective`, `aerosolDensity`, `hazeWorldScale`, `fogVisibilityMeters`, `aerialPerspectiveSceneShadow`, `aerialPerspectiveLocalLights`, `cloudEnabled`, `cloudCoverageMean`, `cloudDensity`, `cloudTypeMean`, `cloudShadowStrength`, `cloudPerformancePreset` and `cloudMarchRate` are now user settings, so menu changes save to `user.conf`; a game's `rtx.conf` values for them still apply until a player changes them.
- Presets: DLSS-NR is an opt-in effect and the haze and cloud settings are scene look, so the graphics presets and the DLSS preset set none of them.
- Commits: in the commit that adds this entry.

### Tonemapping: Prism with a modified curve, a grade, and HDR10 output
Ported from a game port branch. The selectable operators (ACES, Hable, AgX, Lottes, Psycho17, GT7, Neutwo) and Prism's full operator with its authoring solver are removed. Prism's design stays as the only tone mapper: a smooth per-channel Reinhard shoulder in Prism's primaries (selectable), after an optional grade, shared by the apply and DLSS-NR passes. HDR10 output follows Windows: with HDR on for the game's display, the curve rolls off to the peak brightness, the float back buffer holds the image relative to UI white so the game's UI composites over it unchanged, and the present blit converts to BT.2020 PQ on an RGB10A2 ST.2084 swap chain; with HDR off the output is plain SDR and no HDR controls are shown. HDR10 output is a D3D9 swap chain feature: the D3D11 path presents SDR.
- Options: added `rtx.tonemap.grade` (default None; Warm Amber and Olive Green are optional looks), `rtx.tonemap.primaries`, `rtx.tonemap.hdrEnabled` (on: follow Windows), `rtx.tonemap.hdrPeakNits` (1000), `hdrPaperWhiteNits` (203) and `hdrUiNits` (203); removed `rtx.tonemap.tonemapOperator` and every `rtx.tonemap.hable.*`, `agx.*`, `lottes.*`, `psycho17.*` and `prism.*` option, including `rtx.tonemap.prism.shoulderFunction` and the Prism tone curve chart.
- Also: `VK_EXT_swapchain_colorspace` is enabled, and `vk::PresenterDesc` holds 8 surface formats (16-bit back buffers wrote 5 into its 4). On a device with several swap chains, only the scene output sets the HDR state and draws the Remix menu.
- License: Prism's MIT notice is in `tonemap_operator.slangh`, `CREDITS.md` and `ThirdPartyLicenses.txt`. The notices of the removed RenoDX, GT7, Lottes and AgX operators are removed, with the PQ helpers only GT7 used.
- Commits: in the commit that adds this entry.

### Auto exposure: the channel-average meter only, centered lower; tonemapper controls trimmed
Ported from a game port branch. The Perceptual auto exposure (a Stockman-Sharpe Yf histogram with a cone-contrast observer) is removed, leaving the channel-average incident-light meter and all of its extensions, and the meter's center weighting now sits 10% of the frame height below the middle so the sky at the top of the frame weighs less. Color grading and User Brightness are removed from the tonemapper; User Brightness only reached the DLSS-NR passes and pre-exposure, not the main tonemap pass. The validated exposure defaults are unchanged.
- Options: removed `rtx.autoExposure.mode`, `rtx.autoExposure.lightAdaptTau`, `darkAdaptTau`, `targetAdaptedYf`, `maxExposure`, `rtx.tonemap.colorGradingEnabled`, `colorBalance`, `contrast`, `saturation`, `rtx.userBrightness` and `rtx.userBrightnessEVRange`. The Exposure Histogram debug view is removed.
- Commits: in the commit that adds this entry.

### Remix API version 1.0.0
`REMIXAPI_VERSION` goes from 0.1000.1 to 1.0.0 for the next release, so the Remix Plus API is a line of its own, distinct from NVIDIA dxvk-remix (0.x) and other forks (0.1003). Under the existing version check the runtime and the bridge client now reject every 0.x caller, including binaries built against the 0.1000.x header of `rebased-9-19` and rc1, and accept 1.x callers whose minor is at most theirs; the interface table and the structs are unchanged. `remix_replay` initializes the runtime with its own header's version and decodes recordings by their recorded version, so recordings made at 0.1000.x still replay. A migration guide for integrators coming from `rebased-9-19` is in [RemixApi-Migration.md](RemixApi-Migration.md).
- API: `REMIXAPI_VERSION` 1.0.0 (see `documentation/RemixApiChangelog.md`). Rebuild plugins, sample hosts, the bridge client and server, and tools that load the runtime against the new header.
- Options: none.
- Commits: in the commit that adds this entry.
- Docs: [RemixApi-Migration.md](RemixApi-Migration.md).

## 2026-10-26

### External frame export for editors
A host can share the presented frame with another Vulkan device or process through the new named export `remixapi_ConfigureExternalFrame`: every Present copies the back buffer into an exported R8G8B8A8_UNORM image and hands it over with a ready / released pair of binary semaphores, so an editor shows Remix's output in its own viewport without a CPU readback.
- Options: none. The export is off until a host calls the function, and costs one check per Present while off.
- API: `remixapi_ConfigureExternalFrame`, `remixapi_ExternalFrameEXT` (`REMIXAPI_STRUCT_TYPE_EXTERNAL_FRAME_EXT` = `0x4E560003`), `REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE` (`0x4E560001`). `remixapi_Interface` is unchanged.
- UI: "External frame: off / WxH / unavailable: <reason>" in the developer menu's Development tab.
- While the export is on, Present returns only once the copy's submission is in the Vulkan queue (a CPU wait for the command stream and submission threads, not for the GPU), so the consumer can wait on the ready semaphore right away.
- The copy is taken before frame generation and before the developer menu is drawn, so the image carries the rendered frames without either.
- Commits: a5cde1d84, 2252baa1c.
- Docs: [RemixApi.md, External frame](RemixApi.md#external-frame)

### DLSS Frame Generation preset (DLFG Lite)
Ported from upstream `09808cc70` and `97355c1a1`: DLSS Frame Generation can run NVIDIA's lightweight model (preset C) instead of the standard model (preset A), switchable at runtime, which recreates the feature without a restart. `nvngx_dlssg.dll` now comes from the `rtx-remix-ngx_sdk_dlfg` package version 5 (310.9.16) instead of `submodules/dlss` (310.9.1), because only the newer library knows the lightweight model; the `submodules/dlss` pin is unchanged. A failed feature creation or evaluation no longer leaves the swapchain image undefined: the rendered frame is copied in its place, and picking a preset clears the failure. NGX calls are serialized by one mutex because the frame generation thread and the render thread both call NGX.
- Options: added `rtx.dlfg.litePreset` (default false, preset A). Graphics presets: Ultra and High leave it at the default, Medium and Low set it to true (preset C), as upstream does.
- UI: "DLSS Frame Generation Preset" (A / C) under Frame Generation when DLSS Frame Generation is selected, and also while it has failed; the status line names the active preset.
- Also from upstream `c1a891bf8`: graphics pipeline handles are read under the pipeline lock, and the submission queue recycles a finished command list before it wakes threads waiting for the queue to drain. Its third fix, the duplicate swapchain acquire wait in DLSS Frame Generation, was already in the trunk (`616df3dc2`).
- License: the package's LICENSE.txt (NVIDIA SDK license of July 26, 2018 with the RTX supplement of September 18, 2018) is reproduced in `ThirdPartyLicenses.txt`.
- Commits: e915abe4a.

### Stress mode for timing and lifetime bugs
New debug options under `rtx.debug.stress.*` make the backend's threads lag and reuse slots early, so the bugs that need a loaded machine (such as the task-slot crash fixed on 2026-10-25) show up in the testhost. `delayUs` and `delayChance` add a random delay at the start of worker thread pool tasks, command stream chunks and scene command drains; `forceSlotReuse` leaves the worker pools one task slot per worker and rewinds the staged bone matrix blocks at every draw; `seed` picks the random sequence and is logged as `[Stress] on: ... seed=<n>`, so a failing run repeats. While stress is off each site costs one load and one predictable branch. The options are in the developer menu under Stress Mode and are never saved. `tools/remix_replay/d3d9v2_scenarios.sh` runs the whole suite stressed with `STRESS=1 SEEDS="1 2 3"`.
- Options: added `rtx.debug.stress.delayUs` (0, off), `rtx.debug.stress.delayChance` (0.1), `rtx.debug.stress.forceSlotReuse` (false), `rtx.debug.stress.seed` (1).
- Test: unit test `util_threadpool` runs the lagging-consumer case under stress. A runtime with the old task-slot bug put back passes skinned, skinned-passenger, repeat and api-caller-threads unstressed and crashes or hangs in all of them stressed. The whole suite (d3d9 and api) under stress, seeds 1, 2 and 3: 380 pass, 0 fail each. [frontend-conformance.md](frontend-conformance.md), "Stress mode".
- Commits: 56b89d6c6, 67880cbf9, 2d2299c96, 6c3aab2ea.

### Fix: ray tracing pipeline compiles no longer hang when the finalizer pool is full
A ray tracing pipeline compile keeps one finalizer task per extra join until its own join returns, and the finalizer retried until a task slot was free. When the compiles in flight held every slot, nothing could free one and the compile hung. With the full pool this needed more joins in flight than 1024 slots per thread; stress mode found it at frame 0. A compile now joins on its own thread when no slot is free.
- Options: none.
- Test: stressed suite, twice-overlay and twice-overlay-first (hung before, pass now).
- Commits: a233176a8.

### DLSS-NR works out of the box: SDK package 2 and its DLL ship with the runtime
The DLSS-NR package (`rtx-remix-ngx_sdk_dlnr`) moves from version 1, which had only headers, to version 2, as upstream did in 09808cc70, and the build installs its `nvngx_dlssnr.dll` (310.9.16) next to `d3d9.dll`, so DLSS-NR no longer fails with FeatureNotFound when no DLL was deployed by hand. Version 2 drops the global tone strength input and combines the per-material control mask with the automatic character mask instead of replacing it, so the control mask is now written and passed whenever DLSS-NR runs, and Volumetric Improvement works with Auto Mask on. `ThirdPartyLicenses.txt` names the DLL under the NVIDIA RTX SDKs license, whose text is unchanged.
- Options: added `rtx.neuralUplift.maskBlendMode` (default None, which keeps the control mask's values). `rtx.neuralUplift.useAutoMask` now adds the automatic mask to the control mask instead of replacing it. Preset-independent: it changes the look, not the cost.
- Commits: in the commit that adds this entry.

### DLSS-NR loads only through the NGX core
The snippet backend, which loaded nvngx_dlssnr.dll directly and redirected its GetModuleFileNameW import to get past the DLL's caller check, is removed: it bypassed a restriction NVIDIA put in the DLL. DLSS-NR is now created and evaluated only through the driver's NGX core, like any game, and NGX's own availability answer is the only gate. NGX looks for feature DLLs in the game's directory first (the executable's directory, or the working directory when the executable is in the runtime directory), then the working directory, then the runtime directory, so an nvngx_dlssnr.dll placed beside the game takes precedence over the runtime's copy. At NGX startup one log line names the nvngx_dlssnr.dll in use, its file version and NGX's availability answer, and the menu's not-available text lists where NGX looks.
- Options: removed `rtx.neuralUplift.backend` and `rtx.neuralUplift.bypassCallerCheck`.
- Commits: in the commit that adds this entry.

### The Weather Presets window is the weather editor, with seed tools, and older preset files are imported
The pop-out Weather Presets window (Sky > Weather > Open Weather Presets) replaces the tree editor in the Weather tab, with the layout and workflows of the older game preset window: Save, Reload from file and Load preset file (any `.conf` path, copied into the preset folder), one preset list (the game's presets, then the built-in ones) with Add, Duplicate and Delete, an editor with Rename, Save as new file, Enabled, live Preview and a per-preset Revert, "Tune this weather with the Sky sliders..." (Save look / Cancel), "Save current look to this weather", a Weathers list (Add current weather, Add by id, Remove), and sections Clouds, Second layer, Wind, Atmosphere, Sun, Lightning, Fog and Other settings, each setting ticked to override it. Every NUMOS weather field has a row, with the range of its Sky tab slider. The seed tools moved from Setup into the window: Randomize shows a random weather (each weather field with a row drawn uniformly from its slider range, placement, heights and colors kept, the user's settings untouched) and puts its seed in the box, Load from seed applies a seed, and Save seed as preset writes the seed's look to a new preset file. The preset files gain `x<value>` multipliers on the user's own setting (per channel for colors) and `weather.enabled = false`, and `rtx.weather.legacyPresetFile` converts each section of an older `[name]`-section preset file into a preset file once (a same-named preset is replaced, keeps its bindings and is backed up as `.conf.bak`), which brings back hand-tuned looks such as a Glowing Sea. The conversion table is in [RemixSkyAPI.md](RemixSkyAPI.md#older-preset-files).
- Options: added `rtx.weather.legacyPresetFile` (NoSave, default empty: no import; a text field in the window's Files section).
- Commits: fb6860d14 and 8779e4c22 (cherry-picked), and the commit that adds this text.

### Remix Plus menu theme
A new "Remix Plus Theme" (plum, rose and cream) is the default menu theme. Fields and checkboxes have a lighter fill and a light border so they stand out from the window, and the shader progress bar and frame-limit text follow the theme accent.
- Options: `rtx.gui.themeGui` gains `RemixPlus` (value 3) and defaults to it; values 0-2 are unchanged.
- Commits: in the commit that adds this entry.

### Third-party notices for the public binary build
`ThirdPartyLicenses.txt` was missing the notices of several components the runtime compiles in or ships next to it. It now carries DLSS (current SDK license), XeSS and its third-party programs, FidelityFX, NVAPI, OpenVR, the RTX IO components (libdeflate, GDeflate), ImPlot, GLM, the Pixar HdMeshUtil notice, the RenoDX, Prism, GT7, Lottes and AgX tone mapper notices, simplex noise, the Khronos CC-BY-4.0 attribution for the software opacity micromap index, the Blender notice for the NUMOS atmosphere, Roboto Mono, Detours, OpenUSD, oneTBB, Dear ImGui, sentry-native, Crashpad, the CUDA runtime and NVRTC, and NVIDIA Reflex, and it names NRD, RTXDI, SHaRC, NRC, RTXCR and DLSS as the components under the NVIDIA RTX SDKs license.
- Options: none.
- Commits: in the commit that adds this entry.

### The UI names Remix Plus and states it is not NVIDIA's
The About box said "Produced by NVIDIA Lightspeed Studios", and the menus, the welcome window, the splash message and the crash dialog called the build RTX Remix. NVIDIA's SDK licenses forbid implying NVIDIA sponsorship or endorsement, so these now name Remix Plus, and the About box says it is a community fork of NVIDIA RTX Remix, not affiliated with or endorsed by NVIDIA. The upstream credits list stays, introduced as credits for work on RTX Remix. Window IDs, files, internal identifiers and log tags are unchanged.
- Options: none.
- Commits: in the commit that adds this entry.

### The Remix menu uses Inter instead of NVIDIA Sans
The NVIDIA Sans fonts carry no redistribution grant, so they are no longer embedded in `d3d9.dll`. Menu text now uses Inter 4.1 (SIL Open Font License 1.1, unmodified, in `src/dxvk/imgui/fonts/Inter`): Inter Medium for regular and large text, Inter Bold for bold text. Digits still use Roboto Mono Regular so numbers keep a fixed width.
- Options: none.
- Commits: in the commit that adds this entry.

### RTXDI used unmodified from NVIDIA
`submodules/rtxdi` now points at NVIDIA's own repository (NVIDIA-RTX/RTXDI, branch `remix`, commit 7835387, the same tree as the commit upstream dxvk-remix pins) instead of the RemixProjGroup fork, whose last commit edited three SDK volumetrics headers. The NVIDIA RTX SDKs license allows modifying only sample code, so the edits moved into our own code with the same results: the fog sun gain is folded into the scattering terms the fog integral reads, the surface consumer gain and grid-edge fade wrap `evalVolumetricNEE` (`evalVolumetricConsumerNEE`), and the RTXDI application bridge applies the cloud shadow on the sun and moons in the volume integrate pass. The cloud sky ambient term in the froxel cache, which was always off, is gone. `ThirdPartyLicenses.txt` has an RTXDI section with NVIDIA's notice.
- Options: none changed. `rtx.volumetrics.fogSunVisibilityGain` is floored at 1e-6 in the fold, so 0 leaves a negligible trace of the cached light in the fog instead of none.
- Commits: def86d1d8, merged in the commit that adds this line.

### Fix: skinned draws with a per-character view no longer move the camera or swap characters
A host that moves a fixed-function skinned character's root translation into the draw's view matrix (a fixed-function proxy for a game can do this) made that view the frame's main camera whenever a skinned draw came first: a camera cut and one back, a frame rendered from the wrong place, clouds anchored there, and anti-culling turned off. All copies of a model also shared one bone centroid, so skinned objects were paired with the wrong character. Skinned draws (any fixed-function vertex blending, also one whose single bone the runtime bakes into its transform) now set up no camera once a Main camera is known, their skinning is decomposed with the frame camera the app thread matched them with (a skinned draw that comes before the frame's first camera waits on the render thread until that camera is set up), the skin centroid is matched in the frame camera's world space, and a camera cut counts only when the camera has not returned by the next frame (the per-frame cut flag in object lifetime is gone, the kept cut covers it).
- Options: none.
- Measured: `skinned-view-root`, 720 frames: 719 camera cuts and 2 skinned updates per frame from swapped characters before; after, only the scenario's one real camera jump is a cut, and no character swaps. With `rtx.d3d9v2.log`, each kept cut logs the draw that set up the Main camera (`[D3D9v2] camera cut kept at frame`).
- Test: the `skinned-view-root` scenario in `d3d9v2_scenarios.sh` ([frontend-conformance.md](frontend-conformance.md), skinned-view).

### Fix: atmosphere settings migrate before the startup shader prewarm
The deprecated atmosphere scale keys (`rtx.atmosphere.cloudWorldCompression` and the others that became `rtx.atmosphere.worldScale`) migrated at the first atmosphere frame, after the startup prewarm, so the prewarm ran with the old values and the migrated ones changed the options during play. They now migrate before the prewarm.
- Options: none.

### Fix: D3D9 objects drawn from rewritten buffers no longer leave a copy behind
A software-skinned body in a moving vehicle (Vice City's player while driving) could show a second copy at its position of a frame or two before. Three changes fix it.
- **Leaving in the same frame.** The D3D9 frontend hides an object the game stopped drawing in the frame it stops. Before, the object stayed in the scene until the app thread's destroy arrived one or two frames later.
- **Matching by first vertex.** A draw from a rewritten or dynamic buffer is matched to its object by the world position of its first vertex. Before, it was matched by its world translation, which is the same for every draw a game writes in world space with an identity world matrix.
- **Taking over motion history.** A new object that replaces an object of the same mesh in the same frame takes over its motion history (previous transform and previous positions), and a second update of a deforming object in one frame refits it in place with its history.

The geometry hash memo also keys on the vertex declaration and the first stage's texcoord index, so a draw of the same bytes through another texcoord set no longer reuses the other set's texcoord hash, and the D3D9 change test compares every stage's texcoord index.
- Options: none. `[D3D9v2] direct` reports `recreations=`, `hiddenUnseen=` and `historyResets=`.
- Test: `skinned-passenger` and `texcoord-index` in `tools/remix_replay/d3d9v2_scenarios.sh`.
- Commits: merged in d171cd3a5.

## 2026-10-25

### Fix: a second D3D9 swapchain no longer ends the scene frame
Every swapchain's Present ended the scene frame, so a game with a second window split each frame in two: the frontend aged its objects twice as fast and the ray traced image went into the wrong back buffer. Only the scene output ends the frame and shows the ray traced image now: the implicit swapchain, or, while it has never presented, the first other swapchain that presents (until it is destroyed). Other swapchains present their own back buffer, without the Remix GUI, the Reflex frame markers or a Remix frame count, and drawing into their back buffer no longer changes the scene's resolution.
- Options: none.
- Test: the `multi-output` case (`--d3d9 multi-output` against `--clean`, and `--d3d9 multi-output-extra`), [frontend-conformance.md](frontend-conformance.md).

### Fix: Remix API calls from several threads on the API's D3D9 device
The API's D3D9 device wrote API commands into the command stream without a lock, so calls from two host threads could interleave, and a draw on one thread could overtake another thread's flush of the batched mesh creates it uses. The device is now locked like the D3D11 host (every API command and the device's own calls take the device lock), and every drain of the batched creates (draw-time flush, `remixapi_Present`, the per-present light flush) emits under the API's mutex. The swapchain's end-of-frame command also takes the device lock. Lock order: the API's mutex before the device lock; the command stream thread takes neither.
- Options: none.
- Test: the `caller-threads` case (`--caller-threads 4` against `--caller-threads 1`), [frontend-conformance.md](frontend-conformance.md).

### Fix: the VRAM pressure level follows demand, not free space inside chunks
The pressure level followed the driver's usage, which counts the free space inside the allocator's chunks. That space cannot go back to the driver while one live resource sits in its chunk, so on 8-12 GB cards it alone (0.9-1.9 GB in one game's logs) held the level at Elevated or above and halved the micromap cache and shrank the replacement-texture budget without a real shortage. The level, and the level and usage the host sees, now follow demand: driver usage minus that free space, which new allocations fill first. While driver usage alone is above the Elevated threshold, idle pooled BLASes, oversized scratch and spare empty chunks are freed at level 0 too, which costs no quality. The separate host level is gone, since it is now the same level.
- Options: default changed `rtx.vramBudget.elevatedPercent` 80 → 90 (its value when the level last followed demand). `freeIdleAccelMemory` and `releaseEmptyChunks` also act while driver usage is above `elevatedPercent`; `highPercent` also decides when allocations skip draining chunks.
- API: `remixapi_GetMemoryPressure` reports the runtime's own level; `usageBytes` is demand as before.
- Test: testhost `--vram-budget 8192` (fills 4 MiB textures to 93% demand, frees three of four, refills to 96%). Trunk: FAIL, runtime level 3 at 31.6% demand with driver usage at 97.4%. Fix: PASS, level 0 at 31.6% demand (driver usage 97.4%, reclaiming), and the refill went into the free space (driver usage flat) until demand reached 90.9% (level 1) and 96.4% (level 2). The new `--light-resend` and `--light-recreate K` options join `--light-updates`.
- Commits: b740aac77.

### Input checks at the scene interface, and the first conformance cases
Every call into the scene interface and the Remix API entry is now checked: non-finite transforms and cameras, empty or inconsistent meshes, unknown or repeated handles are rejected, and non-finite positions, indices past the vertex count, non-finite texture transforms, clip planes and bones, too many bones and missing bones (identity, as in D3D9) are fixed. Each is counted in one `[SceneInput] rejected=<n> fixed=<n> ... <reason>=<n>` line every 300 frames when anything was counted. The D3D9 frontend skips and counts a draw whose indices reach past its vertex buffer (a 64-bit range check per stream, always on), a destroy of a mesh drops its pending batched create, and the instance matcher no longer matches a NaN position. The new `bad-values` and `lifecycle` cases run on both testhost frontends (`docs/frontend-conformance.md`).
- Options: removed `rtx.validateCPUIndexData` (the range check is always on and skips the draw instead of throwing).
- Remix API behavior: `DrawInstance`, `CreateRetainedInstance(s)` and `UpdateRetainedInstance` return `INVALID_ARGUMENTS` for a non-finite transform or a null bone or instance array with a count; `CreateMesh(Batched)` drops empty or inconsistent surfaces and returns `INVALID_ARGUMENTS` when none is left; `UpdateRetainedInstance` of a destroyed handle no longer brings it back.
- Commits: ef1f48fd5.
- Docs: [frontend-conformance.md](frontend-conformance.md).

### Fix: micromaps age only on frames that trace the scene
Opacity micromap use and eviction ages (the LRU's `rtx.opacityMicromap.cache.minUsageFrameAgeBeforeEviction` and the VRAM budget's trims, `requestTrim`) counted device frames. A host that rasterizes frames without ray tracing (a menu drawn by the game, a game's lockpick screen) aged every micromap during them, so the first trim after about 600 such frames evicted the whole cache, including micromaps the scene's merged BLASes were built with, and the next ray-traced frame rebuilt and rebaked everything at once: a 4 s GPU stall and device loss on a laptop RTX 5080. The manager now counts traced frames (`onFrameStart`, once per device frame that builds the acceleration structures) and stamps and ages micromaps by that count, so raster-only frames age nothing and the micromaps the scene holds (refreshed each traced frame by `keepMergedBlasMicromapsInUse`) are still young when tracing resumes. Evictions forced by a lower VRAM budget are unchanged.
- Options: none; the eviction and trim ages are now in traced frames.
- Commits: eddae1bbe.

### Retained commands apply in command-stream order
Retained instance commands go to the scene's queue straight from the API thread, while everything else a host sends (`CreateMesh` and the batched mesh flush, `SetupCamera`, `DrawInstance`, D3D9 draws, `DestroyMesh`) is ordered on the command stream. Every drain applied all queued batches, so a drain that ran late on the render thread also applied batches pushed after it was emitted, up to the next frame's frame marker and origin: an instance could be built before its mesh was registered, moves, hides and destroys landed a frame early against the draws around them, a device frame could run the retained frame twice and the next none, and two moves in one drain rebuilt an instance instead of relocating it. a game showed distant terrain blocks and other objects flickering or missing for a frame while the player moved.

Each batch now carries a sequence number taken when it is pushed. Every drain carries the sequence number pushed so far when it was emitted (`SceneCommandQueue::issued`): `DrawRetainedInstances`, `DestroyMesh` and `DestroyMaterial` capture it in their command-stream lambdas, and the D3D9 and D3D11 injections capture it where they emit `injectRTX`. A drain applies batches up to its bound and no further, so retained commands take effect where the host made them relative to its other calls. At most one retained frame marker applies per device frame; a later one waits, with the batches behind it, for the next frame (which may then apply two, so a backlog shrinks). The batches no longer record their meshes: a mesh created before an instance is registered before any drain bounded after the instance. A retained instance that still finds no mesh is rebuilt when the mesh registers (below).
- Options: none.
- Commits: be5a4cfd4, 015a99702; it replaces a330ac004 and 821bd2ff2 (holds on mesh registration).

### Fix: retained instances built before their API mesh is registered are rebuilt
Retained instance commands reach the scene through their own queue, while `remixapi_CreateMesh` registers the mesh through the command stream. A drain that ran before the registration built the instance with no mesh, and a first registration of a mesh handle noted no change, so the instance stayed empty. A host that rebuilds a mesh by creating the new mesh and its instance and then destroying the old ones lost objects for good (a game's distant terrain blocks, rebuilt as the player walks). `AssetReplacer::registerExternalMesh` now notes a new handle as a changed asset, as material registration already does, so the waiting entry is rebuilt; the asset epoch is left alone.
- Options: none.
- Test: `remix_testhost --clusters N --stream K --create-first` rebuilds K cubes a frame in that order; every cube must stay visible.
- Commits: 933bb1001.

### Fix: the HUD toggle works when dxvk.hud selects no item
With `dxvk.hud = 0` or no HUD configuration (Half-Life 2 RTX ships `dxvk.hud = 0`), the HUD had no items, so Alt+H toggled an empty HUD. Such a configuration now gets the items of `dxvk.hud = 1`, and the HUD starts hidden until it is toggled on (a runtime value, not saved). Configurations that select items are unchanged.
- Options: none; `rtx.showDxvkHud`'s description says how the fallback works.

### Fix: a host's cleared per-draw render state no longer marks every draw
A host that clears the per-draw marker render state to a sentinel with the marker bit set (for example 0xFEFEFEFE) put every draw on the per-draw path. `rtx.d3d9v2.perDrawRenderStateUnmarkedValue` names that value, and a draw whose render state equals it is never marked.
- Options: added `rtx.d3d9v2.perDrawRenderStateUnmarkedValue` (default 0 = none, so other hosts are unaffected), with a hex field in the D3D9 frontend panel. Integer options in config files now accept `0x` hex as a 32-bit pattern, and decimal values for unsigned options their whole range. Values above 2147483647 were rejected before, so such an option silently kept its default (unsigned options are stored as int).
- Test: the new D3D9 scenario `per-draw-sentinel` draws every unmarked draw with 0xFEFEFEFE.

### Fix: fixed-function skinning reads no bone matrix past the staged ones
Blend indices can name bones above the highest world matrix the game has set, and the skinning task read those past the bone matrices it had staged. Such bones now get the identity matrix, the value the D3D9 state holds for a world matrix that was never set.
- Options: none.

### Fix: crash or hang when the CS thread falls far behind the D3D9 thread
The D3D9 geometry worker pool reused a task slot as soon as its task had run, even while the draw that owned the slot's result still waited in the queue for the CS thread. A CS thread more than about 5,500 draws behind (a game in the background, a shared GPU) then read another draw's geometry hashes as its bone matrices and crashed, or waited forever for a result. A slot is now reused only after its task has run and its result was read or dropped, and when no slot is free the D3D9 thread runs the task itself, so no geometry hash, bounds or skinning result is lost. `Future` and the D3D9 draw record are move-only, so a queued draw no longer copies its bone matrices. A memoized geometry hash takes no task slot. A block of staged bone matrices is written again only after every skinning task that reads it has finished.
- Options: none.
- Test: unit test `util_threadpool` covers held, dropped, moved and canceled Futures, result lifetimes, and a consumer that falls behind by more draws than the pool has slots. Its held-Future case gives a later task's result with the old pool. Release: D3D9 suite 181 pass / 0 fail against I6f; scene A 56.4 dB and scene B 53.6 dB against trunk with 0 `[SceneCheck]` lines, testhost 5/5. R1 hit the known intermittent device loss at frame 11979.
- Commits: 0a29467fc.

### Fix: skinned Remix API instances keep their geometry and are refit every pose
A skinned instance drawn every frame on the transient lane got a new geometry entry every other frame: the retained scene's settle step stamped the instance (`preserveInstance`, which sets `BlasEntry::frameLastTouched`) before its draw in the same frame, and `RetainedScene::acquireGeometry` read that stamp as "already updated this frame". It then built a fresh entry, so half of all pose changes were full BLAS builds of new geometry without previous positions (motion vectors), and the skinned characters lagged behind their pose. Geometry now records the frame a draw updated it (`Geometry::frameUpdated`), which preserve stamps do not touch. The transient lane's instances are also no longer queued for settling, because their own draws and `keep()` stamp them. `rtx.scene.selfCheckFrames` now also checks every skinned BLAS every frame: it must hold the drawn pose, be built or refit from the skinned vertices, not read skinning submitted after the build, and keep its entry and vertex history. Failures are logged as `[SceneCheck]`. `remix_testhost --skinned N --skinned-dense` draws skinned cubes large enough to get their own BLAS, skinned on the GPU.
- Options: none.
- Test: testhost `--skinned 32` and `--skinned 32 --skinned-dense` with the check: before the fix, 30 `[SceneCheck]` lines (all 32 geometries recreated every other frame; per-geometry BLAS built 16 / refit 16 per frame); after the fix, 0 lines (refit 31 per frame, plus the `rtx.maxBlasRefitsBeforeRebuild` rebuilds). D3D9 suite 181 pass / 0 fail against I6f with equal counters. Scene A 56.7 dB and scene B 53.7 dB against trunk with 0 `[SceneCheck]` lines, R1 exit 0, testhost 6/6. The scene A replay's per-geometry build and refit counts are identical before and after.
- Commits: 3c9a5ab88.

### Fix: debug builds no longer assert on the RTXDI reservoir alias with Light BVH light sampling
The Light BVH select pass binds the RTXDI reservoir buffer as a write, so it takes the buffer back from the transmission PSR data that aliases it, and the integrators register their reservoir reads whenever RTXDI or the select pass fills the reservoirs (`RtxOptions::primaryReservoirsActive`). Development builds no longer stop at frame 0 with `[AliasedResource] WAR hazard detected`; release output is unchanged.
- Options: none.
- Test: a debugoptimized build runs every D3D9 scenario without the alias assert (the instancer scenario stops at an unrelated `rtx_hashing.h` assert). Release: D3D9 suite 181 pass / 0 fail against I6f with equal counters; scene A 56.4 dB and scene B 53.7 dB against trunk with 0 `[SceneCheck]` lines, testhost 5/5. R1 hit the known intermittent device loss at frame 11981.
- Commits: 8b7a74245.

### Changed: the backend names no D3D11 or DXGI type, and the Remix API's D3D11 host is a frontend (interface step I6f)
The D3D11 host (`RegisterD3D11Device`, `RenderD3D11`, `DrawScreenOverlayD3D11(Ex)` and the `Prepare` / `Import` / `Replace` / `ReleaseD3D11Texture` calls) moved to `src/frontends/api/api_d3d11_host.cpp`, built with the D3D11 module, and reaches the backend through neutral calls in `rtx_remix_api_device.h`. The build check now also rejects any backend include of `src/d3d11/`, `src/d3d10/`, `src/dxgi/` or `src/dxbc/` and any D3D11, D3D10 or DXGI SDK or module type, with no allowlist; `util_shared_res` moved to `src/d3d9/d3d9_shared_res`. Images, counters and the Remix API are unchanged.
- Options: none.
- Test: D3D9 suite 181 pass / 0 fail against I6e; scene A 56.5 dB and scene B 53.6 dB against trunk with 0 `[SceneCheck]` lines, R1 exit 0, testhost 5/5.
- Commits: b3f71eba3, 9a0a04c03.

### Fix: `remixapi_Present` resizes when either window dimension changes
After presenting, the API's D3D9 device resizes its swapchain to the window's client area. It did so only when both the width and the height had changed, so a window resized in one dimension kept a stretched back buffer, and every Present leaked a swapchain reference. It now resets the swapchain when either dimension differs and releases the reference.
- Options: none.
- Commits: 2a73792a3.

### Fix: `dxvk_CopyRenderingOutput` releases the back buffer
Each call took a reference on the device's back buffer surface and never released it, so a host that copied an output every frame leaked one back-buffer reference per call. It now releases it, and a failed `GetBackBuffer` leaves the final-color copy out instead of dereferencing null.
- Options: none.
- Commits: 9f2a1db64.

### Fix: `remixapi_StartupInfo::combineGuiInFinalColor` takes effect
`Startup` and `dxvk_CreateD3D9` stored the field in a variable nothing read, so the external presenter (`rtx.gui.enableExternalPresenter`) always drew the Remix GUI into the final color. They now set the presenter's flag, so a host that passes false gets the GUI only through `dxvk_CopyRenderingOutput` with the GUI output type, as the field documents. A host that zero-initializes `remixapi_StartupInfo` now passes false; `dxvk_CreateD3D9` still sets it for non-editor hosts.
- Options: none.
- Commits: 08f4e7ba9.

## 2026-10-24

### Changed: the backend names no D3D9 type, and the Remix API's D3D9 device is a frontend (interface step I6e)
The Remix API's D3D9 device (Startup, `dxvk_CreateD3D9`, `dxvk_RegisterD3D9Device` and the `dxvk_` calls that take D3D9 objects) moved to `src/frontends/api/`, and the backend reaches the registered host device only through an abstract `RemixApiDevice`. The value types a draw is made of moved to `rtx_scene_types.h` on the frontend door, the D3D9 record carries the camera classifier's `CameraClass`, and the build check is absolute: no backend file includes the D3D9 module or names `DrawCallState`, `D3D9Rtx`, a D3D9 SDK type or a D3D9 module type, with no allowlist. Images, counters, hashes and the Remix API are unchanged.
- Options: none. The D3D9 frontend draws its own option controls (Parameter Tuning heuristics, Shader Support, the memoized-hash self-check) at the same places in the menu; the API-only build, where they have no effect, no longer shows them. `scripts-common/frontend_debt.txt` and the `[DescriptionParity]` development check are deleted. `d3d9v2_scenarios.sh` runs beside a game.
- Test: D3D9 suite 181 pass / 0 fail, scene counters equal I6d's apart from timing, memory and the particle scenarios' random triangle counts; scene A 56.6 dB and scene B 53.7 dB against trunk, R1 exit 0 with 0 `[SceneCheck]` lines, testhost 5/5.
- Commits: 10b0cc4db, 04a375ca8, 0a7a540f3, 6f3d29bea, 9e04c621b.

### Changed: the D3D9 frontend describes its draws, and `DrawCallState` leaves the backend (interface step I6d)
The D3D9 frontend now hands the scene complete `SceneInstanceDesc` descriptions (legacy material, texture transform and texgen, clip plane, skinning record, raster flags), finalizes its own draws with the scene interface's camera query, and owns `DrawCallState` with its D3D9 heuristics and its geometry and skinning futures in `src/frontends/d3d9/`. The backend builds every draw record from a description and receives final geometry hashes and bounds, so no backend file names `DrawCallState` any more. Images, counters and hashes are unchanged; a scene entry no longer keeps the original D3D9 geometry buffers alive.
- Options: none. Interface: `SceneInstanceDesc` gains `legacyMaterial`, `textureTransform`, `texGen`, `clipPlane`, `vertexShader`, `raytracedRenderTarget` and `skinning` (replacing `boneTransforms`); `SceneInterface` gains `lastSetupCamera()` and `resolveMaterial()`. `DrawCallService` and `rtx_frontend_draw_call.h` are deleted.
- Test: development builds check every D3D9 description against the frontend's own draw (`[DescriptionParity]`, deleted in I6e). Gate: D3D9 suite 179 pass / 0 fail, parity 18682 descriptions / 0 mismatches, scene A 56.4 dB and scene B 53.6 dB against trunk.
- Commits: 7e7e23249, f9085b6a7, 4fdcd3007.

### Fix: declined per-draw D3D9 draws are drawn
A host-marked per-draw draw that the transient lane declines (a particle emitter, a light-converted texture or a particle material) was dropped with "External mesh has no submeshes", because the per-frame external path looked its geometry up as an API mesh. That path now takes the description's own submeshes, skips the API mesh-replacement lookup for frontend-resolved draws, and never preserves them, so the draw is built with its own camera, cull mode, material, particles and effect light. The transient lane also tested a D3D9 draw's light-converter tag against its translated material, so a light-tagged per-draw draw was taken without its effect light. It now tests the draw's legacy material hash, as the external-draw path does. Remix API draws take both paths as before.
- Options: none.
- Test: D3D9 scenario `per-draw-declined` in `tools/remix_replay/d3d9v2_scenarios.sh`.
- Commits: b54c99feb.

### Changed: the backend keeps its own draw record (interface step I6c)
The scene now builds and stores `SceneDraw`, a per-submesh record without the D3D9 draw state, instead of the D3D9 frontend's `DrawCallState`, which derives from it until I6d. Hashes, images and mods are unchanged; the scene's stored draws and BLAS inputs no longer carry the D3D9 fog, depth, stencil and shader state. `scripts-common/frontend_debt.txt` drops from 33 to 11 files.
- Options: none.
- Measured: images unchanged (scene A 56.5 dB, scene B 53.6 dB against trunk, at the self-level); D3D9 suite 162/0.
- Commits: 077cc64f7, 813b4d041, c1cb8905d.

### Changed: D3D9 SDK types leave the backend (interface step I6a)
The backend's lights, fog, legacy materials and texture loaders use neutral types instead of `D3DLIGHT9`, `D3DFOGMODE`, `D3DMATERIAL9` and the D3D9 format names, and the D3D9 frontend converts its state into them. Values and layouts are unchanged, so light, fog, material and asset hashes, and with them existing mods, stay the same. Only the Remix API's own D3D9 device still names D3D9 types; `scripts-common/frontend_debt.txt` drops from 45 to 33 files.
- Options: none. The fog list in the developer menu shows the modes as None, Exp, Exp2 and Linear.
- Commits: a21b067cf.

### Changed: D3D9 camera classification and constant buffers moved into the D3D9 frontend (interface step I6b)
The backend no longer classifies D3D9 draws into cameras or holds the D3D9 constant buffers: the D3D9 frontend classifies with the translator's camera rules and sets cameras up through the scene interface, and its raster replays own the constant buffers they override. The rules and buffers are the same, so images do not change, and API cameras still come only through `SetupCamera`.
- Options: none.

### Added: the API-only build and the D3D9 debt ratchet (interface step I5)
The runtime builds without the D3D9 frontend: D3D9 draws are then only rasterized, and the Remix API is the only way into the scene. The frontend build check now also keeps the interface headers free of `DrawCallState` and D3D9 types, and fails when a backend file outside `scripts-common/frontend_debt.txt` (45 files today) starts naming one. The list only shrinks; interface step I6 empties it.
- Options: added the meson option `enable_d3d9_frontend` (default true) and `scripts/build.ps1 -ApiOnly`, which builds it in `_Comp64ApiOnly` without installing or deploying.

## 2026-10-22

### Added: host-marked per-draw draws in the D3D9 frontend
A D3D9 host can mark draws with a render-state bit, so the D3D9 frontend keeps them out of its change test and handover: a marked draw is described on the scene's transient lane in every frame it is drawn, with its own camera by the backend's camera rules (a different FOV makes it a view-model draw) and its fog in the frame's fog order. It never replaces a camera that earlier draws set up and never makes the scene rebuild retained or direct entries, so a host can toggle the mark per draw without the flicker a per-frame `rtx.d3d9v2.direct` toggle caused. The transient lane now takes frontend descriptions with inline geometry, and owns deforming geometry per entry.
- Options: added `rtx.d3d9v2.perDrawRenderState` (default 0 = off) and `rtx.d3d9v2.perDrawRenderStateBit` (default 0). Not in the graphics presets: a compatibility hook, not a quality or performance trade.
- Test: D3D9 scenario `per-draw` in `tools/remix_replay/d3d9v2_scenarios.sh`.
- Commits: 2658ef732.
- Camera rule: marked draws keep their own camera and do not supply the frame's Main camera.

### Fix: SHaRC keeps its cache across camera cuts
The SHaRC radiance cache was cleared on every history reset: camera cuts, view-history invalidation, resolution and mode changes, and any skipped frame. Indirect paths that end in an emptied cache return almost nothing, so the whole frame went dark for a moment after a cut and then brightened as the cache refilled. The cache holds world-space radiance, so it is now kept across these. It is still cleared on activation, capacity and policy changes, pre-exposure steps, and gaps longer than `rtx.sharc.staleFrames`.
- Options: none.
- Commits: 442eb7060.

### Fix: BVH and OMM scratch buffers start on the scratch offset alignment
Every acceleration structure and micromap build address must be a multiple of `minAccelerationStructureScratchOffsetAlignment`. The per-build slices kept that alignment only relative to the buffer start, and the scratch buffers were sub-allocated with the driver's buffer alignment, so a buffer could start off the boundary. They now request it, as the shader binding table does. Found while checking the BLAS scratch paths for the scene A replay's device loss at frame 11979; not known to be its cause.
- Options: none. Same image.
- Commits: 0a31442c1.

### Changed: logs, crash reports, frame rate limit, mod order and captures, backported from a game port branch
Game-independent tool, log and menu work from a game port branch.
- Crash reports stay local: no Sentry DSN, no upload helper (`RtxSentryRunUploadHelper` export and the bridge's `--sentry-upload-only` are gone), no usage tracking or consent flow. Crashpad still writes the minidump; the crash dialog is OK-only and names the reports and logs folders. The first-use guide's data-collection checkboxes and the user menu's Permissions tab are removed.
- Logs: a tagged diagnostic line kind is written for its first 10 lines, then at most once every 5 minutes with a held-back count (errors get 50); `remix-dxvk.log` stops at 20 MB except for errors and status lines; the previous session's log is kept as `remix-dxvk.prev.log`; `[Session]` lines give the key settings, resolution and a 60 s status, the real log folder (also under a virtual file system), a clean shutdown and a device loss. The runtime log, `bridge64.log` and `bridge32.log` are opened for appending with delete sharing and are never truncated. Swap chain recreation failures name their cause. Open Log Folder buttons in the user menu and the developer menu, with bug report instructions and the newest report file when the host names one.
- Performance lines: an always-on `[Perf]` line every 30 s of ray traced frames (verdict: V-Sync, frame limit, GPU, render thread, or the game and bridge; frame time percentiles, GPU busy share, heaviest GPU stages, waits, present intervals, scene size), `[PerfSlow]` for slow stretches, `[PerfSummary]` every 10 minutes, and a short 30 s `[PerfBridge]` line on each bridge side. `[FrameTiming]` is replaced by `[Perf]`.
- Screenshots on request: setting `rtx.diagnostics.screenshotRequest` saves the next back buffer (before frame generation) as `<log folder>\screenshots\<value>.png`.
- Frame rate limit: `rtx.frameRateLimit` caps the frame rate before the game starts its next frame (the Reflex limiter with Reflex on, the bridge client for 32-bit games, else the present thread), with steady pacing and `[FrameLimit]` statistics ([FrameRateLimit.md](../documentation/FrameRateLimit.md)). User menu > Display Settings: a number box with a Set button and a status line, under Brightness.
- Remix mod order: one precedence order for every asset kind and the texture search paths (folder names, then `lightspeed_mod_dependencies`; a later mod wins), and ownership files `rtx-remix/mods/owners/<mat|mesh|light>_<HASH>` let the mod manager's file-conflict order decide clashes ([RemixModOrder.md](../documentation/RemixModOrder.md)). Enhancements > Mod Conflicts shows the order and every clash. A first load reports what it replaces as changed, so draws built while it loaded pick up its replacements. New tool `tools/remix_mod_owners` writes a mod's ownership files ([RemixModPackaging.md](../documentation/RemixModPackaging.md), [RemixModsForPlayers.md](../documentation/RemixModsForPlayers.md)). Game-independent: it works on Remix mod folders only and does not touch a host plugin's own mesh replacements.
- Captures: `rtx.capture.metersPerUnit` sets the stage's metersPerUnit when `rtx.sceneScale` is tuned for the look; hidden, freed and ignored instances are left out; distant lights are captured once. The SCCR presets set `rtx.displacement.shell.maxDistance` as a multiple of `rtx.displacement.referenceWorldUnitsPerUv` (the same distances at the default 256).
- Not taken: the problem notice's upload file and the menu branding options (the problem notice and branding are not on this line), that branch's D3D9 point-light asset key and API material capture by game texture hash (a game-specific wrapper protocol, and a replacement lookup this line does not have), and the world-unit capture doc.
- Behavior: a clash between Remix mods without ownership files or dependencies now goes to the later folder name for meshes, materials and lights too (it went to the earlier name).
- Options: added `rtx.frameRateLimit` (0, off; user setting; not part of the presets), `rtx.log.writeAllRepeats` (off; on while `rtx.profile.detailedLogging` is on; developer menu checkbox), `rtx.diagnostics.screenshotRequest` (empty, not saved; Development > "Save Screenshot to Log Folder"), `rtx.capture.metersPerUnit` (0; Capture > "Meters per world unit"), `rtx.gui.logHelpText` (empty) and `rtx.gui.reportFile` (empty, not saved), the last two config- or host-set text without a menu control. Removed `rtx.profile.frameTimingLogIntervalFrames` and its menu control. All preset-independent: diagnostics, a preference and menu text.
- Commits: 64e37efa2, 1cb7016f2, 66df809c1, c7757c453, a35de6cdd, 1b987222d, 735629a6e, 3a27f5689, c4ab03005, 6f2558a3a, 38be26576, e3558013d, 33bb79b47, e19882708, ff2a8deb6, 33cf9af7e, 5150ae76c, 5d7a94370, 2d573dea0, 8181eb15a, a8c59c8bb.

### Fix: image quality fixes backported from a game port branch
- Dark surfaces keep their indirect light outside ReSTIR GI: the opaque lobe zero thresholds (`rtx.opaque*LobeSamplingProbabilityZeroThreshold`, 0.01) now apply to each lobe's share of the summed lobe weights, so a surface darker than about sRGB 25/255 still samples its diffuse lobe in the Importance Sampled, NRC and SHaRC modes. Shaders change.
- DLSS-RR guides: the primary and secondary albedo and the specular albedo / base reflectivity buffers are `R16G16B16A16_SFLOAT` instead of 10-bit UNORM, which gave dark albedo only a few levels and posterized dark textures under RR; the RR guide writes are clamped to [0, 1]. Cost: 4 more bytes per render-resolution pixel in each of the four buffers (+16 MB at 1280x800, +66 MB at 2560x1600). Not measured.
- DLSS-RR gets the pre-exposed color with `InPreExposure` 1.
- The D3D9 swapchain presents without V-Sync from the first present when frame generation is on, so loading into the world no longer recreates the swapchain and the FSR frame generation proxy.
- Options: none added. The four opaque zero thresholds keep their 0.01 default but now mean a share of the total.
- Commits: c08829594, f96320b7f, 7272e5492, 06ebc0c34.

### Changed: render-thread and bridge client CPU work backported from a game port branch
Game-independent CPU savings from a game port branch. None of them is measured on this line.
- Scene: frames with materials but no surfaces skip the surface material upload (DXVK divided by zero creating a 0-byte buffer).
- Skinning: only the bones a dispatch uses are written into the constant slice (`SkinningArgs` gains `boneTransformCount`; a palette over 256 bones is clamped), and the skinning context is submitted only when it holds work. Shaders change (`gpu_skinning`).
- Bridge client: one lock per state setter, Remix API structs serialized in place in the data ring, state packets counted without timing them, and the redundant-state filter forgets stream 0 and the indices after `DrawPrimitiveUP` / `DrawIndexedPrimitiveUP` (a rebind after a UP draw was dropped).
- Not taken: answering an unchanged host-settings poll without a round trip, since the bridge on this line does not forward host settings.
- Options: none.
- Commits: 78120616f, a53775444, 372bde979, b230d9bc7, 087b2f23b, 242d56bc4, 3fe92de03.

### Fix: Vulkan validation fixes and the settings sweep, backported from a game port branch
A Vulkan validation run on that branch (the settings sweep below, through every integrator, ray tracing mode, feature toggle, upscaler, frame generation mode and preset) found invalid usage in Remix's own calls that NVIDIA tolerates and AMD or Intel may not. Shaders change.
- Barriers: the barrier before the TLAS builds also orders acceleration-structure writes, since the TLAS builds write the BVH scratch the BLAS builds just wrote (write-after-write). Remix render targets, the auto-exposure image and NUMOS textures list the transfer stage, so DXVK's barrier after a clear, copy or shader write covers the next copy or blit.
- Shaders: the release `-spirvopt` step runs spirv-opt's `-O` recipe without `combine-access-chains`, which dropped the `NonUniform` decoration from about 21,000 descriptor array accesses (AMD then reads one descriptor for the whole wave: tile-shaped wrong textures). The D3D9 vertex capture shader emits valid SPIR-V for selects and the normal store. RCAS binds its input as a combined image sampler, as the shader declares.
- Storage image formats: the albedo, specular albedo and base reflectivity buffers are `R16G16B16A16_SFLOAT` (see the image-quality entry) and their writable bindings declare `rgba16f`; the DLSS-RR disocclusion mask is declared `r32f` and the NIS output `rgba16f`, matching their views.
- Device features: the opacity micromap feature is enabled before micromaps are used; XeSS gets `VK_EXT_mutable_descriptor_type` and `shaderIntegerDotProduct` where the GPU has them, and reports itself unsupported without mutable descriptors.
- Presentation: per-image present semaphores and a larger acquire semaphore pool; DLSS frame generation signals every present semaphore exactly once; FSR frame generation leaves the proxy images in the layout FFX reads; render passes of one format get identical subpass dependencies; color attachment views keep the image's sampled usage; the acquire semaphore reuse messages are no longer filtered.
- Upscalers and denoisers: XeSS returns its inputs to their tracked layout after the dispatch; NRD barriers use the image's tracked stages as the source; NRC orders its reconfigure clears before `BeginFrame`'s own writes; the ImGui backend uploads draw lists above 64 KiB through a staging copy.
- Settings sweep (test mode): Developer tab > Settings Sweep > **Run Settings Sweep** steps through the main rendering paths, marks each step for the validation layer, writes the validation messages to `rtx-remix/logs/validation-sweep.log` and per-step performance to `rtx-remix/logs/sweep-perf.csv`. `scripts-common/validation_sweep_report.py` groups the messages by step. On this line the integrator steps have no slim/full shader toggle, since the slim variants are always on.
- Left as they are: messages from NGX (DLSS-RR), NRD and the FidelityFX SDK, and the D3D9 `s0_2d_shadow` depth-compare false positive.
- Licenses: the NIS shaders (NVIDIA, MIT) are now listed in `ThirdPartyLicenses.txt`.
- Options: added `rtx.sweep.stepSeconds` (10), `rtx.sweep.startDelaySeconds` (5), `rtx.sweep.steps` (empty: all), `rtx.sweep.loop` (off), all with controls in the Settings Sweep section. Preset-independent: a test mode that does nothing until started.
- Commits: 28aa6aee2, efc5764f9, 1470fd1c5, 73408b3b4, 941a25e50, 7c62d6079, 38524c9bc, 0fe92fdd6, f95fff371, 2a17c5f81, 481891cb5, 7cc824e47, 616df3dc2, 418f31a57, 801f9ceea, 802b6c08d, b35012f43, f40a1dd00, d986e6775, d7aca04c0, 22e64f68b, d3921e060, cb0a7a4f9.

### Changed: AMD, Intel and Linux behavior backported from a game port branch
Game-independent fixes from that branch for GPUs other than NVIDIA, and for Proton.
- Non-NVIDIA GPUs default to Ray Query for indirect lighting under `rtx.raytraceModePreset` Auto (Trace Ray faulted on AMD Windows and crashed RADV pipeline creation).
- The graphics presets select SHARC only on NVIDIA GPUs and ReSTIR GI everywhere else, since the SHARC update is always a ray tracing pipeline. **Temporary:** once the shader binding table alignment fix (crash fixes entry above) is confirmed on AMD, SHARC goes back on for AMD. The line before this selected SHARC on every GPU, Intel included.
- The saved upscaler is kept on GPUs without DLSS (FSR and XeSS no longer reset to TAA-U at startup), and the first-use guide's "Never Show This Again" is saved.
- `remix-dxvk.log` is written when `DXVK_LOG_LEVEL=none` (Proton sets it).
- Device-loss report on non-NVIDIA GPUs: with `VK_AMD_buffer_marker` and `VK_EXT_device_fault`, every GPU profiler zone writes begin and end markers, and a device loss logs `[DeviceFault]` lines (fault description and addresses, passes begun but not finished, last finished passes). NVIDIA devices are created as before.
- Shader prewarm: it runs on AMD too; Remix compute pipelines are created without specialization constants so the context and the prewarm share one instance; identical-SPIR-V variants each compile; NUMOS passes, the Halo Meter auto-exposure pair, the dedicated-sun direct-lighting kernels, the SHARC resolve and flush, the particle kernels, point instancer culling and OMM compaction are prewarmed; settings changed after startup queue their shaders before the first 3D frame, and a frame that needs still-compiling shaders skips ray tracing instead of waiting. A full-screen wait screen covers the startup compiles and holds back game input. Pipelines that compile after the prewarm are logged as `[ShaderCompile] after the startup prewarm`.
- Bridge: falls back to a runtime folder named `trex` when there is no `.trex` (Mod Organizer 2's Root Builder skips dot folders), and the client logs the error, shows a dialog and exits when the server cannot be launched.
- Options: added `rtx.shader.blockUntilPrewarmed` (default **on**: the wait screen is the point of the feature; turning it off lets the game run while shaders compile). Developer menu checkbox "Wait for Shader Compilation at Startup". Not a quality setting, so the presets do not set it.
- Commits: 574ab5e5e, 803958952, e036fd9e7, a2b7b6ed0, 13c4cc984, 764fc8273, 20dd8afd8, c02d51ba3, af698673d, df6c19dbe, 9e0a3ebbf.

### Fix: crash fixes backported from a game port branch (AMD, Intel, bridge, overlays)
Game-independent crash fixes from that branch, picked one commit each. Several of them are why ray tracing features crashed at startup on AMD and Intel GPUs.
- Descriptor pools hold 16384 storage images, 1024 storage texel buffers and 1024 acceleration structures, so ray tracing sets no longer exhaust a pool after two passes; a set a fresh pool refuses stops with an error naming the pass instead of handing a null set to the driver (Intel Arc B580 crash).
- Pipeline creation holds a shared lock on the pipeline cache, and the background save reads the cache data out under an exclusive lock (Intel crash in `vkGetPipelineCacheData` after a settings change).
- The shader binding table buffer is aligned to `shaderGroupBaseAlignment` (the AMD driver reports a 4-byte buffer alignment), and a misaligned table is logged. SER support is recorded before the startup prewarm, so SER pipelines never compile on GPUs without `VK_NV_ray_tracing_invocation_reorder`. Suspected cause of the AMD page fault on the first TraceRay; not yet confirmed by an AMD tester.
- Bridge: the client rejects texture, render target, depth stencil and offscreen surface creates in an unknown format with `D3DERR_INVALIDCALL` (server crash on the game's next `GetSurfaceLevel`).
- Bridge: large surface uploads no longer deadlock the data queue, and commands of any size stream through the data rings (new `Bridge_DataChunk` command; client and server must come from the same build). New offline test `test_bridge_stream`.
- A second, short-lived D3D9 device (an overlay's probe device) no longer destroys the common objects under the game's device; the last D3D9 device destroys them and retires the DXVK device.
- FSR frame generation configures the current proxy swapchain, never a destroyed one.
- An instance keeps its patched material alive until `preserveInstance` reads it.
- Options: none.
- Commits: a3b59a8dc, 9740f1490, 93d4dccf0, 1fcd81de3, 78f44f83e, ecaca7776, 08804f483, 98f66753f, 6c4b61bf0, 0e728e8cf.

### Fixed: particle systems stacked one copy per kept frame
The particle system draws its particles as new geometry every frame, so the draw-call tracker made a new instance every frame and kept each old one in the ray traced scene for `rtx.numFramesToKeepInstances` frames. With a game's value of 60, an emitter stacked up to 60 copies of its particles (about 500k triangles in the D3D9 emitter scenario) and frames took 1-3 s on the GPU until the scenario never finished. Instances of such draws are now collected the first frame they are not drawn, as with the default of 1.
- Measured: D3D9 emitter scenario with `rtx.numFramesToKeepInstances = 60`: from 1-3 s GPU frames (did not finish 720 frames in 10 min) to finishing in normal time.
- Commits: c010cd420.

### Changed: the D3D9 frontend talks to the backend through the scene interface (I4)
Interface step I4 moves the D3D9 frontend's remaining scene, camera, material and geometry calls behind the frontend scene interface, so it no longer names the scene manager, the retained scene, the camera manager or the backend's draw record. Behavior does not change: same images, same log counters, and the API path's records are unchanged. The backend still knows D3D9 (the draw-call record and the D3D9 SDK types leave in I6).
- `SceneInstanceDesc` carries what the D3D9 frontend describes (inline geometry, resolved material, alpha / legacy surface descriptions, asset keys, deforming, sort order); `rtx_frontend_draw_call.h` holds the calls that still take a `DrawCallState` until I6.
- New interface calls: `setSortOrder`, `setMergedPass` / `clearMergedPass`, `applyDrawCamera`, `createMesh` (copy or adopt a frontend's buffers), `freeCameraEnabled`.
- Build check: frontends may include backend headers only through the frontend door, with a shrinking list of pending exceptions.
- Commits: 7eafc90e9, 7ae064c91, 3c928a662.

### Changed: the D3D9 frontend's translator toolkit moved into `src/frontends/translator/` (I3)
Interface step I3 moves the frontend logic a later frontend (fixed-function OpenGL first) can reuse unchanged into the translator toolkit, on neutral records with no D3D9 SDK types; the D3D9 frontend converts its state into them. Behavior does not change: same images, same log counters. The backend still knows D3D9 (steps I4-I6).
- Sky rules (`sky_rules.h`): `skyDrawRasterizes`, `isSkyQuad` and `reprojectSkyToMain`, fed by the Main `CameraQuery`, which gains the double-precision matrices, near / far planes and last setup frame. `RtxContext::reprojectSkyToMain` is deleted.
- Camera classifier (`camera_classifier.h`): `CameraClassifier` and `CameraInputs`.
- Draw keys (`draw_key.h`): the draw record `DrawInputs` (resource ids and versions, range, shader and layout hashes, value hashes) with its object, coarse, inputs and reset keys; the D3D9 frontend fills it from bound state.
- Instance matcher (`instance_matcher.h`): `InstanceMatcher`, which tells apart the objects of one draw key by position, content signature and material (the frontend's position slots).
- Change test (`change_test.h`): `ChangeTest` (repeat / moved / changed from the draw keys and the derived state, re-preparation epochs, the rejection back-off), `ChangeRecord` and the early change test's `EarlyKey`. The early test's self-check stays in the D3D9 frontend, since it compares D3D9-derived state.
- Frame batch (`frame_batch.h`), fog order (`fog_order.h`), decal rank (`decal_rank.h`): what the frontend's draw thread hands its render thread per frame (`FrameBatch`, `Channel`), the frame's fog states in draw order (`FogRecord`, `FogOrder`) and the decal sort order (`DecalRank`).
- Lifetime (`lifetime.h`): `frontendLifetime` builds the lifetime frame from the camera query. The policy stays in the backend's `rtx_translator_lifetime.h`, which the backend's own aging shares, and that header no longer includes the frontend interface.
- Material translator: `MaterialTranslator::translate` takes the resolved render material instead of the scene manager and the draw; the frontend resolves it through the backend until materials are described by key (I4 / I6).
- Not moved: `light_table` (the light table is the backend's `GameLights` since I1) and `trace` (new work, after I4). The policies of `lifetime` and `material_derivation` stay in the backend, which ages and derives with them too.
- Commits: 153f0455d (sky rules), 4037ec387 (camera classifier), 540b6c339 (draw keys), 73af8591a (instance matcher), c19adc552 (change test), 8ded9514a (frame batch, fog order, decal rank), 666801bdb (lifetime), 278bebb42 (material translator), 58cd47a06 (includes).

### Changed: the sky matte / probe and the terrain bake are raster services of the frontend scene interface (I2)
Interface step I2 gives `rtx_frontend_interface.h` a raster service: `frontend::RasterService::replay` runs a frontend's own draw once per pass into targets the backend owns (sky matte, the six sky probe faces, every cascade of every terrain material channel), and returns what the instance needs (`RasterResult`: texture transform, baked material, cascade change). The backend keeps the targets, cascade layout, formats, clears and replacement lookups, and no longer touches D3D9 constant buffers or specialization constants for them; the frontend's callback applies each pass's matrices, jitter and textures to its draw. The rendered image does not change. The backend still knows D3D9 elsewhere (steps I3-I6).
- Sky: the D3D9 frontend prepares its draws itself (the old `RtxContext::prepareGeometryForRT` minus the old path) and replays sky draws through the service; the sky rules moved to the frontend.
- Terrain: the D3D9 frontend bakes terrain draws through the service and forwards the result with the new `SceneInterface::setTextureTransform` / `setResolvedMaterial`.
- Removed (Phase 6 B5): the old D3D9 path's backend code (`RtxContext::commitGeometryToRT*`, `prepareGeometryForRT*`, `tryHandleSky` and its delayed sky submit, `addLights` / `SceneManager::addLight`, the handed-over instance marking).
- Logs: `[D3D9v2] direct` gains `channelPasses=` (terrain bake passes of a channel other than albedo). `[PerfCpu]` loses `d3d9Commit` and the `d3d9.*` fields, and `[PerfD3D9]` loses `commits`, `preserved`, `dynamic` and `rej.*`: their code is gone.
- Scenarios (written, not run): `sky-numos`, `skybox3d`, `terrain-pbr` in `tools/remix_replay/d3d9v2_scenarios.sh`.
- Commits: 9d8b2a196 (raster service), 8c29b7777 (sky), d19af50ea (terrain), ebb92f954 (Phase 6 B5).

## 2026-10-21

### Changed: the D3D9 frontend reaches more of the backend through the frontend scene interface (I1)
Interface step I1 moves backend services the D3D9 frontend called directly behind `rtx_frontend_interface.h`, so the API path and later frontends get the same ones. The rendered image does not change, and the logs only gain `fogStates=`; the backend still knows D3D9 (steps I2-I6).
- Camera query: `CameraQuery` gains the cut, anti-culling and kept-cut state, and `SceneInterface::intersectsFrustum` tests boxes against a view's frustum. Object lifetime (`translator::LifetimeFrame`) is built from it in the frontend.
- Asset use: `SceneInterface::reportAssetUse` (meshes and materials) and `frontend::assetUseWanted()` feed the hash checker.
- Lights: game lights go through `SceneInterface::addGameLights` (GameMatched lifetime); their USD light replacements and aging moved from the D3D9 frontend into the backend (`rtx_game_lights.cpp`).
- Feedback: `SceneInterface::buildInstance` / `takeFeedback` (Accepted, Rejected, Released) and `takeSceneEvents` (scene cleared, mods changed, translation invalid) replace the D3D9 frontend's calls to `RetainedScene::describeAndBuild` / `entryState` and its epoch reads.
- Replacements: the D3D9 frontend describes only the original object with its asset keys; the scene's `buildNow` expands the USD mesh replacement and owns its lights and graph instances.
- Logs: `[D3D9v2] direct` gains `fogStates=` (the fog states of the last frame's `FrameInfo::fog`).
- Tools: `d3d9v2_scenarios.sh` gains the scenarios `fog`, `lights` and `replacement-reject` (written, not run yet).
- Fog: frontends pass the frame's fog list in `FrameInfo::fog` to `SceneInterface::endFrame` / `drawRetainedInstances`; the backend no longer discovers fog from submitted draws.
- Commits: 403a3d7a2 (camera query), 9909889db (asset use), a9cf047d9 (fog), c58c8f57d (lights), dab17038f (feedback), b2549bbd4 (replacements), 391df5418 (scenarios).

### Removed: implicit scene clears on camera cuts and invalid cameras
A camera cut now keeps the scene in every game and resets only temporal history; a frame without a valid camera or without ray tracing no longer clears the scene after `rtx.sceneKeepAliveFrames`. Objects the game stops drawing age out as before, and anti-culling never keeps an object last drawn before a cut, so a level change still frees the old level. A mod change still clears a D3D9 game's scene. D3D9 games already behaved this way by default, and API hosts always did.
- Options: removed `rtx.scene.d3d9CutAsEvent` (default on) and `rtx.sceneKeepAliveFrames` (its clear is gone).
- Logs: a cut logs "Camera cut detected on frame N (scene kept)".
- Commits: in the commit that adds this entry.

### Removed: the D3D9 v2 build flag, kill switch and memo-inline option
D3D9 v2 is the only D3D9 frontend: the `frontend_d3d9_v2` meson option and its old-path stubs are gone, and so is the kill switch `rtx.d3d9v2.direct`. The D3D9 Frontend dev panel now holds the input log and the early change test self-check. `rtx.geometryHashMemoInline` is deleted: it was never measured on its own, and its default (off) path stays.
- Options: removed `rtx.d3d9v2.direct` (default on), `rtx.geometryHashMemoInline` (default off). Kept `rtx.d3d9v2.log` and `rtx.d3d9v2.earlyChangeTestSelfCheckFrames` (the D3D9 scenario suite's R1 check uses it), both now with dev-menu controls.
- Build: removed the meson option `frontend_d3d9_v2`.
- Logs: `[D3D9v2] direct` `resets` loses the `off` count.
- Commits: in the commit that adds this entry.

### Removed: the old D3D9 draw path in the D3D9 frontend
D3D9 draws reach ray tracing only through D3D9 v2: every draw is handed to the scene, updated in place, replayed for a raster service, or dropped. A draw the scene rejects is dropped and counted under `rejected:` (it used to be drawn by the old path, with a fallback replay while the game thread caught up), and the object waits its back-off before the next handover. A rejected terrain object's draws are still baked into the terrain cascades. D3D9 lights always go through the frontend's light translator, and fog is always discovered in the frontend's draw order. The churn back-off (an object that changed within 8 frames of its handover) is gone: such a draw is an update now.
- Options: `rtx.d3d9v2.direct` off now means D3D9 draws are not ray traced (it is removed with the build flag next).
- Logs: `[D3D9v2] direct` loses `fallbackDraws=` and `cameraCheck=`, `terrain: fallbacks=` becomes `rejectedBakes=`; `[D3D9v2] inputs` loses `churnBackoffs=` and gains `dropped=`.
- Tools: `tools/remix_replay/d3d9v2_scenarios.sh` runs each scenario once; its instance-count checks compare with an earlier run's logs (`REF=`), since there is no old-path run any more.
- Commits: in the commit that adds this entry.

### Removed: the D3D9 identity diagnostics
The draw-call tracker's D3D9 identity classifier (`[D3d9Identity]`), the identity trace with its replay export and `remix_replay --identity-trace`, and the tracker creation log in `[D3d9Alpha]` are deleted. They diagnosed why the old D3D9 path re-matched instances, which D3D9 v2 replaces.
- Options: removed `rtx.d3d9Identity.log`, `rtx.d3d9Identity.logTopN`, `rtx.d3d9Identity.traceFrames`, `rtx.trackerCreationLogTopN` (diagnostics, default off or only read with the log).
- API: removed the named export `remixapi_fork_ReplayIdentityTrace` (see `documentation/RemixApiChangelog.md`).
- Logs: `[D3d9Identity]` lines and the `[D3d9Alpha]` `trackerCreated` fields and top-N line are gone.
- Commits: in the commit that adds this entry.

### Removed: the D3D9 v2 step switches
The D3D9 frontend's validation steps are now unconditional: every eligible object is handed to the scene at its first draw, changing draws are updated in place, and the camera, early change test, lights, fog, mesh replacements, material translator and the sky, 3D-skybox, terrain, render-target and unknown-camera services always run. The probation handover (N unchanged frames on the old path first) and the camera-only commits are gone. `rtx.d3d9v2.direct` stays as the kill switch (default on; off = the old D3D9 draw path) until the old path is deleted.
- Options: removed `rtx.d3d9v2.explicitCamera`, `earlyChangeTest`, `firstDrawHandover`, `dynamicGeometry`, `capturedGeometry`, `unordered`, `specialCategories`, `lights`, `frameEvents`, `directReplacements`, `materialTranslator`, `handoverFrames`, `skyService`, `terrain`, `skybox3d`, `renderTargets`, `unknownCamera` (all default on before, except `handoverFrames`). Preset-independent: the defaults were already the only tested set.
- Logs: `[D3D9v2] direct` loses `pending=` and `cameraOnly=`; `[D3D9v2] inputs` loses the `(direct N pending M)` split, `cameraOnly=` and `pendingRepeats=`; `[D3D9v2] notEligible` has the classes `inputs`, `backoff` and `camUnknown` left.
- Commits: in the commit that adds this entry.

### Removed: the switch for explicit API lights
Remix API lights are now always kept as explicit records: a host update is always applied, with no static-light sleep. In every game, D3D9 included, the light buffer upload writes only the changed slots while the light layout is unchanged for three uploads, and the whole buffer otherwise. D3D9 game lights keep the static-light sleep (`updateLightStaticSleep`).
- Options: removed `rtx.scene.explicitLights` (now always on; before, off by default).
- Commits: in the commit that adds this entry.

### Removed: the renderer and material switches measured as wins
The slim shader variants of the G-buffer, direct and indirect passes, compact PSR, the compact and legacy material records with the core-material direct forms, and the per-pass variant tables are code defaults since the P5 flip and are now unconditional. The full shaders stay as the per-frame fallback for frames that need a feature the slim ones leave out. `rtx.sharc.deferredFlush` stays an option until its re-measure.
- Options: removed `rtx.gbuffer.slimVariants`, `rtx.gbuffer.compactPsr`, `rtx.integrateDirect.slimVariants`, `rtx.integrateDirect.coreMaterial`, `rtx.coreMaterial.build`, `rtx.coreMaterial.legacyRecord`, `rtx.integrateIndirect.slimVariants`, `rtx.integrateIndirect.slimAssembly`, `rtx.integrateIndirect.slimNonSharc`, `rtx.shader.variantTables` (all default on before). Preset-independent: same image, pure performance paths. `rtx.shader.slimFallbackWhileCompiling` no longer needs another option.
- Logs: the variant-table mode keys lose their option bits (`slimOption`, `coreOption`); `[GBuffer]` reports `notRayQuery` instead of `optionOff`; `[FrameFeatures]` lines are always written on change.
- Measured: P5 replay gate R5 (code defaults against the explicit group R set) scene A 63.0 dB, scene B 58.5 dB.
- Commits: in the commit that adds this entry.

### Removed: the acceleration-structure switches measured as wins
Static merged-BLAS clusters, their shared opacity micromap buckets, fast-trace settled clusters, the fast-trace TLAS, compact opacity micromaps and the mover back-off are code defaults since the P5 flip and are now unconditional. The non-cluster merged-bucket fill that only ran with clusters off is deleted.
- Options: removed `rtx.accel.staticClusters`, `rtx.accel.clusterMergeOmm`, `rtx.accel.staticClusterQuality`, `rtx.accel.tlasFastTrace`, `rtx.accel.moverBackoff`, `rtx.alphaBake.compactMicromaps` (all default on before). Preset-independent: pure performance paths with the same image.
- Measured: P5 replay gate R5 (code defaults against the explicit group R set) scene A 63.0 dB, scene B 58.5 dB; static clusters were −3 to −4 ms in scene A in game.
- Commits: in the commit that adds this entry.

### Removed: the API-host scene policy switches
The four Remix API host policies validated in P5 are now always on. A camera cut or a frame without a valid camera no longer clears an API host's scene (only temporal history resets). A mod reload keeps an API host's scene and rebuilds only the replacement instances and the direct instances whose assets changed. When options such as texture tagging change, API instances the scene owns re-resolve their categories. `remixapi_AssetKeyEXT` keys are always used for replacement lookups and captures. D3D9 games are unchanged: they keep `rtx.scene.d3d9CutAsEvent`, a mod reload still clears their scene, and they have no API asset keys.
- Options: removed `rtx.scene.noImplicitClears`, `rtx.scene.selectiveModChanges`, `rtx.scene.resolveCategoriesOnOptionChange`, `rtx.scene.assetKeys` (all now always on for API hosts; before, off by default).
- API: the `remixapi_AssetKeyEXT` comment in `remix_c.h` and `docs/RemixApi.md` no longer names the option; see `documentation/RemixApiChangelog.md`.
- Commits: in the commit that adds this entry.

### Removed: the switch for the transient lane
Per-frame Remix API `DrawInstance` calls (skinned actors, effects, the view model) now always become scene-owned instances matched from frame to frame. Draws the lane declines (particles, USD mesh replacements, light conversion) keep the external-draw path. D3D9 games do not use this path.
- Options: removed `rtx.scene.directTransient` (now always on; before, off by default).
- Commits: in the commit that adds this entry.

### Removed: the switch for the lock-free retained command queue
Remix API retained creates, updates and destroys now always go through the scene's lock-free command queue, which the render thread empties once per frame. The path that took the API lock and queued a command-stream lambda per call is deleted.
- Options: removed `rtx.scene.commandQueue` (now always on; before, off by default).
- Commits: in the commit that adds this entry.

### Removed: the unordered and per-frame-service lane switches
The retained scene now always owns retained decals, emissive-blend and blended particle instances, and the instances that need per-frame work (light conversion, particle emitters, non-main cameras, the player model, ray portals, USD mesh replacements). Before, API hosts had this off by default and D3D9 games turned it on. The live re-decision of every entry when the options changed goes with them, and so do the D3D9-only defaults for the scene lanes.
- Options: removed `rtx.scene.directUnordered` and `rtx.scene.directServices` (now always on; before, off by default for API hosts and on by default in D3D9 games).
- Commits: in the commit that adds this entry.

### Removed: the switch for the scene's direct lane
The retained scene now owns every Remix API retained instance from the start, in every game, as P5 validated. Before, API hosts had it off by default and only D3D9 games turned it on. The live take-over and hand-back between the scene and the legacy lane is deleted with the option; it was the scene B live-switch crash path. The legacy lane stays for what the direct lane declines.
- Options: removed `rtx.scene.directRetained` (now always on; before, off by default for API hosts and on by default in D3D9 games).
- Logs: `[PerfCpu] retainedPerFrame` loses `impl:`.
- Commits: in the commit that adds this entry.

### Removed: retained instances v2
The second implementation of Remix API retained instances (`rtx_retained_v2.{h,cpp}`) was off everywhere and competed with the scene's direct lane, which replaces it. It is deleted with its API front end, draw-call tracker listener, instance tags and `[PerfCpu]` counters. The batched create path that every `remixapi_CreateRetainedInstances` call takes stays, renamed `createRetainedInstances`, with its handle counter.
- Options: removed `rtx.retained.useV2`, `rtx.retained.v2HoldSteadyEntries`, `rtx.retained.v2ParallelKeepAlive`, `rtx.retained.v2SelfCheckFrames`, `rtx.retained.v2SelfCheckSample`.
- Logs: `[PerfCpu] retainedPerFrame` loses `awake` and `released`; `impl:` no longer reports `v2`.
- Commits: in the commit that adds this entry.

### Scene: direct-lane instances keep updating until their opacity micromap request is registered
In the scene A replay with `rtx.scene.directInstancerSplit`, direct-lane point instancers almost never asked for a micromap (140 eligible, 2 requested and bound) while legacy-lane ones all did (171 of 171). Request registration reads the instance's update state, which the legacy lane refreshes every frame and the direct lane only for a frame or two after a build or move. `RetainedScene::settle` now stamps a direct-lane instance every frame while `OpacityMicromapManager::waitsForOmmRequest` says a request may still be registered for it, and stops once it is registered or the instance is ineligible.
- Options: none (a correctness fix). `rtx.scene.directInstancerSplit` stays for the re-measure.
- Diagnostics: the `[D3d9Alpha] pointInstancers` line gains `notCandidate` and per-lane `gates` counters (the step of `processOmmCandidates` each point-instancer candidate stopped at).
- Tests: `tools/remix_replay/d3d9v2_scenarios.sh` sets `rtx.shader.enableAsyncCompilation = False` for every scenario (a cold pipeline cache left the first `instancer` run without a ray traced frame), and `instancer` sets `rtx.enableReplacementAssets = True`. Built, not run.
- Numbers: before the fix, direct lane bound=2, requested=2 of users=140; legacy lane bound=171 of 171. After: not measured yet.
- Commits: in the commit that adds this entry.

### D3D9 v2: mesh replacements with point instancers are handed to the scene
D3D9 v2 no longer rejects USD mesh replacements that use point instancers (`rejected: replacement: point instancer`), so they no longer depend on the old D3D9 path, which is to be deleted. The frontend keeps each mesh prim's placements and the retained scene builds the submesh as one point-instanced instance, as `buildReplacementMeshDrawCallState` does. Remix API point instancers stay on the legacy lane until it is explained why they bind fewer opacity micromaps on the direct lane.
- Options: added `rtx.scene.directInstancerSplit` (default off, a diagnostic): builds the point-instanced API submeshes of every second mesh on the direct lane, so one run compares both lanes. `rtx.d3d9v2.directReplacements` (description updated) now covers point instancers.
- Diagnostics: the detailed performance log (`rtx.profile.detailedLogging`) gains a `[D3d9Alpha] pointInstancers` line that splits point-instancer micromap groups, binds, requests, built micromaps and footprint waits by lane (direct and legacy), plus the instances a bake unlinked because they were not updated. It is for measuring why direct-lane point instancers bind fewer micromaps.
- Tests: new testhost scenario `instancer` (alpha-tested crate replaced by a four-placement point instancer) in `tools/remix_replay/d3d9v2_scenarios.sh`. Not run yet.
- Commits: in the commit that adds this entry.

### Prism: selectable shoulder curve and a tone curve chart
Prism gains a second shoulder, Reinhard Piecewise Smooth (identity up to the anchor, then a Reinhard rolloff with a C-infinity join), as an alternative look to the C-Infinity shoulder. The Prism menu also gets a collapsible Tone Curve chart that plots the neutral curve reaching the screen, computed on the CPU by a mirror of the shader's tonal path, so grading and shoulder changes can be judged without a capture.
- Options: added `rtx.tonemap.prism.shoulderFunction` (0 = C-Infinity, the default and the previous look; 1 = Reinhard Piecewise Smooth, which ignores `rtx.tonemap.prism.compression`). A look option, so the graphics presets do not set it.
- Commits: in the commit that adds this entry.

## 2026-10-20

### Steadier VRAM: no level flapping, spare chunks kept, geometry and scene content in small chunks
An eighth heavy-mod test had bounded used memory but driver usage swinging between about 10 and 11 GB with stutters. The level flapped between 1 and 2 every few seconds (the High step from chunk slack was relaxed and raised again every `relaxFrames`), and every switch shrank or grew the micromap and texture budgets; chunks were freed and made again around it. The level now follows driver usage only and relaxes only when its target is lower; the slack rule is removed (draining already runs per chunk class). Periodic empty-chunk release keeps one empty chunk per class and frees at most two per 60 frames, and an emptied draining chunk becomes an ordinary spare. Below level 2, an allocation uses free space in a draining chunk before a new chunk is made. Scene geometry copies get their own chunk class, and scene content, scene geometry and micromaps use 32 MiB chunks, so one long-lived resource pins less memory. `[VramBudget]` counts chunks made and freed per interval.
- Options: `rtx.vramBudget.slackPercent` no longer raises the level; it only sets the per-class draining threshold.
- Commits: in the commit that adds this entry.

### Game textures the game released are let go; post-load baseline in the log
A seventh heavy-mod test showed up to 1077 MiB of images the game had already destroyed still held by Remix: host imports sample the game's image in place, and the import (and its materials) outlive the game's texture. When the game destroys a D3D11 texture Remix imported while other references keep its image alive, the import is now moved to a Remix-owned copy of its mips up to `rtx.vramBudget.releasedImportMaxSize` (256 px), at most 64 per frame, and the game's image is freed; the host's next import or replace brings the full texture back. After each world change (`rtx.skyProvider.worldChangeCount`) settles for 1800 frames, `[VramBaseline]` logs driver usage, allocation, chunk free space and the main categories, compared with the previous snapshot, and every `[VramBudget]` line compares the present with the last snapshot, so loading the same save again after running around shows whether memory came back.
- Options: added `rtx.vramBudget.releasedImportMaxSize` (256; 0 keeps the game's image).
- Commits: in the commit that adds this entry.

### App-texture counters, fewer dedicated allocations, gentler BLAS relocation
A sixth heavy-mod test stuttered near the limit: `[VramBudget]` showed 312-352 vkAllocateMemory calls per interval taking 144-341 ms, up to 35 ms each, from the 4 MiB dedicated threshold, and relocation moved 53-59 BLASes per interval. Dedicated allocations now start at 32 MiB, and relocation moves at most 4 BLASes or 8 MiB per frame. App textures grew from 1.4 to 4.0 GB in a small area, so the `[VramBudget]` line now counts live D3D11 textures (created, destroyed, alive, bytes), live host import tokens and those that hold the last reference on their texture, and images Remix keeps after the game released its texture.
- Commits: in the commit that adds this entry.

### BLASes move out of draining chunks, draining per pool, Elevated from 80%
A fifth heavy-mod test never reached the 25% global slack that started draining, while the acceleration-structure pool held 2.9 GB in 56 chunks with up to 1.95 GB free inside. Each chunk class now drains on its own free-space share (`rtx.vramBudget.slackPercent`) at any level. In-use BLASes whose memory lies in a draining chunk are cloned (`vkCmdCopyAccelerationStructureKHR`, CLONE) into new memory, at most 16 or 32 MiB per frame, and the TLAS instances and batches that held the old address are patched, the same way BLAS compaction swaps a BLAS. The per-mesh ray-tracing copies of vertex and index data (about 1 GB) get their own memory category, scene geometry, and live in the scene content class instead of the acceleration-structure class. Level 1 (Elevated) now starts at 80% of the budget. The `[VramBudget]` line counts relocated BLASes and the vkAllocateMemory calls and time per interval.
- Options: default changed `rtx.vramBudget.elevatedPercent` 90 → 80; `rtx.vramBudget.drainSparseChunks` and `slackPercent` now apply per chunk class at any level.
- OMM pool larger than the OMM budget: the budget counts the micromap bytes in use (1383 of 1536 MiB in that log), and the pool's chunks also hold 560 MiB of free space; draining now covers that pool too.
- API: `usedAccelerationStructureBytes` in the VRAM stats still includes the scene geometry copies.
- Commits: in the commit that adds this entry.

### Memory pools always split by lifetime, large resources dedicated, host level from live usage
A fourth heavy-mod test filled VRAM and most content stopped loading: the host parked about 4000 drawables at host level 2, which only added free space inside chunks (5.2 GB in 147 chunks, none empty). The game's `rtx.conf` still set `rtx.separateAccelStructureMemory = False`, so acceleration-structure data churned in the same chunks as render targets and Remix's buffers. The chunk classes are now always on: acceleration structures, micromaps, scene content (application resources, material textures, replacement geometry) and everything else. Resources of 4 MiB or more outside the acceleration-structure and micromap classes get device memory of their own, which is freed with them, while fewer than half of `maxMemoryAllocationCount` allocations are live. The level reported to the host follows usage minus the free space inside chunks again, so the host keeps its content while the runtime drains chunks.
- Options: removed `rtx.separateAccelStructureMemory` and `rtx.separateMemoryByLifetime` (their behavior is always on).
- API: `remixapi_GetMemoryPressure` `level`, `usageBytes`, `bytesToRelease` and `requestHostRelease` follow usage minus chunk free space, capped by the runtime's level.
- Not done: relocating live resources (upstream DXVK 2.5's defragmenter). It needs resources whose memory can be swapped under their views and descriptors, which DXVK 1.x resources here do not support.
- Commits: in the commit that adds this entry.

### Sparse memory chunks drain, high slack raises the level to High
A third heavy-mod test ran most of the map, then sat at 12.9 of 14.1 GB driver usage with 5.4 GB free inside 158 chunks, none empty, and the level stayed at 1, so the host never released content. When the free space inside chunks is at least 25% of the allocation and usage is above the Elevated threshold, the level is now at least High. At level 1 and above with that much slack, chunks used below 50% are marked draining, sparsest first, as long as the other chunks of their class can hold what they hold: they take no new allocations, so they empty and are freed, and micromaps unused for 600 frames are evicted every 300 frames to bake again elsewhere. A failed allocation now releases every empty chunk and retries before it moves to slower memory or fails. The `[AccelMem] heap` line prints chunks, draining chunks, MiB and free MiB per chunk pool (other, accel, OMM, app).
- Options: added `rtx.vramBudget.slackPercent` (25), `rtx.vramBudget.drainSparseChunks` (default on, against the default-off rule because it is the fix), `rtx.vramBudget.drainOccupancyPercent` (50).
- A crash in that test was in game code: a read through a corrupt pointer at [object+0xB8] (RSI = 0x000B1D4600000009, a non-canonical address), not a failed D3D11 allocation; the runtime log has no allocation failure.
- Commits: in the commit that adds this entry.

### Replaced host textures are released, memory pools by lifetime, host asked at High
A second heavy-mod test still grew allocated memory from 4.2 to 12.45 GB. App textures grew from 1.35 to 5.1 GB: the host replaced 7462 imported textures in place, and each host material kept its own reference to the replaced game image, so the game's released textures stayed alive until the material was destroyed, which the host rarely does. Host materials are now re-pointed at the new texture at the end of the frame, for in-place import replaces, copy-on-write copies and `CreateTexture` replaces. The game's textures and buffers and the micromap cache get their own memory chunks, and device-local chunks are 128 MiB instead of 320 MiB, so chunks empty and return to the driver. The level reported to the host now follows the driver's usage like the runtime's own level (the free space inside chunks is no longer subtracted), and the host is asked to release far content from level 2 (High).
- Options: added `rtx.separateMemoryByLifetime` (default on, against the default-off rule because it is the fix); default changed `rtx.vramBudget.hostSignalLevel` 3 → 2; default changed `dxvk.deviceLocalMemoryChunkSizeMB` 320 → 128.
- API: `remixapi_GetMemoryPressure` `level`, `usageBytes` and `bytesToRelease` follow the driver's usage.
- Log: `[VramBudget]` counts "material texture refs re-pointed".
- Commits: in the commit that adds this entry.

### GPU memory is returned after scene changes and no longer piles up
In a heavily modded game world, DXVK's allocated device memory climbed from 3.5 to 12.2 GB while used memory stayed near 6.3 GB: 5.5 GB sat free inside 96 partly used chunks, none ever emptied, and the VRAM budget subtracted that free space from the driver's usage, so it stayed at level 0 while the driver usage reached 12.5 of 13.7 GB and a save load then failed to recreate the swap chain. Four changes. The allocator now places each allocation best-fit in the fullest chunk that fits and uses free space in chunks of a higher priority class before making a new chunk, so sparse chunks drain and are freed (it was worst-fit in the first chunk, per priority class). Acceleration-structure memory gets its own chunks by default, so BLASes freed at a load empty whole chunks. The budget level now follows the driver's usage; the level reported to the host (and its release request) still follows usage minus the free space inside chunks and never exceeds the runtime's level. A scene change (a `rtx.skyProvider.worldChangeCount` bump, or the instance count falling to 5% of a peak of at least 1000) frees idle pooled BLASes and oversized scratch, evicts micromaps unused for 30 frames, and returns empty chunks for 60 frames. The `[VramBudget]` and `[AccelMem] heap` lines now print app (game and staging) buffers and textures, which were the uncategorized ~4 GB, and a failed swap-chain recreation logs its VkResult and retries once after releasing empty chunks.
- Options: removed `rtx.vramBudget.discountChunkSlack`; default flipped `rtx.separateAccelStructureMemory` → true.
- API: `remixapi_GetMemoryPressure` level is now at most the runtime's own level; `usageBytes` is documented as usage minus free space inside runtime chunks (unchanged figure).
- Not ported: upstream DXVK 2.5's relocating allocator (defragmentation moves live resources). It needs relocatable buffers and images across all of DXVK; game textures can still pin chunks.
- Commits: in the commit that adds this entry.

## 2026-10-17

### Opacity micromap subdivision level from texel density
Every micromap was built at level 8 (16 KiB per 4-state triangle), so the 1536 MiB budget held only about 130k triangles while heavily modded ground scenes have about 3.7M unique alpha-tested triangles. Large meshes, which the bake queue serves last, never got a micromap and every ray hit on them was alpha-tested in the shader, including tree bark that is fully opaque. With the option on, each mesh gets the lowest level at which micro-triangles are at most one opacity texel across on 95% of its texel area (level 3 to `subdivisionLevel`). Unknown micro-triangles are still alpha-tested, so the image does not change. The `[AlphaBake] compact` line now counts micromaps per level, and `[SceneStats] ommTrisCoveragePct` now divides by the triangles of micromap users.
- Options: added `rtx.opacityMicromap.building.adaptiveSubdivision` (default on). It is preset-independent because it trades no quality.
- Measured: in game near the ground (an API host, with and without a heavy mod list), testing showed a large frame-rate gain with the option on; no timing numbers yet.
- Commits: 182ee0252, merged in ae4e9208c; default flipped on in the commit that edits this line.

### Distance haze gets its own world scale
With the haze on World Scale, a World Scale below 1 hazed the game's terrain as if it were 1 / World Scale times as far away, while the clouds over it kept their physical distances. In a game at World Scale 0.25, distant land turned strongly blue under crisp white clouds that looked pasted on. The aerial perspective (near and far field, height fog, lamp glow) now converts distances with its own Haze World Scale, and the clouds keep World Scale.
- Options: added `rtx.atmosphere.hazeWorldScale` (default 1, the game's measured size; Sky > Haze and Sky > Setup > Placement & scale). Set it equal to World Scale for the previous look.
- Commits: NUMOS 696cb24 (submodule bump), this commit.
- Docs: NUMOS `docs/DESIGN.md` "Units and scale", `docs/aerial-perspective-v2.md` 4.1.

### D3D9 v2 is the default D3D9 frontend path
D3D9 games now hand their draws to the scene through D3D9 v2 by default, since the D3D9 synthetic scenario suite passes (102/0) and an A/B in a D3D9 test game favors it. The old D3D9 path stays in the code, and `rtx.d3d9v2.direct = False` in a game's `rtx.conf` returns to it. The D3D9 v2 menu tree keeps only the master switch, and the steps are set in `rtx.conf`.
- Options: default flipped `rtx.d3d9v2.direct`, `materialTranslator`, `directReplacements`, `explicitCamera`, `earlyChangeTest`, `firstDrawHandover`, `dynamicGeometry`, `capturedGeometry`, `unordered`, `frameEvents`, `lights`, `skyService`, `terrain`, `skybox3d`, `renderTargets`, `unknownCamera`, `specialCategories` → true, and `rtx.scene.d3d9CutAsEvent` → true. `rtx.scene.directRetained`, `rtx.scene.directUnordered` and `rtx.scene.directServices` → true in D3D9 games only: a D3D9 device whose draws are ray traced sets them in the default layer. They stay off by default for Remix API hosts. An explicit True or False in `rtx.conf` or the menu wins for both kinds of game. `rtx.d3d9v2.log`, `handoverFrames` (8) and `earlyChangeTestSelfCheckFrames` (0) are unchanged.
- Measured: a D3D9 test game, unpaused A/B, D3D9 v2 116.6 fps against the old path's 107.5.
- Graphics presets: unchanged. These options are a frontend path, not a quality setting.
- Commits: the commit that adds this entry.

### Measured performance wins are the defaults, and the Remix menu is cleaned up
The measured renderer, acceleration and material options (P5 group R) are now code defaults, and their rollout controls left the menu. Diagnostics, self-checks and the not-yet-default paths (D3D9 v2, the scene interface lanes, retained v2, software OMM) moved into collapsed headers under Dev Settings > Developer Options, and game names left the runtime menu. No option was removed: rtx.conf can still set every one.
- Options: default flipped → true: `rtx.accel.staticClusters`, `rtx.accel.clusterMergeOmm`, `rtx.accel.staticClusterQuality`, `rtx.accel.tlasFastTrace`, `rtx.accel.moverBackoff`, `rtx.alphaBake.compactMicromaps`, `rtx.integrateDirect.slimVariants`, `rtx.integrateDirect.coreMaterial`, `rtx.integrateIndirect.slimVariants`, `rtx.integrateIndirect.slimAssembly`, `rtx.integrateIndirect.slimNonSharc`, `rtx.gbuffer.slimVariants`, `rtx.gbuffer.compactPsr`, `rtx.sharc.deferredFlush`, `rtx.coreMaterial.build`, `rtx.coreMaterial.legacyRecord`, `rtx.shader.variantTables`. Preset-independent: none trades quality (same image, frame-feature gated).
- Measured (API-host replays, earlier entries): static clusters −3-4 ms in game; clusterMergeOmm −1.49, direct slim −1.0, LeanCore −0.32 / −0.40, indirect slim −0.32, compactPsr −0.46 / −0.11, staticClusterQuality −0.34, compactMicromaps −0.31, tlasFastTrace −0.29, slimNonSharc −0.29, slimAssembly −0.20, gbuffer slim −0.19, deferredFlush −0.12 ms.
- Not measured on D3D9 games, which get group R for the first time. `rtx.sharc.deferredFlush` still owes its re-measure after the SHaRC port.
- Removed from the menu: a game-named auto-exposure defaults preset button; game names in auto-exposure and tonemapper labels; "[Fork]" and "(Phase 4)" headers.
- Commits: merged in 49aafdd4e.

### Sky lights keep their physical brightness
The sun, moons and lightning from the sky provider lost their sky-light flag whenever the light manager copied them, so the host light calibration (`rtx.hostCalibration.lightsEv`, −9 in one game's config) scaled them as well, and direct sunlight arrived 512× too dark. Since 2026-10-11 (0ce60ca64) the sun only lit the sky and indirect light. `RtLight::copyFrom` now copies the flag.
- Options: none.
- Commits: da5eaef2c.

### Split billboard geometry for an instance that picks up a built micromap
A billboard instance (an unordered blended surface) gets its geometry split into one micromap geometry per quad only when the accel manager routes it as an opacity micromap user. An instance that became a user from a micromap another instance had already built sat in a clean cached bucket and was never routed again, so its geometry stayed whole; a D3D9 v2 scene object that took over such a draw lost the split the old path had. Eligibility now reports such an instance's hash as newly bindable, which rebuilds its bucket once.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: a second pass merges into the first draw's object as on the old path
A second draw of an object in one frame that differs from the first only in its blend or alpha state (an overlay pass, or a blended pass followed by an opaque one) now becomes the scene entry's merged pass: every build updates the entry's instances with it after the first draw, as the old path's second update in the frame does, so the alpha state, instance flags and mask match the old path in either order. Before, a blend-only second pass was skipped, and an opaque pass after a blended one became a second object.
- Options: none.
- Commits: the commit that adds this entry.

### Ray portals stay in the ray traced scene on the preserve path
A portal instance that the preserve path registered a second time in one frame was hidden as a duplicate of itself and stayed hidden, so rays could no longer hit the portal surface. A registration by the instance that already holds the portal index is now ignored.
- Options: none.
- Commits: 3136d4da2.

### D3D9 v2: synthetic scenario fixes
Fixes from the D3D9 v2 synthetic scenario suite (`tools/remix_replay/d3d9v2_scenarios.sh`). Two props drawn from two ranges of one dynamic buffer are no longer merged into one object, so the second one is no longer lost. A second pass of an object that differs from the first only in its blend or alpha state, such as an additive overlay, now merges into the first object as the old path merges it, instead of adding a second instance.
- Options: none.
- Commits: 5d2e5af98 and the commit that adds this entry.

### SCCR shell: no re-frame that would start light rays behind the hit face
A shell HIT in another triangle than the mesh hit keeps the hit's position, and every light ray leaves it along the re-framed normal. The result face's normal now takes the march's orientation instead of being flipped towards the viewer, and the re-frame is refused, so the pixel shades plain SCCR at the hit, when that face points away from the viewer or lies more than 60 degrees from the hit's flat face (`kSccrShellReframeMinCos`). This removes light leaking through one-sided walls along creases, and sky-colored slivers on thin stitch triangles at hard edges. Ported from a game port branch.
- Options: none.

### Option descriptions are user-facing, and RtxOptions.md is generated from the source
The 481 option descriptions the fork added or changed now say what each option does and when to change it, without plan tags, branch names, measurements or history, since tooltips now show them in every build. `RtxOptions.md` is generated by `scripts/gen_rtx_options_md.py` from the `RTX_OPTION` declarations and the NUMOS settings table instead of by running a game, which brings it up to date (removed `rtx.weather.*` preset rows dropped, d3d9v2 and other current options added).
- Options: none added, removed or flipped. Stale descriptions fixed, including `rtx.sharc.allowSpecularPaths` (no roughness test), `rtx.hostImport.shareDefaultTextures` (said default off) and the slim-variant and core-material options. The dev-menu section "Materials (Phase 4)" is now "Core Material Records".
- Commits: a7952462c, 58349632d, 05686caf9, e08b6cff7, d821372fc, and the commit that adds this entry.

### Release builds are the default
`release_build` now defaults to true and `build_tag` to `dev`. Every build keeps local paths out of the binary, installs no PDB, EXP or LIB, and runs the extra SPIR-V optimization pass. Option descriptions stay in every build, so dev-menu tooltips work in release builds too. A release names itself with `-Dbuild_tag="<label>"` (e.g. `Release 1.0.0`), which the log prints at startup. A development build passes `-Drelease_build=false`. Configured build directories keep their stored value: pass `-MesonArgs '-Drelease_build=true'` to `scripts/build.ps1` once to switch one.
- Options: `release_build` default false -> true; `build_tag` default empty -> `dev`.
- Commits: the commit that adds this entry.

### SHaRC and the light BVH are the defaults, and the graphics presets select SHaRC
SHaRC (indirect light) and light BVH sampling are now the code defaults, next to SCCR displacement, which already was; they are the fork's measured choices. Every graphics preset other than Custom selects SHaRC instead of NRC, since SHaRC needs ray queries and 64-bit buffer atomics rather than NVIDIA hardware. NRC stays selectable with the Custom preset.
- Options: default flipped `rtx.integrateIndirectMode` 2 (NRC) → 3 (SHaRC) and `rtx.lightSampling.mode` 0 (RTXDI) → 1 (LightBVH).
- Fallback: at startup, a device without SHaRC's features (64-bit buffer atomics, 16-bit storage, ray queries) switches the indirect mode to ReSTIR GI before the first frame, as an unsupported NRC already did; SHaRC's activation keeps its own fallback.
- Presets: `rtx.integrateIndirectMode` = 3 where SHaRC is supported, otherwise 1 (ReSTIR GI), in Ultra, High, Medium and Low; before, 2 on NVIDIA and 1 elsewhere, unless the mode was already SHaRC. SHaRC tier Ultra / High / Medium / Medium and the NRC tier (where NRC is supported) are unchanged. The light sampling and displacement modes are not preset-driven: they are plain options, so a game's `rtx.conf` sets them.
- Layers unchanged (upstream's rule): preset writes go to the Quality layer for user settings and to the Derived layer otherwise, both above `rtx.conf`, so a preset overrides config values of the settings it drives unless the preset is Custom.
- Measured: light BVH against RTXDI about −3 ms at about 220 lights (scene A), a tie at 90-100 lights (scene B). SHaRC against NRC not measured on this trunk.
- Not in the presets: the measured same-image wins (static clusters, slim variants, compacted PSR and the rest of P5 group R) are preset-independent and become code defaults when the old D3D9 path is removed.
- Commits: a85ec2966, 796f600be, and the commit that adds this entry text.

### FSR frame generation runs on the DLSS-G frame interpolation path
FSR frame generation now takes its per-frame inputs the way DLSS-G does: RtxContext::dispatchFrameInterpolation fills one DxvkFrameInterpolationInfo for either backend, the submission queue hands it to the presenter with that frame's present, and the motion vector and depth queues keep the inputs alive until then. The FSR presenter records the prepare pass on the graphics queue with the DLSS-G command list helper right before the proxy present, so the CS-thread wait, the present counters in the device and the submission queue, and the hand-off state are gone. Behavior is the same; DLSS-G is unchanged.
- Options: none.
- Log: `[FSRFG]` no longer prints `lostPrepares`, `waitTimeouts`, `waitMsAvg` and `waitMsMax`, which can no longer happen; the dev menu drops the same counters.
- Commits: the commit that adds this entry.

### DLSS frame generation resets on camera cuts
DLSS-G was always evaluated with reset off. It now gets the same reset as the upscalers and FSR frame generation.
- Options: none.
- Commits: the commit that adds this entry.

### XeSS: real jitter, exposure and responsive mask
XeSS was told a damped jitter (85 % above 2.5x scaling, 60 % above 6x) while the camera applied the full jitter, and got only 1/P as exposure while its exposure texture was ignored. It now gets the applied jitter, the exposure divided by the pre-exposure, inverted depth when the projection is reversed, and NUMOS's bias mask as its responsive mask, as DLSS and FSR already did. The `[XeSS]` log line (every 600 dispatches) prints the inputs.
- Options: removed `rtx.xess.jitterScale`, `rtx.xess.useOptimizedJitter` and `rtx.xess.scalingJitterDamping` (no menu controls).
- Commits: the commit that adds this entry.

### One texture mip bias for every temporal upscaler
FSR and XeSS added `-log2(ratio)` and `-log2(factor)`, which cancel, so their textures got no negative mip bias and looked blurrier than with DLSS. All temporal upscalers now use DLSS's `log2(render / output) + rtx.upscalingMipBias`.
- Options: none (`rtx.upscalingMipBias` now applies to FSR and XeSS too).
- Commits: the commit that adds this entry.

### FSR frame generation: frames in present order, resets, HUD-less image
FSR frame generation was configured on the CS thread, so the proxy often interpolated with the next frame's inputs and its frame ID, and the present thread switched generation off and on whenever it raced the CS thread (each switch waits for presents, restarts the pacing thread and resets). Camera cuts never reached FFX, view-model frames zeroed the motion vectors, the depth was read as reversed and infinite through an invalid view, the HUD-less image was an fp16 copy that FFX compared against the 8-bit back buffer (dark areas counted as HUD), and the context claimed an HDR, fp16 back buffer. Now each frame is prepared after the previous present and configured right before its own present, resets and gaps reach the interpolation dispatch, and the HUD-less image is a per-frame copy in the back buffer format. The `[FSRFG]` log line (every 600 presents) and the frame generation panel show present, interpolated, repeated and skipped counts, resets, waits and inputs.
- Options: added `rtx.fsrfg.interpolateHud` (default off; for games whose image changes after Remix draws it) and `rtx.fsrfg.debugOverlay` (default off; FFX tear, pacing and reset markers). Both have menu checkboxes under Frame Generation.
- Commits: the commit that adds this entry.

### FSR upscaling: correct depth, HDR and exposure inputs
FSR read Remix's depth as reversed and infinite, through an invalid D32 view of a color image, treated the linear HDR input as LDR, and saw physical radiance with exposure 1. It now gets the depth convention of the game's projection as a color texture, the HDR flag, and the exposure through its pre-exposure value; its inputs also stay in their real layout. The `[FSR]` log line (every 600 dispatches) prints the inputs.
- Options: removed `rtx.fsr.enableHDR` and `rtx.fsr.useAutoExposure` (neither had a menu control; HDR is always on and the exposure comes from Remix).
- Commits: the commit that adds this entry.

## 2026-10-16

### Release build option
A meson option `release_build` (default off) for binaries handed to testers. Option descriptions are compiled out, so the dev-menu tooltips show only the option name and its layers. Option names are unchanged, so every `rtx.conf` still works.
- Paths: `__FILE__` is trimmed to source-relative paths (`/d1trimfile`), the debug directory names only the PDB file (`/PDBALTPATH:%_PDB%`), and the install copies only `d3d9.dll`, not its PDB, EXP and LIB.
- Shaders: every embedded Slang shader gets an extra `spirv-opt -O` pass that also strips debug names (bindings and spec constants preserved), then `spirv-val`. The embedded SPIR-V shrinks from 324 MB to 211 MB. GPU cost not measured yet.
- Build ID: meson option `build_tag` (string, default empty) is printed once at startup as `Build: <id>`, so a tester's log names the build. It works in any build.
- Options: added meson options `release_build` (default false) and `build_tag` (default empty). Normal builds are unchanged.
- Not covered: the NUMOS settings descriptions (a table compiled from the submodule; blank in the menu, but the text stays in the binary), debug view descriptions, ImGui tooltip text, log messages, and the glslang-built upstream DXVK shaders.
- Build: `scripts/build.ps1` takes `-BuildDir` and `-MesonArgs`, so a release build in `_Comp64Rel` sits next to the normal `_Comp64Release`.
- Commits: `f0120317f` (build.ps1), `f4a75dba8` (option, descriptions), `a1e5bd5fa` (paths), `cdb8f2013` (spirv-opt), `40ee8d078` (build tag).

### SCCR displacement mode with shell tracing
A fourth displacement mode, SCCR (Silhouette Curvature-Corrected Cone Relief), ported from a game port branch. It marches relaxed cone maps generated from the height maps at load time, lays the relief on the smooth surface of the vertex normals, keeps its depth in world units and writes depth and motion vectors at the relief point. Shell tracing marches primary and PSR hits through per-triangle prisms across triangle edges, so deep relief stops sliding. Outlines are not carved. `SharedTextureCoord` is now RGBA32F (8 more bytes per render-resolution pixel), so self-shadows reuse the primary march's frame. SCCR is the default mode, with shell tracing on.
- Options: added `rtx.displacement.mode` value 3 (SCCR, now the default); `rtx.displacement.coneSteps`, `binarySteps`, `coneShadowSteps`, `enableStepLod`, `stepLodScale`, `enableStableFrame`, `enableCurvatureCorrection`, `curvatureScale`, `enableWorldUnitDepth`, `referenceWorldUnitsPerUv`, `zeroPlane`, `maxWorldUnitDepthScale`, `indirectShadowSteps`, `indirectShadowFootprintScale`, `enableDepthOffset`; `rtx.displacement.coneMap.*` (enable, quality, maxResolution, generateTexelsPerFrame, bakeNow, bakeTexelsPerFrame, nearRadius, rayStepsPerCandidate, enableDiskCache, cachePath, cacheMaxMB); `rtx.displacement.shell.*` (enable (default on), maxDistance, maxPrisms, maxSteps, foldGuard, shadows, maxShadowPrisms, weldEpsilon, maxMB, buildTrianglesPerFrame). All of them act in SCCR mode only.
- Presets: an SCCR quality level sets the march budgets. Ultra and High: High (the code defaults: shell 128 steps, 32 prisms, 4 shadow prisms, hand-off 2000; cone steps 16, binary steps 5, shadow cone steps 8, indirect shadow steps 2, step LOD scale 1). Medium: 96, 24, 3, 1500; 12, 4, 6, 1, 0.75. Low: 64, 16, 2, 1000; 8, 3, 4, 1, 0.5. Medium and Low are not measured.
- Measured (on that branch, RTX 5080 Laptop): shell tracing about +1.9 ms over plain SCCR in a boulder-heavy view; SCCR with shell tracing about +4 ms over QuadtreePOM. Not measured on this trunk.
- Not ported: SCCR for blended terrain layers (needs that branch's terrain-layers material), real geometry for smooth meshes, and the SCCR cost and A/B test harness of the perf log. Carving in traversal and baking were already removed or parked on that branch.
- Commits: `e272c70e3` (shaders and runtime), `4cb6895c8` (menu, debug view names, presets), `d17e400ac` (docs).
- Docs: [SccrDisplacement.md](../documentation/SccrDisplacement.md)

### D3D9 v2: NPCs that share a mesh no longer swap objects
In a D3D9 test game, NPCs with one mesh and different skins kept taking over each other's scene objects: a draw took the nearest free object slot within `rtx.uniqueObjectDistance`, including the slot of another NPC that had just left the view, and the material only broke exact ties. Each swap rebuilt the object with the other material and gave it the other NPC's history (smear and flicker). Slots now remember their material: a slot of another material is taken only by the same object drawn last frame at nearly the same place, and skinned draws take a slot not drawn last frame only within their bone extent. The `[D3D9v2] inputs` line counts `matchMaterialRejects=` and `skinSwaps=`, and the log has `skin swapped` events.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: rejected baked terrain is no longer missing for a frame or two
When the scene rejected a baked terrain object, nothing drew it until the D3D9 thread heard of the rejection, since its baker material cannot be replayed. Its draws in those frames now go through the old path, bake included.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: skinned draws are decomposed with their own camera
The render thread decomposes fixed-function skinned matrices with the last camera set. Since skipped draws set no camera, for a scene-owned object that could be another camera type's (the view model's), placing the mesh in the wrong space when the cameras' views differ. The frontend now passes the draw's own camera type; the old path is unchanged.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: the player-model backward offset no longer accumulates on scene-owned player models
`rtx.playerModel.backwardOffset` moves every player-model instance back each frame, which is right after the old path re-sets the instance from the draw, but a scene-owned player model that was only stamped kept last frame's offset, so it drifted backwards by the offset every frame. Such an instance is put back at its object's transform before the offset now.
- Options: none (the offset defaults to 0).
- Commits: the commit that adds this entry.

### D3D9 v2: view-space texgen follows the free camera on scene-owned objects
With the free camera on, the old path corrects the texture transform of view-space texgen draws every frame, but objects the scene owns kept the correction of their last handover. Such draws are now updated every frame while the free camera is on, and once after it is switched off.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: mesh replacements with Remix graphs are handed over
Replacements with graphs stayed on the old path, so their objects would vanish once it is removed. A graph instance can now be owned by a scene-owned object instead of a replacement instance: it resolves its mesh and light prims through the retained scene by handle and submesh, so rebuilds are followed, and the frontend creates, keeps and removes the graphs with the object. The old path is unchanged.
- Options: none (`rtx.d3d9v2.directReplacements` now covers graphs).
- Commits: the commit that adds this entry.

### D3D9 v2: stricter pairing of new skinned characters, and a lifecycle log
In a D3D9 test game, skinned meshes still flickered or smeared, mainly when an NPC first appeared. A new skinned draw could take over another scene-owned character of the same material that was drawn in the last two frames anywhere within `rtx.uniqueObjectDistance`, so it could inherit another NPC's history. It now pairs only with one drawn in the previous frame and within the larger bone extent of the two (at least a twentieth of `rtx.uniqueObjectDistance`), the nearest first, and is a new object at once otherwise. With `rtx.d3d9v2.log`, `[D3D9v2] skin` lines (at most 40 per interval) record each skinned object's creation, hold-back, pairing, cancellation, changes and release.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: games with fused world-view or pre-combined matrices are handed over
Draws whose world matrix the render thread rebuilds (`rtx.fusedWorldViewMode`, `rtx.resolvePreCombinedMatrices` with an identity view) always stayed on the old path, so such games would render nothing once it is removed. The frontend now applies the fused modes' fix-up and classifies and sends the camera as for other games, and a pre-combined draw compares its reference camera, so it is updated when the camera moves instead of freezing in the world. The `fusedWorldView` and `preCombined` classes of `[D3D9v2] notEligible` are gone.
- Options: none. Pre-combined draws classify as an unknown camera, so they also need `rtx.d3d9v2.unknownCamera`.
- Commits: the commit that adds this entry.

### D3D9 v2: a full buffer table rejects new objects cleanly
The old path drops a draw when the bindless buffer table is full; D3D9 v2 built scene objects without that check. A D3D9 object the scene would build into a full table is now rejected the same way, with the same one-time log line.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: a replaced fog stays discovered when the game's fog changes often
D3D9 v2 keeps one draw per fog state to build fog replacement materials and cleared all of them once 256 states were kept, so in a game whose fog animates, a replaced fog drawn only by objects the scene owns (whose draws are skipped) could lose its medium, and the underwater medium flickered off. Only fog draws no scene-owned object uses are dropped now.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: draws with an ignored replacement material are owned by the scene
A draw whose replacement material is ignored by a mod was rejected by the scene and handed back to the old path every few dozen frames, which drew nothing for it anyway. The scene now owns such a draw with no instance, so it is skipped like any other unchanged draw and no longer shows in the `rejected:` counts.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: terrain textures with terrain baking off are plain draws
Draws with terrain textures were always treated as terrain-bake draws, also with terrain baking off (as some games have it): without `rtx.d3d9v2.terrain` they stayed on the old path, and with it they were replayed every frame for a bake that never ran and were never skipped. With baking off they are now handed over and skipped like any other draw, as the old path draws them as plain draws.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: objects updated while moving are not frozen by anti-culling
An object the scene owns that was updated in place while it moved (an animated or rolling object whose geometry also changed) did not count as moving, so when it left the view, anti-culling could keep it frozen mid-motion in reflections and shadows. Such an update now counts as a move, as on the old path.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: the 3D skybox is handed over as soon as there is a main camera
With `rtx.d3d9v2.skybox3d`, a 3D-skybox draw seen before the first main camera (at game start, or after the camera was invalid) was rejected and backed off for 64 frames or more, during which only the old path could draw it. It is now tried again at its next draw, so the scene owns it from the first frame with a main camera. The `[D3D9v2] direct` line counts `skyboxRetries=`.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: vertex shaders that sample textures are captured every frame
A vertex-captured draw whose shader samples a texture can change shape while every input D3D9 v2 compares stays the same (a render target the GPU writes keeps its image and hash), so the scene's copy could freeze while the camera stood still. Such draws are now prepared, captured and updated every frame, as on the old path.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: fused and pre-combined matrix draws are counted by name
Draws that stay on the old path because the render thread rebuilds their world matrix from the camera (`rtx.fusedWorldViewMode`, `rtx.resolvePreCombinedMatrices` with an identity view) were counted under the generic `inputs` class of the `[D3D9v2] notEligible` line, and not at all in fused modes. They now have their own classes, `fusedWorldView` and `preCombined`. Handing them over is planned (E3).
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: mesh replacements of captured draws and with particle systems are owned by the scene
With `rtx.d3d9v2.directReplacements`, replacements of vertex-captured draws, and replacement prims with particle systems, particle materials or portal materials, stayed on the old path, so a captured character with a replacement model would have been dropped once the old path is gone. Replacements of captured draws are now handed to the scene (with `rtx.d3d9v2.capturedGeometry`), and with `rtx.d3d9v2.specialCategories` the scene spawns a replacement prim's particle system and stamps its portals, as it does for plain draws. Replacements with graphs or point instancers still stay on the old path.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: a device Reset no longer rebuilds the scene
After a D3D9 Reset (a fullscreen alt-tab, a resolution change) a game creates its default-pool buffers again, so every object the scene owned looked new: a mass rebuild, and the old copies stayed for a while, doubling blended objects. With `rtx.d3d9v2.dynamicGeometry`, a draw after a Reset that matches a scene object's draw apart from its buffers now takes that object over, and the scene keeps its copy when the geometry and world matrix are the same. The `[D3D9v2] inputs` line counts `resetPairs=`.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: no anti-culling in games without a view matrix
Objects the scene owned were kept by anti-culling whenever the main camera was valid, also in games that never set a view matrix, where the frustum test means nothing and unseen objects stayed forever. The scene's D3D9 objects and lights now follow the same rule as the old path: anti-culling only while the game sets a view matrix.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: skinned characters keep their identity through ties and draw changes
Skinned characters could still flicker and smear: several characters of one model whose first bone sat at the same place were told apart only by draw order, and a character whose draw moved to other buffers or another key (as a ragdoll switch can do) became a new object, with its history reset and the old copy left for a frame. Characters are now placed by the centroid of the bones they use, ties go by content, and a new skinned draw that matches a nearby character of the same material that was not drawn this frame takes that character over after one frame, keeping its scene object and history. The `[D3D9v2] inputs` line counts `skinPairs=` (taken over / held back).
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: draws are matched only to nearby objects, and ties go by content
With `rtx.d3d9v2.direct`, a draw that found no object of its mesh nearby took any free one, however far away, and was refit with that object's history for a frame, and draws at the same place (identity world matrices, particle batches, characters whose first bone is at the origin) were told apart only by draw order. A draw now takes an object of its mesh only within `rtx.uniqueObjectDistance`, as the old path's spatial match does, otherwise a new one; draws at equal distance prefer the object with the same textures, material and counts; and an object that was not drawn for a few frames keeps its place, so it finds its own object again when it comes back into view.
- Options: none (the existing `rtx.uniqueObjectDistance` now also applies to D3D9 v2).
- Commits: the commit that adds this entry.

### D3D9 v2: a mesh drawn twice in a frame is one scene object
When a game drew the same mesh twice in one frame with the same inputs, world matrix and camera, D3D9 v2 made a second scene object at the same place, which doubled its blending, any-hit and micromap work. The repeated draw is now the first draw's object, as the old path merges it into one instance. The `[D3D9v2] inputs` line counts these as `duplicates=`.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: object picking finds scene-owned objects
Objects the scene owns kept the draw-call ID of the frame they were built in as their object-picking value, so objects built in different frames, and this frame's old-path draws, could share a value: a click in the dev menu picked the wrong object or none, and the wrong texture hash could be tagged. Each scene-owned D3D9 object now has its own picking value for its lifetime, kept apart from the old path's per-frame draw IDs.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: option edits and texture tagging reach the scene's objects
Objects the scene owns kept their translation when a texture was tagged in the dev menu or an option that affects instances changed, so tagging did nothing until the object changed for another reason. Options read while such an object is translated and built are now tagged as invalidating draw-call translation, as on the old path, and a change of one updates every scene-owned object in place at its next draw instead of handing them all back to the old path. Tagged textures change the draw's categories, which the repeat test now compares. The `[D3D9v2] direct` line counts `reprepares=`, the `[D3D9v2] inputs` line `reprepared=`.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: objects reclassified as sky, world or view model are rebuilt
A draw of an object the scene owns was a repeat when its D3D9 inputs were unchanged, even when sky auto-detection, the draw-call-ID sky rule or camera classification now put it in another category or camera, so a world object detected as sky (or the reverse) kept its old classification. The categories and camera type are now part of the repeat test, and the early change test also checks the camera type and the sky heuristic before it skips a draw, so such a draw is updated in place. The `[D3D9v2] inputs` line counts these as `derivedChanges`.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: identical props that change draw order keep their own objects
With `rtx.d3d9v2.direct`, draws of one mesh with a world matrix (several identical barrels, crates or other props) were told apart only by draw order, so when the game drew them in another order, as it does when a prop rolls or the camera moves, each took another prop's scene object: both were moved across to the other's place, with motion vectors spanning the distance, which made rolling physics props flicker and smear. Each such draw, in the early change test and in the full comparison, now takes last frame's object of that mesh nearest to its world position, as skinned and dynamic draws already do.

### Bridge: no garbage frame after alt-tab back into a fullscreen game
A game that keeps drawing without presenting while it is alt-tabbed out piled every unpresented frame into one Remix frame, up to 1.4 million draws over 39 seconds, which the first present after the return then path-traced as a frame of white and black blocks. While the window is inactive or minimized, the D3D9 thread now ends each unpresented frame at the first scene past the last presented frame's scene count, until the first present after the window is active again, so the return frame holds one frame of draws.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: skinned characters that change draw order keep their own history
With `rtx.d3d9v2.dynamicGeometry`, fixed-function skinned draws of one model (two characters of the same mesh) were told apart only by draw order, so when they swapped order they swapped scene objects and were refit with each other's history, which gave wrong motion vectors and flicker. Each skinned draw now takes last frame's object of that mesh whose first bone was nearest to its own, as dynamic draws already do.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: a skinned draw changes only when its own bones change
With `rtx.d3d9v2.dynamicGeometry`, a fixed-function skinned draw was compared by every bone matrix set so far in the session, so a character standing still was updated in place whenever another model's bones moved. Only the bones the draw's blend indices use are compared now.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: in-place updates that change nothing are not rebuilt
With `rtx.d3d9v2.dynamicGeometry`, an object updated in place was snapshotted and built again even when its geometry, bones, materials, transforms, categories, camera and fog were the same as the scene's copy. Such an update now leaves the scene's copy as it is and only counts the object as seen. The `[D3D9v2] direct` log line counts these as `unchangedUpdates`.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: unchanged draws from refilled index rings are skipped
With `rtx.d3d9v2.dynamicGeometry`, draws whose index buffer is dynamic or refilled every frame (some games rebuild their world batches this way) were compared by the buffer's version, which changes at every refill, so about 385 draws a frame were updated in place although their geometry had not changed, roughly doubling the CS thread's time. Such draws are now compared by the content of the index range they draw, so an unchanged batch is a repeat and the early change test can skip it, and a batch whose indices or count change is still updated in place under its object.
- Options: none.
- Commits: the commit that adds this entry.

### Bridge: alt-tab no longer ends the frame from the window thread
Under the bridge, minimizing or deactivating the game window ended the Remix frame on the bridge's message-channel thread while the D3D9 thread could still be inside a draw, so both threads changed the D3D9 v2 frontend's per-frame maps at once, a cause of crashes after alt-tab. The window message now only requests the end of the frame, and the D3D9 thread carries it out at the next present, `BeginScene` or `Reset`, once the frame has a draw.
- Options: none.
- Commits: the commit that adds this entry.

### Freed instances leave the view-model and player-model lists
An instance updated as a view-model or player-model instance and then collected in the same frame stayed in the instance manager's candidate lists, which are read after garbage collection, so the view-model pass wrote to freed memory. This can happen when a retained scene build fails after updating some of its instances, for example under D3D9 v2, and is a candidate cause of the heap corruption seen after repeated alt-tabs. Freed instances are now removed from both lists.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: dynamic objects that change draw order keep their own history
With `rtx.d3d9v2.dynamicGeometry`, dynamic draws of one coarse key (same shaders, layout and material) were told apart only by draw order, so two such objects that swapped order swapped scene objects and were refit with each other's history, which gave wrong motion vectors. Each draw now takes last frame's object of that key whose world position is nearest to its own, and draw order decides only between equal distances, for example when the draws have identity world matrices.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: draws from dynamic index buffers and refilled rings keep their object
With `rtx.d3d9v2.dynamicGeometry`, only `D3DUSAGE_DYNAMIC` vertex buffers marked a draw as a dynamic source, so draws from a dynamic index buffer, or from a buffer refilled with `D3DLOCK_DISCARD`, got a new identity whenever their range moved: in one D3D9 game about 13 objects were created and 13 aged out per frame, with TLAS and BLAS churn to match. Dynamic index buffers and buffers discarded more than once now count as dynamic sources, so their draws keep one object and are updated in place. The `[D3D9v2] inputs` `newObject` / `repeat` counts now use the same key as the handover decision.
- Options: none.
- Commits: the commit that adds this entry.

### D3D9 v2: updated objects keep their geometry and motion history
With `rtx.d3d9v2.dynamicGeometry`, an object updated in place (CPU-written vertices, flexed faces, skinned or vertex-captured meshes) was keyed by its full vertex-data hash, so every update built a new geometry and BLAS with no previous positions, and such meshes flickered and had unstable motion vectors. Their geometry is now keyed by the vertex layout under the owning object, so an update refits it with history, and a topology change rebuilds it in place.
- Options: none.
- Commits: the commit that adds this entry.

### Retained scene: no duplicate services or settle entries
With `rtx.scene.directServices`, every rebuild of a direct entry pushed new per-frame services for the instances it reuses, so objects updated every frame (view models, light-converted and particle objects under D3D9 v2) ran their effect light, particle spawn and stamp once more each frame and the CS thread slowed down over time (14 to 26 ms in a D3D9 test game). Only the services of an entry's latest build run now, and the settle list drops duplicate instances.
- Options: none.
- Commits: the commit that adds this entry.

### Frontend scene interface (I0): the API path goes through it
New `rtx_frontend_interface.h` is the API-neutral door to the scene: `SceneInstanceDesc`, `PreparedInstance` (made on the calling thread by `prepareInstance`), and `SceneInterface`, whose instance, retained-instance, camera and frame commands and camera / frame-index queries forward to the existing internals. The Remix API's `DrawInstance`, retained create / update / destroy / draw (all three transports) and `SetupCamera` now call through it, and `toDrawCallState` is the one place an interface description becomes a `DrawCallState`. No behavior or performance change is intended: the same records are built on the same threads. The redundant `SceneManager::retainedV2Describe / SetTransform / SetVisible / Destroy` routers are deleted.
- Options: none.
- Commits: the commit that adds this entry.

### Direct lighting: the shadow / shade split is unconditional for the Lean levels
The Lean, LeanCore and LeanLegacy levels of the direct pass now always run as a shade kernel and a trace kernel over a per-pixel record, slimmed from 92 B to 48 B (three uint4 planes with fp16 radiance), which turned the scene A loss into a gain. The six single-kernel Lean variants are deleted; Full, NoSss, deferred NRC setup and validate keep the single kernel. The record buffer (about 83 MiB at 1707x1067) is allocated while a Lean level is in use. A pure performance change, so it is preset-independent.
- Options: removed `rtx.integrateDirect.splitShadow` (now always on for the Lean levels).
- Measured: direct pass, on − off, in-run A/B at a 1500 MHz lock: scene A −0.61 / −0.30 ms, scene B −1.71 / −2.13 ms (the 92 B record: scene A +0.32, scene B −0.78). Image 56.9 dB (scene A) / 52.9 dB (scene B); scene B's own run-to-run floor is 53.7 dB, the mean luminance change is 0.004 %, and the difference is unstructured speckle.
- Commits: 3c9d4f6f6 and the commit that adds this entry.

### Tried and removed
Built, measured and deleted under the strip rule (Phase 6 group C). All were default off.
- G-buffer G3 write diet, `rtx.gbuffer.writeDiet`: +0.07 ms, no gain (image 55.0 dB). Its push field `writeDietFlags` and the `GBUFFER_WRITE_DIET_*` bits are gone; `AccelManager::isUnorderedTlasEmpty` stays for the frame feature mask (C1, the commit that adds this line).
- TLAS partial instance upload, `rtx.accel.partialInstanceUpload`: +0.06 ms, neutral. The instance buffer is written whole every frame (C2, the commit that adds this line).
- Merged-bucket compaction, `rtx.mergedBucketCompactionRatio` and its `[AccelCompact]` log: superseded by static clusters (`rtx.accel.staticClusters`), and the P5 R1 gate already ran it at 0. A config or `--set` that still sets it is ignored (C2, the commit that adds this line).
- Resolver opacity-first pass-through, `rtx.resolveOpacityFirst`, and particle zero-albedo lighting skip, `rtx.particleSkipZeroAlbedoLighting`: no gain in a D3D9 A/B. Their `RaytraceArgs` fields and `D3d9Alpha::setRaytraceArgs` are gone (C3, the commit that adds this line).

## 2026-10-15

### Explicit-lights incremental upload no longer flickers
With `rtx.scene.explicitLights`, a light that changed just before a frame that skipped light preparation was written to only one of the two light buffers, so it alternated between two states every frame and added noise to RTXDI, the NEE cache and the denoiser. Changed slots are now tracked per light upload instead of per frame, and the change check no longer sees uninitialized padding bytes as changes.
- Options: none.
- Commits: the commit that adds this entry.

### SceneCheck false positives fixed
The retained scene self-check (`rtx.scene.selfCheckFrames`) reported particle emitters hidden by their particle system's `hideEmitter` and USD-replaced entries as mismatches, and rebuilt and redrew them at every check. It now expects the emitter hide, resolved the same way the particle service resolves it, and skips replaced entries, whose prims are not the mesh's submeshes. This removes the needless rebuilds and clears the two open R4 testhost mismatches (`--particles`, `--usd-mod`).
- Options: none.
- Commits: the commit that adds this entry.

### Deferred unordered particle resolve always on (G6a)
Primary Rays now always skip their per-segment unordered particle walk where the deferred decal kernel can resolve the particles once per pixel instead. It won the G6 gate and is a pure performance win, so it is preset-independent.
- Options: removed `rtx.gbuffer.deferUnorderedParticles` (its path is unconditional). It still acts only at a slim G-buffer level (`rtx.gbuffer.slimVariants`), with RayQuery, WBOIT and PSR Prepare.
- Measured: scene A −1.12 ms, scene B −0.46 ms. Image 54.5 / 52.3 dB.
- Commits: the commit that adds this entry.

### OMM touch for per-geometry BLASes deleted
The per-geometry OMM touch lost the P5 R2b gate, so it is deleted under the strip rule. The merged-bucket touch (`rtx.opacityMicromap.cache.keepMergedBlasMicromapsInUse`) stays.
- Options: removed `rtx.opacityMicromap.cache.touchBoundPerGeometry` (default was off).
- Measured: no image gain (51.8 / 45.4 dB), scene B +2.50 ms.
- Commits: the commit that adds this entry.

### Reduced froxel cache while volumetrics are off
With `rtx.volumetrics.enable` off the froxel radiance cache was skipped, which left its surface consumers (opacity-lit particles, the decal/PSR diffuse approximation, the stochastic alpha blend fallback and dust) without cache light. A reduced cache now keeps them lit in every indirect mode at a fraction of the full cost.
- Options: added `rtx.volumetrics.consumerCacheQuality` (0 Off, 1 Low, 2 Medium, 3 High, 4 Full; default Medium). Low divides the grid by 4 in x/y and 2 in depth, Medium by 2 and 2, High by 2 and 1. Removed `rtx.volumetrics.keepRadianceCacheWhenDisabled`; its behavior is the Full entry.
- Behavior change: with volumetrics off the cache now costs a reduced pass by default instead of nothing. Set the option to Off for the old zero-cost behavior.
- Presets: Ultra sets High, High sets Medium, Medium sets Low, Low sets Low. Custom keeps the user's value (default Medium).
- UI: the froxel cache quality control shows the quality level buttons while volumetrics are on and this dropdown while they are off (Froxel Radiance Cache in the developer menu, RTX Volumetrics Settings in the user menu).
- Performance: not measured yet.
- Commits: the commit that adds this entry, ported from `7107fce05`, `1ef6c8d57` and `1a3fa43dd` (`7f4718f60`, `ef0c88c78`, `13a57492e` on `rebased-9-19`).

### View model stale previous positions gate
View model instances are never static, so on a frame where their skinned geometry was not updated they computed motion vectors from positions two updates old. The new option drops the previous-position buffer on such frames.
- Options: added `rtx.viewModel.gatePreviousPositions` (default off), with a "Gate Stale Previous Positions" checkbox in the View Model section of the setup menu.
- Presets: preset-independent. It is a correctness fix for motion vectors, not a quality or performance trade-off.
- Commits: the commit that adds this entry, ported from a test branch.

### Render Alpha Tested / Blended toggles work for Remix API hosts
`rtx.enableAlphaTest` and `rtx.enableAlphaBlend` only skipped D3D9 draws, so they did nothing for API hosts. Instances that are alpha tested or blended are now hidden while the matching option is off, on every API lane (full submit, preserve, retained scene, retained v2, transient).
- Options: none added or removed. Both options now invalidate draw-call translation for a frame when they change. Defaults unchanged (on).
- Presets: not preset-driven. These are debug toggles, not quality settings.
- Commits: the commit that adds this entry, ported from a test branch.

### build.ps1: job cap, VS 18 first, toolchain mismatch check
`scripts/build.ps1` caps ninja at 4 jobs, because an uncapped build on a many-core machine runs `cl.exe` out of PCH memory (C3859 / C1076) or crashes `slangc` silently. It now prefers VS 18 (Build Tools included) over VS 2019 / 2022 and stops with a request for `-Clean` when the build dir was configured with another toolchain, instead of failing with C1853 and leaving a stale `d3d9.dll`. It also finds a `pip install --user` meson that is not on `PATH`, and warns when `d3d9.dll` was not relinked.
- Options: added `-Jobs` (default 4).
- Commits: the commit that adds this entry (`git log -1 -- scripts/build.ps1`).

### Repository rules: touchpoints retired, AGENTS.md is the rules file
The fork-touchpoint system is retired, because a hard fork that never rebases gains nothing from it. `AGENTS.md` holds every rule: upstream's comment and style rules, an entry in this file per major change, graphics-preset wiring for new quality options, game-neutral ImGui labels and a monthly upstream review.
- Removed: `scripts/audit-fork-touchpoints.sh` and the duplicate `.agents/skills/build-remix` skill. `fork-touchpoints.md` is retired with it.
- Commits: 724e5e97a.
- Docs: [AGENTS.md](../AGENTS.md), [upstream-sync.md](upstream-sync.md)

### SHaRC SDK consumed as an unmodified submodule
The vendored, modified SHaRC 1.8.3 headers are replaced by the `submodules/sharc` git submodule at NVIDIA's own pin (v1.8.3), as upstream dxvk-remix does it, so the SDK files stay byte-for-byte NVIDIA's and the fork follows the SDK's license. Ray portal space moves out of the SDK: each portal space gets its own band of 128 levels through the SDK's `levelBias` parameter.
- Every existing checkout needs `git submodule update --init submodules/sharc` once.
- ThirdPartyLicenses.txt gains a SHARC section with the SDK's license.
- Commits: 90da7c67f.

### New trunk branch
A new trunk branch succeeds the previous one, and each game port gets a long-lived line of its own.
- Commits: 394633322.
- Docs: [BRANCHING.md](BRANCHING.md)

### NUMOS: no air column under water, aureole and interior fixes
With the camera under water, the composite no longer lays the above-water aerial perspective over the dark underwater view. NUMOS bumps (to 903e46d): the sun and moon aureole comes from the cloud march (no outline at the cloud's exit contour or in backlit cumulus), and froxels entering the view no longer draw a bright veil along the screen edge in dark interiors.
- Commits: 2775d53c3, d9a550a4c, 66b984c61 (merged in b8535bd01).

## 2026-10-14

### Fix: retained scene crashed on freed instances
`RetainedScene::onInstanceFreed` removed a freed instance from its settle, OMM-pending and billboard lists only when it belonged to a live retained entry, so `settle()` could run on freed memory (scene A replay crashed in 2 of 3 runs). All four lists, the service list included, are now scrubbed first. Built; the 3x scene A rerun that confirms it is still owed.
- Also: `tools/dbgrun/dbgrun.py`, a minimal crash catcher that writes a minidump and prints symbolized stacks (d9ffb375b).
- Commits: d3f66af84.

### Branch naming standard
New branches are named `<type>/<YYYYMMDD>-<topic>`; the type states the lifetime, and merged branches are deleted. Parking and deployed state use tags.
- Commits: 7329c0a63.
- Docs: [BRANCHING.md](BRANCHING.md)

## 2026-10-13

### SHaRC: upstream fixes and cache resampling kept, options removed
From the comparison with upstream's SHaRC integration: the launch roughness is now set at path start (upstream's fix), every continuation lobe sets the diffuse-arrival flag (our own bug), and update paths stop at a cell with data and take its radiance (SDK cache resampling). All three are unconditional. This changes the image of every SHaRC game, D3D9 games included.
- Options: added and then removed `rtx.sharc.launchRoughnessFix`, `rtx.sharc.arrivalLobeFix`, `rtx.sharc.cacheResampling` (now always on).
- Measured: launch roughness fix scene A −1.15 ms, scene B −0.48 ms, image 55.4 / 50.5 dB (visually identical). Cache resampling scene A −0.50 ms, scene B −0.15 ms. Arrival-lobe fix perf-neutral (kept as a correctness fix).
- Commits: bd59552f1, 1dcd70c78.

### SHaRC: upstream query eligibility
SHaRC queries use upstream's eligibility rules: looser material eligibility, roughness floor and minimum sample count, and path-accumulated roughness for the footprint test. Changes the image of every SHaRC game.
- Options: added and then removed `rtx.sharc.relaxMaterialEligibility`, `relaxRoughnessFloor`, `relaxMinSampleCount`, `pathRoughnessFootprint` (now always on); removed `rtx.sharc.minRoughness` (dead; its `rtx.conf` line is ignored).
- Measured: all four together, scene A −2.46 ms (indirect −1.64 ms); the scene B combined run was disturbed by outside GPU load (indirect −0.92 ms) and its re-check is not extracted yet. Images 54.4 / 51.6 dB.
- Commits: bd59552f1, 9edf8fcf1.

### SHaRC update via TraceRay + SER by default
Where its preconditions hold (SER available, `rtx.sharc.deferredFlush` on, no portals, no OMM 2-state), the SHaRC cache update traces with TraceRay and shader execution reordering instead of inline ray queries; the update rays are the least coherent in the frame. The ray-query update stays as the fallback.
- Options: added and then removed `rtx.sharc.updateSer` (now the default where it applies).
- Measured: scene A −0.45 ms, scene B −0.17 ms.
- Commits: d7291ce41, 1dcd70c78.

### Fix: SHaRC primary-vertex deposit built the cache up too bright
With `rtx.sharc.updatePrimaryVertex` (default on), the primary vertex deposited its specular lobe and the continuation of specular / opacity lobes into view-independent cells. Since cache resampling became unconditional, update paths read those cells back and the cache built up past the correct brightness. The deposit now carries diffuse direct light only. Built, not yet measured.
- Commits: 6b576579a.

### Light BVH select: root reuse and slim select variants
The select pass skips the distant-light loop when the dedicated sun sample excludes distant lights and evaluates the root's two children once per pixel (bit-identical). Slim select variants compile out light types the frame doesn't use and the subsurface receiver, chosen from the frame features.
- Options: added and then removed `rtx.lightSampling.bvhSelectReuse` (now always on) and `rtx.lightSampling.bvhSelectSlim` (now the default).
- Measured: reuse scene A −0.17 ms, scene B −0.05 ms, bit-identical. Slim select: LightBVHSelect −0.14 ms scene A / −0.21 ms scene B, image 53.7 / 52.3 dB (floating-point level).
- Commits: 3e0780fb1, 06b65fdbd.

### Direct lighting shadow/shade split (default off, awaiting decision)
On Lean-level frames the direct pass can run as two compute kernels: shade writes a per-pixel record (92 B/pixel, allocated only while on), trace casts the visibility rays and accumulates in the original order.
- Options: added `rtx.integrateDirect.splitShadow` (default off, awaiting a decision: scene-dependent).
- Measured: scene B −0.77 ms; scene A about +0.25-0.3 ms (clean rerun). Image 56.5 / 53.0 dB.
- Commits: a2e426ebb.

### G-buffer: deferred unordered particles (measured win, not yet the default)
The primary kernel skips its per-segment particle walk; the deferred decal kernel walks the particles once per pixel and patches radiance, attenuation, bias mask and atmosphere foreground before decal blending. Acts only on non-Full slim levels (`rtx.gbuffer.slimVariants`).
- Options: added `rtx.gbuffer.deferUnorderedParticles` (default off). It passed the G6 gate and is to become the default with the option removed; not done yet.
- Measured: scene A −1.12 ms (GBufferPrimaryRays −1.04, GBufferDecals +0.45), scene B −0.46 ms. Image 54.5 / 52.3 dB.
- Commits: 928f64351.

### OMM touch for per-geometry BLASes (lost, to be deleted)
Also touches the OMMs held by per-geometry BLASes so that LRU eviction stops depending on rebuild timing (a suspected cause of the P5 image gap).
- Options: added `rtx.opacityMicromap.cache.touchBoundPerGeometry` (default off; lost, to be deleted under the strip rule).
- Measured (P5 gate R2b, 2026-10-14): no image gain (51.8 / 45.4 dB), scene B +2.50 ms.
- Commits: 724847b16.

### Fix: static clusters built every copy of a shared mesh at one transform
With `rtx.accel.staticClusters`, each instance wrote its transform into build data that all instances of the geometry share, so every copy of a small shared mesh was built at one instance's transform: misplaced or invisible props, corrupted normals and black triangles (seen in a D3D9 game). Each instance now patches only its own copies.
- Measured: replay images 52-56 dB after the fix; the A/B numbers of those runs are not extracted yet.
- Commits: f967931c3.

### D3D9 v2 V4: draws with USD mesh replacements handed over (built, not validated)
A repeated, unchanged draw with a mesh replacement goes to the scene's direct lane as its expanded replacement (one submesh per mesh prim). The frontend owns its replacement lights, so only one set of lights exists. Needed for any CPU gain in remastered mods; the accept/release churn fix (R0) is still to do.
- Options: added `rtx.d3d9v2.directReplacements` (default off).
- Commits: 47095e14e.

### D3D9 v2 replacement steps R1-R10 (built, not validated in a game)
D3D9 v2 is to replace the old D3D9 path completely. Each step is a default-off option; all are compiled into a test build but none has run in a game yet.
- R2 camera from the frontend; R1 unchanged draws skip preparation on the D3D9 thread; R4 hand over at the first draw (includes R3, moving objects stay direct); R5 changed objects updated in place (skinned, dynamic and user-pointer draws); R6 vertex-captured draws; R7 decals and blended draws with explicit draw order; R8 special categories (view model, portals, water, hair, world UI, ...) plus `[D3D9v2] notEligible` counters; R9 frontend light table; R10 fog in draw order.
- Scene interface additions usable by any host: `ExternalDrawState::deforming`, `ExternalDrawState::sortOrder` and `RetainedScene::setSortOrder`.
- Fix: with `rtx.d3d9v2.direct` on, a skipped draw no longer drops the user clip plane for later draws (453256562).
- Options: added `rtx.d3d9v2.explicitCamera`, `earlyChangeTest`, `earlyChangeTestSelfCheckFrames` (0), `firstDrawHandover`, `dynamicGeometry`, `capturedGeometry`, `unordered`, `specialCategories`, `lights`, `frameEvents` (all default off); removed `rtx.d3d9Identity.stableGraceFrames`, `rtx.d3d9Identity.dynamicTopologyKey`, `rtx.d3d9Identity.dynamicTopologyKeyMergedBlas` (superseded by R5 / R7).
- Commits: 33e328ef2, 16ecac4e3, a28d89cdf, 03f3d6a42, 0a52dd52c, ad6442bd2, 252647f9d, db8cdee1a, 34caf5842, 453256562.

### D3D9 v2 R8b: sky, 3D skybox, terrain, render targets, unknown cameras (built, not validated)
Services that let the classes the old path still owns go to the direct lane: the sky raster service (matte and probe replay), the reprojected 3D skybox, the terrain bake service, raytraced render targets and unknown cameras. New scene commands for any host: `RetainedScene::setTextureTransform` and `setResolvedMaterial`. Structural for Phase 6, no CPU/GPU gain expected.
- Options: added `rtx.d3d9v2.skyService`, `renderTargets`, `unknownCamera`, `skybox3d`, `terrain` (all default off).
- Commits: 7aa98f441, 501c5c088, e4aa1e589, a176968b6.

### Remix Bridge: counters, Present semaphore fix, spin-then-block, async creates
The Present semaphore was created with count 0, so the game and the bridge server ran in lock-step whatever `presentSemaphoreMaxFrames` said; both sides now create it with the configured count. Bridge queues spin briefly, then block on an event instead of busy-waiting. Source games create resources without waiting for the server's answer. Protocol change: deploy the client `d3d9.dll` and `NvRemixBridge.exe` together.
- Options (bridge.conf): added `perfLogIntervalFrames` (default 0, `[PerfBridge]` counters), `ipcSpinMicroseconds` (100); `presentSemaphoreMaxFrames` default 3 → 1 (0 = lock-step); removed `commandBatchingEnabled`, `useShadowMemoryForDynamicBuffers` and the blocking queue.
- Measured (a D3D9 test game through the bridge, same map): server spin 3.7-4.3 → 1.6-1.9 ms/frame; frame time unchanged (lock-step moved to the query `GetData`, fixed by A4).
- Commits: 996e196b0.

### Remix Bridge A4: queries answered without blocking round trips
Event queries are answered on the client from a counter the server publishes; other small queries become non-blocking requests with the result in a shared slot. Also fixes a server crash on a query whose create failed. Protocol change.
- Options (bridge.conf): added `client.asyncQueries` (default on).
- Measured (a D3D9 test game through the bridge): 13.9-15.2 → 9.9-10.4 ms per frame; the game thread is now the limit.
- Commits: eb88c80c1.

### Remix Bridge A3: redundant state setters dropped, setters batched
The client no longer sends a state setter whose value the server's device already holds, and consecutive setters travel as one state packet. Protocol change.
- Options (bridge.conf): added `client.dropRedundantState` (default on, replaces `eliminateRedundantSetterCalls`, removed) and `client.batchState` (default on).
- Measured (a D3D9 test game through the bridge): ~10 → 7.9-8.6 ms per frame; commands per frame ~28,000 → ~4,000-4,400; server work ~4.5 ms.
- Commits: 18068931a, c90848607.

### Fix: bridge RemixApi_CreateTexture and data desync
`RemixApi_CreateTexture` through the bridge misread every field since it was added, which later stopped the server with a misleading "larger than clientChannelMemSize" error (a game through a comp proxy, after about 2 minutes). Client and server now agree on the layout. A server data position that differs from the command's end now stops the bridge with a named error.
- Commits: d22b38e53.

### Software OMM: per-pass resolve skip and traversal loop (parked)
The software OMM resolve skip is split per pass, with the indirect passes behind their own option, and a candidate loop inside ray-query traversal (S3b) is added. On NVIDIA software OMM cannot beat hardware OMM or no OMM; the options stay, default off, for an AMD/Intel test.
- Options: added `rtx.alphaBake.softwareOmmResolveSkipIndirect` (default off) and `rtx.alphaBake.softwareOmmTraversal` (bitmask, default 0).
- Measured (NVIDIA, `softwareOmm=2`): moving the indirect skip behind its own option took scene A from +2.29 to +0.08 ms (the indirect re-trace cost 1.6-1.9 ms against a 0.4 ms G-buffer gain). S3b scene A +0.8 ms, scene B +2.7 ms.
- Commits: 8ba2d5095, 0ca927f3e.

### Measured winners made unconditional
Options whose measured winning setting was already the default are removed and their behavior is unconditional.
- Options: removed `rtx.lockFreeOptionReads`, `rtx.textureCategoryCache`, `rtx.enableGeometryHashMemoization`, `rtx.trackHashUsageOnlyWhenNeeded`, `rtx.cacheShaderBytecodeHash` (all were default on).
- Commits: f34cc3382.

### Tried and removed
Built, measured and deleted (strip rule: git history keeps them).
- Indirect S8 deferred first-bounce NEE shadow rays, `rtx.sharc.deferredNeeShadows`: scene A +0.48 ms, scene B +0.27 ms (f34cc3382).
- Indirect S7 SHaRC query probe-first, `rtx.sharc.queryProbeFirst`: indirect scene A +0.33 ms, scene B +0.54 ms (2d4d5d8b4, deleted in 1dcd70c78).
- SHaRC update as a compute dispatch, `rtx.sharc.updateCompute`: IndirectSharcUpdate +0.65 ms, then +0.08 ms with the deferred flush (2ce3960e3, deleted in d7291ce41).
- SHaRC `rtx.sharc.relaxEmissiveCutoff`: −0.08 / +0.04 ms, neutral; `rtx.sharc.updateRecordTarget` / `updateRecordTargetCount`: net scene A −0.17 ms with an unstable controller (0645f0113).
- Light sampling mode 2 (RTXDI with BVH candidates): +0.45 ms. A config that still sets `rtx.lightSampling.mode = 2` runs as RTXDI (3e0780fb1).
- Dominant-light fast path, `rtx.lightSampling.dominantLightFastPath` / `dominantLightThreshold` / `dominantLightProbe`: no gain, and its compiled-in cost was +5 % direct integrator, +14 % light BVH select (c26070df2).
- Direct S4/S5 trim and fixed-sampler slim variants, `rtx.integrateDirect.slimTrim` / `slimSampler`: no consistent gain (scene A −0.52 / 0.00 ms, scene B +0.36 ms in a noisy batch) (091251702, 3f372df52, 2dd0e83f1; deleted in e6dfcf95f).
- P3.7 per-triangle alpha opacity classes, `rtx.alphaBake.opacityClasses` and its budget options, `classAllMips`, `classPointInstancers`: +0.03 ms with OMM, +0.06 ms without (noise); the exact all-mips form +1.08 ms in scene B (281871663, 28df4250e; deleted in f34cc3382).
- `rtx.alphaBake.debugForceOpaque`, the alpha-test ceiling probe: measured the most alpha testing can cost, 5.6 ms with OMM / 8.1 ms without (f6b302f83; deleted in e6dfcf95f).
- D3D9 S5 camera-invariant VS hash, `rtx.d3d9Identity.vsStableHash` and its tuning options, with D3D9 v2 V3 built on it: recognized 0 shaders in a D3D9 test game; R6 supersedes it (42bc89d9a, 0d6bf22df; deleted in f34cc3382).
- `rtx.accel.youngInstancesOwnBlas` / `youngInstanceFrames`: no net gain in a D3D9 test game (71c5fcc5c; deleted in f34cc3382).
- No gain, deleted: `rtx.preserveMoveDrawState`, `rtx.poolVertexCaptureBuffers`, `rtx.trackerMaterialFallback`, `rtx.splitBlasBucketsByRecentCreation` / `recentInstanceFrames`, `rtx.geometryHashMemoInline`, `rtx.geometryHashMemoSelfCheckFrames` (f34cc3382).

## 2026-10-12

### NUMOS replaces the in-tree atmosphere, clouds and weather
The in-tree atmosphere, clouds, weather and precipitation are removed; the standalone NUMOS library (`submodules/numos`) renders the sky, clouds, aerial perspective and night sky through an adapter. Its settings are Remix options under `rtx.atmosphere.*`, and deprecated keys migrate once by layer. The particle system stays. Visible changes include the sun and moon disks routed per kind of ray, NUMOS's clouds and air in the upscalers' bias mask (less ghosting of fog in front of terrain), World Scale and an automatic ground level, and a dev menu in the old panel's layout.
- Options: added the `rtx.atmosphere.*` set from NUMOS (for example `worldScale`, `cloudMarchRate`, `nightGainStops`, `moon<N>.phase`), `rtx.skyProvider.argsProbe`, `rtx.skyProvider.worldChangeCount`; removed the old in-tree atmosphere options that NUMOS doesn't carry.
- Commits: 6c1537513, 896cc3fa2, 18d4b3136, 25b824de0, 6b8512461, 11966a64c, 931b6ecd7, 88b9143be, 00faffa1e, 6c3f933f6, 3c9751946, fa9940665, plus the NUMOS submodule bumps; merged in 6c3ee0314 and 1f6ba8dfb.
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md)

### Weather presets as files, bound to the game's weather
One preset system for every game: each preset is a `rtx-remix/weather/<name>.conf` file of `rtx.atmosphere.*` settings plus the game weather ids it stands for. Games report their weather through the Remix API's `SetConfigVariable`; this replaces the game-specific weather mapping. Sky > Weather has a preset editor.
- Options: added `rtx.weather.presetDirectory`, `preset`, `followGame` (default on), `transitionSeconds` (10), and the NoSave game inputs `gameWeather` (a comma list, most specific id first), `gameWeatherOutgoing`, `gameWeatherBlend`.
- Commits: ed9da15a7, be4635454, 439329e1d, 52ab0a00b (merged in 6c3ee0314).
- Docs: [RemixSkyAPI.md](RemixSkyAPI.md)

### Renderer-wide pre-exposure, on by default
Radiance is pre-exposed by a power-of-two factor that follows Remix's own exposure, so fp16 targets keep precision at night. Every radiance source is multiplied by it; meters, tonemappers and upscalers divide it out (DLSS-SR/RR through `InPreExposure`), and temporal histories are rescaled or reset on a step. RemixFX frame data gains `preExposure` and `preExposureHistoryRatio` in former padding.
- Options: added `rtx.preExposure.enable` (default on), `hysteresisStops` (1), `minLog2` (−16), `maxLog2` (20), `forceUnity` (debug).
- Commits: a18b4ef52, 77db1eba3, bce1d5aa7, fbd82037d, 75474dba7, 5dc5eae5b (merged in 6c3ee0314).

### Auto exposure: non-finite pixels, compensation curve, new defaults
One Inf pixel could pin the exposure at its floor for good; the meter now leaves non-finite pixels out, and the composite clamps its output to fp16 and drops NaN. An EV-dependent compensation curve lets a night sit a few stops under mid gray while the day is unchanged. A game's preset now sets the values validated in game.
- Options: added `rtx.autoExposure.halo.compensationNightStops` (0), `compensationNightEv`, `compensationDayEv`; defaults flipped `rtx.autoExposure.halo.meanFloorEv` −6 → −24, `compensationNightEv` / `compensationDayEv` −2 / 6 → 0 / 12 (inert while the curve's stops are 0).
- Commits: 69309fe5c, db148049b, e8d4c9544 (merged in 6c3ee0314).

### Host light calibration and photometer
One documented conversion from a game's light units to physical: game, API and converted lights are scaled by `2^lightsEv`, emissive surfaces by `2^(lightsEv + emissiveOffsetEv)`; the sky provider's own lights stay physical. The photometer reads luminance, illuminance and EV at the screen center (Sky > Setup > Diagnostics).
- Options: added `rtx.hostCalibration.lightsEv` (0), `rtx.hostCalibration.emissiveOffsetEv` (0), `rtx.photometer.enable` (off, not saved).
- Commits: 0ce60ca64, f70fe6d86 (merged in 6c3ee0314).

### Dedicated sun sample whenever a sky provider lights the scene
Inside the light BVH a moon competing with lamps got only the 5 % distant floor and moonlit geometry boiled. The dedicated distant-light sample is now used whenever NUMOS rendered, even with `rtx.lightSampling.bvhDedicatedSunSample` off.
- Options: added `rtx.lightSampling.bvhDedicatedSunSampleWithSkyProvider` (default on).
- Commits: 18dfd3cdc (merged in 6c3ee0314).

### Persistent pipeline cache
The runtime's `VkPipelineCache` is saved next to the DXVK state cache and loaded at start, so Remix pipelines no longer compile again each launch when the driver's shared disk cache is full. A file from another driver, device or runtime build is discarded. Slow pipeline creations are logged by name, and the "Compiling shaders" HUD counts only real compiles.
- Options: added `rtx.pipelineCache.persist` (default on), `rtx.pipelineCache.maxSizeMB` (2048). Neither has an ImGui control yet.
- Commits: f8299458d, e6075c502, e0930d8b9 (merged in 6c3ee0314).

### Core material record (Phase 4)
A 64 B per-surface core material record and a 64 B side table for subsurface / POM / thin-film / tangent data are built next to the old 256 B record, with class bits in the frame feature mask. CPU and GPU self-checks compare both records; a census logs the material mix. Texture ops have their own tail bit (D7). The core and legacy records are on in a game's `rtx.conf`; code defaults stay off until the P5 flip.
- Options: added `rtx.coreMaterial.build`, `rtx.coreMaterial.selfCheck`, `rtx.coreMaterial.gpuCheck`, `rtx.coreMaterial.census` (all default off).
- Measured: 0 record mismatches in the scene A and scene B replays.
- Commits: 8bd42407e, f5d2fb15d, 9df317635, 4681c64a1.

### Legacy surface record and D3D9 MaterialTranslator
An 80 B legacy surface record holds the fixed-function state (texture transforms, texgen, spritesheet, clip plane, texture-stage ops), allocated only for surfaces that have it, with a `LegacySurface` Slang module. The D3D9 v2 handover can derive material, alpha state and legacy state through the frontend's `MaterialTranslator`; hashes and mod keys are unchanged.
- Options: added `rtx.coreMaterial.legacyRecord`, `rtx.d3d9v2.materialTranslator` (both default off).
- Measured: `[MaterialTranslator] parity` 0 mismatches in a D3D9 test game (2026-10-13).
- Commits: 9df317635, c92031de5.

### Direct lighting Lean reads the core material record
New direct-integrator variants read only the core record (or the legacy record) for NEE cutout candidates instead of the full surface material. The D6 decision (inverted blend in core) is still open.
- Options: added `rtx.integrateDirect.coreMaterial` (default off; on in a game's `rtx.conf`).
- Measured: DirectIntegrationLightBVH scene A −0.32 ms, scene B −0.40 ms; images 55.4 / 52.5 dB.
- Commits: d8f0d730b.

### Frame feature mask (Phase 5 F0)
One per-frame feature mask, computed after the constant-buffer update, drives the G-buffer, direct and indirect slim selectors instead of scene-manager flags and live options. Optional live material counts replace the sticky "ever created" flags; a validate mode forces the Full kernels and reports any feature a slim level would have missed.
- Options: added `rtx.frameFeatures.liveMaterialCounts`, `rtx.frameFeatures.validate` (both default off).
- Commits: 8bd42407e, a25de181b.

### Variant tables and fallback while compiling (Phase 5 F1)
One static table per pass lists its slim variants, slimmest first, and the first matching entry is bound; the old selectors run alongside as a check. Startup prewarms the table entries of the configured key. A compute pass can bind the next matching variant while the chosen one still compiles.
- Options: added `rtx.shader.variantTables`, `rtx.shader.slimFallbackWhileCompiling` (both default off).
- Commits: 3d86aa384.

### Register report as a build check (Phase 5 F2)
`tools/regprobe` reports registers, spills and occupancy per shader variant against a baseline and fails on a lost occupancy tier; `scripts/build.ps1 -RegCheck` runs it. `--amd` adds an offline RDNA2/3/4 report through RGA.
- Commits: 3382c9866, 84e9aaa7d.

### Software opacity micromaps (parked)
Emulated OMMs for GPUs without `VK_EXT_opacity_micromap`: OMM arrays are baked as before and packed into a bindless store; visibility rays and the resolve loops look up micro-triangle states in the shader. Kept default off for an AMD/Intel test; on NVIDIA it loses (see 2026-10-13).
- Options: added `rtx.alphaBake.censusMicroStates`, `softwareOmm` (0 off / 1 without the extension / 2 force), `softwareOmmSimulateNoExtension`, `softwareOmmVisibility`, `softwareOmmCounters`, `softwareOmmSelfTest`, `softwareOmmResolveSkip` (all default off).
- Measured: 78-84 % of mixed-triangle micro-triangles resolvable (S0); the visibility lookup is image-exact and resolves 61-69 % of hits (S2); resolve skip 57.1 / 52.6 dB against hardware OMM (S3a).
- Commits: c9baa39fc, e52146d94, 48f244119, 42fff172c.

### DXVK_FILTER_DEVICE_NAME can select an integrated GPU
The adapter list dropped every integrated GPU when a discrete GPU was present, so a device-name filter could never pick one. With the variable unset nothing changes.
- Commits: 5fc8560e4.

## 2026-10-10

### D3D9 frontend facade and src/frontends/
Every committed D3D9 draw reaches the render thread through `frontends::d3d9::D3D9Frontend`; frontend code lives under `src/frontends/`, and a configure-time check stops any backend file from including it. No behavior change.
- Options: added meson option `frontend_d3d9_v2` (default true).
- Commits: a3d27a1a1.

### D3D9 v2: stable D3D9 objects owned by the scene (V1, V2)
D3D9 resources get never-reused ids and version counters, and each draw is described by an input record. An object drawn unchanged for a few frames is handed to the scene's direct lane once; its unchanged draws are then not queued at all, and a move becomes one transform update. Validated for correctness in a D3D9 test game on 2026-10-13 (identical image, clean level change), but no CPU gain there: nearly every prop in that game is a mesh replacement, which V2 doesn't hand over (V4 does).
- Options: added `rtx.d3d9v2.log`, `rtx.d3d9v2.direct`, `rtx.d3d9v2.handoverFrames` (8) (`direct` default off; needs `rtx.scene.directRetained`).
- Commits: 6df391956, 70e765094.

## 2026-10-06

### D3D9 camera cut as an event (default off)
With the option, a D3D9 camera cut resets temporal history but no longer clears the scene; objects last drawn before the cut are still collected, so a level change frees the old level. It becomes the default at the D3D9 v2 switch.
- Options: added `rtx.scene.d3d9CutAsEvent` (default off).
- Commits: 380aff915.

### D3D9 identity diagnostics
`[D3d9Identity]` counters classify why D3D9 instances fail to re-match across frames, with a category breakdown of new instances. An identity trace records every draw-call tracker lookup, and `remix_replay --identity-trace` replays it offline (fork export `remixapi_fork_ReplayIdentityTrace`).
- Options: added `rtx.d3d9Identity.log` (off), `rtx.d3d9Identity.logTopN` (8), `rtx.d3d9Identity.traceFrames` (0).
- Commits: 31131d5dc, 5aaebe2fb, 4408886d5.

## 2026-10-05

### SHaRC update deferred flush
The SHaRC update keeps only its open vertex in registers and writes each vertex to a per-tile buffer; a small flush kernel then runs the old deposit logic. Same arithmetic in the same order.
- Options: added `rtx.sharc.deferredFlush` (default off; on in a game's `rtx.conf`). It is a precondition of the SER update; a re-measure after the SHaRC upstream port is owed.
- Measured: scene A −0.12 ms; image 53.9 dB.
- Commits: aafbcfe5b.

### G-buffer slim variants
RayQuery G-buffer kernels without the POM, thin-film, portal and subsurface code the frame can't use, including the stochastic-alpha PSR prepare set an API host runs. The `[GBuffer]` log line names why a frame stays Full.
- Options: added `rtx.gbuffer.slimVariants` (default off; on in a game's `rtx.conf`).
- Measured: GBufferPrimaryRays −0.19 ms (scene A, stochastic-alpha slim); Lean engaged, image 55.0 dB.
- Commits: 6bf64034d, 4b702e7d4, 80d10ade0.

### Compacted PSR dispatch
PSR Prepare appends the pixels that need reflection or transmission to two lists, and the PSR passes dispatch indirectly over them instead of one thread per pixel. Same image per pixel.
- Options: added `rtx.gbuffer.compactPsr` (default off; on in a game's `rtx.conf`).
- Measured: scene A −0.46 ms (ReflectionPSR 0.67 → 0.40, TransmissionPSR 0.35 → 0.16), scene B −0.11 ms; images 53.9 / 52.2 dB.
- Commits: 09bf2d4ce, ddfe16e6a.

### G-buffer write diet (no gain, stays off)
Fewer G-buffer memory operations: one atmosphere-foreground store per pixel, DLSS-RR depth and motion reused from the primary output, and unordered queries skipped while the unordered TLAS is empty.
- Options: added `rtx.gbuffer.writeDiet` (default off; Phase 6 deletes it).
- Measured: scene A +0.07 ms, no gain; image 55.0 dB.
- Commits: bfe98f92d.

### Atmosphere fixes restored
Three 2026-09-27 atmosphere fixes missing from the overhaul line were cherry-picked: the AtmosphereForeground binding was never in the G-buffer or composite slot lists, so its writes were lost; PSR surfaces (water, glass) now get the full aerial-perspective in-scatter; front clouds and per-path haze on PSR pixels. They changed the image. The in-tree atmosphere was later replaced by NUMOS (2026-10-12).
- Commits: b5b6614d0, d2d6b4e3b, 88cc4f99b.

## 2026-10-04

### Deterministic static BLAS clusters
Partial merged-BLAS rebuilds fragmented the merged scene over a session (API-host replay: 968 merged BLASes against 158 after a full rebuild). With static clusters, a world cell's merged buckets are always rebuilt together, so their membership depends only on the cell's members; young and volatile instances get their own buckets and fold in later. `autoCellSize` derives the cell size from `rtx.sceneScale` (58.5 m) when none is set.
- Options: added `rtx.accel.staticClusters` (default off; on in a game's `rtx.conf`, the code default flips at P5), `rtx.accel.clusterYoungFrames` (30), `rtx.accel.clusterFoldsPerFrame` (2), `rtx.accel.autoCellSize` (default off).
- Measured: in game, scene A 3-4 ms faster (22.4 ms frame). Replay −1.4 to −1.77 ms against adjacent off runs.
- Commits: 4a1065ddf, 450ef8cae.

### Static clusters: OMM users merged into their cell
Drops the per-cell split between OMM and non-OMM buckets while keeping OMM rebinds partial. Buckets whose members stay volatile no longer fold.
- Options: added `rtx.accel.clusterMergeOmm` (default off; on in a game's `rtx.conf`).
- Measured: −1.49 ms (IndirectIntegration −0.38, GBuffer −0.35, FogVisibility −0.32, DirectIntegration −0.24); merged BLASes 158 vs 204.
- Commits: 2c36b19ef, 2fc2a2967.

### Static clusters: fast-trace builds for settled buckets
A cluster bucket that is neither young nor volatile is built with PREFER_FAST_TRACE and without ALLOW_UPDATE.
- Options: added `rtx.accel.staticClusterQuality` (default off; on in a game's `rtx.conf`).
- Measured: −0.34 ms.
- Commits: 6bf7ff656.

### TLAS fast trace, partial instance upload, mover back-off
TLAS builds can prefer fast trace; the TLAS instance buffer can upload only changed records; a geometry that keeps moving after rejoining its merged bucket stays on its own BLAS for longer each time.
- Options: added `rtx.accel.tlasFastTrace`, `rtx.accel.partialInstanceUpload`, `rtx.accel.moverBackoff` (all default off; fast trace and back-off on in a game's `rtx.conf`), `rtx.alphaBake.census` (diagnostic).
- Measured: fast trace −0.29 ms; partial upload +0.06 ms (neutral, not recommended); back-off (testhost) merged rebuilds while moving ~78 → 0 per 30 frames.
- Commits: f2fbd3602.

### Compact micromaps
Uniformly opaque or transparent triangles of a baked OMM array get special indices, the micromap is built from the mixed triangles only, and the unused OMM budget is released (66 % of OMM triangles in an API-host replay are uniform).
- Options: added `rtx.alphaBake.compactMicromaps` (default off; on in a game's `rtx.conf`).
- Measured: −0.31 ms (two full-run pairs); OMMs bound +40 %.
- Commits: d1018211e, 2fc2a2967.

### Origin shifts translate merged BLASes (default off, open)
With `rtx.scene.originShiftEvent`, an origin shift moves clean merged buckets through a TLAS translation instead of rebuilding them.
- Options: added `rtx.accel.originTranslation` (default off). Open: a 39 dB image mismatch on the testhost, not explained.
- Measured (testhost): 1 bucket rebuilt at the shift instead of 42 plus 13 refits.
- Commits: da06f1e34, 2bc71592a.

### Merged BLAS compaction ratio (superseded)
Rebuilds every merged bucket when partial rebuilds have grown the bucket count past a ratio. Superseded by static clusters; Phase 6 deletes it.
- Options: added `rtx.mergedBucketCompactionRatio` (default 0 = off).
- Measured (replay, separate runs): ratio 1.5 −1.24 ms; ratio 1.1 with `directRetained` −2.23 ms, with compaction frames up to 5-6 ms of CPU.
- Commits: da23cc564.

### SHaRC indirect slim variants and pipeline prewarm
SHaRC update and query variants without the POM, RIS and translucent-visibility code the frame can't use. The SHaRC pipelines are now prewarmed, which removes the hitch the first time SHaRC runs.
- Options: added `rtx.integrateIndirect.slimVariants` (default off; on in a game's `rtx.conf`).
- Measured: −0.32 ms (IndirectIntegration −0.29, SharcUpdate −0.09); image 55.5 dB.
- Commits: 5067cbd5f.

### Indirect assembly and non-SHaRC slim variants
Slim variants for the indirect assembly pass (all modes) and for the TraceRay integrator in plain, NRC and ReSTIR GI modes, plus a POM-kept slim level for games that use POM.
- Options: added `rtx.integrateIndirect.slimAssembly`, `rtx.integrateIndirect.slimNonSharc`, `rtx.integrateIndirect.slimKeepPom` (all default off; `slimAssembly` on in a game's `rtx.conf`).
- Measured: slimAssembly −0.20 ms, image 55.3 dB; slimNonSharc in NRC mode −0.29 ms (at least −0.14 after drift), image 54.6 dB.
- Commits: 89274a507, 3189b2462.

### Present-wait pre-gate split
With present-wait pacing on, the frame-start ray tracing work (scene prep and TLAS, optionally up to the G-buffer) is submitted ahead and runs in the present-wait idle gap. A guard skips the split on frames with many BLAS builds.
- Options: added `rtx.present.presentWaitPreGateFlush` (0 off, 1-4 stages), `presentWaitPreGateMaxBlasBuilds` (16), `presentWaitPreGateMaxOmmKTris` (0).
- Measured (in game, scene A): pacing on 21.4 ms → gap fill 2 20.6 ms, no judder.
- Commits: 86919fa58, 067c0d1c4.

### Scene interface: skinned retained instances direct
Skinned retained instances leave the legacy lane: their geometry is owned per entry and a new pose updates it in place. GPU-instanced (point instancer) entries were moved direct and then back to the legacy lane, because there they bound fewer OMMs.
- Commits: 4f2e1a158, 5f9a76910, ddd56d82c.

### Scene interface: decals and unordered retained instances direct
Decal, emissive-blend and blended-particle retained instances stay on the direct lane, with a stable decal draw order from the scene.
- Options: added `rtx.scene.directUnordered` (default off).
- Commits: c15cdf3fb.

### Scene interface: DrawInstance transient lane
Per-frame `DrawInstance` draws become scene-owned instances matched frame to frame; unchanged ones are kept, moves relocate, new poses update in place. View-model draws move in place instead of rebuilding.
- Options: added `rtx.scene.directTransient` (default off; not yet run in game).
- Measured (replay): CPU −0.7 ms in moving frames; image 55.6 dB; view-model rebuilds 20-34 → 2-3 per frame.
- Commits: ca766cfec, bfe99f825.

### Scene interface: per-frame services and USD replacements on the direct lane
Retained instances that needed the legacy lane only for per-frame work (light conversion, particle emitters, non-main cameras, player model, portals) stay direct and get that work from the scene each frame. USD mesh replacements of retained instances become scene-owned child instances (testhost only so far).
- Options: added `rtx.scene.directServices` (default off).
- Commits: 93449f3a4, 17a11fc9e, 1119c66f7, 38213581d.

### Scene interface: explicit lights, changed-only light upload
An update of an API light always takes effect in place (no static-light sleep), and once the light layout is stable only changed light slots are uploaded. Game-agnostic: this also acts on D3D9 games.
- Options: added `rtx.scene.explicitLights` (default off).
- Measured (replay): image 52 dB; light slots uploaded per held frame 225 → 0. Testhost, 10 light updates: 217 vs 1003 slots per frame.
- Commits: 21793b383, 38213581d, 1ed83e334.

### Scene interface: selective mod changes and asset keys (Remix API)
For API hosts, a mod reload no longer clears the scene: only entries whose mesh or material the change touched rebuild. Hosts can attach stable asset keys with legacy aliases to meshes and materials; mod lookups and captures use the key.
- Remix API: `remixapi_AssetKeyEXT` (key, aliases, asset name), chained on `remixapi_MeshInfo` or `remixapi_MaterialInfo`.
- Options: added `rtx.scene.selectiveModChanges`, `rtx.scene.assetKeys` (both default off).
- Measured (replay): image 55.6 dB.
- Commits: 0b31bedd5, 38213581d.

## 2026-10-03

### Scene interface and the direct lane for API retained instances (Phase 1)
A scene interface (`rtx_scene_interface.h`) and `RetainedScene`: host retained instances that need no per-frame work are built once and kept, with no replacement instance, draw-call cache or per-frame replay; everything else stays on the first implementation as the legacy lane under the same handles. Retained commands can travel through a lock-free queue, and categories of direct instances can re-resolve on option changes (live texture tagging). Replay-verified, not yet run in game.
- Options: added `rtx.scene.directRetained`, `rtx.scene.commandQueue`, `rtx.scene.resolveCategoriesOnOptionChange` (all default off), `rtx.scene.selfCheckFrames` (0).
- Measured (P5 gate R3, 2026-10-14): `directRetained` scene A −1.51 ms; scene B GPU within noise, CS thread CPU 10.1 → 7.7 ms/frame. Images vs off (separate runs): scene A 53.9 dB, scene B 47.0 dB; the scene B gap is mostly which cutouts hold an OMM at the screenshot frame.
- Commits: 3a0e952ae, 2a845e6e3, 1797e127f, f85bcc229, 5a9bfd9be, 5f9a76910.

### Camera frame events, no implicit clears, origin-shift event (Remix API)
Hosts can mark a camera cut, history invalidation or origin shift on the main camera's `SetupCamera`; a cut resets temporal history and never clears the scene. API hosts can turn off the implicit scene clears on detected cuts and invalid-camera frames, and an origin shift moves direct instances without demoting them to their own BLAS.
- Remix API: `remixapi_CameraInfoFrameEventsEXT` (sType 0x4E560001, the first of a fork range).
- Options: added `rtx.scene.noImplicitClears`, `rtx.scene.originShiftEvent` (both default off).
- Commits: e3e70114e.

### API recorder and replay harness (Phase 0)
Every `remixapi_*` call of an API host can be recorded with its payloads and replayed by `tools/remix_replay` without the game; `bench.py` reports per-pass GPU and CPU time and a PSNR check against a baseline. Later additions: scene markers, `--set-at` and `--set-hold` for in-run A/Bs.
- Remix API: `remixapi_TextureInfoHostImportEXT` lets `CreateTexture` carry an import's encoding and VkFormat; its REPLACE flag swaps a live texture's image in place.
- Options: added `rtx.apiRecord.enable`, `rtx.apiRecord.directory`, `rtx.apiRecord.markerHotkey` (Ctrl+Shift+M; no ImGui control yet), `rtx.apiRecord.autoMarkerFrames`.
- Commits: 2f2a32165, f8eb40b09, 1066c5580, 605b045b8, fda639670, a56ded6da.

### Direct lighting slim variants
Direct-integrator variants compile out diffusion-profile SSS (about 80 % of the kernel's machine code) and, at the Lean level, translucent and thin-opaque handling of the NEE visibility ray; the host picks the level per frame.
- Options: added `rtx.integrateDirect.slimVariants` (default off; on in a game's `rtx.conf`).
- Measured: about −1 ms, 255 → 128 registers, identical image.
- Commits: bc64b8aa1.

### Fast-trace static merged BLAS (awaiting A/B)
Non-volatile merged BLAS buckets can be built with PREFER_FAST_TRACE instead of fast build.
- Options: added `rtx.preferFastTraceForStaticMergedBlas` (default off; not yet measured).
- Commits: f624d7191.

### Performance readouts
A live TLAS / trace-stage readout in the dev menu (Phase 0: settled per-mesh vs clustered static BLAS, clustered won by 2-3 ms), per-pipeline driver shader statistics in the log, and the six SHaRC debug views (580-585) in the debug view list.
- Options: added `rtx.profile.liveTraceReadout`, `rtx.debug.logPipelineStats` (both default off).
- Measured (scene B, in game): merged clusters 23.58 ms GPU vs per-mesh BLAS 26.5 ms.
- Commits: 9c4cd282f, 279b9fce2, 39037857f.

### Upstream fixes taken
Cherry-picked from upstream dxvk-remix: reduced VRAM for unused RTXDI, frame-generation and PSR resources; eyes in virtual instances; the camera no longer turns when swapping Remix menus; a volumetric scale for the fallback light. The light BVH select pass now binds the RTXDI reservoir through `AliasedBuffer` and skips the temporal position binding when it is unallocated, which crashed an API host on the first ray-traced frame.
- Options: added `rtx.fallbackLightVolumetricRadianceScale` (default 1.0).
- Measured (upstream, 4K DLSS Auto): frame generation off −22 MB; SR 0.2 −38 MB textures, −85 MB buffers.
- Commits: 0b2886492, 697b56c25, 78a832ca1, 8526d7618, ccace60d0, 4dacdccbf.
- Docs: [upstream-sync.md](upstream-sync.md)
