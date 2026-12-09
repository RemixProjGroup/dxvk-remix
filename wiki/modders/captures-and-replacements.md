# Captures and replacements

A Remix mod works in two steps. A **capture** records what the game draws as a USD stage. A **replacement layer**,
the mod's `mod.usda` and its sublayers, then names game assets by their hash and says what to use instead. This page
explains both, and what Remix Plus changes about them.

## Capturing a scene

The capture tools are in the developer menu (Alt+X, then **Developer Settings Menu**), **Enhancements** tab,
**USD Scene Capture**:

- **Capture Scene** writes the whole frame: meshes, materials, textures, lights and the camera, as instances on a
  stage. **Capture Assets Only** writes the assets without the scene layout.
- The hotkey `rtx.captureHotKey` (Ctrl+Shift+Q by default) captures without opening the menu.
- Capturing needs enhanced assets off. With **Enable Enhanced Assets** on, the section says
  "Disable enhanced assets to enable capturing."
- The stage file is named by `rtx.captureInstanceStageName` (`capture_{timestamp}.usd` by default).
- Captures are written to `rtx-remix/captures/` in the game folder (the `DXVK_CAPTURE_PATH` environment variable moves it).

Remix Plus adds options for large or unusually scaled worlds:

| Option | Default | What it does |
| :-- | :-- | :-- |
| `rtx.capture.metersPerUnit` | 0 | The size of one world unit in metres, written as the stage's `metersPerUnit`, so a toolkit shows the scene at its real size. Set it when `rtx.sceneScale` is tuned for the look rather than the true size. 0 writes `rtx.sceneScale`. Menu: **Meters per world unit**. |
| `rtx.capture.maxInstanceDistance` | 0 | Captures only instances whose bounds come within this distance of the camera, in world units. 0 captures everything. Hashes are unaffected. |
| `rtx.capture.maxHostInstancesPerDraw` | 512 | A draw that a Remix API host GPU-instances (batched statics, grass) is captured as one instance prim per placement, nearest first, up to this count. 0 captures every placement. Replacements apply to every placement either way. |
| `rtx.capture.correctBakedTransforms` | off | For games that bake world transforms into vertices, tries to place captured meshes correctly in tools. Hashes are unaffected. Menu: **Correct baked world transforms**. |

Hidden, freed and ignored instances are left out of a capture, and distant lights are captured once
([changelog](../../docs/CHANGELOG.md), 2026-10-22).

## Replacement layers

A mod replaces game assets by hash. Each replaced asset is a prim under `/RootNode` named after the hash, as 16
upper-case hex digits ([Mod order](../../documentation/RemixModOrder.md), "Mods"):

| Kind | Prims |
| :-- | :-- |
| Material | children of `/RootNode/Looks` named `mat_<HASH>` |
| Mesh | children of `/RootNode/meshes` named `mesh_<HASH>` |
| Light | children of `/RootNode/lights` named `light_<HASH>` (or the older `sphereLight_<HASH>`) |

- **Materials.** A material replacement holds a shader with the material's inputs (`inputs:diffuse_texture`,
  `inputs:reflection_roughness_constant`, and so on). Only authored inputs change; the rest keep their defaults. See
  [Materials](materials.md).
- **Meshes.** A mesh replacement can hold new geometry, materials for its parts, lights that move with it, particle
  systems and Remix Logic graphs.
- **Lights.** A `light_<HASH>` prim overrides a game light. Only its authored attributes replace the game light's
  values, whether the prim is written as `over` or as `def`. Child lights under it are new lights and take schema
  defaults for what they do not author. See [Lights](lights.md).

### Hashes and asset keys

For D3D9 games, the hashes come from the game's data: a material is keyed by its game texture's hash (the one the
texture picker in the developer menu shows), a mesh by its geometry. The capture names every prim with its hash, so
the usual way to find one is to capture and look it up in the toolkit.

Games that use the Remix API can give meshes and materials **asset keys** (`remixapi_AssetKeyEXT`): stable keys that
the plugin chooses, with aliases for the keys older plugin versions produced. Mods, captures and caches then use the
key instead of the mesh hash or the material's content hash, and a replacement is looked up by the key, then by each
alias in order ([API reference](../../docs/RemixApi.md#asset-keys-remixapi_assetkeyext)). For a mod author this means a
replacement made against one version of a game plugin keeps matching later versions. Use the key the plugin reports;
for lights from an API plugin, see [Lights](lights.md#game-lights-and-replacement-lights).

### Decal and emissive-blend prims in D3D9 mesh replacements

Until the 2026-12-04 fix, a D3D9 game dropped a whole USD mesh replacement (and the object) when any of its prims was a
decal or used emissive blending; the log said `rejected: replacement: unordered`. Those prims are now built with the
rest of the replacement: decal prims keep the object's decal order, one step later per decal prim in prim order, and
emissive-blend prims get their billboards as on any other object ([changelog](../../docs/CHANGELOG.md)). If a mod
of yours stopped showing in an older Remix Plus build for this reason, it works again in builds from that date.

## Hot reload

- With `rtx.usd.reloadOnChanged` on (the default; **Reload Enhancements on mod.usda change** in the **Enhancements**
  tab), the runtime watches each mod's files and reloads the mod when you save. With `rtx.usd.watchDependencies` (on
  by default) it also reloads when a sublayer, reference or payload the mod's stage uses changes.
- **Reload Enhancements** in the **Enhancements** tab reloads every mod by hand. It also re-reads ownership files.
- **Enable Enhanced Assets**, **Enable Enhanced Materials**, **Meshes** and **Lights** switch replacements off and
  on, for comparing with the game's own assets.

Changes made during the first seconds of the initial load may be missed (see the `rtx.usd.reloadOnChanged`
description in [`RtxOptions.md`](../../RtxOptions.md)).

## Mod order and packaging

When two mods replace the same asset, one order decides: the ownership file in `rtx-remix/mods/owners/` that the
player's mod manager kept, then `lightspeed_mod_dependencies`, then folder names, a later name winning. **Mod
Conflicts** in the **Enhancements** tab and the `[ModOrder]` log lines show the order and every clash.

- How the runtime decides: [Mod order](../../documentation/RemixModOrder.md).
- How to ship ownership files with `remix_mod_owners`: [Packaging mods](../../documentation/RemixModPackaging.md).
- What players do: [Installing Remix mods](../../documentation/RemixModsForPlayers.md).
