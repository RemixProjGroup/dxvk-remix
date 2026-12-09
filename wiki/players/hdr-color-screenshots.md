# HDR, color and screenshots

HDR10 output, the tone curve, color grade presets, auto exposure and taking screenshots.

## HDR10 output

HDR follows Windows. When the game creates its window and Windows has HDR on for that display, Remix Plus outputs
HDR10 (BT.2020, PQ, on a 10-bit swap chain) and rolls highlights off toward your display's peak brightness. With HDR
off in Windows, the output is plain SDR and the HDR settings are hidden.

- To always get SDR, untick Alt+X > Graphics > **Allow HDR Output (after restart)** (`rtx.tonemap.hdrEnabled`) and
  restart the game.
- HDR10 output comes from the D3D9 swap chain. A game that renders through a D3D11 host plugin gets SDR.
- Three settings describe your display. They are in the developer menu's tone mapping settings and save to
  `user.conf`:

| Option | Default | What it sets |
| :-- | :-- | :-- |
| `rtx.tonemap.hdrPeakNits` | 1000 | Your display's peak brightness, in nits. Set it to what the display reports, for example in the Windows HDR Calibration app. |
| `rtx.tonemap.hdrPaperWhiteNits` | 203 | The brightness of the scene's mid-tones. Raise it for a brighter image. |
| `rtx.tonemap.hdrUiNits` | 203 | The brightness of the game's interface and the Remix menu. |

## The tone curve

Remix Plus has one tone curve, by TheGreatHmmmmm: a smooth shoulder that keeps colors natural as they get bright.
`rtx.tonemap.primaries` picks the color basis it works in (Primaries 1, Primaries 2 or BT.709). The developer menu's
tone mapping settings show the curve as a chart with handles for exposure, contrast and, in HDR, peak brightness.

## Color grade

A color grade is a look applied before the tone curve: a color matrix, color balance, saturation, contrast and curve
shape. Pick one in Alt+X > Graphics > **Color Grade** (`rtx.tonemap.gradePreset`).

- The built-in grades are **None** (the default), **Warm Amber** and **Olive Green**.
- Other grades are files in `rtx-remix/colorgrade/<name>.conf` (`rtx.tonemap.gradePresetDirectory`). A game or mod can
  ship its own, and its `rtx.conf` can pick a default.
- The developer menu's tone mapping settings edit grades live, with Save, Save As, Revert and Delete. Built-in grades
  can only be saved under a new name.
- A new grade replaces the old one at once by default. `rtx.tonemap.gradeBlendSeconds` blends to it over that many
  seconds instead.
- The graphics presets never change the grade.

A game can also set grades through the Remix API, for example to follow its own weather or menus. Choosing a grade in
the menu shows that grade again. See [RemixGradeAPI.md](../../documentation/RemixGradeAPI.md).

## Auto exposure and pre-exposure

**Auto exposure** is on by default (`rtx.autoExposure.enabled`). It meters the light falling on the scene with the
surfaces' own colors divided out, weights the middle of the screen most, slightly below center so a bright sky counts
for less, and leaves out the view model. A single invalid pixel cannot stick the exposure. `rtx.tonemap.exposureBias`
shifts the result brighter or darker. The settings are under Rendering > Post-Processing in the developer menu.

**Pre-exposure** (`rtx.preExposure.enable`, on) keeps dark night scenes and bright daylight precise by scaling the
light to the current exposure before it is stored. It does not change the final image, so there is nothing to set.

## Screenshots

Press **Print Screen**, or **Take Screenshot** in Alt+X > General > Screenshots.

- The screenshot is the game's frame with its own interface, without the Remix menu or the DXVK HUD. It is written in
  the background, so the game does not hitch.
- In SDR, one PNG is saved.
- In HDR, two are saved: `<exe>_<date>_<time>_HDR.png`, a 16-bit HDR PNG, and `..._SDR.png`, the same image mapped for
  SDR viewers. The HDR file carries a PQ color profile, as the NVIDIA app writes it, so viewers that understand it show
  it correctly.
- Files go to a `Screenshots` folder next to the game's executable. **Screenshot Folder** (`rtx.screenshot.folder`)
  sets another folder; a relative path is relative to the game's executable.
- **Screenshot Key** (`rtx.screenshot.hotkey`) sets another key.

The HDR screenshot files come only from D3D9 HDR10 output.
