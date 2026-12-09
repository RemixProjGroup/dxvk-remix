# Remix Grade API

How a game integration hands its own color grading (a weather's or location's look) to the tone mapper's
color grade. The grade itself (presets, blending, the editor) is `src/dxvk/rtx_render/rtx_color_grade.{h,cpp}`
and `rtx_color_grade_math.h`; [`RemixApi.md`](../docs/RemixApi.md), "Color grading", describes the typed API
(`SetColorGrade`, `SetColorGradePreset`, `MixColorGradePresets`), which replaces the grade on screen.

The game grade is a different thing: it is applied **on top of** whatever grade shows (the user's preset or
an API grade), every frame, so the user's look and the game's look combine. It is a `SetGameValue`
convention (see [`RemixApi.md`](../docs/RemixApi.md#game-state--setgamevalue--getgamevalue)); there is no typed
function for it.

## Switch

`rtx.tonemap.gameGrade` (default off, a checkbox in the tone mapping settings next to the grade preset). While
it is off the `__grade.*` values are stored but ignored. A game's `rtx.conf` turns it on for a plugin that
publishes them.

## Keys

All values are decimal text, whitespace-separated where there are several. A key that is not set, or does not
parse, is neutral. Set them whenever they change; the runtime reads them every frame on the render thread.

| Key | Value | Neutral | Effect |
|---|---|---|---|
| `__grade.saturation` | `s` | `1` | multiplies the grade's saturation |
| `__grade.contrast` | `c` | `1` | multiplies the grade's contrast (a power around mid gray) |
| `__grade.brightness` | `b` | `1` | multiplies the grade's balance (all three channels) |
| `__grade.tint` | `r g b amount` | amount `0` | pulls the color toward its luminance times `r g b` by `amount` (0..1), before the grade's matrix |

The result is clamped to the grade's ranges (`color_grade::clamped`). The math is
`color_grade::withGameGrade` in `rtx_color_grade_math.h`, unit tested in `tests/rtx/unit/test_color_grade.cpp`.

## Where it applies

The grade runs on linear scene color before the tone curve (`rtx_color_grade_math.h`, `Params`). A game's
own grading usually runs after its tone map, on display values, so the same numbers look somewhat stronger
in brightness and contrast here; a plugin may scale them.

## Not covered

A game's color lookup table (LUT) is not part of the grade; there is no `__grade.lut` yet.
