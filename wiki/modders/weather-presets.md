# Weather presets

With the NUMOS sky on (`rtx.skyMode = 1`), the look of the sky, clouds, haze and fog comes from **weather presets**.
A preset is a small file that overrides some sky settings; the game reports which weather it shows, and Remix blends
to the preset bound to it. This page is for authors of game setups and mods that ship presets. Players' sky settings
are in the Alt+X menu ([Sky and weather](../players/sky-and-weather.md)). The full reference is the
[Remix Sky API](../../docs/RemixSkyAPI.md).

## Preset files

Each preset is one file, `<name>.conf`, in `rtx.weather.presetDirectory` (default `rtx-remix/weather` in the game
folder). It lists the settings it overrides in `rtx.conf` syntax, plus keys of its own:

```ini
weather.bindings = 0012AB34, StormWeather
weather.transitionSeconds = 8
weather.enabled = true

rtx.atmosphere.cloudCoverageMean = 0.98
rtx.atmosphere.cloudDensity = x1.6
rtx.atmosphere.airTint = 0.55, 1.2, 0.1
rtx.atmosphere.cloudLayer2Enable = True
rtx.atmosphere.lightningStrikesPerMinute = 10
```

- `weather.bindings` lists the game weather ids the preset stands for. Ids are any strings the game has: form ids,
  editor names, classes.
- Any `rtx.atmosphere.*` setting may appear. While the preset shows, exactly those settings override the user's.
- A number or color written `x<value>` multiplies the user's own value (per channel for colors), so the preset
  follows the user's tuning.
- `weather.enabled = false` keeps the preset from answering to its bindings.
- NUMOS's own presets (Clear, Fair, PartlyCloudy, Cloudy, Overcast, Haze, Fog, Storm, Drizzle, Altostratus, and
  Cirrus) are written to the folder once and are then ordinary files. A deleted one stays deleted.

The settings, their ranges and descriptions are NUMOS's; every one is a `rtx.atmosphere.*` option listed in
[`RtxOptions.md`](../../RtxOptions.md).

## The Weather Presets editor

Open it from the developer menu: **Game Setup** tab, **Step 2: Parameter Tuning**, **Sky**, then the **Weather** tab
and **Open Weather Presets**.

- **Header:** the preset folder, how many presets have unsaved edits, **Save**, **Reload**, and **Files & seeds** for
  the seed and file tools.
- **Status strip:** the game's weather, the preset bound to it and what the sky shows; **Follow game weather**
  (`rtx.weather.followGame`), **Ease** (`rtx.weather.transitionSeconds`, 10 seconds by default), the preset shown
  without a game weather (`rtx.weather.preset`), and **Look...** to tune the current weather with the normal Sky
  sliders or save the current look to it.
- **Preset list:** custom presets, then the built-in ones, with **Add**, **Duplicate** and **Delete**.
- **Editor:** click the name to rename the preset and its file. **Enabled**, **Preview** (shows the preset whatever
  the weather), **Revert** and **Reset to built-in** sit next to it, and a menu holds **Save as new file**. The
  weathers it applies to show as chips: x removes one, **+ Add** binds the current weather or a typed id. The editor
  lists only the settings the preset overrides; **Add setting...** searches the rest, and **Show all settings** lists
  the inherited ones dimmed, where a click overrides one. Edits apply live.

You can also edit the files by hand and press **Reload**.

### Seeds

Under **Files & seeds**: **Randomize** shows a random weather (each weather field drawn from its slider range; the
cloud base, colors and the user's settings stay as they are) and puts its seed in the box, **Load from seed** applies
a seed, **Copy seed** copies the current sky, and **Save seed as preset** writes the seed's look to a new preset file.

### Importing older preset files

`rtx.weather.legacyPresetFile` names a preset file in the older single-file format (`[name]` sections). Each section
is converted into `<name>.conf` once; a same-named preset takes the converted look, keeps its bindings and is backed up
as `<name>.conf.bak`. The conversion table is in the
[Remix Sky API](../../docs/RemixSkyAPI.md#older-preset-files).

## How games report weather

A game integration sets these options, all not saved, whenever they change:

| Option | Value |
| :-- | :-- |
| `rtx.weather.gameWeather` | The current weather: one id, or several separated by commas, most specific first (`"0012AB30, ClearWeather, pleasant"`). |
| `rtx.weather.gameWeatherOutgoing` | The weather being left, when the game blends weathers itself. |
| `rtx.weather.gameWeatherBlend` | 0 to 1: the game's own blend, followed exactly. -1 (default): Remix blends over the preset's transition time. |

For each reported list, Remix picks the first id a preset is bound to. A preset bound to a broad id, such as a weather
class, therefore covers every weather no other preset names, including weathers added by other mods.

A game can also report live sky values that it computes every frame, such as fog visibility and sunlight, with the
`__sky.settings` game value, and an exposure bias with `__sky.exposureBias`. While `rtx.weather.gameSky` is on (default
off), they are laid over the presets, which fill in what the game does not report
([Remix Sky API](../../docs/RemixSkyAPI.md#live-sky-settings-from-the-game-__skysettings)).

## Blending

When the weather changes, Remix eases from the old preset's look to the new one over the new preset's
`weather.transitionSeconds`, or `rtx.weather.transitionSeconds` when the preset sets none. When the game reports its
own blend (`rtx.weather.gameWeatherBlend` from 0 to 1), Remix follows it instead. Settings a preset does not list keep
the user's values throughout.
