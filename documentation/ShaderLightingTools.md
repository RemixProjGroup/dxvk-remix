# Using shader lighting tools

Open Remix's Experimental Settings → Shader Support controls. These features are opt-in in ordinary game profiles; the standalone shader lab enables them in its isolated profile.

For lit surfaces whose textures or vertex colors are lost, enable **Recover Material Colors from Lit Shaders**. Check texture colors and animation in a playable scene. This separates recognized material products from normal-based lighting; unsupported math keeps the existing heuristic.

To import supported point lights calculated by a vertex shader, enable **Recover Vertex Shader Point Lights**, then restart the application. Check the runtime log for `[ShaderVertexLights]` and `[ShaderLights]`. The first confirms coordinate validation; the second reports unique submitted lights. `rtx.shaderLights.intensityScale` controls brightness. No shader constant/register bindings are needed for this path.

For emission, enable **Convert Selected Shader Output to Emission**. Candidate pixel shader hashes and supported/rejected expressions appear as `[ShaderEmission]` log lines. Put the desired hexadecimal hash into the shader list; multiple hashes are comma separated. Only tagged shaders convert. Adjust the emission intensity scale, and verify that other objects sharing the same texture remain unlit. Editing shader bytecode changes its hash and requires updating the selection.

The shader lab provides a source-shader selector, emission scale, night-mode switch, and a switch for the original vertex-light calculation. F5 recompiles and retags the selected lab shader. **Night** disables the fallback light and automatic exposure. Turn emission off to inspect imported analytic lights separately; turn source vertex lights off to inspect emission alone. Save a reproduction to preserve these choices with the camera and effect time.

See [ShaderLightingCapture.md](ShaderLightingCapture.md) for implementation details and supported math. A successful import log does not establish visual correctness for every draw or animation state.
