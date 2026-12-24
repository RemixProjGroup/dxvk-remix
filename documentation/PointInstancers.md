# Point instancers in mods

A USD `PointInstancer` places many copies of a few meshes with one prim: grass, stones, a forest. Use one instead of a
prim per copy when a mesh appears more than a few times. All copies share their geometry, and the cost per frame on the
CPU depends on the number of instancers, not on the number of copies.

## Distance culling

Copies far from the camera are left out. These options decide it for all instancers:

| Option | Meaning |
|---|---|
| `rtx.pointInstancer.cullingRadius` | Copies farther away than this are left out. |
| `rtx.pointInstancer.fadeStartRadius` | From here on, more and more copies are left out, so the edge is not a hard line. 0 turns this off. |
| `rtx.pointInstancer.enable` | Turns the distance culling off for every instancer. |

An instancer can set its own distances, so that pebbles disappear early and trees stay to the horizon:

```usda
def PointInstancer "pebbles"
{
    custom float remix:cullingRadius = 800
    custom float remix:fadeStartRadius = 500
    ...
}

def PointInstancer "trees"
{
    custom float remix:cullingRadius = 0
    ...
}
```

| Attribute | Meaning |
|---|---|
| `remix:cullingRadius` | Takes the place of `rtx.pointInstancer.cullingRadius`. 0 means that the copies are never left out. |
| `remix:fadeStartRadius` | Takes the place of `rtx.pointInstancer.fadeStartRadius`. 0 means no fade. |

- A missing attribute stands for the option.
- The distances are in world units of the game, like those of the options. A transform on the instancer or on the
  replaced object does not scale them.
- The distance is measured from the camera to the origin of each copy.
- The fade needs a start below the culling distance. Otherwise there is none.
- Culled copies are gone for reflections and shadows too. Give copies that throw long shadows a larger distance.
- An instancer whose copies are all out of range costs nothing on the GPU. Several instancers that each cover a part of
  the map therefore cost less than one that covers all of it.
- The attributes also count when the replaced object is itself instanced by a plugin through the Remix API.

## Limits

- A frame can have about two million surfaces, and each copy within range is one per mesh prim. Past that, the farthest
  instancers are left out, and the log says so (`[SurfaceLimit]`).
- Lights inside a prototype become one light per copy, without distance culling.
- Graphs inside a prototype are not supported.
