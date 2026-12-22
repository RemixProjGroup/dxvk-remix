# Remix Precipitation API

How a game integration drives the runtime's rain and snow (the raster particles,
[`RasterParticles.md`](RasterParticles.md)). It is a `SetGameValue` convention (see
[`RemixApi.md`](../docs/RemixApi.md#game-state--setgamevalue--getgamevalue)); there is no typed function for it.
The same strings cross the 32-bit bridge unchanged.

## Switch

`rtx.rasterParticles.enable` (default off). While it is off the `__precip.*` values are stored but ignored. A
game's `rtx.conf` turns it on for an integration that hides the game's own rain.

## Amounts

How much rain and snow falls comes from the weather presets of the sky provider
([`RemixSkyAPI.md`](../docs/RemixSkyAPI.md#presets)): `weather.rain = 0..1` and `weather.snow = 0..1` in a
preset file, blended like the rest of the preset when the weather changes. A game that reports its weather
(`rtx.weather.gameWeather`) therefore needs no code for intensity or transitions. Two amounts rather than an
amount and a kind, so a blend from rain to snow needs no switch.

## Keys

All values are decimal text, whitespace-separated where there are several. A key that is not set, or does not
parse, has the neutral value. Set them whenever they change; the runtime reads them every frame on the render
thread.

| Key | Value | Neutral | Effect |
|---|---|---|---|
| `__precip.scale` | `0..1` | `1` | multiplies the rain and snow amounts. Set it to 0 in interiors and wherever the game shows no weather. |
| `__precip.wind` | `x y z` | `0 0 0` | wind velocity in render-space axes, in metres per second. It is added to the fall velocity. |
| `__precip.timeScale` | `>= 0` | `1` | simulation speed: 0 while the game is paused, the game's slow-motion factor otherwise. |
| `__precip.amount` | `rain snow` | absent | two amounts (0..1) that replace the weather presets', for a game without preset bindings. |

`rtx.rasterParticles.rain` and `.snow` add to the amounts, for testing and for games without weather.

## Interiors with open sky

The runtime does not know what an interior is. Rain stops under cover by itself (shelter rays), so an
interior with open sky can leave `__precip.scale` at 1.
