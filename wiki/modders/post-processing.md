# Post-processing effects

Remix Plus runs its post-processing as one ordered **stack**: built-in effects plus **RemixFX** effects, which are
files a mod or a game setup can ship. This page explains the stack, how to turn effects on and order them, how a game
can drive them, and where to start writing your own.

## The stack

```text
HDR lane                                  display lane                                    terminal
DoF -> Motion Blur -> Bloom -> [external HDR] -> Tonemapping -> NTSC/VHS -> Lens Effects -> [external display] -> sRGB + Dither
```

- **HDR effects** run on the linear image before tone mapping: Depth of Field, Motion Blur, Bloom and file effects
  that declare the HDR lane.
- **Tonemapping** (with color grading) and the final **sRGB + Dither** always run and cannot be moved.
- **Display effects** run after tone mapping: NTSC/VHS, Lens Effects (chromatic aberration and vignette) and file
  effects that declare the display lane.

Effects can be reordered only within their lane. The order is `rtx.postfx.stackOrder`, a comma-separated list of
stable IDs; a file effect appears as `external:<effect id>`. A saved order that breaks the lanes is repaired, so a
config file cannot move an HDR effect after tone mapping. Details:
[Post-processing stack](../../docs/PostProcessingStack.md).

## Turning effects on and ordering them

The panel is the **Post-Processing** section of the developer menu's **Rendering** tab, with the file effects'
settings under **External Effect Files**.

- **Post FX Enabled** (`rtx.postfx.enable`) switches every optional effect, built-in and file-based. The Medium, Low
  and Very Low graphics presets turn it off.
- Each optional effect has its own row toggle. Drag a row's grip to reorder it inside its lane; **Reset to Default
  Order** restores the default.
- A game's `rtx.conf` can set the order and the effects' states for its players:

  ```ini
  rtx.postfx.stackOrder = depth_of_field,motion_blur,bloom,tonemapping,ntsc_vhs,lens_effects,srgb_dither
  rtx.postfx.external.effectEnabledStates = my_effect=1
  ```

  `rtx.postfx.external.effectEnabledStates` (`<id>=1;<id>=0;...`) and
  `rtx.postfx.external.effectParameterValues` (`<id>/<param>=<v1> <v2> ...;...`) are the saved checkboxes and
  parameter values of file effects. A plugin can set them with `SetConfigVariable`; see
  [Controlling effects from a mod](../../documentation/RemixFx-Shader-Guide.md#8-controlling-effects-from-a-mod).

### Depth of field and NTSC/VHS

Both are built in and off by default. Depth of field runs in HDR, with a manual focus or a focus that follows the
measured depth at a focus point and drives a lens-based (focal length and f-number) blur. NTSC/VHS is a display-space
tape look (`rtx.ntsc.ntscEnable = True`), adapted from Kim2091's ntsc-simulator; see
[NTSC/VHS effect](../../NTSC.md).

## RemixFX effect files

A RemixFX effect is one `.remixfx.slang` file: a compute shader with its metadata in `//!` comments at the top. Put it
in `remix-shaders/` beside the game executable (searched recursively; `rtx.postfx.external.effectSearchPath`), and it
appears in **External Effect Files** as a row you can enable, reorder and tune. With hot reload on
(`rtx.postfx.external.hotReload`, the default), saving the file recompiles it.

- Compiling needs `slangc.exe`, searched for beside the Remix DLL and the game, or set with
  `rtx.postfx.external.slangCompilerPath`. Each compiled pass is cached beside the source as
  `<file>.remixfx.<entry point>.spv`. Ship those files with the effect so it runs on machines without a compiler.
- An effect reads the renderer's own data, not only the final colors: linear depth, motion vectors, world normals,
  albedo, roughness and the camera matrices.

Start here:

- [RemixFX shader guide](../../documentation/RemixFx-Shader-Guide.md): setup, a first effect step by step, multiple
  passes, history and file textures, porting from ReShade, debugging, performance and shipping.
- [RemixFX reference](../../docs/RemixFx.md): every directive, the shader interface and the options.
- The worked examples in [`examples/remixfx/`](../../examples/remixfx/README.md).

## Effects that follow the game

A parameter can follow a value that a game plugin publishes with `remixapi_SetGameValue`:

```text
//! remixfx param.fade = color4 1 1 1 0
//! remixfx param.fade.gameValue = __game.fx.fade
```

While the key is set, its value replaces the parameter, clamped to the declared range, and the panel shows it greyed
out. While it is not set, the user's value applies, so the effect still works without the plugin. This is how a
game's own screen effects, such as an explosion's flash or a damage tint, are carried over: the plugin publishes the
state, and the effect file says which parameter each key drives
([reference](../../docs/RemixFx.md#binding-a-parameter-to-a-game-value)).

Because the Medium, Low and Very Low presets turn **Post FX Enabled** off, a game can set
`rtx.postfx.external.runGameDrivenWithPostFxOff` (default off): an enabled effect that follows a game value the game
currently sets then runs on every preset.

A game can also lay its own grade over the color grade with the `__grade.*` game values while `rtx.tonemap.gameGrade`
is on ([Grade API](../../documentation/RemixGradeAPI.md)).
