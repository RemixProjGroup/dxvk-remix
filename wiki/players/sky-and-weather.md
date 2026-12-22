# Sky and weather

The NUMOS sky for players: turning it on, the haze, cloud and night settings, and weather presets.

## What NUMOS is

NUMOS is a physically based sky: an atmosphere, volumetric clouds, distance haze and ground fog, a sun, moons and a
night sky with stars. It comes from the separate [numos-sky](https://github.com/Kim2091/numos-sky) project and ships
inside the runtime (the `numos` folder next to the runtime). Without it, Remix Plus shows the game's own skybox.

## Turning it on

The sky is chosen by `rtx.skyMode`: `0` is the game's own sky (the default) and `1` is NUMOS. A game or mod that is
set up for NUMOS turns it on in its `rtx.conf`, and its plugin usually drives the sun, the moons and the weather from
the game.

To try it by hand, open the developer menu (Alt+X > **Developer Settings Menu**), go to Game Setup > Step 2 > Sky and
set **Sky Mode** to **Numos atmosphere**. A sky that is not set up for the game can sit at the wrong height or scale:
the [Remix Sky API](../../docs/RemixSkyAPI.md) lists the settings a game setup provides. Switching back to the
original game sky brings the game's sky back at once.

## Settings in the Alt+X menu

While NUMOS draws the sky, Alt+X > Graphics shows three more sections. They save to `user.conf`, and the graphics
presets do not change them. A game's `rtx.conf` values apply until you change them.

### Night Settings

| Setting | What it does |
| :-- | :-- |
| **Night Brightness** | Brightens moonlight, starlight and the night sky together. 0 is physically correct, which looks darker on a screen than to your eyes at night. Each step of 1 doubles the brightness. Daylight and your own lights do not change. |
| **Star Brightness** | Brightens or dims the stars and the Milky Way on top of Night Brightness. |
| **Moonlight Brightness** | Brightens or dims the moon's light on the world and the sky. |
| **Moon Disc Brightness** | Brightens or dims only the moon you see in the sky, not its light. |

### Haze Settings

| Setting | What it does |
| :-- | :-- |
| **Distance Haze** | Haze, fog and sun shafts in the air between you and distant terrain, buildings and clouds. |
| **Haze Amount** | How much dust and haze is in the air. Higher values give a hazier, whiter sky. |
| **Haze World Scale** | How far away the haze treats the world as being. 1 is real size. |
| **Ground Fog Visibility** | How far you can see through low fog, in meters. 0 turns ground fog off. |
| **Sun Shafts** | Lets buildings and trees shadow the haze. Costs some GPU time. |
| **Light Glow in Haze** | Lets lamps, fires and other lights glow in nearby haze. Walls and furniture block that glow, so a lamp does not light the haze on the other side of a wall. Costs more GPU time where many lights are close together. |

With the newer haze renderer, Sun Shafts also measures how much of the sky each bit of air sees. Haze in a room,
a cave or a narrow street then gets only the daylight that actually comes in through windows, doors and gaps,
instead of glowing as if it stood under the open sky. Walls do not let that light through to the other side.
Indoors, the haze is a light, even fog lit by the room's lamps and by the daylight through its windows.

### Cloud Settings

| Setting | What it does |
| :-- | :-- |
| **Clouds** | Draws volumetric clouds. |
| **Cloud Coverage** | How much of the sky is covered, from 0 (clear) to 1 (overcast). |
| **Cloud Density** | How thick and dark the clouds are. |
| **Cloud Type** | From 0 (flat layered cloud) to 1 (tall, puffy cumulus). |
| **Cloud Shadows** | How strongly clouds shade the ground, from 0 to 1 (physical). |
| **Cloud Quality** | **Quality** or **Performance**, which is faster with softer detail. |
| **Cloud Resolution** | How many cloud pixels are traced each frame: **Auto** (from your resolution and upscaling), **Full**, **Quarter** or **Sixteenth** (cheapest, noisy in motion). |

When a weather preset is showing, the settings it controls are marked "weather" and cannot be changed until the
weather changes.

The full list of sky settings is in the developer menu under Game Setup > Step 2 > Sky, with Sky, Clouds, Haze, Night
and Weather pages. The Developer Menu Guide tab calls these pages safe to try.

## Weather

Each weather is a preset file, `rtx-remix/weather/<name>.conf` (`rtx.weather.presetDirectory`). A preset sets the
clouds, haze, fog, sunlight and other sky settings for one kind of weather.

- **Game weather.** A game plugin reports the weather the game shows, and Remix Plus shows the preset bound to it
  (`rtx.weather.followGame`, on). When the weather changes, it blends to the new preset, over 10 seconds unless the
  preset sets its own time (`rtx.weather.transitionSeconds`).
- **A fixed weather.** `rtx.weather.preset` picks the preset shown while the game reports no weather that has a
  preset.
- Weather presets come with the game's setup or a mod. Creating and editing them is covered on the
  [weather presets](../modders/weather-presets.md) page, and the plugin side in the
  [Remix Sky API](../../docs/RemixSkyAPI.md).
