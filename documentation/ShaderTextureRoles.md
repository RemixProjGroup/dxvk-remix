# Colour textures read from the pixel shader

How the capture finds a surface's colour texture from its pixel shader's instructions, before anything is measured. How
to turn it on is in [WorldSpaceShaderCaptureGuide.md](WorldSpaceShaderCaptureGuide.md#find-colour-textures-by-measuring-them).

A pixel shader binds several textures, and only one of them is the colour the path tracer needs. The
[material probe](ShaderMaterialProbe.md) finds it by drawing the surface with changed textures, which takes from a few
frames to minutes, and a surface can show the wrong texture until then. With
`rtx.worldSpaceCapture.textureRolesFromShader`, the instructions answer first wherever they leave no choice, at the
surface's first draw. The probe measures the rest as before.

The pieces:

- `src/dxso/dxso_texture_roles.*` holds the rules. It works on the expression graph of `dxso_shader_math` that the
  [shader layers](ShaderLayers.md) also use, and on the texture reach of `dxso_input_reach`.
- `D3D9Rtx::readTextureRoles` (`src/d3d9/d3d9_rtx_texture_roles.cpp`) runs them once per shader and state and hands the
  answer on in the form of a measured one (`MaterialProbe::Recipe`, source `Shader`), so everything after it treats both
  alike, including the ground bake.

The order of authority is: the sampler name options, the static analysis of plain products, the instructions, the probe's
measurement, the heuristic.

## What is read from the expression

The colour written to oC0 is followed from its leaves up. For each of its three channels the reader keeps which textures
make a value 0 when their colour is 0, and which multiply every light and every other texture in it. Only a texture whose
red, green and blue reach the colour's red, green and blue can be the answer.

**Lights.** A diffuse light is a dot product of a direction made from interpolants with a direction made from constants,
also when it is written out as a sum of products, or a cube map read at the surface's normal. Known normals are the
vectors in such dot products, the vectors other directions are mirrored at, normals bent by a normal map, and the
interpolant the vertex shader hands the mesh's normal over in. A dot product with fixed weights that add up to 1 is the
brightness of a colour and not a light.

**Highlights.** A dot product or a cube map read with a mirrored direction, and a light raised to a power of 4 or more.
What a texture does inside a highlight does not make it the colour, and a highlight beside the paint does not count as
another colour.

## The rules

| The instructions show | Answer |
| --- | --- |
| exactly one texture multiplies every diffuse light in all three channels, and every other texture outside highlights | that texture |
| no light, exactly one texture, and the whole colour is 0 when it is 0, apart from highlights and from fades into another colour such as fog | that texture |
| no 2D texture reaches the colour, or it is light and highlights without a texture | no texture |
| the draw multiplies the scene behind it and is light that no texture multiplies | no texture (a light pass) |
| anything else | none: the probe measures |

There is no answer when several textures multiply each other (a paint and its detail texture, or a paint and a light map
without a light beside it), when layers are mixed, when a texture or a colour is added beside the paint, when only single
channels or the brightness of a texture reach the colour, when the texture is a volume, is read by the screen's
coordinates or at a coordinate worked out from light or another texture, and for shaders with instructions the graph does
not follow. `dxsoTextureRuleText` names each reason in the log.

## What an answer depends on

One answer is kept per pixel shader and state. The state is:

- which samplers have no texture. They read as (0, 0, 0, 1), which can take a layer or a glow out of the colour. A missing
  texture never makes the answer "no texture", and never turns one answer into another: it could be the paint itself or the
  only light, not loaded yet;
- which hold a depth texture or a render target written in this or the last frame. These are this frame's lighting or
  screen and never the answer. A target that has kept its contents for a frame within the last 60, such as a texture the
  game composes now and then, counts as a texture also while the game paints it anew;
- which hold a signed format, which holds normals or other data;
- whether the draw multiplies the scene behind it;
- the interpolant that holds the mesh's normal, which the vertex shader decides.

Constants do not enter the rules, but two kinds of them can take an answer back, and each draw checks its own
(`dxsoTextureRolesHold`). A tint or fade that multiplies every read of the texture and is 0 in all three channels takes the
texture out of the picture. And a power that a constant holds must be 4 or more where the highlight has a texture of its
own, since below that it would be a light. Bool constants need no key: an answer holds for both sides of a branch.

A draw without a texture the probe could measure is left alone, and keeps the route it has without the option.

## What is still measured

A draw with an answer schedules no colour measurement. Its opacity and the emission of its emission map are measured as
before, the opacity by a measurement of its own, since it is otherwise read along with the colour.

## Checking the answers

`rtx.worldSpaceCapture.checkTextureRoles` measures the answered draws all the same. The answer from the shader stays in
use, and each key whose measured answer differs is logged once per texture set and answer as a `[TextureRoles]` warning
with both answers and the rule. Every 300 frames a line gives the draws that agree, differ and wait for their
measurement. With this option or `rtx.materialProbe.logCensus`, each new shader and state is logged with its answer and
the rule, and a line gives the draws by rule.

A difference is not always the shader's fault. The probe sees one surface under one light: a glow can outshine a paint in
the dark, and a surface in shadow can show no colour at all.
`test_texture_roles` covers every rule with a small shader.

## Limits

- The rules describe how games light surfaces. They read what the instructions do, not what a texture was painted for. A
  shader whose only colour texture is a light map gives the light map, as the probe does.
- A colour that a shader builds from one channel of a texture and a tint is left to the probe.
- Where a missing texture leaves exactly one texture as the whole colour, and nothing can be told with all of them bound,
  the answer is the one that is drawn. That is right for a missing light map, detail texture or glow, and it names the glow
  of a surface whose paint is missing.
