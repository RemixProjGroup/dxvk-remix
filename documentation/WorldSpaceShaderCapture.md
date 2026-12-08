# World-space shader capture

This page describes how the capture works. [WorldSpaceShaderCaptureGuide.md](WorldSpaceShaderCaptureGuide.md) describes how to set it up for a game.

The capture replays a vertex shader draw with its camera constants removed. The game's vertex shader then writes world positions into the capture buffer, and the D3D9 frontend receives those positions like any other captured vertices. Camera poses are not tracked over time, and geometry is never placed from view space.

`rtx.worldSpaceCapture.enable` enables capture. It is read when the device is created, because the capture's code (the world-space position, the texcoord selector and the hidden replay) is compiled into the game's vertex shaders. Turning it on in the menu logs one warning and takes effect at the next start. `normalOutput`, the automatic normal output of `autoDetect` and `rtx.shaderLights.vertexShaderLights` change the compiled shaders too and are read at the same time. Every other option acts while the game runs. With the option off, no capture code is compiled into the shaders, buffers refilled in place are not classified as dynamic, and no draw is replayed. A device created with software or mixed vertex processing is never captured: it uploads its vertex constants into separate float, int and bool buffers, which the replay cannot patch. The runtime logs one `[WorldSpaceCapture]` warning for such a device.

The capture's shader analyses (sampler roles, base color, shader math, traced position matrices and the constant table's names) run the first time a capture option asks about a shader, from the bytecode the shader object keeps (`D3D9CommonShader::GetCaptureInfo`). A shader no capture option asks about is never analyzed.

With `autoDetect`, discovered bindings go to the `rtx.conf` layer and the file is saved when `saveDiscoveredBindings` is on. The save writes the whole `rtx.conf` layer, including any unsaved menu changes in it. With `saveDiscoveredBindings` off (the default) the bindings go to the derived layer, which is never saved, so they last for the running session only.

Discovery: With `autoDetect` enabled, `observeAutoCamera` collects matrix values and `advanceAutoCamera` runs the discovery and classification phases. A valid saved camera binding can skip discovery. A saved combined binding containing only projection cannot establish a world camera, so discovery continues automatically.

Discovery considers shared rigid view transforms, pure projections, and combined view/projection candidates. Identity placeholders do not qualify as discovered views, and a pure projection does not qualify as a combined camera. Matrix loading respects the constant table's row/column layout. Traced register matrices remain available when constant names are missing.

Both four-register matrices and packed three-register affine matrices participate in discovery. The missing affine row or column comes from identity, according to the declared layout. Selecting separate view/projection bindings clears a previous combined binding; selecting a combined binding clears previous separate bindings. Classification uses the resulting full camera transform, so an obsolete projection-only binding cannot replace its reference.

Statistics are grouped by constant name. A shared value can be recognized either by a small number of distinct values per frame or by one value accounting for at least half the observations. This permits a common scene camera to remain detectable when the same constant name also carries object transforms. Combined-camera evidence is measured among perspective observations, so affine screen passes under the same name do not erase it.

Unnamed position registers use value consensus before accepting a combined camera. After at least 60 observed frames, a value must be unique within each frame, or its repeated cross-shader value must cover at least a third of observations, lead the runner-up by at least two to one, and have multiple shader sources in at least 90 percent of frames. The winning matrix seeds the camera bootstrap. Saved register bindings undergo discovery again on launch because register numbers alone do not establish their role.

For a discovered combined register, each draw retains the object transform left after removing the selected camera. Opaque depth-writing draws supply the existing current-frame camera votes. Other uses of the same register keep their residual object transforms instead of being replaced indiscriminately with identity. This evidence does not uniquely prove the absolute coordinate frame or distinguish every secondary view; moving-camera gameplay validation remains necessary.

Combined-matrix decomposition retains projection handedness and produces a proper camera rotation. Explicit object matrix bindings used by sky classification respect packed affine layout as well.

Camera discovery and replay accept individual matrix constants and traced position matrices. Constant-table structs and arrays are not matrices, even when a shader uses only three or four of their registers. This prevents a parent binding learned in one shader from overwriting unrelated fields in a larger instance of that struct. Named child matrix bindings remain available. A struct or array does not suppress register tracing when it covers a position matrix but supplies no matching matrix member. Register extraction is bounded to the four rows of a matrix.

After discovery, the existing classifier compares other matrices with the selected camera. Camera constants receive identity in the replay; shared object/camera matrices have the camera divided out. The shared-matrix calculation reconstructs affine coordinates from clip X, Y and W, avoiding depth cancellation at large coordinates. Shader materials, normals and capture change detection do not depend on this classification.

Automatic discovery begins without an established world camera. Identity is a placeholder during that bootstrap, rather than proof that shader output is already in a persistent world. Manual constant bindings remain available when auto-detection is disabled.

`[AutoCamera]` logs discovery, rejected projection-only saved bindings, and classification. With `logChangingConstants` enabled it also reports matrix layout, sample values, and candidate acceptance counts when discovery cannot select a camera. `[WorldSpaceCapture]` logs capture plans and scene camera poses. Unit tests cover pure projection versus combined camera, overloaded shared names, matrix layout, and static object-to-world recovery across moving cameras, including packed affine cameras with right-handed projections. In-game movement and the visible ray-traced result still need to be checked for each new integration.

### Object-to-view matrices

Some shaders place a mesh with a combined world-view matrix and then a projection. Replacing the projection with identity leaves that draw in view space, so it follows the camera. Constants listed in `rtx.worldSpaceCapture.objectToViewConstants` receive the inverse world-to-view times their value, which is the object-to-world matrix. The world-to-view comes from the draw's own `worldToViewConstant` when the shader has one, and otherwise from the frame's main camera, which can be a frame behind when no draw has resolved the current camera yet. All affine matrices look alike to the value classifier, so these names are configured rather than discovered.

### Combined-register frame consistency

A combined-register reference stays provisional until an accepted non-sky capture has current-frame camera data. Rejected draws cannot lock the reference, and valid camera data from a depth or lighting prepass can establish the current camera. An effect without camera data retains a current reference already observed earlier in the frame. Once a current reference is committed, later object MVPs cannot replace it. The previous frame records mesh/shader sources that used only the winning camera value; sources observed with multiple values are excluded.

Early captures whose camera is still provisional execute the original vertex-shader replay at their original draw point, preserving animation and shader state. Their world-space buffers wait on the command-stream thread until the current camera is known. A position-only GPU correction converts the provisional world basis into the selected current world basis before scene submission; captured world normals, UVs, colors, and material state are retained. These provisional draws cannot establish the frontend's main camera. Pending captures drain before ray-tracing injection or at frame end, using the current-frame camera vote when no source has committed. They never remain queued across frames. A previous camera is used only when no current-frame observation exists.

When a draw uses the exact selected raw camera matrix, its replay receives exact identity rather than a rounded reconstruction. Other MVPs retain their actual residual object transforms. Replay residuals remain unsnapped, including small non-identity object transforms. Rounded placement values are used only for matching; they never replace replay constants. Projection removal, affine inversion, and the intervening products retain double precision until the final capture matrix is stored, avoiding extra float rounding before large translations cancel. Deferred geometry updates carry a unique serial so cached mesh data cannot reuse an uncorrected buffer.

Diagnostics count current versus previous committed references and report pending-camera draws prepared and submitted. These checks establish which path ran; in-game movement remains necessary to verify stability.

### Shader material state

World-space programmable draws do not inherit fixed-function texture combiners, texture matrices, texture coordinate indices, or texture generation. Shader-model 1.0–1.3 programs that compute one texture times diffuse color are recognized from their instructions, including independent RGB multipliers of one, two, or four and unscaled modulated alpha. This is a limited material translation, not execution of arbitrary pixel shaders. Multi-texture effects, procedural shading, and unsupported instructions still need a separate material implementation.

Enable `rtx.useVertexCapturedTexcoords` to preserve the vertex shader’s output UVs and `rtx.worldSpaceCapture.captureVertexColor` to preserve its output color. Both are off by default. A profile needs a gameplay check for both settings, especially where the vertex color contains baked lighting.

Hardware vertex replay validates the integer/float UBO range through the end of the float registers. Hardware boolean values are specialization constants, so the trailing CPU bool member is not part of the GPU allocation, and a 4,352-byte allocation is valid.

### Unlit material products and linked texture coordinates

Shader-model 2/3 material analysis recognizes RGB products of one texture, one constant tint, a COLOR0 input, and a gain of one, two, or four. A secondary output can also supply an untextured tint/vertex-color product. Primary-only untextured terms are excluded because they can be ambient lighting. Dot products, normalization, unrelated arithmetic, relative addressing, and control flow do not establish a material product. A scalar reciprocal/square-root chain from a varying's W component can carry a fade factor; it does not become part of the reconstructed RGB tint. This is limited base-material recovery, not full pixel-shader execution or complete opacity translation.

With auto-detection enabled, a proven untextured base survives `skipAlbedoLessDraws` and suppresses fallback texture selection. The current draw supplies its constant tint; a manual `materialColorConstants` binding retains priority. `captureVertexColor` preserves the linked COLOR0 term, and the legacy material operation supplies the recognized RGB gain. Thus a normal map or environment texture cannot replace an explicitly untextured material.

For a recognized textured product, the pixel shader's sampler coordinates identify a TEXCOORD semantic and channel pair. With `rtx.useVertexCapturedTexcoords` enabled, a per-draw selector captures that matching vertex-shader output, including transformed atlas coordinates and ZW swizzles. It does not assume TEXCOORD0 is UV data. Captured geometry hashes include the selector so two pixel shaders using different outputs cannot share stale UV buffers. Unrecognized coordinate calculations keep the vertex shader's TEXCOORD0 capture. Camera removal and world-position replay are unchanged.

### Lit material recovery

`rtx.worldSpaceCapture.recoverLitMaterials` defaults to false. It extends the strict product analysis to separate texture × constant tint × COLOR0 from recognized normal/dot/normalization lighting, uniform lighting interpolation, and additive pure lighting terms. Proven normal inputs do not become albedo. Known vertex material colors are captured automatically for recovered products. If the linked vertex shader also contains supported point lights, its input material RGB replaces lit RGB only after that draw's light-coordinate validation succeeds. Unsupported expressions retain the existing material heuristic. This is bounded material separation, not arbitrary pixel-shader execution. With the option off, only the strict product analysis above runs.

### Normal samplers and repeated lighting passes

Automatic sampler-role analysis follows straight-line pixel-shader data flow into RGB outputs, including secondary render targets used for deferred diffuse and normal data. Component selection and fractional packing preserve provenance; unsupported control flow still leaves the existing heuristic in place. Samples decoded from [0,1] to signed vectors and used by normalization or dot products are normal inputs. A sample that also reaches RGB as a color factor remains eligible as color. Unrecognized operations, predication, and relative addressing leave the existing material heuristic in place. This classifies shader instructions rather than texture colors, names, executable names, or hashes.

Detected normal inputs are excluded from automatic albedo selection and the first bound 2D normal input supplies the normal map when no explicit normal sampler is configured. Proven color samplers take priority over unclassified samplers, accept small constant-color textures, and require a regular 2D texture. Environment cubemaps cannot become diffuse materials. Unclassified 2D inputs retain the existing size and render-target filtering. A normal-only lighting shader does not establish the diffuse material, even if its output includes vertex color; that term can be ambient lighting rather than surface color.

With `skipRepeatPasses` enabled, a normal-only opaque depth pass establishes lighting data for that frame’s index range and placement. It supplies its normal texture without becoming an untextured ray-traced surface. A later diffuse multiply pass on that surface supplies the opaque ray-traced material, inherits the normal texture, and loses automatically assigned particle/decal flags. Additive normal-lighting duplicates are suppressed. Original depth-writing lighting passes remain available to the game’s raster depth path. The shader-light log reports both suppressed lighting passes and recovered diffuse materials. This does not import lights or execute arbitrary pixel programs; explicit sampler bindings retain priority.

## Known limits

- **Alpha cards.** Alpha-tested foliage and decal cards are not fully translated from arbitrary pixel shaders, so some cutouts render solid or stay raster.
- **Camera-relative engines.** When the engine subtracts the camera position before the vertex shader, the replay yields camera-relative positions. Orientation and placement work, but the absolute position, and with it stable world lighting while the camera moves, is not recovered.
- **Pixel shaders.** Translation is limited to the recognized products and sampler roles above. Arbitrary shading is not executed.
- **Instanced draws** stay raster.
- **Software and mixed vertex processing** devices are not captured (see above).
- **Validation.** Unit tests cover the shader analysis and camera math. Nothing tests the capture path in a running game automatically, so every new game needs a check while the camera moves.
