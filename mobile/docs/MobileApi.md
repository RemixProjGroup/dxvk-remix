# Mobile API reference

The library implements the Remix Plus C API, version 1.13, from the unmodified header
[`public/include/remix/remix_c.h`](../../public/include/remix/remix_c.h). The desktop
[RemixApi.md](../../docs/RemixApi.md) describes each call. This page says what
is different on mobile.

## Using it from an engine

```cpp
#include "remix_mobile.h"            // instead of remix/remix_c.h

remixapi_InitializeLibraryInfo init = { REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO, NULL,
  REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH) };
remixapi_Interface remix;
remixapi_InitializeLibrary(&init, &remix);

remixapi_StartupInfo start = { REMIXAPI_STRUCT_TYPE_STARTUP_INFO };
if (remix.Startup(&start) != REMIXAPI_ERROR_CODE_SUCCESS) { /* no ray query on this phone: keep your own renderer */ }
remixapi_mobile_SetOutputSize(1280, 720);

// Every frame: SetupCamera, DrawInstance for each object, Present. Then show the picture:
remix.Present(NULL);
remixapi_MobileFrame frame = { sizeof(frame) };
remixapi_mobile_GetFrame(&frame);    // frame.pixels: RGBA8, sRGB, top row first
```

Link `libRemixPlusMobile.so`, or `dlopen` it and resolve `remixapi_InitializeLibrary`. `tests/api_test.cpp` is a complete host.

## Mobile-only exports

| Function | What it does |
| :-- | :-- |
| `remixapi_mobile_GetCaps` | GPU name, whether `Startup` can work, and what is missing. Callable before `Startup`. |
| `remixapi_mobile_SetOutputSize` | Output size in pixels, before `rtx.resolutionScale`. Default 1280x720. |
| `remixapi_mobile_GetFrame` | The newest finished frame. `pixels` is null until one is finished, and valid until the next `Present`. |
| `remixapi_mobile_GetStats` | Counts, memory, GPU and CPU time. |
| `remixapi_mobile_MenuTouch` | Hands a touch to the wrapper's menu. The wrapper reads Android's touches itself; this is for tests and unusual hosts. |

`Present` starts a frame and returns, so `GetFrame` is one frame behind. `mobile.syncPresent = True` waits for the GPU instead.

## Function table

| Slots | On mobile |
| :-- | :-- |
| `Startup`, `Shutdown`, `Present`, `RegisterCallbacks` | Work. `hwnd` and `hwndOverride` are ignored: there is no swapchain, read the frame with `GetFrame`. |
| `CreateMaterial`, `DestroyMaterial` | Work for opaque materials. See the struct table. |
| `CreateMesh`, `CreateMeshBatched`, `DestroyMesh` | Work. Skinning data is ignored. A new mesh appears once its acceleration structure is built, normally the same frame. |
| `SetupCamera` | World camera, by matrices or by `CameraInfoParameterizedEXT`. Sky and view-model cameras are accepted and ignored. Orthographic projections return `INVALID_ARGUMENTS`. |
| `DrawInstance` | Works. The nth draw of a mesh continues the nth draw of the frame before, for motion vectors. |
| `CreateLight`, `CreateLightBatched`, `UpdateLightDefinition`, `DestroyLight`, `DrawLightInstance` | Sphere, rect, disk and distant. Cylinder, dome and USD lights return `INVALID_ARGUMENTS`. `focusExponent` is ignored. |
| `CreateTexture`, `DestroyTexture` | RGBA8, BGRA8, and through `TextureInfoHostImportEXT::vkFormat` any format the GPU samples, ASTC and ETC2 included. Refer to a texture in a material as `L"0x<hash>"`; file paths are not loaded. |
| `AddTextureHash`, `RemoveTextureHash` | `rtx.uiTextures`, `rtx.ignoreTextures`, `rtx.hideInstanceTextures` and `rtx.skyBoxTextures` have an effect. Other `rtx.*Textures` sets are stored only. |
| `SetConfigVariable` | The keys in [`remix_mobile.conf`](../remix_mobile.conf) from "Speed" to "Texture tags"; `mobile.skipRaster` and the texture dump belong to the wrapper. Any other key returns `GENERAL_FAILURE`, as upstream does for unknown options. |
| `remixapi_GetConfigValue` (named export) | Reads every key that `SetConfigVariable` takes, and the texture sets. |
| `GetUIState`, `SetUIState` | Open and close the wrapper's touch menu: `NONE` closes it, `BASIC` opens it, `ADVANCED` opens it on the Textures page. Without the wrapper the state is only stored, since the menu is drawn by the wrapper. |
| `SetGameValue`, `GetGameValue` | Stored and returned. There is no graph logic. |
| `QueryStructSupport`, `TakeIgnoredStructs`, `QueryFormatSupport` | Work. `QueryFormatSupport` answers for textures only. |
| `dxvk_*`, `pick_*`, `SetCameraMediumMaterial`, `DrawScreenOverlay`, `GetVramStats`, `RequestVramCompaction`, `RequestTextureVramFree` | Return `GENERAL_FAILURE`. |
| Every other slot added after 1.0: buffers, meshes from buffers, instances by id, distortion volumes | Null. Check before calling, as the header asks. |

## Extension structs that are read

| Function | Structs |
| :-- | :-- |
| `CreateMaterial` | `OpaqueEXT` (albedo, opacity, roughness and metallic constants, roughness and metallic textures, alpha test, blend type), `OpaqueAlbedoTintEXT`, `TextureTransformEXT` |
| `SetupCamera` | `ParameterizedEXT`, `FrameEventsEXT` (camera cut and history invalid) |
| `DrawInstance` | `BlendEXT` (alpha test and blend mode), `MaterialOverrideEXT` |
| `CreateTexture` | `HostImportEXT` (`vkFormat` and the replace flag) |

Everything else is skipped and shows up in `TakeIgnoredStructs`. Of the base material, normal and tangent textures and sprite sheets are ignored.

Instance categories with an effect: `SKY`, `IGNORE`, `HIDDEN`, `WORLD_UI` (not traced), `ALPHA_BLEND_TO_CUTOUT`, `IGNORE_BAKED_LIGHTING`, `IGNORE_ALPHA_CHANNEL`.

## Errors

| Code | Meaning here |
| :-- | :-- |
| `HRESULT_NO_REQUIRED_GPU_FEATURES` | `Startup`: no Vulkan 1.2, `VK_KHR_acceleration_structure` or `VK_KHR_ray_query`. `GetCaps` names what is missing. |
| `INCOMPATIBLE_VERSION` | The caller's version is newer than 1.13, or an NVIDIA 0.x version. |
| `GENERAL_FAILURE` from `Present` | The GPU was lost. Call `Shutdown`; `Startup` may work again. |

## Porting a Windows host

- `remixapi_Path` is `const wchar_t*`, and `wchar_t` is 4 bytes on Android. Do not send these structs between a phone and a PC as raw bytes.
- `view` and `projection` use the D3D9 row-vector layout. A column-major OpenGL `float[16]` has the same bytes, so copy it as it is.
- A front face has `cross(v1 - v0, v2 - v0)` pointing at the viewer: clockwise in a left-handed world, counter-clockwise in a right-handed one.
- The renderer is new code. Pictures do not match the desktop runtime, and there is no DLSS, NRD, RTXDI or asset replacement.
