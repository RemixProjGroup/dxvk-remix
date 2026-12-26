# Setting up a game with world-space capture

World-space capture lets Remix ray trace D3D9 games that draw with their own vertex shaders. The game's shaders run as they always did. Remix keeps the positions they work out, in world space, and builds the ray traced scene from them.

This page takes a game from nothing to a correct and fast picture, in the order that worked for us: first everything in its place, then materials, sky, light, effects and interface, then speed, then new models. Every step ends with a check. Do not go on while a check fails. You cannot judge lights while materials are wrong, and you cannot measure speed while half of the scene is missing.

Two pages go with this one: [WorldSpaceShaderCapture.md](WorldSpaceShaderCapture.md) explains how each part works, and [RtxOptions.md](../RtxOptions.md) lists every option.

**Names on this page.** A short name in a table is a capture option: `enable` stands for `rtx.worldSpaceCapture.enable`. All other options are written in full. Options go into the game's `rtx.conf`, one `name = value` per line. In the developer menu (Alt+X) the capture options are in **Game Setup → Step 2: Parameter Tuning → Shader Support (Experimental)**. A change in the menu acts at once, except where this page says **restart**.

## Does your game suit capture?

| Your game | What to use |
|---|---|
| D3D9, draws its world without vertex shaders | Plain Remix. You do not need this page. |
| D3D9, draws its world with vertex shaders. With plain Remix the world is missing, lies in the wrong place or moves with the camera, while menus look right. | World-space capture. |
| D3D9 with software or mixed vertex processing | Not captured. The log says so once: `[WorldSpaceCapture] The device uses software or mixed vertex processing ...`. |
| D3D10 or newer, OpenGL | Not this path. |

Capture finds constants and textures by the **names** in each shader's constant table. Most games of this age ship them. If yours does not, matrices are still found by their values, but every option that takes a name finds nothing.

### Do you need a world-space capture proxy?

A **world-space capture proxy** is a small `d3d9.dll` of your own that sits between the game and Remix. It is not the FFP proxy. An FFP proxy replaces the game's shaders with fixed-function draws. A world-space capture proxy leaves the shaders on and only helps where Remix cannot know something.

Start without one. Write one when a step below shows that you need it:

| What is wrong | What the proxy does |
|---|---|
| The shaders have no names | Gives each shader its constant table back |
| The world shakes, or moves with the player: the engine draws everything relative to the camera | Adds the camera's world position to the view transform it hands to Remix |
| Only a few of the room's lamps give light, or none | Reads the engine's own list of lamps and sets the lit ones as D3D9 lights |
| Daylight falls into closed rooms: the game does not draw what is behind you | Makes the engine draw the whole room |
| The game spends time on its own shadows and reflections, or its HDR pass changes the picture | Switches them off in the engine's settings |
| Sun, weather or "this is a room" are not in any shader | Sends them through the Remix API |

[WorldSpaceCaptureProxyGuide.md](WorldSpaceCaptureProxyGuide.md) shows how, and [`examples/world_space_capture_proxy`](../examples/world_space_capture_proxy/README.md) is a proxy you can build and extend.

## Start the game

**Files.** Install Remix Plus as for any other game (see [Install](../wiki/players/install.md)). With a proxy, rename Remix's `d3d9.dll` beside the game's `.exe` to `d3d9_remix.dll` and put the proxy there as `d3d9.dll`. Leave the `d3d9.dll` inside the `.trex` folder alone.

**A first `rtx.conf`:**

```
rtx.worldSpaceCapture.enable = True
rtx.worldSpaceCapture.autoDetect = True

# True when the game's Z axis points up, False when Y does.
rtx.zUp = True

# Writes shader-status.txt into the log folder: "compiling N" or "ready".
rtx.automation.writeShaderStatus = True
```

`enable` needs a **restart**, because it changes how the game's vertex shaders are compiled.

**Then** load a save game, stand in a 3D scene and wait until `rtx-remix/logs/shader-status.txt` says `ready`. While shaders compile you may see the game's own drawing and take it for the ray traced one.

**Read `rtx-remix/logs/remix-dxvk.log`:**

| Line | Meaning |
|---|---|
| `[WorldSpaceCapture] vertex shader <hash>: ... -> world space` | This shader's draws are captured. |
| `[WorldSpaceCapture] vertex shader <hash>: ... -> not ray traced (no named camera constant)` | No name tells where its camera is. A few such shaders are normal (sky, interface, screen effects). If most of them say this, go to step 1. |
| `[AutoCamera] view ... projection ...` or `[AutoCamera] combined view and projection ...` | The camera was found, with the names of its constants. |
| `[AutoCamera] no view and projection matrix found yet` | Still looking. Menus and loading screens do not count. If it repeats in the 3D scene, use another way from step 1. |
| No `[WorldSpaceCapture]` line at all | The game does not read this `rtx.conf`, Remix is not loaded, or the game uses no vertex shaders. |

## Take pictures of the original first

Before you change anything, take pictures of the game as it was made: without Remix, without the proxy, at its best settings. Turning ray tracing off in the menu is not the same, since the proxy and your settings may already have switched off shadows, reflections or HDR.

Take about ten places and note the save game, the hour and the weather: a room with lamps, a room with windows, a street at noon, the same street at night, a wide view, water, trees, a person close up, fire or smoke, a menu. Everything later is judged against these.

## Step 1: geometry and camera

**Goal:** every object is in the ray traced scene, and nothing moves when only the camera moves.

There are three ways to tell Remix where the camera is. Take the first one that passes the check.

**A. Let Remix find it.** `autoDetect = True` finds the camera constants by their values, never by their names. It searches again at every start until you keep the result: turn on `saveDiscoveredBindings` before the search, or copy the names from the `[AutoCamera]` lines into `rtx.conf`. Saving writes the whole `rtx.conf`, with every change you made in the menu.

**B. Name it.** When the search picks the wrong constants, switch it off and write the names from the `vertex shader` log lines (the names here are examples):

```
rtx.worldSpaceCapture.autoDetect = False
rtx.worldSpaceCapture.autoDetectMaterials = True
rtx.worldSpaceCapture.worldToViewConstant = g_mView
rtx.worldSpaceCapture.viewToProjectionConstant = g_mProj
rtx.worldSpaceCapture.cameraConstants = g_mView, g_mProj
```

One combined camera constant goes into `worldToProjectionConstant` and `cameraConstants`. A combined matrix that every object sets for itself (object to screen) goes into `sharedCameraConstants`. `autoDetectMaterials` keeps the material analysis that `autoDetect` would bring (**restart**).

**C. Take it from the game's transforms.** Many engines still hand their camera to D3D9 with `SetTransform`, although no shader reads it, or a proxy can do it for them. Then no names are needed at all, and shader mods work too:

```
rtx.worldSpaceCapture.autoDetect = False
rtx.worldSpaceCapture.autoDetectMaterials = True
rtx.worldSpaceCapture.fixedFunctionCamera = True
rtx.worldSpaceCapture.relativeClipMatrices = True
```

`fixedFunctionCamera` takes the view and projection the game has set at each draw. `relativeClipMatrices` places every draw that has a matrix equal to that camera times an object's place, whatever the shader calls it. If a shader also names its camera, the log says once whether the two agree: `[WorldSpaceCapture] fixed-function camera matches ...` or `... DIFFERS from ...`. With `DIFFERS` the game's transforms are not its scene camera, and this way needs a proxy that sets the right ones.

**Check it:**

- Set `reportIntervalFrames = 300` and walk. `[CaptureReport]` counts the draws that `stayed raster` and gives the cause per shader. Only sky, interface and screen effects should be left.
- Turn on the debug view **Geometry Hash** (Rendering tab → **Debug**). Every object has a colour. The colours of still objects must not change while you turn and walk.
- Set `rtx.depthCheck.enable = True`. `[DepthCheck] ... % disagree` compares the depth of the ray traced picture with the game's own. A median ratio far from 1 means a wrong camera. How to read it: [DepthSelfCheck.md](DepthSelfCheck.md).
- Turn around once, fast. Nothing may lag, swim or slide.

**If it fails:**

| You see | Cause and change |
|---|---|
| Everything shakes or slides with the player, or the colours of **Geometry Hash** flash while you walk | The engine subtracts the camera's position before it draws, so Remix gets a camera that never moves. The proxy has to add the position to the view transform. |
| Some objects lag behind while you turn | Their shaders have no camera of their own and take an older one. Use way C. |
| Trees, fences or people are missing, `no matrix fits` in the report | Turn on `relativeClipMatrices` (**restart** if `autoDetect` is on). If it is on already, the draw has another field of view (hands and weapon, step 10) or comes from a mod. |
| A few draws of a mod stay missing | `unprojectedCapture = 1` places draws that no other rule could place, from their position on the screen. It is a fallback: it cannot see vertices that a shader hides. |
| A second, shifted copy of the room | The game draws a mirror or portal view. Turn on `skipWindowViews`. |

## Step 2: textures and materials

**Goal:** each surface shows its own colour, without the game's light in it. Judge it in the debug view **Diffuse Albedo**, not in the finished picture.

```
rtx.materialProbe.enable = True
rtx.worldSpaceCapture.textureRolesFromShader = True
rtx.worldSpaceCapture.recoverLitMaterials = True
rtx.worldSpaceCapture.vertexColorFromShader = True
rtx.worldSpaceCapture.vertexFades = True
rtx.worldSpaceCapture.opacityFromShader = True
rtx.worldSpaceCapture.normalMapsFollowShader = True
rtx.worldSpaceCapture.meshNormals = True
rtx.worldSpaceCapture.skipRepeatPasses = True
rtx.worldSpaceCapture.autoCategories = True
```

| Option | What it does | You see that it works |
|---|---|---|
| `rtx.materialProbe.enable` | Finds the colour texture by measuring each pair of shaders (next section) | White, grey or striped surfaces get their texture |
| `textureRolesFromShader` | Reads the colour texture from the shader where that is certain | The right texture from the first frame |
| `recoverLitMaterials` | Takes the paint out of shaders that mix paint and light | **Diffuse Albedo** has no shadows and no bright spots from the game's lamps |
| `vertexColorFromShader` | Uses vertex colours only where the game multiplies the surface by them | Painted ground and dust have their tint |
| `vertexFades` | Uses the fade a vertex shader works out | Light beams have soft edges |
| `opacityFromShader` | Uses the opacity a shader constant gives | Dust and smoke are thin, not solid clouds |
| `normalMapsFollowShader` | Works out which way each shader's normal maps point, and leaves out what it cannot prove | Bricks look raised with the light from the left and from the right |
| `meshNormals` (**restart**) | Uses the game's own normals. Without it they are generated (`smoothNormals`, on by default) | Faces and round objects are smooth, box edges stay sharp |
| `skipRepeatPasses` | Traces only the first pass of a mesh that the game draws several times to add lamps or fog | No flicker on lit walls, no doubled surfaces |
| `autoCategories` | Sorts particles, decals, sky and interface by how they are drawn | You need no texture lists for them |

- Leave `captureVertexColor` off if the ground turns red, green and blue: the game keeps its texture weights in the vertex colours.
- `secondTextureTint` helps where a surface has the right pattern in the wrong colour, such as grey roof tiles or skin.
- If a normal map or a gloss map is still wrong, name the samplers yourself: `normalSamplers`, `glossSamplers`. `logPairTextures = True` logs the names and says which texture reaches the colour.
- Very dark ground that looks grey is mirroring the sky. `rtx.opaqueMaterial.fullReflectivityAlbedo = 0.06` weakens that for very dark paint.
- Do not start from texture lists made for another Remix version of the game. They often name single textures and send the ground down an old path.

### Find colour textures by measuring them

Many shaders bind a light map, a mask or a detail texture first, and their code does not say plainly which texture is the colour. The material probe draws a few of their draws again into a small hidden target, with one texture forced at a time, and stores which one is the surface colour. How it works: [ShaderMaterialProbe.md](ShaderMaterialProbe.md).

1. Leave `albedoSamplers` and `materialColorConstants` empty. Named samplers win over the measurement.
2. Set `rtx.materialProbe.enable = True`, and `rtx.materialProbe.logCensus = True` while you test.
3. Walk through the scene. Each new pair of shaders has its answer within a few frames.
4. Read `[ShaderMaterialProbe] census` in the log. It counts the kinds of answers and lists the pairs where the measurement and the shader analysis disagree. Please report those with the line.
5. `textureRolesFromShader` skips the measurement where the shader itself proves the colour texture. How it works: [ShaderTextureRoles.md](ShaderTextureRoles.md).

The answers are kept until the game closes. Turn `logCensus` off for play.

### Ground made of several textures

Games paint their ground by mixing textures, in one shader or in several passes over each other. A plain capture shows only one of them. There are two ways:

- **Mix at every ray hit.** `shaderLayers = True` (**restart** when you turn it on in the menu). It is sharp at any distance. For ground that keeps its weights in the vertices, add `layersFromVertexWeights = True`. The other kinds of ground need `autoDetect = True`. In our measurements outdoors it cost 1 to 4 percent of the frame. Check it with the debug view **Shader Layers: Layer Count**. How it works: [ShaderLayers.md](ShaderLayers.md).
- **Bake it into a texture around the camera.** `rtx.materialProbe.bakeGround = True`, with `rtx.terrainBaker.enableBaking` on (the default). It works for more kinds of ground, but the ground is softer. Add `rtx.materialProbe.groundVertexWeights = True` for weights in the vertices. `rtx.materialProbe.groundFromShaderLayers = True` and `rtx.materialProbe.groundBeforeAnswer = True` show the ground before it was measured. The `[TerrainBaker] ground` lines say what bakes.

You can turn on both. Ground that the first way understands then leaves the bake.

If the ground shows straight borders between tiles, one of its textures is missing from the mix. If two surfaces in the same plane flicker, turn on `orderCoplanarSurfaces`.

## Step 3: cutouts

**Goal:** leaves, fences and window holes are cut where the game cuts them.

| Option | What it does | You see that it works |
|---|---|---|
| `opacitySamplers = <name>` (**restart**) | Names the mask a game cuts walls with, for example `CutoutMap` | Windows and doors are open. The log lists shaders whose cut could not be read. |
| `rtx.solidBlendedCutouts = True` | Traces plants and signs as solid where the game also blends their edges | Dense trees are no longer dark, and views with many trees are faster |
| `skipSoftEdgePasses = True` | Leaves out the second pass that softens cut edges | Tree cards do not flash |
| `solidFadingObjects = True` | Cuts fading objects away instead of making them see-through | Trees close to the camera are no dark smears at night |
| `rtx.cutoutTransmission = 1` | Lets light through thin leaves | A tree with the sun behind it is bright green, not black |

The debug view **Cutout Diagnosis** shows what became of each cut surface. How it works: [OpacityCutout.md](OpacityCutout.md).

## Step 4: sky

Decide which sky you want:

- **The game's own sky:** `rtx.skyMode = 0`. The game's dome, clouds, sun and moon go into the ray traced picture and light it. If it looks pale, turn on `rtx.skyGammaEncoded`.
- **A new sky:** `rtx.skyMode = 1` turns on the physical sky with sun, moon and clouds. If the game sends its sun direction to its shaders, name the constant in `rtx.gameSky.sunDirectionConstant` and turn on `rtx.gameSky.enable`. The log then says `[GameSky] The sky's sun follows the game's own sun`. If no shader has it, a proxy or plugin can send it ([RemixSkyAPI.md](../docs/RemixSkyAPI.md)).

Then keep the game's dome out of the scene:

| Option | What it does | You see that it works |
|---|---|---|
| `autoCategories` with `farPlaneSky = True` | Takes draws on the far plane as sky | No shapes hang in the sky, and the dome no longer blocks the sun while you walk |
| `skipDistanceFog = True` | Leaves out passes that only add fog | No grey film over far objects. The log says `is distance fog: left out of ray tracing`. Set up Remix's own fog instead. |
| `clearColorIntensity` above 0 | Shows the game's background colour in rooms where the game draws no sky | No blue sky behind the edge of a window backdrop |

If the dome is still in the scene, add its texture to the sky textures (`rtx.skyBoxTextures`).

**Check it:** the shadows on the ground point away from the sun you see. Walk while you look at the sky. In a closed room there must be no sunlight. If there is, walls are missing (step 13). Do not turn the sun down for it.

## Step 5: units and exposure

Remix has to know how large the world is. `rtx.sceneScale` is the number of game units in one centimetre. Measure a person: 1.80 m tall and 126 units high gives 126 / 180 = 0.7. Water depth, fog and soft shadows follow this value.

You can choose another value because it looks better. Then every option in metres has to be changed by the same factor, and `rtx.capture.metersPerUnit` should hold the true size, so that captures open correctly in the Toolkit.

**Exposure comes after the sun and the lamps.** Old games have no automatic exposure. Remix has one, and it lifts a dark cellar until it looks like day. Do it in this order:

1. Set the strength of the sun or sky.
2. Do step 6. Then set the strength of the game's lamps against the sky with `rtx.hostCalibration.lightsEv`. One step is a factor of two.
3. Compare a dark room and a night street with your original pictures. Too bright: raise `rtx.autoExposure.halo.meanFloorEv` or lower `rtx.autoExposure.halo.maxEv`. Both stop the exposure from rising further. Too dark, or nearly black: raise `rtx.autoExposure.halo.maxEv`, so that the exposure can rise further.
4. Move the whole picture with `rtx.tonemap.exposureBias` last.

**The new sky needs a wider range.** It works in real units, where a night is many thousand times darker than noon. The default `rtx.autoExposure.halo.maxEv` of 4 suits a game in its own light units. With `rtx.skyMode = 1` use about 16, or nights stay nearly black.

| Option | What it does |
|---|---|
| `rtx.autoExposure.halo.maxEv = 16` | Lets the exposure rise far enough for a night |
| `rtx.autoExposure.halo.compensationNightStops = -2` | Then keeps dark scenes dark on purpose, here by two steps. Without it a night is nearly as bright on the screen as a day. |
| `rtx.autoExposure.halo.compensationNightEv`, `rtx.autoExposure.halo.compensationDayEv` | Where that starts and ends. We use 10 and 14: rooms and nights get all of it, a sunny day nothing. |
| `rtx.atmosphere.nightGainStops` | Brightens the moon, the stars and the night sky together. The default 0 is a real night. We use 5. In the menu it is **Night Brightness** (Alt+X → Graphics). |

With the game's own sky we use 8 for `rtx.autoExposure.halo.maxEv` and leave the other options of this table at their defaults.

**Check it:** wait ten seconds in each place, then compare the average brightness of the same part of both pictures. Do it for noon, night, a bright room and a dark room before you change anything again. A value that fits one place only is wrong.

## Step 6: lights

Set `rtx.fallbackLightMode = 0` first. Otherwise Remix adds a light of its own where it finds none, and you judge that one.

Find out how your game lights its world:

| The game's lamps are | What to do |
|---|---|
| D3D9 lights (`SetLight`) | They arrive by themselves. |
| Constants of its shaders | `rtx.shaderLights.enable`, with `rtx.shaderLights.vertexShaderLights` (**restart**) or `rtx.shaderLights.pixelShaderLights`. See [ShaderLightingTools.md](ShaderLightingTools.md). |
| A colour that lamp models add to themselves | `rtx.lampLights.enable`, with the name of that constant in `rtx.lampLights.colorConstant`, puts a light where the glow is. See [LampLights.md](LampLights.md). |
| Painted into the vertices | `rtx.vertexColorLights.enable` works lights out of them. |
| Only in the engine's memory | A proxy or plugin reads them and sends them. This gives the best result: every lamp, with its own colour and range. |

- When the game or your proxy sends every lit lamp in every frame, set `rtx.suppressLightKeeping = True`. Otherwise Remix keeps lamps that were switched off, and a muzzle flash can stay for good. Leave it off with `rtx.lampLights.enable`.
- `d3d9.maxEnabledLights` in `dxvk.conf` raises the limit of 8 lights at a time.
- If lamp light is speckled in rooms where the sun cannot reach, set `rtx.di.distantLightVisibility = True`.

**Check it:** stand in a room, look where the light comes from, and compare with the original. Then switch a lamp off in the game: its light has to go.

## Step 7: glow and effects

**Glowing surfaces.** Signs, screens and lamp shades are only paint until Remix knows that they glow.

| Option | What it does |
|---|---|
| `emissiveSamplers` | Names the glow maps of the game's shaders |
| `emissiveColorConstants` | Names the constants the game multiplies them by |
| `emissiveIntensity` | How strong a glow of 1 is. Start at 1 and raise it until a sign looks as in the original. |
| `rtx.materialProbe.measureEmission`, `rtx.materialProbe.measureSmallEmission`, `rtx.materialProbe.emissionPattern` | Measures how much each shader adds, also for small lamps, and keeps the pattern of the glow map |
| `unlitColorIntensity` above 0, with `unlitTextures` and `unlitBrightLayers` | Lets surfaces glow that the game shows without any light on them: window backdrops, bulbs, neon tubes, screens |
| `materialGlowIntensity` above 0 | Takes the glow from D3D9's material state, for a game or proxy that sets it |
| `renderedPictures` | Shows screens the game draws its own picture for. Without it they are empty. |

`rtx.hostCalibration.lightsEv` also scales the glow, so set it before the three intensities. With `lightsEv` at -3 we use 64 for all three.

You see that it works in the debug view **Emissive Radiance**: what should glow is bright, everything else is black. If signs burn out to white, set `rtx.hostCalibration.seenEmissiveDisplayLevel` (we use 0.0625): the sign keeps its colour on the screen and still lights the room as before.

**Fire, smoke, rain and beams.** Games blend these onto the finished picture, so they always have the same brightness on the screen. In a ray traced scene they disappear by day and blind you at night.

| Option | What it does | You see that it works |
|---|---|---|
| `rtx.hostCalibration.exposureRelativeEmissiveBlends`, `rtx.hostCalibration.emissiveBlendsFollowExposure` | Ties glowing effects to the exposure | Fire is as bright on the screen in a cellar as at noon |
| `rtx.hostCalibration.emissiveBlendDisplayLevel` | How bright they are on the screen | Compare a fire with the original |
| `rtx.wboitAdditiveBlending` | Adds the light of an effect instead of covering what is behind it | Rain and dust are not dark against the sky |
| `rtx.particles.skyLitGameParticles` | Lets the sky light dust and smoke | Smoke is not black in the shade |
| `brightenedLayers` | Adds the colour a shader gives such a layer | Raindrops are visible |
| `skipDrawsThatAddNothing` | Leaves out effects that are switched off | No white cones from dead searchlights |
| `rtx.rayreconstruction.clearSkyHistoryBehindParticles` | Clears the trail of smoke in front of the sky | No grey smear stays after smoke has passed |

## Step 8: water and glass

`sceneCopyWater = True` turns water into real water: Remix bends and darkens what is below it. It recognises water by a shader that reads a copy of the scene and bends it with a normal map. **The game's own setting for refracting water has to be on.** With it off there is no such shader, and the water is a flat, often purple sheet.

The log names each one: `PS 0x... is water: ...`.

| Option | What it does |
|---|---|
| `waterTransmittanceColor`, `waterTransmittanceDistance` | The colour of clear water, and the depth in metres at which it has it. A larger distance is clearer water. |
| `waterColorConstants`, `waterColorShareConstant` | The constants with the colour of murky water and how much it covers. Without them a deep river is black. |
| `waterNormalStrength` | The height of the ripples. If you see a grid far out, lower it. A calm river needed 0.05 instead of 0.5. |
| `waterWithoutWalls` | Leaves out the upright walls at the edges of distant water. Turn it on for thin bright lines across a lake. |

Glass has options of the same kind: `translucentBlends` for untextured panes, `constantSheetOpacity` for panes with different opacities, `sceneCopyGlass` for bottles and drinking glasses, `sceneCopyPaint` for lamp shades, `cubeMapMirrors` for mirrors.

## Step 9: stains, decals and second layers

`autoCategories` already treats blended draws with a depth bias as decals. What is left:

| You see | Change |
|---|---|
| Stains, skin layers or posters too dark, or in the colour of the fog | `rtx.stochasticAlphaBlendBackingDistance`: a little more than the gap between the layer and its surface, in game units. The layer then takes the light of that surface. |
| Stains and posters show through a wall from behind | `rtx.enableCullingOfBlendedObjects = True` |
| Roads or painted ground shine at night | `litPremultipliedLayers = True` |
| Painted layers flicker, or the ground below them is missing | `paintedLayersAsDecals = True` |
| A road and the ground below it flicker | `orderCoplanarSurfaces = True` |

## Step 10: the first-person model

Hands and weapon have a field of view of their own, so they do not fit the scene's camera. Without the first option they are missing, and `[CaptureReport]` counts thousands of `no matrix fits`.

| Option | What it does |
|---|---|
| `rtx.viewModel.enable = True` | Places them with their own camera. With way C it also needs `fixedFunctionCamera` and `relativeClipMatrices`. With way A, `autoDetect` looks for the second camera. |
| `rtx.viewModel.scale` | Shrinks them towards the eye, so that near walls do not cut into them. We use 0.25. |
| `rtx.viewModel.passSeeThroughLayers` | Makes looking through the lens of a scope cheaper |
| `unlitFirstPersonLayers` | Shows crosshairs and the dark rim inside a scope |
| `rtx.hostCalibration.exposureRelativeViewModelEmissive` | Keeps a glowing screen in the hand readable by day and by night |

**Check it:** walk up to a wall, look down, reload, aim. Then do it in the dark.

## Step 11: interface, menus and screen effects

| Option | What it does | You see that it works |
|---|---|---|
| `rasterOnlyUi = True` (with `autoCategories`) | Only the interface is drawn over the ray traced picture | `[WorldSpaceCapture] scene draws after the UI boundary (defects, expected 0)` counts 0 |
| `untexturedUi = True` | Also shows interface parts without a texture | Plain bars and beams are there |
| `gameScreenEffects = True` | The game's own screen effects work on the ray traced picture: colour grading, blur, fades, the tint when you are hurt | Get hurt, open a menu, look through a scope. `[ScenePicture]` lines name the passes. |
| `objectsOverLivePicture = True` | Ray traces an object held in front of the live scene, such as a device in the hand | The device has the light of the room |
| `offscreenScene = True` | For games that draw cutscenes into a picture of another size | Cutscenes are ray traced |

`gameScreenEffects` needs a game that draws its scene into a render target and then copies it to the screen. Turn off the game's own HDR or tone mapping, because the picture is already mapped. Turn off `rtx.bloom.enable` when you use the game's glow. A game that starts every frame with a full-screen copy of the last one is not ray traced with this option. If the original picture comes back, turn it off.

If the interface is missing, tag its textures as UI (see [Texture categories](../wiki/modders/texture-categories.md)).

**Check it:** go through every menu, a loading screen, a conversation and the map, and back into the game each time.

## Step 12: distant terrain

- Many games draw a coarse copy of the land under the near ground. Where it is higher than the detailed one, the rays meet the coarse one, and grass and paths disappear. A proxy can leave out the coarse copy near the player. Otherwise look for the game's own distance setting.
- Dark triangles on slopes at a low sun: the offset that keeps curved meshes from shadowing themselves is limited to small triangles. Raise `rtx.shadowTerminator.maxArea` (square metres) and `rtx.shadowTerminator.maxLength` (metres). Both follow `rtx.sceneScale`.
- Light and dark edges between blocks of land: `smoothNormalsUprightFacesYield = True`.

**Check it** 5 to 10 km away from the centre of the world, not only at the start of the game. Rounding errors, fog and clouds behave differently there.

## Step 13: what the game leaves out

A game draws only what its camera sees. Ray tracing needs more: the wall behind you keeps the sun out, and the lamp behind you lights the room. You notice it as daylight on the floor of a closed room that comes and goes when you turn.

| Way | When |
|---|---|
| `shadowPassKeepsObjects = True` | The game still draws the wall into its shadow map |
| `rtx.antiCulling.object.enable = True` | Objects you have seen once stay for a while. It cannot know what was never drawn. |
| A proxy that makes the engine draw the whole room | The complete way. In four rooms of one game it cost 1.5 to 3 percent per frame, but 63 percent in one very large hall, so leave large halls out. |

**Check it:** turn once around and look up and down in every place before you take a picture. Then look at the same corner from two directions. The light must be the same.

## Is it really ray traced?

A finished picture can fool you. The game may have drawn an object itself, over the ray traced picture, and it looks almost right. Check this before you judge or show any picture:

1. Open Rendering tab → **Debug** and choose the view **Final Output**. In `rtx.conf` this is `rtx.debugView.debugViewIdx = 201`.
2. Set **Min Value** to -1000 and **Max Value** to 1000. The whole ray traced picture turns an even grey.
3. Set **Min Value** to -1 and **Max Value** to 1000000. It turns black.
4. Whatever you still see in both was drawn by the game over the ray traced picture. Only the interface may be left. With `gameScreenEffects` the game's colour pass tints the grey, but evenly.
5. Set the view back to off (`rtx.debugView.debugViewIdx = 0`).

An object that shows up here was drawn too late or could not be placed. `drawListIntervalFrames = 300` writes `draw-list.jsonl` next to the log, with one line per draw of a frame: `path traced`, `raster` or `left out`, and the cause. To find the object behind a pixel, use `pickPixels = 960,540` with `logMeshIdentity = True`.

## Compare fairly with the original

- **The same moment.** Same save game, place, view direction, hour and weather. Stop the game's clock if you can, and switch off its idle camera.
- **Still clouds.** Set `rtx.atmosphere.cloudWindSpeed` and `rtx.atmosphere.cloudEvolutionSpeed` to 0 while you take pictures.
- **A true original,** made as described at the top.
- **Shaders ready,** one full turn made, ten seconds waited.
- **The same size.** Compare lossless pictures at full size, side by side, and look at small parts one to one.
- **Moving things.** Record a few seconds in both and go through them frame by frame: people walking, wind in trees, water, doors, fire. A picture of a still scene cannot show an object that lags or an animation that stands still.
- **Write down every difference,** then decide which are better and which are faults. More light in a shadow can be right. A missing sign is not.

## Make it fast

Finish the picture first, then turn these on one group at a time. They take work off the processor and leave out raster work. They are not meant to change the picture. If one does, turn it off and report it.

### Measure

1. `[Perf]` in the log, every 30 seconds, says what holds the frame rate: `GPU-bound`, the render thread, or the game. It also gives the median and the slow frames (`frame ms p50/p95/p99`). If it says `GPU-bound`, also read [D3D9-Performance.md](../docs/D3D9-Performance.md), since the path tracer itself is then the larger part.
2. Wait for `ready` in `shader-status.txt`, and then a few minutes more after a new build or driver: the driver goes on compiling.
3. V-Sync, frame limit and frame generation off. Same save game, view and graphics preset. Nothing else running.
4. Turn all logs and checks off, also the ones from the steps above. Some of them switch the savings off (see group 3).
5. Measure in turns: without, with, without, with. One run can differ by 2 fps from the next. Note the median and p99, since a saving that brings spikes is none.

### Group 1: do not capture what did not change

```
rtx.worldSpaceCapture.hashCapturedConstantsOnly = True
rtx.worldSpaceCapture.keepEveryCopy = True
rtx.worldSpaceCapture.reuseUnmovedCaptures = True
rtx.worldSpaceCapture.reuseReachedRegisters = True
rtx.worldSpaceCapture.reuseLightingInstructions = True
rtx.worldSpaceCapture.reuseRoundedPlacements = True
rtx.worldSpaceCapture.reuseUnsampledCoordinates = True
rtx.worldSpaceCapture.reuseAcrossMaterialChanges = True
rtx.worldSpaceCapture.poolCaptureBuffers = True
```

Objects that stand still keep the vertices of the last frame. Start with this group: most of a scene stands still.

*Proof:* with `reportIntervalFrames = 300`, `[CaptureReport]` shows many `kept vertices reused` and few `captured` while you stand still. If a shader keeps being captured, `logRecaptureRegisters = True` names the reason. Constants that change all the time without moving anything belong in `ignoredConstants`.

*Risk:* something that should move stands still. Watch grass, flags, water and people. `reuseUnmovedCheckInterval = 64` tests some of the kept draws again and logs errors. Set it to 0 for play. Do not use `reuseMovementPixels` where grass matters: at 1 pixel it froze the grass.

### Group 2: do not draw what nobody sees

```
rtx.worldSpaceCapture.captureWithoutPixels = True
rtx.worldSpaceCapture.skipReplacedRaster = True
rtx.worldSpaceCapture.skipUnreadTargets = True
```

The game still draws its own picture below the ray traced one, with its shadow maps and reflections. These options leave that work out.

*Proof:* `[CaptureNoPixels] captured draws now run without pixel work`, then `[CaptureNoPixels] last 300 frames: captured draws ..., rasterizer off ...` with almost as many off as captured. `[SkipUnreadTargets] last 300 frames: raster draws into smaller render targets left out ...` counts shadow and reflection draws. If `drawn in full` stays high, the same line names the reasons.

### Group 3: do not prepare what did not change

```
rtx.worldSpaceCapture.skipUnchangedDraws = True
```

An unchanged draw is matched with its object in the scene at once. In one view of one game this cut the work of the D3D9 thread from 9.8 to 5.7 ms.

*It only runs* with way C from step 1: `fixedFunctionCamera` and `hashCapturedConstantsOnly` on, `autoDetect` off, `unprojectedCapture`, `recapturesPerFrame` and `rtx.skyAutoDetect` at 0. All of these have to be off:

- `singleCamera`, `skipSoftEdgePasses`, `paintedLayersAsDecals`, `skipWindowViews`, `orderCoplanarSurfaces`
- `rtx.materialProbe.groundWholeMesh`, `rtx.lampLights.enable`, `rtx.vertexColorLights.enable`, `rtx.shaderLights.enable`
- the logs and checks `checkCaptures`, `checkCapturePlans`, `checkTextureRoles`, `logChangingConstants`, `logPairTextures`, `logRecaptureRegisters`, `logMeshIdentity`, `dumpMeshes`, `rtx.materialProbe.logCensus`

*Proof:* `[UnchangedDraws] draws per frame: skipped ...` with `reportIntervalFrames` above 0. If no draws are skipped, one of the options above is in the way. `skipUnchangedCheckInterval` tests some of the skipped draws. Set it to 0 for play.

### Group 4: the rest

| Option | What it does |
|---|---|
| `rtx.deferVertexUploads = True` | Uploads moving meshes together instead of one by one |
| `rtx.present.holdGameSubmits = True` | Sends the game's work to the graphics card in one piece |
| `rtx.opacityMicromap.changingGeometryFrames = 8` | Builds no cutout maps for people and swaying plants, which would be thrown away in the next frame |
| `rtx.terrainBaker.bakeOnlyChangedLevels = True`, `rtx.terrainBaker.keepBakingBounds = True` | Bakes ground again only where it changed |
| Solid models with `use_legacy_alpha_state` off | See [Solid models](#solid-models). Rays do not stop at every leaf to look at a texture. |

## Replace meshes and textures

**Textures** work as in any Remix mod: `mat_` and the texture's hash, which the texture menu shows.

**Ground textures** need `shaderLayers`, for ground with its weights in the vertices also `layersFromVertexWeights`. Each paint of the ground then takes its own replacement, with normal map and roughness. When such ground is baked instead, only tiles with a single texture take one, and you see straight borders. Many games keep a height in the alpha of a ground texture, which decides where two paints meet. Copy it into the alpha of yours.

**Meshes** come in two kinds, with one option each.

### Replace furniture, props and buildings with models

1. Set `logMeshIdentity = True` and look at the object. `pickPixels` tells which mesh lies under a pixel. The log gives two hashes: `geometry hash 0x...` is the mesh with the texture it has now, `without the colour texture 0x...` is the mesh with any texture. Use the second one for objects the game shows with several textures.
2. Add the replacement under `mesh_` and the hash with 16 digits, as shown below for plants. The model uses the space the game stores the mesh in, before its shader places it.
3. Replace every part of the object and every level of detail. They are meshes of their own. A part your model already contains gets `custom int preserveOriginalDrawCall = 0` and nothing else, which hides it.
4. Set `placeMeshReplacements = True`.

The log warns when a mesh has a replacement that cannot be placed. These are parts the game bends or moves with bones: cabinet doors, curtains, people. They keep the game's look. How it works: [Models for ordinary objects](WorldSpaceShaderCapture.md#models-for-ordinary-objects).

### Replace trees and bushes with models

Many games draw several plants in one draw, and the vertex shader looks up the place of each in a table. These need an option of their own:

1. Set `logTableCopies = True` and look at the plants. The log names each mesh once with each of its textures: `[TableCopies] mesh_5B638FEDDBC62667 (mesh_9EEDAF75991057EE with any colour texture): 16 triangles, ... textures: ...`. The first name holds for the mesh with this texture and is looked up first. Use it when one shape has several looks, such as a tree that changes with the season. The second name holds for the mesh with every texture.
2. A plant is often made of several meshes: trunk, leaves, and both again for every level of detail. Reference the same model, with the same transform, from all of them:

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

   All meshes with the same model at the same place make one object, so it is shown once and stays when the game changes the level of detail. Do not put it on the trunk alone: a game can leave out the trunks of far plants while it still draws their leaves. The model uses the space of the mesh it replaces, whose size the log gives.

3. Replace every mesh of a draw and every part of a plant. The parts are replaced together or not at all, and the log warns when one is missing. When two kinds of plants share a trunk, give the trunk an entry without a model, and the leaves decide which model is shown.

4. Set `replaceTableCopies = True`.

How it works: [Models for copies placed from a table](WorldSpaceShaderCapture.md#models-for-copies-placed-from-a-table).

### Solid models

A replacement takes the alpha test and the blending of the draw it replaces. A solid model in the place of a leaf card is then still tested for holes by every ray, which is slow. Set this in the shader of each material without holes:

```
bool inputs:use_legacy_alpha_state = 0
```

`[SceneStats]` (needs `rtx.profile.detailedLogging = True`) shows it: `geomOpaque` rises and `geomNonOpaque` does not.

### Colour variants

Games often tint one mesh in several colours through its vertex colours. A replacement keeps these tints when it says which colour it was made for: `custom color3f remix_made_for_vertex_color = (...)`, the mean vertex colour of the original mesh. See [MeshReplacementTints.md](MeshReplacementTints.md). `rtx.replacementMeshVertexColor` uses the vertex colours of your own model, and `rtx.replacementFoliageColorVariation` makes plants of one kind differ a little from place to place.

### Capture a scene to build models on

A normal scene capture writes each mesh where it stands in the world. For models, capture it in its own space:

1. Turn enhanced assets off, and use a capture folder of its own. Captures share their mesh files, and one made without the option would overwrite them.
2. Set `rtx.capture.meshesInOwnSpace = True` and let the game run for a few seconds with the scene in view.
3. Capture the scene, then turn the option off.

Each mesh is in the capture once, under the hash its replacement is found by, with the place of every object. See [Captures and replacements](../wiki/modders/captures-and-replacements.md) for the Toolkit side.

## What you see and what to change

| You see | Likely cause | Change |
|---|---|---|
| Nothing changed after `enable` | It was turned on in the menu | Restart the game |
| The whole world is missing, the interface is there | No camera was found | Step 1. Read the `[AutoCamera]` lines. |
| The world shakes or slides with the player | The engine draws relative to the camera | A proxy that adds the camera's position |
| Objects lag while you turn | Placed with an older camera | `fixedFunctionCamera`, `relativeClipMatrices` |
| Surfaces show a normal map, a mask or stripes | The first texture is not the colour | `autoDetectMaterials` if `autoDetect` is off, then `rtx.materialProbe.enable` |
| Ground in red, green and blue | Vertex colours hold texture weights | `captureVertexColor = False` |
| Ground with one texture, or straight borders | The mix is not read | `shaderLayers` with `layersFromVertexWeights`, or bake the ground |
| Walls with solid windows and doors | A mask cuts them | `opacitySamplers`, restart |
| Bricks look pressed in instead of raised | Normal maps point the other way | `normalMapsFollowShader` |
| Round objects look faceted | No normals reach Remix | `meshNormals`, `smoothNormals`, restart |
| A shell or shapes around you in the sky | The sky dome is in the scene | `autoCategories`, `farPlaneSky`, `rtx.skyBoxTextures` |
| Sun on the floor of a closed room | Walls behind you are not drawn | Step 13 |
| Night and cellars as bright as day | The exposure rises without limit | `rtx.autoExposure.halo.meanFloorEv`, `rtx.autoExposure.halo.maxEv` |
| Nights are nearly black | The exposure cannot rise far enough | With the new sky: `rtx.autoExposure.halo.maxEv = 16`, then `rtx.atmosphere.nightGainStops`. With the game's own sky: `rtx.autoExposure.halo.maxEv` at about 8. |
| A lamp keeps shining after it was switched off | Remix keeps old lights | `rtx.suppressLightKeeping` |
| Signs are pure white | Their glow is above what the screen can show | `rtx.hostCalibration.seenEmissiveDisplayLevel` |
| Signs, screens and bulbs are dark | Remix does not know that they glow | Step 7 |
| Smoke black in the shade, rain dark in front of the sky | Effects are lit and blended like solid paint | `rtx.particles.skyLitGameParticles`, `rtx.wboitAdditiveBlending` |
| White cones or sheets that the game does not show | An effect that is switched off, or a pass that only adds light | `skipDrawsThatAddNothing`, `skipRepeatPasses` |
| Water is a purple or white sheet | The game's refraction is off, or the rule is off | The game's water setting, `sceneCopyWater` |
| A grid on the water far out | Ripples too high | Lower `waterNormalStrength` |
| Bright lines across a lake | Walls below the edges of distant water | `waterWithoutWalls` |
| Stains and skin too dark | The layer takes the light of the fog | `rtx.stochasticAlphaBlendBackingDistance` |
| Hands and weapon are missing | They have a field of view of their own | `rtx.viewModel.enable` |
| An object looks like the original game | The game drew it over the picture | [Is it really ray traced?](#is-it-really-ray-traced), then `rasterOnlyUi` |
| No tint when hurt, no fade, no blur behind menus | The ray traced picture covers the game's effects | `gameScreenEffects` |
| Grass, flags or people stand still | A saving keeps vertices that should move | `reuseMovementPixels = 0`, then turn group 1 off one by one |
| Dark triangles on slopes at a low sun | The shadow offset is limited to small triangles | `rtx.shadowTerminator.maxArea`, `rtx.shadowTerminator.maxLength` |
| A replacement model stands at the centre of the world or not at all | It is not placed with the object | `placeMeshReplacements`, or `replaceTableCopies` for plants |

## An example rtx.conf

These settings come from a game we set up this way, reduced to what helps other games too. They use way C (the camera comes from `SetTransform`) and the new sky. The last block depends on the game.

```
# --- Capture and camera ---
rtx.worldSpaceCapture.enable = True
rtx.worldSpaceCapture.autoDetect = False
rtx.worldSpaceCapture.autoDetectMaterials = True
rtx.worldSpaceCapture.fixedFunctionCamera = True
rtx.worldSpaceCapture.relativeClipMatrices = True
rtx.viewModel.enable = True

# --- Materials: the paint, not the game's light ---
rtx.materialProbe.enable = True
rtx.worldSpaceCapture.recoverLitMaterials = True
rtx.worldSpaceCapture.vertexColorFromShader = True
rtx.worldSpaceCapture.vertexFades = True
rtx.worldSpaceCapture.opacityFromShader = True
rtx.worldSpaceCapture.normalMapsFollowShader = True
rtx.worldSpaceCapture.secondTextureTint = True
rtx.solidBlendedCutouts = True
rtx.cutoutTransmission = 1

# --- Ground: mixed at every ray hit ---
rtx.worldSpaceCapture.shaderLayers = True
rtx.worldSpaceCapture.layersFromVertexWeights = True

# --- What is not a surface of its own ---
rtx.worldSpaceCapture.autoCategories = True
rtx.worldSpaceCapture.farPlaneSky = True
rtx.worldSpaceCapture.skipRepeatPasses = True
rtx.worldSpaceCapture.skipDistanceFog = True
rtx.worldSpaceCapture.skipDrawsThatAddNothing = True

# --- Glow and effects ---
# Signs, screens and bulbs glow as strongly as the game shows them.
rtx.materialProbe.measureEmission = True
rtx.materialProbe.measureSmallEmission = True
rtx.materialProbe.emissionPattern = True
rtx.worldSpaceCapture.unlitTextures = True
rtx.worldSpaceCapture.unlitBrightLayers = True
# Effects keep their brightness on the screen by day and by night.
rtx.hostCalibration.exposureRelativeEmissiveBlends = True
rtx.hostCalibration.emissiveBlendsFollowExposure = True
rtx.hostCalibration.seenEmissiveDisplayLevel = 0.0625
rtx.wboitAdditiveBlending = True
rtx.particles.skyLitGameParticles = True

# --- Interface and the game's own screen effects ---
rtx.worldSpaceCapture.rasterOnlyUi = True
rtx.worldSpaceCapture.gameScreenEffects = True
rtx.worldSpaceCapture.renderedPictures = True
rtx.bloom.enable = False

# --- Speed: turn these on last ---
rtx.worldSpaceCapture.hashCapturedConstantsOnly = True
rtx.worldSpaceCapture.keepEveryCopy = True
rtx.worldSpaceCapture.reuseUnmovedCaptures = True
rtx.worldSpaceCapture.reuseReachedRegisters = True
rtx.worldSpaceCapture.reuseLightingInstructions = True
rtx.worldSpaceCapture.reuseRoundedPlacements = True
rtx.worldSpaceCapture.reuseUnsampledCoordinates = True
rtx.worldSpaceCapture.reuseAcrossMaterialChanges = True
rtx.worldSpaceCapture.poolCaptureBuffers = True
rtx.worldSpaceCapture.captureWithoutPixels = True
rtx.worldSpaceCapture.skipReplacedRaster = True
rtx.worldSpaceCapture.skipUnreadTargets = True
rtx.worldSpaceCapture.skipUnchangedDraws = True
rtx.deferVertexUploads = True
rtx.present.holdGameSubmits = True
rtx.opacityMicromap.changingGeometryFrames = 8

# --- The new sky, with the exposure it needs ---
# To keep the game's own sky, leave this block out and set rtx.autoExposure.halo.maxEv = 8 instead.
rtx.skyMode = 1
rtx.atmosphere.nightGainStops = 5
rtx.autoExposure.halo.maxEv = 16
rtx.autoExposure.halo.meanFloorEv = -20
rtx.autoExposure.halo.compensationDayEv = 14
rtx.autoExposure.halo.compensationNightEv = 10
rtx.autoExposure.halo.compensationNightStops = -2

# --- Your game's own values (the names and numbers here are examples) ---
rtx.zUp = True
rtx.sceneScale = 0.7
rtx.fallbackLightMode = 0
rtx.hostCalibration.lightsEv = -3
rtx.suppressLightKeeping = True
rtx.worldSpaceCapture.emissiveSamplers = GlowMap
rtx.worldSpaceCapture.emissiveColorConstants = GlowColor
# These three follow lightsEv.
rtx.worldSpaceCapture.unlitColorIntensity = 64
rtx.worldSpaceCapture.emissiveIntensity = 64
rtx.worldSpaceCapture.materialGlowIntensity = 64
rtx.worldSpaceCapture.sceneCopyWater = True
rtx.worldSpaceCapture.waterColorConstants = ShallowColor, DeepColor
rtx.worldSpaceCapture.waterColorShareConstant = WaterAmounts.z
rtx.worldSpaceCapture.waterNormalStrength = 0.1
```

## Known limits

- Software and mixed vertex processing are not captured.
- Remix does not run arbitrary pixel shaders. It recognises textures, tints, cuts, glow, water and glass by rules. A surface whose shader does something else can come out plain or in the wrong colour.
- An engine that draws relative to the camera needs something that tells Remix the camera's position. If no shader and no transform has it, that is a proxy.
- Several copies in one draw (instancing) are ray traced. Draws that are not triangle lists, are bent by bones, carry a position of their own per copy, or come to more than 262,144 vertices stay raster.
- Meshes that bend or move with bones cannot take a placed replacement model.
- What the game does not draw is not there. See step 13.
- Nothing tests capture in a running game by itself. Check every new game, and every shader mod for it, while the camera moves.
