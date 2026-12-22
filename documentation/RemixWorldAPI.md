# Remix World API

How a game integration tells Remix which world or cell the game shows. It is a `SetGameValue` convention (see
[`RemixApi.md`](../docs/RemixApi.md#game-state--setgamevalue--getgamevalue)); there is no typed function for it.

Games that reuse the same coordinates for several worlds need it. In Fallout 4 and New Vegas every interior cell
sits near the origin, so without it a zone made for one interior would also apply in every other interior and at
the same spot outdoors.

## Key

| Key | Value | Not set | Read by |
|---|---|---|---|
| `__world.id` | any text that names the world or cell the game shows, for example a cell or worldspace name | no world known | Zones with "Only in world" set (`remix:zone:world`, [`RemixZones.md`](RemixZones.md#only-in-world)), while `rtx.zones.enable` is on |

The plugin chooses the names. They only have to match what mods write in `remix:zone:world`, so use names a modder
can read off the game (an editor ID, a cell name), and keep them stable between versions. Set the value whenever
the world changes, before the first frame of the new world; the runtime reads it every frame on the render thread.
Erase it, or set it to an empty string, while no world is loaded.

A zone with a world set counts only while `__world.id` equals that text exactly (case matters). While the value is
not set, such zones do not count. Zones without a world always count.
