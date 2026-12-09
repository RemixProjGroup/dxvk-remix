# Lights

Remix lights are USD lights (UsdLux) under `/RootNode/lights`, or under a mesh replacement so they move with the mesh.
A mod can add lights, change the game's lights, and project textures from spot lights. This page covers the light
types and their parameters, how game lights are replaced, how lights are sampled, gobos, and the tools for checking
lights.

## Light types

| USD type | Shape | Notes |
| :-- | :-- | :-- |
| `SphereLight` | A sphere of `radius` | With shaping (`shaping:cone:angle`), a spot light. The only type that takes a gobo. |
| `RectLight` | A rectangle, `width` by `height` | |
| `DiskLight` | A disk of `radius` | |
| `CylinderLight` | A cylinder, `length` by `radius` | |
| `DistantLight` | A direction with an angular size, `angle` | Only as a light replacement, not under a mesh replacement (the log reports it and it is ignored). |

The parameters the runtime reads, all as `inputs:<name>` (the older names without `inputs:` still load, with a log
warning):

| Input | Default | Meaning |
| :-- | :-- | :-- |
| `intensity`, `exposure`, `color` | 1, 0, white | Brightness is color x intensity x 2^exposure. |
| `enableColorTemperature`, `colorTemperature` | off, 6500 | Blackbody color in kelvin, multiplied in. |
| `radius`, `width`, `height`, `length`, `angle` | 0 | The light's size, by type. |
| `shaping:cone:angle`, `shaping:cone:softness`, `shaping:focus` | 180, 0, 0 | Spot light shaping. |
| `volumetric_radiance_scale` | 1 | How much the light shows in volumetrics. 0 keeps it out of the volumetrics without changing its direct lighting. |
| `shaping:gobo:*` | | Gobos, see below. |

Every active light takes a share of the light samples, so lights that add nothing cost quality: see
[Lights in the D3D9 performance guide](../../docs/D3D9-Performance.md#lights).

## Game lights and replacement lights

- **Game lights.** D3D9 games pass their fixed-function lights, which Remix converts to sphere, spot and distant
  lights. Each gets a stable hash. Remove unwanted ones with `rtx.ignoreLights` (by hash) or whole types with
  `rtx.ignoreGamePointLights`, `rtx.ignoreGameSpotLights` and `rtx.ignoreGameDirectionalLights`. Lights added by
  mods still work with those on.
- **Overriding a game light.** A prim named `light_<HASH>` under `/RootNode/lights` overrides the light with that hash.
  Only its authored attributes replace the light's values. This holds whether the prim is written as `over` or as
  `def`: before the 2026-11-21 fix, a `def` override took schema defaults for every attribute it did not author and
  moved the light to the world origin. Child lights under a `light_<HASH>` prim are new lights and take schema
  defaults for what they do not author.
- **Lights from Remix API plugins.** A replacement for an API light is looked up by the plugin's asset key, then by its
  aliases, then by the host light hash. Use the key the plugin reports
  ([Light gobos setup](../../docs/LightGobos.md#finding-a-lights-key)).
- **Lights on mesh replacements.** Lights under a mesh replacement follow every copy of the mesh. When an API plugin
  GPU-instances a draw (one draw, many placements), each placement gets its own lights, up to
  `rtx.maxReplacementLightsPerInstancedDraw` (256 by default, 0 for no limit; **Max Lights per Instanced Draw** in the
  **Enhancements** tab), nearest to the camera first.
- **Updates.** Replacement lights on moving meshes and lights edited by a hot reload keep taking updates; a light only
  sleeps after a run of updates that change nothing ([changelog](../../docs/CHANGELOG.md), 2026-11-22).

## Light sampling

`rtx.lightSampling.mode` chooses how direct lighting picks lights. It is a game setting, not part of the graphics
presets.

| Value | Sampler | Use |
| :-- | :-- | :-- |
| 0 (default) | RTXDI | Most scenes. Best direct lighting quality. |
| 1 | Light BVH | Scenes with very many lights. Picks lights by their bounds, power and direction, and scales better, but its direct lighting is lower quality in many scenes. |
| 3 | Auto | RTXDI, switching to the light BVH at `rtx.lightSampling.autoLightCountThreshold` active lights. |

The light BVH is a Remix Plus addition. Measurements and advice are in the
[D3D9 performance guide](../../docs/D3D9-Performance.md#lights-and-the-light-sampler).

## Gobos

A gobo is a texture that a spot light projects, like a slide projector: window frames, foliage shadows, flashlight
lenses. In Remix Plus, a gobo is authored on a sphere light with shaping, with the `inputs:shaping:gobo:*`
attributes (`file`, `scale`, `offset`, `rotation`, `fov`, and more for tiling, motion and flipbooks). It works on new
lights and on overrides of game and API lights, and the override keeps the light's own position, cone, color and
intensity. `rtx.lights.enableGobos` (on by default) turns all gobos off for comparison.

- Step-by-step setup, finding a light's key and debugging: [Light gobos (setup)](../../docs/LightGobos.md).
- Every attribute, the texture rules and how it works: [Light gobos (how they work)](../../documentation/LightGobos.md).

## Checking lights

The light debug view draws every light: **Rendering** tab, **Lighting**, **Light Statistics**, **Enable Debug
Visualization**. Each light type has its own color and a legend. Spot cones, rect and disk outlines with their facing,
cylinder axes and distant light directions are drawn, with a panel for the dome light, and a spot light with a gobo shows where the
texture lands. Hovering a light shows its source (game, replacement, Remix API and others), its hash ("Initial
Hash"), its intensity and its gobo. The view's filters are `rtx.lights.debug*` options.

## Sky-lit particles

!!! info "On `dev`, not in a release yet"
    This feature is on `dev` and in development builds, but not in a release yet.

Particles are lit by an approximation that sees the analytic lights but not the sky, so outdoor smoke and dust can look
dark against a bright overcast sky. A particle material with `sky_lit_particle` set adds the sky's light to that
approximation, scaled by `rtx.particles.skyAmbientScale` (1 by default, 0 turns it off). It is an opt-in per material,
because indoor smoke must not glow sky-blue. Remix API materials opt in with
`remixapi_MaterialInfoOpaqueSkyLitParticleEXT`.
