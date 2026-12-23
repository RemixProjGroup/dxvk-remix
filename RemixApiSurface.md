# Remix C API Surface

> Auto-generated from [`public/include/remix/remix_c.h`](public/include/remix/remix_c.h)
> by `scripts-common/generate_remix_api_md.py`. **Do not hand-edit.**
> Regenerate via `scripts/regen-docs.ps1` from the repo root.

This page is a flat exhaustive reference of every type, function pointer,
enum, struct, and macro that a plugin or host application compiles
against. For the conceptual / mental-model walkthrough of how to USE
the API, see [`docs/RemixApi.md`](docs/RemixApi.md).

---

## Macros and version

| Name | Value |
| :-- | :-- |
| `REMIX_C_H_` | `` |
| `REMIXAPI_CALL` | `__stdcall` |
| `REMIXAPI_PTR` | `REMIXAPI_CALL` |
| `REMIXAPI` | `__declspec(dllexport)` |
| `REMIXAPI` | `__declspec(dllimport)` |
| `REMIXAPI_VERSION_MAKE(major, minor, patch)` | `(      (((uint64_t)(major)) << 48) \|      (((uint64_t)(minor)) << 16) \|      (((uint64_t)(patch))      ) )` |
| `REMIXAPI_VERSION_GET_MAJOR(version)` | `(((uint64_t)(version) >> 48) & (uint64_t)0xFFFF)` |
| `REMIXAPI_VERSION_GET_MINOR(version)` | `(((uint64_t)(version) >> 16) & (uint64_t)0xFFFFFFFF)` |
| `REMIXAPI_VERSION_GET_PATCH(version)` | `(((uint64_t)(version)      ) & (uint64_t)0xFFFF)` |
| `REMIXAPI_VERSION_MAJOR` | `1` |
| `REMIXAPI_VERSION_MINOR` | `20` |
| `REMIXAPI_VERSION_PATCH` | `0` |
| `REMIXAPI_VERSION_BASELINE` | `REMIXAPI_VERSION_MAKE(1, 0, 0)` |
| `REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR` | `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR` |
| `REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DEFAULT_DIRS` | `LOAD_LIBRARY_SEARCH_DEFAULT_DIRS` |
| `REMIX_WINAPI_MAX_PATH` | `MAX_PATH` |
| `REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR` | `0x00000100` |
| `REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DEFAULT_DIRS` | `0x00001000` |
| `REMIX_WINAPI_MAX_PATH` | `260` |
| `REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY` | `1u  // the F0 lights highlights only; reflections use at most 0.04` |
| `REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF` | `1u  // shade with the energy-conserving BSDF in "Opt-in materials only"` |
| `REMIXAPI_OPEN_PBR_FLAG_SPECULAR` | `2u  // specularWeight, specularColor and specularIor are set` |
| `REMIXAPI_OPEN_PBR_FLAG_COAT` | `4u  // the coat fields are set` |
| `REMIXAPI_OPEN_PBR_FLAG_FUZZ` | `8u  // the fuzz fields are set` |
| `REMIXAPI_CAMERA_FRAME_EVENT_CAMERA_CUT` | `0x1u` |
| `REMIXAPI_CAMERA_FRAME_EVENT_HISTORY_INVALID` | `0x2u` |
| `REMIXAPI_CAMERA_FRAME_EVENT_ORIGIN_SHIFT` | `0x8u` |
| `REMIXAPI_INSTANCE_INFO_MAX_BONES_COUNT` | `256` |
| `REMIXAPI_LIGHT_GOBO_WRAP_CLAMP` | `0u // Black.` |
| `REMIXAPI_LIGHT_GOBO_WRAP_REPEAT` | `1u // The image tiles.` |
| `REMIXAPI_LIGHT_GOBO_WRAP_MIRROR` | `2u // The image tiles, every other copy flipped.` |
| `REMIXAPI_LIGHT_GOBO_WRAP_EXTEND` | `3u // The edge texels continue.` |
| `REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE` | `0x1u` |
| `REMIXAPI_TEXTURE_ENCODING_NONE` | `0u` |
| `REMIXAPI_TEXTURE_ENCODING_NORMAL_TANGENT_XY` | `1u  // normal: unsigned X/Y, Z rebuilt` |
| `REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_RED` | `2u  // roughness = 1 - red` |
| `REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_GREEN` | `3u  // roughness = 1 - green` |
| `REMIXAPI_HOST_SETTING_FLAG_REQUIRES_RESTART` | `0x1u` |
| `REMIXAPI_HOST_SETTING_FLAG_READ_ONLY` | `0x2u` |
| `REMIXAPI_HOST_SETTING_FLAG_USER_MENU` | `0x4u` |
| `REMIXAPI_COLOR_GRADE_VERSION` | `1u` |
| `REMIXAPI_EXTERNAL_FRAME_VERSION` | `1u` |
| `REMIXAPI_FUNCTION_CREATE_MATERIAL` | `1u` |
| `REMIXAPI_FUNCTION_CREATE_MESH` | `2u` |
| `REMIXAPI_FUNCTION_SETUP_CAMERA` | `3u` |
| `REMIXAPI_FUNCTION_DRAW_INSTANCE` | `4u` |
| `REMIXAPI_FUNCTION_CREATE_LIGHT` | `5u` |
| `REMIXAPI_FUNCTION_CREATE_TEXTURE` | `6u` |
| `REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION` | `7u` |
| `REMIXAPI_FUNCTION_RETAINED_INSTANCE` | `8u` |
| `REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS` | `9u` |
| `REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS` | `10u` |
| `REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS` | `11u` |
| `REMIXAPI_FUNCTION_DESCRIBE_INSTANCES` | `12u` |
| `REMIXAPI_BUFFER_FLAG_IMMUTABLE` | `0x1u` |
| `REMIXAPI_BUFFER_FLAG_HOST_WRITES` | `0x2u` |
| `REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA` | `0x1u` |
| `REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT` | `0x2u` |
| `REMIXAPI_MESH_FLAG_DEFORMING` | `0x1u` |
| `REMIXAPI_MESH_FLAG_FRONT_FACE_CCW` | `0x2u` |
| `REMIXAPI_MESH_FLAG_UPDATABLE` | `0x8u` |
| `REMIXAPI_MESH_FLAG_FRONT_FACE_CW` | `0x10u` |
| `REMIXAPI_VNEXT_FLAG_STRICT_CHAIN` | `0x80000000u` |
| `REMIXAPI_FORMAT_USE_VERTEX_BASE` | `0x100u` |
| `REMIXAPI_FORMAT_USE_INDEX` | `0x200u` |
| `REMIXAPI_FORMAT_USE_TEXTURE` | `0x300u` |
| `REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4` | `0u` |
| `REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X3` | `1u` |
| `REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X4` | `2u` |
| `REMIXAPI_MATRIX_LAYOUT_COLUMN_MAJOR_4X4` | `3u` |
| `REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD` | `0x1u` |
| `REMIXAPI_SCENE_CONVENTIONS_FLAG_FRONT_FACE_CCW` | `0x2u` |
| `REMIXAPI_UV_ORIGIN_TOP_LEFT` | `0u` |
| `REMIXAPI_UV_ORIGIN_BOTTOM_LEFT` | `1u` |
| `REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY` | `0x1u` |
| `REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX` | `0u` |
| `REMIXAPI_INSTANCE_STREAM_LAYOUT_POS_ROT_SCALE` | `1u` |
| `REMIXAPI_INSTANCE_STREAM_NO_FIELD` | `0xFFFFFFFFu` |
| `REMIXAPI_INSTANCE_STREAM_MAX_COUNT` | `65536u` |
| `REMIXAPI_WIND_MODEL_FO4_TREE` | `1u` |
| `REMIXAPI_WIND_MODEL_FO4_GRASS` | `2u` |
| `REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY` | `0x1u` |
| `REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN` | `0x1u` |
| `REMIXAPI_INSTANCE_UPDATE_TRANSFORM` | `0x01u` |
| `REMIXAPI_INSTANCE_UPDATE_VISIBILITY` | `0x02u` |
| `REMIXAPI_INSTANCE_UPDATE_MATERIAL` | `0x04u` |
| `REMIXAPI_INSTANCE_UPDATE_TEXTURE_TRANSFORM` | `0x08u` |
| `REMIXAPI_INSTANCE_UPDATE_TINT` | `0x10u` |
| `REMIXAPI_INSTANCE_UPDATE_CATEGORIES` | `0x20u` |
| `REMIXAPI_INSTANCE_UPDATE_STREAM` | `0x40u` |
| `REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH` | `0x1u` |
| `REMIXAPI_D3D9_TEXTURE_IMPORT_IN_PLACE` | `0x2u` |
| `REMIXAPI_D3D9_TEXTURE_IMPORT_SRGB` | `0x4u` |
| `REMIXAPI_D3D9_TEXTURE_IMPORT_OPAQUE_ALPHA` | `0x8u` |
| `REMIXAPI_TEXTURE_CHANNEL_R` | `0u` |
| `REMIXAPI_TEXTURE_CHANNEL_G` | `1u` |
| `REMIXAPI_TEXTURE_CHANNEL_B` | `2u` |
| `REMIXAPI_TEXTURE_CHANNEL_A` | `3u` |
| `REMIXAPI_TEXTURE_CHANNEL_LUMINANCE` | `4u` |
| `REMIXAPI_TEXTURE_SLOT_FLAG_INVERT` | `0x1u` |
| `REMIXAPI_TEXTURE_SLOT_FLAG_SRGB` | `0x2u` |
| `REMIXAPI_ALPHA_SOURCE_ALBEDO_ALPHA` | `0u  // the albedo texture's alpha` |
| `REMIXAPI_ALPHA_SOURCE_ALBEDO_LUMINANCE` | `1u  // the luminance of the albedo texture's sample` |
| `REMIXAPI_ALPHA_SOURCE_SLOT` | `2u  // the alpha slot's texture` |
| `REMIXAPI_ALPHA_SOURCE_NONE` | `3u  // opaque, e.g. BC1 data whose alpha means something else` |
| `REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB` | `4u` |
| `REMIXAPI_VERTEX_COLOR_IGNORE` | `0u` |
| `REMIXAPI_VERTEX_COLOR_MULTIPLY_ALBEDO` | `1u  // albedo and emissive by RGB, opacity by A` |
| `REMIXAPI_VERTEX_COLOR_ALPHA_ONLY` | `2u  // opacity by A` |
| `REMIXAPI_VERTEX_COLOR_MULTIPLY_RGB` | `3u  // albedo and emissive by RGB` |
| `REMIXAPI_PALETTE_INPUT_LUMINANCE` | `0u  // the luminance of the stored values, as without the struct` |
| `REMIXAPI_PALETTE_INPUT_R` | `1u` |
| `REMIXAPI_PALETTE_INPUT_G` | `2u` |
| `REMIXAPI_PALETTE_INPUT_B` | `3u` |
| `REMIXAPI_PALETTE_FLAG_INPUT_SRGB` | `0x1u` |
| `REMIXAPI_PALETTE_FLAG_LINEAR` | `0x2u` |
| `REMIXAPI_MAX_PALETTE_BANDS` | `64u` |
| `REMIXAPI_MAX_DISTORTION_VOLUMES` | `64u` |
| `REMIXAPI_PARTICLE_BLEND_ALPHA` | `0u` |
| `REMIXAPI_PARTICLE_BLEND_ADDITIVE` | `1u` |
| `REMIXAPI_PARTICLE_BATCH_FLAG_KEEP_ORDER` | `0x1u` |
| `REMIXAPI_PARTICLE_BATCH_FLAG_UNLIT` | `0x2u` |
| `REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_U` | `0x4u` |
| `REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_V` | `0x8u` |
| `REMIXAPI_PARTICLE_BATCH_FLAG_HIDE_BEHIND_PSR` | `0x10u` |
| `REMIXAPI_RETAINED_UPDATE_TRANSFORM` | `0x1u` |
| `REMIXAPI_RETAINED_UPDATE_VISIBILITY` | `0x2u` |
| `REMIXAPI_SCREEN_OVERLAY_LAYER_PREMULTIPLIED` | `0x1u  // RGB already multiplied by alpha` |
| `REMIXAPI_SCREEN_OVERLAY_MAX_LAYERS` | `8u` |
| `REMIXAPI_MEMORY_PRESSURE_NONE` | `0u` |
| `REMIXAPI_MEMORY_PRESSURE_ELEVATED` | `1u` |
| `REMIXAPI_MEMORY_PRESSURE_HIGH` | `2u` |
| `REMIXAPI_MEMORY_PRESSURE_CRITICAL` | `3u` |
| `REMIXAPI_MEMORY_CONTENT_GAME_TEXTURES` | `0u // Textures and render targets of the game's own device` |
| `REMIXAPI_MEMORY_CONTENT_GAME_BUFFERS` | `1u` |
| `REMIXAPI_MEMORY_CONTENT_MATERIAL_TEXTURES` | `2u // Replacement textures and textures made through this API` |
| `REMIXAPI_MEMORY_CONTENT_MESHES` | `3u // Replacement meshes and meshes made through this API` |
| `REMIXAPI_MEMORY_CONTENT_SCENE_GEOMETRY` | `4u // The runtime's own copies of what is in the scene` |
| `REMIXAPI_MEMORY_CONTENT_ACCELERATION_STRUCTURES` | `5u` |
| `REMIXAPI_MEMORY_CONTENT_OPACITY_MICROMAPS` | `6u` |
| `REMIXAPI_MEMORY_CONTENT_RENDER_TARGETS` | `7u // The runtime's own render targets` |
| `REMIXAPI_MEMORY_CONTENT_OTHER_BUFFERS` | `8u` |
| `REMIXAPI_MEMORY_CONTENT_SLOTS` | `16u // The other entries are 0` |

---

## Typedefs and handles

| Name | Aliased type |
| :-- | :-- |
| `IDirect3D9Ex` | `struct IDirect3D9Ex` |
| `IDirect3DDevice9Ex` | `struct IDirect3DDevice9Ex` |
| `IDirect3DSurface9` | `struct IDirect3DSurface9` |
| `IDirect3DTexture9` | `struct IDirect3DTexture9` |
| `remixapi_HWND` | `HWND` |
| `remixapi_HMODULE` | `HMODULE` |
| `remixapi_loader_PROC` | `FARPROC` |
| `remixapi_HWND` | `struct HWND__*` |
| `remixapi_HMODULE` | `struct HINSTANCE__*` |
| `remixapi_Bool` | `uint32_t` |
| `remixapi_MaterialHandle` | `struct remixapi_MaterialHandle_T*` |
| `remixapi_MeshHandle` | `struct remixapi_MeshHandle_T*` |
| `remixapi_LightHandle` | `struct remixapi_LightHandle_T*` |
| `remixapi_TextureHandle` | `struct remixapi_TextureHandle_T*` |
| `remixapi_Path` | `const wchar_t*` |
| `remixapi_DetailLayerWeightFlags` | `uint32_t` |
| `remixapi_InstanceCategoryFlags` | `uint32_t` |
| `remixapi_D3D11TextureToken` | `void*` |
| `remixapi_BufferId` | `uint64_t` |

---

## Enums

### `remixapi_StructType`

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_STRUCT_TYPE_NONE` | `0` |  |
| `REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO` | `1` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO` | `2` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT` | `3` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT` | `4` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT` | `5` |  |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO` | `6` |  |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT` | `7` |  |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT` | `8` |  |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT` | `9` |  |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT` | `10` |  |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT` | `11` |  |
| `REMIXAPI_STRUCT_TYPE_MESH_INFO` | `12` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO` | `13` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT` | `14` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT` | `15` |  |
| `REMIXAPI_STRUCT_TYPE_CAMERA_INFO` | `16` |  |
| `REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT` | `17` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SUBSURFACE_EXT` | `18` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_OBJECT_PICKING_EXT` | `19` |  |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT` | `20` |  |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_USD_EXT` | `21` |  |
| `REMIXAPI_STRUCT_TYPE_STARTUP_INFO` | `22` |  |
| `REMIXAPI_STRUCT_TYPE_PRESENT_INFO` | `23` |  |
| `REMIXAPI_STRUCT_TYPE_DEPRECATED_LEGACY_PARTICLE_SYSTEM` | `24` |  |
| `REMIXAPI_STRUCT_TYPE_TEXTURE_INFO` | `25` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT` | `26` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT` | `27` |  |
| `REMIXAPI_STRUCT_TYPE_CAMERA_MEDIUM_INFO` | `28` |  |
| `REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT` | `29` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SPEC_GLOSS_EXT` | `30` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT` | `31` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT` | `32` |  |
| `REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT` | `33` |  |
| `REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT` | `0x4E560001` | Remix Plus struct types live from 0x4E560000 on, a range upstream never uses, so a new upstream sType cannot collide with them. 0x4E560001 to 0x4E5600FF hold the extensions from before 1.1. 0x4E560100 to 0x4E560FFF are for structs that the bridge serializes field by field. 0x4E561000 to 0x4E561FFF are for flat structs, which hold no pointers and cross the bridge as bytes. See docs/api-vnext-design.md, sections 3.3 (R6) and 3.5. |
| `REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT` | `0x4E560002` |  |
| `REMIXAPI_STRUCT_TYPE_EXTERNAL_FRAME_EXT` | `0x4E560003` |  |
| `REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT` | `0x4E560004` |  |
| `REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT` | `0x4E560005` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT` | `0x4E560006` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT` | `0x4E560007` |  |
| `REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT` | `0x4E560008` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYERS_EXT` | `0x4E560009` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT` | `0x4E56000A` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYER_WEIGHTS_EXT` | `0x4E56000B` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT` | `0x4E56000C` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT` | `0x4E56000D` |  |
| `REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO` | `0x4E560101` | Added in 1.2. |
| `REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO` | `0x4E560102` | Added in 1.3. |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT` | `0x4E560105` |  |
| `REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO` | `0x4E560103` | Added in 1.4. |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO` | `0x4E560104` |  |
| `REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT` | `0x4E561001` |  |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT` | `0x4E561002` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT` | `0x4E561003` | Added in 1.6. |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT` | `0x4E561004` |  |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT` | `0x4E561006` | Added in 1.7. 0x4E561005 is reserved for the deferred layered materials; never give it to another struct. |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT` | `0x4E561007` | Added in 1.8. |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT` | `0x4E561008` | Added in 1.10. |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT` | `0x4E561009` | Added in 1.11. |
| `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT` | `0x4E56100A` | Added in 1.12. |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT` | `0x4E56100B` | Added in 1.15. |
| `REMIXAPI_STRUCT_TYPE_PARTICLE_BATCH_INFO` | `0x4E560020` | 0x4E56100C (translucent animated normals, 1.16) is taken on the Fallout 4 alpha line, which shares this numbering; never give it to another struct here. See docs/RemixApi.md, "Version numbers shared with the Fallout 4 line". Added in 1.17. It holds a pointer and does not cross the bridge. |
| `REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT` | `0x4E56100D` | Added in 1.17. A flat struct. |
| `REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT` | `0x4E56100F` | 1.18 and 0x4E56100E are reserved for mesh levels of detail; never give them to another struct. Added in 1.19. A flat struct. |

### `remixapi_ErrorCode`

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_ERROR_CODE_SUCCESS` | `0` |  |
| `REMIXAPI_ERROR_CODE_GENERAL_FAILURE` | `1` |  |
| `REMIXAPI_ERROR_CODE_LOAD_LIBRARY_FAILURE` | `2` | WinAPI's LoadLibrary has failed |
| `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` | `3` |  |
| `REMIXAPI_ERROR_CODE_GET_PROC_ADDRESS_FAILURE` | `4` | Couldn't find 'remixInitialize' function in the .dll |
| `REMIXAPI_ERROR_CODE_ALREADY_EXISTS` | `5` | CreateD3D9 / RegisterD3D9Device can be called only once |
| `REMIXAPI_ERROR_CODE_REGISTERING_NON_REMIX_D3D9_DEVICE` | `6` | RegisterD3D9Device requires the device that was created with IDirect3DDevice9Ex, returned by CreateD3D9 |
| `REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED` | `7` | RegisterD3D9Device was not called |
| `REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION` | `8` |  |
| `REMIXAPI_ERROR_CODE_SET_DLL_DIRECTORY_FAILURE` | `9` | WinAPI's SetDllDirectory has failed |
| `REMIXAPI_ERROR_CODE_GET_FULL_PATH_NAME_FAILURE` | `10` | WinAPI's GetFullPathName has failed |
| `REMIXAPI_ERROR_CODE_NOT_INITIALIZED` | `11` |  |
| `REMIXAPI_ERROR_CODE_HRESULT_NO_REQUIRED_GPU_FEATURES` | `0x88960001` | Error codes that are encoded as HRESULT, i.e. returned from D3D9 functions. Look MAKE_D3DHRESULT, but with _FACD3D=0x896, instead of D3D9's 0x876 |
| `REMIXAPI_ERROR_CODE_HRESULT_DRIVER_VERSION_BELOW_MINIMUM` | `0x88960002` |  |
| `REMIXAPI_ERROR_CODE_HRESULT_DXVK_INSTANCE_EXTENSION_FAIL` | `0x88960003` |  |
| `REMIXAPI_ERROR_CODE_HRESULT_VK_CREATE_INSTANCE_FAIL` | `0x88960004` |  |
| `REMIXAPI_ERROR_CODE_HRESULT_VK_CREATE_DEVICE_FAIL` | `0x88960005` |  |
| `REMIXAPI_ERROR_CODE_HRESULT_GRAPHICS_QUEUE_FAMILY_MISSING` | `0x88960006` |  |
| `REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE` | `0x4E560001` | Remix Plus error codes live from 0x4E560000 on, like the Remix Plus struct types. They are returned only by functions added with them, never by older functions. The device or the current output does not support the requested feature. |
| `REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL` | `0x4E560002` | The output buffer is too small. The call reports the size it needs. |
| `REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT` | `0x4E560003` | A vertex semantic, vertex or index format, decode step or layout that the runtime cannot decode. Added in 1.2. |
| `REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT` | `0x4E560004` | A chained struct that the function does not read, on a call with REMIXAPI_VNEXT_FLAG_STRICT_CHAIN. Added in 1.2. |
| `REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT` | `0x4E560005` | A buffer, mesh or instance id that is not live. Added in 1.2. |
| `REMIXAPI_ERROR_CODE_LIVE_OBJECT` | `0x4E560006` | A create of an id or hash that is live. Added in 1.2. |

### `remixapi_DetailLayerWeightFlagBits`

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_DETAIL_NORMAL` | `1 << 0` | detailNormalStrength is multiplied by the vertex colour's detailNormalWeightChannel. |
| `REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_LAYER_MASK_THRESHOLD` | `1 << 1` | The layer mask is thresholded by the vertex colour's layerMaskWeightChannel. |

### `remixapi_CameraType`

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_CAMERA_TYPE_WORLD` | `(implicit)` |  |
| `REMIXAPI_CAMERA_TYPE_SKY` | `(implicit)` |  |
| `REMIXAPI_CAMERA_TYPE_VIEW_MODEL` | `(implicit)` |  |

### `remixapi_UIState`

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_UI_STATE_NONE` | `0` |  |
| `REMIXAPI_UI_STATE_BASIC` | `1` |  |
| `REMIXAPI_UI_STATE_ADVANCED` | `2` |  |

### `remixapi_InstanceCategoryBit`

Bit values match upstream NVIDIA dxvk-remix exactly. These are a published
ABI contract — do NOT reorder or reassign. The C<->internal mapping is
by name in toRtCategories(), so the bit values need not follow the internal
InstanceCategories order.

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI` | `1 << 0` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_MATTE` | `1 << 1` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_SKY` | `1 << 2` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE` | `1 << 3` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_LIGHTS` | `1 << 4` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ANTI_CULLING` | `1 << 5` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_MOTION_BLUR` | `1 << 6` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_OPACITY_MICROMAP` | `1 << 7` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_HIDDEN` | `1 << 8` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE` | `1 << 9` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_BEAM` | `1 << 10` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_STATIC` | `1 << 11` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_DYNAMIC` | `1 << 12` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_SINGLE_OFFSET` | `1 << 13` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_NO_OFFSET` | `1 << 14` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_ALPHA_BLEND_TO_CUTOUT` | `1 << 15` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_TERRAIN` | `1 << 16` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_ANIMATED_WATER` | `1 << 17` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_MODEL` | `1 << 18` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_BODY` | `1 << 19` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_BAKED_LIGHTING` | `1 << 20` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ALPHA_CHANNEL` | `1 << 21` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_TRANSPARENCY_LAYER` | `1 << 22` | Deprecated. Reserved for API compatibility and ignored by the runtime. |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE_EMITTER` | `1 << 23` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_SMOOTH_NORMALS` | `1 << 24` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_HAIR_CARDS` | `1 << 25` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_VIEW_MODEL` | `1 << 26` |  |
| `REMIXAPI_INSTANCE_CATEGORY_BIT_HEX_TILING` | `1 << 30` | Hides the visible repetition of the instance's textures (rtx.hexTiling). Ignored before version 1.13. Upstream assigns its bits upward, so this one leaves the bits from 27 free for it. |

### `remixapi_dxvk_CopyRenderingOutputType`

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_FINAL_COLOR` | `0` |  |
| `REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_DEPTH` | `1` |  |
| `REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_NORMALS` | `2` |  |
| `REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_OBJECT_PICKING` | `3` |  |
| `REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_GUI` | `4` |  |

### `remixapi_Format`

Texture upload API
The values are this enum's own. Each names the VkFormat in its comment, but BC3 and BC5 do not have that VkFormat's
value (135, 136 and 139 are BC2_UNORM, BC2_SRGB and BC4_UNORM in Vulkan). Other formats, BC1 with alpha, BC2, BC4,
BC5_SNORM and BC6H among them, go through remixapi_TextureInfoHostImportEXT::vkFormat, and QueryFormatSupport with
REMIXAPI_FORMAT_USE_TEXTURE says which ones a runtime takes.

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_FORMAT_R8G8B8A8_UNORM` | `37,` |  |
| `REMIXAPI_FORMAT_R8G8B8A8_SRGB` | `43,` |  |
| `REMIXAPI_FORMAT_B8G8R8A8_UNORM` | `44,` |  |
| `REMIXAPI_FORMAT_B8G8R8A8_SRGB` | `50,` |  |
| `REMIXAPI_FORMAT_BC1_RGB_UNORM` | `131,` |  |
| `REMIXAPI_FORMAT_BC1_RGB_SRGB` | `132,` |  |
| `REMIXAPI_FORMAT_BC3_UNORM` | `135,` |  |
| `REMIXAPI_FORMAT_BC3_SRGB` | `136,` |  |
| `REMIXAPI_FORMAT_BC5_UNORM` | `139,` |  |
| `REMIXAPI_FORMAT_BC7_UNORM` | `145,` |  |
| `REMIXAPI_FORMAT_BC7_SRGB` | `146,` |  |

### `remixapi_HostSettingType`

Host settings: a host (game plugin) exposes its own options as live
controls in the developer menu's "Host Settings" tab. Optional named
exports; the versioned Interface table is unchanged. Probe with
GetProcAddress(dll, "remixapi_RegisterHostSetting").

Every value is a double: BOOL 0/1, INT/ENUM an integral value, FLOAT as
is, ACTION a click counter the menu increments (a button). The runtime
stores the value; the menu edits it. The host reads
remixapi_GetHostSettingsGeneration() once per frame (an atomic load) and
only re-reads values when it changed. All functions are thread-safe and
may be called from any thread.

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_HOST_SETTING_TYPE_BOOL` | `0` |  |
| `REMIXAPI_HOST_SETTING_TYPE_INT` | `1` |  |
| `REMIXAPI_HOST_SETTING_TYPE_FLOAT` | `2` |  |
| `REMIXAPI_HOST_SETTING_TYPE_ENUM` | `3,` |  |
| `REMIXAPI_HOST_SETTING_TYPE_ACTION` | `4,` |  |

### `remixapi_VertexSemantic`

| Member | Value | Notes |
| :-- | :-: | :-- |
| `REMIXAPI_VERTEX_SEMANTIC_POSITION` | `0` |  |
| `REMIXAPI_VERTEX_SEMANTIC_NORMAL` | `1` |  |
| `REMIXAPI_VERTEX_SEMANTIC_TANGENT` | `2` |  |
| `REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0` | `3` |  |
| `REMIXAPI_VERTEX_SEMANTIC_COLOR0` | `4` |  |
| `REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS` | `5` |  |
| `REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES` | `6` |  |
| `REMIXAPI_VERTEX_SEMANTIC_TEXCOORD1` | `7` |  |
| `REMIXAPI_VERTEX_SEMANTIC_LAYER_WEIGHTS` | `8` |  |

---

## Structs

### `remixapi_Rect2D`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `int32_t` | `left` |  |
| `int32_t` | `top` |  |
| `int32_t` | `right` |  |
| `int32_t` | `bottom` |  |

### `remixapi_Float2D`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `float` | `x` |  |
| `float` | `y` |  |

### `remixapi_Float3D`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `float` | `x` |  |
| `float` | `y` |  |
| `float` | `z` |  |

### `remixapi_Float4D`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `float` | `x` |  |
| `float` | `y` |  |
| `float` | `z` |  |
| `float` | `w` |  |

### `remixapi_Transform`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `float` | `matrix[3][4]` |  |

### `remixapi_StartupInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_HWND` | `hwnd` |  |
| `remixapi_Bool` | `disableSrgbConversionForOutput` |  |
| `remixapi_Bool` | `forceNoVkSwapchain` | If true, 'dxvk_GetExternalSwapchain' can be used to retrieve a raw VkImage, so the application can present it, for example by using OpenGL interop: converting VkImage to OpenGL, and presenting it via OpenGL. Default: false. Use VkSwapchainKHR to present frame into HWND. |
| `remixapi_Bool` | `editorModeEnabled` |  |
| `remixapi_Bool` | `combineGuiInFinalColor` | With this disabled, the user must fetch the GUI buffer using the, remixapi_dxvk_CopyRenderingOutputType, api with the, remixapi_dxvk_CopyRenderingOutputType, field set to: 'REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_GUI' Otherwise the GUI will be drawn in the final color buffer. |

### `remixapi_MaterialInfoOpaqueEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Path` | `roughnessTexture` |  |
| `remixapi_Path` | `metallicTexture` |  |
| `float` | `anisotropy` |  |
| `remixapi_Float3D` | `albedoConstant` |  |
| `float` | `opacityConstant` |  |
| `float` | `roughnessConstant` |  |
| `float` | `metallicConstant` |  |
| `remixapi_Bool` | `thinFilmThickness_hasvalue` |  |
| `float` | `thinFilmThickness_value` |  |
| `remixapi_Bool` | `alphaIsThinFilmThickness` |  |
| `remixapi_Path` | `heightTexture` |  |
| `float` | `displaceIn` |  |
| `remixapi_Bool` | `useDrawCallAlphaState` | If true, InstanceInfoBlendEXT is used as a source for alpha state |
| `remixapi_Bool` | `blendType_hasvalue` |  |
| `int` | `blendType_value` |  |
| `remixapi_Bool` | `invertedBlend` |  |
| `int` | `alphaTestType` |  |
| `uint8_t` | `alphaReferenceValue` |  |
| `float` | `displaceOut` |  |
| `remixapi_Bool` | `enableDlssControlMask` |  |
| `float` | `dlssControlMaskIntensity` |  |
| `float` | `dlssControlMaskToneStrength` |  |
| `float` | `dlssControlMaskStructuralStrength` |  |

### `remixapi_MaterialInfoOpaqueSubsurfaceEXT`

Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in pNext chain

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Path` | `subsurfaceTransmittanceTexture` |  |
| `remixapi_Path` | `subsurfaceThicknessTexture` |  |
| `remixapi_Path` | `subsurfaceSingleScatteringAlbedoTexture` |  |
| `remixapi_Float3D` | `subsurfaceTransmittanceColor` |  |
| `float` | `subsurfaceMeasurementDistance` |  |
| `remixapi_Float3D` | `subsurfaceSingleScatteringAlbedo` |  |
| `float` | `subsurfaceVolumetricAnisotropy` |  |
| `remixapi_Bool` | `subsurfaceDiffusionProfile` |  |
| `remixapi_Float3D` | `subsurfaceRadius` |  |
| `float` | `subsurfaceRadiusScale` |  |
| `float` | `subsurfaceMaxSampleRadius` |  |
| `remixapi_Path` | `subsurfaceRadiusTexture` |  |

### `remixapi_MaterialInfoOpaqueSpecGlossEXT`

Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT
in its pNext chain. Describes a specular/gloss source map bound as the
roughness texture, for hosts whose content uses that workflow.
Check remixapi_GetSpecGlossMaterialVersion() before chaining it: a runtime
that predates it ignores the struct and would read the map as roughness.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint32_t` | `roughnessEncoding` | REMIXAPI_TEXTURE_ENCODING_* of the roughness texture. Applies when the texture itself carries no encoding (uploaded with remixapi_CreateTexture); an encoding given at import wins. SMOOTHNESS_IN_* makes roughnessConstant the lower bound of the decoded roughness, as for imported textures. |
| `float` | `metalStrength` | Per-pixel metalness from the specular map. Requires a SMOOTHNESS_IN_GREEN roughness texture, whose red channel then holds the (gamma-encoded) specular level. metallic = metalStrength * ramp(spec * max(specularTint)) between specularMetalLow and specularMetalHigh, attenuated where the albedo luminance (gamma) approaches metalAlbedoLuminanceMax (>= 1: off). metalStrength 0 disables it; the material's metallicConstant still applies where the map is not sampled. |
| `float` | `specularMetalLow` |  |
| `float` | `specularMetalHigh` |  |
| `float` | `metalAlbedoLuminanceMax` |  |
| `remixapi_Float3D` | `specularTint` | Specular colour (gamma, 0..1). Non-zero: metal texels take spec * tint as their albedo (their F0). Zero: albedo is kept and the ramp uses spec alone. |

### `remixapi_MaterialInfoOpaqueAlbedoTintEXT`

Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT
in its pNext chain. Multiplies the RGB of the sampled albedo texture by
albedoTint, so one untinted texture can be shared by differently tinted
materials (skin/hair tints). The multiply happens on the texture's encoded
(gamma) values before the shader linearizes them, the same as multiplying
8-bit texels on the CPU; for an sRGB-format texture (sampled linear) the
tint is linearized first. Alpha, albedoConstant (used when there is no
texture) and the other maps are untouched. (1,1,1) is a no-op. Components
are clamped to [0, 16].
Check remixapi_GetMaterialAlbedoTintVersion() before relying on it: a
runtime that predates it ignores the struct and renders the texture
untinted.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Float3D` | `albedoTint` |  |

### `remixapi_MaterialInfoOpaqueDetailLayersEXT`

Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. Two layers over
the base material, both read with the mesh's second texture coordinate set (remixapi_MeshInfoSecondaryTexcoordEXT).
The base material keeps the first set. A mesh without a second set reads the layers with the first one.
The layers add surface detail that is mapped apart from the base material, such as wear, grime or a second finish.
Detail normal: a tangent-space normal map blended over the base normal (reoriented normal mapping). It is
encoded like the base normal map: Remix's octahedral encoding, or tangent XY for a texture imported with
REMIXAPI_TEXTURE_ENCODING_NORMAL_TANGENT_XY. detailNormalStrength 0 or no texture disables it.
Masked layer: mask = (texture ? the layerMaskChannel channel of the texture : 1) * layerMaskStrength. The
albedo, roughness and metallic blend towards layerAlbedo (gamma), layerRoughness and layerMetallic by the
mask, for example worn edges that expose a different material. layerMaskStrength 0 disables it.
Each texture's coordinates are the second set times its *TexcoordScale. The material's sampler is used.
Check remixapi_GetSecondaryTexcoordVersion() before chaining it: a runtime that predates it ignores the struct.
See documentation/SecondaryTexcoordLayers.md.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYERS_EXT |
| `void*` | `pNext` |  |
| `remixapi_Path` | `detailNormalTexture` |  |
| `float` | `detailNormalStrength` | 0..1 |
| `remixapi_Float2D` | `detailNormalTexcoordScale` | (0, 0) is read as (1, 1). |
| `remixapi_Path` | `layerMaskTexture` |  |
| `uint32_t` | `layerMaskChannel` | 0: red, 1: green, 2: blue, 3: alpha. |
| `float` | `layerMaskStrength` | 0..1 |
| `remixapi_Float3D` | `layerAlbedo` | Gamma-encoded, 0..1. |
| `float` | `layerRoughness` | Perceptual, 0..1. |
| `float` | `layerMetallic` | 0..1 |
| `remixapi_Float2D` | `layerTexcoordScale` | (0, 0) is read as (1, 1). |

### `remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT`

Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueDetailLayersEXT in its pNext chain.
Weights the detail layers per vertex by the mesh's interpolated vertex colour (remixapi_HardcodedVertex::color,
each channel read as a linear 0..1 value, before the baked lighting normalization). w is the chosen channel.
The weights apply before the layers' strengths.
REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_DETAIL_NORMAL: the detail normal's strength is w * detailNormalStrength.
REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_LAYER_MASK_THRESHOLD: the mask is
smoothstep(t - e, t + e, m) * layerMaskStrength, with the per-vertex threshold t = (1 - w) * (1 + 2e) - e and
e = layerMaskEdgeWidth / 2, where m is the mask texture's channel, or 1 without a texture.
The layer shows where m is above t, so w 0 shows none of it and w 1 shows all of it.
layerMaskEdgeWidth 0 makes the edge a hard step.
Without the flag, the mask is m * layerMaskStrength.
The struct does not change how the vertex colour affects the albedo.
Check remixapi_GetSecondaryTexcoordVersion() >= 2 before chaining it: an older runtime ignores the struct and
renders the layers unweighted. See documentation/SecondaryTexcoordLayers.md.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYER_WEIGHTS_EXT |
| `void*` | `pNext` |  |
| `remixapi_DetailLayerWeightFlags` | `flags` | remixapi_DetailLayerWeightFlagBits |
| `uint32_t` | `detailNormalWeightChannel` | 0: red, 1: green, 2: blue, 3: alpha. |
| `uint32_t` | `layerMaskWeightChannel` | 0: red, 1: green, 2: blue, 3: alpha. |
| `float` | `layerMaskEdgeWidth` | 0..1. The width of the fade around t. 0 is a hard step. |

### `remixapi_MaterialInfoOpaqueClearCoatEXT`

Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. Layers for coated
and lacquered surfaces, such as varnished wood, glazed ceramics, coated plastics or automotive finishes:
Clear coat: a second, dielectric GGX specular lobe over the base (index of refraction 1.5, so 4% reflectance at
normal incidence). The coat's Fresnel-weighted share of the light goes to the coat and the rest reaches the
base. It reads the base's shading normal. clearCoatWeight 0 disables it.
Pearlescent: the albedo turns from the base colour at normal incidence towards pearlescentColor (gamma) at
grazing angles, by pearlescentWeight * (1 - n.v)^pearlescentExponent. pearlescentWeight 0 disables it.
Check remixapi_GetClearCoatMaterialVersion() before chaining it: a runtime that predates it ignores the struct and
renders the base material alone. See documentation/ClearCoatMaterial.md.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT |
| `void*` | `pNext` |  |
| `float` | `clearCoatWeight` | 0..1 |
| `float` | `clearCoatRoughness` | Perceptual, 0..1. |
| `remixapi_Float3D` | `pearlescentColor` | Gamma-encoded, 0..1. |
| `float` | `pearlescentWeight` | 0..1 |
| `float` | `pearlescentExponent` | 0.1..32. 0 is read as 3. |

### `remixapi_MaterialInfoOpaqueSkyLitParticleEXT`

Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. With skyLitParticle
true, a particle drawn with the material also takes the sky provider's light (NUMOS, clouds included), scaled by
rtx.particles.skyAmbientScale, on top of the froxel radiance cache, which holds the analytic lights but no sky.
It acts only when the material is drawn as a particle. Set it only for particles that see open sky, such as rain,
snow or outdoor dust: indoor smoke with it glows in the sky's colour. Without the struct, or with skyLitParticle
false, the material is not sky-lit and its hash is unchanged.
Check remixapi_GetSkyLitParticleMaterialVersion() before relying on it: a runtime that predates it ignores the
struct and lights the particles without the sky.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT |
| `void*` | `pNext` |  |
| `remixapi_Bool` | `skyLitParticle` |  |

### `remixapi_MaterialInfoTextureTransformEXT`

Chained onto remixapi_MaterialInfo, next to remixapi_MaterialInfoOpaqueEXT or
remixapi_MaterialInfoTranslucentEXT, to scale, rotate, offset and scroll all of the material's textures.
A zero-initialized struct with textureScale_hasvalue false is the identity. A runtime that predates
the struct ignores it and renders the textures untransformed. See documentation/TextureTransforms.md.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT |
| `void*` | `pNext` |  |
| `float` | `textureScrollRate` | UV units per second. 0 disables scrolling. |
| `float` | `textureScrollAngle` | Degrees: 0 is positive U, 90 is positive V. |
| `remixapi_Bool` | `textureScale_hasvalue` |  |
| `remixapi_Float2D` | `textureScale_value` | Per-axis scale applied before rotation. Default: (1, 1). |
| `remixapi_Float2D` | `textureOffset` | UV units, added after scale and rotation. |
| `float` | `textureRotation` | Degrees around the UV origin, after scale and before offset. |

### `remixapi_MaterialInfoSpriteSheetEXT`

Chained onto remixapi_MaterialInfo, next to remixapi_MaterialInfoOpaqueEXT or
remixapi_MaterialInfoTranslucentEXT: how the material's sprite sheet (spriteSheetRow, spriteSheetCol,
spriteSheetFps) plays, as a USD material's inputs:enable_emission_animated_only does. A runtime that
predates the struct ignores it and animates every texture.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT |
| `void*` | `pNext` |  |
| `remixapi_Bool` | `emissionAnimatedOnly` | Play the sheet on the emissive texture only; the others keep the whole UV range. |

### `remixapi_MaterialInfoDielectricSpecularEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 24 for revisions 1 and 2 |
| `uint32_t` | `revision` | 2 |
| `remixapi_Float3D` | `dielectricSpecular` |  |
| `uint32_t` | `flags` | REMIXAPI_DIELECTRIC_SPECULAR_FLAG_*; revision 1: 0 |

### `remixapi_MaterialInfoSpecularOcclusionEXT`

Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. Specular occlusion:
how much of the material's reflection survives the small relief its normal map stands for (gaps, pores, cracks),
which a path tracer cannot see. occlusionConstant is the share of open directions above the surface (an ambient
occlusion value, 1 = none occluded); the runtime turns it into a reduction of F0 (and so of the grazing
reflectance) that grows toward grazing view angles and on smoother surfaces. strength scales the effect.
A zero field means 1, so a zero-initialised struct has no effect. Applied while rtx.specularOcclusion.enable is
on. Read by a runtime whose QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...) reports revision 1 or
later; other runtimes ignore it. Revision 2 adds occlusionTexture (hash of a linear texture created via
remixapi_CreateTexture; 0 = none), whose red channel multiplies occlusionConstant per pixel. A flat struct
(docs/api-vnext-design.md, section 3.5). Added in 1.11; revision 2 added in 1.19.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 24 for revision 1, 32 for revision 2 |
| `uint32_t` | `revision` | 1 or 2 |
| `float` | `occlusionConstant` | [0, 1]; 0 means 1 |
| `float` | `strength` | [0, 1]; 0 means 1 |
| `uint32_t` | `flags` | reserved, 0 |
| `uint32_t` | `reserved` | 0 |
| `uint64_t` | `occlusionTexture` | Revision 2 (bodySize >= 32): |

### `remixapi_MaterialInfoOpenPbrEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 104 for revision 1 |
| `uint32_t` | `revision` | 1 |
| `uint32_t` | `flags` | REMIXAPI_OPEN_PBR_FLAG_* |
| `float` | `diffuseRoughness` | OpenPBR base_diffuse_roughness, [0, 1]; 0 = Lambert |
| `float` | `specularWeight` | With REMIXAPI_OPEN_PBR_FLAG_SPECULAR (otherwise 1, white, 1.5). The dielectric F0 becomes specularWeight * specularColor * ((specularIor - 1) / (specularIor + 1))^2, clamped to [0, 1]. On a material that can be metal (a metallic constant above 0, a metallic texture, or spec/gloss metalness), a specularColor other than white also tints the Fresnel of its metal texels toward grazing angles (OpenPBR's F82 tint, 8 bits per channel). |
| `remixapi_Float3D` | `specularColor` | linear RGB [0, 1] |
| `float` | `specularIor` | [1, 3] |
| `remixapi_Float3D` | `coatColor` | With REMIXAPI_OPEN_PBR_FLAG_COAT (otherwise white, 1.5, 0): OpenPBR coat_color (linear RGB, tints the base seen through the coat), coat_ior ([1, 3]; 0 = 1.5) and coat_darkening ([0, 1]). The coat weight is the clear coat struct's clearCoatWeight times a channel of coatWeightTexture (the OpenPBR coat_weight map) times the roughness ramp. coatWeightTexture is the hash of a texture created through the API (as remixapi_MaterialInfoMappingEXT names textures); 0 = none. coatWeightTextureChannel: 0 R, 1 G, 2 B, 3 A. The ramp reads the base perceptual roughness of each texel: the coat is full at and below coatRoughnessRampMin, none at and above coatRoughnessRampMax, and smooth in between; min >= max (0 and 0) is no ramp. 8-bit precision each. |
| `float` | `coatIor` |  |
| `float` | `coatDarkening` |  |
| `uint64_t` | `coatWeightTexture` |  |
| `uint32_t` | `coatWeightTextureChannel` |  |
| `float` | `coatRoughnessRampMin` |  |
| `float` | `coatRoughnessRampMax` |  |
| `float` | `fuzzWeight` | With REMIXAPI_OPEN_PBR_FLAG_FUZZ (otherwise 0, white, 0.5): OpenPBR fuzz_weight ([0, 1]; 0 = no fuzz), fuzz_color (linear RGB) and fuzz_roughness ([0, 1]). A sheen layer over the coat and the base, for cloth, velvet and dust. 8-bit precision each. |
| `remixapi_Float3D` | `fuzzColor` |  |
| `float` | `fuzzRoughness` |  |
| `float` | `thinFilmIor` | OpenPBR thin_film_ior, the IOR of the material's thin film ([1, 3], 8-bit precision). It applies where the material has a thin film (remixapi_MaterialInfoOpaqueEXT thinFilmThickness_hasvalue). 0 = the default, 1.5. |
| `uint32_t` | `reserved` | 0 |

### `remixapi_MaterialInfoTranslucentEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Path` | `transmittanceTexture` |  |
| `float` | `refractiveIndex` |  |
| `remixapi_Float3D` | `transmittanceColor` |  |
| `float` | `transmittanceMeasurementDistance` |  |
| `remixapi_Bool` | `thinWallThickness_hasvalue` |  |
| `float` | `thinWallThickness_value` |  |
| `remixapi_Bool` | `useDiffuseLayer` |  |

### `remixapi_MaterialInfoPortalEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint8_t` | `rayPortalIndex` |  |
| `float` | `rotationSpeed` |  |

### `remixapi_MaterialInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint64_t` | `hash` |  |
| `remixapi_Path` | `albedoTexture` |  |
| `remixapi_Path` | `normalTexture` |  |
| `remixapi_Path` | `tangentTexture` |  |
| `remixapi_Path` | `emissiveTexture` |  |
| `float` | `emissiveIntensity` |  |
| `remixapi_Float3D` | `emissiveColorConstant` |  |
| `uint8_t` | `spriteSheetRow` |  |
| `uint8_t` | `spriteSheetCol` |  |
| `uint8_t` | `spriteSheetFps` |  |
| `uint8_t` | `filterMode` |  |
| `uint8_t` | `wrapModeU` |  |
| `uint8_t` | `wrapModeV` |  |

### `remixapi_HardcodedVertex`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `float` | `position[3]` |  |
| `float` | `normal[3]` |  |
| `float` | `texcoord[2]` |  |
| `uint32_t` | `color` |  |
| `uint32_t` | `_pad0` |  |
| `uint32_t` | `_pad1` |  |
| `uint32_t` | `_pad2` |  |
| `uint32_t` | `_pad3` |  |
| `uint32_t` | `_pad4` |  |
| `uint32_t` | `_pad5` |  |
| `uint32_t` | `_pad6` |  |

### `remixapi_MeshInfoSkinning`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint32_t` | `bonesPerVertex` |  |
| `const float*` | `blendWeights_values` | Each tuple of 'bonesPerVertex' float-s defines a vertex. I.e. the size must be (bonesPerVertex * vertexCount). |
| `uint32_t` | `blendWeights_count` |  |
| `const uint32_t*` | `blendIndices_values` | Each tuple of 'bonesPerVertex' uint32_t-s defines a vertex. I.e. the size must be (bonesPerVertex * vertexCount). |
| `uint32_t` | `blendIndices_count` |  |

### `remixapi_MeshInfoSurfaceTriangles`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `const remixapi_HardcodedVertex*` | `vertices_values` |  |
| `uint64_t` | `vertices_count` |  |
| `const uint32_t*` | `indices_values` |  |
| `uint64_t` | `indices_count` |  |
| `remixapi_Bool` | `skinning_hasvalue` |  |
| `remixapi_MeshInfoSkinning` | `skinning_value` |  |
| `remixapi_MaterialHandle` | `material` |  |

### `remixapi_MeshInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint64_t` | `hash` |  |
| `const remixapi_MeshInfoSurfaceTriangles*` | `surfaces_values` |  |
| `uint32_t` | `surfaces_count` |  |

### `remixapi_MeshInfoRefreshGeometryEXT`

Link into remixapi_MeshInfo::pNext to REPLACE the geometry of a mesh that
is already registered under the same hash, instead of the default behavior
of ignoring the repeated registration.

Intended for CPU-deformed geometry whose topology is fixed but whose vertex
positions are rewritten by the host every few frames (e.g. facial morphs
for lip sync, blinks, and expressions). Re-using the hash is what
makes this work: the mesh handle IS the hash, and the handle feeds both
ExternalDrawState::computeExternalDrawIdentityHash and the spatial-map hash,
so minting a fresh hash per update would hand the scene manager a brand-new
object every time -- a new RtInstance with no previous-frame correspondence,
i.e. no motion vectors and no denoiser history (ghosting).

On refresh, the runtime carries the previous registration's topology and
layout hashes over to the new surfaces and leaves only VertexPosition fresh.
DrawCallCache therefore keeps the same BlasEntry (it buckets on
TopologicalHash) and processGeometryInfo resolves to kUpdateBVH, which
ping-pongs the history buffers and populates previousPositionBuffer --
giving the morph correct motion vectors rather than merely stable ones.

The refresh is ignored (falls back to leaving the existing mesh alone) if no
mesh is registered under the hash, or if the surface count differs from the
registered one -- a changed surface count is a different mesh, not a morph.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |

### `remixapi_MeshInfoSurfaceSecondaryTexcoord`

The second texture coordinate set of one surface: one coordinate per vertex, in the surface's vertex order.
A surface with texcoords_values NULL, or with texcoords_count other than its vertices_count, has no second set.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `const remixapi_Float2D*` | `texcoords_values` |  |
| `uint64_t` | `texcoords_count` |  |

### `remixapi_MeshInfoSecondaryTexcoordEXT`

Link into remixapi_MeshInfo::pNext to give the mesh a second texture coordinate set, which the layers of
remixapi_MaterialInfoOpaqueDetailLayersEXT read. surfaces_values[i] belongs to remixapi_MeshInfo::surfaces_values[i].
Surfaces past surfaces_count have no second set. The coordinates are not transformed by the material's texture
transform. The set is interpolated with the hit like the first one, and a mesh without it costs nothing extra.
Check remixapi_GetSecondaryTexcoordVersion() before relying on it: a runtime that predates it ignores the struct.
See documentation/SecondaryTexcoordLayers.md.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT |
| `void*` | `pNext` |  |
| `const remixapi_MeshInfoSurfaceSecondaryTexcoord*` | `surfaces_values` |  |
| `uint32_t` | `surfaces_count` |  |

### `remixapi_CameraInfoParameterizedEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Float3D` | `position` |  |
| `remixapi_Float3D` | `forward` |  |
| `remixapi_Float3D` | `up` |  |
| `remixapi_Float3D` | `right` |  |
| `float` | `fovYInDegrees` |  |
| `float` | `aspect` |  |
| `float` | `nearPlane` |  |
| `float` | `farPlane` |  |

### `remixapi_CameraInfoFrameEventsEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint32_t` | `flags` | REMIXAPI_CAMERA_FRAME_EVENT_* |
| `remixapi_Float3D` | `originShift` | ORIGIN_SHIFT only |

### `remixapi_AssetKeyEXT`

Remix Plus scene interface. Chain on remixapi_MeshInfo or remixapi_MaterialInfo: the asset
key mods, captures and caches use for this asset instead of the default (the mesh hash / the material's runtime
content hash), and aliases, the keys older host versions produced, so mods made against them keep matching.
Replacements are looked up by key, then by each alias in order, then by the default. 0 is never a key.
assetName is optional (logs, captures). A runtime that predates the struct ignores it.
Chained on remixapi_LightInfo (CreateLight, CreateLightBatched, UpdateLightDefinition), it is the key of the
light's light_<key> replacement, looked up before the light's hash. The bridge does not forward it on lights.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint64_t` | `key` |  |
| `const uint64_t*` | `aliases_values` |  |
| `uint32_t` | `aliases_count` |  |
| `const char*` | `assetName` |  |

### `remixapi_CameraInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_CameraType` | `type` |  |
| `float` | `view[4][4]` |  |
| `float` | `projection[4][4]` |  |

### `remixapi_CameraMediumInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_MaterialHandle` | `medium` |  |

### `remixapi_InstanceInfoBoneTransformsEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `const remixapi_Transform*` | `boneTransforms_values` |  |
| `uint32_t` | `boneTransforms_count` |  |

### `remixapi_InstanceInfoBlendEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Bool` | `alphaTestEnabled` |  |
| `uint8_t` | `alphaTestReferenceValue` |  |
| `uint32_t` | `alphaTestCompareOp` |  |
| `remixapi_Bool` | `alphaBlendEnabled` |  |
| `uint32_t` | `srcColorBlendFactor` |  |
| `uint32_t` | `dstColorBlendFactor` |  |
| `uint32_t` | `colorBlendOp` |  |
| `uint32_t` | `textureColorArg1Source` |  |
| `uint32_t` | `textureColorArg2Source` |  |
| `uint32_t` | `textureColorOperation` |  |
| `uint32_t` | `textureAlphaArg1Source` |  |
| `uint32_t` | `textureAlphaArg2Source` |  |
| `uint32_t` | `textureAlphaOperation` |  |
| `uint32_t` | `tFactor` |  |
| `remixapi_Bool` | `isTextureFactorBlend` |  |
| `uint32_t` | `srcAlphaBlendFactor` |  |
| `uint32_t` | `dstAlphaBlendFactor` |  |
| `uint32_t` | `alphaBlendOp` |  |
| `uint32_t` | `writeMask` |  |
| `remixapi_Bool` | `isVertexColorBakedLighting` |  |

### `remixapi_InstanceInfoObjectPickingEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint32_t` | `objectPickingValue` | A value to write for 'RequestObjectPicking' |

### `remixapi_AnimatedFloat1D`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `float*` | `pData` |  |
| `uint32_t` | `numberElements` |  |

### `remixapi_AnimatedFloat2D`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_Float2D*` | `pData` |  |
| `uint32_t` | `numberElements` |  |

### `remixapi_AnimatedFloat3D`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_Float3D*` | `pData` |  |
| `uint32_t` | `numberElements` |  |

### `remixapi_AnimatedFloat4D`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_Float4D*` | `pData` |  |
| `uint32_t` | `numberElements` |  |

### `remixapi_InstanceInfoParticleSystemEXT`

New particle system struct with animated curve support

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint32_t` | `maxNumParticles` |  |
| `remixapi_Bool` | `useTurbulence` |  |
| `remixapi_Bool` | `alignParticlesToVelocity` |  |
| `remixapi_Bool` | `useSpawnTexcoords` |  |
| `remixapi_Bool` | `enableCollisionDetection` |  |
| `remixapi_Bool` | `enableMotionTrail` |  |
| `remixapi_Bool` | `hideEmitter` |  |
| `remixapi_Bool` | `restrictVelocityX` |  |
| `remixapi_Bool` | `restrictVelocityY` |  |
| `remixapi_Bool` | `restrictVelocityZ` |  |
| `remixapi_AnimatedFloat4D` | `minColor` |  |
| `remixapi_AnimatedFloat4D` | `maxColor` |  |
| `remixapi_AnimatedFloat1D` | `minRotationSpeed` |  |
| `remixapi_AnimatedFloat1D` | `maxRotationSpeed` |  |
| `remixapi_AnimatedFloat2D` | `minSize` |  |
| `remixapi_AnimatedFloat2D` | `maxSize` |  |
| `remixapi_AnimatedFloat3D` | `maxVelocity` |  |
| `remixapi_Float3D` | `attractorPosition` |  |
| `float` | `minTimeToLive` |  |
| `float` | `maxTimeToLive` |  |
| `float` | `initialVelocityFromNormal` |  |
| `float` | `initialVelocityConeAngleDegrees` |  |
| `float` | `dragCoefficient` |  |
| `float` | `initialRotationDeviationDegrees` |  |
| `float` | `gravityForce` |  |
| `float` | `turbulenceFrequency` |  |
| `float` | `turbulenceForce` |  |
| `float` | `spawnRatePerSecond` |  |
| `float` | `collisionThickness` |  |
| `float` | `collisionRestitution` |  |
| `float` | `motionTrailMultiplier` |  |
| `float` | `initialVelocityFromMotion` |  |
| `float` | `spawnBurstDuration` |  |
| `float` | `attractorRadius` |  |
| `float` | `attractorForce` |  |
| `uint8_t` | `billboardType` |  |
| `uint8_t` | `spriteSheetMode` |  |
| `uint8_t` | `collisionMode` |  |
| `uint8_t` | `randomFlipAxis` |  |

### `remixapi_InstanceInfoGpuInstancingEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `const remixapi_Transform*` | `instanceTransforms_values` |  |
| `uint32_t` | `instanceTransforms_count` |  |

### `remixapi_InstanceInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_InstanceCategoryFlags` | `categoryFlags` |  |
| `remixapi_MeshHandle` | `mesh` |  |
| `remixapi_Transform` | `transform` |  |
| `remixapi_Bool` | `doubleSided` |  |

### `remixapi_LightInfoLightShaping`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_Float3D` | `direction` | The direction the Light Shaping is pointing in. Must be normalized. |
| `float` | `coneAngleDegrees` |  |
| `float` | `coneSoftness` |  |
| `float` | `focusExponent` |  |

### `remixapi_LightInfoSphereEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Float3D` | `position` |  |
| `float` | `radius` |  |
| `remixapi_Bool` | `shaping_hasvalue` |  |
| `remixapi_LightInfoLightShaping` | `shaping_value` |  |
| `float` | `volumetricRadianceScale` |  |

### `remixapi_LightInfoGoboEXT`

Chain on the remixapi_LightInfo of a sphere light (remixapi_LightInfoSphereEXT) to project a texture (a gobo) from
the light along its shaping direction, as the USD gobo attributes of documentation/LightGobos.md do. The light
needs shaping, or the gobo is ignored. Other fields left zero keep the default of their USD attribute.
A flat struct (docs/api-vnext-design.md, section 3.5). CreateLight and UpdateLightDefinition read it; the 32-bit
bridge does not carry it yet.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 48 for revision 1 |
| `uint32_t` | `revision` | 1 |
| `uint64_t` | `textureHash` | The hash of a texture created with CreateTexture or imported, as the material "0x<hash>" paths name it. The light renders without its gobo until a texture with this hash exists and is resident. |
| `remixapi_Float3D` | `up` | The direction the top of the image faces, across the shaping direction. Zero uses the world up axis. |
| `float` | `fovDegrees` | The full angle the longer side of the image spans, in degrees. Zero uses twice the shaping cone angle. |
| `float` | `rotationDegrees` | Turns the image around the shaping direction, counterclockwise as seen from the light, in degrees. |
| `uint32_t` | `wrapMode` | REMIXAPI_LIGHT_GOBO_WRAP_*. |
| `remixapi_Bool` | `invert` | Projects the inverse of the image. |
| `remixapi_Bool` | `useAlpha` | Takes the image from the texture's alpha channel instead of its color. |

### `remixapi_LightInfoIndirectEXT`

Chain on the remixapi_LightInfo of any analytical light (sphere, rect, disk, cylinder, distant or USD) to scale the
light that it adds at the secondary vertices of a path, the light that has bounced off at least one surface.
The surfaces the camera sees directly, and those it sees in mirror-like reflections and through clear glass (primary
surface replacement), keep the light's full direct light. Surfaces seen in other reflections, such as a rough floor's,
get the scaled light. 0 gives a light that adds no bounce light, 1 is the light's normal bounce light. A light without the struct uses 1. Dome lights ignore it.
Read by a runtime whose QueryStructSupport(REMIXAPI_FUNCTION_CREATE_LIGHT, ...) reports revision 1 or later;
other runtimes ignore it. CreateLight, CreateLightBatched and UpdateLightDefinition read it; the 32-bit bridge does
not carry it yet. A flat struct (docs/api-vnext-design.md, section 3.5). Added in 1.19.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 16 for revision 1 |
| `uint32_t` | `revision` | 1 |
| `float` | `indirectRadianceScale` | The factor on the light's bounce light, from 0 to 65504. Negative or non-finite values fail the call. |
| `uint32_t` | `reserved` | 0 |

### `remixapi_LightInfoRectEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Float3D` | `position` |  |
| `remixapi_Float3D` | `xAxis` | The X axis of the Rect Light. Must be normalized and orthogonal to the Y and direction axes. |
| `float` | `xSize` |  |
| `remixapi_Float3D` | `yAxis` | The Y axis of the Rect Light. Must be normalized and orthogonal to the X and direction axes. |
| `float` | `ySize` |  |
| `remixapi_Float3D` | `direction` | The direction the Rect Light is pointing in, should match the Shaping direction if present. Must be normalized and orthogonal to the X and Y axes. |
| `remixapi_Bool` | `shaping_hasvalue` |  |
| `remixapi_LightInfoLightShaping` | `shaping_value` |  |
| `float` | `volumetricRadianceScale` |  |

### `remixapi_LightInfoDiskEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Float3D` | `position` |  |
| `remixapi_Float3D` | `xAxis` | The X axis of the Disk Light. Must be normalized and orthogonal to the Y and direction axes. |
| `float` | `xRadius` |  |
| `remixapi_Float3D` | `yAxis` | The Y axis of the Disk Light. Must be normalized and orthogonal to the X and direction axes. |
| `float` | `yRadius` |  |
| `remixapi_Float3D` | `direction` | The direction the Disk Light is pointing in, should match the Shaping direction if present Must be normalized and orthogonal to the X and Y axes. |
| `remixapi_Bool` | `shaping_hasvalue` |  |
| `remixapi_LightInfoLightShaping` | `shaping_value` |  |
| `float` | `volumetricRadianceScale` |  |

### `remixapi_LightInfoCylinderEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Float3D` | `position` |  |
| `float` | `radius` |  |
| `remixapi_Float3D` | `axis` | The "center" axis of the Cylinder Light. Must be normalized. |
| `float` | `axisLength` |  |
| `float` | `volumetricRadianceScale` |  |

### `remixapi_LightInfoDistantEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Float3D` | `direction` | The direction the Distant Light is pointing in. Must be normalized. |
| `float` | `angularDiameterDegrees` |  |
| `float` | `volumetricRadianceScale` |  |

### `remixapi_LightInfoDomeEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Transform` | `transform` |  |
| `remixapi_Path` | `colorTexture` |  |

### `remixapi_LightInfoUSDEXT`

Attachable to remixapi_LightInfo.
If attached, 'remixapi_LightInfo::radiance' is ignored.
Any other attached 'remixapi_LightInfo*EXT' are ignored.
Most fields correspond to a usd token. Set to null, if no value.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_StructType` | `lightType` |  |
| `remixapi_Transform` | `transform` |  |
| `const float*` | `pRadius` | "radius" |
| `const float*` | `pWidth` | "width" |
| `const float*` | `pHeight` | "height" |
| `const float*` | `pLength` | "length" |
| `const float*` | `pAngleRadians` | "angle" |
| `const remixapi_Bool*` | `pEnableColorTemp` | "enableColorTemperature" |
| `const remixapi_Float3D*` | `pColor` | "color" |
| `const float*` | `pColorTemp` | "colorTemperature" |
| `const float*` | `pExposure` | "exposure" |
| `const float*` | `pIntensity` | "intensity" |
| `const float*` | `pConeAngleRadians` | "shaping:cone:angle" |
| `const float*` | `pConeSoftness` | "shaping:cone:softness" |
| `const float*` | `pFocus` | "shaping:focus" |
| `const float*` | `pVolumetricRadianceScale` | "volumetric_radiance_scale" |

### `remixapi_LightInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint64_t` | `hash` |  |
| `remixapi_Float3D` | `radiance` |  |
| `remixapi_Bool` | `isDynamic` |  |
| `remixapi_Bool` | `ignoreViewModel` |  |

### `remixapi_PresentInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_HWND` | `hwndOverride` | Can be NULL |

### `remixapi_TextureInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint64_t` | `hash` | Unique identifier for this texture |
| `uint32_t` | `width` |  |
| `uint32_t` | `height` |  |
| `uint32_t` | `depth` | Set to 1 for 2D textures |
| `uint32_t` | `mipLevels` | Set to 1 for no mipmaps |
| `remixapi_Format` | `format` |  |
| `const void*` | `data` | Pointer to pixel data (all mips sequential) |
| `uint64_t` | `dataSize` | Total size in bytes |

### `remixapi_TextureInfoHostImportEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint32_t` | `encoding` |  |
| `uint32_t` | `vkFormat` |  |
| `uint32_t` | `flags` |  |

### `remixapi_HostSettingInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint32_t` | `structSize` | sizeof(remixapi_HostSettingInfo) |
| `const char*` | `key` | stable unique id (required) |
| `const char*` | `label` | NULL = key |
| `const char*` | `section` | group header; NULL = "General" |
| `const char*` | `tooltip` | optional |
| `remixapi_HostSettingType` | `type` |  |
| `uint32_t` | `flags` | REMIXAPI_HOST_SETTING_FLAG_* |
| `double` | `minValue` | INT/FLOAT range; min >= max = unbounded |
| `double` | `maxValue` |  |
| `double` | `step` | drag speed; 0 = derived from the range |
| `double` | `defaultValue` | target of the reset button |
| `double` | `currentValue` | the host's live value |
| `const char* const*` | `enumLabels` | ENUM: labels of values 0..enumCount-1 |
| `uint32_t` | `enumCount` |  |

### `remixapi_ColorGradeEXT`

Color grading: the grade the tone mapper applies to the linear scene color before the tone curve.
Optional named exports; the versioned Interface table is unchanged. Probe with
GetProcAddress(dll, "remixapi_SetColorGradePreset") and so on. See docs/RemixApi.md, "Color grading".

The grade runs in this order, and the default values below are the neutral grade, which changes nothing:
color = matrix * color                                      matrix: row-major 3x3, identity
color = balance * color (per channel)                       balance: 1, 1, 1
color = lerp(luminance(color), color, saturation)           saturation: 1 (BT.709 luminance)
color = 0.18 * (max(color, 0) / 0.18) ^ contrast            contrast: 1
The anchor and the shoulder shape the tone curve after the grade, per channel:
color <= anchor: unchanged                                  anchor: 0.18
above: anchor + range * t / (1 + t * exp(-shoulder / t^2))  shoulder: 0.01
with range = peak - anchor and t = (color - anchor) / range, so the curve rolls off towards the peak.
A larger shoulder keeps the curve straight further above the anchor and bends it later and harder.
Values are clamped: matrix entries to -4..4, balance to 0..4, saturation to 0..4, contrast to 0.1..4, anchor to
0.01..0.5 and shoulder to 0.001..1. In these ranges the curve rises monotonically and stays below the peak.
An anchor or shoulder of exactly 0 takes its default, so a zero-initialized struct gets the standard curve.

Presets are files in rtx.tonemap.gradePresetDirectory (default rtx-remix/colorgrade in the game folder), one
<name>.conf per preset, plus the built-in presets "None", "Warm Amber" and "Olive Green", which cannot be
overwritten. Preset names are matched exactly.

A call that sets a new grade blends to it from the grade on screen over blendSeconds (0 = at once), also when a
blend is still running. The grade an API call sets stays until the next call, or until the player or rtx.conf
picks another preset (rtx.tonemap.gradePreset). Any thread may call these; they take effect at the next frame.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `version` | REMIXAPI_COLOR_GRADE_VERSION |
| `float` | `matrix[9]` | row-major: matrix[3 * row + column] |
| `float` | `balance[3]` | per-channel gain on red, green and blue |
| `float` | `saturation` |  |
| `float` | `contrast` |  |
| `float` | `anchor` | where the tone curve's shoulder starts |
| `float` | `shoulder` | how late and hard the shoulder bends |

### `remixapi_TextureUpdateRect`

Partial texture updates. An optional named export; the versioned Interface table is unchanged.
See docs/RemixApi.md, "UpdateTexture".

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint32_t` | `x` | Position and size at mip 0. |
| `uint32_t` | `y` |  |
| `uint32_t` | `width` |  |
| `uint32_t` | `height` |  |
| `uint32_t` | `rowPitch` | Bytes between the starts of rows. 0 means tightly packed. |
| `const void*` | `pixels` | In the texture's own format. |

### `remixapi_TextureUpdateInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_TextureHandle` | `texture` |  |
| `const remixapi_TextureUpdateRect*` | `rects_values` |  |
| `uint32_t` | `rects_count` |  |

### `remixapi_ConfigLayerValue`

Config layers: a sparse .conf loaded as an option layer that the host fades. Optional named exports; the versioned
Interface table is unchanged. See docs/RemixApi.md, "Config layers (named exports)".
These are for authored looks such as weather or interiors, not for values computed per frame.
One option of an in-memory layer, written as in a .conf file.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `const char*` | `key` |  |
| `const char*` | `value` |  |

### `remixapi_ConfigLayerInfoEXT`

A layer comes from either confPath, or values with layerName. Set the other source to null and 0.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_Path` | `confPath` |  |
| `const remixapi_ConfigLayerValue*` | `values_values` | Copied during the call. Such a layer is never written to a file. |
| `uint32_t` | `values_count` |  |
| `const char*` | `layerName` | Shown in the developer menu's Option Layers view. Not empty, at most 128 characters, and without a path separator or a .conf ending. |
| `uint32_t` | `priority` | Higher values are blended over lower ones. Clamped to 100..10000000, which ranks the layer above rtx.conf and below user settings and quality presets. |
| `float` | `initialStrength` | Clamped to 0..1. Floats blend by strength, and other types apply once strength reaches threshold. |
| `float` | `initialThreshold` |  |

### `remixapi_ConfigLayerBlend`

One handle's blend. Strength and threshold are clamped to 0..1.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint64_t` | `handle` |  |
| `float` | `strength` |  |
| `float` | `threshold` |  |

### `remixapi_ExternalFrameEXT`

External frame: the presented image, shared with another Vulkan device or process without a CPU readback.
An optional named export; the versioned Interface table is unchanged. Probe with
GetProcAddress(dll, "remixapi_ConfigureExternalFrame"). See docs/RemixApi.md, "External frame".

Call it after Startup, on the thread that calls Present. On success, every Present copies the frame (after
tone mapping and upscaling, without the developer menu) into the shared image, releases the image to
VK_QUEUE_FAMILY_EXTERNAL in VK_IMAGE_LAYOUT_GENERAL and signals readySemaphore. The copy after the first one waits
on releasedSemaphore on the GPU, so the consumer must answer every ready with a released. When Present returns,
the submission that signals readySemaphore is in the Vulkan queue, so the consumer can wait on it at once.

The image is 2D, R8G8B8A8_UNORM, one mip and one layer, optimal tiling, exclusive sharing, no create flags, usage
TRANSFER_SRC | TRANSFER_DST | SAMPLED, in a dedicated allocation. Its values are the presented, display-encoded
values. The three handles are new NT handles (OPAQUE_WIN32) owned by the caller. The semaphores are binary.

frame == NULL stops the export. Calling it again replaces the image and the semaphores, for example after the
window was resized. The consumer keeps whatever it imported from the old set.
Returns REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE when the device cannot export memory or semaphores, or when the
output cannot be expressed as R8G8B8A8_UNORM.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_EXTERNAL_FRAME_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `version` | in: 1 |
| `uint32_t` | `width` | out: the back buffer width |
| `uint32_t` | `height` | out: the back buffer height |
| `uint32_t` | `format` | out: VkFormat, VK_FORMAT_R8G8B8A8_UNORM |
| `uint32_t` | `memoryTypeIndex` | out |
| `uint64_t` | `allocationSize` | out |
| `uint8_t` | `deviceUUID[16]` | out: VkPhysicalDeviceIDProperties::deviceUUID |
| `void*` | `memoryHandle` | out: NT handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT |
| `void*` | `readySemaphore` | out: NT handle, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT |
| `void*` | `releasedSemaphore` | out: NT handle, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT |

### `remixapi_InitializeLibraryInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `uint64_t` | `version` |  |

### `remixapi_VramStats`

Per-category VRAM usage snapshot aggregated across all device-local heaps.
Sizes are in bytes. poolRetainedBytes == totalAllocatedBytes - totalUsedBytes
and represents memory owned by the DXVK allocator's empty-chunk pool that
has not been returned to the driver -- the number that RequestVramCompaction
moves. Category breakdown mirrors DxvkMemoryStats::Category and covers only
RTX-owned suballocations; app-owned buffers/textures (D3D9 app traffic) are
not included.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint64_t` | `totalAllocatedBytes` |  |
| `uint64_t` | `totalUsedBytes` |  |
| `uint64_t` | `poolRetainedBytes` |  |
| `uint64_t` | `usedReplacementGeometryBytes` |  |
| `uint64_t` | `usedBufferBytes` |  |
| `uint64_t` | `usedAccelerationStructureBytes` |  |
| `uint64_t` | `usedOpacityMicromapBytes` |  |
| `uint64_t` | `usedMaterialTextureBytes` |  |
| `uint64_t` | `usedRenderTargetBytes` |  |
| `uint64_t` | `driverAllocatedBytes` | Driver-reported allocation on device-local heaps. Sourced from VK_EXT_memory_budget (adapter->getMemoryHeapInfo -> memoryAllocated). This is the Task-Manager / nvidia-smi view of the process's Vulkan footprint. totalAllocatedBytes only counts DXVK's own allocator path, so (driverAllocatedBytes - totalAllocatedBytes) is the non-DXVK overhead: DLSS/NGX internal buffers, raytracing pipeline driver state, bindless descriptor pools, NRC CUDA, pipeline caches, etc. |
| `uint64_t` | `driverBudgetBytes` |  |
| `uint32_t` | `forkTextureCacheCount` | Size of the runtime RtxTextureManager's SparseUniqueCache. Grows with both D3D9-native and plugin-created textures tracked by Remix. If this climbs while plugin's own texture count is stable, the growth is in runtime streaming/native textures, not plugin uploads. |

### `remixapi_IgnoredStruct`

One (function, sType) pair that was skipped, with how often.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint32_t` | `function` | REMIXAPI_FUNCTION_* |
| `remixapi_StructType` | `sType` |  |
| `uint32_t` | `count` |  |
| `uint32_t` | `droppedByBridge` | 1 when the bridge client dropped the struct, 0 when the runtime skipped it. |

### `remixapi_BufferRange`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_BufferId` | `buffer` |  |
| `uint64_t` | `offset` | bytes from the start of the buffer |
| `uint64_t` | `size` | bytes, or 0 for the rest of the buffer |

### `remixapi_VertexAttribute`

One attribute of a vertex. The value is decoded with Vulkan's format rules (UNORM to 0..1, SNORM to -1..1),
then becomes decoded * scale + bias per component. For example, a UNORM normal takes scale 2 and bias -1.
Positions and normals keep three components, texture coordinates two. Colors take no scale or bias.
Since 1.3, blend weights and blend indices skin the mesh (docs/RemixApi.md, "Skinned meshes from buffers"). They
take no scale or bias. A vertex has as many bones as weights, up to 4. The last weight is always taken as 1 minus
the sum of the others, so the weights must sum to 1. Blend indices are integer formats, and an index past 255
becomes bone 0.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint32_t` | `semantic` | remixapi_VertexSemantic |
| `uint32_t` | `stream` | index into remixapi_MeshDescInfo::streams_values |
| `uint32_t` | `offset` | bytes from the start of the vertex in that stream, a multiple of 4 |
| `uint32_t` | `format` | VkFormat value, e.g. 97 = R16G16B16A16_SFLOAT, 37 = R8G8B8A8_UNORM |
| `uint32_t` | `decode` | REMIXAPI_VERTEX_DECODE_* |
| `uint32_t` | `_reserved` | must be 0 |
| `float` | `scale[4]` | an all-zero scale means 1 |
| `float` | `bias[4]` |  |

### `remixapi_VertexStream`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_BufferRange` | `range` |  |
| `uint32_t` | `stride` | bytes, a nonzero multiple of 4 |
| `uint32_t` | `_reserved` | must be 0 |

### `remixapi_IndexDesc`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_BufferRange` | `range` | buffer 0 means no index buffer |
| `uint32_t` | `indexType` | VkIndexType: 0 = UINT16, 1 = UINT32 |
| `uint32_t` | `topology` | VkPrimitiveTopology: 3 = TRIANGLE_LIST, the only value accepted in 1.2 |

### `remixapi_SubmeshDesc`

One surface: a range of the shared indices with its own material.
Index i names vertex i + baseVertex, which must lie in [firstVertex, firstVertex + vertexCount).
A triangle with an index outside that range collapses. Without an index buffer, the submesh is the triangle list
of its vertex range, and firstIndex, indexCount and baseVertex must be 0.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint32_t` | `firstIndex` |  |
| `uint32_t` | `indexCount` | a multiple of 3 |
| `int32_t` | `baseVertex` | 0 or more, and at most firstVertex |
| `uint32_t` | `firstVertex` |  |
| `uint32_t` | `vertexCount` |  |
| `uint32_t` | `flags` | reserved, must be 0 |
| `uint64_t` | `material` | a remixapi_MaterialHandle value, 0 = none |
| `remixapi_Float3D` | `boundsMin` | object space |
| `remixapi_Float3D` | `boundsMax` |  |

### `remixapi_MeshDescInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO |
| `void*` | `pNext` | remixapi_AssetKeyEXT |
| `uint32_t` | `flags` | REMIXAPI_MESH_FLAG_*, REMIXAPI_VNEXT_FLAG_STRICT_CHAIN |
| `uint32_t` | `_reserved` | must be 0 |
| `uint64_t` | `hash` | the handle value, as remixapi_MeshInfo::hash |
| `const remixapi_VertexStream*` | `streams_values` |  |
| `uint32_t` | `streams_count` |  |
| `const remixapi_VertexAttribute*` | `attributes_values` |  |
| `uint32_t` | `attributes_count` |  |
| `remixapi_IndexDesc` | `indices` |  |
| `const remixapi_SubmeshDesc*` | `submeshes_values` |  |
| `uint32_t` | `submeshes_count` |  |

### `remixapi_MeshUpdateInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO |
| `void*` | `pNext` |  |
| `uint32_t` | `flags` | REMIXAPI_VNEXT_FLAG_STRICT_CHAIN, other bits reserved |
| `uint32_t` | `submesh` | the submesh to update, or ~0u for all of them |
| `uint32_t` | `firstVertex` | in the numbering of remixapi_SubmeshDesc::firstVertex |
| `uint32_t` | `vertexCount` | 0 means each updated submesh's whole vertex range |

### `remixapi_InstanceInfoBonePaletteEXT`

Chain on remixapi_InstanceInfo (DrawInstance and the retained instance calls) instead of
remixapi_InstanceInfoBoneTransformsEXT: the bones in the engine's own layout. Bone i is at data + i * stride.
The runtime converts them while it copies them, on the calling thread. When both are chained, this one is used.
Through the bridge, it is forwarded for callers that pass 1.5 or later, with the bones' bytes. Added in 1.3.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT |
| `void*` | `pNext` |  |
| `const void*` | `data` |  |
| `uint32_t` | `boneCount` | at most REMIXAPI_INSTANCE_INFO_MAX_BONES_COUNT; more are dropped and counted |
| `uint32_t` | `stride` | bytes, a multiple of 4 and at least the size of one matrix |
| `uint32_t` | `layout` | REMIXAPI_MATRIX_LAYOUT_* |
| `uint32_t` | `firstBone` | the lowest bone index the vertices use, or 0 |

### `remixapi_SceneConventionsInfo`

How the host's v-next data is laid out. A zero-initialized struct declares what the runtime assumes without it.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO |
| `void*` | `pNext` |  |
| `uint32_t` | `flags` | REMIXAPI_SCENE_CONVENTIONS_FLAG_*, REMIXAPI_VNEXT_FLAG_STRICT_CHAIN |
| `uint32_t` | `matrixLayout` | REMIXAPI_MATRIX_LAYOUT_* of the transforms of the v-next instance calls |
| `uint32_t` | `uvOrigin` | REMIXAPI_UV_ORIGIN_* |
| `remixapi_Bool` | `zUp` | CONVERT_WORLD: the Z axis points up, otherwise the Y axis does |
| `remixapi_Bool` | `leftHanded` | CONVERT_WORLD: the world is left-handed, otherwise right-handed |
| `float` | `unitsPerMeter` | CONVERT_WORLD: world units in one meter, or 0 to keep the runtime's |

### `remixapi_ObjectIdentityEXT`

Chain on remixapi_InstanceDescInfo: the engine object the instance draws. engineObject is the engine's own stable
id (an object pointer, a form id, a resource id), and generation changes when the engine reuses that id for other
content. A flat struct (docs/api-vnext-design.md, section 3.5): bodySize counts the bytes from bodySize to the end.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 24 for revision 1 |
| `uint32_t` | `revision` | 1 |
| `uint64_t` | `engineObject` |  |
| `uint32_t` | `generation` |  |
| `uint32_t` | `flags` | REMIXAPI_OBJECT_IDENTITY_FLAG_* |

### `remixapi_InstanceStreamEXT`

Chain on remixapi_InstanceDescInfo: count copies of the instance, one per element of a buffer range, each placed
relative to the instance's transform, as remixapi_InstanceInfoGpuInstancingEXT places them. Not together with that
struct. The runtime reads the elements on the calling thread during DescribeInstances, and again at
UpdateInstances with REMIXAPI_INSTANCE_UPDATE_STREAM: from a CreateBufferFromData buffer, or from the memory of a
CreateHostBuffer buffer as the host last wrote it, whether or not BufferWritten was called for it.
A D3D11 buffer returns REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT, since the runtime cannot read it on the CPU.
A flat struct (docs/api-vnext-design.md, section 3.5).

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 64 for revision 1 |
| `uint32_t` | `revision` | 1 |
| `remixapi_BufferRange` | `range` |  |
| `uint32_t` | `stride` | bytes between copies, a nonzero multiple of 4 |
| `uint32_t` | `count` | copies, 1 to REMIXAPI_INSTANCE_STREAM_MAX_COUNT |
| `uint32_t` | `layout` | REMIXAPI_INSTANCE_STREAM_LAYOUT_* |
| `uint32_t` | `matrixOffset` | MATRIX: bytes from the start of an element, a multiple of 4 |
| `uint32_t` | `positionOffset` | POS_ROT_SCALE, a multiple of 4 |
| `uint32_t` | `rotationOffset` | POS_ROT_SCALE, a multiple of 4 or REMIXAPI_INSTANCE_STREAM_NO_FIELD |
| `uint32_t` | `scaleOffset` | POS_ROT_SCALE, a multiple of 4 or REMIXAPI_INSTANCE_STREAM_NO_FIELD |
| `uint32_t` | `_reserved` | must be 0 |

### `remixapi_InstanceTintEXT`

Chain on remixapi_InstanceDescInfo or remixapi_InstanceInfo: a tint of the instance, which multiplies its albedo and
emissive color by tint[0..2] and its opacity by tint[3], in the gamma space of the albedo texture, as a D3D9 texture
factor does. Components are clamped to [0, 1] and kept at 8 bits. (1, 1, 1, 1) is no tint. It replaces the texture
factor of a remixapi_InstanceInfoBlendEXT. The opacity is tinted only while the alpha stage of the instance reads
the texture alone, so a material whose vertex color multiplies the opacity keeps the vertex alpha instead.
REMIXAPI_INSTANCE_UPDATE_TINT changes it in place. A flat struct (docs/api-vnext-design.md, section 3.5).
Added in 1.6. Through the bridge on DrawInstance for callers of 1.6 or later.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 24 for revision 1 |
| `uint32_t` | `revision` | 1 |
| `float` | `tint[4]` |  |

### `remixapi_InstanceInfoWindEXT`

Chained on remixapi_InstanceInfo (DrawInstance): the runtime moves the mesh's vertices with a wind model on the
GPU in each frame the instance is drawn, and refits the instance's own BLAS. The positions the mesh was made with
are the rest pose; normals are not changed. The caller computes the frame's phases, so the struct holds the whole
state of one frame. While amplitude is above 0 the instance has geometry of its own, as the instances of a
REMIXAPI_MESH_FLAG_DEFORMING mesh have. Read while rtx.windDeform.enable is on, by a runtime whose
QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE, ...) reports revision 1 or later; other runtimes ignore it.
Only DrawInstance reads it: retained instances and DescribeInstances keep no per-frame state and skip it. A flat
struct (docs/api-vnext-design.md, section 3.5). Added in 1.15. Through the bridge on DrawInstance for callers of
1.6 or later.

REMIXAPI_WIND_MODEL_FO4_TREE, per vertex (p the rest position, n its normal, w = saturate(color.a), a = amplitude,
M the linear part of the instance's object-to-world transform):
L  = (sin(leafPhase + dot(normalize(n), 1) * 3) * ampHalf + ampMin) * leafScale * w * a
d  = M * (p + normalize(n) * L)
h  = (d.x + d.y + d.z) * invHeight
s  = sin(bendPhase - 1.5 * h)
B  = h * ((sin(pi s) * 0.3 + sin(2 pi s) + 2) * ampHalf + ampMin) / 3 * w * a
p' = M^-1 * (normalize(d + direction * B) * length(d))

REMIXAPI_WIND_MODEL_FO4_GRASS (revision 2, body 104 bytes), per placement of the draw's GPU instancing, with F the
placement's object-to-world transform (instance transform times the draw's), t its translation (the placement's
render position), o the render origin (__mcrtx.world_origin while rtx.worldOrigin.enable is on, else the origin
of the last DrawRetainedInstances, else 0; t + o is the absolute position), and (c, g) = weight:
ph  = (time - ((t.x + t.y + o.x + o.y) * gameScale / 128 - phaseOffset)) * speed
f   = (sin(pi sin ph) + sin(2 pi sin ph)) * 0.3 + cos(pi cos ph) * 0.2 + 1
amp = f * ampHalf + ampMin
F'  = F + direction * amp * (g, c)^T   (a vertex at p moves by direction * amp * (c + g.p))
The previous transform uses timePrev. amplitude, leafPhase, bendPhase, invHeight and leafScale are not read.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 64 for revision 1, 104 for revision 2 |
| `uint32_t` | `revision` | 1 or 2 |
| `uint32_t` | `model` | REMIXAPI_WIND_MODEL_* |
| `uint32_t` | `flags` | reserved, 0 |
| `float` | `amplitude` | [0, 1], a fade; 0 = the rest pose, and the instance shares its mesh's geometry |
| `float` | `leafPhase` | radians |
| `float` | `bendPhase` | radians |
| `float` | `ampMin` | the game's amplitude minimum |
| `float` | `ampHalf` | half the game's amplitude range |
| `float` | `invHeight` | 1 / the model's height scale |
| `float` | `leafScale` | the leaf flutter's length scale |
| `float` | `direction[3]` | unit wind direction in world space |
| `float` | `reserved[2]` | 0 |
| `float` | `time` | Revision 2 (REMIXAPI_WIND_MODEL_FO4_GRASS). ampMin and ampHalf above are in world units for this model. |
| `float` | `timePrev` | the timer of the previous frame; the same as time while the game is paused |
| `float` | `speed` | the game's wind speed (WindParams.z) |
| `float` | `weight[4]` | c, gx, gy, gz: the weight c + g.p of a vertex at p (mesh positions as sent); all 0 = none |
| `float` | `phaseOffset` | subtracted from the placements' absolute game-space (x + y) / 128 |
| `float` | `gameScale` | game units per render unit, for the phase |
| `float` | `reserved2` | 0 |

### `remixapi_InstanceInfoRayVisibilityEXT`

Chained on remixapi_InstanceInfo (DrawInstance): which rays see the instance. All zero, or no struct, = every ray
(no change). Read by a runtime whose QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE, ...) reports revision 1
or later; other runtimes ignore it, so a host that relies on it checks first. With
REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY a particle mesh made of quads (triangles (0, 1, 2) and
(0, 2, 3) of each four vertices, at most 65536 vertices, no zero-area quads) whose quads face the camera becomes
intersection billboards and builds no triangle BLAS (documentation/RasterParticles.md, "Particles in
reflections"). A flat struct (docs/api-vnext-design.md, section 3.5). Added in 1.17.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 16 for revision 1 |
| `uint32_t` | `revision` | 1 |
| `uint32_t` | `flags` | REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_* |
| `uint32_t` | `reserved` | 0 |

### `remixapi_InstanceDescInfo`

A retained instance keyed by an id the caller chooses.
transform holds 12 floats for the 3x4 layouts and 16 for the 4x4 ones (REMIXAPI_MATRIX_LAYOUT_*).
textureTransform maps TEXCOORD0 as u' = t[0] u + t[1] v + t[2], v' = t[3] u + t[4] v + t[5]. All zero means identity.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO |
| `void*` | `pNext` | remixapi_ObjectIdentityEXT, remixapi_InstanceStreamEXT, and |
| `uint64_t` | `id` | the remixapi_InstanceInfo extensions (QueryStructSupport) |
| `uint32_t` | `flags` | REMIXAPI_INSTANCE_DESC_FLAG_*, REMIXAPI_VNEXT_FLAG_STRICT_CHAIN |
| `remixapi_InstanceCategoryFlags` | `categoryFlags` |  |
| `remixapi_MeshHandle` | `mesh` |  |
| `float` | `transform[16]` | object to world, in the declared matrix layout |
| `float` | `textureTransform[6]` |  |
| `remixapi_Bool` | `doubleSided` |  |
| `uint32_t` | `_reserved` | must be 0 |

### `remixapi_InstanceUpdate`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint64_t` | `id` |  |
| `uint32_t` | `flags` | REMIXAPI_INSTANCE_UPDATE_* |
| `remixapi_Bool` | `visible` | VISIBILITY |
| `float` | `transform[16]` | TRANSFORM, as remixapi_InstanceDescInfo::transform |
| `uint64_t` | `material` | MATERIAL: a remixapi_MaterialHandle value, 0 = each submesh's own |
| `float` | `textureTransform[6]` | TEXTURE_TRANSFORM, as remixapi_InstanceDescInfo's |
| `float` | `tint[4]` | TINT, as remixapi_InstanceTintEXT's |
| `remixapi_InstanceCategoryFlags` | `categoryFlags` | CATEGORIES |
| `uint32_t` | `_reserved` | must be 0 |

### `remixapi_TextureSlot`

A texture and how a material input reads it. The texture is named by its hash, the value that CreateTexture,
ImportD3D11TextureEx and ImportD3D9TextureVNext register it under ("0x" and the hash in materials' paths), which
is also its handle's value on a 64-bit host. 0 leaves the material's own field for the input as it is.
Color slots (albedo, emissive) read R, G and B and apply scale and bias to each. Scalar slots (roughness, metallic,
alpha, height) read channel. The normal slot reads X from R, or from A with channel A (two-channel normal maps that
keep X in alpha), and Y from G.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint64_t` | `texture` | a texture's hash, 0 = the material's own field |
| `uint32_t` | `channel` | REMIXAPI_TEXTURE_CHANNEL_* |
| `uint32_t` | `flags` | REMIXAPI_TEXTURE_SLOT_FLAG_* |
| `float` | `scale` | value = sample * scale + bias. 0 means 1. Not read on the normal slot. |
| `float` | `bias` |  |
| `uint32_t` | `encoding` | the normal slot: REMIXAPI_TEXTURE_ENCODING_NONE (the texture's own) or _NORMAL_TANGENT_XY. |
| `uint32_t` | `texcoordSet` | Other slots: 0. |

### `remixapi_MaterialInfoMappingEXT`

Chain on remixapi_MaterialInfo, together with remixapi_MaterialInfoOpaqueEXT: how the material reads the engine's
own textures and parameters. A runtime without it uses the base fields, so the plugin fills those with a usable
fallback; QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...) says whether it is read.
A slot that the material reads as it is (an albedo with alpha in A and no scale, bias, palette or floor; a scalar
slot reading R with no scale, bias or flag; an emissive with no scale or bias; a normal reading X from R without
INVERT) uses the texture itself, compressed or not. Any other slot is made once, when the material is created, into
an RGBA8 texture on the GPU, from the textures as they are then. The textures must exist before the material.
Tints: albedoTint multiplies the albedo texture as remixapi_MaterialInfoOpaqueAlbedoTintEXT does, and with that
struct chained too the two multiply. All zero means (1, 1, 1).
albedoFloor: with a nonzero value, the albedo is max(albedo * albedoTint, albedoFloor) per channel, in gamma space.
paletteTexture: a nonzero hash makes the albedo palette(u = luminance(albedo), v = paletteRow); its alpha stays.
The alpha slot (its texture, or with alphaSource ALBEDO_ALPHA or ALBEDO_LUMINANCE its channel-less scale, bias and
INVERT) gives the opacity. Alpha test and blending stay remixapi_MaterialInfoOpaqueEXT's.
The vertex color applies to an instance whose texture stage state is the default (no InstanceInfoBlendEXT that
changes it), as a D3D9 stage that modulates the texture by the diffuse color does.
Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a mapping it cannot read, or without
remixapi_MaterialInfoOpaqueEXT. A flat struct (docs/api-vnext-design.md, section 3.5).
Added in 1.6. Through the bridge for callers of 1.6 or later. Revision 2 (1.7) has the same body and adds
REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB. remixapi_MaterialInfoMappingAlbedoEXT says how the made albedo is made and named.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 272 for revisions 1 and 2 |
| `uint32_t` | `revision` | 1 or 2 |
| `remixapi_TextureSlot` | `albedo` |  |
| `remixapi_TextureSlot` | `normal` |  |
| `remixapi_TextureSlot` | `roughness` |  |
| `remixapi_TextureSlot` | `metallic` |  |
| `remixapi_TextureSlot` | `emissive` |  |
| `remixapi_TextureSlot` | `alpha` |  |
| `remixapi_TextureSlot` | `height` |  |
| `uint32_t` | `alphaSource` | REMIXAPI_ALPHA_SOURCE_* |
| `uint32_t` | `vertexColor` | REMIXAPI_VERTEX_COLOR_* |
| `float` | `albedoTint[3]` | gamma space; all zero means (1, 1, 1) |
| `float` | `albedoFloor` | 0 = off |
| `uint64_t` | `paletteTexture` | a texture's hash, 0 = off |
| `float` | `paletteRow` | 0 to 1 |
| `uint32_t` | `_reserved` | must be 0 |

### `remixapi_MaterialInfoMappingAlbedoEXT`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `bodySize` | 32 for revision 1, 40 for revision 2 |
| `uint32_t` | `revision` | 1 or 2 |
| `uint64_t` | `madeHash` | 0 = a hash derived from the material |
| `uint32_t` | `paletteInput` | REMIXAPI_PALETTE_INPUT_* |
| `uint32_t` | `paletteFlags` | REMIXAPI_PALETTE_FLAG_* |
| `float` | `paletteGamma` | 0 means 1 |
| `float` | `paletteShade` | 0 = off |
| `uint32_t` | `paletteBands` | revision 2: 0 or 1 = one row, at most REMIXAPI_MAX_PALETTE_BANDS |
| `float` | `paletteRowEnd` | revision 2: the row of the last band's far edge, 0 to 1 |

### `remixapi_DistortionVolume`

A screen distortion volume: a sphere that bends the view of what is behind it, as a game's refraction or
heat-haze shells do. The runtime hands the volumes to RemixFX effects (docs/RemixFx.md, "Distortion volumes");
it does not trace them and draws nothing for them by itself.
position: the sphere's center relative to the camera of this frame's SetupCamera, in world axes and units.
radius: in world units. strength: how far the effect bends the view; 0 bends nothing.
Added in 1.9.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_Float3D` | `position` |  |
| `float` | `radius` |  |
| `float` | `strength` |  |

### `remixapi_ParticleVertex`

One corner of a particle quad. 24 bytes.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `float` | `position[3]` | in the batch's space (remixapi_ParticleBatchInfo::transform), in world units |
| `float` | `texcoord[2]` |  |
| `uint32_t` | `color` | 0xAARRGGBB, as remixapi_HardcodedVertex::color; multiplies the texture |

### `remixapi_ParticleBatchInfo`

Particles a host has already simulated, drawn as textured quads over the rendered frame by the raster particle
pass (documentation/RasterParticles.md, "Host particle batches"). They are lit like Remix's traced particles (the
volumetric radiance cache, and the sky provider's light for skyLight), fogged by the sky provider, depth-tested
against the scene with a soft fade, and drawn after the upscaler and before tone mapping. They are not part of the
ray-traced scene: they cast no light or shadow and are not seen in reflections, refractions or indirect light.
A batch is drawn in the frame of the next Present, like a DrawInstance, and must be submitted again every frame.
Batches are drawn back to front by their mean depth, before the raster pass's own rain and snow.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_PARTICLE_BATCH_INFO |
| `void*` | `pNext` |  |
| `const remixapi_ParticleVertex*` | `vertices` | 4 per quad, around it in order: triangles (0, 1, 2) and (0, 2, 3) |
| `uint32_t` | `quadCount` |  |
| `uint32_t` | `blendMode` | REMIXAPI_PARTICLE_BLEND_* |
| `uint32_t` | `flags` | REMIXAPI_PARTICLE_BATCH_FLAG_* |
| `uint32_t` | `reserved0` | 0 |
| `uint64_t` | `texture` | a texture's hash (as the material texture slots take it); 0 = white |
| `float` | `transform[3][4]` | batch space to world, rows; all zero = identity |
| `float` | `emission[3]` | radiance added to the scene's light, in the scene's units; |
| `float` | `softDistance` | it is multiplied by the texture and the vertex color |
| `float` | `skyLight` | scene; 0 = a hard depth test |
| `uint32_t` | `reserved1` | as remixapi_MaterialInfoOpaqueSkyLitParticleEXT gives it, scaled by rtx.particles.skyAmbientScale |

### `remixapi_RetainedInstanceUpdate`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint64_t` | `handle` |  |
| `remixapi_Transform` | `transform` | absolute; valid with UPDATE_TRANSFORM |
| `uint32_t` | `flags` | REMIXAPI_RETAINED_UPDATE_* |
| `remixapi_Bool` | `visible` | valid with UPDATE_VISIBILITY |

### `remixapi_ScreenOverlayLayerD3D11`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `void*` | `texture2D` | ID3D11Texture2D* of the registered device |
| `uint32_t` | `flags` | REMIXAPI_SCREEN_OVERLAY_LAYER_* |
| `float` | `opacity` | 0..1 |
| `float` | `rect[4]` | destination x, y, width, height as output fractions; zero width or height = full output |

### `remixapi_InstanceInfoMaterialOverrideEXT`

Per-instance material override. Chain on remixapi_InstanceInfo (DrawInstance,
CreateRetainedInstance, UpdateRetainedInstance). Every surface of the mesh is
shaded with `material` instead of the material the mesh was created with, so
a host can create one mesh per unique geometry and draw it with different
materials. A null handle, or a handle that is not (or no longer) a live
material, keeps the mesh's own material.
With rtx.hostImport.shareGeometryAcrossMaterials on (default), instances of
one mesh that carry this struct share one geometry copy and one BLAS across
materials. Materials that alpha-test or blend (in the material or through
remixapi_InstanceInfoBlendEXT) keep a geometry copy per material, so opacity
micromaps stay per opacity texture. The option only changes sharing; the
override is always applied.
Check remixapi_GetInstanceMaterialOverrideVersion() (resolve by name) before
relying on it: a runtime that predates it ignores the struct and shades with
the mesh's own material.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` |  |
| `void*` | `pNext` |  |
| `remixapi_MaterialHandle` | `material` |  |

### `remixapi_InstanceInfoDecalOrderEXT`

Decal draw order. Chain on remixapi_InstanceInfo (DrawInstance,
CreateRetainedInstance(s), UpdateRetainedInstance) of an instance with a
DECAL_* category bit. Where decals overlap, they are composited from the
lowest sortOrder up, so a higher order lands on top. sortOrder is 0..255.
A larger value makes the call return INVALID_ARGUMENTS, with or without a
decal category. Without the struct a decal gets an order from the runtime:
retained instances by creation, DrawInstance by draw order within the frame,
both wrapping at 256. Instances without a decal category ignore it.
UpdateRetainedInstance replaces the whole description, so an update without
the struct returns the instance to a runtime order. The 32-bit bridge does
not forward it. A runtime that predates it ignores the struct.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `remixapi_StructType` | `sType` | REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT |
| `void*` | `pNext` |  |
| `uint32_t` | `sortOrder` | 0..255 |

### `remixapi_MemoryPressureInfo`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint32_t` | `structSize` | in: sizeof(remixapi_MemoryPressureInfo) |
| `uint32_t` | `level` | REMIXAPI_MEMORY_PRESSURE_* |
| `uint32_t` | `requestHostRelease` | 1 = please release far content now |
| `uint32_t` | `frame` | runtime frame of the sample |
| `uint64_t` | `usageBytes` | device-local usage, whole process, minus free space inside runtime chunks |
| `uint64_t` | `budgetBytes` | device-local budget |
| `uint64_t` | `bytesToRelease` | usage above the level-1 release point |

### `remixapi_MemoryContent`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint64_t` | `videoMemoryBytes` |  |
| `uint64_t` | `keptBytes` | part of videoMemoryBytes that nothing in the scene uses now |
| `uint64_t` | `displacedBytes` | lies in system memory now, because video memory was full |
| `uint64_t` | `movedBytes` | went to system memory for lack of room since the start |
| `uint64_t` | `refusedCount` | allocations left out for lack of room since the start |

### `remixapi_MemoryAmount`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint64_t` | `bytes` |  |
| `uint32_t` | `count` |  |
| `uint32_t` | `reserved` | 0 |

### `remixapi_MemoryReport`

| Type | Field | Notes |
| :-- | :-- | :-- |
| `uint32_t` | `structSize` | in: sizeof(remixapi_MemoryReport) |
| `uint32_t` | `frame` | runtime frame of the last pass over the caches |
| `uint64_t` | `videoMemoryBudgetBytes` | what the driver lets the whole process use |
| `uint64_t` | `videoMemoryUsedBytes` | the driver's figure for the whole process |
| `uint64_t` | `unusedBlockBytes` | free space inside the runtime's memory blocks, part of the used bytes |
| `uint64_t` | `processSystemMemoryBytes` | private system memory of the process |
| `uint64_t` | `availableSystemMemoryBytes` | system memory that no process uses |
| `remixapi_MemoryContent` | `contents[REMIXAPI_MEMORY_CONTENT_SLOTS]` |  |
| `remixapi_MemoryAmount` | `releasedTextures` | Textures that the game released and that still take memory. The next two are parts of it. |
| `remixapi_MemoryAmount` | `releasedTexturesInMaterials` | named by materials made through this API |
| `remixapi_MemoryAmount` | `releasedTexturesForTagging` | kept by rtx.keepTexturesForTagging |
| `remixapi_MemoryAmount` | `releasedImportTextures` | D3D11 textures that the game released and that only a token of PrepareD3D11Texture keeps. |
| `remixapi_MemoryAmount` | `unusedGeometry` | Scene geometry without an object in the scene, with its acceleration structures. |
| `remixapi_MemoryAmount` | `unusedMeshes` | Objects made through this API that nothing has used for 5 minutes. Materials have no bytes of their own. |
| `remixapi_MemoryAmount` | `unusedMaterials` |  |
| `remixapi_MemoryAmount` | `unusedTextures` |  |
| `uint64_t` | `droppedCount` | Textures that the runtime made from others and dropped, and how many of them it made again soon after. |
| `uint64_t` | `returnedCount` |  |

---

## Function-pointer typedefs

### `PFN_remixapi_Startup`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_StartupInfo* info`

### `PFN_remixapi_Shutdown`

Returns: `remixapi_ErrorCode`

Parameters:

- *(none)*

### `PFN_remixapi_GetSpecGlossMaterialVersion`

Returns: `uint32_t`

Parameters:

- *(none)*

### `PFN_remixapi_GetMaterialAlbedoTintVersion`

Returns: `uint32_t`

Parameters:

- *(none)*

### `PFN_remixapi_GetClearCoatMaterialVersion`

Returns: `uint32_t`

Parameters:

- *(none)*

### `PFN_remixapi_GetSkyLitParticleMaterialVersion`

Returns: `uint32_t`

Parameters:

- *(none)*

### `PFN_remixapi_CreateMaterial`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_MaterialInfo* info`
- `remixapi_MaterialHandle* out_handle`

### `PFN_remixapi_DestroyMaterial`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_MaterialHandle handle`

### `PFN_remixapi_GetSecondaryTexcoordVersion`

Returns: `uint32_t`

Parameters:

- *(none)*

### `PFN_remixapi_CreateMesh`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_MeshInfo* info`
- `remixapi_MeshHandle* out_handle`

### `PFN_remixapi_CreateMeshBatched`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_MeshInfo* info`
- `remixapi_MeshHandle* out_handle`

### `PFN_remixapi_DestroyMesh`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_MeshHandle handle`

### `PFN_remixapi_SetupCamera`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_CameraInfo* info`

### `PFN_remixapi_SetCameraMediumMaterial`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_CameraMediumInfo* info`

### `PFN_remixapi_DrawInstance`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_InstanceInfo* info`

### `PFN_remixapi_CreateLight`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_LightInfo* info`
- `remixapi_LightHandle* out_handle`

### `PFN_remixapi_CreateLightBatched`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_LightInfo* info`
- `remixapi_LightHandle* out_handle`

### `PFN_remixapi_DestroyLight`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_LightHandle handle`

### `PFN_remixapi_DrawLightInstance`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_LightHandle lightHandle`

### `PFN_remixapi_SetConfigVariable`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* key`
- `const char* value`

### `PFN_remixapi_SetGameValue`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* key`
- `const char* value`

### `PFN_remixapi_GetGameValue`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* key`
- `char* out_buffer`
- `uint32_t in_buffer_size`
- `uint32_t* out_actual_size`

### `PFN_remixapi_AddTextureHash`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* textureCategory`
- `const char* textureHash`

### `PFN_remixapi_RemoveTextureHash`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* textureCategory`
- `const char* textureHash`

### `PFN_remixapi_Present`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_PresentInfo* info`

### `PFN_remixapi_BridgeCallback`

Returns: `void`

Parameters:

- *(none)*

### `PFN_remixapi_RegisterCallbacks`

Returns: `remixapi_ErrorCode`

Parameters:

- `PFN_remixapi_BridgeCallback beginSceneCallback`
- `PFN_remixapi_BridgeCallback endSceneCallback`
- `PFN_remixapi_BridgeCallback presentCallback`

### `PFN_remixapi_AutoInstancePersistentLights`

Returns: `remixapi_ErrorCode`

Parameters:

- *(none)*

### `PFN_remixapi_UpdateLightDefinition`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_LightHandle handle`
- `const remixapi_LightInfo* info`

### `PFN_remixapi_pick_RequestObjectPickingUserCallback`

Returns: `void`

Parameters:

- `const uint32_t* objectPickingValues_values`
- `uint32_t objectPickingValues_count`
- `void* callbackUserData`

### `PFN_remixapi_pick_RequestObjectPicking`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_Rect2D* pixelRegion`
- `PFN_remixapi_pick_RequestObjectPickingUserCallback callback`
- `void* callbackUserData`

### `PFN_remixapi_pick_HighlightObjects`

Returns: `remixapi_ErrorCode`

Parameters:

- `const uint32_t* objectPickingValues_values`
- `uint32_t objectPickingValues_count`
- `uint8_t colorR`
- `uint8_t colorG`
- `uint8_t colorB`

### `PFN_remixapi_dxvk_CreateD3D9`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_Bool editorModeEnabled`
- `IDirect3D9Ex** out_pD3D9`

### `PFN_remixapi_dxvk_RegisterD3D9Device`

Returns: `remixapi_ErrorCode`

Parameters:

- `IDirect3DDevice9Ex* d3d9Device`

### `PFN_remixapi_dxvk_GetExternalSwapchain`

Returns: `remixapi_ErrorCode`

Parameters:

- `uint64_t* out_vkImage`
- `uint64_t* out_vkSemaphoreRenderingDone`
- `uint64_t* out_vkSemaphoreResumeSemaphore`

### `PFN_remixapi_dxvk_GetSharedD3D11TextureHandle`

Returns: `remixapi_ErrorCode`

Parameters:

- `void** out_sharedHandle`
- `uint32_t* out_width`
- `uint32_t* out_height`

### `PFN_remixapi_dxvk_GetVkImage`

Returns: `remixapi_ErrorCode`

Parameters:

- `IDirect3DSurface9* source`
- `uint64_t* out_vkImage`

### `PFN_remixapi_dxvk_CopyRenderingOutput`

Returns: `remixapi_ErrorCode`

Parameters:

- `IDirect3DSurface9* destination`
- `remixapi_dxvk_CopyRenderingOutputType type`

### `PFN_remixapi_dxvk_SetDefaultOutput`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_dxvk_CopyRenderingOutputType type`
- `const remixapi_Float4D* color`

### `PFN_remixapi_dxvk_GetTextureHash`

Returns: `remixapi_ErrorCode`

Parameters:

- `IDirect3DTexture9* texture`
- `uint64_t* out_hash`

### `PFN_remixapi_CreateTexture`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_TextureInfo* info`
- `remixapi_TextureHandle* out_handle`

### `PFN_remixapi_DestroyTexture`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_TextureHandle handle`

### `PFN_remixapi_PrepareD3D11Texture`

Returns: `remixapi_ErrorCode`

Parameters:

- `void* texture2D`
- `uint32_t dxgiFormat`
- `remixapi_D3D11TextureToken* out_token`

### `PFN_remixapi_ImportD3D11Texture`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_D3D11TextureToken token`
- `uint64_t hash`
- `remixapi_TextureHandle* out_handle`

### `PFN_remixapi_ReleaseD3D11Texture`

Returns: `void`

Parameters:

- `remixapi_D3D11TextureToken token`

### `PFN_remixapi_ImportD3D11TextureEx`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_D3D11TextureToken token`
- `uint64_t hash`
- `uint32_t encoding`
- `remixapi_TextureHandle* out_handle`

### `PFN_remixapi_PrepareD3D11TextureEx`

Returns: `remixapi_ErrorCode`

Parameters:

- `void* texture2D`
- `uint32_t dxgiFormat`
- `uint32_t maxDimension`
- `remixapi_D3D11TextureToken* out_token`

### `PFN_remixapi_RegisterHostSetting`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_HostSettingInfo* info`
- `remixapi_HostSettingHandle* out_handle`

### `PFN_remixapi_GetHostSettingsGeneration`

Returns: `uint64_t`

Parameters:

- *(none)*

### `PFN_remixapi_GetHostSettingValue`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_HostSettingHandle handle`
- `double* out_value`

### `PFN_remixapi_SetHostSettingValue`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_HostSettingHandle handle`
- `double value`

### `PFN_remixapi_ClearHostSettings`

Returns: `void`

Parameters:

- *(none)*

### `PFN_remixapi_PollHostSettings`

Returns: `remixapi_ErrorCode`

Parameters:

- `uint64_t last_generation`
- `uint64_t* out_generation`
- `double* out_values`
- `const remixapi_HostSettingHandle* handles`
- `uint32_t count`

### `PFN_remixapi_SetColorGradePreset`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* name`
- `float blendSeconds`

### `PFN_remixapi_SetColorGrade`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_ColorGradeEXT* grade`
- `float blendSeconds`

### `PFN_remixapi_MixColorGradePresets`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* nameA`
- `const char* nameB`
- `float weight`

### `PFN_remixapi_GetColorGrade`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_ColorGradeEXT* out`

### `PFN_remixapi_SaveColorGradePreset`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* name`
- `const remixapi_ColorGradeEXT* grade`

### `PFN_remixapi_UpdateMaterial`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_MaterialHandle handle`
- `const remixapi_MaterialInfo* info`

### `PFN_remixapi_UpdateTexture`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_TextureUpdateInfo* infos`
- `uint32_t count`

### `PFN_remixapi_CreateConfigLayer`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_ConfigLayerInfoEXT* info`
- `uint64_t* out_handle`

### `PFN_remixapi_SetConfigLayerBlends`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_ConfigLayerBlend* blends`
- `uint32_t count`

### `PFN_remixapi_DestroyConfigLayer`

Returns: `remixapi_ErrorCode`

Parameters:

- `uint64_t handle`

### `PFN_remixapi_GetConfigValue`

Returns: `remixapi_ErrorCode`

Parameters:

- `const char* key`
- `char* value`
- `uint32_t* inout_size`

### `PFN_remixapi_ConfigureExternalFrame`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_ExternalFrameEXT* frame`

### `PFN_remixapi_DrawScreenOverlay`

Returns: `remixapi_ErrorCode`

Parameters:

- `const void* pPixelData`
- `uint32_t width`
- `uint32_t height`
- `remixapi_Format format`
- `float opacity`

### `PFN_remixapi_RequestTextureVramFree`

Returns: `remixapi_ErrorCode`

Parameters:

- *(none)*

### `PFN_remixapi_RequestVramCompaction`

Returns: `remixapi_ErrorCode`

Parameters:

- *(none)*

### `PFN_remixapi_GetVramStats`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_VramStats* out_stats`

### `PFN_remixapi_QueryStructSupport`

Returns: `remixapi_ErrorCode`

Parameters:

- `uint32_t function`
- `remixapi_StructType sType`
- `uint32_t* out_revision`

### `PFN_remixapi_TakeIgnoredStructs`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_IgnoredStruct* out_entries`
- `uint32_t capacity`
- `uint32_t* out_count`

### `PFN_remixapi_CreateBufferFromData`

Returns: `remixapi_ErrorCode`

Parameters:

- `const void* data`
- `uint64_t size`
- `remixapi_BufferId id`
- `uint32_t flags`

### `PFN_remixapi_ImportD3D11Buffer`

Returns: `remixapi_ErrorCode`

Parameters:

- `void* d3d11Buffer`
- `remixapi_BufferId id`
- `uint32_t flags`

### `PFN_remixapi_ReleaseBuffer`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_BufferId id`

### `PFN_remixapi_CreateMeshFromBuffers`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_MeshDescInfo* info`
- `remixapi_MeshHandle* out_handle`

### `PFN_remixapi_QueryFormatSupport`

Returns: `remixapi_ErrorCode`

Parameters:

- `uint32_t use`
- `uint32_t format`
- `remixapi_Bool* out_supported`

### `PFN_remixapi_CreateHostBuffer`

Returns: `remixapi_ErrorCode`

Parameters:

- `uint64_t size`
- `remixapi_BufferId id`
- `uint32_t flags`
- `void** out_mapped`

### `PFN_remixapi_BufferWritten`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_BufferId id`
- `uint64_t offset`
- `uint64_t size`

### `PFN_remixapi_UpdateMeshFromBuffers`

Returns: `remixapi_ErrorCode`

Parameters:

- `remixapi_MeshHandle mesh`
- `const remixapi_MeshUpdateInfo* info`

### `PFN_remixapi_SetSceneConventions`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_SceneConventionsInfo* info`

### `PFN_remixapi_DescribeInstances`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_InstanceDescInfo* infos`
- `uint32_t count`

### `PFN_remixapi_UpdateInstances`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_InstanceUpdate* updates`
- `uint32_t count`

### `PFN_remixapi_DestroyInstances`

Returns: `remixapi_ErrorCode`

Parameters:

- `const uint64_t* ids`
- `uint32_t count`

### `PFN_remixapi_ImportD3D9Buffer`

Returns: `remixapi_ErrorCode`

Parameters:

- `void* d3d9Buffer`
- `remixapi_BufferId id`
- `uint32_t flags`

### `PFN_remixapi_ImportD3D9TextureVNext`

Returns: `remixapi_ErrorCode`

Parameters:

- `void* d3d9Texture`
- `uint64_t hash`
- `uint32_t encoding`
- `uint32_t flags`
- `uint64_t* out_hash`
- `remixapi_TextureHandle* out_handle`

### `PFN_remixapi_SetDistortionVolumes`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_DistortionVolume* volumes`
- `uint32_t count`

### `PFN_remixapi_DrawParticleBatch`

Returns: `remixapi_ErrorCode`

Parameters:

- `const remixapi_ParticleBatchInfo* info`

---

## `remixapi_Interface` table

The function-pointer table that `remixapi_InitializeLibrary` fills out. Each field points at the matching `PFN_*` typedef documented in the previous section.

### `remixapi_Interface`

NOTE: If adding a new function, append it at the END of the struct and bump REMIXAPI_VERSION_MINOR.
Never insert, reorder, remove or reuse a slot: a client only knows the prefix of the struct
that existed at its own version, and the runtime writes only that prefix.

| Type | Field | Notes |
| :-- | :-- | :-- |
| `PFN_remixapi_Shutdown` | `Shutdown` |  |
| `PFN_remixapi_CreateMaterial` | `CreateMaterial` |  |
| `PFN_remixapi_DestroyMaterial` | `DestroyMaterial` |  |
| `PFN_remixapi_CreateMesh` | `CreateMesh` |  |
| `PFN_remixapi_CreateMeshBatched` | `CreateMeshBatched` |  |
| `PFN_remixapi_DestroyMesh` | `DestroyMesh` |  |
| `PFN_remixapi_SetupCamera` | `SetupCamera` |  |
| `PFN_remixapi_DrawInstance` | `DrawInstance` |  |
| `PFN_remixapi_CreateLight` | `CreateLight` |  |
| `PFN_remixapi_CreateLightBatched` | `CreateLightBatched` |  |
| `PFN_remixapi_DestroyLight` | `DestroyLight` |  |
| `PFN_remixapi_DrawLightInstance` | `DrawLightInstance` |  |
| `PFN_remixapi_SetConfigVariable` | `SetConfigVariable` |  |
| `PFN_remixapi_AddTextureHash` | `AddTextureHash` |  |
| `PFN_remixapi_RemoveTextureHash` | `RemoveTextureHash` |  |
| `PFN_remixapi_CreateTexture` | `CreateTexture` |  |
| `PFN_remixapi_DestroyTexture` | `DestroyTexture` |  |
| `PFN_remixapi_dxvk_CreateD3D9` | `dxvk_CreateD3D9` | DXVK interoperability |
| `PFN_remixapi_dxvk_RegisterD3D9Device` | `dxvk_RegisterD3D9Device` |  |
| `PFN_remixapi_dxvk_GetExternalSwapchain` | `dxvk_GetExternalSwapchain` |  |
| `PFN_remixapi_dxvk_GetVkImage` | `dxvk_GetVkImage` |  |
| `PFN_remixapi_dxvk_CopyRenderingOutput` | `dxvk_CopyRenderingOutput` |  |
| `PFN_remixapi_dxvk_SetDefaultOutput` | `dxvk_SetDefaultOutput` |  |
| `PFN_remixapi_dxvk_GetTextureHash` | `dxvk_GetTextureHash` |  |
| `PFN_remixapi_dxvk_GetSharedD3D11TextureHandle` | `dxvk_GetSharedD3D11TextureHandle` |  |
| `PFN_remixapi_pick_RequestObjectPicking` | `pick_RequestObjectPicking` | Object picking utils |
| `PFN_remixapi_pick_HighlightObjects` | `pick_HighlightObjects` |  |
| `PFN_remixapi_Startup` | `Startup` |  |
| `PFN_remixapi_Present` | `Present` |  |
| `PFN_remixapi_SetCameraMediumMaterial` | `SetCameraMediumMaterial` | Camera-in-medium material. Kept adjacent to Present to mirror the canonical upstream layout for backwards compatibility. Remix Plus extension functions are appended below. |
| `PFN_remixapi_RegisterCallbacks` | `RegisterCallbacks` | Optional extension functions (present starting in v0.5.1+) |
| `PFN_remixapi_AutoInstancePersistentLights` | `AutoInstancePersistentLights` |  |
| `PFN_remixapi_UpdateLightDefinition` | `UpdateLightDefinition` |  |
| `PFN_remixapi_DrawScreenOverlay` | `DrawScreenOverlay` |  |
| `PFN_remixapi_SetGameValue` | `SetGameValue` |  |
| `PFN_remixapi_RequestVramCompaction` | `RequestVramCompaction` |  |
| `PFN_remixapi_GetVramStats` | `GetVramStats` |  |
| `PFN_remixapi_RequestTextureVramFree` | `RequestTextureVramFree` |  |
| `PFN_remixapi_GetGameValue` | `GetGameValue` |  |
| `PFN_remixapi_QueryStructSupport` | `QueryStructSupport` | Added in 1.1. The runtime writes them only for callers that pass 1.1 or later. |
| `PFN_remixapi_TakeIgnoredStructs` | `TakeIgnoredStructs` |  |
| `PFN_remixapi_QueryFormatSupport` | `QueryFormatSupport` | Added in 1.2. The runtime writes them only for callers that pass 1.2 or later. Through the bridge, the slots are filled for callers that pass 1.5 or later, except ImportD3D11Buffer (docs/RemixApi.md, "v-next through the bridge"). |
| `PFN_remixapi_CreateBufferFromData` | `CreateBufferFromData` |  |
| `PFN_remixapi_ImportD3D11Buffer` | `ImportD3D11Buffer` |  |
| `PFN_remixapi_ReleaseBuffer` | `ReleaseBuffer` |  |
| `PFN_remixapi_CreateMeshFromBuffers` | `CreateMeshFromBuffers` |  |
| `PFN_remixapi_CreateHostBuffer` | `CreateHostBuffer` | Added in 1.3. The runtime writes them only for callers that pass 1.3 or later. Through the bridge, they are filled for callers that pass 1.5 or later. |
| `PFN_remixapi_BufferWritten` | `BufferWritten` |  |
| `PFN_remixapi_UpdateMeshFromBuffers` | `UpdateMeshFromBuffers` |  |
| `PFN_remixapi_SetSceneConventions` | `SetSceneConventions` | Added in 1.4. The runtime writes them only for callers that pass 1.4 or later. Through the bridge, they are filled for callers that pass 1.5 or later. |
| `PFN_remixapi_DescribeInstances` | `DescribeInstances` |  |
| `PFN_remixapi_UpdateInstances` | `UpdateInstances` |  |
| `PFN_remixapi_DestroyInstances` | `DestroyInstances` |  |
| `PFN_remixapi_ImportD3D9Buffer` | `ImportD3D9Buffer` | Added in 1.5. The runtime writes them only for callers that pass 1.5 or later. |
| `PFN_remixapi_ImportD3D9TextureVNext` | `ImportD3D9TextureVNext` |  |
| `PFN_remixapi_SetDistortionVolumes` | `SetDistortionVolumes` | Added in 1.9. The runtime writes it only for callers that pass 1.9 or later. |
| `PFN_remixapi_DrawParticleBatch` | `DrawParticleBatch` | Added in 1.17. The runtime writes it only for callers that pass 1.17 or later. |
