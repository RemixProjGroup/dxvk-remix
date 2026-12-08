# Shader lighting capture

## Instruction-based vertex lights

`rtx.shaderLights.vertexShaderLights` (default false, restart required) recognizes straight-line SM3 vertex-shader Lambert point lights from instruction dependencies. It does not require CTAB names or configured registers. Supported terms have a uniform position and RGB coefficient, a normalized position-to-light direction, saturated normal dot direction, and `saturate(1 - distanceSquared * inverseRangeSquared)` attenuation. An original input COLOR0 must multiply the result so material color can be separated from lighting.

Packed secondary-color lighting is also recognized: independent light lanes can store their X/Y/Z positions and R/G/B coefficients in separate vectors and accumulate into COLOR1. Supported weights are `saturate(scale * dot(normal, delta / distance) + bias) * saturate(offset + slope * distance)^2`. The structure is inferred from arithmetic dependencies rather than register numbers, shader names, hashes or game identity. Material COLOR0 is preserved. Uniform additive ambient terms are excluded from analytic point-light extraction.

Each draw evaluates five sample positions through its original lighting expression and capture replay. Import proceeds only when the lighting coordinates agree with the captured world positions or their camera-view transform. Packed component order is resolved by testing axis permutations against the same replay samples. View-space lights are converted through the inverse capture camera. Packed distance attenuation derives a finite radius of `-offset / slope`, requiring a positive offset and negative slope for active lights. Valid lights are deduplicated per frame and enter the existing legacy point-light conversion. A zero RGB coefficient disables that emitter. Unknown spaces, varying light parameters, unsupported control flow, relative addressing, and different falloff models retain their existing capture behavior.

For recognized material-times-lighting COLOR0 products, capture writes the original input RGB with the original output alpha instead of the lit RGB. Separate COLOR1 lighting leaves material COLOR0 untouched. Original raster shader execution is unchanged. `[ShaderVertexLights]` reports the recognized shader, source color semantic and validated coordinate space. The existing `intensityScale` applies to imported vertex lights. Reconstructed sphere lighting approximates source Lambert/wrapped response and attenuation; it does not reproduce the original wrap curve or import ambient terms as point lights.

## Selected shader emission

`rtx.shaderEmission.enable` (default false) converts only pixel shader hashes explicitly listed in `rtx.shaderEmission.shaders` (empty by default). `intensityScale` defaults to 1. Configuration controls are in Experimental Settings → Shader Support. Usage is described in [ShaderLightingTools.md](ShaderLightingTools.md).

The instruction evaluator builds a bounded scalar expression graph once per shader and evaluates uniform float constants for each draw. It preserves DEF literals, arithmetic, min/max/saturation, reciprocal/square root, powers, and sin/cos expressions. A supported RGB output is either uniform or a uniform coefficient times one 2D texture read with unchanged TEXCOORD0. The source texture remains a ray-traced material texture; this is not CPU pixel shading. Animated uniform brightness therefore continues to change while the scene remains ray traced.

The normalized RGB coefficient uses the existing 8-bit legacy surface combiner, and peak HDR brightness becomes emissive intensity. Material tint and texture color follow the legacy material color-space convention, so this path is not a bit-exact linear shader-output baker. Render-target/depth inputs, UV arithmetic, texture blending/swizzles, varying RGB, discard, nonfinite results, and unsupported flow are rejected. Unsupported selection is logged instead of inventing emission. A shared texture does not make unrelated shaders emissive. This path currently targets opaque captured materials; it does not implement volumetric fog or arbitrary particle shading.

## Constant-table deferred lights

D3D9 deferred renderers can expose light data through their pixel shader constant tables. Shader Lights translates that data into Remix sphere or distant lights. It reads the constants before draw classification, including draws that are subsequently removed or rasterized.

`rtx.shaderLights.passSamplers` identifies lighting draws by the sampler names in their pixel shader. Every listed sampler must be used by the shader and bound to a render target or depth texture. `replacePasses` drops matching draws once a world-space capture camera is available and ray tracing is enabled. Matching draws do not trigger the UI injection boundary. HUD and other draws that do not match the profile retain their existing behavior.

The extraction formats are:

- `positionConstant`, `colorConstant` and `falloffConstant`: an explicit point position, RGB color and falloff. The reach is falloff.x + 1/falloff.y when y is positive.
- `volumeTransformConstant`: an affine matrix mapping positions to a unit light volume centered at zero. Its inverse gives the center and principal radii. `volumeTransformColumns` accepts three separately named float4 columns instead. These take priority over explicit position and direction constants.
- `directionConstant` and `colorConstant`: a vector pointing toward the light and RGB color. The emitted distant light points in the opposite direction.

With `viewSpace` enabled, the active capture camera converts input positions and directions into the scene's coordinate system. Volume matrices use the same conversion after inversion. Nonuniform volumes become sphere lights using their largest radius. Invalid matrices, ranges, directions and colors are rejected. Repeated descriptions of one light are deduplicated within a frame.

This imports analytic lighting parameters, not the original shaded image. Shader-specific falloff textures, projected cookies, spot cones and hemisphere ambient maps are not reproduced by this path. Matching passes for those effects are still removed when replacement is enabled. Sphere-light brightness can be adjusted with `intensityScale`; it does not imply an exact match to the game's falloff curve.

With `rtx.worldSpaceCapture.logChangingConstants` enabled, `[ShaderLights]` reports the last frame's unique imported lights and replaced passes every 300 frames. Both counts should be checked in a playable level. Turning ray tracing off keeps the original lighting draws.
