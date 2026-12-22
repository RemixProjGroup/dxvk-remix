# Zones

A zone is a place a mod marks out: a box or an ellipsoid (a sphere is an ellipsoid with equal sides) with a soft
edge, a name and a priority. Inside it, Remix does something different. Today a zone can change the fog there:
add fog to a valley, keep fog out of a room, or replace the fog in a cave with its own.

Zones need `rtx.zones.enable` (off by default). A mod that uses zones turns it on in its `rtx.conf`. Zone fog
also needs the NUMOS sky (`rtx.skyMode = 1`) with the v3 haze (`rtx.atmosphere.hazeMode` 1 or 2).

## In the mod's USD file

Zones live in their own section of the mod, `/RootNode/zones`, beside `/RootNode/meshes`, `/RootNode/lights` and
`/RootNode/logic`. Any prim there with a `remix:zone:shape` attribute is a zone. Prims without one are folders:
zones can be grouped in them, as deep as you like.

```
def Xform "RootNode"
{
    def Xform "zones"
    {
        def Xform "ValleyFog"
        {
            double3 xformOp:translate = (1200, -350, 80)
            float3 xformOp:rotateXYZ = (0, 0, 30)
            float3 xformOp:scale = (4000, 2500, 300)
            uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateXYZ", "xformOp:scale"]

            token   remix:zone:shape = "box"
            float   remix:zone:edgeFade = 0.3
            int     remix:zone:priority = 0
            bool    remix:zone:enabled = true
            string  remix:zone:world = ""

            bool    remix:zone:fog:enabled = true
            token   remix:zone:fog:mode = "add"
            float   remix:zone:fog:visibilityMeters = 60
            color3f remix:zone:fog:color = (0.9, 0.9, 0.9)
            float   remix:zone:fog:anisotropy = 0.3
        }
    }
}
```

**Place and size.** The zone is a cube (or a sphere) of size 1 around its prim's origin, placed, turned and
stretched by the prim's transform and those of its folders. The scale is the zone's full size: a scale of
4000 makes a box 4000 units wide. The transform is taken relative to `/RootNode`, so a zone is in the game's world
coordinates, the same coordinates a capture shows. A game that renders around a moving origin
(`rtx.worldOrigin.enable`) needs nothing extra: Remix subtracts the origin every frame, in double precision, so
the zone stays put in the world.

**Attributes.** Every attribute is optional except the shape; a missing one keeps the default.

| Attribute | Type | Default | Meaning |
|---|---|---|---|
| `remix:zone:shape` | token | | `box` or `ellipsoid` |
| `remix:zone:edgeFade` | float | 0.3 | Width of the soft edge, as a share of the size, 0 to 1. 0 is a hard edge, 1 fades from the centre on |
| `remix:zone:priority` | int | 0 | Higher is applied later and wins where zones overlap. Equal priorities keep the file's order, and mods keep the mod order |
| `remix:zone:enabled` | bool | true | Off: the zone is loaded but does nothing |
| `remix:zone:world` | string | empty | "Only in world": the zone counts only while the game reports this world (see below). Empty: always |
| `remix:zone:fog:enabled` | bool | false | Turns on the zone's fog |
| `remix:zone:fog:mode` | token | `add` | `add`: adds its fog to the fog around it. `remove`: keeps fog out. `replace`: replaces the fog with its own |
| `remix:zone:fog:visibilityMeters` | float | 60 | `add` and `replace`: how far one sees through its fog, in metres |
| `remix:zone:fog:removeShare` | float | 1 | `remove`: the share of the fog kept out, 0 to 1 |
| `remix:zone:fog:color` | color3f | (0.9, 0.9, 0.9) | How much of each colour the fog scatters. Dark values give smoke |
| `remix:zone:fog:anisotropy` | float | 0.3 | How much the fog glows toward lamps and the sun when looking at them, -0.95 to 0.95 |
| `remix:zone:fog:glow` | color3f | (0, 0, 0) | Light the fog gives off itself, as from fire or glowing gas |
| `remix:zone:fog:roomLight` | color3f | (0, 0, 0) | Even light in the fog, standing in for light bounced around a room |
| `remix:zone:fog:daylight` | token | `measured` | `none` is read but has no effect yet |

Zone names must be unique within a mod: a second zone with the same name is not loaded, and the log says so.
A zone with an unknown shape, one its transform flattens to nothing, or one with a number that is `nan` or `inf` is not
loaded either.

**Editing.** Saving the USD file while the game runs reloads the zones (the same hot reload as meshes and
lights). Only the zones section is read again.

## Only in world

Some games reuse the same coordinates for several worlds. In Fallout 4 and New Vegas every interior cell sits near
the origin, so a zone made for an interior would also show at the same spot outdoors. For those, set
`remix:zone:world` to the name of the world or cell the zone belongs to. The zone then counts only while the game
reports that name in the game value `__world.id` (see [`RemixWorldAPI.md`](RemixWorldAPI.md)). Until the game
reports a world, zones with a world set do not count. The game's plugin chooses the names; the developer menu shows
the current one.

## Checking zones in the game

The developer menu has a **Zones** section in the Enhancements tab:

- **Use Zones** switches `rtx.zones.enable`.
- **Show Zone Outlines** draws every zone over the picture, with a fainter second outline where its soft edge ends
  and the zone is at full strength. Blue: adds fog. Orange: keeps fog out. Green: replaces the fog. White: no fog.
  Grey: the zone does not count right now.
- The list shows each zone with its mod, priority and fog, whether it counts now (and if not, why), and how far
  inside the camera is: 1 inside, 0 outside, between in the soft edge.
- The switch in front of each zone turns it off for this session only, to compare the place with and without it.
- The line above the list counts the zones with fog, those in view and those used this frame.

## Cost and limits

Zone fog costs GPU time only where zones are in view. Remix uses at most 64 zones with fog at once: those in
view, nearest first. Where more than 8 of them overlap on screen, only the 8 with the highest priority add their
fog there. The menu and the log (once) say when that happens; spreading the zones out or merging some fixes it.
Zone fog fades out toward the end of the haze's near range (`rtx.atmosphere.aerialPerspectiveFroxelRangeMeters`), so a large
zone far away does not end at a hard line.

How the fog is computed is in the NUMOS design notes (`submodules/numos/docs/DESIGN.md`, "Local fog volumes").
