/*
 * Copyright (c) 2023-2026, NVIDIA CORPORATION. All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

#ifndef REMIX_C_H_
#define REMIX_C_H_

#include <stdint.h>

#ifndef REMIX_WINAPI_NO_INCLUDE
#include <windows.h>
#endif


#ifndef REMIX_ALLOW_X86
#if _WIN64 != 1
  #error Remix API requires 64-bit for the ray tracing features.
#endif
#endif


// __stdcall convention
#define REMIXAPI_CALL __stdcall
#define REMIXAPI_PTR  REMIXAPI_CALL

#ifdef REMIX_LIBRARY_EXPORTS
  #define REMIXAPI __declspec(dllexport)
#else
  #define REMIXAPI __declspec(dllimport)
#endif // REMIX_LIBRARY_EXPORTS


#define REMIXAPI_VERSION_MAKE(major, minor, patch) ( \
    (((uint64_t)(major)) << 48) | \
    (((uint64_t)(minor)) << 16) | \
    (((uint64_t)(patch))      ) )
#define REMIXAPI_VERSION_GET_MAJOR(version) (((uint64_t)(version) >> 48) & (uint64_t)0xFFFF)
#define REMIXAPI_VERSION_GET_MINOR(version) (((uint64_t)(version) >> 16) & (uint64_t)0xFFFFFFFF)
#define REMIXAPI_VERSION_GET_PATCH(version) (((uint64_t)(version)      ) & (uint64_t)0xFFFF)

// Remix Plus has its own ABI line, MAJOR 1, distinct from NVIDIA dxvk-remix
// (0.x) and from other forks. remixapi_InitializeLibrary accepts a caller whose
// MAJOR equals the runtime's and whose MINOR is at most the runtime's. It also
// accepts 0.1000.x callers (rebased-9-19 and rc1), whose interface table and
// structs are the same as 1.0's, and rejects every other 0.x caller.
// Bump MINOR for additions (new structs, exports or appended table entries) and
// MAJOR for any change to an existing layout. PATCH does not affect the check.
// The runtime writes only the part of remixapi_Interface that the caller's
// version knows. See docs/RemixApi-Migration.md, "Version and compatibility".
#define REMIXAPI_VERSION_MAJOR 1
#define REMIXAPI_VERSION_MINOR 20
#define REMIXAPI_VERSION_PATCH 0

// The oldest version of the Remix Plus 1.x line. A caller that passes it loads on every 1.x runtime
// and gets the 1.0 interface, without the slots added later (remixapi_lib_loadRemixDllAndInitializeMinVersion).
#define REMIXAPI_VERSION_BASELINE REMIXAPI_VERSION_MAKE(1, 0, 0)


// External
typedef struct IDirect3D9Ex       IDirect3D9Ex;
typedef struct IDirect3DDevice9Ex IDirect3DDevice9Ex;
typedef struct IDirect3DSurface9  IDirect3DSurface9;
typedef struct IDirect3DTexture9  IDirect3DTexture9;

#ifndef REMIX_WINAPI_NO_INCLUDE
  typedef HWND remixapi_HWND;
  typedef HMODULE remixapi_HMODULE;
  typedef FARPROC remixapi_loader_PROC;
  #define REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
  #define REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DEFAULT_DIRS LOAD_LIBRARY_SEARCH_DEFAULT_DIRS
  #define REMIX_WINAPI_MAX_PATH                         MAX_PATH
#else // if there's no 'Windows.h', then declare WINAPI types/functions manually
  typedef struct HWND__* remixapi_HWND;
  typedef struct HINSTANCE__* remixapi_HMODULE;
  typedef long long(__stdcall* remixapi_loader_PROC)();
  #define REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x00000100
  #define REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DEFAULT_DIRS 0x00001000
  #define REMIX_WINAPI_MAX_PATH                         260
  #ifndef REMIX_WINAPI_NO_LIBRARY_LOADER // if loader is needed
  #ifdef __cplusplus
  extern "C" {
  #endif // __cplusplus
    __declspec(dllimport) unsigned long        __stdcall GetDllDirectoryW(unsigned long nBufferLength, wchar_t* lpBuffer);
    __declspec(dllimport) int                  __stdcall FreeLibrary(remixapi_HMODULE hLibModule);
    __declspec(dllimport) remixapi_HMODULE     __stdcall LoadLibraryW(const wchar_t* lpLibFileName);
    __declspec(dllimport) remixapi_HMODULE     __stdcall LoadLibraryExW(const wchar_t* lpLibFileName, void* hFile, unsigned long dwFlags);
    __declspec(dllimport) remixapi_loader_PROC __stdcall GetProcAddress(remixapi_HMODULE hModule, const char* lpProcName);
    __declspec(dllimport) int                  __stdcall SetDllDirectoryW(const wchar_t* lpPathName);
    __declspec(dllimport) unsigned long        __stdcall GetFullPathNameW(const wchar_t* lpFileName, unsigned long nBufferLength, wchar_t* lpBuffer, wchar_t** lpFilePart);
  #ifdef __cplusplus
  }
  #endif // __cplusplus
  #endif // !REMIX_WINAPI_NO_LIBRARY_LOADER
#endif // !REMIX_WINAPI_NO_INCLUDE


#ifdef __cplusplus
extern "C" {
#endif // __cplusplus

  typedef enum remixapi_StructType {
    REMIXAPI_STRUCT_TYPE_NONE                                 = 0,
    REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO              = 1,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO                        = 2,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT             = 3,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT        = 4,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT             = 5,
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO                           = 6,
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT               = 7,
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT              = 8,
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT                  = 9,
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT                  = 10,
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT                = 11,
    REMIXAPI_STRUCT_TYPE_MESH_INFO                            = 12,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO                        = 13,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT    = 14,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT              = 15,
    REMIXAPI_STRUCT_TYPE_CAMERA_INFO                          = 16,
    REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT        = 17,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SUBSURFACE_EXT  = 18,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_OBJECT_PICKING_EXT     = 19,
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT                  = 20,
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_USD_EXT                   = 21,
    REMIXAPI_STRUCT_TYPE_STARTUP_INFO                         = 22,
    REMIXAPI_STRUCT_TYPE_PRESENT_INFO                         = 23,
    REMIXAPI_STRUCT_TYPE_DEPRECATED_LEGACY_PARTICLE_SYSTEM    = 24,
    REMIXAPI_STRUCT_TYPE_TEXTURE_INFO                         = 25,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT    = 26,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT     = 27,
    REMIXAPI_STRUCT_TYPE_CAMERA_MEDIUM_INFO                   = 28,
    REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT       = 29,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SPEC_GLOSS_EXT  = 30,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT = 31,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT  = 32,
    REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT         = 33,
    // Remix Plus struct types live from 0x4E560000 on, a range upstream never uses, so a new upstream
    // sType cannot collide with them.
    // 0x4E560001 to 0x4E5600FF hold the extensions from before 1.1.
    // 0x4E560100 to 0x4E560FFF are for structs that the bridge serializes field by field.
    // 0x4E561000 to 0x4E561FFF are for flat structs, which hold no pointers and cross the bridge as bytes.
    // See docs/api-vnext-design.md, sections 3.3 (R6) and 3.5.
    REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT         = 0x4E560001,
    REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT                        = 0x4E560002,
    REMIXAPI_STRUCT_TYPE_EXTERNAL_FRAME_EXT                   = 0x4E560003,
    REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT                      = 0x4E560004,
    REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT                = 0x4E560005,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT  = 0x4E560006,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT        = 0x4E560007,
    REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT     = 0x4E560008,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYERS_EXT = 0x4E560009,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT  = 0x4E56000A,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYER_WEIGHTS_EXT = 0x4E56000B,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT       = 0x4E56000C,
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT = 0x4E56000D,
    // Added in 1.2.
    REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO                       = 0x4E560101,
    // Added in 1.3.
    REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO                     = 0x4E560102,
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT       = 0x4E560105,
    // Added in 1.4.
    REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO               = 0x4E560103,
    REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO                   = 0x4E560104,
    REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT                  = 0x4E561001,
    REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT                  = 0x4E561002,
    // Added in 1.6.
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT            = 0x4E561003,
    REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT                    = 0x4E561004,
    // Added in 1.7. 0x4E561005 is reserved for the deferred layered materials; never give it to another struct.
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT     = 0x4E561006,
    // Added in 1.8.
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT                  = 0x4E561007,
    // Added in 1.10.
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT = 0x4E561008,
    // Added in 1.11.
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT = 0x4E561009,
    // Added in 1.12.
    REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT           = 0x4E56100A,
    // Added in 1.15.
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT               = 0x4E56100B,
    // 0x4E56100C (translucent animated normals, 1.16) is taken on the Fallout 4 alpha line, which shares this
    // numbering; never give it to another struct here. See docs/RemixApi.md, "Version numbers shared with the
    // Fallout 4 line".
    // Added in 1.17. It holds a pointer and does not cross the bridge.
    REMIXAPI_STRUCT_TYPE_PARTICLE_BATCH_INFO                  = 0x4E560020,
    // Added in 1.17. A flat struct.
    REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT     = 0x4E56100D,
    // 1.18 and 0x4E56100E are reserved for mesh levels of detail; never give them to another struct.
    // Added in 1.19. A flat struct.
    REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT              = 0x4E56100F,
    // NOTE: if adding a new struct, register it in 'rtx_remix_specialization.inl'
    //       and only extend this enum by appending, never adjust the order of these 
    //       as that will break backwards compatibility.
  } remixapi_StructType;

  typedef enum remixapi_ErrorCode {
    REMIXAPI_ERROR_CODE_SUCCESS                           = 0,
    REMIXAPI_ERROR_CODE_GENERAL_FAILURE                   = 1,
    // WinAPI's LoadLibrary has failed
    REMIXAPI_ERROR_CODE_LOAD_LIBRARY_FAILURE              = 2,
    REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS                 = 3,
    // Couldn't find 'remixInitialize' function in the .dll
    REMIXAPI_ERROR_CODE_GET_PROC_ADDRESS_FAILURE          = 4,
    // CreateD3D9 / RegisterD3D9Device can be called only once
    REMIXAPI_ERROR_CODE_ALREADY_EXISTS                    = 5,
    // RegisterD3D9Device requires the device that was created with IDirect3DDevice9Ex, returned by CreateD3D9
    REMIXAPI_ERROR_CODE_REGISTERING_NON_REMIX_D3D9_DEVICE = 6,
    // RegisterD3D9Device was not called
    REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED   = 7,
    REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION              = 8,
    // WinAPI's SetDllDirectory has failed
    REMIXAPI_ERROR_CODE_SET_DLL_DIRECTORY_FAILURE         = 9,
    // WinAPI's GetFullPathName has failed
    REMIXAPI_ERROR_CODE_GET_FULL_PATH_NAME_FAILURE        = 10,
    REMIXAPI_ERROR_CODE_NOT_INITIALIZED                   = 11,
    // Error codes that are encoded as HRESULT, i.e. returned from D3D9 functions.
    // Look MAKE_D3DHRESULT, but with _FACD3D=0x896, instead of D3D9's 0x876
    REMIXAPI_ERROR_CODE_HRESULT_NO_REQUIRED_GPU_FEATURES      = 0x88960001,
    REMIXAPI_ERROR_CODE_HRESULT_DRIVER_VERSION_BELOW_MINIMUM  = 0x88960002,
    REMIXAPI_ERROR_CODE_HRESULT_DXVK_INSTANCE_EXTENSION_FAIL  = 0x88960003,
    REMIXAPI_ERROR_CODE_HRESULT_VK_CREATE_INSTANCE_FAIL       = 0x88960004,
    REMIXAPI_ERROR_CODE_HRESULT_VK_CREATE_DEVICE_FAIL         = 0x88960005,
    REMIXAPI_ERROR_CODE_HRESULT_GRAPHICS_QUEUE_FAMILY_MISSING = 0x88960006,
    // Remix Plus error codes live from 0x4E560000 on, like the Remix Plus struct types.
    // They are returned only by functions added with them, never by older functions.
    // The device or the current output does not support the requested feature.
    REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE                   = 0x4E560001,
    // The output buffer is too small. The call reports the size it needs.
    REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL                      = 0x4E560002,
    // A vertex semantic, vertex or index format, decode step or layout that the runtime cannot decode. Added in 1.2.
    REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT                    = 0x4E560003,
    // A chained struct that the function does not read, on a call with REMIXAPI_VNEXT_FLAG_STRICT_CHAIN. Added in 1.2.
    REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT                    = 0x4E560004,
    // A buffer, mesh or instance id that is not live. Added in 1.2.
    REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT                        = 0x4E560005,
    // A create of an id or hash that is live. Added in 1.2.
    REMIXAPI_ERROR_CODE_LIVE_OBJECT                           = 0x4E560006,
  } remixapi_ErrorCode;

  typedef uint32_t remixapi_Bool;

  typedef struct remixapi_Rect2D {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
  } remixapi_Rect2D;

  typedef struct remixapi_Float2D {
    float x;
    float y;
  } remixapi_Float2D;

  typedef struct remixapi_Float3D {
    float x;
    float y;
    float z;
  } remixapi_Float3D;

  typedef struct remixapi_Float4D {
    float x;
    float y;
    float z;
    float w;
  } remixapi_Float4D;

  typedef struct remixapi_Transform {
    float matrix[3][4];
  } remixapi_Transform;

  typedef struct remixapi_MaterialHandle_T* remixapi_MaterialHandle;
  typedef struct remixapi_MeshHandle_T* remixapi_MeshHandle;
  typedef struct remixapi_LightHandle_T* remixapi_LightHandle;
  typedef struct remixapi_TextureHandle_T* remixapi_TextureHandle;

  typedef const wchar_t* remixapi_Path;



  typedef struct remixapi_StartupInfo {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_HWND       hwnd;
    remixapi_Bool       disableSrgbConversionForOutput;
    // If true, 'dxvk_GetExternalSwapchain' can be used to retrieve a raw VkImage,
    // so the application can present it, for example by using OpenGL interop:
    // converting VkImage to OpenGL, and presenting it via OpenGL.
    // Default: false. Use VkSwapchainKHR to present frame into HWND.
    remixapi_Bool       forceNoVkSwapchain;
    remixapi_Bool       editorModeEnabled;
    // With this disabled, the user must fetch the GUI buffer using 
    // the, remixapi_dxvk_CopyRenderingOutputType, api with the, 
    // remixapi_dxvk_CopyRenderingOutputType, field set to: 'REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_GUI'
    // Otherwise the GUI will be drawn in the final color buffer.
    remixapi_Bool       combineGuiInFinalColor;
  } remixapi_StartupInfo;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_Startup)(const remixapi_StartupInfo* info);
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_Shutdown)(void);



  typedef struct remixapi_MaterialInfoOpaqueEXT {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_Path       roughnessTexture;
    remixapi_Path       metallicTexture;
    float               anisotropy;
    remixapi_Float3D    albedoConstant;
    float               opacityConstant;
    float               roughnessConstant;
    float               metallicConstant;
    remixapi_Bool       thinFilmThickness_hasvalue;
    float               thinFilmThickness_value;
    remixapi_Bool       alphaIsThinFilmThickness;
    remixapi_Path       heightTexture;
    float               displaceIn;
    // If true, InstanceInfoBlendEXT is used as a source for alpha state
    remixapi_Bool       useDrawCallAlphaState;
    remixapi_Bool       blendType_hasvalue;
    int                 blendType_value;
    remixapi_Bool       invertedBlend;
    int                 alphaTestType;
    uint8_t             alphaReferenceValue;
    float               displaceOut;
    remixapi_Bool       enableDlssControlMask;
    float               dlssControlMaskIntensity;
    float               dlssControlMaskToneStrength;
    float               dlssControlMaskStructuralStrength;
  } remixapi_MaterialInfoOpaqueEXT;

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in pNext chain
  typedef struct remixapi_MaterialInfoOpaqueSubsurfaceEXT {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_Path       subsurfaceTransmittanceTexture;
    remixapi_Path       subsurfaceThicknessTexture;
    remixapi_Path       subsurfaceSingleScatteringAlbedoTexture;
    remixapi_Float3D    subsurfaceTransmittanceColor;
    float               subsurfaceMeasurementDistance;
    remixapi_Float3D    subsurfaceSingleScatteringAlbedo;
    float               subsurfaceVolumetricAnisotropy;
    remixapi_Bool       subsurfaceDiffusionProfile;
    remixapi_Float3D    subsurfaceRadius;
    float               subsurfaceRadiusScale;
    float               subsurfaceMaxSampleRadius;
    remixapi_Path       subsurfaceRadiusTexture;
  } remixapi_MaterialInfoOpaqueSubsurfaceEXT;

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT
  // in its pNext chain. Describes a specular/gloss source map bound as the
  // roughness texture, for hosts whose content uses that workflow.
  // Check remixapi_GetSpecGlossMaterialVersion() before chaining it: a runtime
  // that predates it ignores the struct and would read the map as roughness.
  typedef struct remixapi_MaterialInfoOpaqueSpecGlossEXT {
    remixapi_StructType sType;
    void*               pNext;
    // REMIXAPI_TEXTURE_ENCODING_* of the roughness texture. Applies when the
    // texture itself carries no encoding (uploaded with remixapi_CreateTexture);
    // an encoding given at import wins. SMOOTHNESS_IN_* makes roughnessConstant
    // the lower bound of the decoded roughness, as for imported textures.
    uint32_t            roughnessEncoding;
    // Per-pixel metalness from the specular map. Requires a SMOOTHNESS_IN_GREEN
    // roughness texture, whose red channel then holds the (gamma-encoded)
    // specular level. metallic = metalStrength * ramp(spec * max(specularTint))
    // between specularMetalLow and specularMetalHigh, attenuated where the
    // albedo luminance (gamma) approaches metalAlbedoLuminanceMax (>= 1: off).
    // metalStrength 0 disables it; the material's metallicConstant still
    // applies where the map is not sampled.
    float               metalStrength;
    float               specularMetalLow;
    float               specularMetalHigh;
    float               metalAlbedoLuminanceMax;
    // Specular colour (gamma, 0..1). Non-zero: metal texels take spec * tint as
    // their albedo (their F0). Zero: albedo is kept and the ramp uses spec alone.
    remixapi_Float3D    specularTint;
  } remixapi_MaterialInfoOpaqueSpecGlossEXT;
  // Returns the supported revision of remixapi_MaterialInfoOpaqueSpecGlossEXT
  // (currently 1). Optional named export; absent on older runtimes.
  typedef uint32_t(REMIXAPI_PTR* PFN_remixapi_GetSpecGlossMaterialVersion)(void);
  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetSpecGlossMaterialVersion(void);

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT
  // in its pNext chain. Multiplies the RGB of the sampled albedo texture by
  // albedoTint, so one untinted texture can be shared by differently tinted
  // materials (skin/hair tints). The multiply happens on the texture's encoded
  // (gamma) values before the shader linearizes them, the same as multiplying
  // 8-bit texels on the CPU; for an sRGB-format texture (sampled linear) the
  // tint is linearized first. Alpha, albedoConstant (used when there is no
  // texture) and the other maps are untouched. (1,1,1) is a no-op. Components
  // are clamped to [0, 16].
  // Check remixapi_GetMaterialAlbedoTintVersion() before relying on it: a
  // runtime that predates it ignores the struct and renders the texture
  // untinted.
  typedef struct remixapi_MaterialInfoOpaqueAlbedoTintEXT {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_Float3D    albedoTint;
  } remixapi_MaterialInfoOpaqueAlbedoTintEXT;
  // Returns the supported revision of remixapi_MaterialInfoOpaqueAlbedoTintEXT
  // (currently 1). Optional named export; absent on older runtimes.
  typedef uint32_t(REMIXAPI_PTR* PFN_remixapi_GetMaterialAlbedoTintVersion)(void);
  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetMaterialAlbedoTintVersion(void);

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. Two layers over
  // the base material, both read with the mesh's second texture coordinate set (remixapi_MeshInfoSecondaryTexcoordEXT).
  // The base material keeps the first set. A mesh without a second set reads the layers with the first one.
  // The layers add surface detail that is mapped apart from the base material, such as wear, grime or a second finish.
  //   Detail normal: a tangent-space normal map blended over the base normal (reoriented normal mapping). It is
  //     encoded like the base normal map: Remix's octahedral encoding, or tangent XY for a texture imported with
  //     REMIXAPI_TEXTURE_ENCODING_NORMAL_TANGENT_XY. detailNormalStrength 0 or no texture disables it.
  //   Masked layer: mask = (texture ? the layerMaskChannel channel of the texture : 1) * layerMaskStrength. The
  //     albedo, roughness and metallic blend towards layerAlbedo (gamma), layerRoughness and layerMetallic by the
  //     mask, for example worn edges that expose a different material. layerMaskStrength 0 disables it.
  // Each texture's coordinates are the second set times its *TexcoordScale. The material's sampler is used.
  // Check remixapi_GetSecondaryTexcoordVersion() before chaining it: a runtime that predates it ignores the struct.
  // See documentation/SecondaryTexcoordLayers.md.
  typedef struct remixapi_MaterialInfoOpaqueDetailLayersEXT {
    remixapi_StructType sType;                     // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYERS_EXT
    void*               pNext;
    remixapi_Path       detailNormalTexture;
    float               detailNormalStrength;      // 0..1
    remixapi_Float2D    detailNormalTexcoordScale; // (0, 0) is read as (1, 1).
    remixapi_Path       layerMaskTexture;
    uint32_t            layerMaskChannel;          // 0: red, 1: green, 2: blue, 3: alpha.
    float               layerMaskStrength;         // 0..1
    remixapi_Float3D    layerAlbedo;               // Gamma-encoded, 0..1.
    float               layerRoughness;            // Perceptual, 0..1.
    float               layerMetallic;             // 0..1
    remixapi_Float2D    layerTexcoordScale;        // (0, 0) is read as (1, 1).
  } remixapi_MaterialInfoOpaqueDetailLayersEXT;

  typedef enum remixapi_DetailLayerWeightFlagBits {
    // detailNormalStrength is multiplied by the vertex colour's detailNormalWeightChannel.
    REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_DETAIL_NORMAL        = 1 << 0,
    // The layer mask is thresholded by the vertex colour's layerMaskWeightChannel.
    REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_LAYER_MASK_THRESHOLD = 1 << 1,
  } remixapi_DetailLayerWeightFlagBits;

  typedef uint32_t remixapi_DetailLayerWeightFlags;

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueDetailLayersEXT in its pNext chain.
  // Weights the detail layers per vertex by the mesh's interpolated vertex colour (remixapi_HardcodedVertex::color,
  // each channel read as a linear 0..1 value, before the baked lighting normalization). w is the chosen channel.
  // The weights apply before the layers' strengths.
  //   REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_DETAIL_NORMAL: the detail normal's strength is w * detailNormalStrength.
  //   REMIXAPI_DETAIL_LAYER_WEIGHT_FLAG_LAYER_MASK_THRESHOLD: the mask is
  //     smoothstep(t - e, t + e, m) * layerMaskStrength, with the per-vertex threshold t = (1 - w) * (1 + 2e) - e and
  //     e = layerMaskEdgeWidth / 2, where m is the mask texture's channel, or 1 without a texture.
  //     The layer shows where m is above t, so w 0 shows none of it and w 1 shows all of it.
  //     layerMaskEdgeWidth 0 makes the edge a hard step.
  //     Without the flag, the mask is m * layerMaskStrength.
  // The struct does not change how the vertex colour affects the albedo.
  // Check remixapi_GetSecondaryTexcoordVersion() >= 2 before chaining it: an older runtime ignores the struct and
  // renders the layers unweighted. See documentation/SecondaryTexcoordLayers.md.
  typedef struct remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT {
    remixapi_StructType             sType;                     // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYER_WEIGHTS_EXT
    void*                           pNext;
    remixapi_DetailLayerWeightFlags flags;                     // remixapi_DetailLayerWeightFlagBits
    uint32_t                        detailNormalWeightChannel; // 0: red, 1: green, 2: blue, 3: alpha.
    uint32_t                        layerMaskWeightChannel;    // 0: red, 1: green, 2: blue, 3: alpha.
    float                           layerMaskEdgeWidth;        // 0..1. The width of the fade around t. 0 is a hard step.
  } remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT;

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. Layers for coated
  // and lacquered surfaces, such as varnished wood, glazed ceramics, coated plastics or automotive finishes:
  //   Clear coat: a second, dielectric GGX specular lobe over the base (index of refraction 1.5, so 4% reflectance at
  //     normal incidence). The coat's Fresnel-weighted share of the light goes to the coat and the rest reaches the
  //     base. It reads the base's shading normal. clearCoatWeight 0 disables it.
  //   Pearlescent: the albedo turns from the base colour at normal incidence towards pearlescentColor (gamma) at
  //     grazing angles, by pearlescentWeight * (1 - n.v)^pearlescentExponent. pearlescentWeight 0 disables it.
  // Check remixapi_GetClearCoatMaterialVersion() before chaining it: a runtime that predates it ignores the struct and
  // renders the base material alone. See documentation/ClearCoatMaterial.md.
  typedef struct remixapi_MaterialInfoOpaqueClearCoatEXT {
    remixapi_StructType sType;                // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT
    void*               pNext;
    float               clearCoatWeight;      // 0..1
    float               clearCoatRoughness;   // Perceptual, 0..1.
    remixapi_Float3D    pearlescentColor;     // Gamma-encoded, 0..1.
    float               pearlescentWeight;    // 0..1
    float               pearlescentExponent;  // 0.1..32. 0 is read as 3.
  } remixapi_MaterialInfoOpaqueClearCoatEXT;
  // Returns the supported revision of remixapi_MaterialInfoOpaqueClearCoatEXT (currently 1). Optional named export;
  // absent on older runtimes.
  typedef uint32_t(REMIXAPI_PTR* PFN_remixapi_GetClearCoatMaterialVersion)(void);
  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetClearCoatMaterialVersion(void);

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. With skyLitParticle
  // true, a particle drawn with the material also takes the sky provider's light (NUMOS, clouds included), scaled by
  // rtx.particles.skyAmbientScale, on top of the froxel radiance cache, which holds the analytic lights but no sky.
  // It acts only when the material is drawn as a particle. Set it only for particles that see open sky, such as rain,
  // snow or outdoor dust: indoor smoke with it glows in the sky's colour. Without the struct, or with skyLitParticle
  // false, the material is not sky-lit and its hash is unchanged.
  // Check remixapi_GetSkyLitParticleMaterialVersion() before relying on it: a runtime that predates it ignores the
  // struct and lights the particles without the sky.
  typedef struct remixapi_MaterialInfoOpaqueSkyLitParticleEXT {
    remixapi_StructType sType;                // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT
    void*               pNext;
    remixapi_Bool       skyLitParticle;
  } remixapi_MaterialInfoOpaqueSkyLitParticleEXT;
  // Returns the supported revision of remixapi_MaterialInfoOpaqueSkyLitParticleEXT (currently 1). Optional named
  // export; absent on older runtimes.
  typedef uint32_t(REMIXAPI_PTR* PFN_remixapi_GetSkyLitParticleMaterialVersion)(void);
  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetSkyLitParticleMaterialVersion(void);

  // Chained onto remixapi_MaterialInfo, next to remixapi_MaterialInfoOpaqueEXT or
  // remixapi_MaterialInfoTranslucentEXT, to scale, rotate, offset and scroll all of the material's textures.
  // A zero-initialized struct with textureScale_hasvalue false is the identity. A runtime that predates
  // the struct ignores it and renders the textures untransformed. See documentation/TextureTransforms.md.
  typedef struct remixapi_MaterialInfoTextureTransformEXT {
    remixapi_StructType sType;              // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT
    void*               pNext;
    float               textureScrollRate;  // UV units per second. 0 disables scrolling.
    float               textureScrollAngle; // Degrees: 0 is positive U, 90 is positive V.
    remixapi_Bool       textureScale_hasvalue;
    remixapi_Float2D    textureScale_value; // Per-axis scale applied before rotation. Default: (1, 1).
    remixapi_Float2D    textureOffset;      // UV units, added after scale and rotation.
    float               textureRotation;    // Degrees around the UV origin, after scale and before offset.
  } remixapi_MaterialInfoTextureTransformEXT;

  // Chained onto remixapi_MaterialInfo, next to remixapi_MaterialInfoOpaqueEXT or
  // remixapi_MaterialInfoTranslucentEXT: how the material's sprite sheet (spriteSheetRow, spriteSheetCol,
  // spriteSheetFps) plays, as a USD material's inputs:enable_emission_animated_only does. A runtime that
  // predates the struct ignores it and animates every texture.
  typedef struct remixapi_MaterialInfoSpriteSheetEXT {
    remixapi_StructType sType;                // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT
    void*               pNext;
    remixapi_Bool       emissionAnimatedOnly; // Play the sheet on the emissive texture only; the others keep the whole UV range.
  } remixapi_MaterialInfoSpriteSheetEXT;
  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. The reflectance
  // at normal incidence (F0, linear RGB) of the material's non-metal texels, for content that authors a specular
  // level per material instead of the standard dielectric F0 of 0.04. With a SMOOTHNESS_IN_GREEN roughness texture
  // (remixapi_MaterialInfoOpaqueSpecGlossEXT) it is multiplied by the texel's specular level (red). Metal texels keep
  // their albedo as F0. Components are clamped to [0, 1]. Applied while rtx.hostImport.enableMaterialDielectricSpecular
  // is on. Read by a runtime whose QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...) reports revision 1 or
  // later. A flat struct (docs/api-vnext-design.md, section 3.5). Added in 1.10.
  // Revision 2: flags (REMIXAPI_DIELECTRIC_SPECULAR_FLAG_*), 0 in revision 1.
  #define REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY 1u  // the F0 lights highlights only; reflections use at most 0.04
  typedef struct remixapi_MaterialInfoDielectricSpecularEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT
    void*               pNext;
    uint32_t            bodySize;      // 24 for revisions 1 and 2
    uint32_t            revision;      // 2
    remixapi_Float3D    dielectricSpecular;
    uint32_t            flags;         // REMIXAPI_DIELECTRIC_SPECULAR_FLAG_*; revision 1: 0
  } remixapi_MaterialInfoDielectricSpecularEXT;

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. Specular occlusion:
  // how much of the material's reflection survives the small relief its normal map stands for (gaps, pores, cracks),
  // which a path tracer cannot see. occlusionConstant is the share of open directions above the surface (an ambient
  // occlusion value, 1 = none occluded); the runtime turns it into a reduction of F0 (and so of the grazing
  // reflectance) that grows toward grazing view angles and on smoother surfaces. strength scales the effect.
  // A zero field means 1, so a zero-initialised struct has no effect. Applied while rtx.specularOcclusion.enable is
  // on. Read by a runtime whose QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...) reports revision 1 or
  // later; other runtimes ignore it. Revision 2 adds occlusionTexture (hash of a linear texture created via
  // remixapi_CreateTexture; 0 = none), whose red channel multiplies occlusionConstant per pixel. A flat struct
  // (docs/api-vnext-design.md, section 3.5). Added in 1.11; revision 2 added in 1.19.
  typedef struct remixapi_MaterialInfoSpecularOcclusionEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT
    void*               pNext;
    uint32_t            bodySize;      // 24 for revision 1, 32 for revision 2
    uint32_t            revision;      // 1 or 2
    float               occlusionConstant; // [0, 1]; 0 means 1
    float               strength;      // [0, 1]; 0 means 1
    uint32_t            flags;         // reserved, 0
    uint32_t            reserved;      // 0
    // Revision 2 (bodySize >= 32):
    uint64_t            occlusionTexture;  // hash of a texture created through remixapi_CreateTexture; 0 = none
  } remixapi_MaterialInfoSpecularOcclusionEXT;

  // Valid only if remixapi_MaterialInfo contains remixapi_MaterialInfoOpaqueEXT in its pNext chain. OpenPBR Surface
  // inputs for the energy-conserving BSDF (rtx.opaqueMaterial.energyConservingBsdf.mode; docs/RemixApi.md, "OpenPBR
  // material parameters (1.12)"). REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF opts the material in: with the mode "Opt-in
  // materials only" it is shaded by the energy-conserving BSDF, while materials without the flag stay legacy. The other
  // fields apply only where that BSDF shades the material (an opted-in material, or any opaque material with the mode
  // "All opaque materials"); the legacy BSDF ignores them. A field group is read only when its flag is set, so a
  // zero-initialised struct with only REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF is a plain opt-in.
  // The coat itself (weight and roughness) comes from remixapi_MaterialInfoOpaqueClearCoatEXT: chain both for an
  // OpenPBR coat. Without that struct the coat fields here change nothing.
  // Read by a runtime whose QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...) reports revision 1 or later;
  // other runtimes ignore it. A flat struct (docs/api-vnext-design.md, section 3.5). Added in 1.12.
  #define REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF 1u  // shade with the energy-conserving BSDF in "Opt-in materials only"
  #define REMIXAPI_OPEN_PBR_FLAG_SPECULAR     2u  // specularWeight, specularColor and specularIor are set
  #define REMIXAPI_OPEN_PBR_FLAG_COAT         4u  // the coat fields are set
  #define REMIXAPI_OPEN_PBR_FLAG_FUZZ         8u  // the fuzz fields are set
  typedef struct remixapi_MaterialInfoOpenPbrEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT
    void*               pNext;
    uint32_t            bodySize;      // 104 for revision 1
    uint32_t            revision;      // 1
    uint32_t            flags;         // REMIXAPI_OPEN_PBR_FLAG_*
    float               diffuseRoughness; // OpenPBR base_diffuse_roughness, [0, 1]; 0 = Lambert
    // With REMIXAPI_OPEN_PBR_FLAG_SPECULAR (otherwise 1, white, 1.5). The dielectric F0 becomes
    // specularWeight * specularColor * ((specularIor - 1) / (specularIor + 1))^2, clamped to [0, 1]. On a material that
    // can be metal (a metallic constant above 0, a metallic texture, or spec/gloss metalness), a specularColor other than
    // white also tints the Fresnel of its metal texels toward grazing angles (OpenPBR's F82 tint, 8 bits per channel).
    float               specularWeight;   // [0, 1]
    remixapi_Float3D    specularColor;    // linear RGB [0, 1]
    float               specularIor;      // [1, 3]
    // With REMIXAPI_OPEN_PBR_FLAG_COAT (otherwise white, 1.5, 0): OpenPBR coat_color (linear RGB, tints the base seen
    // through the coat), coat_ior ([1, 3]; 0 = 1.5) and coat_darkening ([0, 1]). The coat weight is the clear coat
    // struct's clearCoatWeight times a channel of coatWeightTexture (the OpenPBR coat_weight map) times the roughness
    // ramp. coatWeightTexture is the hash of a texture created through the API (as remixapi_MaterialInfoMappingEXT
    // names textures); 0 = none. coatWeightTextureChannel: 0 R, 1 G, 2 B, 3 A. The ramp reads the base perceptual
    // roughness of each texel: the coat is full at and below coatRoughnessRampMin, none at and above
    // coatRoughnessRampMax, and smooth in between; min >= max (0 and 0) is no ramp. 8-bit precision each.
    remixapi_Float3D    coatColor;
    float               coatIor;
    float               coatDarkening;
    uint64_t            coatWeightTexture;
    uint32_t            coatWeightTextureChannel;
    float               coatRoughnessRampMin;
    float               coatRoughnessRampMax;
    // With REMIXAPI_OPEN_PBR_FLAG_FUZZ (otherwise 0, white, 0.5): OpenPBR fuzz_weight ([0, 1]; 0 = no fuzz),
    // fuzz_color (linear RGB) and fuzz_roughness ([0, 1]). A sheen layer over the coat and the base, for cloth, velvet
    // and dust. 8-bit precision each.
    float               fuzzWeight;
    remixapi_Float3D    fuzzColor;
    float               fuzzRoughness;
    // OpenPBR thin_film_ior, the IOR of the material's thin film ([1, 3], 8-bit precision). It applies where the
    // material has a thin film (remixapi_MaterialInfoOpaqueEXT thinFilmThickness_hasvalue). 0 = the default, 1.5.
    float               thinFilmIor;
    uint32_t            reserved;      // 0
  } remixapi_MaterialInfoOpenPbrEXT;

  typedef struct remixapi_MaterialInfoTranslucentEXT {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_Path       transmittanceTexture;
    float               refractiveIndex;
    remixapi_Float3D    transmittanceColor;
    float               transmittanceMeasurementDistance;
    remixapi_Bool       thinWallThickness_hasvalue;
    float               thinWallThickness_value;
    remixapi_Bool       useDiffuseLayer;
  } remixapi_MaterialInfoTranslucentEXT;

  typedef struct remixapi_MaterialInfoPortalEXT {
    remixapi_StructType sType;
    void*               pNext;
    uint8_t             rayPortalIndex;
    float               rotationSpeed;
  } remixapi_MaterialInfoPortalEXT;

  typedef struct remixapi_MaterialInfo {
    remixapi_StructType sType;
    void*               pNext;
    uint64_t            hash;
    remixapi_Path       albedoTexture;
    remixapi_Path       normalTexture;
    remixapi_Path       tangentTexture;
    remixapi_Path       emissiveTexture;
    float               emissiveIntensity;
    remixapi_Float3D    emissiveColorConstant;
    uint8_t             spriteSheetRow;
    uint8_t             spriteSheetCol;
    uint8_t             spriteSheetFps;
    uint8_t             filterMode;
    uint8_t             wrapModeU;
    uint8_t             wrapModeV;
  } remixapi_MaterialInfo;


  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateMaterial)(
    const remixapi_MaterialInfo*  info,
    remixapi_MaterialHandle*      out_handle);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DestroyMaterial)(
    remixapi_MaterialHandle       handle);

  typedef struct remixapi_HardcodedVertex {
    float    position[3];
    float    normal[3];
    float    texcoord[2];
    uint32_t color;
    uint32_t _pad0;
    uint32_t _pad1;
    uint32_t _pad2;
    uint32_t _pad3;
    uint32_t _pad4;
    uint32_t _pad5;
    uint32_t _pad6;
  } remixapi_HardcodedVertex;

  typedef struct remixapi_MeshInfoSkinning {
    uint32_t                        bonesPerVertex;
    // Each tuple of 'bonesPerVertex' float-s defines a vertex.
    // I.e. the size must be (bonesPerVertex * vertexCount).
    const float*                    blendWeights_values;
    uint32_t                        blendWeights_count;
    // Each tuple of 'bonesPerVertex' uint32_t-s defines a vertex.
    // I.e. the size must be (bonesPerVertex * vertexCount).
    const uint32_t*                 blendIndices_values;
    uint32_t                        blendIndices_count;
  } remixapi_MeshInfoSkinning;

  typedef struct remixapi_MeshInfoSurfaceTriangles {
    const remixapi_HardcodedVertex* vertices_values;
    uint64_t                        vertices_count;
    const uint32_t*                 indices_values;
    uint64_t                        indices_count;
    remixapi_Bool                   skinning_hasvalue;
    remixapi_MeshInfoSkinning       skinning_value;
    remixapi_MaterialHandle         material;
  } remixapi_MeshInfoSurfaceTriangles;

  typedef struct remixapi_MeshInfo {
    remixapi_StructType                      sType;
    void*                                    pNext;
    uint64_t                                 hash;
    const remixapi_MeshInfoSurfaceTriangles* surfaces_values;
    uint32_t                                 surfaces_count;
  } remixapi_MeshInfo;

  // Link into remixapi_MeshInfo::pNext to REPLACE the geometry of a mesh that
  // is already registered under the same hash, instead of the default behavior
  // of ignoring the repeated registration.
  //
  // Intended for CPU-deformed geometry whose topology is fixed but whose vertex
  // positions are rewritten by the host every few frames (e.g. facial morphs
  // for lip sync, blinks, and expressions). Re-using the hash is what
  // makes this work: the mesh handle IS the hash, and the handle feeds both
  // ExternalDrawState::computeExternalDrawIdentityHash and the spatial-map hash,
  // so minting a fresh hash per update would hand the scene manager a brand-new
  // object every time -- a new RtInstance with no previous-frame correspondence,
  // i.e. no motion vectors and no denoiser history (ghosting).
  //
  // On refresh, the runtime carries the previous registration's topology and
  // layout hashes over to the new surfaces and leaves only VertexPosition fresh.
  // DrawCallCache therefore keeps the same BlasEntry (it buckets on
  // TopologicalHash) and processGeometryInfo resolves to kUpdateBVH, which
  // ping-pongs the history buffers and populates previousPositionBuffer --
  // giving the morph correct motion vectors rather than merely stable ones.
  //
  // The refresh is ignored (falls back to leaving the existing mesh alone) if no
  // mesh is registered under the hash, or if the surface count differs from the
  // registered one -- a changed surface count is a different mesh, not a morph.
  typedef struct remixapi_MeshInfoRefreshGeometryEXT {
    remixapi_StructType sType;
    void*               pNext;
  } remixapi_MeshInfoRefreshGeometryEXT;

  // The second texture coordinate set of one surface: one coordinate per vertex, in the surface's vertex order.
  // A surface with texcoords_values NULL, or with texcoords_count other than its vertices_count, has no second set.
  typedef struct remixapi_MeshInfoSurfaceSecondaryTexcoord {
    const remixapi_Float2D* texcoords_values;
    uint64_t                texcoords_count;
  } remixapi_MeshInfoSurfaceSecondaryTexcoord;

  // Link into remixapi_MeshInfo::pNext to give the mesh a second texture coordinate set, which the layers of
  // remixapi_MaterialInfoOpaqueDetailLayersEXT read. surfaces_values[i] belongs to remixapi_MeshInfo::surfaces_values[i].
  // Surfaces past surfaces_count have no second set. The coordinates are not transformed by the material's texture
  // transform. The set is interpolated with the hit like the first one, and a mesh without it costs nothing extra.
  // Check remixapi_GetSecondaryTexcoordVersion() before relying on it: a runtime that predates it ignores the struct.
  // See documentation/SecondaryTexcoordLayers.md.
  typedef struct remixapi_MeshInfoSecondaryTexcoordEXT {
    remixapi_StructType                              sType;   // REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT
    void*                                            pNext;
    const remixapi_MeshInfoSurfaceSecondaryTexcoord* surfaces_values;
    uint32_t                                         surfaces_count;
  } remixapi_MeshInfoSecondaryTexcoordEXT;
  // Returns the supported revision of remixapi_MeshInfoSecondaryTexcoordEXT and the detail layers (currently 2).
  // Revision 1 has remixapi_MeshInfoSecondaryTexcoordEXT and remixapi_MaterialInfoOpaqueDetailLayersEXT.
  // Revision 2 adds remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT.
  // Optional named export; absent on older runtimes.
  typedef uint32_t(REMIXAPI_PTR* PFN_remixapi_GetSecondaryTexcoordVersion)(void);
  REMIXAPI uint32_t REMIXAPI_CALL remixapi_GetSecondaryTexcoordVersion(void);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateMesh)(
    const remixapi_MeshInfo*  info,
    remixapi_MeshHandle*      out_handle);

  // Batched variant of CreateMesh: deep-copies the provided info and defers
  // DXVK buffer allocation / asset-replacer registration to the next render
  // thread flush point (DrawInstance, Present, AutoInstancePersistentLights).
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateMeshBatched)(
    const remixapi_MeshInfo*  info,
    remixapi_MeshHandle*      out_handle);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DestroyMesh)(
    remixapi_MeshHandle       handle);



  typedef enum remixapi_CameraType {
    REMIXAPI_CAMERA_TYPE_WORLD,
    REMIXAPI_CAMERA_TYPE_SKY,
    REMIXAPI_CAMERA_TYPE_VIEW_MODEL,
  } remixapi_CameraType;

  typedef enum remixapi_UIState {
      REMIXAPI_UI_STATE_NONE = 0,
      REMIXAPI_UI_STATE_BASIC = 1,
      REMIXAPI_UI_STATE_ADVANCED = 2
  } remixapi_UIState;

  REMIXAPI remixapi_UIState REMIXAPI_CALL remixapi_GetUIState(void);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetUIState(remixapi_UIState state);

  typedef struct remixapi_CameraInfoParameterizedEXT {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_Float3D    position;
    remixapi_Float3D    forward;
    remixapi_Float3D    up;
    remixapi_Float3D    right;
    float               fovYInDegrees;
    float               aspect;
    float               nearPlane;
    float               farPlane;
  } remixapi_CameraInfoParameterizedEXT;

  // Remix Plus scene interface. Chain on remixapi_CameraInfo for the
  // main camera: frame events the host knows and the runtime would otherwise have to guess.
  //   CAMERA_CUT / HISTORY_INVALID: temporal history (denoiser, upscaler, ReSTIR) restarts this frame. The scene
  //     is never cleared for it.
  //   ORIGIN_SHIFT: every render-space position moved by originShift this frame (new = old + originShift), because
  //     the host moved its render origin. The camera history is shifted with it, so the move is neither camera
  //     motion nor a camera cut. (Retained instances follow the origin given to DrawRetainedInstances.)
  // A runtime that predates the struct ignores it.
  #define REMIXAPI_CAMERA_FRAME_EVENT_CAMERA_CUT      0x1u
  #define REMIXAPI_CAMERA_FRAME_EVENT_HISTORY_INVALID 0x2u
  #define REMIXAPI_CAMERA_FRAME_EVENT_ORIGIN_SHIFT    0x8u
  typedef struct remixapi_CameraInfoFrameEventsEXT {
    remixapi_StructType sType;
    void*               pNext;
    uint32_t            flags;        // REMIXAPI_CAMERA_FRAME_EVENT_*
    remixapi_Float3D    originShift;  // ORIGIN_SHIFT only
  } remixapi_CameraInfoFrameEventsEXT;

  // Remix Plus scene interface. Chain on remixapi_MeshInfo or remixapi_MaterialInfo: the asset
  // key mods, captures and caches use for this asset instead of the default (the mesh hash / the material's runtime
  // content hash), and aliases, the keys older host versions produced, so mods made against them keep matching.
  // Replacements are looked up by key, then by each alias in order, then by the default. 0 is never a key.
  // assetName is optional (logs, captures). A runtime that predates the struct ignores it.
  // Chained on remixapi_LightInfo (CreateLight, CreateLightBatched, UpdateLightDefinition), it is the key of the
  // light's light_<key> replacement, looked up before the light's hash. The bridge does not forward it on lights.
  typedef struct remixapi_AssetKeyEXT {
    remixapi_StructType sType;
    void*               pNext;
    uint64_t            key;
    const uint64_t*     aliases_values;
    uint32_t            aliases_count;
    const char*         assetName;
  } remixapi_AssetKeyEXT;

  typedef struct remixapi_CameraInfo {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_CameraType type;
    float               view[4][4];
    float               projection[4][4];
  } remixapi_CameraInfo;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetupCamera)(
    const remixapi_CameraInfo* info);

  typedef struct remixapi_CameraMediumInfo {
    remixapi_StructType     sType;
    void*                   pNext;
    remixapi_MaterialHandle medium;
  } remixapi_CameraMediumInfo;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetCameraMediumMaterial)(
    const remixapi_CameraMediumInfo* info);



#define REMIXAPI_INSTANCE_INFO_MAX_BONES_COUNT 256

  typedef struct remixapi_InstanceInfoBoneTransformsEXT {
      remixapi_StructType       sType;
      void*                     pNext;
      const remixapi_Transform* boneTransforms_values;
      uint32_t                  boneTransforms_count;
  } remixapi_InstanceInfoBoneTransformsEXT;

  typedef struct remixapi_InstanceInfoBlendEXT {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_Bool       alphaTestEnabled;
    uint8_t             alphaTestReferenceValue;
    uint32_t            alphaTestCompareOp;
    remixapi_Bool       alphaBlendEnabled;
    uint32_t            srcColorBlendFactor;
    uint32_t            dstColorBlendFactor;
    uint32_t            colorBlendOp;
    uint32_t            textureColorArg1Source;
    uint32_t            textureColorArg2Source;
    uint32_t            textureColorOperation;
    uint32_t            textureAlphaArg1Source;
    uint32_t            textureAlphaArg2Source;
    uint32_t            textureAlphaOperation;
    uint32_t            tFactor;
    remixapi_Bool       isTextureFactorBlend;
    uint32_t            srcAlphaBlendFactor;
    uint32_t            dstAlphaBlendFactor;
    uint32_t            alphaBlendOp;
    uint32_t            writeMask;
    remixapi_Bool       isVertexColorBakedLighting;
  } remixapi_InstanceInfoBlendEXT;

  typedef struct remixapi_InstanceInfoObjectPickingEXT {
    remixapi_StructType            sType;
    void*                          pNext;
    // A value to write for 'RequestObjectPicking'
    uint32_t                       objectPickingValue;
  } remixapi_InstanceInfoObjectPickingEXT;

  // Bit values match upstream NVIDIA dxvk-remix exactly. These are a published
  // ABI contract — do NOT reorder or reassign. The C<->internal mapping is
  // by name in toRtCategories(), so the bit values need not follow the internal
  // InstanceCategories order.
  typedef enum remixapi_InstanceCategoryBit {
    REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI                  = 1 << 0,
    REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_MATTE               = 1 << 1,
    REMIXAPI_INSTANCE_CATEGORY_BIT_SKY                       = 1 << 2,
    REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE                    = 1 << 3,
    REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_LIGHTS             = 1 << 4,
    REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ANTI_CULLING       = 1 << 5,
    REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_MOTION_BLUR        = 1 << 6,
    REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_OPACITY_MICROMAP   = 1 << 7,
    REMIXAPI_INSTANCE_CATEGORY_BIT_HIDDEN                    = 1 << 8,
    REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE                  = 1 << 9,
    REMIXAPI_INSTANCE_CATEGORY_BIT_BEAM                      = 1 << 10,
    REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_STATIC              = 1 << 11,
    REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_DYNAMIC             = 1 << 12,
    REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_SINGLE_OFFSET       = 1 << 13,
    REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_NO_OFFSET           = 1 << 14,
    REMIXAPI_INSTANCE_CATEGORY_BIT_ALPHA_BLEND_TO_CUTOUT     = 1 << 15,
    REMIXAPI_INSTANCE_CATEGORY_BIT_TERRAIN                   = 1 << 16,
    REMIXAPI_INSTANCE_CATEGORY_BIT_ANIMATED_WATER            = 1 << 17,
    REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_MODEL = 1 << 18,
    REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_BODY  = 1 << 19,
    REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_BAKED_LIGHTING     = 1 << 20,
    REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ALPHA_CHANNEL      = 1 << 21,
    // Deprecated. Reserved for API compatibility and ignored by the runtime.
    REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_TRANSPARENCY_LAYER = 1 << 22,
    REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE_EMITTER          = 1 << 23,
    REMIXAPI_INSTANCE_CATEGORY_BIT_SMOOTH_NORMALS            = 1 << 24,
    REMIXAPI_INSTANCE_CATEGORY_BIT_HAIR_CARDS                = 1 << 25,
    REMIXAPI_INSTANCE_CATEGORY_BIT_VIEW_MODEL                = 1 << 26,
    // Hides the visible repetition of the instance's textures (rtx.hexTiling). Ignored before version 1.13. Upstream
    // assigns its bits upward, so this one leaves the bits from 27 free for it.
    REMIXAPI_INSTANCE_CATEGORY_BIT_HEX_TILING                = 1 << 30,
  } remixapi_InstanceCategoryBit;

  typedef uint32_t remixapi_InstanceCategoryFlags;


  typedef struct remixapi_AnimatedFloat1D {
    float*     pData;
    uint32_t   numberElements;
  } remixapi_AnimatedFloat1D;
  
  typedef struct remixapi_AnimatedFloat2D {
    remixapi_Float2D*   pData;
    uint32_t            numberElements;
  } remixapi_AnimatedFloat2D;
  
  typedef struct remixapi_AnimatedFloat3D {
    remixapi_Float3D*   pData;
    uint32_t            numberElements;
  } remixapi_AnimatedFloat3D;

  typedef struct remixapi_AnimatedFloat4D {
    remixapi_Float4D*   pData;
    uint32_t            numberElements;
  } remixapi_AnimatedFloat4D;


  // New particle system struct with animated curve support
  typedef struct remixapi_InstanceInfoParticleSystemEXT {
    remixapi_StructType sType;
    void*               pNext;
    uint32_t            maxNumParticles;
    remixapi_Bool       useTurbulence;
    remixapi_Bool       alignParticlesToVelocity;
    remixapi_Bool       useSpawnTexcoords;
    remixapi_Bool       enableCollisionDetection;
    remixapi_Bool       enableMotionTrail;
    remixapi_Bool       hideEmitter;
    remixapi_Bool       restrictVelocityX;
    remixapi_Bool       restrictVelocityY;
    remixapi_Bool       restrictVelocityZ;
    remixapi_AnimatedFloat4D   minColor;
    remixapi_AnimatedFloat4D   maxColor;
    remixapi_AnimatedFloat1D   minRotationSpeed;
    remixapi_AnimatedFloat1D   maxRotationSpeed;
    remixapi_AnimatedFloat2D   minSize;
    remixapi_AnimatedFloat2D   maxSize;
    remixapi_AnimatedFloat3D   maxVelocity;
    remixapi_Float3D    attractorPosition;
    float               minTimeToLive;
    float               maxTimeToLive;
    float               initialVelocityFromNormal;
    float               initialVelocityConeAngleDegrees;
    float               dragCoefficient;
    float               initialRotationDeviationDegrees;
    float               gravityForce;
    float               turbulenceFrequency;
    float               turbulenceForce;
    float               spawnRatePerSecond;
    float               collisionThickness;
    float               collisionRestitution;
    float               motionTrailMultiplier;
    float               initialVelocityFromMotion;
    float               spawnBurstDuration;
    float               attractorRadius;
    float               attractorForce;
    uint8_t             billboardType;
    uint8_t             spriteSheetMode;
    uint8_t             collisionMode;
    uint8_t             randomFlipAxis;
  } remixapi_InstanceInfoParticleSystemEXT;

  typedef struct remixapi_InstanceInfoGpuInstancingEXT {
    remixapi_StructType       sType;
    void*                     pNext;
    const remixapi_Transform* instanceTransforms_values;
    uint32_t                  instanceTransforms_count;
  } remixapi_InstanceInfoGpuInstancingEXT;

  typedef struct remixapi_InstanceInfo {
    remixapi_StructType            sType;
    void*                          pNext;
    remixapi_InstanceCategoryFlags categoryFlags;
    remixapi_MeshHandle            mesh;
    remixapi_Transform             transform;
    remixapi_Bool                  doubleSided;
  } remixapi_InstanceInfo;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DrawInstance)(
    const remixapi_InstanceInfo* info);


  typedef struct remixapi_LightInfoLightShaping {
    // The direction the Light Shaping is pointing in. Must be normalized.
    remixapi_Float3D               direction;
    float                          coneAngleDegrees;
    float                          coneSoftness;
    float                          focusExponent;
  } remixapi_LightInfoLightShaping;

  typedef struct remixapi_LightInfoSphereEXT {
    remixapi_StructType            sType;
    void*                          pNext;
    remixapi_Float3D               position;
    float                          radius;
    remixapi_Bool                  shaping_hasvalue;
    remixapi_LightInfoLightShaping shaping_value;
    float                          volumetricRadianceScale;
  } remixapi_LightInfoSphereEXT;

  // Values of remixapi_LightInfoGoboEXT::wrapMode: what the gobo projects outside its image.
  #define REMIXAPI_LIGHT_GOBO_WRAP_CLAMP  0u // Black.
  #define REMIXAPI_LIGHT_GOBO_WRAP_REPEAT 1u // The image tiles.
  #define REMIXAPI_LIGHT_GOBO_WRAP_MIRROR 2u // The image tiles, every other copy flipped.
  #define REMIXAPI_LIGHT_GOBO_WRAP_EXTEND 3u // The edge texels continue.

  // Chain on the remixapi_LightInfo of a sphere light (remixapi_LightInfoSphereEXT) to project a texture (a gobo) from
  // the light along its shaping direction, as the USD gobo attributes of documentation/LightGobos.md do. The light
  // needs shaping, or the gobo is ignored. Other fields left zero keep the default of their USD attribute.
  // A flat struct (docs/api-vnext-design.md, section 3.5). CreateLight and UpdateLightDefinition read it; the 32-bit
  // bridge does not carry it yet.
  typedef struct remixapi_LightInfoGoboEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT
    void*               pNext;
    uint32_t            bodySize;      // 48 for revision 1
    uint32_t            revision;      // 1
    // The hash of a texture created with CreateTexture or imported, as the material "0x<hash>" paths name it.
    // The light renders without its gobo until a texture with this hash exists and is resident.
    uint64_t            textureHash;
    // The direction the top of the image faces, across the shaping direction. Zero uses the world up axis.
    remixapi_Float3D    up;
    // The full angle the longer side of the image spans, in degrees. Zero uses twice the shaping cone angle.
    float               fovDegrees;
    // Turns the image around the shaping direction, counterclockwise as seen from the light, in degrees.
    float               rotationDegrees;
    // REMIXAPI_LIGHT_GOBO_WRAP_*.
    uint32_t            wrapMode;
    // Projects the inverse of the image.
    remixapi_Bool       invert;
    // Takes the image from the texture's alpha channel instead of its color.
    remixapi_Bool       useAlpha;
  } remixapi_LightInfoGoboEXT;

  // Chain on the remixapi_LightInfo of any analytical light (sphere, rect, disk, cylinder, distant or USD) to scale the
  // light that it adds at the secondary vertices of a path, the light that has bounced off at least one surface.
  // The surfaces the camera sees directly, and those it sees in mirror-like reflections and through clear glass (primary
  // surface replacement), keep the light's full direct light. Surfaces seen in other reflections, such as a rough floor's,
  // get the scaled light. 0 gives a light that adds no bounce light, 1 is the light's normal bounce light. A light without the struct uses 1. Dome lights ignore it.
  // Read by a runtime whose QueryStructSupport(REMIXAPI_FUNCTION_CREATE_LIGHT, ...) reports revision 1 or later;
  // other runtimes ignore it. CreateLight, CreateLightBatched and UpdateLightDefinition read it; the 32-bit bridge does
  // not carry it yet. A flat struct (docs/api-vnext-design.md, section 3.5). Added in 1.19.
  typedef struct remixapi_LightInfoIndirectEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT
    void*               pNext;
    uint32_t            bodySize;      // 16 for revision 1
    uint32_t            revision;      // 1
    // The factor on the light's bounce light, from 0 to 65504. Negative or non-finite values fail the call.
    float               indirectRadianceScale;
    uint32_t            reserved;      // 0
  } remixapi_LightInfoIndirectEXT;

  typedef struct remixapi_LightInfoRectEXT {
    remixapi_StructType            sType;
    void*                          pNext;
    remixapi_Float3D               position;
    // The X axis of the Rect Light. Must be normalized and orthogonal to the Y and direction axes.
    remixapi_Float3D               xAxis;
    float                          xSize;
    // The Y axis of the Rect Light. Must be normalized and orthogonal to the X and direction axes.
    remixapi_Float3D               yAxis;
    float                          ySize;
    // The direction the Rect Light is pointing in, should match the Shaping direction if present.
    // Must be normalized and orthogonal to the X and Y axes.
    remixapi_Float3D               direction;
    remixapi_Bool                  shaping_hasvalue;
    remixapi_LightInfoLightShaping shaping_value;
    float                          volumetricRadianceScale;
  } remixapi_LightInfoRectEXT;

  typedef struct remixapi_LightInfoDiskEXT {
    remixapi_StructType            sType;
    void*                          pNext;
    remixapi_Float3D               position;
    // The X axis of the Disk Light. Must be normalized and orthogonal to the Y and direction axes.
    remixapi_Float3D               xAxis;
    float                          xRadius;
    // The Y axis of the Disk Light. Must be normalized and orthogonal to the X and direction axes.
    remixapi_Float3D               yAxis;
    float                          yRadius;
    // The direction the Disk Light is pointing in, should match the Shaping direction if present
    // Must be normalized and orthogonal to the X and Y axes.
    remixapi_Float3D               direction;
    remixapi_Bool                  shaping_hasvalue;
    remixapi_LightInfoLightShaping shaping_value;
    float                          volumetricRadianceScale;
  } remixapi_LightInfoDiskEXT;

  typedef struct remixapi_LightInfoCylinderEXT {
    remixapi_StructType            sType;
    void*                          pNext;
    remixapi_Float3D               position;
    float                          radius;
    // The "center" axis of the Cylinder Light. Must be normalized.
    remixapi_Float3D               axis;
    float                          axisLength;
    float                          volumetricRadianceScale;
  } remixapi_LightInfoCylinderEXT;

  typedef struct remixapi_LightInfoDistantEXT {
    remixapi_StructType             sType;
    void*                           pNext;
    // The direction the Distant Light is pointing in. Must be normalized.
    remixapi_Float3D                direction;
    float                           angularDiameterDegrees;
    float                           volumetricRadianceScale;
  } remixapi_LightInfoDistantEXT;

  typedef struct remixapi_LightInfoDomeEXT {
    remixapi_StructType             sType;
    void*                           pNext;
    remixapi_Transform              transform;
    remixapi_Path                   colorTexture;
  } remixapi_LightInfoDomeEXT;

  // Attachable to remixapi_LightInfo.
  // If attached, 'remixapi_LightInfo::radiance' is ignored.
  // Any other attached 'remixapi_LightInfo*EXT' are ignored.
  // Most fields correspond to a usd token. Set to null, if no value.
  typedef struct remixapi_LightInfoUSDEXT {
    remixapi_StructType             sType;
    void*                           pNext;
    remixapi_StructType             lightType;
    remixapi_Transform              transform;
    const float*                    pRadius;                  // "radius"
    const float*                    pWidth;                   // "width"
    const float*                    pHeight;                  // "height"
    const float*                    pLength;                  // "length"
    const float*                    pAngleRadians;            // "angle"
    const remixapi_Bool*            pEnableColorTemp;         // "enableColorTemperature"
    const remixapi_Float3D*         pColor;                   // "color"
    const float*                    pColorTemp;               // "colorTemperature"
    const float*                    pExposure;                // "exposure"
    const float*                    pIntensity;               // "intensity"
    const float*                    pConeAngleRadians;        // "shaping:cone:angle"
    const float*                    pConeSoftness;            // "shaping:cone:softness"
    const float*                    pFocus;                   // "shaping:focus"
    const float*                    pVolumetricRadianceScale; // "volumetric_radiance_scale"
  } remixapi_LightInfoUSDEXT;

  typedef struct remixapi_LightInfo {
    remixapi_StructType             sType;
    void*                           pNext;
    uint64_t                        hash;
    remixapi_Float3D                radiance;
    remixapi_Bool                   isDynamic;
    remixapi_Bool                   ignoreViewModel;
  } remixapi_LightInfo;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateLight)(
    const remixapi_LightInfo* info,
    remixapi_LightHandle*     out_handle);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateLightBatched)(
    const remixapi_LightInfo* info,
    remixapi_LightHandle*     out_handle);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DestroyLight)(
    remixapi_LightHandle      handle);


  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DrawLightInstance)(
    remixapi_LightHandle      lightHandle);


  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetConfigVariable)(
    const char*               key,
    const char*               value);

  // Plugin-injected game-state write. Stores `value` under `key` in a
  // runtime-owned, thread-safe string/string map that graph components
  // (GameValueReadBool / GameValueReadNumber) read by name.
  //
  // Keys are chosen by the plugin; Remix does not validate or namespace them.
  // The store survives Shutdown / re-init, so callers do not have to
  // re-populate their state across device resets.
  //
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS on a null or empty key,
  // REMIXAPI_ERROR_CODE_SUCCESS otherwise.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetGameValue)(
    const char*               key,
    const char*               value);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetGameValue(
    const char*               key,
    const char*               value);

  // Plugin-driven game-state read. Looks up `key` in the runtime-owned
  // thread-safe string/string map populated by remixapi_SetGameValue and graph
  // components.
  //
  // Returns:
  //   REMIXAPI_ERROR_CODE_SUCCESS — read attempt completed (whether or not the
  //     key existed). The caller checks *out_actual_size == 0 to detect missing
  //     keys, and compares it against in_buffer_size to detect buffer
  //     truncation.
  //   REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS — null/empty key, null
  //     out_actual_size, or in_buffer_size > 0 with null out_buffer.
  //
  // On success when the key exists:
  //   *out_actual_size = strlen(value) + 1 (incl. null terminator)
  //   if in_buffer_size >= *out_actual_size: out_buffer is filled with value + '\0'
  //   if in_buffer_size <  *out_actual_size: out_buffer is left untouched
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_GetGameValue)(
    const char* key,
    char*       out_buffer,
    uint32_t    in_buffer_size,
    uint32_t*   out_actual_size);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_GetGameValue(
    const char* key,
    char*       out_buffer,
    uint32_t    in_buffer_size,
    uint32_t*   out_actual_size);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_AddTextureHash)(
    const char* textureCategory,
    const char* textureHash);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_RemoveTextureHash)(
    const char* textureCategory,
    const char* textureHash);

  typedef struct remixapi_PresentInfo {
    remixapi_StructType       sType;
    void*                     pNext;
    remixapi_HWND             hwndOverride; // Can be NULL
  } remixapi_PresentInfo;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_Present)(const remixapi_PresentInfo* info);

  // Optional frame-boundary callbacks (mirrors bridge API semantics)
  typedef void (REMIXAPI_PTR* PFN_remixapi_BridgeCallback)(void);
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_RegisterCallbacks)(
    PFN_remixapi_BridgeCallback beginSceneCallback,
    PFN_remixapi_BridgeCallback endSceneCallback,
    PFN_remixapi_BridgeCallback presentCallback);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_RegisterCallbacks(
    PFN_remixapi_BridgeCallback beginSceneCallback,
    PFN_remixapi_BridgeCallback endSceneCallback,
    PFN_remixapi_BridgeCallback presentCallback);

  // Internal helper to auto-instance persistent external API lights once per frame
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_AutoInstancePersistentLights)(void);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_AutoInstancePersistentLights(void);

  // Queue a definition update for an existing analytical light. Applied safely each frame.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_UpdateLightDefinition)(
    remixapi_LightHandle handle,
    const remixapi_LightInfo* info);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateLightDefinition(
    remixapi_LightHandle handle,
    const remixapi_LightInfo* info);

  typedef void (REMIXAPI_PTR* PFN_remixapi_pick_RequestObjectPickingUserCallback)(
    const uint32_t*           objectPickingValues_values,
    uint32_t                  objectPickingValues_count,
    void*                     callbackUserData);

  // Invokes 'callback' on a successful readback of 'remixapi_InstanceInfoObjectPickingEXT::objectPickingValue'
  // of objects that are drawn in the 'pixelRegion'. 'pixelRegion' specified relative to the output size,
  // not render size. 'callback' can be invoked from any thread.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_pick_RequestObjectPicking)(
    const remixapi_Rect2D*                              pixelRegion,
    PFN_remixapi_pick_RequestObjectPickingUserCallback  callback,
    void*                                               callbackUserData);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_pick_HighlightObjects)(
    const uint32_t*           objectPickingValues_values,
    uint32_t                  objectPickingValues_count,
    uint8_t                   colorR,
    uint8_t                   colorG,
    uint8_t                   colorB);



  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_dxvk_CreateD3D9)(
    remixapi_Bool       editorModeEnabled,
    IDirect3D9Ex**      out_pD3D9);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_dxvk_RegisterD3D9Device)(
    IDirect3DDevice9Ex* d3d9Device);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_dxvk_GetExternalSwapchain)(
    uint64_t*           out_vkImage,
    uint64_t*           out_vkSemaphoreRenderingDone,
    uint64_t*           out_vkSemaphoreResumeSemaphore);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_dxvk_GetSharedD3D11TextureHandle)(
    void**    out_sharedHandle,
    uint32_t* out_width,
    uint32_t* out_height);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_dxvk_GetVkImage)(
    IDirect3DSurface9*  source,
    uint64_t*           out_vkImage);

  typedef enum remixapi_dxvk_CopyRenderingOutputType {
    REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_FINAL_COLOR = 0,
    REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_DEPTH = 1,
    REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_NORMALS = 2,
    REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_OBJECT_PICKING = 3,
    REMIXAPI_DXVK_COPY_RENDERING_OUTPUT_TYPE_GUI = 4,
  } remixapi_dxvk_CopyRenderingOutputType;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_dxvk_CopyRenderingOutput)(
    IDirect3DSurface9*                    destination,
    remixapi_dxvk_CopyRenderingOutputType type);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_dxvk_SetDefaultOutput)(
    remixapi_dxvk_CopyRenderingOutputType type,
    const remixapi_Float4D* color);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_dxvk_GetTextureHash)(
    IDirect3DTexture9* texture,
    uint64_t*          out_hash);


  // Texture upload API
  // The values are this enum's own. Each names the VkFormat in its comment, but BC3 and BC5 do not have that VkFormat's
  // value (135, 136 and 139 are BC2_UNORM, BC2_SRGB and BC4_UNORM in Vulkan). Other formats, BC1 with alpha, BC2, BC4,
  // BC5_SNORM and BC6H among them, go through remixapi_TextureInfoHostImportEXT::vkFormat, and QueryFormatSupport with
  // REMIXAPI_FORMAT_USE_TEXTURE says which ones a runtime takes.
  typedef enum remixapi_Format {
    REMIXAPI_FORMAT_R8G8B8A8_UNORM = 37,   // VK_FORMAT_R8G8B8A8_UNORM
    REMIXAPI_FORMAT_R8G8B8A8_SRGB = 43,    // VK_FORMAT_R8G8B8A8_SRGB
    REMIXAPI_FORMAT_B8G8R8A8_UNORM = 44,   // VK_FORMAT_B8G8R8A8_UNORM
    REMIXAPI_FORMAT_B8G8R8A8_SRGB = 50,    // VK_FORMAT_B8G8R8A8_SRGB
    REMIXAPI_FORMAT_BC1_RGB_UNORM = 131,   // VK_FORMAT_BC1_RGB_UNORM_BLOCK
    REMIXAPI_FORMAT_BC1_RGB_SRGB = 132,    // VK_FORMAT_BC1_RGB_SRGB_BLOCK
    REMIXAPI_FORMAT_BC3_UNORM = 135,       // VK_FORMAT_BC3_UNORM_BLOCK (VkFormat value 137)
    REMIXAPI_FORMAT_BC3_SRGB = 136,        // VK_FORMAT_BC3_SRGB_BLOCK (VkFormat value 138)
    REMIXAPI_FORMAT_BC5_UNORM = 139,       // VK_FORMAT_BC5_UNORM_BLOCK (VkFormat value 141; normal maps)
    REMIXAPI_FORMAT_BC7_UNORM = 145,       // VK_FORMAT_BC7_UNORM_BLOCK
    REMIXAPI_FORMAT_BC7_SRGB = 146,        // VK_FORMAT_BC7_SRGB_BLOCK
  } remixapi_Format;

  typedef struct remixapi_TextureInfo {
    remixapi_StructType sType;
    void*               pNext;
    uint64_t            hash;           // Unique identifier for this texture
    uint32_t            width;
    uint32_t            height;
    uint32_t            depth;          // Set to 1 for 2D textures
    uint32_t            mipLevels;      // Set to 1 for no mipmaps
    remixapi_Format     format;
    const void*         data;           // Pointer to pixel data (all mips sequential)
    uint64_t            dataSize;       // Total size in bytes
  } remixapi_TextureInfo;

  // Chain on remixapi_TextureInfo so CreateTexture reproduces what a D3D11
  // import carries (the scene replayer uses it for recorded imports).
  // encoding: REMIXAPI_TEXTURE_ENCODING_*, as for ImportD3D11TextureEx.
  // vkFormat: when nonzero, the VkFormat of the pixel data, overriding format;
  // any 2D sampled format the device supports. flags: REPLACE swaps the image
  // of the live texture registered under hash in place, keeping its
  // texture-table slot, as ReplaceD3D11TextureEx does (created normally when
  // no such texture is live). A runtime that predates this struct ignores it.
  // The data of every mip follows the one before it, each mip's rows of blocks tightly packed, so a BC texture is
  // uploaded as the engine stores it, without decoding. Through the bridge since 1.6.
  #define REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE 0x1u
  typedef struct remixapi_TextureInfoHostImportEXT {
    remixapi_StructType sType;
    void*               pNext;
    uint32_t            encoding;
    uint32_t            vkFormat;
    uint32_t            flags;
  } remixapi_TextureInfoHostImportEXT;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateTexture)(
    const remixapi_TextureInfo* info,
    remixapi_TextureHandle*     out_handle);

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DestroyTexture)(
    remixapi_TextureHandle      handle);

  // Optional named exports; the versioned Interface table is unchanged.
  // Prepare on the source D3D11 immediate-context thread, outside deferred
  // recording. Only IMMUTABLE or DEFAULT, shader-only, single-layer 2D images
  // are accepted; later GPU writes to a DEFAULT image reach Remix in order.
  // dxgiFormat selects a compatible typed view. No pixel copies or GPU idle wait.
  // The token retains the image and its device; release it after Import returns.
  // Import queues a read barrier on Remix's shared graphics queue. DestroyTexture
  // retires the registered handle using the existing texture-manager lifetime.
  typedef void* remixapi_D3D11TextureToken;
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_PrepareD3D11Texture)(
    void* texture2D, uint32_t dxgiFormat, remixapi_D3D11TextureToken* out_token);
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ImportD3D11Texture)(
    remixapi_D3D11TextureToken token, uint64_t hash, remixapi_TextureHandle* out_handle);
  typedef void(REMIXAPI_PTR* PFN_remixapi_ReleaseD3D11Texture)(remixapi_D3D11TextureToken token);

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_PrepareD3D11Texture(
    void* texture2D, uint32_t dxgiFormat, remixapi_D3D11TextureToken* out_token);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ImportD3D11Texture(
    remixapi_D3D11TextureToken token, uint64_t hash, remixapi_TextureHandle* out_handle);
  REMIXAPI void REMIXAPI_CALL remixapi_ReleaseD3D11Texture(remixapi_D3D11TextureToken token);

  // Import that also names how the image stores its data, so a material using
  // it decodes the host's own encoding instead of the host converting pixels.
  // An encoding only affects the material slot it is meaningful for.
  #define REMIXAPI_TEXTURE_ENCODING_NONE                0u
  #define REMIXAPI_TEXTURE_ENCODING_NORMAL_TANGENT_XY   1u  // normal: unsigned X/Y, Z rebuilt
  #define REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_RED   2u  // roughness = 1 - red
  #define REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_GREEN 3u  // roughness = 1 - green
  // With a SMOOTHNESS_IN_* roughness texture, the opaque material's
  // roughnessConstant is the lower bound applied to the decoded roughness.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ImportD3D11TextureEx)(
    remixapi_D3D11TextureToken token, uint64_t hash, uint32_t encoding, remixapi_TextureHandle* out_handle);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ImportD3D11TextureEx(
    remixapi_D3D11TextureToken token, uint64_t hash, uint32_t encoding, remixapi_TextureHandle* out_handle);

  // Prepare that also caps the imported mip chain: mips larger than
  // maxDimension texels on their longest side are left out, so Remix starts
  // at the first mip that fits (Remix's copy then holds only those mips).
  // 0 imports the full chain, as PrepareD3D11Texture does. A single-mip image
  // is never cut. The runtime option rtx.hostImport.maxCopiedTextureDimension,
  // when set, applies on top as a second cap.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_PrepareD3D11TextureEx)(
    void* texture2D, uint32_t dxgiFormat, uint32_t maxDimension, remixapi_D3D11TextureToken* out_token);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_PrepareD3D11TextureEx(
    void* texture2D, uint32_t dxgiFormat, uint32_t maxDimension, remixapi_D3D11TextureToken* out_token);

  // Host settings: a host (game plugin) exposes its own options as live
  // controls in the developer menu's "Host Settings" tab. Optional named
  // exports; the versioned Interface table is unchanged. Probe with
  // GetProcAddress(dll, "remixapi_RegisterHostSetting").
  //
  // Every value is a double: BOOL 0/1, INT/ENUM an integral value, FLOAT as
  // is, ACTION a click counter the menu increments (a button). The runtime
  // stores the value; the menu edits it. The host reads
  // remixapi_GetHostSettingsGeneration() once per frame (an atomic load) and
  // only re-reads values when it changed. All functions are thread-safe and
  // may be called from any thread.
  typedef enum remixapi_HostSettingType {
    REMIXAPI_HOST_SETTING_TYPE_BOOL   = 0,
    REMIXAPI_HOST_SETTING_TYPE_INT    = 1,
    REMIXAPI_HOST_SETTING_TYPE_FLOAT  = 2,
    REMIXAPI_HOST_SETTING_TYPE_ENUM   = 3,  // value indexes enumLabels
    REMIXAPI_HOST_SETTING_TYPE_ACTION = 4,  // button; value counts clicks
  } remixapi_HostSettingType;

  // Shown as "(restart)"; highlighted once the value differs from the
  // value registered at startup.
  #define REMIXAPI_HOST_SETTING_FLAG_REQUIRES_RESTART 0x1u
  // Drawn disabled; the host may still update it with SetHostSettingValue.
  #define REMIXAPI_HOST_SETTING_FLAG_READ_ONLY        0x2u
  // Also shown in the user menu (Alt+X), under Game Settings.
  #define REMIXAPI_HOST_SETTING_FLAG_USER_MENU        0x4u

  typedef struct remixapi_HostSettingInfo {
    uint32_t                 structSize;    // sizeof(remixapi_HostSettingInfo)
    const char*              key;           // stable unique id (required)
    const char*              label;         // NULL = key
    const char*              section;       // group header; NULL = "General"
    const char*              tooltip;       // optional
    remixapi_HostSettingType type;
    uint32_t                 flags;         // REMIXAPI_HOST_SETTING_FLAG_*
    double                   minValue;      // INT/FLOAT range; min >= max = unbounded
    double                   maxValue;
    double                   step;          // drag speed; 0 = derived from the range
    double                   defaultValue;  // target of the reset button
    double                   currentValue;  // the host's live value
    const char* const*       enumLabels;    // ENUM: labels of values 0..enumCount-1
    uint32_t                 enumCount;
  } remixapi_HostSettingInfo;

  typedef uint32_t remixapi_HostSettingHandle;  // 0 = invalid

  // Strings are copied. Registering an existing key replaces its metadata and
  // value and returns the same handle.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_RegisterHostSetting)(
    const remixapi_HostSettingInfo* info, remixapi_HostSettingHandle* out_handle);
  typedef uint64_t(REMIXAPI_PTR* PFN_remixapi_GetHostSettingsGeneration)(void);
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_GetHostSettingValue)(
    remixapi_HostSettingHandle handle, double* out_value);
  // Host-side write (e.g. to reflect a clamp); does not bump the generation.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetHostSettingValue)(
    remixapi_HostSettingHandle handle, double value);
  // Drop every registered setting (host shutdown); invalidates all handles.
  typedef void(REMIXAPI_PTR* PFN_remixapi_ClearHostSettings)(void);

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_RegisterHostSetting(
    const remixapi_HostSettingInfo* info, remixapi_HostSettingHandle* out_handle);
  REMIXAPI uint64_t REMIXAPI_CALL remixapi_GetHostSettingsGeneration(void);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_GetHostSettingValue(
    remixapi_HostSettingHandle handle, double* out_value);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetHostSettingValue(
    remixapi_HostSettingHandle handle, double value);
  REMIXAPI void REMIXAPI_CALL remixapi_ClearHostSettings(void);

  // Exported only by the 32-bit bridge client, where GetHostSettingsGeneration and GetHostSettingValue each wait for
  // the server. The runtime does not export it.
  // Writes the current generation to *out_generation. When it differs from last_generation, out_values[i] gets the
  // value of handles[i], or NaN for a handle the runtime does not know. Otherwise out_values is left as it is.
  // An unchanged generation is answered without waiting, from the copy that the server publishes at each Present.
  // A last_generation of ~0 always reads the values.
  // Returns REMIXAPI_ERROR_CODE_GENERAL_FAILURE when the server's runtime has no host settings.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_PollHostSettings)(
    uint64_t last_generation, uint64_t* out_generation, double* out_values,
    const remixapi_HostSettingHandle* handles, uint32_t count);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_PollHostSettings(
    uint64_t last_generation, uint64_t* out_generation, double* out_values,
    const remixapi_HostSettingHandle* handles, uint32_t count);

  // Color grading: the grade the tone mapper applies to the linear scene color before the tone curve.
  // Optional named exports; the versioned Interface table is unchanged. Probe with
  // GetProcAddress(dll, "remixapi_SetColorGradePreset") and so on. See docs/RemixApi.md, "Color grading".
  //
  // The grade runs in this order, and the default values below are the neutral grade, which changes nothing:
  //   color = matrix * color                                      matrix: row-major 3x3, identity
  //   color = balance * color (per channel)                       balance: 1, 1, 1
  //   color = lerp(luminance(color), color, saturation)           saturation: 1 (BT.709 luminance)
  //   color = 0.18 * (max(color, 0) / 0.18) ^ contrast            contrast: 1
  // The anchor and the shoulder shape the tone curve after the grade, per channel:
  //   color <= anchor: unchanged                                  anchor: 0.18
  //   above: anchor + range * t / (1 + t * exp(-shoulder / t^2))  shoulder: 0.01
  //   with range = peak - anchor and t = (color - anchor) / range, so the curve rolls off towards the peak.
  // A larger shoulder keeps the curve straight further above the anchor and bends it later and harder.
  // Values are clamped: matrix entries to -4..4, balance to 0..4, saturation to 0..4, contrast to 0.1..4, anchor to
  // 0.01..0.5 and shoulder to 0.001..1. In these ranges the curve rises monotonically and stays below the peak.
  // An anchor or shoulder of exactly 0 takes its default, so a zero-initialized struct gets the standard curve.
  //
  // Presets are files in rtx.tonemap.gradePresetDirectory (default rtx-remix/colorgrade in the game folder), one
  // <name>.conf per preset, plus the built-in presets "None", "Warm Amber" and "Olive Green", which cannot be
  // overwritten. Preset names are matched exactly.
  //
  // A call that sets a new grade blends to it from the grade on screen over blendSeconds (0 = at once), also when a
  // blend is still running. The grade an API call sets stays until the next call, or until the player or rtx.conf
  // picks another preset (rtx.tonemap.gradePreset). Any thread may call these; they take effect at the next frame.
  typedef struct remixapi_ColorGradeEXT {
    remixapi_StructType sType;          // REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT
    void*               pNext;
    uint32_t            version;        // REMIXAPI_COLOR_GRADE_VERSION
    float               matrix[9];      // row-major: matrix[3 * row + column]
    float               balance[3];     // per-channel gain on red, green and blue
    float               saturation;
    float               contrast;
    float               anchor;         // where the tone curve's shoulder starts
    float               shoulder;       // how late and hard the shoulder bends
  } remixapi_ColorGradeEXT;

  #define REMIXAPI_COLOR_GRADE_VERSION 1u

  // Blends to a saved or built-in preset.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS when no preset has that name or blendSeconds is negative.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetColorGradePreset)(const char* name, float blendSeconds);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetColorGradePreset(const char* name, float blendSeconds);

  // Blends to the grade given field by field.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetColorGrade)(
    const remixapi_ColorGradeEXT* grade, float blendSeconds);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetColorGrade(
    const remixapi_ColorGradeEXT* grade, float blendSeconds);

  // Shows a mix of two presets at once, with no blend time: weight 0 is nameA, 1 is nameB, every field interpolated
  // linearly. Call it again as the weight changes, for example over a day or at a doorway.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS when either name is unknown or weight is outside 0..1.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_MixColorGradePresets)(
    const char* nameA, const char* nameB, float weight);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_MixColorGradePresets(
    const char* nameA, const char* nameB, float weight);

  // Writes the grade on screen this frame, part way through a blend included. Set out->sType and out->version.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_GetColorGrade)(remixapi_ColorGradeEXT* out);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_GetColorGrade(remixapi_ColorGradeEXT* out);

  // Saves a preset file in the preset folder, replacing a saved preset of the same name.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a built-in name or a name that is empty or not a valid file
  // name, and REMIXAPI_ERROR_CODE_GENERAL_FAILURE when the file cannot be written.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SaveColorGradePreset)(
    const char* name, const remixapi_ColorGradeEXT* grade);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SaveColorGradePreset(
    const char* name, const remixapi_ColorGradeEXT* grade);

  // Changes a live material's parameters and textures and keeps its handle. An optional named export; the versioned
  // Interface table is unchanged. See docs/RemixApi.md, "UpdateMaterial".
  // info->hash is 0 or the handle. Applied in command-stream order, so it takes effect in the frame it is issued in.
  // Any thread.
  // A change of plain parameters or of textures other than the albedo rebuilds nothing.
  // A change of the alpha test, blend state, opacity, albedo texture, sampler, sprite sheet, displacement, subsurface
  // profile or asset key rebuilds the material's users, and still returns REMIXAPI_ERROR_CODE_SUCCESS.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a bad struct, a handle that is not live, or a change of material
  // type (opaque, translucent, portal), and leaves the material as it was.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_UpdateMaterial)(
    remixapi_MaterialHandle handle, const remixapi_MaterialInfo* info);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateMaterial(
    remixapi_MaterialHandle handle, const remixapi_MaterialInfo* info);

  // Partial texture updates. An optional named export; the versioned Interface table is unchanged.
  // See docs/RemixApi.md, "UpdateTexture".
  typedef struct remixapi_TextureUpdateRect {
    // Position and size at mip 0.
    uint32_t    x;
    uint32_t    y;
    uint32_t    width;
    uint32_t    height;
    // Bytes between the starts of rows. 0 means tightly packed.
    uint32_t    rowPitch;
    // In the texture's own format.
    const void* pixels;
  } remixapi_TextureUpdateRect;

  typedef struct remixapi_TextureUpdateInfo {
    remixapi_TextureHandle            texture;
    const remixapi_TextureUpdateRect* rects_values;
    uint32_t                          rects_count;
  } remixapi_TextureUpdateInfo;

  // Writes rectangles of texture mip 0 and regenerates the lower mips of the changed area. The pixels are copied before
  // the call returns, and the writes apply in command-stream order. Materials, meshes and BLASes are untouched. Any thread.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a null array with a count, a null pixel pointer, a rectangle
  // outside the texture, a row pitch shorter than a row, or a handle CreateTexture did not make or that is not live.
  // Returns REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE for a compressed format, an imported D3D11 texture, or mips in a
  // format the device cannot filter.
  // Any error applies nothing from the batch.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_UpdateTexture)(
    const remixapi_TextureUpdateInfo* infos, uint32_t count);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateTexture(
    const remixapi_TextureUpdateInfo* infos, uint32_t count);

  // Config layers: a sparse .conf loaded as an option layer that the host fades. Optional named exports; the versioned
  // Interface table is unchanged. See docs/RemixApi.md, "Config layers (named exports)".
  // These are for authored looks such as weather or interiors, not for values computed per frame.
  // One option of an in-memory layer, written as in a .conf file.
  typedef struct remixapi_ConfigLayerValue {
    const char* key;
    const char* value;
  } remixapi_ConfigLayerValue;

  // A layer comes from either confPath, or values with layerName. Set the other source to null and 0.
  typedef struct remixapi_ConfigLayerInfoEXT {
    remixapi_StructType sType;
    void*               pNext;
    remixapi_Path       confPath;
    // Copied during the call. Such a layer is never written to a file.
    const remixapi_ConfigLayerValue* values_values;
    uint32_t            values_count;
    // Shown in the developer menu's Option Layers view. Not empty, at most 128 characters, and without a path separator
    // or a .conf ending.
    const char*         layerName;
    // Higher values are blended over lower ones. Clamped to 100..10000000, which ranks the layer above
    // rtx.conf and below user settings and quality presets.
    uint32_t            priority;
    // Clamped to 0..1. Floats blend by strength, and other types apply once strength reaches threshold.
    float               initialStrength;
    float               initialThreshold;
  } remixapi_ConfigLayerInfoEXT;

  // One handle's blend. Strength and threshold are clamped to 0..1.
  typedef struct remixapi_ConfigLayerBlend {
    uint64_t handle;
    float    strength;
    float    threshold;
  } remixapi_ConfigLayerBlend;

  // Loads the file on the calling thread and adds the layer in command-stream order. It takes effect at the end of the
  // current frame. Any thread.
  // The same path and priority, or the same name, priority and values, share one layer with its reference count, and
  // the layer blends with the highest strength and lowest threshold among its handles.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a bad struct, a non-finite value, both sources or neither, a bad
  // name, an empty value list, or an unknown key or invalid value in the list. Nothing changes then.
  // Returns REMIXAPI_ERROR_CODE_ALREADY_EXISTS for a name in use with another priority or other values.
  // Returns REMIXAPI_ERROR_CODE_GENERAL_FAILURE for a missing or unreadable file.
  // A file may name options this runtime does not have, which are ignored. A value a known option cannot parse is
  // dropped with a warning in the log.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateConfigLayer)(
    const remixapi_ConfigLayerInfoEXT* info, uint64_t* out_handle);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateConfigLayer(
    const remixapi_ConfigLayerInfoEXT* info, uint64_t* out_handle);

  // Sets each handle's blend, which persists until the next call for that handle. Later entries for one handle win.
  // It takes effect at the end of the current frame. Any thread.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a null array with a count, a non-finite value or a handle that
  // is not live, and then applies nothing.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetConfigLayerBlends)(
    const remixapi_ConfigLayerBlend* blends, uint32_t count);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetConfigLayerBlends(
    const remixapi_ConfigLayerBlend* blends, uint32_t count);

  // Releases the handle's reference. The layer leaves at the end of the current frame when no reference is left.
  // Any thread.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a handle that is not live.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DestroyConfigLayer)(uint64_t handle);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyConfigLayer(uint64_t handle);

  // Writes the option's resolved value as .conf text, with its terminator. It sees changes from the last completed frame
  // on. Any thread.
  // A null value only reports the size, including the terminator, in *inout_size.
  // Returns REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL when the value does not fit, and reports the size it needs.
  // Returns REMIXAPI_ERROR_CODE_GENERAL_FAILURE for an unknown key.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_GetConfigValue)(
    const char* key, char* value, uint32_t* inout_size);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_GetConfigValue(
    const char* key, char* value, uint32_t* inout_size);

  // External frame: the presented image, shared with another Vulkan device or process without a CPU readback.
  // An optional named export; the versioned Interface table is unchanged. Probe with
  // GetProcAddress(dll, "remixapi_ConfigureExternalFrame"). See docs/RemixApi.md, "External frame".
  //
  // Call it after Startup, on the thread that calls Present. On success, every Present copies the frame (after
  // tone mapping and upscaling, without the developer menu) into the shared image, releases the image to
  // VK_QUEUE_FAMILY_EXTERNAL in VK_IMAGE_LAYOUT_GENERAL and signals readySemaphore. The copy after the first one waits
  // on releasedSemaphore on the GPU, so the consumer must answer every ready with a released. When Present returns,
  // the submission that signals readySemaphore is in the Vulkan queue, so the consumer can wait on it at once.
  //
  // The image is 2D, R8G8B8A8_UNORM, one mip and one layer, optimal tiling, exclusive sharing, no create flags, usage
  // TRANSFER_SRC | TRANSFER_DST | SAMPLED, in a dedicated allocation. Its values are the presented, display-encoded
  // values. The three handles are new NT handles (OPAQUE_WIN32) owned by the caller. The semaphores are binary.
  //
  // frame == NULL stops the export. Calling it again replaces the image and the semaphores, for example after the
  // window was resized. The consumer keeps whatever it imported from the old set.
  // Returns REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE when the device cannot export memory or semaphores, or when the
  // output cannot be expressed as R8G8B8A8_UNORM.
  typedef struct remixapi_ExternalFrameEXT {
    remixapi_StructType sType;              // REMIXAPI_STRUCT_TYPE_EXTERNAL_FRAME_EXT
    void*               pNext;
    uint32_t            version;            // in: 1
    uint32_t            width;              // out: the back buffer width
    uint32_t            height;             // out: the back buffer height
    uint32_t            format;             // out: VkFormat, VK_FORMAT_R8G8B8A8_UNORM
    uint32_t            memoryTypeIndex;    // out
    uint64_t            allocationSize;     // out
    uint8_t             deviceUUID[16];     // out: VkPhysicalDeviceIDProperties::deviceUUID
    void*               memoryHandle;       // out: NT handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT
    void*               readySemaphore;     // out: NT handle, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT
    void*               releasedSemaphore;  // out: NT handle, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT
  } remixapi_ExternalFrameEXT;

  #define REMIXAPI_EXTERNAL_FRAME_VERSION 1u

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ConfigureExternalFrame)(remixapi_ExternalFrameEXT* frame);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ConfigureExternalFrame(remixapi_ExternalFrameEXT* frame);

  // Screen overlay API
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DrawScreenOverlay)(
    const void*       pPixelData,
    uint32_t          width,
    uint32_t          height,
    remixapi_Format   format,
    float             opacity);


  typedef struct remixapi_InitializeLibraryInfo {
    remixapi_StructType sType;
    void*               pNext;
    uint64_t            version;
  } remixapi_InitializeLibraryInfo;

  // NOTE: If adding a new function, append at the end of the struct.
  //       Reordering breaks backwards compatibility.

  // Force the RtxTextureManager to demote/clear textures not currently needed.
  // Hooks SceneManager::requestTextureVramFree, which sets an atomic flag
  // consumed next render-thread tick; the tick calls textureManager.clear(),
  // which wipes the SparseUniqueCache and (if over the texture manager's
  // budget) demotes streaming textures to 0 mips. Complements the plugin's
  // own material/texture refcount chain: this catches orphans whose cache
  // entry outlives their last owner.
  //
  // Not free -- the cache wipe runs on the render thread. Fire at bulk
  // scene-turnover events (cell transitions, fast-travel), not every frame.
  //
  // Thread-safe: sets an atomic on SceneManager; no lock acquired.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_RequestTextureVramFree)(void);

  // Release unused memory back to the driver (force compaction).
  // DXVK's memory allocator retains freed VkDeviceMemory chunks as spare empty
  // chunks in a high-water-mark pattern, only returning them to the driver
  // when a second spare chunk of the same type appears or the heap is over
  // budget. This call asks the renderer to explicitly release those retained
  // chunks on the next render-thread tick (see
  // SceneManager::requestVramCompaction + DxvkMemoryAllocator::freeUnusedChunks).
  //
  // Intent: plugins call this after bulk destroy events (cell transitions,
  // fast-travel, scene turnover) where the allocator is likely holding onto
  // VRAM that will not be reused. The call is not free -- it blocks on the
  // next frame's vkFreeMemory sweep -- so fire it at a low rate, not every
  // frame.
  //
  // Thread-safe: sets an atomic flag on SceneManager; no lock acquired.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_RequestVramCompaction)(void);

  // Per-category VRAM usage snapshot aggregated across all device-local heaps.
  // Sizes are in bytes. poolRetainedBytes == totalAllocatedBytes - totalUsedBytes
  // and represents memory owned by the DXVK allocator's empty-chunk pool that
  // has not been returned to the driver -- the number that RequestVramCompaction
  // moves. Category breakdown mirrors DxvkMemoryStats::Category and covers only
  // RTX-owned suballocations; app-owned buffers/textures (D3D9 app traffic) are
  // not included.
  typedef struct remixapi_VramStats {
    uint64_t totalAllocatedBytes;
    uint64_t totalUsedBytes;
    uint64_t poolRetainedBytes;
    uint64_t usedReplacementGeometryBytes;
    uint64_t usedBufferBytes;
    uint64_t usedAccelerationStructureBytes;
    uint64_t usedOpacityMicromapBytes;
    uint64_t usedMaterialTextureBytes;
    uint64_t usedRenderTargetBytes;
    // Driver-reported allocation on device-local heaps. Sourced from
    // VK_EXT_memory_budget (adapter->getMemoryHeapInfo -> memoryAllocated).
    // This is the Task-Manager / nvidia-smi view of the process's Vulkan
    // footprint. totalAllocatedBytes only counts DXVK's own allocator path,
    // so (driverAllocatedBytes - totalAllocatedBytes) is the non-DXVK
    // overhead: DLSS/NGX internal buffers, raytracing pipeline driver
    // state, bindless descriptor pools, NRC CUDA, pipeline caches, etc.
    uint64_t driverAllocatedBytes;
    uint64_t driverBudgetBytes;
    // Size of the runtime RtxTextureManager's SparseUniqueCache. Grows
    // with both D3D9-native and plugin-created textures tracked by Remix.
    // If this climbs while plugin's own texture count is stable, the
    // growth is in runtime streaming/native textures, not plugin uploads.
    uint32_t forkTextureCacheCount;
  } remixapi_VramStats;

  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_GetVramStats)(
    remixapi_VramStats* out_stats);

  // Functions whose info structs take a pNext chain, for QueryStructSupport and TakeIgnoredStructs.
  // Values are stable and only appended.
  #define REMIXAPI_FUNCTION_CREATE_MATERIAL         1u
  // CreateMesh and CreateMeshBatched.
  #define REMIXAPI_FUNCTION_CREATE_MESH             2u
  #define REMIXAPI_FUNCTION_SETUP_CAMERA            3u
  #define REMIXAPI_FUNCTION_DRAW_INSTANCE           4u
  // CreateLight and CreateLightBatched.
  #define REMIXAPI_FUNCTION_CREATE_LIGHT            5u
  #define REMIXAPI_FUNCTION_CREATE_TEXTURE          6u
  #define REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION 7u
  // CreateRetainedInstance, CreateRetainedInstances and UpdateRetainedInstance.
  #define REMIXAPI_FUNCTION_RETAINED_INSTANCE       8u
  // CreateMeshFromBuffers. Added in 1.2.
  #define REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS 9u
  // UpdateMeshFromBuffers. Added in 1.3.
  #define REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS 10u
  // SetSceneConventions. Added in 1.4.
  #define REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS    11u
  // DescribeInstances. Added in 1.4.
  #define REMIXAPI_FUNCTION_DESCRIBE_INSTANCES       12u

  // Writes the revision of a struct type that the function reads when it is chained, or 0 when the function
  // would skip it. The function's own root struct (e.g. MATERIAL_INFO for CreateMaterial) reports 1.
  // Through the bridge, the answer is the server runtime's, and 0 when the bridge drops the struct or does
  // not forward the function. An unknown function returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS.
  // Any thread. Added in 1.1.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_QueryStructSupport)(
    uint32_t            function,
    remixapi_StructType sType,
    uint32_t*           out_revision);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_QueryStructSupport(
    uint32_t            function,
    remixapi_StructType sType,
    uint32_t*           out_revision);

  // One (function, sType) pair that was skipped, with how often.
  typedef struct remixapi_IgnoredStruct {
    uint32_t            function;         // REMIXAPI_FUNCTION_*
    remixapi_StructType sType;
    uint32_t            count;
    // 1 when the bridge client dropped the struct, 0 when the runtime skipped it.
    uint32_t            droppedByBridge;
  } remixapi_IgnoredStruct;

  // Reports the chained structs that the REMIXAPI_FUNCTION_* functions skipped since the last call.
  // Skipping itself is unchanged; this only reports it. Writes up to capacity entries, removes them from
  // the log and sets out_count to the number written. With out_entries null, sets out_count to the number of
  // entries waiting and removes nothing. The log keeps up to 64 distinct pairs between calls.
  // Through the bridge, the entries are the bridge client's own drops.
  // Any thread. Added in 1.1.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_TakeIgnoredStructs)(
    remixapi_IgnoredStruct* out_entries,
    uint32_t                capacity,
    uint32_t*               out_count);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_TakeIgnoredStructs(
    remixapi_IgnoredStruct* out_entries,
    uint32_t                capacity,
    uint32_t*               out_count);

  // ---- Meshes from buffers (added in 1.2) ----------------------------------------------------------------------------
  // The host hands over its own vertex and index buffers and describes their layout. The runtime decodes them on the
  // GPU when the mesh is created. See docs/RemixApi.md, "Meshes from buffers".

  // A buffer id that the caller chooses: nonzero and unique among its live buffers.
  typedef uint64_t remixapi_BufferId;

  typedef struct remixapi_BufferRange {
    remixapi_BufferId buffer;
    uint64_t          offset;   // bytes from the start of the buffer
    uint64_t          size;     // bytes, or 0 for the rest of the buffer
  } remixapi_BufferRange;

  // Buffer flags. Other bits are reserved and must be 0.
  // The host does not write the buffer again.
  #define REMIXAPI_BUFFER_FLAG_IMMUTABLE   0x1u
  // The host keeps writing the buffer, e.g. a DYNAMIC D3D11 buffer. Added in 1.3.
  #define REMIXAPI_BUFFER_FLAG_HOST_WRITES 0x2u

  // Copies size bytes from data into a new runtime buffer with the given id. The host may free data on return.
  // Returns REMIXAPI_ERROR_CODE_LIVE_OBJECT when id is live.
  // Any thread. Added in 1.2.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateBufferFromData)(
    const void*       data,
    uint64_t          size,
    remixapi_BufferId id,
    uint32_t          flags);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateBufferFromData(
    const void*       data,
    uint64_t          size,
    remixapi_BufferId id,
    uint32_t          flags);

  // Names an ID3D11Buffer of the registered D3D11 device (remixapi_RegisterD3D11Device) with the given id.
  // IMMUTABLE and DEFAULT buffers are accepted, and since 1.3 DYNAMIC buffers with REMIXAPI_BUFFER_FLAG_HOST_WRITES.
  // CreateMeshFromBuffers copies the ranges it reads at its own place in the immediate context's command stream, so
  // later writes by the host do not change meshes made before them. Updatable meshes read the buffer again at their
  // updates (UpdateMeshFromBuffers), also in stream order, so a DYNAMIC buffer is read as its last Map left it.
  // The runtime keeps the buffer's memory alive until ReleaseBuffer, and updatable meshes keep it alive after that.
  // Returns REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED when no D3D11 device is registered.
  // Returns REMIXAPI_ERROR_CODE_LIVE_OBJECT when id is live.
  // Immediate-context thread only. Added in 1.2.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ImportD3D11Buffer)(
    void*             d3d11Buffer,
    remixapi_BufferId id,
    uint32_t          flags);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ImportD3D11Buffer(
    void*             d3d11Buffer,
    remixapi_BufferId id,
    uint32_t          flags);

  // Frees the id. Meshes made from the buffer keep their own copy of what they read.
  // An updatable mesh keeps the buffer's last contents and reads them at its updates.
  // The memory of a CreateHostBuffer buffer is freed.
  // Returns REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT when id is not live.
  // Any thread. Added in 1.2.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ReleaseBuffer)(remixapi_BufferId id);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ReleaseBuffer(remixapi_BufferId id);

  typedef enum remixapi_VertexSemantic {
    REMIXAPI_VERTEX_SEMANTIC_POSITION      = 0,
    REMIXAPI_VERTEX_SEMANTIC_NORMAL        = 1,
    REMIXAPI_VERTEX_SEMANTIC_TANGENT       = 2,
    REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0     = 3,
    REMIXAPI_VERTEX_SEMANTIC_COLOR0        = 4,
    REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS = 5,
    REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES = 6,
    REMIXAPI_VERTEX_SEMANTIC_TEXCOORD1     = 7,
    REMIXAPI_VERTEX_SEMANTIC_LAYER_WEIGHTS = 8,
  } remixapi_VertexSemantic;

  // Decode steps of remixapi_VertexAttribute::decode, applied before scale and bias. Other bits are reserved.
  // Reads the first and third components swapped, e.g. .bgra as .rgba.
  #define REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA        0x1u
  // Blend weights only: the vertex has one more weight than the format holds, 1 minus the sum of the others.
  // Added in 1.3.
  #define REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT 0x2u

  // One attribute of a vertex. The value is decoded with Vulkan's format rules (UNORM to 0..1, SNORM to -1..1),
  // then becomes decoded * scale + bias per component. For example, a UNORM normal takes scale 2 and bias -1.
  // Positions and normals keep three components, texture coordinates two. Colors take no scale or bias.
  // Since 1.3, blend weights and blend indices skin the mesh (docs/RemixApi.md, "Skinned meshes from buffers"). They
  // take no scale or bias. A vertex has as many bones as weights, up to 4. The last weight is always taken as 1 minus
  // the sum of the others, so the weights must sum to 1. Blend indices are integer formats, and an index past 255
  // becomes bone 0.
  typedef struct remixapi_VertexAttribute {
    uint32_t semantic;   // remixapi_VertexSemantic
    uint32_t stream;     // index into remixapi_MeshDescInfo::streams_values
    uint32_t offset;     // bytes from the start of the vertex in that stream, a multiple of 4
    uint32_t format;     // VkFormat value, e.g. 97 = R16G16B16A16_SFLOAT, 37 = R8G8B8A8_UNORM
    uint32_t decode;     // REMIXAPI_VERTEX_DECODE_*
    uint32_t _reserved;  // must be 0
    float    scale[4];   // an all-zero scale means 1
    float    bias[4];
  } remixapi_VertexAttribute;

  typedef struct remixapi_VertexStream {
    remixapi_BufferRange range;
    uint32_t             stride;     // bytes, a nonzero multiple of 4
    uint32_t             _reserved;  // must be 0
  } remixapi_VertexStream;

  typedef struct remixapi_IndexDesc {
    remixapi_BufferRange range;      // buffer 0 means no index buffer
    uint32_t             indexType;  // VkIndexType: 0 = UINT16, 1 = UINT32
    uint32_t             topology;   // VkPrimitiveTopology: 3 = TRIANGLE_LIST, the only value accepted in 1.2
  } remixapi_IndexDesc;

  // One surface: a range of the shared indices with its own material.
  // Index i names vertex i + baseVertex, which must lie in [firstVertex, firstVertex + vertexCount).
  // A triangle with an index outside that range collapses. Without an index buffer, the submesh is the triangle list
  // of its vertex range, and firstIndex, indexCount and baseVertex must be 0.
  typedef struct remixapi_SubmeshDesc {
    uint32_t         firstIndex;
    uint32_t         indexCount;   // a multiple of 3
    int32_t          baseVertex;   // 0 or more, and at most firstVertex
    uint32_t         firstVertex;
    uint32_t         vertexCount;
    uint32_t         flags;        // reserved, must be 0
    uint64_t         material;     // a remixapi_MaterialHandle value, 0 = none
    remixapi_Float3D boundsMin;    // object space
    remixapi_Float3D boundsMax;
  } remixapi_SubmeshDesc;

  // Mesh flags.
  // The host rewrites the referenced vertex ranges every frame. The runtime reads them again once in each frame
  // that draws the mesh (DrawInstance) or draws the retained instances (DrawRetainedInstances), and refits the mesh.
  // Implies REMIXAPI_MESH_FLAG_UPDATABLE. Added in 1.3.
  #define REMIXAPI_MESH_FLAG_DEFORMING      0x1u
  // Triangles whose vertices run counter-clockwise face the front. Without it or FRONT_FACE_CW, the front face is
  // the one SetSceneConventions declared, and clockwise triangles face the front when nothing was declared, as with
  // CreateMesh.
  #define REMIXAPI_MESH_FLAG_FRONT_FACE_CCW 0x2u
  // UpdateMeshFromBuffers may read the mesh's vertex ranges again. The mesh keeps references to its buffers for that.
  // Added in 1.3.
  #define REMIXAPI_MESH_FLAG_UPDATABLE      0x8u
  // Triangles whose vertices run clockwise face the front, whatever SetSceneConventions declared. Not together with
  // FRONT_FACE_CCW. Added in 1.4.
  #define REMIXAPI_MESH_FLAG_FRONT_FACE_CW  0x10u
  // A chained struct the function does not read fails the call with REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT, instead of
  // being skipped.
  #define REMIXAPI_VNEXT_FLAG_STRICT_CHAIN  0x80000000u

  typedef struct remixapi_MeshDescInfo {
    remixapi_StructType             sType;     // REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO
    void*                           pNext;     // remixapi_AssetKeyEXT
    uint32_t                        flags;     // REMIXAPI_MESH_FLAG_*, REMIXAPI_VNEXT_FLAG_STRICT_CHAIN
    uint32_t                        _reserved; // must be 0
    uint64_t                        hash;      // the handle value, as remixapi_MeshInfo::hash
    const remixapi_VertexStream*    streams_values;
    uint32_t                        streams_count;
    const remixapi_VertexAttribute* attributes_values;
    uint32_t                        attributes_count;
    remixapi_IndexDesc              indices;
    const remixapi_SubmeshDesc*     submeshes_values;
    uint32_t                        submeshes_count;
  } remixapi_MeshDescInfo;

  // Makes a mesh from buffer ranges and a layout. The handle works everywhere a remixapi_MeshHandle does:
  // DrawInstance, the retained instance calls, InstanceInfoMaterialOverrideEXT and DestroyMesh.
  // Returns REMIXAPI_ERROR_CODE_LIVE_OBJECT when the hash is live, instead of ignoring the call as CreateMesh does.
  // Returns REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT when a range names a buffer that is not live.
  // Returns REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT for a semantic, format, decode step or layout the runtime cannot
  // decode (QueryFormatSupport).
  // With ranges of D3D11 buffers, immediate-context thread only. Otherwise any thread. Added in 1.2.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateMeshFromBuffers)(
    const remixapi_MeshDescInfo* info,
    remixapi_MeshHandle*         out_handle);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateMeshFromBuffers(
    const remixapi_MeshDescInfo* info,
    remixapi_MeshHandle*         out_handle);

  // Uses for QueryFormatSupport.
  // A vertex attribute: use is REMIXAPI_FORMAT_USE_VERTEX_BASE + remixapi_VertexSemantic, and format a VkFormat value.
  #define REMIXAPI_FORMAT_USE_VERTEX_BASE 0x100u
  // An index buffer: format is a VkIndexType value (0 = UINT16, 1 = UINT32).
  #define REMIXAPI_FORMAT_USE_INDEX       0x200u
  // A texture: format is a VkFormat value that CreateTexture takes in remixapi_TextureInfoHostImportEXT::vkFormat and
  // that remixapi_MaterialInfoMappingEXT can read, kept as it is (BC formats are not decoded). Added in 1.6.
  #define REMIXAPI_FORMAT_USE_TEXTURE     0x300u

  // Sets out_supported to 1 when CreateMeshFromBuffers decodes the format for the use, or with REMIXAPI_FORMAT_USE_TEXTURE
  // when textures and material descriptions take it, and to 0 otherwise.
  // An unknown use returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, which REMIXAPI_FORMAT_USE_TEXTURE gets before 1.6.
  // Any thread. Added in 1.2.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_QueryFormatSupport)(
    uint32_t       use,
    uint32_t       format,
    remixapi_Bool* out_supported);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_QueryFormatSupport(
    uint32_t       use,
    uint32_t       format,
    remixapi_Bool* out_supported);

  // ---- Deforming and skinned meshes from buffers (added in 1.3) ------------------------------------------------------
  // See docs/RemixApi.md, "Updating meshes from buffers" and "Skinned meshes from buffers".

  // Makes a buffer of size bytes that the host fills from the CPU through out_mapped, which stays valid until
  // ReleaseBuffer. The runtime sees the memory only through BufferWritten, and the buffer reads as zeros before it.
  // Through the bridge, out_mapped is memory of the bridge client, and BufferWritten copies the range on the calling
  // thread into a block of the bridge's shared heap when the heap is on, or into the bridge's data channel otherwise.
  // flags is reserved and must be 0.
  // Returns REMIXAPI_ERROR_CODE_LIVE_OBJECT when id is live.
  // Any thread. Added in 1.3. Through the bridge since 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateHostBuffer)(
    uint64_t          size,
    remixapi_BufferId id,
    uint32_t          flags,
    void**            out_mapped);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateHostBuffer(
    uint64_t          size,
    remixapi_BufferId id,
    uint32_t          flags,
    void**            out_mapped);

  // The host changed [offset, offset + size) of a CreateHostBuffer buffer. size 0 means the rest of the buffer.
  // The runtime copies the range on the calling thread, so the host may write the memory again on return.
  // Calls that read the buffer after this one in the command stream see the new bytes.
  // Returns REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT when id is not live.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a buffer that CreateHostBuffer did not make. A D3D11 buffer is
  // read in its context's stream order and needs no such call.
  // Any thread. Added in 1.3. Through the bridge since 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_BufferWritten)(
    remixapi_BufferId id,
    uint64_t          offset,
    uint64_t          size);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_BufferWritten(
    remixapi_BufferId id,
    uint64_t          offset,
    uint64_t          size);

  typedef struct remixapi_MeshUpdateInfo {
    remixapi_StructType sType;        // REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO
    void*               pNext;
    uint32_t            flags;        // REMIXAPI_VNEXT_FLAG_STRICT_CHAIN, other bits reserved
    uint32_t            submesh;      // the submesh to update, or ~0u for all of them
    uint32_t            firstVertex;  // in the numbering of remixapi_SubmeshDesc::firstVertex
    uint32_t            vertexCount;  // 0 means each updated submesh's whole vertex range
  } remixapi_MeshUpdateInfo;

  // Reads a vertex range of an updatable mesh (REMIXAPI_MESH_FLAG_UPDATABLE) again from the buffers it was made from,
  // and decodes the submeshes the range touches again. The topology stays, so the runtime refits the mesh's BLAS,
  // the instances keep their history, and their previous positions are the last frame's.
  // With one submesh, the range must lie inside its vertex range. With all submeshes, those it does not touch keep
  // their vertices.
  // Returns REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT when mesh is not live.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS when mesh was made without REMIXAPI_MESH_FLAG_UPDATABLE.
  // With ranges of D3D11 buffers, immediate-context thread only. Otherwise any thread. Added in 1.3.
  // Through the bridge since 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_UpdateMeshFromBuffers)(
    remixapi_MeshHandle            mesh,
    const remixapi_MeshUpdateInfo* info);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateMeshFromBuffers(
    remixapi_MeshHandle            mesh,
    const remixapi_MeshUpdateInfo* info);

  // Layouts of a matrix: a bone of remixapi_InstanceInfoBonePaletteEXT (its layout field) and, since 1.4, the
  // transforms of the v-next instance calls (remixapi_SceneConventionsInfo::matrixLayout).
  // remixapi_Transform: 3 rows of 4 floats for column vectors, translation in the last column.
  #define REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4    0u
  // 4 rows of 3 floats for row vectors (D3D style), translation in the last row.
  #define REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X3   1u
  // 4 rows of 4 floats for row vectors, translation in the last row. The last column is not read.
  #define REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X4   2u
  // 16 floats in column order for column vectors (OpenGL style). The bytes are those of ROW_VECTOR_4X4.
  #define REMIXAPI_MATRIX_LAYOUT_COLUMN_MAJOR_4X4 3u

  // Chain on remixapi_InstanceInfo (DrawInstance and the retained instance calls) instead of
  // remixapi_InstanceInfoBoneTransformsEXT: the bones in the engine's own layout. Bone i is at data + i * stride.
  // The runtime converts them while it copies them, on the calling thread. When both are chained, this one is used.
  // Through the bridge, it is forwarded for callers that pass 1.5 or later, with the bones' bytes. Added in 1.3.
  typedef struct remixapi_InstanceInfoBonePaletteEXT {
    remixapi_StructType sType;      // REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT
    void*               pNext;
    const void*         data;
    uint32_t            boneCount;  // at most REMIXAPI_INSTANCE_INFO_MAX_BONES_COUNT; more are dropped and counted
    uint32_t            stride;     // bytes, a multiple of 4 and at least the size of one matrix
    uint32_t            layout;     // REMIXAPI_MATRIX_LAYOUT_*
    uint32_t            firstBone;  // the lowest bone index the vertices use, or 0
  } remixapi_InstanceInfoBonePaletteEXT;

  // ---- Scene conventions, instances by id and instance streams (added in 1.4) ------------------------------------
  // See docs/RemixApi.md, "Scene conventions", "Instances by id" and "Instance streams".

  // Scene convention flags. Other bits are reserved and must be 0.
  // Converts the transforms of v-next instances from the declared world axes and units (zUp, leftHanded,
  // unitsPerMeter) into the runtime's world, as rtx.zUp, rtx.leftHandedCoordinateSystem and rtx.sceneScale describe it
  // when SetSceneConventions runs. Without it, v-next transforms are in the runtime's world already.
  #define REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD  0x1u
  // Counter-clockwise triangles face the front on meshes of CreateMeshFromBuffers that set neither front face flag.
  #define REMIXAPI_SCENE_CONVENTIONS_FLAG_FRONT_FACE_CCW 0x2u

  // Where texture coordinate v = 0 lies (remixapi_SceneConventionsInfo::uvOrigin).
  // The top row of the texture, as in D3D.
  #define REMIXAPI_UV_ORIGIN_TOP_LEFT    0u
  // The bottom row, as in OpenGL. The runtime reads TEXCOORD0 of buffer meshes as 1 - v.
  #define REMIXAPI_UV_ORIGIN_BOTTOM_LEFT 1u

  // How the host's v-next data is laid out. A zero-initialized struct declares what the runtime assumes without it.
  typedef struct remixapi_SceneConventionsInfo {
    remixapi_StructType sType;          // REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO
    void*               pNext;
    uint32_t            flags;          // REMIXAPI_SCENE_CONVENTIONS_FLAG_*, REMIXAPI_VNEXT_FLAG_STRICT_CHAIN
    uint32_t            matrixLayout;   // REMIXAPI_MATRIX_LAYOUT_* of the transforms of the v-next instance calls
    uint32_t            uvOrigin;       // REMIXAPI_UV_ORIGIN_*
    remixapi_Bool       zUp;            // CONVERT_WORLD: the Z axis points up, otherwise the Y axis does
    remixapi_Bool       leftHanded;     // CONVERT_WORLD: the world is left-handed, otherwise right-handed
    float               unitsPerMeter;  // CONVERT_WORLD: world units in one meter, or 0 to keep the runtime's
  } remixapi_SceneConventionsInfo;

  // Declares the conventions of the content made after it with CreateMeshFromBuffers (front face, texture coordinate
  // origin) and DescribeInstances (matrix layout, world axes and units). CreateMesh, DrawInstance, the retained
  // instance calls, the camera and lights keep their meaning, so content made through them, captures and mods are
  // unchanged. The world conversion is fixed when the call runs.
  // Call it once, before the first CreateMeshFromBuffers or DescribeInstances call.
  // Returns REMIXAPI_ERROR_CODE_ALREADY_EXISTS when conventions were declared or v-next content was made before.
  // Any thread. Added in 1.4. Through the bridge since 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetSceneConventions)(
    const remixapi_SceneConventionsInfo* info);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetSceneConventions(
    const remixapi_SceneConventionsInfo* info);

  // Identity flags. Other bits are reserved and must be 0.
  // A new generation of the instance's engine object keeps the motion history of the one it replaces.
  #define REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY 0x1u

  // Chain on remixapi_InstanceDescInfo: the engine object the instance draws. engineObject is the engine's own stable
  // id (an object pointer, a form id, a resource id), and generation changes when the engine reuses that id for other
  // content. A flat struct (docs/api-vnext-design.md, section 3.5): bodySize counts the bytes from bodySize to the end.
  typedef struct remixapi_ObjectIdentityEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT
    void*               pNext;
    uint32_t            bodySize;      // 24 for revision 1
    uint32_t            revision;      // 1
    uint64_t            engineObject;
    uint32_t            generation;
    uint32_t            flags;         // REMIXAPI_OBJECT_IDENTITY_FLAG_*
  } remixapi_ObjectIdentityEXT;

  // Layouts of an instance stream (remixapi_InstanceStreamEXT::layout).
  // One matrix per copy at matrixOffset, in the matrix layout SetSceneConventions declared.
  #define REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX        0u
  // A float3 position at positionOffset, a float4 quaternion (x, y, z, w) at rotationOffset and a float uniform scale
  // at scaleOffset. The runtime normalizes the quaternion.
  #define REMIXAPI_INSTANCE_STREAM_LAYOUT_POS_ROT_SCALE 1u
  // A rotationOffset or scaleOffset that leaves the field out: no rotation, or a scale of 1.
  #define REMIXAPI_INSTANCE_STREAM_NO_FIELD             0xFFFFFFFFu
  // The most copies one stream places.
  #define REMIXAPI_INSTANCE_STREAM_MAX_COUNT            65536u

  // Chain on remixapi_InstanceDescInfo: count copies of the instance, one per element of a buffer range, each placed
  // relative to the instance's transform, as remixapi_InstanceInfoGpuInstancingEXT places them. Not together with that
  // struct. The runtime reads the elements on the calling thread during DescribeInstances, and again at
  // UpdateInstances with REMIXAPI_INSTANCE_UPDATE_STREAM: from a CreateBufferFromData buffer, or from the memory of a
  // CreateHostBuffer buffer as the host last wrote it, whether or not BufferWritten was called for it.
  // A D3D11 buffer returns REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT, since the runtime cannot read it on the CPU.
  // A flat struct (docs/api-vnext-design.md, section 3.5).
  typedef struct remixapi_InstanceStreamEXT {
    remixapi_StructType  sType;           // REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT
    void*                pNext;
    uint32_t             bodySize;        // 64 for revision 1
    uint32_t             revision;        // 1
    remixapi_BufferRange range;
    uint32_t             stride;          // bytes between copies, a nonzero multiple of 4
    uint32_t             count;           // copies, 1 to REMIXAPI_INSTANCE_STREAM_MAX_COUNT
    uint32_t             layout;          // REMIXAPI_INSTANCE_STREAM_LAYOUT_*
    uint32_t             matrixOffset;    // MATRIX: bytes from the start of an element, a multiple of 4
    uint32_t             positionOffset;  // POS_ROT_SCALE, a multiple of 4
    uint32_t             rotationOffset;  // POS_ROT_SCALE, a multiple of 4 or REMIXAPI_INSTANCE_STREAM_NO_FIELD
    uint32_t             scaleOffset;     // POS_ROT_SCALE, a multiple of 4 or REMIXAPI_INSTANCE_STREAM_NO_FIELD
    uint32_t             _reserved;       // must be 0
  } remixapi_InstanceStreamEXT;

  // Chain on remixapi_InstanceDescInfo or remixapi_InstanceInfo: a tint of the instance, which multiplies its albedo and
  // emissive color by tint[0..2] and its opacity by tint[3], in the gamma space of the albedo texture, as a D3D9 texture
  // factor does. Components are clamped to [0, 1] and kept at 8 bits. (1, 1, 1, 1) is no tint. It replaces the texture
  // factor of a remixapi_InstanceInfoBlendEXT. The opacity is tinted only while the alpha stage of the instance reads
  // the texture alone, so a material whose vertex color multiplies the opacity keeps the vertex alpha instead.
  // REMIXAPI_INSTANCE_UPDATE_TINT changes it in place. A flat struct (docs/api-vnext-design.md, section 3.5).
  // Added in 1.6. Through the bridge on DrawInstance for callers of 1.6 or later.
  typedef struct remixapi_InstanceTintEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT
    void*               pNext;
    uint32_t            bodySize;      // 24 for revision 1
    uint32_t            revision;      // 1
    float               tint[4];
  } remixapi_InstanceTintEXT;

  // Wind models of remixapi_InstanceInfoWindEXT.
  // Fallout 4's tree wind (the Tree_Anim technique of BSDFPrePassShader and BSLightingShader): a leaf flutter along
  // the normal and a length-preserving bend away from the object origin, both weighted by the vertex color's alpha.
  #define REMIXAPI_WIND_MODEL_FO4_TREE 1u
  // Fallout 4's grass wind, as a shear of each placement of a GPU-instanced draw (revision 2). Read while
  // rtx.windDeform.instanceShear is on, from a struct chained next to remixapi_InstanceInfoGpuInstancingEXT.
  #define REMIXAPI_WIND_MODEL_FO4_GRASS 2u

  // Chained on remixapi_InstanceInfo (DrawInstance): the runtime moves the mesh's vertices with a wind model on the
  // GPU in each frame the instance is drawn, and refits the instance's own BLAS. The positions the mesh was made with
  // are the rest pose; normals are not changed. The caller computes the frame's phases, so the struct holds the whole
  // state of one frame. While amplitude is above 0 the instance has geometry of its own, as the instances of a
  // REMIXAPI_MESH_FLAG_DEFORMING mesh have. Read while rtx.windDeform.enable is on, by a runtime whose
  // QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE, ...) reports revision 1 or later; other runtimes ignore it.
  // Only DrawInstance reads it: retained instances and DescribeInstances keep no per-frame state and skip it. A flat
  // struct (docs/api-vnext-design.md, section 3.5). Added in 1.15. Through the bridge on DrawInstance for callers of
  // 1.6 or later.
  //
  // REMIXAPI_WIND_MODEL_FO4_TREE, per vertex (p the rest position, n its normal, w = saturate(color.a), a = amplitude,
  // M the linear part of the instance's object-to-world transform):
  //   L  = (sin(leafPhase + dot(normalize(n), 1) * 3) * ampHalf + ampMin) * leafScale * w * a
  //   d  = M * (p + normalize(n) * L)
  //   h  = (d.x + d.y + d.z) * invHeight
  //   s  = sin(bendPhase - 1.5 * h)
  //   B  = h * ((sin(pi s) * 0.3 + sin(2 pi s) + 2) * ampHalf + ampMin) / 3 * w * a
  //   p' = M^-1 * (normalize(d + direction * B) * length(d))
  //
  // REMIXAPI_WIND_MODEL_FO4_GRASS (revision 2, body 104 bytes), per placement of the draw's GPU instancing, with F the
  // placement's object-to-world transform (instance transform times the draw's), t its translation (the placement's
  // render position), o the render origin (__mcrtx.world_origin while rtx.worldOrigin.enable is on, else the origin
  // of the last DrawRetainedInstances, else 0; t + o is the absolute position), and (c, g) = weight:
  //   ph  = (time - ((t.x + t.y + o.x + o.y) * gameScale / 128 - phaseOffset)) * speed
  //   f   = (sin(pi sin ph) + sin(2 pi sin ph)) * 0.3 + cos(pi cos ph) * 0.2 + 1
  //   amp = f * ampHalf + ampMin
  //   F'  = F + direction * amp * (g, c)^T   (a vertex at p moves by direction * amp * (c + g.p))
  // The previous transform uses timePrev. amplitude, leafPhase, bendPhase, invHeight and leafScale are not read.
  typedef struct remixapi_InstanceInfoWindEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT
    void*               pNext;
    uint32_t            bodySize;      // 64 for revision 1, 104 for revision 2
    uint32_t            revision;      // 1 or 2
    uint32_t            model;         // REMIXAPI_WIND_MODEL_*
    uint32_t            flags;         // reserved, 0
    float               amplitude;     // [0, 1], a fade; 0 = the rest pose, and the instance shares its mesh's geometry
    float               leafPhase;     // radians
    float               bendPhase;     // radians
    float               ampMin;        // the game's amplitude minimum
    float               ampHalf;       // half the game's amplitude range
    float               invHeight;     // 1 / the model's height scale
    float               leafScale;     // the leaf flutter's length scale
    float               direction[3];  // unit wind direction in world space
    float               reserved[2];   // 0
    // Revision 2 (REMIXAPI_WIND_MODEL_FO4_GRASS). ampMin and ampHalf above are in world units for this model.
    float               time;          // the game's wind timer this frame, radians
    float               timePrev;      // the timer of the previous frame; the same as time while the game is paused
    float               speed;         // the game's wind speed (WindParams.z)
    float               weight[4];     // c, gx, gy, gz: the weight c + g.p of a vertex at p (mesh positions as sent); all 0 = none
    float               phaseOffset;   // subtracted from the placements' absolute game-space (x + y) / 128
    float               gameScale;     // game units per render unit, for the phase
    float               reserved2;     // 0
  } remixapi_InstanceInfoWindEXT;

  // remixapi_InstanceInfoRayVisibilityEXT::flags. Other bits are reserved and must be 0.
  // Camera rays pass through the instance; reflection and refraction (PSR) rays and indirect rays still see it. For
  // particles the host also draws on screen another way (remixapi_DrawParticleBatch with
  // REMIXAPI_PARTICLE_BATCH_FLAG_HIDE_BEHIND_PSR), so they show in mirrors, glass and water without being traced for
  // every camera ray. Only for alpha-blended particles (instances in the unordered resolve, e.g. with
  // REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE). Other instances are hidden instead, and so is every flagged instance
  // while these options remove the split between camera and secondary rays: rtx.enableBillboardOrientationCorrection
  // off, rtx.useIntersectionBillboardsOnPrimaryRays on, rtx.enableSeparateUnorderedApproximations off. The host's
  // on-screen copy is then the only one, never drawn twice.
  #define REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY 0x1u

  // Chained on remixapi_InstanceInfo (DrawInstance): which rays see the instance. All zero, or no struct, = every ray
  // (no change). Read by a runtime whose QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE, ...) reports revision 1
  // or later; other runtimes ignore it, so a host that relies on it checks first. With
  // REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY a particle mesh made of quads (triangles (0, 1, 2) and
  // (0, 2, 3) of each four vertices, at most 65536 vertices, no zero-area quads) whose quads face the camera becomes
  // intersection billboards and builds no triangle BLAS (documentation/RasterParticles.md, "Particles in
  // reflections"). A flat struct (docs/api-vnext-design.md, section 3.5). Added in 1.17.
  typedef struct remixapi_InstanceInfoRayVisibilityEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT
    void*               pNext;
    uint32_t            bodySize;      // 16 for revision 1
    uint32_t            revision;      // 1
    uint32_t            flags;         // REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_*
    uint32_t            reserved;      // 0
  } remixapi_InstanceInfoRayVisibilityEXT;

  // Instance description flags. Other bits are reserved and must be 0.
  // The instance is hidden, as REMIXAPI_INSTANCE_UPDATE_VISIBILITY with visible 0 hides it.
  #define REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN 0x1u

  // A retained instance keyed by an id the caller chooses.
  // transform holds 12 floats for the 3x4 layouts and 16 for the 4x4 ones (REMIXAPI_MATRIX_LAYOUT_*).
  // textureTransform maps TEXCOORD0 as u' = t[0] u + t[1] v + t[2], v' = t[3] u + t[4] v + t[5]. All zero means identity.
  typedef struct remixapi_InstanceDescInfo {
    remixapi_StructType            sType;                // REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO
    void*                          pNext;                // remixapi_ObjectIdentityEXT, remixapi_InstanceStreamEXT, and
                                                         // the remixapi_InstanceInfo extensions (QueryStructSupport)
    uint64_t                       id;                   // nonzero, unique among the caller's live instances
    uint32_t                       flags;                // REMIXAPI_INSTANCE_DESC_FLAG_*, REMIXAPI_VNEXT_FLAG_STRICT_CHAIN
    remixapi_InstanceCategoryFlags categoryFlags;
    remixapi_MeshHandle            mesh;
    float                          transform[16];        // object to world, in the declared matrix layout
    float                          textureTransform[6];
    remixapi_Bool                  doubleSided;
    uint32_t                       _reserved;            // must be 0
  } remixapi_InstanceDescInfo;

  // Creates or replaces retained instances by id. A describe of a live id replaces its description and keeps its motion
  // history. Its visibility follows REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN.
  // With remixapi_ObjectIdentityEXT, a live id whose engine object or generation differs names another object. Its old
  // instance goes and a new one starts without motion history, unless REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY is
  // set. These ids never collide with the handles of CreateRetainedInstance, and DrawRetainedInstances draws both.
  // Nothing is described unless every description is valid.
  // Returns REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT when a stream names a buffer that is not live.
  // Returns REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT for a stream the runtime cannot read.
  // Any thread. Added in 1.4. Through the bridge since 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DescribeInstances)(
    const remixapi_InstanceDescInfo* infos,
    uint32_t                         count);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DescribeInstances(
    const remixapi_InstanceDescInfo* infos,
    uint32_t                         count);

  // The parts of an instance an update changes (remixapi_InstanceUpdate::flags). Other bits are reserved and must be 0.
  #define REMIXAPI_INSTANCE_UPDATE_TRANSFORM         0x01u
  #define REMIXAPI_INSTANCE_UPDATE_VISIBILITY        0x02u
  #define REMIXAPI_INSTANCE_UPDATE_MATERIAL          0x04u
  #define REMIXAPI_INSTANCE_UPDATE_TEXTURE_TRANSFORM 0x08u
  // Reads tint, as remixapi_InstanceTintEXT's. Added in 1.6: callers of an older version get INVALID_ARGUMENTS.
  #define REMIXAPI_INSTANCE_UPDATE_TINT              0x10u
  #define REMIXAPI_INSTANCE_UPDATE_CATEGORIES        0x20u
  // Reads the instance's remixapi_InstanceStreamEXT again from its buffer.
  #define REMIXAPI_INSTANCE_UPDATE_STREAM            0x40u

  typedef struct remixapi_InstanceUpdate {
    uint64_t                       id;
    uint32_t                       flags;                // REMIXAPI_INSTANCE_UPDATE_*
    remixapi_Bool                  visible;              // VISIBILITY
    float                          transform[16];        // TRANSFORM, as remixapi_InstanceDescInfo::transform
    uint64_t                       material;             // MATERIAL: a remixapi_MaterialHandle value, 0 = each submesh's own
    float                          textureTransform[6];  // TEXTURE_TRANSFORM, as remixapi_InstanceDescInfo's
    float                          tint[4];              // TINT, as remixapi_InstanceTintEXT's
    remixapi_InstanceCategoryFlags categoryFlags;        // CATEGORIES
    uint32_t                       _reserved;            // must be 0
  } remixapi_InstanceUpdate;

  // Changes parts of live instances of DescribeInstances without describing them again. Transform and visibility
  // change the built instances in place. Material, texture transform, category and stream changes rebuild the instance
  // from its kept description, which keeps its motion history as a describe of the same id does.
  // Nothing is updated unless every id is live and every update is valid.
  // Returns REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT when an id is not live.
  // Any thread. Added in 1.4. Through the bridge since 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_UpdateInstances)(
    const remixapi_InstanceUpdate* updates,
    uint32_t                       count);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_UpdateInstances(
    const remixapi_InstanceUpdate* updates,
    uint32_t                       count);

  // Destroys instances of DescribeInstances. An id may be described again in the same frame.
  // Returns REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT when an id is not live. The live ones are destroyed all the same.
  // Any thread. Added in 1.4. Through the bridge since 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DestroyInstances)(
    const uint64_t* ids,
    uint32_t        count);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyInstances(
    const uint64_t* ids,
    uint32_t        count);

  // ---- D3D9 buffers and textures (added in 1.5) --------------------------------------------------------------------
  // See docs/RemixApi.md, "D3D9 buffers and textures".

  // Names an IDirect3DVertexBuffer9 or IDirect3DIndexBuffer9 of the registered D3D9 device with the given id, for the
  // ranges of CreateMeshFromBuffers and UpdateMeshFromBuffers. Any pool and usage is accepted. Those calls copy the
  // ranges they read in the device's command stream order, as a draw reads them, so a mesh sees what the host wrote
  // before the call. MANAGED and SYSTEMMEM buffers upload the host's pending writes first, as they do for a draw.
  // A DEFAULT buffer that the host locks with D3DLOCK_NOOVERWRITE follows a draw's rules: the host does not overwrite a
  // range that a call before the lock reads.
  // flags: REMIXAPI_BUFFER_FLAG_IMMUTABLE or REMIXAPI_BUFFER_FLAG_HOST_WRITES as a hint, or 0. Not both.
  // The runtime keeps the buffer alive until ReleaseBuffer, and updatable meshes keep it alive after that.
  // Instance streams cannot read the buffer and return REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT.
  // Through the bridge, d3d9Buffer is the buffer object of the bridge's device, and only its id crosses to the server.
  // Returns REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED when no D3D9 device is registered.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for an object that is not a buffer of that device.
  // Returns REMIXAPI_ERROR_CODE_LIVE_OBJECT when id is live.
  // Any thread. Added in 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ImportD3D9Buffer)(
    void*             d3d9Buffer,
    remixapi_BufferId id,
    uint32_t          flags);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ImportD3D9Buffer(
    void*             d3d9Buffer,
    remixapi_BufferId id,
    uint32_t          flags);

  // Texture import flags. Other bits are reserved and must be 0.
  // The texture's hash is the one the D3D9 path gives the image, so replacements, captures and rtx.conf texture lists
  // made for the game's own draws name it. hash must be 0.
  #define REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH 0x1u
  // The host will not write the texture again, so the runtime samples the host's own image and makes no second copy in
  // VRAM. The host may release the texture, and the image lives until DestroyTexture. A later write by the host would
  // show in Remix. An image that the runtime cannot sample in place (a render target, a DYNAMIC or AUTOGENMIPMAP
  // texture) is copied as without the flag. Added in 1.13.
  #define REMIXAPI_D3D9_TEXTURE_IMPORT_IN_PLACE     0x2u
  // The texels are read as sRGB. A format without an sRGB variant returns INVALID_ARGUMENTS. Added in 1.13.
  #define REMIXAPI_D3D9_TEXTURE_IMPORT_SRGB         0x4u
  // Alpha reads as 1, for example for a DXT1 texture whose alpha is not meant. Added in 1.13.
  #define REMIXAPI_D3D9_TEXTURE_IMPORT_OPAQUE_ALPHA 0x8u

  // Makes a texture from an IDirect3DTexture9 of the registered D3D9 device under hash, or under the runtime's hash of
  // the image with REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH. Materials name it as they name a CreateTexture texture
  // ("0x" and the hash in hexadecimal), and DestroyTexture frees it. The runtime copies the image on the GPU in the
  // device's command stream order, so later writes by the host do not change the texture. A MANAGED texture uploads the
  // host's pending writes first.
  // encoding: REMIXAPI_TEXTURE_ENCODING_*, as for ImportD3D11TextureEx.
  // out_hash, when not null, receives the texture's hash.
  // Through the bridge, d3d9Texture is the texture object of the bridge's device, and only its id crosses to the server.
  // A call with REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH and a non-null out_hash waits for the server's answer. Every
  // other call returns without waiting, and failures the runtime finds show only in the server's log.
  // Returns REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED when no D3D9 device is registered.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for an object that is not a 2D texture of that device, or for a hash
  // that does not match the flags.
  // Returns REMIXAPI_ERROR_CODE_GENERAL_FAILURE when the texture holds no image data yet.
  // Any thread. Added in 1.5.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ImportD3D9TextureVNext)(
    void*                   d3d9Texture,
    uint64_t                hash,
    uint32_t                encoding,
    uint32_t                flags,
    uint64_t*               out_hash,
    remixapi_TextureHandle* out_handle);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_ImportD3D9TextureVNext(
    void*                   d3d9Texture,
    uint64_t                hash,
    uint32_t                encoding,
    uint32_t                flags,
    uint64_t*               out_hash,
    remixapi_TextureHandle* out_handle);

  // ---- Material descriptions (added in 1.6) ------------------------------------------------------------------------
  // See docs/RemixApi.md, "Material descriptions".

  // The channel of a texture that a scalar slot reads (remixapi_TextureSlot::channel).
  #define REMIXAPI_TEXTURE_CHANNEL_R         0u
  #define REMIXAPI_TEXTURE_CHANNEL_G         1u
  #define REMIXAPI_TEXTURE_CHANNEL_B         2u
  #define REMIXAPI_TEXTURE_CHANNEL_A         3u
  // 0.2126 R + 0.7152 G + 0.0722 B of the stored values.
  #define REMIXAPI_TEXTURE_CHANNEL_LUMINANCE 4u

  // Texture slot flags. Other bits are reserved and must be 0.
  // value = 1 - sample before scale and bias. On the normal slot, flips the green channel (Y down).
  #define REMIXAPI_TEXTURE_SLOT_FLAG_INVERT 0x1u
  // A scalar slot's channel holds gamma-encoded values, which are linearized before INVERT, scale and bias.
  #define REMIXAPI_TEXTURE_SLOT_FLAG_SRGB   0x2u

  // A texture and how a material input reads it. The texture is named by its hash, the value that CreateTexture,
  // ImportD3D11TextureEx and ImportD3D9TextureVNext register it under ("0x" and the hash in materials' paths), which
  // is also its handle's value on a 64-bit host. 0 leaves the material's own field for the input as it is.
  // Color slots (albedo, emissive) read R, G and B and apply scale and bias to each. Scalar slots (roughness, metallic,
  // alpha, height) read channel. The normal slot reads X from R, or from A with channel A (two-channel normal maps that
  // keep X in alpha), and Y from G.
  typedef struct remixapi_TextureSlot {
    uint64_t texture;      // a texture's hash, 0 = the material's own field
    uint32_t channel;      // REMIXAPI_TEXTURE_CHANNEL_*
    uint32_t flags;        // REMIXAPI_TEXTURE_SLOT_FLAG_*
    float    scale;        // value = sample * scale + bias. 0 means 1. Not read on the normal slot.
    float    bias;
    uint32_t encoding;     // the normal slot: REMIXAPI_TEXTURE_ENCODING_NONE (the texture's own) or _NORMAL_TANGENT_XY.
                           // Other slots: 0.
    uint32_t texcoordSet;  // 0. Other sets are reserved.
  } remixapi_TextureSlot;

  // Where a material's opacity comes from (remixapi_MaterialInfoMappingEXT::alphaSource).
  #define REMIXAPI_ALPHA_SOURCE_ALBEDO_ALPHA     0u  // the albedo texture's alpha
  #define REMIXAPI_ALPHA_SOURCE_ALBEDO_LUMINANCE 1u  // the luminance of the albedo texture's sample
  #define REMIXAPI_ALPHA_SOURCE_SLOT             2u  // the alpha slot's texture
  #define REMIXAPI_ALPHA_SOURCE_NONE             3u  // opaque, e.g. BC1 data whose alpha means something else
  // The largest of the albedo texture's stored R, G and B, for masks that mark the background black in every channel.
  // Read by a runtime whose QueryStructSupport reports revision 2 of remixapi_MaterialInfoMappingEXT. Added in 1.7.
  #define REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB   4u

  // How a material uses the vertex color (remixapi_MaterialInfoMappingEXT::vertexColor).
  #define REMIXAPI_VERTEX_COLOR_IGNORE           0u
  #define REMIXAPI_VERTEX_COLOR_MULTIPLY_ALBEDO  1u  // albedo and emissive by RGB, opacity by A
  #define REMIXAPI_VERTEX_COLOR_ALPHA_ONLY       2u  // opacity by A
  #define REMIXAPI_VERTEX_COLOR_MULTIPLY_RGB     3u  // albedo and emissive by RGB

  // Chain on remixapi_MaterialInfo, together with remixapi_MaterialInfoOpaqueEXT: how the material reads the engine's
  // own textures and parameters. A runtime without it uses the base fields, so the plugin fills those with a usable
  // fallback; QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...) says whether it is read.
  // A slot that the material reads as it is (an albedo with alpha in A and no scale, bias, palette or floor; a scalar
  // slot reading R with no scale, bias or flag; an emissive with no scale or bias; a normal reading X from R without
  // INVERT) uses the texture itself, compressed or not. Any other slot is made once, when the material is created, into
  // an RGBA8 texture on the GPU, from the textures as they are then. The textures must exist before the material.
  // Tints: albedoTint multiplies the albedo texture as remixapi_MaterialInfoOpaqueAlbedoTintEXT does, and with that
  // struct chained too the two multiply. All zero means (1, 1, 1).
  // albedoFloor: with a nonzero value, the albedo is max(albedo * albedoTint, albedoFloor) per channel, in gamma space.
  // paletteTexture: a nonzero hash makes the albedo palette(u = luminance(albedo), v = paletteRow); its alpha stays.
  // The alpha slot (its texture, or with alphaSource ALBEDO_ALPHA or ALBEDO_LUMINANCE its channel-less scale, bias and
  // INVERT) gives the opacity. Alpha test and blending stay remixapi_MaterialInfoOpaqueEXT's.
  // The vertex color applies to an instance whose texture stage state is the default (no InstanceInfoBlendEXT that
  // changes it), as a D3D9 stage that modulates the texture by the diffuse color does.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a mapping it cannot read, or without
  // remixapi_MaterialInfoOpaqueEXT. A flat struct (docs/api-vnext-design.md, section 3.5).
  // Added in 1.6. Through the bridge for callers of 1.6 or later. Revision 2 (1.7) has the same body and adds
  // REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB. remixapi_MaterialInfoMappingAlbedoEXT says how the made albedo is made and named.
  typedef struct remixapi_MaterialInfoMappingEXT {
    remixapi_StructType  sType;          // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT
    void*                pNext;
    uint32_t             bodySize;       // 272 for revisions 1 and 2
    uint32_t             revision;       // 1 or 2
    remixapi_TextureSlot albedo;
    remixapi_TextureSlot normal;
    remixapi_TextureSlot roughness;
    remixapi_TextureSlot metallic;
    remixapi_TextureSlot emissive;
    remixapi_TextureSlot alpha;
    remixapi_TextureSlot height;
    uint32_t             alphaSource;    // REMIXAPI_ALPHA_SOURCE_*
    uint32_t             vertexColor;    // REMIXAPI_VERTEX_COLOR_*
    float                albedoTint[3];  // gamma space; all zero means (1, 1, 1)
    float                albedoFloor;    // 0 = off
    uint64_t             paletteTexture; // a texture's hash, 0 = off
    float                paletteRow;     // 0 to 1
    uint32_t             _reserved;      // must be 0
  } remixapi_MaterialInfoMappingEXT;

  // The value that a palette lookup reads from the albedo (remixapi_MaterialInfoMappingAlbedoEXT::paletteInput), after
  // the albedo slot's scale and bias.
  #define REMIXAPI_PALETTE_INPUT_LUMINANCE 0u  // the luminance of the stored values, as without the struct
  #define REMIXAPI_PALETTE_INPUT_R         1u
  #define REMIXAPI_PALETTE_INPUT_G         2u
  #define REMIXAPI_PALETTE_INPUT_B         3u

  // remixapi_MaterialInfoMappingAlbedoEXT::paletteFlags. Other bits are reserved and must be 0.
  // The input holds gamma-encoded values, which are linearized before paletteGamma and paletteShade apply.
  #define REMIXAPI_PALETTE_FLAG_INPUT_SRGB 0x1u
  // The lookup runs in linear space. The palette is read as its format decodes it (an sRGB palette is filtered in linear
  // space), the shaded entry is clamped to 1, and the made albedo holds it gamma-encoded. Without the flag, the
  // palette's stored values are the albedo.
  #define REMIXAPI_PALETTE_FLAG_LINEAR     0x2u

  // Chain on remixapi_MaterialInfo, together with remixapi_MaterialInfoMappingEXT: how the mapping's made albedo is made
  // and which hash it is registered under. Without the mapping it is not read. A zero-filled body changes nothing.
  // madeHash: a nonzero value is the hash that the made albedo is registered under, instead of one that the runtime
  // derives from the material. Materials that give the same madeHash share one made texture, which stays while one of
  // them lives, so give the same value only to albedos made the same way from the same textures. It must not be the hash
  // of a texture that the caller creates. It is not read when the material reads its albedo texture as it is.
  // Palette: with paletteTexture, u = pow(input, paletteGamma) and v = paletteRow. With paletteShade nonzero, the entry
  // is multiplied by paletteShade * input, as shaders that shade a palette by its gray value do.
  // Palette bands (revision 2): with paletteBands of 2 or more and a palette, the made albedo is paletteBands copies of
  // the albedo stacked along V, band k looked up at row paletteRow + (paletteRowEnd - paletteRow) * (k + 0.5) /
  // paletteBands. A caller that moves each vertex's V into a band, v' = (k + v) / paletteBands, gives each particle or
  // vertex its own palette row. The texture holds paletteBands times the albedo's texels.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a body it cannot read. Read by a runtime whose
  // QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...) reports revision 1 or later; the band fields by one
  // that reports revision 2 or later. A flat struct (docs/api-vnext-design.md, section 3.5). Added in 1.7, revision 2
  // in 1.9. Through the bridge for callers of 1.6 or later.
  #define REMIXAPI_MAX_PALETTE_BANDS 64u
  typedef struct remixapi_MaterialInfoMappingAlbedoEXT {
    remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT
    void*               pNext;
    uint32_t            bodySize;      // 32 for revision 1, 40 for revision 2
    uint32_t            revision;      // 1 or 2
    uint64_t            madeHash;      // 0 = a hash derived from the material
    uint32_t            paletteInput;  // REMIXAPI_PALETTE_INPUT_*
    uint32_t            paletteFlags;  // REMIXAPI_PALETTE_FLAG_*
    float               paletteGamma;  // 0 means 1
    float               paletteShade;  // 0 = off
    uint32_t            paletteBands;  // revision 2: 0 or 1 = one row, at most REMIXAPI_MAX_PALETTE_BANDS
    float               paletteRowEnd; // revision 2: the row of the last band's far edge, 0 to 1
  } remixapi_MaterialInfoMappingAlbedoEXT;

  // A screen distortion volume: a sphere that bends the view of what is behind it, as a game's refraction or
  // heat-haze shells do. The runtime hands the volumes to RemixFX effects (docs/RemixFx.md, "Distortion volumes");
  // it does not trace them and draws nothing for them by itself.
  // position: the sphere's center relative to the camera of this frame's SetupCamera, in world axes and units.
  // radius: in world units. strength: how far the effect bends the view; 0 bends nothing.
  // Added in 1.9.
  typedef struct remixapi_DistortionVolume {
    remixapi_Float3D position;
    float            radius;
    float            strength;
  } remixapi_DistortionVolume;

  // Replaces the frame's distortion volumes (at most REMIXAPI_MAX_DISTORTION_VOLUMES; the rest are dropped).
  // They stay until the next call: call it every frame they change, with count 0 to clear them.
  // Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a null array with a nonzero count.
  // Any thread. Not through the bridge. Added in 1.9.
  #define REMIXAPI_MAX_DISTORTION_VOLUMES 64u
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetDistortionVolumes)(
    const remixapi_DistortionVolume* volumes,
    uint32_t                         count);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_SetDistortionVolumes(
    const remixapi_DistortionVolume* volumes,
    uint32_t                         count);

  // One corner of a particle quad. 24 bytes.
  typedef struct remixapi_ParticleVertex {
    float    position[3];  // in the batch's space (remixapi_ParticleBatchInfo::transform), in world units
    float    texcoord[2];
    uint32_t color;        // 0xAARRGGBB, as remixapi_HardcodedVertex::color; multiplies the texture
  } remixapi_ParticleVertex;

  // remixapi_ParticleBatchInfo::blendMode.
  // Alpha: the particle covers what is behind it by its alpha (texture alpha x vertex alpha).
  #define REMIXAPI_PARTICLE_BLEND_ALPHA    0u
  // Additive: the particle adds its light, scaled by its alpha, and hides nothing behind it.
  #define REMIXAPI_PARTICLE_BLEND_ADDITIVE 1u

  // remixapi_ParticleBatchInfo::flags. Other bits are reserved and must be 0.
  // The quads are drawn in the order given. Without it the runtime sorts them back to front.
  #define REMIXAPI_PARTICLE_BATCH_FLAG_KEEP_ORDER       0x1u
  // The particles take no light from the scene: only emission.
  #define REMIXAPI_PARTICLE_BATCH_FLAG_UNLIT            0x2u
  // The texture coordinates clamp at the texture's edges in u or v instead of repeating.
  #define REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_U          0x4u
  #define REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_V          0x8u
  // Nothing of the batch is drawn behind a mirror, glass, water or a portal (a PSR surface), for particles that the
  // host also has traced, so they are seen there once.
  #define REMIXAPI_PARTICLE_BATCH_FLAG_HIDE_BEHIND_PSR  0x10u

  // Particles a host has already simulated, drawn as textured quads over the rendered frame by the raster particle
  // pass (documentation/RasterParticles.md, "Host particle batches"). They are lit like Remix's traced particles (the
  // volumetric radiance cache, and the sky provider's light for skyLight), fogged by the sky provider, depth-tested
  // against the scene with a soft fade, and drawn after the upscaler and before tone mapping. They are not part of the
  // ray-traced scene: they cast no light or shadow and are not seen in reflections, refractions or indirect light.
  // A batch is drawn in the frame of the next Present, like a DrawInstance, and must be submitted again every frame.
  // Batches are drawn back to front by their mean depth, before the raster pass's own rain and snow.
  typedef struct remixapi_ParticleBatchInfo {
    remixapi_StructType            sType;          // REMIXAPI_STRUCT_TYPE_PARTICLE_BATCH_INFO
    void*                          pNext;
    const remixapi_ParticleVertex* vertices;       // 4 per quad, around it in order: triangles (0, 1, 2) and (0, 2, 3)
    uint32_t                       quadCount;
    uint32_t                       blendMode;      // REMIXAPI_PARTICLE_BLEND_*
    uint32_t                       flags;          // REMIXAPI_PARTICLE_BATCH_FLAG_*
    uint32_t                       reserved0;      // 0
    uint64_t                       texture;        // a texture's hash (as the material texture slots take it); 0 = white
    float                          transform[3][4]; // batch space to world, rows; all zero = identity
    float                          emission[3];    // radiance added to the scene's light, in the scene's units;
                                                   // it is multiplied by the texture and the vertex color
    float                          softDistance;   // world units over which a particle fades out in front of the
                                                   // scene; 0 = a hard depth test
    float                          skyLight;       // 0..1, the share of the sky provider's light the particles take,
                                                   // as remixapi_MaterialInfoOpaqueSkyLitParticleEXT gives it,
                                                   // scaled by rtx.particles.skyAmbientScale
    uint32_t                       reserved1;      // 0
  } remixapi_ParticleBatchInfo;

  // Queues one batch of host particles for the frame (see remixapi_ParticleBatchInfo). The vertices are copied: the
  // caller may free them on return. Returns REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS for a null info or vertices with a
  // nonzero quadCount, an unknown blend mode or flag, or nonzero reserved fields. A batch whose texture is not loaded
  // (or unknown) is not drawn that frame. Call from the thread that calls DrawInstance. Not through the bridge.
  // Added in 1.17. Also exported by name, for hosts whose header predates the slot.
  typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DrawParticleBatch)(const remixapi_ParticleBatchInfo* info);
  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_DrawParticleBatch(const remixapi_ParticleBatchInfo* info);

  // NOTE: If adding a new function, append it at the END of the struct and bump REMIXAPI_VERSION_MINOR.
  //       Never insert, reorder, remove or reuse a slot: a client only knows the prefix of the struct
  //       that existed at its own version, and the runtime writes only that prefix.
  typedef struct remixapi_Interface {
    PFN_remixapi_Shutdown           Shutdown;
    PFN_remixapi_CreateMaterial     CreateMaterial;
    PFN_remixapi_DestroyMaterial    DestroyMaterial;
    PFN_remixapi_CreateMesh         CreateMesh;
    PFN_remixapi_CreateMeshBatched  CreateMeshBatched;
    PFN_remixapi_DestroyMesh        DestroyMesh;
    PFN_remixapi_SetupCamera        SetupCamera;
    PFN_remixapi_DrawInstance       DrawInstance;
    PFN_remixapi_CreateLight        CreateLight;
    PFN_remixapi_CreateLightBatched CreateLightBatched;
    PFN_remixapi_DestroyLight       DestroyLight;
    PFN_remixapi_DrawLightInstance  DrawLightInstance;
    PFN_remixapi_SetConfigVariable  SetConfigVariable;
    PFN_remixapi_AddTextureHash     AddTextureHash;
    PFN_remixapi_RemoveTextureHash  RemoveTextureHash;
    PFN_remixapi_CreateTexture      CreateTexture;
    PFN_remixapi_DestroyTexture     DestroyTexture;

    // DXVK interoperability
    PFN_remixapi_dxvk_CreateD3D9            dxvk_CreateD3D9;
    PFN_remixapi_dxvk_RegisterD3D9Device    dxvk_RegisterD3D9Device;
    PFN_remixapi_dxvk_GetExternalSwapchain  dxvk_GetExternalSwapchain;
    PFN_remixapi_dxvk_GetVkImage            dxvk_GetVkImage;
    PFN_remixapi_dxvk_CopyRenderingOutput   dxvk_CopyRenderingOutput;
    PFN_remixapi_dxvk_SetDefaultOutput      dxvk_SetDefaultOutput;
    PFN_remixapi_dxvk_GetTextureHash        dxvk_GetTextureHash;
    PFN_remixapi_dxvk_GetSharedD3D11TextureHandle dxvk_GetSharedD3D11TextureHandle;
    // Object picking utils
    PFN_remixapi_pick_RequestObjectPicking  pick_RequestObjectPicking;
    PFN_remixapi_pick_HighlightObjects      pick_HighlightObjects;

    PFN_remixapi_Startup            Startup;
    PFN_remixapi_Present            Present;
    // Camera-in-medium material. Kept adjacent to Present to mirror the
    // canonical upstream layout for backwards compatibility. Remix Plus
    // extension functions are appended below.
    PFN_remixapi_SetCameraMediumMaterial SetCameraMediumMaterial;

    // NOTE: REMIXAPI_PTR is required so the calling convention matches the
    // actual remixapi_GetUIState / remixapi_SetUIState entry functions
    // (which are __stdcall via REMIXAPI_CALL). On x64 this is moot — there's
    // a single calling convention — but on x86 (bridge client) the bare
    // `(*Fn)(...)` syntax defaulted to __cdecl and silently corrupted the
    // stack when callers invoked the __stdcall entry through the field.
    remixapi_UIState                (REMIXAPI_PTR *GetUIState)(void);
    remixapi_ErrorCode              (REMIXAPI_PTR *SetUIState)(remixapi_UIState state);

    // Optional extension functions (present starting in v0.5.1+)
    PFN_remixapi_RegisterCallbacks          RegisterCallbacks;
    PFN_remixapi_AutoInstancePersistentLights AutoInstancePersistentLights;
    PFN_remixapi_UpdateLightDefinition      UpdateLightDefinition;
    PFN_remixapi_DrawScreenOverlay          DrawScreenOverlay;
    PFN_remixapi_SetGameValue               SetGameValue;
    PFN_remixapi_RequestVramCompaction      RequestVramCompaction;
    PFN_remixapi_GetVramStats               GetVramStats;
    PFN_remixapi_RequestTextureVramFree     RequestTextureVramFree;
    PFN_remixapi_GetGameValue               GetGameValue;

    // Added in 1.1. The runtime writes them only for callers that pass 1.1 or later.
    PFN_remixapi_QueryStructSupport         QueryStructSupport;
    PFN_remixapi_TakeIgnoredStructs         TakeIgnoredStructs;

    // Added in 1.2. The runtime writes them only for callers that pass 1.2 or later. Through the bridge, the slots are
    // filled for callers that pass 1.5 or later, except ImportD3D11Buffer (docs/RemixApi.md, "v-next through the
    // bridge").
    PFN_remixapi_QueryFormatSupport         QueryFormatSupport;
    PFN_remixapi_CreateBufferFromData       CreateBufferFromData;
    PFN_remixapi_ImportD3D11Buffer          ImportD3D11Buffer;
    PFN_remixapi_ReleaseBuffer              ReleaseBuffer;
    PFN_remixapi_CreateMeshFromBuffers      CreateMeshFromBuffers;

    // Added in 1.3. The runtime writes them only for callers that pass 1.3 or later. Through the bridge, they are
    // filled for callers that pass 1.5 or later.
    PFN_remixapi_CreateHostBuffer           CreateHostBuffer;
    PFN_remixapi_BufferWritten              BufferWritten;
    PFN_remixapi_UpdateMeshFromBuffers      UpdateMeshFromBuffers;

    // Added in 1.4. The runtime writes them only for callers that pass 1.4 or later. Through the bridge, they are
    // filled for callers that pass 1.5 or later.
    PFN_remixapi_SetSceneConventions        SetSceneConventions;
    PFN_remixapi_DescribeInstances          DescribeInstances;
    PFN_remixapi_UpdateInstances            UpdateInstances;
    PFN_remixapi_DestroyInstances           DestroyInstances;

    // Added in 1.5. The runtime writes them only for callers that pass 1.5 or later.
    PFN_remixapi_ImportD3D9Buffer           ImportD3D9Buffer;
    PFN_remixapi_ImportD3D9TextureVNext     ImportD3D9TextureVNext;

    // Added in 1.9. The runtime writes it only for callers that pass 1.9 or later.
    PFN_remixapi_SetDistortionVolumes       SetDistortionVolumes;

    // Added in 1.17. The runtime writes it only for callers that pass 1.17 or later.
    PFN_remixapi_DrawParticleBatch          DrawParticleBatch;
  } remixapi_Interface;

  REMIXAPI remixapi_ErrorCode REMIXAPI_CALL remixapi_InitializeLibrary(
    const remixapi_InitializeLibraryInfo* info,
    remixapi_Interface*                   out_result);

  typedef remixapi_ErrorCode(REMIXAPI_CALL* PFN_remixapi_InitializeLibrary)(
    const remixapi_InitializeLibraryInfo* info,
    remixapi_Interface*                   out_result);

#ifndef REMIX_WINAPI_NO_LIBRARY_LOADER
  // Loads the Remix runtime DLL and finds remixapi_InitializeLibrary in it, for the loaders below.
  inline remixapi_ErrorCode REMIXAPI_CALL remixapi_lib_loadRemixDll(
    const wchar_t*                  remixD3D9DllPath,
    remixapi_HMODULE*               out_remixDll,
    PFN_remixapi_InitializeLibrary* out_initializeLibrary
  ) {
    if (remixD3D9DllPath == NULL || remixD3D9DllPath[0] == '\0') {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    remixapi_HMODULE remixDll = NULL;
    PFN_remixapi_InitializeLibrary pfn_InitializeLibrary = NULL;
    {
      // firstly, try the default method first, e.g. DLL is already loaded, 
      // DLL-s are around .exe, or an app has called SetDllDirectory
      {
        remixapi_HMODULE dll = LoadLibraryW(remixD3D9DllPath);
        if (dll) {
          remixapi_loader_PROC func = GetProcAddress(dll, "remixapi_InitializeLibrary");
          if (func) {
            remixDll = dll;
            pfn_InitializeLibrary = (PFN_remixapi_InitializeLibrary) func;
          } else {
            FreeLibrary(dll);
          }
        }
      }

      // then try raw user-provided 'remixD3D9DllPath' file
      if (!pfn_InitializeLibrary) {
        // set LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR to search 
        // dependency DLL-s in the folder of 'remixD3D9DllPath'
        remixapi_HMODULE dll = LoadLibraryExW(remixD3D9DllPath, NULL,
                                     REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                     REMIX_WINAPI_LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (dll) {
          remixapi_loader_PROC func = GetProcAddress(dll, "remixapi_InitializeLibrary");
          if (func) {
            remixDll = dll;
            pfn_InitializeLibrary = (PFN_remixapi_InitializeLibrary) func;
          } else {
            FreeLibrary(dll);
          }
        }
      }

      // at last, try to SetDllDirectory manually
      if (!pfn_InitializeLibrary) {
        wchar_t absoluteD3D9DllPath[REMIX_WINAPI_MAX_PATH];
        {
          unsigned ret = (unsigned)GetFullPathNameW(remixD3D9DllPath, REMIX_WINAPI_MAX_PATH, absoluteD3D9DllPath, NULL);
          if (ret == 0) {
            return REMIXAPI_ERROR_CODE_GET_FULL_PATH_NAME_FAILURE;
          }
        }
        wchar_t parentDir[REMIX_WINAPI_MAX_PATH];
        {
          int len = 0;
          for (int i = 0; i < REMIX_WINAPI_MAX_PATH; i++) {
            if (absoluteD3D9DllPath[i] == '\0') {
              break;
            }
            parentDir[i] = absoluteD3D9DllPath[i] == '/' ? '\\' : absoluteD3D9DllPath[i];
            ++len;
          }
          if (len <= 0 || len >= REMIX_WINAPI_MAX_PATH) {
            return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
          }
          parentDir[len] = '\0';
          for (int i = len - 1; i >= 0; --i) {
            if (parentDir[i] == '\\') {
              // remove one or more path separators
              for (int k = i; k >= 0; --k) {
                if (parentDir[k] == '\\') {
                  parentDir[k] = '\0';
                  continue;
                }
                break;
              }
              break;
            }
          }
          if (parentDir[0] == '\0') {
            return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
          }
        }

        // save the previous value that is in SetDllDirectory
        wchar_t dirToRestore[REMIX_WINAPI_MAX_PATH];
        {
          unsigned len = (unsigned)GetDllDirectoryW(REMIX_WINAPI_MAX_PATH, dirToRestore);
          if (len > 0 && len < REMIX_WINAPI_MAX_PATH - 1) {
            dirToRestore[REMIX_WINAPI_MAX_PATH - 1] = '\0';
          }
        }

        {
          int s = SetDllDirectoryW(parentDir);
          if (!s) {
            return REMIXAPI_ERROR_CODE_SET_DLL_DIRECTORY_FAILURE;
          }
        }

        remixapi_HMODULE dll = LoadLibraryW(absoluteD3D9DllPath);
        if (dll) {
          remixapi_loader_PROC func = GetProcAddress(dll, "remixapi_InitializeLibrary");
          if (func) {
            remixDll = dll;
            pfn_InitializeLibrary = (PFN_remixapi_InitializeLibrary) func;
          } else {
            FreeLibrary(dll);
          }
        }

        // restore the previous value
        {
          SetDllDirectoryW(dirToRestore);
        }
      }
    }

    if (!remixDll) {
      return REMIXAPI_ERROR_CODE_LOAD_LIBRARY_FAILURE;
    }
    if (!pfn_InitializeLibrary){
      return REMIXAPI_ERROR_CODE_GET_PROC_ADDRESS_FAILURE;
    }

    *out_remixDll = remixDll;
    *out_initializeLibrary = pfn_InitializeLibrary;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // Initializes the library with the given version. out_remixInterface is written only on success,
  // and the slots that the version does not know are null.
  inline remixapi_ErrorCode REMIXAPI_CALL remixapi_lib_initializeWithVersion(
    PFN_remixapi_InitializeLibrary pfn_InitializeLibrary,
    uint64_t                       version,
    remixapi_Interface*            out_remixInterface
  ) {
    remixapi_InitializeLibraryInfo info = { (remixapi_StructType)0 };
    {
      info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
      info.version = version;
    }
    remixapi_Interface remixInterface = { 0 };

    remixapi_ErrorCode status = pfn_InitializeLibrary(&info, &remixInterface);
    if (status == REMIXAPI_ERROR_CODE_SUCCESS) {
      *out_remixInterface = remixInterface;
    }
    return status;
  }

  inline remixapi_ErrorCode REMIXAPI_CALL remixapi_lib_loadRemixDllAndInitialize(
    const wchar_t*      remixD3D9DllPath,
    remixapi_Interface* out_remixInterface,
    remixapi_HMODULE*   out_remixDll
  ) {
    if (out_remixInterface == NULL || out_remixDll == NULL) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    remixapi_HMODULE remixDll = NULL;
    PFN_remixapi_InitializeLibrary pfn_InitializeLibrary = NULL;
    remixapi_ErrorCode status = remixapi_lib_loadRemixDll(remixD3D9DllPath, &remixDll, &pfn_InitializeLibrary);
    if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
      return status;
    }

    status = remixapi_lib_initializeWithVersion(pfn_InitializeLibrary,
                                                REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR,
                                                                      REMIXAPI_VERSION_MINOR,
                                                                      REMIXAPI_VERSION_PATCH),
                                                out_remixInterface);
    if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
      FreeLibrary(remixDll);
      return status;
    }

    *out_remixDll = remixDll;
    return status;
  }

  // Like remixapi_lib_loadRemixDllAndInitialize, but when the runtime rejects the header's version with
  // REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION, it initializes again with minVersion.
  // Pass REMIXAPI_VERSION_BASELINE to load on every 1.x runtime. The slots that the accepted version does not know
  // stay null, so check each newer slot before calling it. out_version, when not null, receives the accepted version.
  inline remixapi_ErrorCode REMIXAPI_CALL remixapi_lib_loadRemixDllAndInitializeMinVersion(
    const wchar_t*      remixD3D9DllPath,
    uint64_t            minVersion,
    remixapi_Interface* out_remixInterface,
    remixapi_HMODULE*   out_remixDll,
    uint64_t*           out_version
  ) {
    if (out_remixInterface == NULL || out_remixDll == NULL) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    remixapi_HMODULE remixDll = NULL;
    PFN_remixapi_InitializeLibrary pfn_InitializeLibrary = NULL;
    remixapi_ErrorCode status = remixapi_lib_loadRemixDll(remixD3D9DllPath, &remixDll, &pfn_InitializeLibrary);
    if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
      return status;
    }

    uint64_t version = REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH);
    status = remixapi_lib_initializeWithVersion(pfn_InitializeLibrary, version, out_remixInterface);
    if (status == REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION && minVersion < version) {
      version = minVersion;
      status = remixapi_lib_initializeWithVersion(pfn_InitializeLibrary, version, out_remixInterface);
    }
    if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
      FreeLibrary(remixDll);
      return status;
    }

    *out_remixDll = remixDll;
    if (out_version != NULL) {
      *out_version = version;
    }
    return status;
  }

  inline remixapi_ErrorCode REMIXAPI_CALL remixapi_lib_shutdownAndUnloadRemixDll(
    remixapi_Interface* remixInterface,
    remixapi_HMODULE    remixDll
  ) {
    if (remixInterface == NULL || remixInterface->Shutdown == NULL) {
      if (remixDll != NULL) {
        FreeLibrary(remixDll);
      }
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    remixapi_ErrorCode status = remixInterface->Shutdown();
    if (remixDll != NULL) {
      FreeLibrary(remixDll);
    }

    remixapi_Interface nullInterface = { 0 };
    *remixInterface = nullInterface;
    return status;
  }
#endif // !REMIX_WINAPI_NO_LIBRARY_LOADER

#ifdef __cplusplus
}
#endif // __cplusplus

// Native D3D11 host extensions. Resolve by name from the unified runtime.
// Register once on the game render thread; Shutdown releases only our reference.
// Render queues composition into a same-device single-sample render target.
// The selected swapchain's next Present ends the frame. render=false keeps raster output.
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_RegisterD3D11Device)(void* device);
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_RenderD3D11)(void* destination, remixapi_Bool render);

// Retained instances. Register a draw once and replay the whole table with
// one DrawRetainedInstances call per frame, instead of one DrawInstance per
// placement per frame. Changes are reported in a single batched call.
// Handles are nonzero. Destroy a retained instance before its mesh.
#define REMIXAPI_RETAINED_UPDATE_TRANSFORM  0x1u
#define REMIXAPI_RETAINED_UPDATE_VISIBILITY 0x2u
typedef struct remixapi_RetainedInstanceUpdate {
  uint64_t           handle;
  remixapi_Transform transform;   // absolute; valid with UPDATE_TRANSFORM
  uint32_t           flags;       // REMIXAPI_RETAINED_UPDATE_*
  remixapi_Bool      visible;     // valid with UPDATE_VISIBILITY
} remixapi_RetainedInstanceUpdate;
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_CreateRetainedInstance)(
  const remixapi_InstanceInfo* info, uint64_t* out_handle);
// Batched CreateRetainedInstance: registers count draws in one call (one lock,
// one command-stream submission) and writes their handles to out_handles[0..count).
// Nothing is created unless every info is valid. Optional named export
// ("remixapi_CreateRetainedInstances"); its presence is the capability check.
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_CreateRetainedInstances)(
  const remixapi_InstanceInfo* infos, uint32_t count, uint64_t* out_handles);
// Replace a registered draw's whole description (mesh, flags, instancing,
// bones, blend state). Keeps its visibility.
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_UpdateRetainedInstance)(
  uint64_t handle, const remixapi_InstanceInfo* info);
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_UpdateRetainedInstances)(
  const remixapi_RetainedInstanceUpdate* updates, uint32_t count);
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_DestroyRetainedInstances)(
  const uint64_t* handles, uint32_t count);
// sceneOrigin: 3 floats subtracted from every retained transform at replay.
// Null = no rebase. The host must rebase camera and lights to match.
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_DrawRetainedInstances)(
  const float* sceneOrigin);

// GPU screen overlay for a native D3D11 host: pass the host's UI render
// targets instead of CPU pixels (DrawScreenOverlay). Call on the thread that
// owns the registered immediate context. Each call records a GPU copy of every
// layer's mip 0 into a Remix-owned image on the host's command stream, after
// every draw issued before the call; the image is recreated only when the
// layer's size or format changes. The layer set replaces the previous one and
// keeps compositing every frame, over any DrawScreenOverlay image, until the
// next call; count 0 clears it. Layers composite bottom-first.
// Returns GENERAL_FAILURE while the runtime option rtx.enableGpuScreenOverlay
// is off (use DrawScreenOverlay instead), INVALID_ARGUMENTS for a texture it
// cannot copy (other device, multisampled, array, staging).
#define REMIXAPI_SCREEN_OVERLAY_LAYER_PREMULTIPLIED 0x1u  // RGB already multiplied by alpha
#define REMIXAPI_SCREEN_OVERLAY_MAX_LAYERS          8u
typedef struct remixapi_ScreenOverlayLayerD3D11 {
  void*    texture2D;  // ID3D11Texture2D* of the registered device
  uint32_t flags;      // REMIXAPI_SCREEN_OVERLAY_LAYER_*
  float    opacity;    // 0..1
  float    rect[4];    // destination x, y, width, height as output fractions; zero width or height = full output
} remixapi_ScreenOverlayLayerD3D11;
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_DrawScreenOverlayD3D11)(
  const remixapi_ScreenOverlayLayerD3D11* layers, uint32_t count);
// DrawScreenOverlayD3D11 with a per-layer alpha cutoff: where a layer's sampled
// alpha is at or below alphaCutoffs[i] (0..1) the layer is dropped and the output
// keeps its colour, as if the host had zeroed those pixels. 0 = no cutoff.
// alphaCutoffs may be null (same as DrawScreenOverlayD3D11), otherwise it holds
// count entries. Optional named export ("remixapi_DrawScreenOverlayD3D11Ex");
// its presence is the capability check.
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_DrawScreenOverlayD3D11Ex)(
  const remixapi_ScreenOverlayLayerD3D11* layers, uint32_t count, const float* alphaCutoffs);

// Replace the image behind a texture imported with ImportD3D11TextureEx
// (or ImportD3D11Texture) with a new D3D11 texture, keeping its handle, hash
// and texture-table slot: materials, meshes and instances that use the handle
// need no change and pick up the new image on the next frame. For streamed
// mip upgrades and downgrades of the same logical texture. token comes from
// PrepareD3D11Texture(Ex) exactly as for an import (same share / copy-on-write
// / copy and mip-cap rules); release it after the call returns. The old image
// is freed once no in-flight frame can read it (API materials created before
// the replace keep a reference to it until they are destroyed). If the handle
// was destroyed before the replace reaches the render thread, the replace is
// dropped. Returns GENERAL_FAILURE while the runtime option
// rtx.hostImport.enableInPlaceTextureReplace is off. Resolve by name
// ("remixapi_ReplaceD3D11TextureEx").
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_ReplaceD3D11TextureEx)(
  remixapi_D3D11TextureToken token, remixapi_TextureHandle handle, uint32_t encoding);

// Per-instance material override. Chain on remixapi_InstanceInfo (DrawInstance,
// CreateRetainedInstance, UpdateRetainedInstance). Every surface of the mesh is
// shaded with `material` instead of the material the mesh was created with, so
// a host can create one mesh per unique geometry and draw it with different
// materials. A null handle, or a handle that is not (or no longer) a live
// material, keeps the mesh's own material.
// With rtx.hostImport.shareGeometryAcrossMaterials on (default), instances of
// one mesh that carry this struct share one geometry copy and one BLAS across
// materials. Materials that alpha-test or blend (in the material or through
// remixapi_InstanceInfoBlendEXT) keep a geometry copy per material, so opacity
// micromaps stay per opacity texture. The option only changes sharing; the
// override is always applied.
// Check remixapi_GetInstanceMaterialOverrideVersion() (resolve by name) before
// relying on it: a runtime that predates it ignores the struct and shades with
// the mesh's own material.
typedef struct remixapi_InstanceInfoMaterialOverrideEXT {
  remixapi_StructType     sType;
  void*                   pNext;
  remixapi_MaterialHandle material;
} remixapi_InstanceInfoMaterialOverrideEXT;
// Returns the supported revision of remixapi_InstanceInfoMaterialOverrideEXT
// (currently 1). Optional named export ("remixapi_GetInstanceMaterialOverrideVersion").
typedef uint32_t (REMIXAPI_CALL* PFN_remixapi_GetInstanceMaterialOverrideVersion)(void);

// Decal draw order. Chain on remixapi_InstanceInfo (DrawInstance,
// CreateRetainedInstance(s), UpdateRetainedInstance) of an instance with a
// DECAL_* category bit. Where decals overlap, they are composited from the
// lowest sortOrder up, so a higher order lands on top. sortOrder is 0..255.
// A larger value makes the call return INVALID_ARGUMENTS, with or without a
// decal category. Without the struct a decal gets an order from the runtime:
// retained instances by creation, DrawInstance by draw order within the frame,
// both wrapping at 256. Instances without a decal category ignore it.
// UpdateRetainedInstance replaces the whole description, so an update without
// the struct returns the instance to a runtime order. The 32-bit bridge does
// not forward it. A runtime that predates it ignores the struct.
typedef struct remixapi_InstanceInfoDecalOrderEXT {
  remixapi_StructType sType;      // REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT
  void*               pNext;
  uint32_t            sortOrder;  // 0..255
} remixapi_InstanceInfoDecalOrderEXT;

// Device-local memory pressure as seen by the runtime's VRAM budget
// (rtx.vramBudget). budgetBytes is the driver's budget for the whole process
// (VK_EXT_memory_budget). usageBytes is the driver's usage for the whole process,
// so the host's own D3D11 resources on the shared device are included, minus the
// free space inside the runtime's memory blocks: new allocations fill that space
// first, and memory the host releases only adds to it. It also leaves out what the
// runtime only keeps for a quick return (rtx.memory.keepOutOfView), which goes
// before the host is asked for anything. level is the runtime's own
// pressure level, computed from usageBytes. The runtime reacts first (frees idle BLAS and
// scratch, shrinks caches, lowers the resolution of new texture copies); when
// requestHostRelease is set it has run out of cheap levers and asks the host to
// release content it can rebuild later, far content first, about
// bytesToRelease (what would bring usage back below the level-1 release point).
// level: 0 none, 1 elevated, 2 high, 3 critical. All zero while the option is
// off or VK_EXT_memory_budget is unavailable. Values are one frame old at most.
// Set structSize = sizeof(remixapi_MemoryPressureInfo) before the call. Any
// thread, no locks. Optional named export ("remixapi_GetMemoryPressure").
#define REMIXAPI_MEMORY_PRESSURE_NONE     0u
#define REMIXAPI_MEMORY_PRESSURE_ELEVATED 1u
#define REMIXAPI_MEMORY_PRESSURE_HIGH     2u
#define REMIXAPI_MEMORY_PRESSURE_CRITICAL 3u
typedef struct remixapi_MemoryPressureInfo {
  uint32_t structSize;          // in: sizeof(remixapi_MemoryPressureInfo)
  uint32_t level;               // REMIXAPI_MEMORY_PRESSURE_*
  uint32_t requestHostRelease;  // 1 = please release far content now
  uint32_t frame;               // runtime frame of the sample
  uint64_t usageBytes;          // device-local usage, whole process, minus free space inside runtime chunks
  uint64_t budgetBytes;         // device-local budget
  uint64_t bytesToRelease;      // usage above the level-1 release point
} remixapi_MemoryPressureInfo;
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_GetMemoryPressure)(
  remixapi_MemoryPressureInfo* out_info);

// What fills the memory: how much each kind of content takes, how much of it
// the runtime only keeps for later, and what still takes memory although the
// host or the game no longer uses it. The Remix menu and remix-dxvk.log show
// the same figures. Use it to find a leak in a host: counts of unused or
// released objects that keep growing are objects the host never destroys.
// The video memory figures are current. The figures about use come from a pass
// over the runtime's caches that starts about every 5 seconds, so they are a
// few seconds old, and 0 until the first pass is complete (frame is 0 then).
// Set structSize = sizeof(remixapi_MemoryReport) before the call. Any thread,
// but not every frame: once a second is enough. Added in 1.20. Optional named
// export ("remixapi_GetMemoryReport"). The 32-bit bridge forwards it, and the
// system memory figures are those of its 64-bit process then.

// Indices into remixapi_MemoryReport::contents.
#define REMIXAPI_MEMORY_CONTENT_GAME_TEXTURES           0u // Textures and render targets of the game's own device
#define REMIXAPI_MEMORY_CONTENT_GAME_BUFFERS            1u
#define REMIXAPI_MEMORY_CONTENT_MATERIAL_TEXTURES       2u // Replacement textures and textures made through this API
#define REMIXAPI_MEMORY_CONTENT_MESHES                  3u // Replacement meshes and meshes made through this API
#define REMIXAPI_MEMORY_CONTENT_SCENE_GEOMETRY          4u // The runtime's own copies of what is in the scene
#define REMIXAPI_MEMORY_CONTENT_ACCELERATION_STRUCTURES 5u
#define REMIXAPI_MEMORY_CONTENT_OPACITY_MICROMAPS       6u
#define REMIXAPI_MEMORY_CONTENT_RENDER_TARGETS          7u // The runtime's own render targets
#define REMIXAPI_MEMORY_CONTENT_OTHER_BUFFERS           8u
#define REMIXAPI_MEMORY_CONTENT_SLOTS                  16u // The other entries are 0

typedef struct remixapi_MemoryContent {
  uint64_t videoMemoryBytes;
  uint64_t keptBytes;       // part of videoMemoryBytes that nothing in the scene uses now
  uint64_t displacedBytes;  // lies in system memory now, because video memory was full
  uint64_t movedBytes;      // went to system memory for lack of room since the start
  uint64_t refusedCount;    // allocations left out for lack of room since the start
} remixapi_MemoryContent;

typedef struct remixapi_MemoryAmount {
  uint64_t bytes;
  uint32_t count;
  uint32_t reserved;        // 0
} remixapi_MemoryAmount;

typedef struct remixapi_MemoryReport {
  uint32_t structSize;                 // in: sizeof(remixapi_MemoryReport)
  uint32_t frame;                      // runtime frame of the last pass over the caches
  uint64_t videoMemoryBudgetBytes;     // what the driver lets the whole process use
  uint64_t videoMemoryUsedBytes;       // the driver's figure for the whole process
  uint64_t unusedBlockBytes;           // free space inside the runtime's memory blocks, part of the used bytes
  uint64_t processSystemMemoryBytes;   // private system memory of the process
  uint64_t availableSystemMemoryBytes; // system memory that no process uses
  remixapi_MemoryContent contents[REMIXAPI_MEMORY_CONTENT_SLOTS];
  // Textures that the game released and that still take memory. The next two are parts of it.
  remixapi_MemoryAmount releasedTextures;
  remixapi_MemoryAmount releasedTexturesInMaterials;  // named by materials made through this API
  remixapi_MemoryAmount releasedTexturesForTagging;   // kept by rtx.keepTexturesForTagging
  // D3D11 textures that the game released and that only a token of PrepareD3D11Texture keeps.
  remixapi_MemoryAmount releasedImportTextures;
  // Scene geometry without an object in the scene, with its acceleration structures.
  remixapi_MemoryAmount unusedGeometry;
  // Objects made through this API that nothing has used for 5 minutes. Materials have no bytes of their own.
  remixapi_MemoryAmount unusedMeshes;
  remixapi_MemoryAmount unusedMaterials;
  remixapi_MemoryAmount unusedTextures;
  // What the runtime dropped to free memory, and how many of these objects it needed again soon after.
  uint64_t droppedCount;
  uint64_t returnedCount;
} remixapi_MemoryReport;
typedef remixapi_ErrorCode (REMIXAPI_CALL* PFN_remixapi_GetMemoryReport)(
  remixapi_MemoryReport* out_report);

#endif // REMIX_C_H_
