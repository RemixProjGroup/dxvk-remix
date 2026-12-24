# Remix Plus extensions

Every addition Remix Plus makes to the Remix C API, in one place: new table slots, named exports, chained `EXT`
structs, and the string conventions that ride on `SetGameValue` and `SetConfigVariable`. Each row links to the page
that documents it. [`remix_c.h`](../../public/include/remix/remix_c.h) is the source of truth.

## How to read the tables

**Status** says where you can use it:

| Status | Meaning |
| :-- | :-- |
| **v1.5** | In Remix Plus v1.5 and later releases (API 0.1000.x). |
| **v2.0** | In Remix Plus v2.0.0 and later (API 1.0.0). |
| **after v2.0** | Added after v2.0.0, not in a release yet. The header still says 1.0.0, so probe for them. |

**How to probe:**

- A **table slot** is a member of `remixapi_Interface`. Check it for null before calling it: the 32-bit bridge leaves
  most slots null.
- A **named export** is not in the table. Look it up with `GetProcAddress` on the runtime DLL. Null means the runtime
  does not have it.
- A **chained struct** goes on the `pNext` chain of the struct named in the table. A runtime that does not know its
  `sType` skips it, so the result is silently wrong rather than an error. Where a version query exists, call it first.
- A **convention** is a string key. A runtime that does not read it ignores it.

**Value ranges.** Remix Plus `sType` values and error codes that NVIDIA's header does not have live from `0x4E560000`
on, a range upstream does not use. The first Remix Plus structs took plain numbers (25 and 29 to 33), so from 25 on the
numbers do not match NVIDIA's header: see [Differences from upstream](../developers/upstream-differences.md#the-api).

## Table slots

These are the Remix Plus slots of `remixapi_Interface`. NVIDIA's table has none of them, and the shared slots sit at
other offsets.

| Name | What it does | Status | Docs |
| :-- | :-- | :-- | :-- |
| `CreateMeshBatched`, `CreateLightBatched` | Create a mesh or light with the work deferred to the render thread, for bulk loads. | v1.5 | [Meshes](../../docs/RemixApi.md#createmesh--createmeshbatched--destroymesh), [Lights](../../docs/RemixApi.md#createlight--createlightbatched--destroylight) |
| `AddTextureHash`, `RemoveTextureHash` | Put a texture hash into a texture category (sky, UI, decal, ...) by name. | v1.5 | [Textures](../../docs/RemixApi.md#addtexturehash--removetexturehash) |
| `CreateTexture`, `DestroyTexture` (`remixapi_TextureInfo`) | Upload a texture from CPU memory with a stable hash. | v1.5 | [Textures](../../docs/RemixApi.md#createtexture--destroytexture) |
| `dxvk_GetTextureHash` | The runtime's content hash of a D3D9 texture. | v1.5 | [D3D9 interop](../../docs/RemixApi.md#d3d9-interop) |
| `dxvk_GetSharedD3D11TextureHandle` | Not implemented: returns `GENERAL_FAILURE`. Use the external frame or the D3D11 host. | v1.5 | [D3D9 interop](../../docs/RemixApi.md#d3d9-interop) |
| `GetUIState`, `SetUIState` | Read or switch the Remix menu (none, basic, advanced). | v1.5 | [UI](../../docs/RemixApi.md#getuistate--setuistate) |
| `RegisterCallbacks` | Begin-scene, end-scene and present callbacks. | v1.5 | [Initialization](../../docs/RemixApi.md#registercallbacks) |
| `AutoInstancePersistentLights`, `UpdateLightDefinition` | Apply end-of-frame light work, and change a live light in place. | v1.5 | [Lights](../../docs/RemixApi.md#updatelightdefinition) |
| `DrawScreenOverlay` | Composite CPU pixels over the final frame. | v1.5 | [UI](../../docs/RemixApi.md#drawscreenoverlay) |
| `SetGameValue`, `GetGameValue` | A thread-safe string map that runtime features and graph components read by key. | v1.5 | [Game-state](../../docs/RemixApi.md#game-state--setgamevalue--getgamevalue) |
| `GetVramStats`, `RequestVramCompaction`, `RequestTextureVramFree` | VRAM statistics and requests to release memory. | v1.5 | [Memory](../../docs/RemixApi.md#memory) |

## Named exports

| Name | What it does | Status | Docs |
| :-- | :-- | :-- | :-- |
| `remixapi_RegisterHostSetting`, `GetHostSettingsGeneration`, `GetHostSettingValue`, `SetHostSettingValue`, `ClearHostSettings` | A plugin's options as live controls in the developer menu's Host Settings tab. `REMIXAPI_HOST_SETTING_FLAG_USER_MENU` also shows one in the Alt+X menu. | v2.0 | [Host settings](../../docs/RemixApi-Migration.md#41-host-settings) |
| `remixapi_CreateRetainedInstance(s)`, `UpdateRetainedInstance(s)`, `DestroyRetainedInstances`, `DrawRetainedInstances` | Register each object once, send only changes, draw the whole set with one call per frame. | v2.0 | [Retained instances](../../docs/RemixApi-Migration.md#43-retained-instances), [host path guide](../../docs/api-host-path-migration.md) |
| `remixapi_RegisterD3D11Device`, `remixapi_RenderD3D11` | Render a D3D11 game on its own device, into its own back buffer. | v2.0 | [D3D11 host path](../../docs/RemixApi-Migration.md#47-the-d3d11-host-path) |
| `remixapi_PrepareD3D11Texture(Ex)`, `ImportD3D11Texture(Ex)`, `ReleaseD3D11Texture`, `ReplaceD3D11TextureEx` | Import a D3D11 host's textures on the GPU, and swap the image behind a handle for streamed mips. | v2.0 | [Textures, materials and VRAM](../../docs/RemixApi-Migration.md#45-textures-materials-and-vram) |
| `remixapi_DrawScreenOverlayD3D11(Ex)` | A D3D11 host's UI render targets as GPU overlay layers (up to 8). | v2.0 | [UI](../../docs/RemixApi.md#remixapi_drawscreenoverlayd3d11-named-export) |
| `remixapi_GetMemoryPressure` | The runtime's memory pressure, and how much content it asks the host to release. | v2.0 | [Textures, materials and VRAM](../../docs/RemixApi-Migration.md#45-textures-materials-and-vram) |
| `remixapi_GetMemoryReport` | What fills the memory, and the objects that nothing uses any more. Use it to find leaks in a plugin. | after v2.0 | [Memory](../../docs/RemixApi.md#remixapi_getmemoryreport-named-export-120) |
| `remixapi_GetSpecGlossMaterialVersion`, `GetMaterialAlbedoTintVersion`, `GetInstanceMaterialOverrideVersion` | Version queries for the chained structs of the same names. | v2.0 | [Probing optional named exports](../../docs/RemixApi-Migration.md#probing-optional-named-exports) |
| `remixapi_ConfigureExternalFrame` (`remixapi_ExternalFrameEXT`) | Share each presented frame with another Vulkan device or process, with no CPU readback. | v2.0 | [External frame](../../docs/RemixApi.md#external-frame) |
| `remixapi_SetColorGradePreset`, `SetColorGrade`, `MixColorGradePresets`, `GetColorGrade`, `SaveColorGradePreset` (`remixapi_ColorGradeEXT`) | Pick, set, mix, read and save the color grade. The bridge forwards them. | v2.0 | [Color grading](../../docs/RemixApi.md#color-grading-named-exports) |
| `remixapi_CreateConfigLayer`, `SetConfigLayerBlends`, `DestroyConfigLayer`, `GetConfigValue` | Fade sparse `.conf` files or in-memory values in and out as option layers, and read an option's resolved value. | after v2.0 | [Config layers](../../docs/RemixApi.md#config-layers-named-exports) |
| `remixapi_UpdateMaterial` | Change a live material and keep its handle. Most changes rebuild nothing. | after v2.0 | [`remixapi_UpdateMaterial`](../../docs/RemixApi.md#remixapi_updatematerial-named-export) |
| `remixapi_UpdateTexture` | Write rectangles of a `CreateTexture` texture in place. | after v2.0 | [`remixapi_UpdateTexture`](../../docs/RemixApi.md#remixapi_updatetexture-named-export) |
| `remixapi_GetSecondaryTexcoordVersion` | Returns 2: the second texture coordinate set, the detail layers and their vertex weights. | after v2.0 | [Secondary texture coordinates](../../documentation/SecondaryTexcoordLayers.md) |
| `remixapi_GetClearCoatMaterialVersion` | Returns 1: the clear coat struct. | after v2.0 | [Clear coat](../../documentation/ClearCoatMaterial.md) |
| `remixapi_GetSkyLitParticleMaterialVersion` | Returns 1: the sky-lit particle struct. | after v2.0 | [API changelog](../../documentation/RemixApiChangelog.md) |

## Chained structs

| Struct | Chains on | What it does | Status | Docs |
| :-- | :-- | :-- | :-- | :-- |
| `remixapi_MeshInfoRefreshGeometryEXT` (29) | `remixapi_MeshInfo` | Replace the geometry of a live mesh hash and keep its handle and history. | v2.0 | [Asset keys and mesh refresh](../../docs/RemixApi-Migration.md#44-asset-keys-and-mesh-refresh) |
| `remixapi_MaterialInfoOpaqueSpecGlossEXT` (30) | `remixapi_MaterialInfo` | A specular/gloss map as the roughness source, with an optional metalness ramp. | v2.0 | [Textures, materials and VRAM](../../docs/RemixApi-Migration.md#45-textures-materials-and-vram) |
| `remixapi_MaterialInfoOpaqueAlbedoTintEXT` (31) | `remixapi_MaterialInfo` | Multiply the albedo texture by a tint. | v2.0 | the same |
| `remixapi_InstanceInfoMaterialOverrideEXT` (32) | `remixapi_InstanceInfo` | Draw a mesh with another material. | v2.0 | the same |
| `remixapi_TextureInfoHostImportEXT` (33) | `remixapi_TextureInfo` | A texture encoding, any 2D `VkFormat`, and in-place replacement for `CreateTexture`. | v2.0 | [Textures](../../docs/RemixApi.md#createtexture--destroytexture) |
| `remixapi_CameraInfoFrameEventsEXT` (`0x4E560001`) | `remixapi_CameraInfo` | Mark camera cuts, history resets and origin shifts. | v2.0 | [Camera frame events](../../docs/RemixApi.md#camera-frame-events-remixapi_camerainfoframeeventsext) |
| `remixapi_AssetKeyEXT` (`0x4E560002`) | `remixapi_MeshInfo`, `remixapi_MaterialInfo` | A stable key, with aliases, that mods and captures use instead of the hash. | v2.0 | [Asset keys](../../docs/RemixApi.md#asset-keys-remixapi_assetkeyext) |
| `remixapi_ConfigLayerInfoEXT` (`0x4E560005`) | (argument of `remixapi_CreateConfigLayer`) | Describes a config layer. | after v2.0 | [Config layers](../../docs/RemixApi.md#config-layers-named-exports) |
| `remixapi_MaterialInfoTextureTransformEXT` (`0x4E560006`) | `remixapi_MaterialInfo` | Scale, rotate, offset and scroll an opaque or translucent material's textures. Not forwarded by the bridge. | after v2.0 | [Texture transforms](../../documentation/TextureTransforms.md) |
| `remixapi_InstanceInfoDecalOrderEXT` (`0x4E560007`) | `remixapi_InstanceInfo` | The draw order of overlapping decals, 0 to 255. Not forwarded by the bridge. | after v2.0 | [Decal order](../../docs/RemixApi.md#decal-order-remixapi_instanceinfodecalorderext) |
| `remixapi_MeshInfoSecondaryTexcoordEXT` (`0x4E560008`) | `remixapi_MeshInfo` | A second texture coordinate set per surface. Not forwarded by the bridge. | after v2.0 | [Secondary texture coordinates](../../documentation/SecondaryTexcoordLayers.md) |
| `remixapi_MaterialInfoOpaqueDetailLayersEXT` (`0x4E560009`) | `remixapi_MaterialInfo`, next to the opaque struct | A detail normal map and a masked layer read with the second coordinate set. | after v2.0 | the same |
| `remixapi_MaterialInfoOpaqueClearCoatEXT` (`0x4E56000A`) | `remixapi_MaterialInfo`, next to the opaque struct | A clear coat and a pearlescent tint. | after v2.0 | [Clear coat](../../documentation/ClearCoatMaterial.md) |
| `remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT` (`0x4E56000B`) | next to the detail layers | Weight the detail layers per vertex by a vertex color channel. | after v2.0 | [Secondary texture coordinates](../../documentation/SecondaryTexcoordLayers.md) |
| `remixapi_MaterialInfoSpriteSheetEXT` (`0x4E56000C`) | `remixapi_MaterialInfo` | Play the sprite sheet on the emissive texture only. | after v2.0 | [API changelog](../../documentation/RemixApiChangelog.md) |
| `remixapi_MaterialInfoOpaqueSkyLitParticleEXT` (`0x4E56000D`) | `remixapi_MaterialInfo`, next to the opaque struct | Light a particle material with the sky's light (`skyLitParticle`). The bridge forwards it. | after v2.0 | [Sky-lit particles](../modders/lights.md#sky-lit-particles), [API changelog](../../documentation/RemixApiChangelog.md) |

## Other additions to the header

| Name | What it does | Status | Docs |
| :-- | :-- | :-- | :-- |
| `REMIXAPI_TEXTURE_ENCODING_*` | Texture encodings the material decodes: two-channel tangent-space normals, smoothness in the red or green channel. | v2.0 | [Other additions](../../docs/RemixApi-Migration.md#411-other-additions) |
| `REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE` (`0x4E560001`) | The device or output lacks what the call needs. | v2.0 | [External frame](../../docs/RemixApi.md#external-frame) |
| `REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL` (`0x4E560002`) | The output buffer is too small. The call reports the size it needs. | after v2.0 | [Config layers](../../docs/RemixApi.md#config-layers-named-exports) |
| Bounded `pNext` walks | Every `pNext` walk, in the runtime and in the bridge client, stops after 64 structs and logs a warning, so a cyclic chain no longer hangs the game. A cut chain counts as not containing the struct; `CreateTexture` returns `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` for one. | after v2.0 | [API changelog](../../documentation/RemixApiChangelog.md) |

## Conventions

String keys on the two existing channels. The full list is
[Convention namespaces](../../docs/RemixApi.md#convention-namespaces).

| Keys | Channel | What they do | Status | Docs |
| :-- | :-- | :-- | :-- | :-- |
| `__mcrtx.world_origin.x/y/z` | `SetGameValue`, while `rtx.worldOrigin.enable` is on | The host's moving render origin, so history and clouds do not jump when it moves. | v2.0 | [Game values](../../docs/RemixApi-Migration.md#49-game-values) |
| `rtx.atmosphere.*`, `rtx.weather.*` | `SetConfigVariable` | NUMOS sky settings and the game's weather. | v2.0 | [Sky API](../../docs/RemixSkyAPI.md) |
| `__sky.settings`, `__sky.exposureBias` | `SetGameValue` | Sky settings and an exposure bias from the game's own live weather. | after v2.0 | [Sky API](../../docs/RemixSkyAPI.md#live-sky-settings-from-the-game-__skysettings) |
| `__sky.lightningStrike`, `__sky.lightningFromGame` | `SetGameValue` | Lightning strikes from the game. | after v2.0 | [Sky API](../../docs/RemixSkyAPI.md#lightning-from-the-game-__sky) |
| `__grade.saturation`, `.contrast`, `.brightness`, `.tint` | `SetGameValue`, while `rtx.tonemap.gameGrade` is on | A game's own grade on top of the color grade. | after v2.0 | [Grade API](../../documentation/RemixGradeAPI.md) |
| any key named by `param.<id>.gameValue` in an effect file | `SetGameValue` | Drive a RemixFX effect parameter from the game. | after v2.0 | [RemixFX](../../docs/RemixFx.md#binding-a-parameter-to-a-game-value) |
