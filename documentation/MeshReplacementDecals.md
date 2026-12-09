# Decals in mesh replacements

How the runtime builds a USD mesh replacement whose prims include decals (`remix_category:decal_*`, or a material
that turns blending on for a decal-category draw) or emissive blends, and how those prims are ordered against the
game's other decals.

## The replacement is built whole

A mesh replacement is built with all of its prims: opaque meshes, decal prims, emissive-blend prims, lights,
particle systems and graphs. A decal or emissive-blend prim is an unordered instance of the replaced object, as the
same draw would be without a replacement:

- it goes to the unordered TLAS with the decal or emissive mask (`InstanceManager::updateInstance`);
- an emissive-blend prim's billboards are refreshed every frame (`RetainedScene::refreshBillboards`);
- a decal prim takes a decal draw order (below).

The paths that build a replacement:

| Host | Path | Decal order of the decal prims |
|---|---|---|
| D3D9 game | The frontend hands the object to the retained scene, which expands the replacement into one entry with a part per prim (`RetainedScene::expandReplacement`, `buildDirect`). | The object's rank, then one more per decal prim in prim order. |
| Remix API, retained or `DrawInstance` | `RetainedScene::buildReplaced` or the external-draw path, both through `SceneManager::drawReplacements`. | The host's order (`remixapi_InstanceInfoDecalOrderEXT`) for every decal prim, else the scene's per-frame counter. |

A replacement is rejected as a whole only for authoring errors: a graph prim without a graph state, a mesh prim
without positions, or no mesh prim that draws anything (`replacement: ...` reasons in the `[D3D9v2]` log).

## Decal order in a D3D9 game

The D3D9 frontend ranks the frame's scene-owned decals in draw order (`translator::DecalRank`) and sends a rank to the
scene when it changes (`SceneInterface::setSortOrder`). The GPU keeps 8 bits, so ranks wrap at 256. Where decals
overlap, the lowest order is composited first.

A replacement with k decal prims numbers them rank, rank + 1, ..., rank + k - 1 in prim order
(`decalPartOrder` in `rtx_retained_scene.cpp`). So that the next decal of the frame does not share one of those
orders, the frontend reserves k ranks for the object:

1. The scene reports the number of decal instances it built for the replacement (`InstanceFeedback::decalParts`).
2. The frontend's render thread passes a changed count to the draw thread (`translator::Channel::Kind::DecalParts`).
3. The draw thread then takes k consecutive ranks for the object at each of its draws (`DecalRank::next(k)`), also
   when the object's own draw is not a decal, and sends the rank again.

The count reaches the draw thread one frame after the object is built. In that first frame the decal prims follow
the rank sent with the handover, and a prim can tie with the next decal of the frame. The GPU breaks ties by geometry
and primitive index.

## Testing

- Unit test: `tests/rtx/unit/test_decal_rank.cpp` checks the rank reservation, including the 8-bit wrap.
- Scenario: `remix_testhost --d3d9 replacement-decal` (`tools/remix_replay/d3d9v2_scenarios.sh`) replaces a crate
  with an opaque pyramid, a decal square and an emissive-blend quad, and checks `rejected: none`, `replaced=1` and the
  colours of the decal and the quad in the screenshot.
