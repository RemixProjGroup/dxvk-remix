# Remix Sky API

How a game integration drives the sky, the clouds and the weather while `rtx.skyMode` is `1` (NUMOS).
The sky is the standalone NUMOS library (`submodules/numos`); the runtime adapter is
`src/dxvk/rtx_render/rtx_numos*.{h,cpp}`. There is no dedicated sky function in the remix API: everything is
an option set with the standard `SetConfigVariable` (see [`RemixApi.md`](RemixApi.md#configuration--setconfigvariable)).

Two surfaces:

1. **Settings**: every NUMOS setting is an option under its own key, `rtx.atmosphere.*`, so the integration
   can set any of them (the sun from the game clock, a moon, the world scale).
2. **Weather**: the integration reports which weather the game shows, by id; the weather presets bound to
   those ids (files, edited in the dev menu) set the look.

Value syntax for `SetConfigVariable`: floats as decimal text (`"15.0"`), booleans `"True"`/`"False"`, vectors
`"x, y, z"`.

## 1. Settings: `rtx.atmosphere.*`

The list of settings, their defaults, ranges and descriptions is NUMOS's: `submodules/numos/include/numos/settings_fields.inl`.
The runtime registers each one as an option at start-up (`rtx_numos_settings.h`); the dev menu shows them
all under Sky (generated from the same table, with each description as its tooltip). Deprecated keys still
load and are migrated to their replacements with a log notice.

Scale migration (NUMOS scale/world-scale): `cloudWorldCompression`, `cloudUnitsPerMeter`,
`aerialPerspectiveWorldCompression` and `aerialPerspectiveFroxelUnitsPerMeter` are retired in favour of
`worldScale`. The migration keeps the clouds exactly where they were (`worldScale` = clouds' units per metre /
(`unitsPerMeter` x `cloudWorldCompression`), `unitsPerMeter` untouched) and logs a warning naming the haze or the
fog if their old scales differed, since those now follow the clouds'.

Keys an integration typically pushes:

| Key | Use |
|---|---|
| `rtx.skyMode` | `1` = NUMOS sky (`0` = the game's skybox) |
| `rtx.atmosphere.sunElevation`, `sunRotation` | the sun from the game clock, degrees (or `timeCycleEnable` + `timeOfDayHours` to let NUMOS run the clock). While the D3D9 frontend reads the sun from the game's own shader constants (`rtx.gameSky.enable`, [WorldSpaceShaderCapture.md](../documentation/WorldSpaceShaderCapture.md)), that direction places the sun instead and these two keep their values. |
| `rtx.atmosphere.unitsPerMeter` | game units per real meter: a measurement of the game (Gamebryo engines about 70, centimeter engines 100) |
| `rtx.atmosphere.worldScale` | the sky's size relative to the game's world (default 1). NUMOS renders everything at full scale in its own metres; one NUMOS metre is `unitsPerMeter x worldScale` game units. Below 1 shrinks the whole sky (clouds, haze, fog, lamp glow, lightning) together; settings in metres/km are NUMOS metres and shrink with it, settings in world units do not |
| `rtx.atmosphere.groundLevelAuto` | default on: altitude zero (cloud bases, height fog, sky) is the measured ground under the player, from rays against the scene's TLAS, low-passed over `groundSmoothingMeters` (NUMOS metres, default 4000). Off: `groundLevelWorldUnits` |
| `rtx.atmosphere.groundLevelWorldUnits` | manual ground level (engine units along the up axis); the fallback while Auto has measured nothing |
| `rtx.atmosphere.useCameraWorldOverride`, `cameraWorldOverride` | the real camera world position, for engines whose view matrix carries no translation |
| `rtx.skyProvider.worldChangeCount` | `NoSave`. Bump it (any new value) when the world under the camera may be a different one: a save loaded, an interior or another worldspace entered. The automatic ground level then discards what it measured and re-measures. A teleport that moves the camera beyond `rtx.atmosphere.cloudAnchorCutKm` is detected without it; a plain camera cut is not treated as a world change. |
| `rtx.atmosphere.moon<N>.*` (N = 0..3) | game moons: `enabled`, `elevation`, `rotation`, `angularDiameter` (degrees; the old `angularRadius` key is migrated), `phase`, `color`, ... |

While a weather preset shows, the keys it lists override the user's values (section 2), so a pushed key that
a preset also sets is hidden while that preset shows.

## 2. Weather: `rtx.weather.*`

### Reporting the game's weather

All `NoSave`; set them whenever they change (every frame is fine).

| Key | Value |
|---|---|
| `rtx.weather.gameWeather` | the current weather: one id, or several separated by commas, **most specific first** (`"0012AB30, ClearWeather, pleasant"`). Ids are any strings the game has: FormIDs, editor names, classes. Empty = none. |
| `rtx.weather.gameWeatherOutgoing` | the weather being left, same form, when the game blends weathers itself |
| `rtx.weather.gameWeatherBlend` | `0..1`: the game's own blend from outgoing to current, followed exactly; `-1` (default): the runtime blends to a new weather over the preset's transition time |

The runtime picks, for each reported list, the first id a preset is bound to. A preset bound to a broad id (a
class) therefore covers every weather no other preset names, including modded ones.

### Presets

One file per preset, `<name>.conf`, in `rtx.weather.presetDirectory` (default `rtx-remix/weather` in the game
folder). A preset lists the settings it overrides, in rtx.conf syntax, plus keys of its own:

```
weather.bindings = 0012AB34, StormWeather
weather.transitionSeconds = 8
weather.enabled = true

rtx.atmosphere.cloudCoverageMean = 0.98
rtx.atmosphere.cloudDensity = x1.6
rtx.atmosphere.airTint = 0.55, 1.2, 0.1
rtx.atmosphere.cloudLayer2Enable = True
rtx.atmosphere.lightningStrikesPerMinute = 10
```

Any `rtx.atmosphere.*` key may appear (weather fields and others: the sun, cloud colour, a dust layer). While
it shows, exactly those keys override the user's settings. A number or a colour written `x<value>` is a
multiplier on the user's own value (`x0.75, 0.9, 0.6` per channel), so the preset follows the user's tuning.
A key written `v3.rtx.atmosphere.<name> = <value>` applies over the preset's own keys only while
`rtx.atmosphere.hazeMode` is not Legacy, so one preset can move its fog to the v3 haze (for example cloud layer 2
off and rolling fog on) and keep its legacy look. These take absolute values only. Under v3 a `key=base` entry
from `__sky.settings` leaves such a key alone, and tuning under v3 stores such a key back into the v3 lines. The
editor lists them under Haze v3 overrides.
`weather.enabled = false` keeps the preset from answering to its bindings. `weather.rain = 0..1` and
`weather.snow = 0..1` set how much rain and snow the raster particles show while the preset shows (default 0,
blended like the sky; [`RemixPrecipAPI.md`](../documentation/RemixPrecipAPI.md)). NUMOS's own presets (Clear, Fair,
PartlyCloudy, Cloudy, Overcast, Haze, Fog, Storm, Drizzle, Altostratus, Cirrus) are written to the folder once (a
deleted one stays deleted), and are then ordinary files.

Edit them in the dev menu: Sky > Weather > Open Weather Presets opens the editor window.

- The header line shows the preset folder (the full path in its tooltip) and how many presets have unsaved
  edits, with Save, Reload and Files & seeds, which shows the seed and file tools.
- The status strip shows the game's weather, the preset bound to it and what the sky shows. Below it are
  Follow game weather, Ease (`rtx.weather.transitionSeconds`), the preset shown without a game weather
  (`rtx.weather.preset`), and Look..., which tunes the current weather with the normal Sky sliders or saves
  the current look to it in one click.
- On the left is the preset list: the custom presets (every preset that is not one of NUMOS's), then the
  built-in ones, with each preset's share of the sky, and Add, Duplicate and Delete. Drag the bar beside it to
  resize it.
- On the right is the selected preset's editor. Click the name to rename the preset and its file. Next to it
  are Enabled, Preview (shows the preset whatever the weather), Revert, Reset to built-in and a menu with Save
  as new file. The weathers it applies to show as chips; x removes one and + Add binds the current weather
  or an id typed in. It can have its own transition time.
- The editor lists only the settings the preset overrides, by section, each with its value and an x that
  removes the override. Add setting... searches every other setting. Show all settings also lists the
  inherited ones, dimmed at the value the sky shows without the preset; a click overrides one. Edits apply
  live.

Or edit the files and press Reload.

The seed tools (Files & seeds, Seed tab): Randomize shows a random weather, Load from seed applies the seed in
the box, Copy seed copies the current sky, and Save seed as preset writes the seed's look to a new preset file. Randomize draws each NUMOS
weather field that has a row in the editor uniformly from that row's slider range (switches on or off with
equal chance). It leaves the cloud base, the second layer's base and camera offset, the fog base, the haze
world scale, the colours and every other setting as they are, and does not change the user's settings: the
random weather shows like a held seed.

### Older preset files

`rtx.weather.legacyPresetFile` (`NoSave`, usually set by the game integration) names a preset file in the
older single-file format: `[name]` sections with `weather = <hex id> <name>` lines and the in-tree atmosphere's
keys, absolute or `x<value>`. Each section is converted into `<name>.conf` once
(`.legacy-presets-imported` in the preset folder records which). A preset of the same name, in any case, takes
the converted look, keeps its own bindings after the section's, and is backed up as `<name>.conf.bak` first.
The editor's Import again converts every section again. The file itself is only read.

| Old key | Preset key | Conversion |
|---|---|---|
| `enabled` | `weather.enabled` | same |
| `weather` | `weather.bindings` | the hex id (`%08X`) and the name both become ids |
| `coverage` | `cloudCoverageMean` | same |
| `density` | `cloudDensity` | absolute: keeps its ratio to the default (x 20 / 6.7); `x` unchanged |
| `profileDepthKm` | `nvdfProfileDepthKm` | absolute: keeps its ratio to the default (x 0.12 / 0.7); `x` unchanged |
| `cloudDepthMeters`, `cloudColor` | same names | same |
| `layer2Enable` | `cloudLayer2Enable` | same |
| `layer2FollowPlayer` | `cloudLayer2FollowCamera` | same |
| `layer2PlayerOffsetMeters` | `cloudLayer2CameraOffsetMeters` | same |
| `layer2BaseMeters`, `layer2DepthMeters` | `cloudLayer2BaseHeightMeters`, `cloudLayer2DepthMeters` | same |
| `layer2Density`, `layer2Coverage` | `cloudLayer2DensityScale`, `cloudLayer2CoverageMean` | same |
| `layer2Color` | `cloudLayer2Albedo` | its ratio to the cloud colour, at most 1 (NUMOS's migration of `cloudLayer2Color`) |
| `airDensity`, `hazeDensity` | `airDensity`, `aerosolDensity` | same |
| `airScattering` | `airTint` | absolute: divided by the user's `rayleighScattering`; `x` unchanged |
| `hazeScattering` | `aerosolTint` | absolute: divided by the user's `mieScattering`; `x` unchanged. The tint also scales the haze's absorption |
| `sunIlluminance`, `lightningColor` | same names | same |
| `lightningPerMinute` | `lightningStrikesPerMinute` | same |
| `aerialCompression` | `hazeWorldScale` | a multiplier: haze that reads c times as far is `x` 1 / c of the user's haze world scale |
| `fogDistanceUnits`, `fogColor` | none | these drove Remix's global volumetric fog (`rtx.volumetrics.*`), not NUMOS; not converted. NUMOS's height fog (`fogVisibilityMeters`, `fogAlbedo`) is set in the editor's Fog section |

The log names the keys a section had that were not converted.

### What shows

1. While tuning a weather in the editor: the user's settings alone, which hold the look being tuned.
2. The preset previewed in the editor.
3. A seed applied, or a random weather, from the Weather Presets window, until the game weather or the chosen preset changes.
4. The enabled preset bound to `rtx.weather.gameWeather`, while `rtx.weather.followGame` is on (default).
5. `rtx.weather.preset` (the dev menu's chooser; saved in the config).
6. Otherwise the settings alone.

Over whichever of 3 to 6 shows, the game's live sky settings (`__sky.settings`, below) apply while
`rtx.weather.gameSky` is on.

Changes blend over the target preset's `weather.transitionSeconds`, else `rtx.weather.transitionSeconds`
(default 10). Weather fields blend by NUMOS's rules (visibilities as extinction, angles the short way round,
the second cloud layer as a unit); other numbers and colours interpolate; switches and integers change halfway.
Starting or ending a tuning session switches at once.

## Live sky settings from the game: `__sky.settings`

A game whose own weather system computes the look every frame (fog distances and colors, sunlight color,
blended through its weather transitions) can report the NUMOS settings that follow from it, through
`SetGameValue`, instead of authoring a preset per weather.

| Key | Value |
| :-- | :-- |
| `__sky.settings` | `"key=value;key=value;..."`: NUMOS setting names (section 1, with or without `rtx.atmosphere.`) and values in config syntax, such as `"fogVisibilityMeters=420;fogAlbedo=0.8;sunIlluminance=1.1, 0.8, 0.6"`. `key=base` takes the user's own value back from the presets (for a preset look the game's values replace). `key*=value` (one factor, or one per channel for a color) multiplies what the presets show instead, for a game quantity that is relative, such as how the sunlight's color shifts through the day. `key+=value` adds to what they show, for a quantity in stops, such as `moonlightGainStops+=1.5`: the user's own setting for it still counts. Set it whenever a value changes (every frame is fine); an empty value reports nothing. |

While `rtx.weather.gameSky` is on (default off; a game's `rtx.conf` turns it on), the reported settings are laid
over what the weather presets show, every frame, and the presets fill in only the settings the game does not
report. The game's values are not blended by the runtime: the game reports them already blended. They are
not applied while a preset is previewed or tuned in the Weather Presets window, and the window lists the
settings the game set. Unknown keys and unparsable values are ignored.

The game's light level can also set the exposure:

| Key | Value |
| :-- | :-- |
| `__sky.exposureBias` | `"<stops>"`: an exposure bias on top of `rtx.tonemap.exposureBias` while `rtx.weather.gameSky` is on, clamped to +-8. Auto exposure meters every weather to about the same brightness, while a game's own image is darker under an overcast sky than in sunshine; the game reports by how much, for example log2 of its light over a clear day's. |
| `__sky.nightCompensation` | `"<0..1>"`: how much of the Halo Meter's night compensation (`rtx.autoExposure.halo.compensationNightStops`) applies while `rtx.weather.gameSky` is on. 1 or unset = all of it. The meter only knows how dark a scene is, so a dim interior gets darkened like a night; a game that shows its interiors at normal brightness sends 0 inside and 1 outside. |

The mapping from a game's quantities to NUMOS settings is the integration's. Fog that is a color rather than a
lit medium maps onto `fogTint` (the fog's albedo per channel), so NUMOS still lights it by the sun and sky.

## Lightning from the game: `__sky.*`

A game that flashes its own sky can have the clouds' lightning flash with it, through `SetGameValue`.

| Key | Value | Effect |
| :-- | :-- | :-- |
| `__sky.lightningStrike` | `"<n>"` or `"<n> <x> <y> <z>"` | Each new value is one strike, on the next frame. `n` is any number that changes with every strike, such as a count. With a position (render space, the space of the API's instances) the strike is there. Without one it is placed as an automatic strike is. |
| `__sky.lightningFromGame` | `"1"` | The automatic strikes stop (`rtx.atmosphere.lightningStrikesPerMinute` and the weather presets' rates read as 0), so the sky flashes only when the game does. Any other value or no value leaves them on. |

A strike follows `rtx.atmosphere.lightningEnable` and the lightning settings like any other: the flash's brightness, colour and restrikes are NUMOS's.

## Interiors: `__sky.interior`, `__sky.sealed`

| Key | Value | Effect |
| :-- | :-- | :-- |
| `__sky.interior` | `"1"` or `"0"` | `"1"` while the player is in an interior cell. A game that keeps its last exterior weather indoors (so that leaving does not flash another weather) sets it, and NUMOS turns off what has no place in a room: cloud layer 2, a ground-hugging deck that would otherwise fill it as a grey band. The v3 haze switches to the indoor medium: an even fog (`rtx.atmosphere.hazeInteriorFogVisibilityMeters`, or the game's fog with `rtx.numos.gameFogInHaze`) with no outdoor atmosphere, and its ground level stays where the camera entered. The sun and the sky still light the haze where they come in through windows and doors, as Sun Shafts (`rtx.atmosphere.aerialPerspectiveSceneShadow`) measures them; with Sun Shafts off, or no scene to trace, the haze indoors gets no sun or sky. The weather itself is untouched, so the exterior look is back the frame the value returns to `"0"`. No value reads as `"0"`. |
| `__sky.sealed` | `"1"` or `"0"` | Optional, read only while `__sky.interior` is `"1"`. `"1"` tells NUMOS that the plugin has verified the space has no openings to the outside (no windows, doors or holes that let daylight in), and the haze then gets no sun or sky light at all. Leave it unset when unsure: a wrong `"1"` darkens a room that has windows, while a missing one only leaves the measured light, which can leak through gaps in walls or geometry the game does not draw. No value reads as `"0"`. |

## The game's original sky: `__sky.originalLight`, `__sky.originalFog`, `__sky.originalStops`, `__sky.originalExposureBias`

With `rtx.skyMode` 0 the picture shows the sky, clouds and weather the game draws. That picture lights the scene as a
sky does, but it has no sun or moon of its own. A game reports them through `SetGameValue`. The keys are read only in
this mode and while `rtx.weather.gameSky` is on, so a game can set them all the time.

| Key | Value | Effect |
| :-- | :-- | :-- |
| `__sky.originalLight` | `"<x> <y> <z> <r> <g> <b>"` | A distant light with the size of the sun. `x y z` points toward the sun or the moon in render space. `r g b` is what a white surface that faces it reflects, as linear color, where 1 is the white of the sky's picture. It takes the place of the fallback light. No value, a black light or a direction without a length gives no light. |
| `__sky.originalFog` | `"<start> <end> <power> <r> <g> <b>"` | Fog over everything the camera sees except the sky, which has the game's own fog in its picture. It begins at `start` and is complete at `end`, in render space units along the view ray. In between, its share is the share of the way to the power of `power`. It is mixed in as a game's own shaders do it, in display color and not in linear light, so a thin fog does not lift the shadows. `r g b` is linear color with the scale of `__sky.originalLight`. It takes the place of the fog of the game's draws, needs `rtx.enableFog`, and has no effect while `rtx.volumetrics.enable` is on. An end that is not behind the start, or a power that is not positive, gives no fog. |
| `__sky.originalStops` | `"<stops>"` | Makes the sky's picture, its light and its fog brighter or darker together, on top of `rtx.skyBrightness`, limited to +-16. A game's picture of the night is only a little darker than that of the day, so a game sends a lower value at night to give its lamps their weight. |
| `__sky.originalExposureBias` | `"<stops>"` | An exposure bias on top of `rtx.tonemap.exposureBias` and `__sky.exposureBias`, limited to +-16. Auto exposure meters the sky's picture together with the ground, so a game whose original sky is bright beside its ground corrects the whole picture here. |

The Remix menu for players shows the choice between the two skies under Sky Settings while `rtx.weather.gameSky` is on.

## Under water: `__water.fog`

A game sets `__water.fog` through `SetGameValue` while its camera is under water, and clears it (an empty value) when the
camera leaves the water. It is read under both skies while `rtx.weather.gameSky` is on.

| Key | Value | Effect |
| :-- | :-- | :-- |
| `__water.fog` | `"<start> <end> <power> <r> <g> <b> <surface>"` | The fog of the water around the camera. `start`, `end` and `power` work as in `__sky.originalFog`, and `start` may be negative, which fogs what is close to the camera too. `r g b` is the linear color of the exposed picture where the fog is complete, times `rtx.skyBrightness`, so the water looks the same at every exposure. `surface` is the height of the water's surface along the up axis in render space. As in a game's own shaders, the fog covers the whole view ray, also the part above the surface, and the sky. It takes the place of every other depth-based fog and of the aerial perspective, needs `rtx.enableFog`, and has no effect while `rtx.volumetrics.enable` is on. |

The value also switches on the look of `rtx.underwater.*` (weaker sunlight, caustics and darkening with depth) for every
surface below `surface`, whatever `rtx.underwater.enable` and `rtx.underwater.surfaceHeight` are set to.

## Other controls

- Test Strike (dev menu, Sky): one lightning strike now.
- Seed (Weather Presets window): copy the whole sky (settings, weather and the clouds' accumulated motion) as
  text, or apply a pasted one. Seeds are compatible with the NUMOS viewer.
- `rtx.skyProvider.argsProbe` (diagnostic, not saved): sky misses turn green when the ray tracing passes read
  this frame's NUMOS arguments, red otherwise.

## See also

- NUMOS's own documentation: `submodules/numos/docs/DESIGN.md`.
