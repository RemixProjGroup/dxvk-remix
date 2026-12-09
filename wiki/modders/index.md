# Making mods for Remix Plus

A Remix mod replaces what a game draws with path-traced assets: materials, meshes and lights, written as USD layers.
Remix Plus uses upstream RTX Remix's USD mod format and loader, and adds material inputs, light features, Remix Logic
components and tools on top. This section is for mod authors. Players start at
[Installing Remix mods](../../documentation/RemixModsForPlayers.md).

## The workflow

1. **Capture.** Open the developer menu (Alt+X, then **Developer Settings Menu**), go to the **Enhancements** tab and use
   **USD Scene Capture** (**Capture Scene**, or the capture hotkey `rtx.captureHotKey`, Ctrl+Shift+Q by default).
   Capturing needs enhanced assets turned off (**Enable Enhanced Assets** in the same tab), so the capture shows the
   game's own assets. A capture is a USD stage of what the game drew, with every mesh, material, texture and light named by its hash.
   See [Captures and replacements](captures-and-replacements.md).
2. **Replace.** Open the capture in a toolkit and author replacements: a new material for a texture hash, a new mesh
   for a mesh hash, new or changed lights. The result is a `mod.usda` with the layers it uses. See
   [Toolkits](toolkits.md), [Materials](materials.md) and [Lights](lights.md).
3. **Test.** Put the mod in the game folder, under `rtx-remix/mods/<ModName>/`. The runtime reloads a mod when its
   files are saved (`rtx.usd.reloadOnChanged`, on by default), and **Reload Enhancements** in the **Enhancements**
   tab reloads every mod. **Mod Conflicts** in the same tab shows which mod wins where two replace the same asset.
4. **Package.** Lay the folder out as it goes into the game folder, write the ownership files with
   `remix_mod_owners`, and archive it. See [Packaging mods](../../documentation/RemixModPackaging.md).

## Where mods live

Every folder under `rtx-remix/mods/` that holds a `mod.usda`, `mod.usd` or `mod.usdc` is one mod, and every mod there
is loaded. The folder name is the mod's identity: ownership files and other mods' dependency lists name it, so keep
it the same in every version. When two mods replace the same asset, one order decides the winner for every asset kind:
the ownership file the player's mod manager kept, then dependencies, then folder names
([Mod order](../../documentation/RemixModOrder.md)).

Other files a mod or a game setup can use:

| Path | What it is |
| :-- | :-- |
| `rtx.conf` (beside the game executable) | Game and mod settings: texture categories, scene scale, sky, effects. See [Remix Config](../../documentation/RemixConfig.md). |
| `rtx-remix/weather/<name>.conf` | Weather presets for the NUMOS sky. See [Weather presets](weather-presets.md). |
| `rtx-remix/colorgrade/<name>.conf` | Color grade presets. |
| `remix-shaders/` | RemixFX post-processing effects (`*.remixfx.slang`). See [Post-processing effects](post-processing.md). |

## What Remix Plus adds for modders

Compared with upstream RTX Remix, on the current development line:

| Area | Addition | Page |
| :-- | :-- | :-- |
| Mod order | One load order for every asset kind, ownership files that let mod managers settle conflicts, the **Mod Conflicts** view and `[ModOrder]` log lines | [Mod order](../../documentation/RemixModOrder.md) |
| Packaging | The `remix_mod_owners` tool, which writes a mod's ownership files | [Packaging mods](../../documentation/RemixModPackaging.md) |
| Materials | Texture scale, offset, rotation and scroll; emissive-only sprite animation; albedo tint; smoothness maps and metalness from a specular map; an option that makes grazing reflection follow the material's F0 | [Materials](materials.md) |
| Displacement | SCCR relief displacement as the default mode, with optional shell tracing | [SCCR displacement](../../documentation/SccrDisplacement.md) |
| Lights | Light gobos (projected textures on spot lights), light BVH light sampling, the reworked light debug view, lights on every placement of a GPU-instanced draw | [Lights](lights.md) |
| Remix Logic | Components that read game values a game plugin publishes | [Remix Logic](remix-logic.md) |
| Post-processing | RemixFX effect files in an ordered stack, parameters bound to game values, depth of field and NTSC/VHS | [Post-processing effects](post-processing.md) |
| Sky | The NUMOS sky, weather presets as files and the Weather Presets editor | [Weather presets](weather-presets.md) |
| Captures | Size and distance limits for captures of large worlds, and the stage's real-world scale | [Captures and replacements](captures-and-replacements.md) |
| Fixes | D3D9 mesh replacements with decal or emissive-blend prims are no longer dropped; `def` light overrides no longer reset the light; replacement lights keep taking updates | [Captures and replacements](captures-and-replacements.md), [Lights](lights.md) |

Features that are on `dev` but not in a release yet are marked "On `dev`, not in a release yet": Remix Logic option
and game value writes and global graphs, and sky-lit particles.

## Further reading

- [D3D9 performance guide](../../docs/D3D9-Performance.md), section "Authoring content": meshes, alpha, textures,
  height maps, lights and texture categories, from a performance point of view.
- [Remix Config](../../documentation/RemixConfig.md): how option layers stack, and creating `.conf` files for Remix
  Logic.
- [`RtxOptions.md`](../../RtxOptions.md): every runtime option, generated from the code.
- [Changelog](../../docs/CHANGELOG.md): every change on the trunk, newest first.
