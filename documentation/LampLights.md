# Lamp lights

Some games light a lamp's shade or bulb without any light source: the vertex shader adds a lamp colour constant, scaled by a per-vertex mask, to the vertex colour. The lamp then glows in raster, but a path tracer gets nothing that lights the room. `rtx.lampLights.enable` turns each such lamp into a light that follows the same constant.

## Settings

| Option | What it does |
|--------|--------------|
| `rtx.lampLights.enable` | Turns the lamp lights on. Off by default. |
| `rtx.lampLights.colorConstant` | The name of the lamp colour constant in the vertex shaders' constant tables. Nothing happens while it is empty. |
| `rtx.lampLights.intensity` | The one strength factor for every lamp: a light's intensity is its lamp colour's luminance times this, in the runtime's light units. Default 1, set per game (see Strength). |

The lights are point lights, so `rtx.lightConversionSphereLightFixedRadius` sets their size, in centimetres through `rtx.sceneScale`. Its default of 4 cm is about a bulb.

The menu has the same settings under "Lamp Lights", and a switch for the log of every frame (see Log).

## The glow

The light belongs to the part of the mesh the lamp colour lights. The runtime measures that part rather than reading it from the shader's data flow: it runs the draw's vertex shader on the CPU for each of the mesh's vertices twice, once with the draw's constants and once with the lamp colour set to zero. A vertex's glow is the largest luminance of the difference between the two runs over the shader's outputs, the position left out, divided by the lamp colour's luminance (`lampGlow`). The difference is the glow and its mask, whatever route the shader takes, so `mad o1.xyz, v1.w, c17, r0` and a mask computed in several steps measure alike. A draw whose difference is zero everywhere is not a lit lamp. The glow is measured once per vertex range, shader and lamp colour.

- The evaluator (`extractVertexProgram`, `runVertexProgram` in `dxso_output_constants.h`) runs the arithmetic of shader models 1 to 3, the matrix macros and relative constant addressing. `DxsoVertexBatch` runs the same instructions for eight vertices at once, and only those that some of the outputs are made from. A shader with `expp` or `logp` in model 1, flow control, texture reads or predication does not run; the log names the first 16 such shaders with the reason, and the `[LampLights]` line counts their draws.
- Each declared input reads its vertex element as the shader sees it: float, half, colour (R, G, B, A), byte, short and normalized short elements, with missing components 0 and a missing w 1. An input the declaration does not carry reads (0, 0, 0, 1).
- A vertex glows when its glow is at least 1/1000.

The position can be a float3 or a four-component float, half, short or normalized short element. A four-component position is homogeneous: x, y and z are divided by a w other than 0 and 1, so a packed short4 position whose w holds its scale reads as a shader that divides by it places it.

## Where the light sits

Each lamp mesh gets one light at the glow-weighted mean of its glowing vertices, in object space, computed once per vertex range. The draw's `rtx.worldSpaceCapture.objectToWorldConstant` places that point in the world, as the shader places the vertices. Without that constant, the placement the world-space capture found is used.

A hanging lamp can trap its own light there: under the top of a dome, all light going up and much of the light going down hits the dome. The runtime measures this once per mesh, from its triangles (`lampLightPoint`). A lamp hangs when its glow centre lies in the lower half of the mesh, along the scene's up direction. When its own mesh stops more than half of the light leaving the centre, the light moves straight down to one and a half light radii below the lowest glowing vertex, if at least a fifth of all light is freed by that. A standing lamp keeps its light in the shade, whatever the shade stops, since below its foot is the table or the floor. Meshes over 8192 triangles and draws that are not triangle lists or strips keep the centre. The first 64 meshes are logged with the result.

- A lamp gets one light (`LampLightFrame`). Draws belong to one lamp when their mesh is placed at the same point, so a reflection pass, the parts of a lamp and its other detail meshes add none. The light stays where the lamp's first light was, unless the mesh there glows more than a quarter of a world unit away from it: then another lamp stands in the same place, and the old light ends. Two lamps side by side keep a light each. Meshes stored in world space have no placement, and only lights at the same point are merged.
- A frame holds at most 256 lamp lights.
- Every lamp draw the world-space capture places counts, also one that samples a render target, such as a lamp that reflects the room.
- Meshes whose vertex shader declares blend indices are skinned and get no light, because their stored positions are not where they are drawn. A vertex declaration that carries blend indices the shader never reads does not count: many static objects keep them.

## Strength

A light's intensity I is the luminance Y of its lamp colour (0.2126 R + 0.7152 G + 0.0722 B) times `rtx.lampLights.intensity`, so a surface d world units away facing the lamp gets the illuminance I / d². The light's colour is the lamp colour's hue.

The runtime sends each lamp as a game point light with a pure quadratic falloff and lets the runtime's light conversion (`LightUtils::calculateIntensity`) turn it into a sphere light. That conversion ends a light where its brightest channel over its falloff falls to 1/255 and gives it an intensity of 0.01 × d² there. With the falloff attenuation2 = 2.55 × peak / (Y × intensity), the converted intensity is Y × intensity (`lampAttenuation2`). A constant falloff would end every light at its range, whatever its colour, and every lamp would be equally bright.

`rtx.lampLights.intensity` is the only strength setting, in the runtime's light units, so it carries the whole conversion from the lamp colour to light. It is set once per game against a night frame of the game's own rendering. Leave `rtx.hostCalibration.lightsEv` at 0 for the lamp lights: it scales every game light and is not a second lamp setting.

A starting value can come from physical units. One runtime light unit with the NUMOS sky is luxPerUnit lux (1.27e5 lux over the luminance of `rtx.atmosphere.sunIlluminance` × `sunIntensity`, about 7768 lux at the defaults). If a lamp of luminance Y is a bulb of L candela and one world unit is a metre, the starting value is L / (Y × luxPerUnit). For example, a lamp of the colour (2.0, 1.95, 1.7), luminance 1.94, taken as a 60 W bulb of about 64 cd, gives 64 / (1.94 × 7768), about 0.0042. The bulb is an assumption, not a measurement.

## On and off

The lamp colour decides the light every frame, so a dimmed lamp gives a dimmer light. A lamp whose colour is zero has no light. Lights are sent each frame, as a game sends its own lights. The runtime keeps a game light that stood still after the game stops sending it, so a lamp the game does not draw, for example because it is out of view, keeps lighting the room.

The lights are sent just before the frame is ray traced, which is at the first UI draw, or at the end of a frame without one. The order matters: the runtime takes a light that was last sent one frame earlier for one that moved, and gives its place to any new light within `rtx.uniqueObjectDistance`. Lights sent after the ray tracing all look one frame old, so one new lamp would take the lights of the others away for some frames. A lamp drawn after the ray tracing started goes with the next frame's lights, so it lights the picture one frame later, and stays lit while it is drawn. The vertex color lights are sent at the same point.

A lamp that is switched off is still drawn, with a lamp colour of zero, and that draw ends its light at once (`LampLightFrame`, `LightManager::releaseGamePointLights`). Lamps are told apart by where their mesh is placed, so all parts of one lamp count together, and a pass without the lamp colour does not end a light that another draw of the same lamp gives in that frame. A lamp switched off while it is out of view loses its light when it is next drawn. A mesh stored in world space has no placement of its own, so its light only ends with the runtime's usual rules.

Do not turn on `rtx.suppressLightKeeping` with lamp lights. It drops every light that was not submitted in the current frame, which in a live test left no lamp light at all.

## Shades and shadows

The light sits inside the lamp's shade. An opaque shade blocks the light's shadow rays, as a real shade does, so the light leaves through the shade's openings. The shade's own glow comes from its material, not from the light.

## Log

While the lamp lights are on, a `[LampLights]` line every 300 frames counts the draws with the lamp colour, the switched-off ones, those whose shader cannot run on the CPU, the skinned ones, those whose declaration has no readable position (the first 16 shaders are logged with their declaration), those without CPU vertex data, those placed outside the world, those with no glowing vertex or a failed run, the lights sent, and the lights released by a lamp drawn switched off.

`rtx.lampLights.logFrames` writes one `[LampFrame]` line for every frame that was ray traced at a UI draw: the frame, the lit lamps and how many of them have a light in the traced scene. The two numbers have to be equal. A lower second number is a lamp whose light is missing in that picture.
