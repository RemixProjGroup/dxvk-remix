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
- **Geometry placed relative to the camera.** When trees, bushes or fences are missing from the path traced scene, or slide along with the camera while the rest stays in place, set `rtx.worldSpaceCapture.relativeClipMatrices = True` in `rtx.conf` (**Ray Trace Camera-Relative Geometry** in the menu) and restart the game, so that camera detection runs with it. If the sky then appears as a shell around the camera, add its texture to `rtx.skyBoxTextures`. Drop shadows that the game blends over the ground this way disappear, since Remix casts its own.
- **Materials.** The **Shader Materials** section picks the samplers for albedo, normal, gloss and emissive maps when the automatic sampler roles are wrong. `rtx.useVertexCapturedTexcoords` and `rtx.worldSpaceCapture.captureVertexColor` keep the vertex shader's UVs and color; check both in a playable scene, since vertex color can hold baked lighting. Turn on `rtx.worldSpaceCapture.alphaTestFromShader` when trees or fences are missing, or show only the parts that should be cut out.
- **Effects and passes.** **Draw Selection** decides which draws are ray traced: repeated lighting passes, draws without a plan or an albedo texture, and blended effects.
- **Lights and emission.** See [ShaderLightingTools.md](ShaderLightingTools.md).
- **Diagnostics.** `rtx.worldSpaceCapture.logChangingConstants` logs per-constant statistics and candidate matrices. It costs memory and CPU time; leave it off for play.

## Known limits

- Alpha-tested foliage and decal cards are not fully translated from arbitrary pixel shaders, so some cutouts render solid or stay raster.
- Engines that subtract the camera position from everything they draw give camera-relative positions. Orientation and placement work, but world lighting is not stable while the camera moves.
- Pixel shader translation covers recognized products and sampler roles only.
- Instanced draws (stream frequency instancing) stay raster. The log names each such shader once.
- Geometry placed in view space by the game, such as bones already moved into view space, gets a new identity in every frame the camera moves, so it is rebuilt each frame instead of reused.
- Software and mixed vertex processing devices are not captured.
