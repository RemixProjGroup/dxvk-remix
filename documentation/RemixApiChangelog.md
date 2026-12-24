## Remix API Changelog

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Fixed
- 2026-12-23: every API function returns `REMIXAPI_ERROR_CODE_GENERAL_FAILURE` when it
  runs out of memory or fails inside. Before, the C++ exception left the runtime and
  ended the host's process. A create that failed is not registered, so the same create
  can be sent again. Before, a material whose create failed counted as live, and a
  repeat returned success without making it. No interface or header change. See
  `docs/RemixApi.md`, "When a call fails".
- 2026-12-22: through the bridge, `remixapi_InitializeLibrary` returns the error of the 64-bit
  runtime when that did not initialize its API. Before, it returned success, and the 64-bit
  process crashed when the game created its device. No interface or header change.
- 2026-12-22: light creates and updates return `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` for a
  NaN in the radiance, size, shaping or volumetric scale, and for a position that is not
  finite. Before, such a light was accepted. No interface or header change.
- 2026-12-22: `DestroyLight` followed by `CreateLight` or `CreateLightBatched` with the same
  hash in one frame replaces the light. Before, the light disappeared. A light that was
  created and destroyed in one frame stayed when the game presents through its own D3D9
  device, and is now removed there too. No interface or header change.
- 2026-12-22: `SetConfigVariable` returns `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` for a
  value that the option cannot read, and changes nothing. Before, a malformed texture hash
  list ended the process with an uncaught exception, and other bad values set the option to
  0 or to an empty value while the call returned success. A number followed by other text
  (`1.5f`) is still read. Values set before `Startup` are kept and applied when the runtime
  loads its config files. Before, they were dropped while the call returned success. A value
  set while the render thread was applying options could be dropped, which is fixed as well.
  No interface or header change.
- 2026-12-21: the 32-bit bridge client no longer lowers its version when a
  second module initialises the API with an older version. It forwards
  extension structs and answers `QueryStructSupport` / `QueryFormatSupport`
  for the newest version any caller passed, and reads the 0.1000.0
  `remixapi_MaterialInfoOpaqueEXT` layout when any caller is 0.1000.0. Before,
  the last `remixapi_InitializeLibrary` call won, so an old plugin that
  initialised after a newer one made the bridge drop the newer one's structs.
  Every call is logged with the caller's module and version. No interface or
  header change. See `docs/RemixApi-Migration.md`, "Two plugins in one process".
- 2026-12-19: `GetUIState` returns `REMIXAPI_UI_STATE_BASIC` instead of
  `REMIXAPI_UI_STATE_NONE` while the first-use welcome screen is shown. No
  interface or header change.
- 2026-12-19: object picking works on retained (`CreateRetainedInstances`,
  `DescribeInstances`), transient (`DrawInstance`) and multi-part API
  instances. The value from `remixapi_InstanceInfoObjectPickingEXT` is kept on
  every part of the mesh. Instances without a value (or with 0) get a value
  made by the runtime with the high bit set (`0x80000000 | id`), except in
  editor mode, so hosts should keep the high bit of their own values clear.
  No interface or header change. See `docs/RemixApi.md`, "Object picking values".

### Changed
- 2026-12-23: `remixapi_GetMemoryPressure` leaves out what the runtime only keeps
  for a quick return while `rtx.memory.keepOutOfView` is on (default off), in
  `usageBytes`, `level`, `bytesToRelease` and `requestHostRelease`. The runtime
  frees that before it asks the host for anything. No interface change.
- 2026-12-23: with the same option, the runtime releases the geometry of retained
  instances that the host hid when memory runs short, those that were hidden the
  longest first, and builds it again when the host shows them.
  `rtx.retainedHiddenPolicy` 0 then acts like 2. The geometry of destroyed
  instances stays in the same way until the host destroys or changes its mesh.
  No interface change.
- 2026-12-19: every texture list (`rtx.*Textures`, `rtx.ignoreLights`,
  `rtx.lightConverter`, ...) now applies to API draws, keyed on the albedo
  texture of opaque materials and the transmittance texture of translucent
  ones; `rtx.lightConverter` also matches that texture hash, not only the
  material hash. Hashes already in a game's `rtx.conf` that did nothing for its
  API draws now take effect, so check those lists. No interface change.
- 2026-12-11: `__sky.interior` no longer takes the sun and the sky out of the v3
  haze. It picks the indoor medium (an even fog, no outdoor atmosphere), and the
  sun and sky light the haze where Sun Shafts measures them coming in through
  windows and doors. With Sun Shafts off or no scene to trace the old behaviour
  stays. No interface change. See `docs/RemixSkyAPI.md`, "Interiors".
- 2026-12-09: `__sky.settings` `key=base`. While `rtx.atmosphere.hazeMode` is not Legacy, a
  `key=base` entry leaves a key that the shown weather preset overrides on a `v3.` line.
  No interface change. See `docs/RemixSkyAPI.md`.

### Added
- 2026-12-23: version 1.20.0, the memory report. New optional named export
  `remixapi_GetMemoryReport` with `remixapi_MemoryReport` (832 bytes, with
  `structSize`), `remixapi_MemoryContent`, `remixapi_MemoryAmount` and the
  indices `REMIXAPI_MEMORY_CONTENT_*`. It says how much memory each kind of
  content takes, how much of that nothing in the scene uses, and counts what
  still takes memory although the game or the host no longer uses it. That
  includes game textures that were released and that an API material still names.
  No interface slot added. The 32-bit bridge forwards it, and now also
  `remixapi_GetMemoryPressure`. See `docs/RemixApi.md`, "Memory".
- 2026-12-21: `remixapi_MaterialInfoSpecularOcclusionEXT` revision 2: adds
  `occlusionTexture` (`uint64_t` hash of a linear texture created via
  `remixapi_CreateTexture`, 0 = none), whose red channel multiplies
  `occlusionConstant` per pixel when `rtx.specularOcclusion.enable` is on.
  USD materials can set it with `inputs:specular_occlusion_texture`. Revision 1
  callers (`bodySize == 24`, `revision == 1`) remain accepted. Hosts check
  `QueryStructSupport` for revision 2. No interface slot added. See `docs/RemixApi.md`, "Specular occlusion (1.11, rev 2 in 1.19)".
- 2026-12-21: version 1.19.0, a light's bounce light. New flat struct
  `remixapi_LightInfoIndirectEXT` (`REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT`
  = 0x4E56100F, revision 1, 16-byte body). Chained on the `remixapi_LightInfo`
  of any analytical light (`CreateLight`, `CreateLightBatched`,
  `UpdateLightDefinition`), `indirectRadianceScale` scales the light at the
  secondary vertices of a path, so 0 keeps the light's direct light and drops its
  bounce light. A light without the struct uses 1. `QueryStructSupport` reports
  it on both light functions. The bridge does not forward it. The C++ wrapper
  has `remix::LightInfoIndirectEXT`. See `docs/RemixApi.md`, "Bounce light of a
  light (1.19)". 1.18 and `0x4E56100E` are reserved for mesh levels of detail.
- 2026-12-19: instance wind, version 1.15 (the runtime reports 1.17.0). New flat struct
  `remixapi_InstanceInfoWindEXT` (`REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT`
  = 0x4E56100B) chained on `remixapi_InstanceInfo` (`DrawInstance` only).
  Revision 1 (body 64 bytes) with `REMIXAPI_WIND_MODEL_FO4_TREE`: the runtime
  moves the mesh's vertices with Fallout 4's tree wind on the GPU each frame and
  refits the instance's own BLAS. Read while `rtx.windDeform.enable` is on.
  Revision 2 (body 104 bytes) appends `time`, `timePrev`, `speed`, `weight[4]`,
  `phaseOffset`, `gameScale` and `reserved2`, with
  `REMIXAPI_WIND_MODEL_FO4_GRASS`: chained on a GPU-instanced `DrawInstance`,
  each placement's transform leans toward the wind. Read while
  `rtx.windDeform.instanceShear` is on. `QueryStructSupport` reports revision 2
  on `DrawInstance` and 0 on retained instances and `DescribeInstances`. The
  same struct, values and revisions as the Fallout 4 alpha line. No interface
  slot added. See `docs/RemixApi.md`, "Instance wind (1.15)".
- 2026-12-19: version 1.17.0, instance ray visibility.
  `remixapi_InstanceInfoRayVisibilityEXT`
  (`REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT` = 0x4E56100D, a
  flat struct, body 16 bytes, revision 1) chained on `DrawInstance`, with
  `REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY`: camera rays skip the
  instance, PSR and indirect rays see it, for particles a host also draws with
  `remixapi_DrawParticleBatch`. `QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE,
  ...)` reports revision 1. All zero is no change. Not tested through the
  bridge. See `docs/RemixApi.md`, "Instance ray visibility (1.17)".
- 2026-12-19: version 1.17.0, host particle batches. New function
  `remixapi_DrawParticleBatch`, appended to `remixapi_Interface` as
  `DrawParticleBatch` after `SetDistortionVolumes` (written only for callers
  that pass 1.17 or later) and also exported by name, with
  `remixapi_ParticleBatchInfo` (`REMIXAPI_STRUCT_TYPE_PARTICLE_BATCH_INFO` =
  0x4E560020), `remixapi_ParticleVertex`, `REMIXAPI_PARTICLE_BLEND_ALPHA` /
  `_ADDITIVE` and `REMIXAPI_PARTICLE_BATCH_FLAG_KEEP_ORDER`, `_UNLIT`,
  `_CLAMP_U`, `_CLAMP_V` and `_HIDE_BEHIND_PSR`: a host's already simulated
  particles, as textured quads, drawn by the raster particle pass over the
  frame instead of being traced. Per frame, like `DrawInstance`. Not through
  the bridge (the bridge client leaves the slot null). Not recorded by the API
  recorder. See `docs/RemixApi.md`, "Host particle batches".
- 2026-12-19: version numbers 1.14 and 1.16 have no struct on dev. They are
  the Fallout 4 alpha line's versions (OpenPBR revision 5, which dev's OpenPBR
  struct already holds; translucent animated normals `0x4E56100C`). 1.15,
  instance wind (`0x4E56100B`), is the same on both lines. None of the three
  appends a slot: dev goes from 1.13 to 1.17 so that 1.17 and its slot mean
  the same on both lines and one plugin binary runs on both. A 1.14 to 1.16
  caller gets the 1.9 interface. `0x4E56100C` is reserved. See
  `docs/RemixApi.md`, "Version numbers shared with the Fallout 4 line".
- 2026-12-19: precipitation game values and weather preset keys, no struct or
  slot changes. `SetGameValue` keys `__precip.scale`, `__precip.wind` (metres
  per second), `__precip.timeScale` and `__precip.amount` drive the raster
  particles' rain and snow while `rtx.rasterParticles.enable` is on. Weather
  preset files take `weather.rain` and `weather.snow` (0..1). See
  `documentation/RemixPrecipAPI.md`.
- 2026-12-15: `__world.id` game value. Names the world or cell the game shows;
  zones with "Only in world" set (`remix:zone:world`) count only while it
  matches. Optional. No interface change. See `documentation/RemixWorldAPI.md`.
- 2026-12-19: `__sky.nightCompensation` (`SetGameValue`): how much of the Halo Meter's night
  compensation applies, 0 to 1, while `rtx.weather.gameSky` is on. 1 without the value. No
  interface change. See `docs/RemixSkyAPI.md`.
- 2026-12-13: version 1.13.0, hex tiling. New category bit
  `REMIXAPI_INSTANCE_CATEGORY_BIT_HEX_TILING` (`1 << 30`): hides the visible
  repetition of the instance's tiled textures, like the texture list
  `rtx.hexTilingTextures`. Older runtimes ignore the bit. The value leaves the
  bits from 27 to upstream, which assigns its own upward. No struct or interface
  slot changes. See `documentation/HexTiling.md`.
- 2026-12-13: through the 32-bit bridge, `GetUIState` returns
  `REMIXAPI_UI_STATE_ADVANCED` while a Remix menu is open. It always returned
  `REMIXAPI_UI_STATE_NONE` before. The bridge client also exports
  `BridgeClient_GetMemoryStats` by name.
- 2026-12-13: the 32-bit bridge forwards `remixapi_InstanceInfoGpuInstancingEXT`
  on every instance call, `remixapi_MaterialInfoOpaqueAlbedoTintEXT` on
  `CreateMaterial`, and `remixapi_MeshInfoRefreshGeometryEXT` and
  `remixapi_AssetKeyEXT` on `CreateMesh`, for callers of every version.
- 2026-12-13: version 1.13.0, D3D9 texture import flags. `ImportD3D9TextureVNext` takes
  `REMIXAPI_D3D9_TEXTURE_IMPORT_IN_PLACE` (0x2),
  `REMIXAPI_D3D9_TEXTURE_IMPORT_SRGB` (0x4) and
  `REMIXAPI_D3D9_TEXTURE_IMPORT_OPAQUE_ALPHA` (0x8), directly and through the
  bridge. The bridge fills the `CreateMeshBatched` and `GetVramStats` slots.
- 2026-12-13: the 32-bit bridge client exports `remixapi_RegisterHostSetting`,
  `remixapi_GetHostSettingsGeneration`, `remixapi_GetHostSettingValue`,
  `remixapi_SetHostSettingValue` and `remixapi_ClearHostSettings` by name, as
  the runtime does, and adds `remixapi_PollHostSettings`, which only the bridge
  client exports. One poll returns the generation and every value that changed,
  and an unchanged generation is answered without a round trip. No interface
  change.
- 2026-12-13: the 32-bit bridge client exports
  `remixapi_CreateRetainedInstance(s)`, `remixapi_UpdateRetainedInstance(s)`,
  `remixapi_DestroyRetainedInstances` and `remixapi_DrawRetainedInstances` by
  name, as the runtime does. No call waits for the server. They forward the
  extension structs that `DrawInstance` forwards, and `QueryStructSupport`
  answers for `REMIXAPI_FUNCTION_RETAINED_INSTANCE`. No interface change.
- 2026-12-13: the 32-bit bridge forwards `SetupCamera` and
  `SetCameraMediumMaterial`. Both slots were null there. `SetupCamera` carries
  `remixapi_CameraInfoParameterizedEXT` and `remixapi_CameraInfoFrameEventsEXT`;
  other chained structs are skipped and reported by `TakeIgnoredStructs`. No
  interface change.
- 2026-12-11: `__sky.sealed` game value. `"1"` while `__sky.interior` is `"1"`
  tells NUMOS that the plugin verified the space has no openings to the
  outside, and the v3 haze then gets no sun or sky light. Optional. No interface
  change. See `docs/RemixSkyAPI.md`, "Interiors".
- 2026-12-09: version 1.12.0, OpenPBR material parameters. New flat struct
  `remixapi_MaterialInfoOpenPbrEXT`
  (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT`, `0x4E56100A`, revision
  1): the per-material opt-in to the energy-conserving BSDF
  (`REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF`) and its OpenPBR inputs: diffuse
  roughness, specular weight, colour (also the F82 metal tint) and IOR, the
  coat's colour, IOR, darkening, weight texture and roughness ramp (the coat
  weight and roughness stay in `remixapi_MaterialInfoOpaqueClearCoatEXT`),
  fuzz and the thin-film IOR. No interface slot added; nothing existing
  changes. `0x4E561005` stays reserved. See `docs/RemixApi.md`, "OpenPBR
  material parameters (1.12)".
- 2026-12-03: version 1.11.0, specular occlusion. New flat struct
  `remixapi_MaterialInfoSpecularOcclusionEXT`
  (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT`, revision 1): an
  occlusion constant and a strength for an opaque material; the runtime reduces
  its F0 by a view- and roughness-dependent estimate. Applied while
  `rtx.specularOcclusion.enable` is on. No interface slot added. See
  `docs/RemixApi.md`, "Specular occlusion (1.11)".
- 2026-12-03: `remixapi_MaterialInfoDielectricSpecularEXT` revision 2: the
  former `reserved` field is `flags`, with
  `REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY` (the F0 lights highlights
  only; sampled reflections use at most 0.04). Same body size; a revision 1
  body has 0 there. Applied while
  `rtx.hostImport.enableDielectricSpecularDirectOnly` is on. No version change.
  See `docs/RemixApi.md`, "Dielectric specular (1.10)".
- 2026-12-02: version 1.10.0, dielectric specular. New flat struct
  `remixapi_MaterialInfoDielectricSpecularEXT`
  (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT`, revision 1): the
  F0 of an opaque material's non-metal texels, times the specular level of a
  `SMOOTHNESS_IN_GREEN` spec/gloss map, in place of 0.04. Applied while
  `rtx.hostImport.enableMaterialDielectricSpecular` is on. No interface slot
  change. See `docs/RemixApi.md`, "Dielectric specular (1.10)".
- 2026-12-02: version 1.9.0, distortion volumes. New `remixapi_DistortionVolume`,
  `REMIXAPI_MAX_DISTORTION_VOLUMES` (64) and `SetDistortionVolumes`, appended to
  `remixapi_Interface` (written for callers of 1.9 or later; not through the
  bridge). The volumes reach RemixFX effects at binding 17 (formerly reserved),
  with their count in the frame data's former padding word
  (`distortionVolumeCount`). See `docs/RemixApi.md`, "Distortion volumes", and
  `docs/RemixFx.md`, "Distortion volumes".
- 2026-12-02: `remixapi_MaterialInfoMappingAlbedoEXT` revision 2 (body 40
  bytes): `paletteBands` and `paletteRowEnd` make a palette albedo as bands of
  palette rows stacked along V, so a host gives each vertex (each particle) its
  own palette row through its V coordinate. `REMIXAPI_MAX_PALETTE_BANDS` (64).
  `QueryStructSupport` reports revision 2. Revision 1 bodies read as before.
  See `docs/RemixApi.md`, "The made albedo".
- 2026-12-01: version 1.8.0, light gobos. New flat struct
  `remixapi_LightInfoGoboEXT` (`REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT` =
  0x4E561007, revision 1, 48-byte body) and the `REMIXAPI_LIGHT_GOBO_WRAP_*`
  values. Chained on the `remixapi_LightInfo` of a sphere light with shaping
  (`CreateLight`, `CreateLightBatched`, `UpdateLightDefinition`), it projects a
  texture named by its hash from the light: texture, up direction, field of view,
  rotation, wrap mode, invert and alpha. `QueryStructSupport` reports it on both
  light functions. The bridge does not forward it. See `docs/RemixApi.md`, "Light
  gobos (1.8)".
- 2026-11-17: version 1.7.0. Light replacements apply to API lights: a
  `light_<key>` prim in a mod replaces, tunes or turns off the light created
  with that `remixapi_LightInfo::hash`. `remixapi_AssetKeyEXT` can be chained
  on `remixapi_LightInfo` (`CreateLight`, `CreateLightBatched`,
  `UpdateLightDefinition`); the replacement is looked up by its key, then each
  alias, then the hash. `QueryStructSupport` reports it on both light
  functions. The bridge does not forward it on lights. No struct or slot
  changes. See `docs/RemixApi.md`, "Light replacements".
- 2026-11-08: version 1.7.0, material descriptions. No slot is appended to
  `remixapi_Interface`. New flat struct
  `remixapi_MaterialInfoMappingAlbedoEXT`
  (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT` = 0x4E561006),
  chained with `remixapi_MaterialInfoMappingEXT`: `madeHash` registers the
  made albedo under the caller's hash (materials that give the same hash share
  one made texture), and `paletteInput` (`REMIXAPI_PALETTE_INPUT_*`),
  `paletteFlags` (`REMIXAPI_PALETTE_FLAG_INPUT_SRGB`, `_LINEAR`),
  `paletteGamma` and `paletteShade` describe a shader's palette lookup. A
  zero-filled body changes nothing. New alpha source
  `REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB` (4), the largest of the albedo's R, G
  and B; `QueryStructSupport` reports revision 2 of
  `remixapi_MaterialInfoMappingEXT` on a runtime that takes it (the body is
  unchanged). The bridge forwards the struct as it forwards every flat struct
  on `CreateMaterial`. See `docs/RemixApi.md`, "Material descriptions", and
  `docs/api-vnext-design.md`, section 7.7.
  The sType 0x4E561005 is reserved for layered materials, which are deferred
  to a later version: `QueryStructSupport` reports revision 0 for it on every
  function, and no other struct will take it.
- 2026-11-07: version 1.6.0. Material descriptions, instance tints and
  compressed textures as is. No slot is appended to `remixapi_Interface`.
  New flat structs `remixapi_MaterialInfoMappingEXT`
  (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT` = 0x4E561003), chained on
  `remixapi_MaterialInfo` with `remixapi_MaterialInfoOpaqueEXT`, with
  `remixapi_TextureSlot`, `REMIXAPI_TEXTURE_CHANNEL_*`,
  `REMIXAPI_TEXTURE_SLOT_FLAG_*`, `REMIXAPI_ALPHA_SOURCE_*` and
  `REMIXAPI_VERTEX_COLOR_*`; and `remixapi_InstanceTintEXT`
  (`REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT` = 0x4E561004), chained on
  `remixapi_InstanceDescInfo` or `remixapi_InstanceInfo`.
  `REMIXAPI_INSTANCE_UPDATE_TINT` (0x10) reads `remixapi_InstanceUpdate::tint`
  for callers that pass 1.6 or later; older callers still get
  `INVALID_ARGUMENTS` for it. `QueryFormatSupport` takes
  `REMIXAPI_FORMAT_USE_TEXTURE` (0x300) with a `VkFormat` value, for the formats
  `CreateTexture` takes through `remixapi_TextureInfoHostImportEXT::vkFormat`
  (BC1 to BC7 in every variant among them). The bridge forwards flat structs on
  `CreateMaterial` and `DrawInstance` and `remixapi_TextureInfoHostImportEXT` on
  `CreateTexture` for callers of 1.6 or later. See `docs/RemixApi.md`,
  "Material descriptions", "Instance tints" and "Textures", and
  `docs/api-vnext-design.md`, section 7.5.
- 2026-11-07: the bridge carries the v-next calls for clients that pass 1.5 or
  later: the buffer, buffer mesh, scene convention and instance-by-id slots of
  1.2 to 1.4 and both 1.5 slots, all but `ImportD3D11Buffer`. Flat structs are
  forwarded as bytes on those calls, `remixapi_AssetKeyEXT` on
  `CreateMeshFromBuffers`, and bone palettes and material overrides on
  `DescribeInstances` and `DrawInstance`. `QueryFormatSupport` and
  `QueryStructSupport` answer per client version. Clients before 1.5 are
  unchanged. See `docs/RemixApi.md`, "v-next through the bridge".
- 2026-11-07: version 1.5.0. D3D9 buffers and textures. Two slots appended
  to `remixapi_Interface`, handed only to callers that pass 1.5 or later, and
  also exported by name: `ImportD3D9Buffer` names a vertex or index buffer of
  the registered D3D9 device for `CreateMeshFromBuffers` and
  `UpdateMeshFromBuffers` (MANAGED and SYSTEMMEM buffers upload their pending
  writes before each read), and `ImportD3D9TextureVNext` makes a texture from a
  D3D9 texture, under the caller's hash or, with the new
  `REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH`, under the hash the D3D9 path
  gives the image. The C++ wrapper gains both calls. See `docs/RemixApi.md`,
  "D3D9 buffers and textures", and `docs/api-vnext-design.md`, section 4.11.
- 2026-11-07: version 1.4.0. Scene conventions, instances by id and instance
  streams. Four slots appended to `remixapi_Interface`, handed only to callers
  that pass 1.4 or later and null through the bridge: `SetSceneConventions`,
  `DescribeInstances`, `UpdateInstances` and `DestroyInstances`, also exported
  by name. New types `remixapi_SceneConventionsInfo`
  (`REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO` = 0x4E560103),
  `remixapi_InstanceDescInfo` (`REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO` =
  0x4E560104), `remixapi_InstanceUpdate`, and the first flat structs,
  `remixapi_ObjectIdentityEXT` (`REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT` =
  0x4E561001) and `remixapi_InstanceStreamEXT`
  (`REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT` = 0x4E561002), both chained on
  `remixapi_InstanceDescInfo`. New flags and values:
  `REMIXAPI_SCENE_CONVENTIONS_FLAG_*`, `REMIXAPI_UV_ORIGIN_*`,
  `REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY`,
  `REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN`, `REMIXAPI_INSTANCE_UPDATE_*` (0x10 is
  reserved for a tint), `REMIXAPI_INSTANCE_STREAM_*`,
  `REMIXAPI_MESH_FLAG_FRONT_FACE_CW`, and the functions
  `REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS` and
  `REMIXAPI_FUNCTION_DESCRIBE_INSTANCES`. The conventions apply only to content
  made through the v-next calls. The C++ wrapper gains the four calls. See
  `docs/RemixApi.md`, "Scene conventions and instances by id", and
  `docs/api-vnext-design.md`, sections 4.6, 4.7, 4.10 and 5.

### Fixed
- 2026-11-07: `Shutdown` no longer releases a game's own D3D9 device that a
  plugin registered with `dxvk_RegisterD3D9Device`. It releases only the
  reference registering took. Devices made through `Startup` or
  `dxvk_CreateD3D9` are released as before. On the D3D9 host path, the
  begin-scene callback fires on every frame, not only the first: the
  device's own `Present` ends the frame.
- 2026-11-07: the bridge sends skinned meshes. Its serializer read
  `bonesPerVertex` times too many blend weights and indices per vertex, past
  the end of the caller's arrays. `blendWeights_count` and
  `blendIndices_count` are the totals, as `remix_c.h` defines them.
- 2026-11-07: the bridge client's `CreateMesh` no longer loops forever when a
  struct is chained on `remixapi_MeshInfo`. It skips the chained structs, as the
  other functions do.

### Changed
- 2026-11-17: an asset with a `remixapi_AssetKeyEXT` key falls back to its
  default key (the mesh hash or the material's content hash) after the key
  and the aliases miss, so replacements made against the default keep
  matching once a host sends keys.
- 2026-11-07: the comments of `remixapi_Format` say that its BC3 and BC5 values
  are not their `VkFormat` values (135, 136 and 139 are BC2 and BC4 in Vulkan).
  The values are unchanged.
- 2026-11-07: `CreateMeshFromBuffers` derives an asset key from
  `remixapi_AssetKeyEXT::assetName` (normalized path, XXH3-64) and looks it up
  after `key` and the aliases, and takes its default front face from
  `SetSceneConventions`. Meshes without a declaration or a name behave as in
  1.3. `CreateMesh` is unchanged. See `docs/RemixApi.md`, "Asset keys".
- 2026-11-07: version 1.3.0. Deforming and skinned meshes from the host's own
  buffers. Three slots appended to `remixapi_Interface`, handed only to callers
  that pass 1.3 or later and null through the bridge: `CreateHostBuffer`,
  `BufferWritten` and `UpdateMeshFromBuffers`, also exported by name. New types
  `remixapi_MeshUpdateInfo` (`REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO` =
  0x4E560102) and `remixapi_InstanceInfoBonePaletteEXT`
  (`REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT` = 0x4E560105, chained
  on `remixapi_InstanceInfo`, read by `DrawInstance` and the retained instance
  calls, dropped by the bridge), the flags `REMIXAPI_BUFFER_FLAG_HOST_WRITES`,
  `REMIXAPI_MESH_FLAG_DEFORMING`, `REMIXAPI_MESH_FLAG_UPDATABLE` and
  `REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT`, the layouts
  `REMIXAPI_MATRIX_LAYOUT_*` and `REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS`.
  `CreateMeshFromBuffers` now decodes `BLEND_WEIGHTS` and `BLEND_INDICES`
  (`QueryFormatSupport` answers for them), and `ImportD3D11Buffer` takes
  DYNAMIC buffers with `HOST_WRITES`. The C++ wrapper gains the three calls.
  1.2 callers see no change. See `docs/RemixApi.md`, "Updating meshes from
  buffers" and "Skinned meshes from buffers", and `docs/api-vnext-design.md`,
  sections 4.4, 4.5 and 4.9.
- 2026-11-07: version 1.2.0. Meshes from the host's own buffers. Five slots
  appended to `remixapi_Interface`, handed only to callers that pass 1.2 or
  later and null through the bridge: `QueryFormatSupport`,
  `CreateBufferFromData`, `ImportD3D11Buffer`, `ReleaseBuffer` and
  `CreateMeshFromBuffers`, also exported by name. New types
  `remixapi_BufferId`, `remixapi_BufferRange`, `remixapi_VertexSemantic`,
  `remixapi_VertexAttribute`, `remixapi_VertexStream`, `remixapi_IndexDesc`,
  `remixapi_SubmeshDesc` and `remixapi_MeshDescInfo`
  (`REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO` = 0x4E560101), the flags
  `REMIXAPI_BUFFER_FLAG_IMMUTABLE`, `REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA`,
  `REMIXAPI_MESH_FLAG_FRONT_FACE_CCW` and `REMIXAPI_VNEXT_FLAG_STRICT_CHAIN`,
  the uses `REMIXAPI_FORMAT_USE_VERTEX_BASE` and `REMIXAPI_FORMAT_USE_INDEX`,
  `REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS`, and the error codes
  `UNSUPPORTED_STRUCT`, `UNSUPPORTED_FORMAT`, `UNKNOWN_OBJECT` and
  `LIVE_OBJECT`, which only the new calls return. The C++ wrapper gains the
  five calls. Existing calls are unchanged. See `docs/RemixApi.md`, "Meshes
  from buffers", and `docs/api-vnext-design.md`, section 4.
  The new error codes are `UNSUPPORTED_FORMAT` = 0x4E560003,
  `UNSUPPORTED_STRUCT` = 0x4E560004, `UNKNOWN_OBJECT` = 0x4E560005 and
  `LIVE_OBJECT` = 0x4E560006; 0x4E560002 stays `BUFFER_TOO_SMALL`.
- 2026-11-07: version 1.1.0, struct discovery. Two slots appended to
  `remixapi_Interface`, handed only to callers that pass 1.1 or later:
  `QueryStructSupport` (whether a function reads a chained sType, also through
  the bridge) and `TakeIgnoredStructs` (the chained structs that the functions
  skipped, with counts, including the bridge client's drops). New
  `REMIXAPI_FUNCTION_*` values and `remixapi_IgnoredStruct`.
  `REMIXAPI_VERSION_BASELINE` (1.0.0) and the inline loader
  `remixapi_lib_loadRemixDllAndInitializeMinVersion`, which retries with a
  minimum version on an older runtime. The C++ wrapper gains
  `QueryStructSupport` and `TakeIgnoredStructs`. The header states the sType
  and error-code ranges reserved for later additions. Skipping of unknown
  structs on existing calls is unchanged. See `docs/api-vnext-design.md`.
- 2026-12-08: `remixapi_MaterialInfoOpaqueSkyLitParticleEXT`
  (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT`, `0x4E56000D`) chains next to
  `remixapi_MaterialInfoOpaqueEXT`. With `skyLitParticle` true, a particle drawn with the material also takes the sky
  provider's light, scaled by `rtx.particles.skyAmbientScale`. Materials without it, or with it false, keep their
  hash. The 32-bit bridge forwards it. The named export `remixapi_GetSkyLitParticleMaterialVersion` returns 1.
- 2026-12-02: `remixapi_MaterialInfoSpriteSheetEXT` (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT`, `0x4E56000C`)
  chains on `remixapi_MaterialInfo` and carries `emissionAnimatedOnly`: the sprite sheet plays on the emissive
  texture only, as a USD material's `inputs:enable_emission_animated_only` does. API materials could not set it.
- 2026-12-04: `__sky.exposureBias` (`SetGameValue`): an exposure bias in stops from the
  game's own light level, added to `rtx.tonemap.exposureBias` while `rtx.weather.gameSky`
  is on. No interface change. See `docs/RemixSkyAPI.md`.
- 2026-12-04: `__sky.settings` (`SetGameValue`): a game reports NUMOS settings from its own
  live weather (`"key=value;..."`), laid over the weather presets while
  `rtx.weather.gameSky` is on. No interface change. See `docs/RemixSkyAPI.md`,
  "Live sky settings from the game".
- 2026-12-04: the `__sky.lightningStrike` and `__sky.lightningFromGame` game
  values (`SetGameValue`). No struct, slot or version change. A new
  `__sky.lightningStrike` value triggers one lightning strike, at an optional
  render-space position. `__sky.lightningFromGame` = `1` stops the automatic
  strikes. See `docs/RemixSkyAPI.md`, "Lightning from the game".
- 2026-12-04: the `__grade.saturation`, `__grade.contrast`, `__grade.brightness` and
  `__grade.tint` game values (`SetGameValue`). No struct, slot or version change.
  While `rtx.tonemap.gameGrade` is on, they apply a game's own grade on top of the
  color grade on screen every frame. See `documentation/RemixGradeAPI.md`.
- 2026-12-04: RemixFx parameters bound to game values. No struct, slot or
  version change. An effect file's `param.<id>.gameValue = <key>` makes the
  value a plugin sets with `SetGameValue` under that key replace the
  parameter while the key is set (whitespace-separated numbers, one per
  component or one for all). See `docs/RemixFx.md`, "Binding a parameter to a
  game value".
- 2026-11-18: a second texture coordinate set for API meshes and two material layers that read it.
  `remixapi_MeshInfoSecondaryTexcoordEXT` (`REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT`, `0x4E560008`)
  chains on `remixapi_MeshInfo` with one `remixapi_MeshInfoSurfaceSecondaryTexcoord` per surface.
  `remixapi_MaterialInfoOpaqueDetailLayersEXT` (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYERS_EXT`,
  `0x4E560009`) chains next to `remixapi_MaterialInfoOpaqueEXT` and adds a detail normal map and a masked albedo,
  roughness and metallic layer on the second set. `remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT`
  (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYER_WEIGHTS_EXT`, `0x4E56000B`) chains next to the detail layers
  and weights them by a vertex colour channel: the detail normal's strength, and a per-vertex threshold that reveals the
  layer mask with a smoothstep edge, `smoothstep(t - e, t + e, m)` with `t = (1 - w) * (1 + 2e) - e` and
  `e = layerMaskEdgeWidth / 2` (`remixapi_DetailLayerWeightFlagBits`, `layerMaskEdgeWidth`). The named export
  `remixapi_GetSecondaryTexcoordVersion` returns 2: revision 1 is the second set and the detail layers, and revision 2
  adds the vertex colour weights. See `documentation/SecondaryTexcoordLayers.md`.
- 2026-11-18: `remixapi_MaterialInfoOpaqueClearCoatEXT` (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT`,
  `0x4E56000A`) chains next to `remixapi_MaterialInfoOpaqueEXT` and adds a clear coat (weight, roughness; index of
  refraction 1.5) and a pearlescent tint (colour, weight, exponent), for lacquered and coated surfaces. The named export
  `remixapi_GetClearCoatMaterialVersion` returns 1. See `documentation/ClearCoatMaterial.md`.
- 2026-11-02: `remixapi_UpdateTexture`, a named export that writes rectangles of a
  `CreateTexture` texture in place and regenerates the lower mips of the changed area.
  Adds `remixapi_TextureUpdateInfo` and `remixapi_TextureUpdateRect`.
- 2026-11-02: `remixapi_UpdateMaterial`, a named export that changes a live
  material and keeps its handle. Parameters and textures other than the albedo
  rebuild nothing. Alpha, blend, opacity, the albedo texture and the sampler rebuild
  the users. A change of material type returns `INVALID_ARGUMENTS`.
- 2026-11-02: config layers. The named exports `remixapi_CreateConfigLayer`,
  `remixapi_SetConfigLayerBlends` and `remixapi_DestroyConfigLayer` load a sparse
  `.conf` or in-memory key and value pairs (`remixapi_ConfigLayerValue`) as an option
  layer that the host fades, ranked above `rtx.conf` and below
  user settings and quality presets. `remixapi_GetConfigValue` reads an option's
  resolved value as `.conf` text. Adds `remixapi_ConfigLayerInfoEXT`
  (`REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT`, `0x4E560005`),
  `remixapi_ConfigLayerBlend` and `REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL` (`0x4E560002`).

### Changed
- 2026-11-07: the bridge client fills `QueryFormatSupport`, which answers 0
  for every format (the bridge has no `CreateMeshFromBuffers`), and
  `QueryStructSupport` reports the light structs on
  `REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION`, which the bridge forwards.
- 2026-11-18: `remixapi_InitializeLibrary` writes only the part of
  `remixapi_Interface` that the caller's version knows, in the runtime and in the
  bridge client. Every accepted version knows the whole current table, so callers
  see no difference until a minor version appends a function pointer. The bridge
  zero-initializes struct fields that it does not forward. The surface is
  unchanged.
- 2026-11-02: `SetConfigVariable` writes an option flagged `NoSave` to the Derived
  layer instead of the User layer, so the runtime's menus can change it afterwards.

### Removed
- 2026-10-21: the named export `remixapi_fork_ReplayIdentityTrace` and its
  result struct `remixapi_fork_IdentityReplayResult`, with the D3D9 identity
  trace it replayed (`rtx.d3d9Identity.traceFrames`). It was a diagnostics
  entry point for `remix_replay --identity-trace`, not part of the plugin
  contract; `remix_c.h` and `remixapi_Interface` are unchanged.

### Fixed
- 2026-12-10: `CreateMesh` and `CreateMeshBatched` skip a surface whose vertex or index
  count is `UINT32_MAX` or more, and a skinned surface with more than
  `REMIXAPI_INSTANCE_INFO_MAX_BONES_COUNT` bones per vertex, and count it as `data`. A mesh
  left without surfaces returns `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS`, as before. The
  surface is unchanged. An unindexed surface whose vertex count is not a multiple of 3 is
  still built (upstream skips it): the one or two vertices past its last whole triangle are
  part of no triangle, and the runtime logs one warning per mesh handle.
- 2026-12-08: a cyclic or overlong `pNext` chain no longer hangs the runtime or the bridge
  client. Every chain walk stops after 64 structs and logs a warning once per walk. A struct past
  that counts as not chained, and `CreateTexture` returns `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS`
  for such a chain. The surface is unchanged.
- 2026-11-21: the bridge client's `CreateMesh` no longer hangs when
  `remixapi_MeshInfo::pNext` is set. It drops each mesh extension with a warning
  and sends the mesh. The surface is unchanged.
- 2026-11-21: the bridge client sends a skinned mesh's blend weights and blend
  indices as `blendWeights_count` and `blendIndices_count` elements, the totals
  `remix_c.h` defines. It multiplied them by `bonesPerVertex` and the vertex
  count again and read past the caller's arrays. The surface is unchanged.
- 2026-11-21: the 32-bit bridge forwards `UpdateLightDefinition` and
  `AutoInstancePersistentLights` to the runtime. They were stubs that did
  nothing, and `UpdateLightDefinition` returned `GENERAL_FAILURE`, so a
  32-bit plugin could change a light only by destroying and re-creating it.
  An update now carries every light shape, as `CreateLight` does, and keeps
  the light's identity. The client checks the handle and the base `sType` and
  returns `SUCCESS` without waiting for the server. No struct or table slot
  changed.
- 2026-11-21: on the D3D9 host path, the begin-scene callback fires on every
  frame, not only the first: the device's own `Present` ends the frame. It
  still fires neither the end-scene nor the present callback.
- 2026-11-21: `Shutdown` no longer releases a game's own D3D9 device that a
  plugin registered with `dxvk_RegisterD3D9Device`. It releases only the
  reference registering took. Devices made through `Startup` or
  `dxvk_CreateD3D9` are released as before.

### Changed
- 2026-10-30: `CreateMaterial` with a live hash no longer ignores the new data. An
  identical description returns at once with no rebuilds, and different data
  replaces the material and rebuilds its users. `DestroyMaterial` then
  `CreateMaterial` still works. The API's signatures are unchanged.
- 2026-10-27: `REMIXAPI_VERSION` is `1.0.0` (was `0.1000.1`), for the release
  after `public-rpv2-rc1`. Major 1 marks the Remix Plus line as distinct from
  NVIDIA dxvk-remix (0.x) and other forks. Under the version check, the runtime
  and the bridge client accept 1.x callers whose minor is at most theirs, and
  also 0.1000.x callers (the header of `rebased-9-19` and rc1), because the
  interface table and all structs are unchanged. Every other 0.x caller, such as
  NVIDIA's 0.6.x or another fork's 0.1003.x, is rejected. Existing 0.1000.x
  binaries keep working unrebuilt, and the version-gated struct reads still
  apply to them. Rebuild against this header to use the new exports. See
  `docs/RemixApi-Migration.md`.
- 2026-10-25: `remixapi_GetMemoryPressure` reports the runtime's own pressure
  level, which now follows `usageBytes` (driver usage minus the free space inside
  the runtime's memory chunks) instead of the driver's usage. The struct is
  unchanged.
- 2026-10-25: the entry points check their input (docs/frontend-conformance.md)
  and count what they reject or fix in the runtime log's `[SceneInput]` line.
  `DrawInstance`, `CreateRetainedInstance(s)` and `UpdateRetainedInstance`
  return `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` for a non-finite transform or
  GPU-instance transform, or a bone or instance-transform array of null with a
  count. `CreateMesh` and `CreateMeshBatched` drop a surface without vertices
  or with too few blend indices or weights, and return
  `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` when no surface is left; non-finite
  positions become 0 with their triangles collapsed, a triangle with an index
  past `vertices_count` collapses, and a blend index of 256 or more becomes 0.
  An instance with fewer bones than its mesh's blend indices name gets identity
  for the rest, and bones past 256 are dropped. `UpdateRetainedInstance` of a
  destroyed handle no longer creates it again, and `DestroyMesh` drops a
  pending `CreateMeshBatched` of the same hash. The surface is unchanged.
- 2026-10-25: `remixapi_StartupInfo::combineGuiInFinalColor` takes effect. With
  `rtx.gui.enableExternalPresenter` set, false keeps the Remix GUI out of the
  final color, so the host composites it from `dxvk_CopyRenderingOutput`'s GUI
  output. It had no effect before, and the GUI was always in the final color.
- 2026-10-21: `remixapi_AssetKeyEXT` is always honored. The runtime option
  `rtx.scene.assetKeys` that gated it is removed, and so are the scene
  options that made retained instances use the scene's lanes and lock-free
  command queue: those paths are now always on. The API surface is unchanged.
- 2026-10-20: `remixapi_GetMemoryPressure` reports a `level` that never exceeds
  the runtime's own pressure level, which now follows the driver's usage. The
  reported `level`, `usageBytes`, `bytesToRelease` and `requestHostRelease` follow
  usage minus the free space inside the runtime's memory chunks.
  `requestHostRelease` is set from level 2 (High) by default.

### Added
- 2026-11-03: `remixapi_InstanceInfoDecalOrderEXT`
  (`REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT` = 0x4E560007), chained on
  `remixapi_InstanceInfo` for `DrawInstance`, `CreateRetainedInstance(s)` and
  `UpdateRetainedInstance`. It sets a decal instance's draw order, 0 to 255: overlapping
  decals composite from the lowest order up. A value past 255 returns
  `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS`. Instances without a `DECAL_*` category ignore it,
  and without the struct decals keep the runtime's order. The bridge does not forward it.
  `remixapi_Interface` and `REMIXAPI_VERSION` are unchanged. docs/RemixApi.md, "Decal order".
- 2026-11-02: `remixapi_MaterialInfoTextureTransformEXT`
  (`REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT` = 0x4E560006), chained onto
  `remixapi_MaterialInfo` to scale, rotate, offset and scroll an opaque or translucent material's
  textures. Existing structs are unchanged, a material without it has identity controls, and a
  runtime that predates it ignores it. The 32-bit bridge does not forward it. See
  `documentation/TextureTransforms.md`.
- 2026-10-27: color grading, as named exports: `remixapi_SetColorGradePreset`,
  `remixapi_SetColorGrade`, `remixapi_MixColorGradePresets`, `remixapi_GetColorGrade` and
  `remixapi_SaveColorGradePreset`, with `remixapi_ColorGradeEXT`
  (`REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT` = 0x4E560004, `REMIXAPI_COLOR_GRADE_VERSION` 1).
  Besides the grade (matrix, balance, saturation, contrast), the struct carries the tone curve's
  `anchor` (default 0.18) and `shoulder` (default 0.01). A 0 in either takes the default.
  The bridge exports and forwards them. `remixapi_Interface` is unchanged. docs/RemixApi.md,
  "Color grading".
- 2026-10-27: `REMIXAPI_HOST_SETTING_FLAG_USER_MENU` (0x4) in `remix_c.h`. A host
  setting with this flag also appears in the user menu (Alt+X) under Game Settings,
  with the same control as in the developer menu's Host Settings tab. The struct
  and the other flag values are unchanged.

- 2026-10-26: `remixapi_ConfigureExternalFrame` / `PFN_remixapi_ConfigureExternalFrame`
  and `remixapi_ExternalFrameEXT` (`REMIXAPI_STRUCT_TYPE_EXTERNAL_FRAME_EXT` =
  `0x4E560003`, `REMIXAPI_EXTERNAL_FRAME_VERSION` = 1): the presented frame is
  copied every `Present` into an exported R8G8B8A8_UNORM image with a ready and
  a released binary semaphore, all as OPAQUE_WIN32 NT handles, so another Vulkan
  device or process shows it without a CPU readback (docs/RemixApi.md,
  "External frame"). A named export, so `remixapi_Interface` and
  `REMIXAPI_VERSION` are unchanged.
- 2026-10-26: `REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE` (`0x4E560001`), the first
  fork error code, in the fork range that the fork struct types use.
- `remixapi_DrawScreenOverlayD3D11` / `PFN_remixapi_DrawScreenOverlayD3D11`
  and `remixapi_ScreenOverlayLayerD3D11`: a native D3D11 host passes its UI
  render targets (up to 8 layers, with a premultiplied-alpha flag and a
  destination rectangle). Remix copies them on the GPU into persistent images.
  This is a named export like the other D3D11 host extensions, so
  `remixapi_Interface` and `REMIXAPI_VERSION` are unchanged.
- Runtime option `rtx.enableGpuScreenOverlay` (Developer Options, "GPU Screen
  Overlay (D3D11 Hosts)"), default on.
- 2026-10-03: `remixapi_TextureInfoHostImportEXT`
  (`REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT` = 33), chained on
  `remixapi_TextureInfo`. `CreateTexture` then carries what a D3D11 import
  carries: `encoding` (`REMIXAPI_TEXTURE_ENCODING_*`) and an optional
  `vkFormat` that overrides `format`. The API recorder's replayer uses it for
  recorded imports. Commit `2f2a32165`.
- 2026-10-03: `REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE` in
  `remixapi_TextureInfoHostImportEXT.flags`. It swaps the image of the live
  texture registered under `hash` in place and keeps its texture-table slot,
  as `ReplaceD3D11TextureEx` does. Without a live texture under that hash, the
  texture is created normally. Commit `1066c5580`.
- 2026-10-03: `remixapi_CameraInfoFrameEventsEXT`
  (`REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT` = `0x4E560001`) and
  the flags `REMIXAPI_CAMERA_FRAME_EVENT_CAMERA_CUT`, `_HISTORY_INVALID` and
  `_ORIGIN_SHIFT`, chained on the main camera's `remixapi_CameraInfo`.
  A cut or history invalidation restarts temporal history without clearing
  the scene. An origin shift moves the camera history by `originShift`, so the
  host's origin move is neither camera motion nor a cut. Fork sTypes start at
  `0x4E560000`, a range upstream never uses. Commit `e3e70114e`.
- 2026-10-04: `remixapi_AssetKeyEXT`
  (`REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT` = `0x4E560002`), chained on
  `remixapi_MeshInfo` or `remixapi_MaterialInfo`. It gives the asset the key
  that mods, captures and caches use instead of the mesh hash or material
  content hash, plus aliases (keys older host versions produced) and an
  optional name. Replacements are looked up by key, then by each alias in
  order. It is honored while `rtx.scene.assetKeys` is on (default off).
  Commit `0b31bedd5`.
- 2026-10-06: named export `remixapi_fork_ReplayIdentityTrace(const wchar_t*
  path, remixapi_fork_IdentityReplayResult* result)`, a diagnostics entry
  point for `remix_replay --identity-trace`. It replays a D3D9 identity trace
  (`rtx.d3d9Identity.traceFrames`) through a private draw-call tracker on the
  calling thread and presents nothing. It is declared in
  `src/dxvk/rtx_render/rtx_fork_d3d9_identity_trace_format.h`, not in
  `remix_c.h`, so `remixapi_Interface` and `REMIXAPI_VERSION` are unchanged.
  Commit `4408886d5`.

## [0.1000.1]

Remix Plus rebased onto NVIDIA dxvk-remix `0.6.5`, which grew
`remixapi_MaterialInfoOpaqueEXT` by four DLSS control-mask fields (112 -> 128
bytes on x64, 92 -> 108 on x86). The runtime and the bridge client read those
fields only from callers reporting API version `0.1000.1` or newer; binaries
built against `0.1000.0` keep working and receive upstream's defaults.

### Added
- remixapi_MaterialInfoOpaqueEXT.enableDlssControlMask (inherited from upstream 0.6.5)
- remixapi_MaterialInfoOpaqueEXT.dlssControlMaskIntensity (inherited from upstream 0.6.5)
- remixapi_MaterialInfoOpaqueEXT.dlssControlMaskToneStrength (inherited from upstream 0.6.5)
- remixapi_MaterialInfoOpaqueEXT.dlssControlMaskStructuralStrength (inherited from upstream 0.6.5)

### Changed
- `REMIXAPI_VERSION` is now `0.1000.1` (was `0.1000.0`).

## [0.1000.0]

Remix Plus adopts its own ABI version line (reserved MINOR `1000`), distinct
from stock NVIDIA dxvk-remix `0.6.x`. Because the runtime treats every minor as
breaking while MAJOR is 0, this version makes the runtime reject binaries built
against stock Remix `0.6.x` or against older Remix Plus `0.6.x` — the
`remixapi_Interface` layout and `remixapi_InstanceCategoryBit` ABI differ
between them. Rebuild plugins/hosts against this header.

### Added
- `REMIXAPI_INSTANCE_CATEGORY_BIT_SMOOTH_NORMALS` (bit 24) — the upstream name
  for the category previously exposed (under the fork) only as `LEGACY_EMISSIVE`.
  Use `SMOOTH_NORMALS`; the old alias has been removed (see below).

### Changed
- `remixapi_InstanceCategoryBit` bit values now match upstream NVIDIA exactly.
  An earlier fork build had shifted `IGNORE_ALPHA_CHANNEL` to bit 8 (cascading
  bits 8–20 up by one) to mirror the internal `InstanceCategories` order; this
  is reverted. The C↔internal mapping in `toRtCategories()` is by-name, so the
  public bit values are free to — and now do — match upstream. **Breaking** for
  any consumer that had serialized or hard-coded the shifted bit values.
- `remixapi_Interface.SetCameraMediumMaterial` moved from the middle of the
  struct (between `SetupCamera` and `DrawInstance`) to immediately after
  `Present`, mirroring upstream's canonical layout (upstream `2bac8874`). Fork
  extension functions remain appended after it. **Breaking** struct-offset
  change; rebuild consumers. The `sizeof(remixapi_Interface)` sentinel is
  unchanged (move, not add/remove).
- `REMIXAPI_VERSION` is now `0.1000.0` (was `0.6.4`).

### Fixed
- `remixapi_AutoInstancePersistentLights` no longer emits a per-frame
  `LockDevice` + empty `EmitCs` on the native-D3D9 present path when no external
  (C-API) light has ever been registered and no C-API scene work is queued.
  This empty per-frame dispatch disturbed the light pipeline for native-only
  consumers, manifesting as "persistent lights break all lights / heavy
  flicker." Genuine C-API light consumers are unaffected (the persistent
  re-instancing path is preserved).

### Removed
- `REMIXAPI_INSTANCE_CATEGORY_BIT_LEGACY_EMISSIVE` is **removed**. Its name
  implied emissive behavior, but it routed to bit 24 / `InstanceCategories::SmoothNormals`
  — so any caller using it got a silent wrong-category result. Removing it turns
  that into a compile error; use `REMIXAPI_INSTANCE_CATEGORY_BIT_SMOOTH_NORMALS`.
  Source-only break — the bit layout, enum size, and struct offsets are unchanged
  (bit 24 still exists as `SMOOTH_NORMALS`), so no binary/ABI change and the
  `0.1000.0` version line is unaffected.

## [0.6.5]

### Added
- remixapi_MaterialInfoOpaqueEXT.enableDlssControlMask
- remixapi_MaterialInfoOpaqueEXT.dlssControlMaskIntensity
- remixapi_MaterialInfoOpaqueEXT.dlssControlMaskToneStrength
- remixapi_MaterialInfoOpaqueEXT.dlssControlMaskStructuralStrength

## [0.4.2]

### Added
- MaterialInfoOpaqueEXT.displaceOut

### Changed
- renamed MaterialInfoOpaqueEXT.heightTextureStrength to MaterialInfoOpaqueEXT.displaceIn

### Fixed

### Removed


## [0.4.3]

### Added
- remixapi_MaterialInfoOpaqueSubsurfaceEXT.subsurfaceDiffusionProfile
- remixapi_MaterialInfoOpaqueSubsurfaceEXT.subsurfaceRadius
- remixapi_MaterialInfoOpaqueSubsurfaceEXT.subsurfaceRadiusScale
- remixapi_MaterialInfoOpaqueSubsurfaceEXT.subsurfaceMaxSampleRadius

### Changed

### Fixed

### Removed
