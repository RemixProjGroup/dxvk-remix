# Anti-culling on the retained scene with the free camera

Status: implemented, behind `rtx.antiCulling.enableWithFreeCamera` (default on).

## How anti-culling works on dev today

Options (`src/dxvk/rtx_render/rtx_options.h`, `RtxOptions::AntiCulling`):

- `rtx.antiCulling.object.enable`: keep objects the game stopped drawing while they are outside the anti-culling
  frustum. `fovScale` and `farPlaneScale` widen that frustum, `enableInfinityFarFrustum` removes its far plane,
  `enableHighPrecisionAntiCulling` picks the SAT box test, `numObjectsToKeep` caps the kept set (above it, one collection
  runs without anti-culling), `hashInstanceWithBoundingBoxHash` adds the box to the duplicate-check hash.
- `rtx.antiCulling.light.enable`: the same for game lights and mesh-replacement lights, for at most
  `numFramesToExtendLightLifetime` frames, against a separate light frustum (`light.fovScale`).
- `rtx.antiCulling.antiCullingTextures` / the `IgnoreAntiCulling` category: never kept.

Where the decisions are made:

- One policy, `translator::LifetimePolicy::keepUnseen` (`translator/rtx_translator_lifetime.h`), decides for every
  object that was not drawn this frame and is stale: replacement instances (`DrawCallTracker`), the retained scene's
  transient lane (`TransientLane::collect`), game lights (`GameLights`) and the D3D9 frontend's direct objects
  (`d3d9_frontend.cpp`, through `frontendLifetime` and `SceneInterface::intersectsFrustum`). Skinned objects, the
  third-person player model, `IgnoreAntiCulling`, objects moving when last seen, objects never matched after creation
  and objects last seen before a kept camera cut are always collected. Everything else is kept while its box is outside
  the frustum.
- The frustum test, `translator::aabbIntersectsFrustum`, transforms the box by `camera.getWorldToView(false)` (the
  game camera, never the free camera) and tests it against `RtCamera::m_frustum`, which `RtCamera::updateAntiCulling`
  builds from the game projection's fov, aspect and planes.
- Lights: `LightManager::garbageCollection` marks each light inside or outside `m_lightAntiCullingFrustum`, built from
  the game projection and `getWorldToView(false)`.
- `SceneManager::m_isAntiCullingSupported`: false when the camera's view-to-world is identity (a game that sends no
  view matrix has nothing to test against). Frontends read it through `CameraQuery::antiCullingSupported`.
- Camera cuts: a cut that keeps the scene stamps `m_lastKeptCutFrame`; objects last seen before it age out without
  anti-culling, so a level change frees the old level.

### How the free camera interacts

`isObjectAntiCullingEnabled()` and `isLightAntiCullingEnabled()` are `enable() && !RtCamera::enableFreeCamera()`. The
frustum is already the game camera's, but the whole system is switched off while the free camera is on. Effects:

1. Turning the free camera on drops, at the next collection, every object anti-culling was keeping. Looking around with
   the free camera shows only what the game draws this frame: the world behind or beside the game camera is empty, its
   shadows, bounces and lights are gone. This is the bug this change fixes.
2. Turning it off again does not bring them back; they return only as the game draws them again.
3. While on, `needsMeshBoundingBox()` is false (unless something else needs boxes), so objects created during free
   camera get no box and cannot be anti-culled for their life.
4. `RtInstance::calculateAntiCullingHash` changes with the flag, so instance identity checks differ with the free
   camera on and off.
5. `m_isAntiCullingSupported` reads `getViewToWorld()` with the free camera default, so with the free camera on it
   reports the free camera's matrix (never identity) instead of the game's.
6. `RtCamera::update` returns "no cut" while the free camera is on, so a game camera cut (level change, loading
   screen) during free camera is never counted as a kept cut. Harmless today because nothing is kept; it matters once
   anti-culling stays on.

## Proposed design

Anti-culling always judges objects against the game camera; the free camera only changes what is rendered.

1. New option `rtx.antiCulling.enableWithFreeCamera` (default **true**). When true, `isObjectAntiCullingEnabled()` and
   `isLightAntiCullingEnabled()` no longer depend on the free camera. The decision is the pure
   `antiCullingActive(enabled, freeCameraOn, enableWithFreeCamera)` in `rtx_anti_culling_view.h`. False restores the
   old behaviour (suspended while the free camera is on).
2. The frustum stays the game camera's: `aabbIntersectsFrustum` and the light frustum already use
   `getWorldToView(false)` and the game projection; `updateAntiCulling` keeps rebuilding them every frame because the
   gate is now on. No new frustum is needed.
3. `m_isAntiCullingSupported` reads `getViewToWorld(false)` (the game camera). Same value as today with the free camera
   off.
4. Kept camera cuts follow the game camera while the free camera is on: the scene manager arms a pending cut when the
   game camera jumped (`RtCamera::isGameCameraCut()`, the same distance test as `isCameraCut()` on the game matrices),
   not only when `CameraManager` reported one. The pending-cut confirmation already uses the game position
   (`getPosition(false)`). The camera's own cut result (temporal history resets) is unchanged: free camera movement
   still never resets history. Pure rule: `armKeptCut(...)` in `rtx_anti_culling_view.h`.
5. The ImGui Anti-Culling panel shows the new checkbox, and shows the other controls while the free camera is on when
   the option is set.

### Is it a strict fix?

Yes. Every change is behind "free camera on": the gate, the supported check (identical matrices when off), the cut
rule (the extra term needs the free camera). With the free camera off the code paths and results are the same as on
dev. So the option defaults to true; turning it off is the escape hatch.

## Edge cases

- **Multiple cameras.** The policy only uses the Main camera. Objects drawn by other cameras (sky, portal, shadow,
  render-target cameras) are exempt (`nonMainCamera` in the D3D9 frontend; replacement instances of other cameras are
  re-drawn every frame or age out normally). The free camera only exists for Main.
- **Portals.** `RayPortalManager` skips its camera corrections and teleport detection while the free camera is on, so a
  portal teleport during free camera counts as a game camera cut: objects last seen on the old side age out without
  anti-culling, as a level change would. Acceptable for a debug view; documented.
- **First-person / view models.** Drawn every frame, so never "unseen"; the player body (`ThirdPersonPlayerModel`) and
  skinned objects stay exempt. The free camera can look at the view model from outside; that is what the game draws.
- **Sky.** Sky draws come every frame from the sky camera (non-main), never kept by anti-culling. The D3D9 3D skybox
  reprojection uses the game camera query and is unchanged.
- **Lights.** Light anti-culling uses the game light frustum. With the free camera looking away from the game camera,
  lights behind the game camera stay for `numFramesToExtendLightLifetime` frames, as with the normal camera.
- **Game stops drawing what it sees.** An object inside the game frustum that the game stops drawing (destroyed, LOD
  swap) is collected, exactly as without the free camera, even if the free camera looks at it from far away.
- **Game camera moves during free camera.** Most games keep running with the free camera on; the game camera still
  moves with the player, the kept set follows it as usual.
- **Cap.** `numObjectsToKeep` still bounds the kept set; above it one collection runs without anti-culling.
- **D3D9 vs API hosts.** Both feed the same policy. The D3D9 path (`DrawCallTracker`, `TransientLane`, the D3D9
  frontend's direct objects) and the Remix API / retained scene path (API hosts use `RetainedScene`; their legacy lane
  replays through the draw-call tracker and transient lane, direct entries are owned by the host and released by it)
  read the same gate through `LifetimeFrame::fromOptions` and the same game-camera frustum through
  `aabbIntersectsFrustum` / `SceneInterface::intersectsFrustum`. A host that culls its own retained instances keeps
  doing so against its own camera; Remix cannot keep what the host released.
- **Games without a view matrix.** `antiCullingSupported` is false (now judged on the game matrix), nothing is kept,
  with or without the free camera.
- **`rtx.camera.freeCameraViewRelative = false`.** The game world-to-view is identity in that mode, so anti-culling
  reports unsupported, with or without the free camera (before, the free camera's matrix hid this).

## Performance

With the free camera off: none (same code paths). With it on and the option set: the same cost as anti-culling with
the normal camera, which is what the user already pays with the free camera off: one box/frustum test per stale object
per collection, the light frustum test per light, and a kept set up to `numObjectsToKeep`. The new per-frame work is a
distance test on two cached matrices. The camera-cut change runs once per frame.

## Tests

`tests/rtx/unit/test_anticulling_game_frustum.cpp`: the gate truth table, the kept-cut rule, and `keepUnseen` with a
game frustum while a free camera looks elsewhere (kept outside the game frustum, collected inside it, collected when
the option is off, exempt categories, the cap, kept cuts).
