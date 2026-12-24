# Remix C API Reference

This page is the developer-facing reference for the Remix runtime's
plain-C API — every function a plugin or host application can call,
grouped by purpose. The header itself
([`public/include/remix/remix_c.h`](../public/include/remix/remix_c.h))
is the source of truth; this page exists to make it discoverable.

To write a plugin from scratch, start with the step-by-step
[Remix API plugin guide](../documentation/RemixApi-Plugin-Guide.md).

To move an integration from the public `rebased-9-19` runtime to this API, see
[`RemixApi-Migration.md`](RemixApi-Migration.md).

To get the best CPU and GPU performance from an integration, see
[`RemixApi-Performance.md`](RemixApi-Performance.md).

For SDK setup and the high-level mental model, see
[`RemixSDK.md`](../documentation/RemixSDK.md). For per-subsystem string-keyed conventions
that ride on top of the API (weather, etc.), see the
[Convention namespaces](#convention-namespaces) section.

The C++ wrapper at
[`public/include/remix/remix.h`](../public/include/remix/remix.h)
is a thin RAII layer over the same surface; the conventions documented
here apply to both.

---

## Consuming the header

The recommended pattern is to **vendor `remix_c.h` directly into your
project's `extern/` tree and include it as the type definition source**.
Do not hand-type the structs, do not generate bindings — the header is
small (about 2,000 lines), self-contained (no dependencies beyond `<stdint.h>`
and optionally `<windows.h>`), and ABI-stable within a major version.

A working CMake setup looks like this:

```cmake
# Auto-refresh the vendored header from a sibling dxvk-remix checkout
# at configure time. Falls back to the cached snapshot if no source is
# nearby (CI, fresh clones).
set(REMIX_HEADER_DST "${CMAKE_CURRENT_SOURCE_DIR}/extern/remix/remix_c.h")
foreach(REMIX_CANDIDATE
        "${CMAKE_CURRENT_SOURCE_DIR}/dxvk-remix/public/include/remix/remix_c.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../dxvk-remix/public/include/remix/remix_c.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../dxvk-remix/public/include/remix/remix_c.h")
    if(EXISTS "${REMIX_CANDIDATE}")
        file(COPY "${REMIX_CANDIDATE}" DESTINATION "${CMAKE_CURRENT_SOURCE_DIR}/extern/remix/")
        break()
    endif()
endforeach()

target_include_directories(MyPlugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/extern")
```

Then in source:

```c
#include "remix/remix_c.h"
```

Why this pattern dominates the alternatives:

| Property | Why it matters |
| :-- | :-- |
| **Header is the type source** | Zero hand-typed bindings → zero drift between plugin and runtime |
| **Configure-time auto-refresh** | Pulling latest API = recompile; no manual binding-regen step |
| **Cached snapshot in git** | Fresh clones / CI without dxvk-remix nearby still build |
| **Snapshot is the version pin** | The committed header IS the API contract for that build |

### Defines that affect the header

| Define | Effect |
| :-- | :-- |
| `REMIX_LIBRARY_EXPORTS` | Marks symbols as `dllexport`. Set when building the runtime; consumers leave this unset (default `dllimport`). |
| `REMIX_WINAPI_NO_INCLUDE` | Skips `<windows.h>`, declares the WinAPI types/imports the loader needs manually. |
| `REMIX_WINAPI_NO_LIBRARY_LOADER` | Skips the inline `remixapi_lib_loadRemixDllAndInitialize` helper and its imported loader symbols. Use when you load `d3d9.dll` yourself. |
| `REMIX_ALLOW_X86` | Drops the 64-bit static-assert. Required when building 32-bit consumers that talk to the runtime through the bridge. |

---

## Initialization & lifecycle

### `remixapi_InitializeLibrary`

```c
remixapi_ErrorCode remixapi_InitializeLibrary(
    const remixapi_InitializeLibraryInfo* info,
    remixapi_Interface*                   out_result);
```

The single entry point. Fills `out_result` with the function pointer
table (`remixapi_Interface`) used for every subsequent call. Pass
`REMIXAPI_VERSION_MAKE(major, minor, patch)` in `info->version`; an
incompatible runtime returns `REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION`.

Through the bridge, a call after the game's first `Direct3DCreate9` returns the
error of the 64-bit runtime when that did not initialize its API, for example because
the bridge and the runtime come from different releases. Before that first
`Direct3DCreate9` the 64-bit process does not run yet, so the call returns
`SUCCESS`, and later calls return errors or do nothing when the runtime has no API.

Convenience helpers `remixapi_lib_loadRemixDllAndInitialize` and
`remixapi_lib_shutdownAndUnloadRemixDll` exist in the header for
projects that want one-shot DLL load + initialize.

The runtime writes only the part of `remixapi_Interface` that the version in
`info->version` knows. A 1.0 caller gets the 41 slots of 1.0, and the slots
added later stay as the caller left them.

`remixapi_lib_loadRemixDllAndInitializeMinVersion(path, minVersion, &interf,
&dll, &version)` passes the header's version first. When the runtime rejects it
with `REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION`, it initializes again with
`minVersion`, and `version` receives the version that was accepted. Pass
`REMIXAPI_VERSION_BASELINE` (1.0.0) to load on every 1.x runtime, then check
each slot added after 1.0 for null before calling it.

### `QueryStructSupport` / `TakeIgnoredStructs` (1.1)

```c
remixapi_ErrorCode QueryStructSupport(uint32_t function, remixapi_StructType sType, uint32_t* out_revision);
remixapi_ErrorCode TakeIgnoredStructs(remixapi_IgnoredStruct* out_entries, uint32_t capacity, uint32_t* out_count);
```

Struct discovery, for plugins that chain extension structs. `function` is a
`REMIXAPI_FUNCTION_*` value: `CREATE_MATERIAL`, `CREATE_MESH` (with
`CreateMeshBatched`), `SETUP_CAMERA`, `DRAW_INSTANCE`, `CREATE_LIGHT` (with
`CreateLightBatched`), `CREATE_TEXTURE`, `UPDATE_LIGHT_DEFINITION`,
`RETAINED_INSTANCE` (`CreateRetainedInstance(s)`, `UpdateRetainedInstance`),
and the v-next functions `CREATE_MESH_FROM_BUFFERS` and
`UPDATE_MESH_FROM_BUFFERS` (1.2, 1.3), `SET_SCENE_CONVENTIONS` and
`DESCRIBE_INSTANCES` (1.4).

- `QueryStructSupport` writes 1 when the function reads `sType` chained on its
  info struct, and 0 when it would skip it. The function's root struct reports
  1. An unknown function returns `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS`.
  Through the bridge, the answer is 0 for every struct the bridge client does
  not forward, and for functions it does not forward at all (before 1.5 every
  v-next function). When several modules of a process initialise the API, the
  bridge answers and forwards for the newest version any of them passed (see
  `RemixApi-Migration.md`, "Two plugins in one process").
- `TakeIgnoredStructs` reports the chained structs that these functions
  skipped since the last call, one entry per (function, sType) with a count.
  It moves up to `capacity` entries into `out_entries` and sets `*out_count`
  to the number moved. With `out_entries` null it only reports how many
  entries wait. The log keeps up to 64 pairs between calls. Through the
  bridge, the entries are the bridge client's own drops, with
  `droppedByBridge = 1`.

Skipping is unchanged: old calls still accept and ignore structs they do not
read. Both functions may be called from any thread. They are not recorded by
`rtx.apiRecord`, since they change nothing. Callers that pass a version
before 1.1 do not get these slots.

### When a call fails

No C++ exception leaves the runtime. A call that fails inside, mostly because
memory ran out, returns `REMIXAPI_ERROR_CODE_GENERAL_FAILURE`, writes one
`[RemixAPI] <function> failed` line to the log and changes nothing:

- A create that failed has made no object. Its handle is not live, so the same
  create can be sent again, and there is nothing to destroy.
- An update that failed leaves the object as it was.
- When memory ran out, release what the game no longer shows, and wait a second
  or so before the next try. `remixapi_GetMemoryPressure` says how much to
  release.

A call can also succeed and run short of video memory later, when the render
thread builds the object. The host has nothing to do then: the runtime writes a
`[Memory]` line to the log, keeps showing what was there before, and tries again
until there is room. A new object can appear up to a second late.

### `Startup` / `Shutdown`

```c
remixapi_ErrorCode Startup(const remixapi_StartupInfo* info);
remixapi_ErrorCode Shutdown(void);
```

`Startup` activates the renderer for a given HWND. Optional flags on
`remixapi_StartupInfo` control sRGB conversion, swapchain ownership
(`forceNoVkSwapchain` for OpenGL / external present paths), and editor
mode. `Shutdown` unregisters the device and releases everything the runtime holds
for the host; a second call does nothing. A device made through `Startup` or
`dxvk_CreateD3D9` is released until it is destroyed. A game's own device that a
plugin registered with `dxvk_RegisterD3D9Device` stays alive: `Shutdown` releases
only the reference that registering took.

### `Present`

```c
remixapi_ErrorCode Present(const remixapi_PresentInfo* info);
```

Submits the current frame. `info->hwndOverride` lets a single-process
multi-window app retarget the present surface; pass `NULL` for the HWND
captured at `Startup`.

### `RegisterCallbacks`

```c
remixapi_ErrorCode RegisterCallbacks(
    PFN_remixapi_BridgeCallback beginSceneCallback,
    PFN_remixapi_BridgeCallback endSceneCallback,
    PFN_remixapi_BridgeCallback presentCallback);
```

Optional frame-boundary hooks. Mirrors the legacy bridge callback
semantics; useful for plugins that want to interleave work with the
runtime's frame timing without owning the render loop.

### `AutoInstancePersistentLights`

```c
remixapi_ErrorCode AutoInstancePersistentLights(void);
```

Applies the work that waits for the end of a frame (batched mesh and light
creates, light updates and destroys) and keeps every live light handle in the
frame. `Present`, `remixapi_RenderD3D11` and the D3D9 device's own `Present` call
it, so a host rarely needs to. Lights created with `CreateLight` are persistent
without it.

---

## D3D9 interop

These let an application share a D3D9Ex device with the runtime, pull
intermediate render targets out as Vulkan images, or hand off a
DXGI-shared D3D11 texture for cross-API compositing.

| Function | Purpose |
| :-- | :-- |
| `dxvk_CreateD3D9` | Create the runtime's `IDirect3D9Ex`. |
| `dxvk_RegisterD3D9Device` | Bind an `IDirect3DDevice9Ex` created by the runtime's `d3d9.dll`: one from `dxvk_CreateD3D9`, or a D3D9 game's own device. Any other device returns `REGISTERING_NON_REMIX_D3D9_DEVICE`. |
| `dxvk_GetExternalSwapchain` | Hand the app a `VkImage` + sync semaphores so it can present (e.g. via OpenGL interop). Requires `forceNoVkSwapchain=true` at startup. |
| `dxvk_GetVkImage` | Map a D3D9 surface to its underlying `VkImage`. |
| `dxvk_GetSharedD3D11TextureHandle` | Not implemented: returns `GENERAL_FAILURE` for valid arguments. Use the [external frame](#external-frame) or `remixapi_RenderD3D11`. |
| `dxvk_CopyRenderingOutput` | Blit one of the runtime's intermediate outputs (final color, depth, normals, object-picking ID) into a D3D9 surface the caller owns. |
| `dxvk_SetDefaultOutput` | Set the clear value the runtime uses when an intermediate output isn't produced this frame. |
| `dxvk_GetTextureHash` | Compute the runtime's content hash for a D3D9 texture (matches what `RtxOptions` keys would see). |
| `ImportD3D9Buffer` / `ImportD3D9TextureVNext` (1.5) | Hand a D3D9 buffer to the buffer meshes, or make a texture from a D3D9 texture ("D3D9 buffers and textures"). |

---

## External frame

### `remixapi_ConfigureExternalFrame` (named export)

```c
remixapi_ErrorCode remixapi_ConfigureExternalFrame(remixapi_ExternalFrameEXT* frame);
```

Shares the presented frame with another Vulkan device, in the same process
or another one, without a CPU readback. An editor uses it to show Remix's
output in its own viewport. It is not a slot in `remixapi_Interface`; resolve
it with `GetProcAddress(dll, "remixapi_ConfigureExternalFrame")`.

Call it after `Startup`, on the thread that calls `Present`. Set `sType` to
`REMIXAPI_STRUCT_TYPE_EXTERNAL_FRAME_EXT` (`0x4E560003`) and `version` to
`REMIXAPI_EXTERNAL_FRAME_VERSION` (1). On success the runtime fills in:

| Field | Value |
| :-- | :-- |
| `width`, `height` | The back buffer size. |
| `format` | `VK_FORMAT_R8G8B8A8_UNORM`. |
| `memoryTypeIndex`, `allocationSize` | Of the dedicated allocation. Use both for the import. |
| `deviceUUID` | `VkPhysicalDeviceIDProperties::deviceUUID` of the runtime's device. The consumer must use the same physical device. |
| `memoryHandle` | NT handle, `VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT`. |
| `readySemaphore`, `releasedSemaphore` | NT handles of binary semaphores, `VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT`. |

The handles are new and belong to the caller, which duplicates them into the
consumer process and closes its own. The consumer creates its image with the
same parameters the runtime used: 2D, one mip, one layer, no flags, optimal
tiling, exclusive sharing, usage `TRANSFER_SRC | TRANSFER_DST | SAMPLED`,
`VkExternalMemoryImageCreateInfo` with the OPAQUE_WIN32 type, and binds the
imported memory through a dedicated allocation.

Every `Present` while the export is on:

1. copies the back buffer into the image, right before the swapchain blit;
2. releases the image to `VK_QUEUE_FAMILY_EXTERNAL` in `VK_IMAGE_LAYOUT_GENERAL`;
3. signals `readySemaphore` in the same submission.

When `Present` returns, the submission that signals `readySemaphore` is
already in the Vulkan queue, so the consumer can submit its wait at once.
While the export is on, `Present` waits on the CPU for the runtime's command
stream and submission threads to reach that submission. It never waits for
the GPU.

From the second frame on, the copy waits on `releasedSemaphore` on the GPU
first, and acquires the image from `VK_QUEUE_FAMILY_EXTERNAL` in `GENERAL`.
The consumer, for each ready: waits on `readySemaphore`, acquires the image
from `VK_QUEUE_FAMILY_EXTERNAL` in `GENERAL`, reads it, releases it to
`VK_QUEUE_FAMILY_EXTERNAL` in `GENERAL` and signals `releasedSemaphore`. The
runtime never writes the image twice without a released in between, so a
consumer that stops answering stalls the runtime's graphics queue. Stop the
export before the consumer goes away.

The image holds the back buffer: the frame after tone mapping and upscaling,
in the presented, display-encoded values. It does not hold the developer menu
or other overlays drawn into the swapchain image, or frames made by frame
generation (DLSS-G or AMD FSR). With frame generation on, the export carries the
rendered frames only. A back buffer resized without a new call is scaled into
the existing image.

`frame == NULL` stops the export. A new call replaces the image and the
semaphores, for example after the window was resized. The runtime frees its
references to the old set once its own GPU work on it is done. It does not wait
for the old set's last released, and the consumer keeps whatever it imported.

Returns:

- `REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED` before `Startup`.
- `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` for a wrong `sType`.
- `REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION` for an unknown `version`.
- `REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE` (`0x4E560001`) when the device has
  no `VK_KHR_external_memory_win32` or `VK_KHR_external_semaphore_win32`, when
  the device presents into an external swapchain (`forceNoVkSwapchain`), or when
  the back buffer is multisampled, sRGB or floating point.
- `REMIXAPI_ERROR_CODE_GENERAL_FAILURE` when the image or semaphores cannot be
  created or exported.

If the back buffer stops being copyable later, the export stops with a warning
in the log. The developer menu's Dev Settings tab shows the state as
"External frame: off", the size, or "unavailable" with the reason.

---

## Camera

### `SetupCamera`

```c
remixapi_ErrorCode SetupCamera(const remixapi_CameraInfo* info);
```

Submits the active camera for the frame. `remixapi_CameraInfo` carries
view/projection matrices and a `remixapi_CameraType` (`WORLD`, `SKY`,
`VIEW_MODEL`). For applications that don't have a matrix-form camera
ready, attach `remixapi_CameraInfoParameterizedEXT` via the `pNext`
chain to specify position/forward/up/right + FOV + aspect + planes.

### Camera frame events (`remixapi_CameraInfoFrameEventsEXT`)

Chain `remixapi_CameraInfoFrameEventsEXT` on the main camera's
`remixapi_CameraInfo` to state events the runtime would otherwise have
to guess. `flags` takes `REMIXAPI_CAMERA_FRAME_EVENT_*`:

| Flag | Effect |
| :-- | :-- |
| `CAMERA_CUT`, `HISTORY_INVALID` | Temporal history (denoiser, upscaler, ReSTIR) restarts this frame. The scene is not cleared. |
| `ORIGIN_SHIFT` | Every render-space position moved by `originShift` this frame (new = old + `originShift`). The camera history moves with it, so the shift is neither camera motion nor a cut. |

Retained instances follow the origin given to `DrawRetainedInstances`.
A runtime that predates the struct ignores it.

### `SetCameraMediumMaterial`

```c
remixapi_ErrorCode SetCameraMediumMaterial(const remixapi_CameraMediumInfo* info);
```

Sets the medium (typically a translucent material — water, fog, etc.)
the camera is currently *inside*. The runtime uses this for
view-dependent absorption and refraction.

---

## Materials

### `CreateMaterial` / `DestroyMaterial`

```c
remixapi_ErrorCode CreateMaterial(
    const remixapi_MaterialInfo*  info,
    remixapi_MaterialHandle*      out_handle);

remixapi_ErrorCode DestroyMaterial(remixapi_MaterialHandle handle);
```

Materials use a Vulkan-style `pNext` extension chain. `remixapi_MaterialInfo`
is the base; attach exactly one of the type-specific extensions:

| Extension | When to use |
| :-- | :-- |
| `remixapi_MaterialInfoOpaqueEXT` | Standard PBR opaque (albedo / roughness / metallic / normal / height / emissive). |
| `remixapi_MaterialInfoOpaqueSubsurfaceEXT` | Foliage / skin — chains *after* `OpaqueEXT`. See [`FoliageSystem.md`](../documentation/FoliageSystem.md). |
| `remixapi_MaterialInfoTranslucentEXT` | Glass, water, refractive media. |
| `remixapi_MaterialInfoPortalEXT` | Ray portals. |

`info->hash` is the material's handle: a repeated create with the same hash
and description returns at once, and one with a different description replaces
the material. Replacement assets are looked up by the material's runtime content
hash, not by `info->hash`, unless the material carries an
[asset key](#asset-keys-remixapi_assetkeyext). A zero-filled
`remixapi_MaterialInfoOpaqueEXT` has `alphaTestType` 0 (never passes), which hides
the surface; use 7 (always) for opaque surfaces.

Optional extensions chain next to the type-specific one:

| Extension | When to use |
| :-- | :-- |
| `remixapi_MaterialInfoTextureTransformEXT` | Scale, rotate, offset or scroll all of an opaque or translucent material's textures. Not forwarded by the 32-bit bridge. See [`TextureTransforms.md`](../documentation/TextureTransforms.md). |
| `remixapi_MaterialInfoOpaqueClearCoatEXT` | Coated and lacquered surfaces: a clear coat (a second, dielectric GGX specular lobe over the base) and a pearlescent albedo shift towards grazing angles. Opaque only. Check `remixapi_GetClearCoatMaterialVersion`. Not forwarded by the 32-bit bridge. See [`ClearCoatMaterial.md`](../documentation/ClearCoatMaterial.md). |
| `remixapi_MaterialInfoOpaqueSkyLitParticleEXT` | `skyLitParticle`: a particle drawn with the material also takes the sky provider's light (NUMOS, clouds included), scaled by `rtx.particles.skyAmbientScale`. Only for particles that see open sky, such as rain, snow or outdoor dust. Opaque only. Check `remixapi_GetSkyLitParticleMaterialVersion`. Forwarded by the 32-bit bridge. |
| `remixapi_MaterialInfoOpaqueDetailLayersEXT` | A detail normal map and a masked layer (albedo, roughness and metallic towards constants) read with the mesh's second texture coordinate set, for example a tiled detail normal and worn edges. Opaque only. Check `remixapi_GetSecondaryTexcoordVersion`. Not forwarded by the 32-bit bridge. See [`SecondaryTexcoordLayers.md`](../documentation/SecondaryTexcoordLayers.md). |
| `remixapi_MaterialInfoOpaqueDetailLayerWeightsEXT` | Weights the detail layers per vertex by a vertex colour channel: the detail normal's strength, and a threshold on the layer mask. Next to `remixapi_MaterialInfoOpaqueDetailLayersEXT` only. Check `remixapi_GetSecondaryTexcoordVersion` >= 2. Not forwarded by the 32-bit bridge. See [`SecondaryTexcoordLayers.md`](../documentation/SecondaryTexcoordLayers.md#vertex-colour-weights). |

### Material descriptions (1.6)

```c
typedef struct remixapi_TextureSlot {
  uint64_t texture;      // a texture's hash, 0 = the material's own field
  uint32_t channel;      // REMIXAPI_TEXTURE_CHANNEL_R, _G, _B, _A, _LUMINANCE
  uint32_t flags;        // REMIXAPI_TEXTURE_SLOT_FLAG_INVERT, _SRGB
  float    scale;        // value = sample * scale + bias; 0 means 1
  float    bias;
  uint32_t encoding;     // normal slot: REMIXAPI_TEXTURE_ENCODING_NONE or _NORMAL_TANGENT_XY
  uint32_t texcoordSet;  // 0
} remixapi_TextureSlot;

typedef struct remixapi_MaterialInfoMappingEXT {  // flat, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT
  remixapi_StructType  sType;
  void*                pNext;
  uint32_t             bodySize;       // 272
  uint32_t             revision;       // 1
  remixapi_TextureSlot albedo, normal, roughness, metallic, emissive, alpha, height;
  uint32_t             alphaSource;    // REMIXAPI_ALPHA_SOURCE_*
  uint32_t             vertexColor;    // REMIXAPI_VERTEX_COLOR_*
  float                albedoTint[3];  // all zero means (1, 1, 1)
  float                albedoFloor;    // 0 = off
  uint64_t             paletteTexture; // 0 = off
  float                paletteRow;
  uint32_t             _reserved;
} remixapi_MaterialInfoMappingEXT;
```

Phase 5a of the v-next API ([api-vnext-design.md](api-vnext-design.md),
sections 7.1 to 7.3 and 7.5). Chain `remixapi_MaterialInfoMappingEXT` on a
`remixapi_MaterialInfo` that carries `remixapi_MaterialInfoOpaqueEXT`, and the
material reads the engine's own textures and parameters: which channel of which
texture feeds which input, with a scale and bias, where the opacity comes from,
and how the vertex color applies. A runtime without the struct uses the base
fields, so fill those with a usable fallback and check
`QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL,
REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT)` before relying on it.

**Slots.** A slot names its texture by hash, the value `CreateTexture`,
`ImportD3D11TextureEx` and `ImportD3D9TextureVNext` register it under (on a
64-bit host also the handle's value). A slot with texture 0 leaves the
material's own field for that input as it is. Color slots (albedo, emissive)
read R, G and B and apply `scale` and `bias` to each. Scalar slots (roughness,
metallic, alpha, height) read `channel`, where `LUMINANCE` is
0.2126 R + 0.7152 G + 0.0722 B of the stored values. `INVERT` takes 1 - value
before scale and bias, and `SRGB` linearizes a scalar channel first. The normal
slot reads X from R (or from A with `channel` A, for two-channel maps that keep
X in alpha) and Y from G; `INVERT` flips Y, and `encoding`
`NORMAL_TANGENT_XY` reads it as unsigned tangent X / Y with Z rebuilt.

| `alphaSource` | Opacity |
| :-- | :-- |
| `REMIXAPI_ALPHA_SOURCE_ALBEDO_ALPHA` | The albedo texture's alpha. |
| `REMIXAPI_ALPHA_SOURCE_ALBEDO_LUMINANCE` | The luminance of the albedo texture's sample. |
| `REMIXAPI_ALPHA_SOURCE_SLOT` | The alpha slot's texture and channel. |
| `REMIXAPI_ALPHA_SOURCE_NONE` | Opaque, e.g. BC1 data whose alpha means something else. |
| `REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB` | The largest of the albedo texture's stored R, G and B, for masks that mark the background black in every channel (1.7, mapping revision 2). |

With `ALBEDO_ALPHA` or `ALBEDO_LUMINANCE`, the alpha slot's `scale`, `bias`
and `INVERT` still apply. Alpha test and blending stay
`remixapi_MaterialInfoOpaqueEXT`'s.

**Tints and palettes.** `albedoTint` multiplies the albedo texture as
`remixapi_MaterialInfoOpaqueAlbedoTintEXT` does (gamma space); with that struct
chained too, the two multiply. With `albedoFloor` above 0 the albedo is
`max(albedo * albedoTint, albedoFloor)` per channel. `paletteTexture` replaces
the albedo's color with `palette(u = luminance, v = paletteRow)`, read with
linear filtering; the albedo's alpha stays.

**The made albedo (1.7).** Chain `remixapi_MaterialInfoMappingAlbedoEXT`
(flat, `REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT`, body 32 bytes,
40 for revision 2)
next to the mapping to say how its made albedo is made and named. A
zero-filled body changes nothing, and without the mapping it is not read.

```c
typedef struct remixapi_MaterialInfoMappingAlbedoEXT {
  remixapi_StructType sType;
  void*               pNext;
  uint32_t            bodySize;      // 32, or 40 for revision 2
  uint32_t            revision;      // 1 or 2
  uint64_t            madeHash;      // 0 = a hash derived from the material
  uint32_t            paletteInput;  // REMIXAPI_PALETTE_INPUT_LUMINANCE, _R, _G, _B
  uint32_t            paletteFlags;  // REMIXAPI_PALETTE_FLAG_INPUT_SRGB, _LINEAR
  float               paletteGamma;  // 0 means 1
  float               paletteShade;  // 0 = off
  uint32_t            paletteBands;  // revision 2 (1.9): 0 or 1 = one row, at most 64
  float               paletteRowEnd; // revision 2 (1.9): the far edge of the last band's rows
} remixapi_MaterialInfoMappingAlbedoEXT;
```

- `madeHash` registers the made albedo under the caller's hash instead of one
  derived from the material, so a host can keep the hash its converted texture
  had (texture lists in `rtx.conf`, replacements and captures keep matching).
  Materials that give the same `madeHash` share one made texture, which stays
  while one of them lives, so give the same value only to albedos made the same
  way from the same textures. It must not be the hash of a texture the caller
  creates: the runtime then makes nothing and the material reads that texture.
- The palette fields reproduce a shader's palette lookup. The lookup reads
  `paletteInput` of the albedo (after its scale and bias), linearized first
  with `INPUT_SRGB`, at u = pow(input, `paletteGamma`) and v = `paletteRow`.
  With `paletteShade` nonzero the entry is multiplied by
  `paletteShade * input`. With `LINEAR` the palette is read as its format
  decodes it (an sRGB palette is filtered in linear space), the shaded entry
  is clamped to 1, and the made albedo holds it gamma-encoded; without it the
  palette's stored values are used, as without the struct.
- Palette bands (revision 2, 1.9) give each vertex its own palette row, as
  particles whose engine picks a row per particle need (fire that is white-hot
  in its core and orange at its edges). With `paletteBands` of 2 or more and a
  palette, the made albedo is `paletteBands` copies of the albedo stacked along
  V, band k looked up at row `paletteRow + (paletteRowEnd - paletteRow) *
  (k + 0.5) / paletteBands`. The host moves each vertex's V into the band of
  its row, `v' = (k + v) / paletteBands`, keeping v inside 0..1 (no V
  wrapping). The texture holds `paletteBands` times the albedo's texels.
- `QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL,
  REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT)` reports revision 2
  on a runtime that reads the bands, 1 on one that reads only the revision 1
  body. An unknown input or flag, a negative or non-finite gamma or shade,
  more than 64 bands, a non-finite `paletteRowEnd`, or a body shorter than 32
  bytes returns `INVALID_ARGUMENTS`. The band fields are read only from a
  revision 2 body of 40 bytes or more.
- A made albedo is an RGBA8 copy made once on the GPU, so a palette or a
  luminance alpha saves the host's CPU decode, not memory: the source texture
  stays next to the copy for as long as the host keeps it.

**Vertex color.**

| `vertexColor` | Effect |
| :-- | :-- |
| `REMIXAPI_VERTEX_COLOR_IGNORE` | None. |
| `REMIXAPI_VERTEX_COLOR_MULTIPLY_ALBEDO` | Albedo and emissive by RGB, opacity by A. |
| `REMIXAPI_VERTEX_COLOR_ALPHA_ONLY` | Opacity by A. |
| `REMIXAPI_VERTEX_COLOR_MULTIPLY_RGB` | Albedo and emissive by RGB. |

It works as a D3D9 texture stage that modulates the texture by the diffuse
color, so it applies to an instance whose texture stage state is the default:
an `InstanceInfoBlendEXT` that sets its own stages keeps them, and the alpha
part does not apply while an [instance tint](#instance-tints-16) multiplies the
opacity.

**Where the work runs.** A slot the material reads as it is uses the texture
itself, compressed or not: an albedo with alpha in A and no scale, bias,
palette or floor; a scalar slot that reads R with no scale, bias or flag; an
emissive with no scale or bias; a normal that reads X from R without `INVERT`
(with `NORMAL_TANGENT_XY`, a second name for the same image under that
encoding). Any other slot is made once, when the material is created, into an
RGBA8 texture with the source's mips, by a compute pass on the GPU that samples
the sources as they are (BC included). Nothing is decoded on the CPU, and the
material code of the path tracer is unchanged. To keep a BC texture compressed,
upload it in the layout the material reads, or give it its encoding at upload
(`remixapi_TextureInfoHostImportEXT::encoding`).

**Rules.**

- The slot textures must exist before `CreateMaterial`. A made texture is made
  from the textures as they are then, so a host that replaces a source texture
  creates the material again (a repeat of the same description returns at
  once, so destroy it first or change the description).
- A mapping that cannot be read returns `INVALID_ARGUMENTS`: an unknown
  channel, flag or `alphaSource` (`ALBEDO_MAX_RGB` needs a runtime that reports
  revision 2), `texcoordSet` not 0, a non-finite scale,
  bias, tint or floor, an alpha texture without `ALPHA_SOURCE_SLOT` (or the
  reverse), an alpha source, palette, floor or scale on an albedo without a
  texture, a body shorter than revision 1, or no
  `remixapi_MaterialInfoOpaqueEXT` in the chain.
- `DestroyMaterial` frees the textures the material made.
- `rtx.apiRecord` does not record the mapping. The runtime logs a warning once.

### Dielectric specular (1.10)

```c
typedef struct remixapi_MaterialInfoDielectricSpecularEXT {
  remixapi_StructType sType;         // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT
  void*               pNext;
  uint32_t            bodySize;      // 24 for revisions 1 and 2
  uint32_t            revision;      // 2
  remixapi_Float3D    dielectricSpecular;
  uint32_t            flags;         // REMIXAPI_DIELECTRIC_SPECULAR_FLAG_*; 0 in revision 1
} remixapi_MaterialInfoDielectricSpecularEXT;
```

The reflectance at normal incidence (F0) of an opaque material's non-metal
texels, in linear RGB, in place of the standard 0.04. It is for content that
authors a specular level and colour per material, such as spec/gloss content
whose painted tiles carry a strong coloured highlight and whose hair carries
almost none.

- Chain it anywhere in the `remixapi_MaterialInfo` chain of a material with
  `remixapi_MaterialInfoOpaqueEXT`.
- With a `SMOOTHNESS_IN_GREEN` roughness texture
  (`remixapi_MaterialInfoOpaqueSpecGlossEXT`), F0 is `dielectricSpecular` times
  the texel's specular level (red). Otherwise it is `dielectricSpecular`.
- Metal texels keep their albedo as F0, and the grazing reflectance is 1 as for
  every material.
- Components are clamped to [0, 1]. (0, 0, 0) is the standard F0.
- Applied while `rtx.hostImport.enableMaterialDielectricSpecular` is on
  (default off). A host that sends the struct turns the option on itself.
- `QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...)` reports
  revision 2 (revision 1 without the flag below). A flat struct; the bridge
  carries it as bytes.
- The value folds into the material's content hash only when it is set, so the
  keys of materials without it are unchanged.
- The material's BSDF entry carries it (the extension entry after the
  material's own, documentation/SurfaceMaterialExtension.md), so a material
  that sets it takes two extension entries (128 bytes) on the GPU.
- `rtx.apiRecord` does not record it: a replay shows the standard F0.
- Revision 2, `REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY`: the F0 lights
  the material's highlights from light sources only, and the reflections it
  samples of its surroundings use at most 0.04. This matches content whose
  shading draws light highlights but no reflections on the material (for
  example, an engine that reflects its surroundings only on materials with an
  environment map). Applied while
  `rtx.hostImport.enableDielectricSpecularDirectOnly` is also on (default
  off). Sampled reflections reused by ReSTIR GI are evaluated with the full
  F0. `QueryStructSupport` reports revision 2.

---

### `remixapi_UpdateMaterial` (named export)

```c
remixapi_ErrorCode remixapi_UpdateMaterial(remixapi_MaterialHandle handle, const remixapi_MaterialInfo* info);
```

Changes a live material and keeps its handle. It takes the same description as `CreateMaterial`, with `hash` 0 or
equal to the handle. Use it for wetness, emissive changes and tints. Applied in command-stream order, from any thread.

| The description changes | Result |
| :-- | :-- |
| Nothing | `SUCCESS`, no work. |
| Plain parameters (roughness, metallic, albedo and emissive constants, tint, subsurface values, and so on), or the normal, tangent, roughness, metallic, emissive, or subsurface textures | `SUCCESS`. The material's GPU data is written in place. No instance, geometry or BLAS rebuilds. Every user sees it next frame, including instances that use it through `remixapi_InstanceInfoMaterialOverrideEXT`. |
| The alpha test, blend state, `opacityConstant`, `alphaIsThinFilmThickness`, the albedo texture, filter or wrap modes, the sprite sheet, displacement or the height texture, the subsurface diffusion profile, or the asset key | `SUCCESS`. Same as `CreateMaterial` with changed data: every user rebuilds, because BLAS flags, opacity micromaps and instance state depend on these. |
| The material type (opaque, translucent, portal) | `INVALID_ARGUMENTS`. The material stays as it was. |

A handle that is not live returns `INVALID_ARGUMENTS`.

An in-place update keeps the material's hash, so mods and asset keys that matched it still match. A mod that replaces
the material wins over the update, as it wins over the description. An instance whose runtime patches its material
(world-space UI, the emissive blend override), or a particle system spawned from the material, makes later updates of
that material rebuild its users.

A material with no users at the moment is updated in place too, so a user that comes back sees the new values. The
write is uploaded to the GPU in the next frame even when nothing else in the scene changed.

Replaced textures stay alive until the GPU is done with them.

The `[MaterialUpdate]` log line reports the totals: `inPlace`, `rebuilt`, `slotsPatched`, `staticUploads` (uploads that
only updates caused, in frames whose scene was unchanged) and `liveSlots` (the surface material slots the live materials
hold).

### Specular occlusion (1.11, rev 2 in 1.19)

```c
typedef struct remixapi_MaterialInfoSpecularOcclusionEXT {
  remixapi_StructType sType;   // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT
  void*               pNext;
  uint32_t            bodySize; // 24 for revision 1, 32 for revision 2
  uint32_t            revision; // 1 or 2
  float               occlusionConstant; // [0, 1]; 0 means 1
  float               strength;          // [0, 1]; 0 means 1
  uint32_t            flags;             // reserved, 0
  uint32_t            reserved;          // 0
  // Revision 2 (bodySize >= 32):
  uint64_t            occlusionTexture;  // hash of a texture created via remixapi_CreateTexture; 0 = none
} remixapi_MaterialInfoSpecularOcclusionEXT;
```

- Chained to an opaque material (`remixapi_MaterialInfoOpaqueEXT`). Declares
  how much of the material's reflection is blocked by the small relief its
  normal map stands for (gaps between wood chips, pores, cracks), which a path
  tracer cannot see. `occlusionConstant` is an ambient occlusion value: the
  share of open directions above the surface, 1 = none blocked. Revision 2 adds
  `occlusionTexture` (the hash of a linear texture created via
  `remixapi_CreateTexture`, 0 = none), whose red channel multiplies
  `occlusionConstant` per pixel.
- The runtime turns it into a factor on the material's final F0 with a
  cone-cone estimate (Oat and Sander 2007, Jimenez and others 2016): the
  reduction grows toward grazing view angles and on smoother surfaces, and is
  1 at an occlusion of 1. `strength` blends between no effect (0 is read as 1,
  so set a small value for a weak effect) and the full estimate. The grazing
  reflectance follows the F0 (`rtx.opaqueMaterial.grazingFollowsBaseReflectivity`
  is forced on with it). Every path sees the same F0, so lights, sampled
  reflections, RTXDI, ReSTIR GI and the denoiser guides agree. The occluded
  energy is lost, not given to the diffuse.
- Applied while `rtx.specularOcclusion.enable` is on (default off). Off, or
  with an occlusion of 1 and no texture, the material is rendered as without
  the struct.
- `QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...)` reports
  revision 2. A flat struct; the bridge carries it as bytes. Revision 1 callers
  (`bodySize == 24`, `revision == 1`) remain accepted without a texture. A
  runtime that does not know it ignores it.
- The values fold into the material's content hash only when they differ from
  1 (and an empty texture adds nothing), so the keys of materials without it
  are unchanged. USD materials can set the same values with
  `inputs:specular_occlusion_constant`, `inputs:specular_occlusion_strength`,
  and `inputs:specular_occlusion_texture`.
- The material's BSDF entry carries it: word 30 holds the constant and strength
  (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION`, 8 bits each), and
  word 29 holds the optional texture index
  (`SURFACE_MATERIAL_BSDF_ENTRY_FLAG_SPECULAR_OCCLUSION_TEXTURE`). See
  `documentation/SurfaceMaterialExtension.md`.
- `rtx.apiRecord` does not record it.
- Known limits:
  - The grazing reflectance is F0 / 0.039 capped at 1, so occlusion lowers
    it only where the occluded F0 (F0 x factor) is below 0.039. A material
    with a higher F0 keeps its full grazing reflection until the factor
    takes it under that.
  - The grazing rule multiplies by the material's opacity, which the G-buffer
    stores in 8 bits; a thin-film material counts as opacity 1.
  - `rtx.specularOcclusion.enable` forces the grazing rule on for every
    material, not only those with the struct.

### OpenPBR material parameters (1.12)

```c
#define REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF 1u
#define REMIXAPI_OPEN_PBR_FLAG_SPECULAR     2u
#define REMIXAPI_OPEN_PBR_FLAG_COAT         4u
#define REMIXAPI_OPEN_PBR_FLAG_FUZZ         8u

typedef struct remixapi_MaterialInfoOpenPbrEXT {
  remixapi_StructType sType;   // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT
  void*               pNext;
  uint32_t            bodySize; // 104
  uint32_t            revision; // 1
  uint32_t            flags;    // REMIXAPI_OPEN_PBR_FLAG_*
  float               diffuseRoughness;          // [0, 1]; 0 = Lambert
  float               specularWeight;            // FLAG_SPECULAR; [0, 1]
  remixapi_Float3D    specularColor;             // FLAG_SPECULAR; linear RGB
  float               specularIor;               // FLAG_SPECULAR; [1, 3]
  remixapi_Float3D    coatColor;                 // FLAG_COAT; linear RGB
  float               coatIor;                   // FLAG_COAT; [1, 3], 0 = 1.5
  float               coatDarkening;             // FLAG_COAT; [0, 1]
  uint64_t            coatWeightTexture;         // FLAG_COAT; API texture hash, 0 = none
  uint32_t            coatWeightTextureChannel;  // FLAG_COAT; 0 R, 1 G, 2 B, 3 A
  float               coatRoughnessRampMin;      // FLAG_COAT; [0, 1]
  float               coatRoughnessRampMax;      // FLAG_COAT; [0, 1]; min >= max: no ramp
  float               fuzzWeight;                // FLAG_FUZZ; [0, 1]
  remixapi_Float3D    fuzzColor;                 // FLAG_FUZZ; linear RGB
  float               fuzzRoughness;             // FLAG_FUZZ; [0, 1]
  float               thinFilmIor;               // [1, 3], 0 = 1.5
  uint32_t            reserved;                  // 0
} remixapi_MaterialInfoOpenPbrEXT;
```

- Chained to an opaque material (`remixapi_MaterialInfoOpaqueEXT`). The OpenPBR
  Surface inputs of the energy-conserving BSDF
  (`rtx.opaqueMaterial.energyConservingBsdf.mode`,
  `documentation/EnergyConservingBsdf.md`). They are the same inputs as the USD
  inputs of `AperturePBR_Opacity` (`bsdf_model`, `specular_*`,
  `base_diffuse_roughness`, `clear_coat_color`, `clear_coat_ior`,
  `clear_coat_darkening`, `clear_coat_weight_texture*`,
  `clear_coat_roughness_ramp_*`, `fuzz_*`, `thin_film_ior`).
- `REMIXAPI_OPEN_PBR_FLAG_USE_NEW_BSDF` opts the material in: with the mode
  "Opt-in materials only" it is shaded by the energy-conserving BSDF, and
  materials without the flag stay legacy. The other fields apply only where
  that BSDF shades the material (an opted-in material, or any opaque material
  with the mode "All opaque materials"). The legacy BSDF ignores the struct.
- A field group is read only when its flag is set, otherwise the defaults
  apply (specular 1, white, 1.5; coat white, 1.5, 0, no texture, no ramp; fuzz
  0, white, 0.5). `diffuseRoughness` and `thinFilmIor` are always read. A
  zero-initialised struct with only `FLAG_USE_NEW_BSDF` is a plain opt-in.
- Specular: the dielectric F0 becomes `specularWeight * specularColor *
  ((specularIor - 1) / (specularIor + 1))^2`. On a material that can be metal
  (a metallic constant above 0, a metallic texture, or spec/gloss metalness), a
  `specularColor` other than white also tints the Fresnel of its metal texels
  toward grazing angles (OpenPBR's F82 tint).
- Coat: the coat itself, its weight and roughness, comes from
  `remixapi_MaterialInfoOpaqueClearCoatEXT`; chain both for an OpenPBR coat.
  The coat fields here add its colour, IOR, darkening and where it is: the
  coat weight is `clearCoatWeight` times a channel of `coatWeightTexture` (a
  texture created with `CreateTexture`, named by hash) times a ramp over the
  base perceptual roughness. Without the clear coat struct they change
  nothing.
- Fuzz: a sheen layer over the coat and the base, for cloth, velvet and dust.
- `thinFilmIor`: the IOR of the material's thin film
  (`remixapi_MaterialInfoOpaqueEXT::thinFilmThickness_hasvalue`).
- 8-bit precision for every value except the IORs' ranges and the texture.
- `QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, ...)` reports
  revision 1. A flat struct; the bridge carries it as bytes. A runtime that
  does not know it ignores it, so a host can chain it unconditionally.
- The values fold into the material's content hash only when they differ from
  the defaults, so the keys of materials without it are unchanged.
- `rtx.apiRecord` does not record it.
- Setup, every input with its USD name, and a C example:
  [EnergyConservingBsdfGuide.md](../documentation/EnergyConservingBsdfGuide.md).

## Meshes

### `CreateMesh` / `CreateMeshBatched` / `DestroyMesh`

```c
remixapi_ErrorCode CreateMesh(
    const remixapi_MeshInfo*  info,
    remixapi_MeshHandle*      out_handle);
remixapi_ErrorCode CreateMeshBatched(
    const remixapi_MeshInfo*  info,
    remixapi_MeshHandle*      out_handle);
remixapi_ErrorCode DestroyMesh(remixapi_MeshHandle handle);
```

`CreateMesh` allocates DXVK buffers and registers replacement assets
synchronously on the calling thread. `CreateMeshBatched` deep-copies
the info and defers both steps to the next render-thread flush point
(`DrawInstance`, a retained-instance create or description update, `Present`,
`remixapi_RenderD3D11`, `AutoInstancePersistentLights`) — use it
when registering many meshes at once so the registration cost
amortizes onto the render thread.

`remixapi_MeshInfo::surfaces_values` is an array of
`remixapi_MeshInfoSurfaceTriangles`; each surface carries its own
vertex/index arrays, an optional `remixapi_MeshInfoSkinning` block
(blend weights + blend indices for hardware skinning), and a
`remixapi_MaterialHandle`.

The vertex format is `remixapi_HardcodedVertex` — position(3) +
normal(3) + texcoord(2) + color(uint32) + padding to 64 bytes. The
padding is reserved for future runtime use; leave it zeroed.

Chain `remixapi_MeshInfoSecondaryTexcoordEXT` on `remixapi_MeshInfo` to give
the mesh a second texture coordinate set: one `remixapi_Float2D` array per
surface, in the surface order of `surfaces_values`. Materials read it through
`remixapi_MaterialInfoOpaqueDetailLayersEXT`. Check the named export
`remixapi_GetSecondaryTexcoordVersion` (returns 2) before relying on it. Not
forwarded by the 32-bit bridge. See
[`SecondaryTexcoordLayers.md`](../documentation/SecondaryTexcoordLayers.md).

### Asset keys (`remixapi_AssetKeyEXT`)

```c
typedef struct remixapi_AssetKeyEXT {
  remixapi_StructType sType;           // REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT
  void*               pNext;
  uint64_t            key;             // never 0
  const uint64_t*     aliases_values;
  uint32_t            aliases_count;
  const char*         assetName;       // optional, for logs and captures
} remixapi_AssetKeyEXT;
```

Chain it on `remixapi_MeshInfo` or `remixapi_MaterialInfo` to give the
asset a stable key. Mods, captures and caches then use `key` instead of
the mesh hash or the material's content hash. `aliases` lists the keys
older host versions produced, so mods made against them keep matching.
Replacements are looked up by key, then by each alias in order, then by
the default (the mesh hash or the material's content hash), so mods made
against the default keep matching. A runtime that predates the struct
ignores it. Chained on `remixapi_LightInfo`,
it keys the light's replacement (see "Light replacements").

**Asset names (1.4).** On `CreateMeshFromBuffers`, `assetName` is also a key:
the runtime derives one from it and looks it up after `key` and the aliases.
`CreateMesh` keeps reading `assetName` for logs and captures only, so content
made through it matches as before. The rule is fixed, so a mod can name an
engine mesh by its path without the plugin hashing anything:

1. ASCII letters become lowercase and backslashes become slashes.
2. Runs of slashes become one slash. Leading `./` segments, leading slashes and
   a trailing slash are removed.
3. The key is XXH3-64 (seed 0) of the resulting bytes. A name that is empty
   after step 2 gives no key, and a hash of 0 becomes 1.

`Meshes\Rocks\Rock01.NIF` and `./meshes//rocks/rock01.nif` both become
`meshes/rocks/rock01.nif`, and a mod replaces the mesh with a prim named
`mesh_<key in hexadecimal>`. `src/util/util_remix_api_asset_name.h` implements
the rule. A hash key or alias still wins over the name, so mods made against
hash keys keep working.

### Meshes from buffers (1.2)

```c
remixapi_ErrorCode CreateBufferFromData(const void* data, uint64_t size, remixapi_BufferId id, uint32_t flags);
remixapi_ErrorCode ImportD3D11Buffer(void* d3d11Buffer, remixapi_BufferId id, uint32_t flags);
remixapi_ErrorCode ReleaseBuffer(remixapi_BufferId id);
remixapi_ErrorCode CreateMeshFromBuffers(const remixapi_MeshDescInfo* info, remixapi_MeshHandle* out_handle);
remixapi_ErrorCode QueryFormatSupport(uint32_t use, uint32_t format, remixapi_Bool* out_supported);
```

A second way to make a mesh: the host hands over its own vertex and index
buffers and describes their layout, and the runtime decodes them on the GPU.
The result is an ordinary `remixapi_MeshHandle`, so `DrawInstance`, the
retained instance calls, `InstanceInfoMaterialOverrideEXT` and `DestroyMesh`
take it as they take a `CreateMesh` handle. Callers that pass a version before
1.2 do not get these slots. Through the bridge they are filled for callers
that pass 1.5 or later, apart from `ImportD3D11Buffer` ("v-next through the
bridge"). For older callers they stay null there, apart from
`QueryFormatSupport`, which answers 0 for every format.

**Buffers.** A buffer has an id that the caller chooses (`remixapi_BufferId`,
nonzero, unique among its live buffers).

- `CreateBufferFromData` copies `size` bytes of host memory into a runtime
  buffer. The host may free `data` on return. Any thread.
- `ImportD3D11Buffer` names an `ID3D11Buffer` of the device registered with
  `remixapi_RegisterD3D11Device`. IMMUTABLE and DEFAULT buffers are accepted,
  and since 1.3 DYNAMIC buffers with `REMIXAPI_BUFFER_FLAG_HOST_WRITES`.
  The runtime keeps the buffer's memory alive until `ReleaseBuffer`. Without a
  registered D3D11 device it returns `REMIX_DEVICE_WAS_NOT_REGISTERED`.
  Immediate-context thread only.
- `ReleaseBuffer` frees the id. Meshes made from the buffer keep their own
  copy of what they read.
- `flags` takes `REMIXAPI_BUFFER_FLAG_IMMUTABLE` (a promise that the host does
  not write the buffer again) or 0. A live id returns `LIVE_OBJECT`, an
  unknown one `UNKNOWN_OBJECT`.

**Layout.** `remixapi_MeshDescInfo` lists vertex streams (a buffer range and
a stride), attributes (semantic, stream, byte offset, `VkFormat` value,
decode flags, scale and bias), one index description and the submeshes.

- An attribute decodes with Vulkan's format rules (UNORM to 0..1, SNORM to
  -1..1), then becomes `decoded * scale + bias` per component. An all-zero
  scale means 1. A UNORM normal takes scale 2 and bias -1.
  `REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA` reads `.bgra` as `.rgba` first.
- 1.2 decodes `POSITION`, `NORMAL`, `TEXCOORD0` and `COLOR0`. Positions and
  normals take a format with three or four components, texture coordinates
  two or more, colors three or four (without scale or bias). The formats are
  `R32G32(B32(A32))_SFLOAT`, `R16G16(B16(A16))_SFLOAT`,
  `R16G16(B16A16)_UNORM/SNORM`, `R8G8B8A8_UNORM/SNORM`, `B8G8R8A8_UNORM` and
  `A2B10G10R10_UNORM/SNORM_PACK32`. 1.3 adds `BLEND_WEIGHTS` and
  `BLEND_INDICES` ("Skinned meshes from buffers" below). Any other semantic
  or format fails the call with `UNSUPPORTED_FORMAT`, so a mesh is never drawn
  without data it was described with.
- Strides and attribute offsets are multiples of 4.
- Indices are `UINT16` or `UINT32` triangle lists. An index range with buffer
  0 means no index buffer: each submesh is then the triangle list of its
  vertex range.
- A submesh is `indexCount` indices from `firstIndex`, with its own material
  and object-space bounds. Index `i` names vertex `i + baseVertex`, which must
  lie in `[firstVertex, firstVertex + vertexCount)`, with
  `0 <= baseVertex <= firstVertex`. A triangle with an index outside that
  range collapses. The runtime decodes only those vertices, so a submesh of
  one shared buffer costs what its own vertices cost.
- The bounds are required. Culling and anti-culling use them as given.
- `REMIXAPI_MESH_FLAG_FRONT_FACE_CCW` makes counter-clockwise triangles face
  the front, and `REMIXAPI_MESH_FLAG_FRONT_FACE_CW` (1.4) clockwise ones. With
  neither, the front face is the one `SetSceneConventions` declared, and
  clockwise when nothing was declared, as with `CreateMesh`. Both flags at once
  return `INVALID_ARGUMENTS`.
- `remixapi_AssetKeyEXT` may be chained, as on `CreateMesh`. With
  `REMIXAPI_VNEXT_FLAG_STRICT_CHAIN`, any other chained struct fails the call
  with `UNSUPPORTED_STRUCT` instead of being skipped.

**What the runtime does.** The calling thread checks every range against its
buffer (the last vertex ends at `first + stride * (n - 1) + offset + size`)
and allocates every runtime buffer. The command stream then copies the part
of each range that the submeshes read and decodes it with the interleave pass
into the layout `CreateMesh` meshes have. On a D3D11 host the copies run at
the call's place in the immediate context's command stream, so a later write
to the buffer does not change the mesh.

**Differences from `CreateMesh`.**

- A create of a live hash returns `LIVE_OBJECT` instead of being ignored.
- Non-finite positions are not fixed (`[SceneInput] position`); they reach the
  BLAS as sent.
- A rejected range, buffer or format is counted as `bufferRange`,
  `unknownBuffer` or `format` in the `[SceneInput]` line.
- `rtx.apiRecord` does not record these calls yet. The runtime logs a warning
  once when they are used while recording.

**Discovery.** `QueryFormatSupport(use, format, &supported)` answers whether
`CreateMeshFromBuffers` decodes a format. `use` is
`REMIXAPI_FORMAT_USE_VERTEX_BASE + remixapi_VertexSemantic` with a `VkFormat`
value, or `REMIXAPI_FORMAT_USE_INDEX` with a `VkIndexType` value. Since 1.6,
`REMIXAPI_FORMAT_USE_TEXTURE` with a `VkFormat` value answers for textures (see
[Textures](#createtexture--destroytexture)). An unknown use returns
`INVALID_ARGUMENTS`. `QueryStructSupport` knows
`REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS`. Both may be called from any
thread, with or without a device.

New error codes, returned only by these calls: `UNSUPPORTED_FORMAT`
(0x4E560003), `UNSUPPORTED_STRUCT` (0x4E560004), `UNKNOWN_OBJECT`
(0x4E560005) and `LIVE_OBJECT` (0x4E560006). 0x4E560002 is
`BUFFER_TOO_SMALL`, which `GetConfigValue` returns.

### Updating meshes from buffers (1.3)

```c
remixapi_ErrorCode CreateHostBuffer(uint64_t size, remixapi_BufferId id, uint32_t flags, void** out_mapped);
remixapi_ErrorCode BufferWritten(remixapi_BufferId id, uint64_t offset, uint64_t size);
remixapi_ErrorCode UpdateMeshFromBuffers(remixapi_MeshHandle mesh, const remixapi_MeshUpdateInfo* info);
```

For meshes whose vertices the engine rewrites: morphs, cloth, CPU-skinned
or wind-animated geometry. The topology stays. The runtime reads the vertex
ranges again from the buffers the mesh was made from, decodes them again and
refits the mesh's BLAS, so the instances keep their history and their
previous positions are the last frame's (motion vectors and denoiser history
stay right). Callers that pass a version before 1.3 do not get these slots,
and they stay null through the bridge.

**Which meshes.** Two flags of `remixapi_MeshDescInfo` make a mesh updatable.
Both make the mesh keep references to its buffers, so a buffer the engine
frees stays alive until `DestroyMesh`. A mesh made without them is static and
is never read again.

- `REMIXAPI_MESH_FLAG_UPDATABLE`: `UpdateMeshFromBuffers` reads it again.
- `REMIXAPI_MESH_FLAG_DEFORMING`: the runtime reads it again by itself once
  in each frame that draws it with `DrawInstance` or that calls
  `DrawRetainedInstances` (for its retained instances). Its instances never
  share geometry with other instances. Implies `UPDATABLE`.

**Buffers the host writes.**

- `CreateHostBuffer` makes a buffer the host fills from the CPU through
  `out_mapped`, which stays valid until `ReleaseBuffer`. It reads as zeros
  until the first `BufferWritten`. `flags` is reserved and must be 0. Any
  thread.
- `BufferWritten(id, offset, size)` says that the host changed a range of a
  `CreateHostBuffer` buffer (`size` 0: to the end). The runtime copies the
  range on the calling thread, so the host may write the memory again on
  return, and calls after it in the command stream read the new bytes. It
  returns `INVALID_ARGUMENTS` for other buffers. Any thread.
- `ImportD3D11Buffer` takes DYNAMIC buffers with
  `REMIXAPI_BUFFER_FLAG_HOST_WRITES`. The runtime reads them in the immediate
  context's stream order, so an update reads what the last `Map` left. D3D11
  buffers need no `BufferWritten`.
- `ReleaseBuffer` frees the id (and a host buffer's memory). Updatable meshes
  keep the buffer's last contents.

**Updates.** `remixapi_MeshUpdateInfo` names a submesh (`~0u` for all) and a
vertex range in the numbering of `remixapi_SubmeshDesc::firstVertex`
(`vertexCount` 0: each selected submesh's whole range). The runtime copies
that range again and decodes the submeshes it touches again. With one
submesh, the range must lie in its vertex range. Submeshes the range does not
touch keep their vertices. With ranges of D3D11 buffers, call it on the
immediate-context thread. `UNKNOWN_OBJECT` means the mesh is not live,
`INVALID_ARGUMENTS` a static mesh or a range outside the mesh.
`QueryStructSupport` knows `REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS`.

A typical frame of a deforming mesh from a host buffer:

```c
float* positions = mapped;               // from CreateHostBuffer
writeMorphedPositions(positions);        // the engine's own CPU work
remix.BufferWritten(kMorphBuffer, 0, 0);
remix.DrawInstance(&instance);           // a DEFORMING mesh: read again here
```

Without `DEFORMING`, call `UpdateMeshFromBuffers` after `BufferWritten` and
before the draw.

### Skinned meshes from buffers (1.3)

Blend weights and blend indices are vertex attributes in the engine's own
formats, and bones come in the engine's own matrix layout. The runtime
decodes the weights and indices on the GPU into what its GPU skinning reads
and skins the mesh at every pose, as it skins a `CreateMesh` mesh.

- `BLEND_WEIGHTS`: `R32(G32(B32(A32)))_SFLOAT`, `R16G16(B16(A16))_SFLOAT`,
  `R8G8B8A8_UNORM`, `B8G8R8A8_UNORM` and `R16G16(B16A16)_UNORM`, without
  scale or bias.
- `BLEND_INDICES`: `R8_UINT`, `R8G8_UINT`, `R8G8B8A8_UINT`,
  `R8G8B8A8_USCALED`, `R16_UINT`, `R16G16_UINT`, `R16G16B16A16_UINT` and
  `R32_UINT`. An index past 255 becomes bone 0.
  `REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA` reads D3DCOLOR-packed indices.
- A vertex has as many bones as its weights have components, plus one with
  `REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT` (the D3D9 convention, the last
  weight is 1 minus the sum of the others). At most 4 bones. The indices must
  name at least that many. The runtime always takes the last weight as
  1 minus the others, so weights without the flag must sum to 1.
- Without `BLEND_INDICES`, weight `i` belongs to bone `i`.
- A skinned mesh needs `NORMAL`, because skinning also writes the normals.
  Weights without normals, indices without weights, more than 4 bones or too
  few index components fail with `UNSUPPORTED_FORMAT`.

Bones are chained on `remixapi_InstanceInfo` (`DrawInstance` and the
retained instance calls) with `remixapi_InstanceInfoBonePaletteEXT`, instead
of `remixapi_InstanceInfoBoneTransformsEXT`:

| Field | Meaning |
| :-- | :-- |
| `data`, `stride` | Bone `i` is at `data + i * stride`. `stride` is a multiple of 4 and at least one matrix. |
| `boneCount` | At most 256. More are dropped and counted (`[SceneInput] bonesLimit`). |
| `layout` | `REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4` (a `remixapi_Transform`), `_ROW_VECTOR_4X3` (D3D style, translation in the last row), `_ROW_VECTOR_4X4` or `_COLUMN_MAJOR_4X4` (OpenGL style, the same bytes as `ROW_VECTOR_4X4`). |
| `firstBone` | The lowest bone index the vertices use, or 0. The bone hash starts there. |

The runtime converts the bones while it copies them on the calling thread.
When both bone structs are chained, the palette is used. A bad layout or
stride, or null `data` with bones, fails the call with `INVALID_ARGUMENTS`
(`[SceneInput] data`). The palette must cover every bone the vertices name:
the runtime cannot see the indices of a buffer mesh on the CPU, so it does
not pad missing bones with identity as it does for `CreateMesh` meshes.
Through the bridge the palette is forwarded with its bones' bytes for callers
that pass 1.5 or later, and dropped for older ones (`QueryStructSupport`
reports 0).
`rtx.apiRecord` records it.

---

## Instances (per-frame draw)

### `DrawInstance`

```c
remixapi_ErrorCode DrawInstance(const remixapi_InstanceInfo* info);
```

The per-frame submission for static / dynamic geometry. `remixapi_InstanceInfo`
carries the mesh handle, world transform, double-sided flag, and a
`remixapi_InstanceCategoryFlags` bitfield used for runtime
classification (sky, decal, terrain, particle, etc.). Attach EXT chains
for additional behavior:

| Extension | Effect |
| :-- | :-- |
| `remixapi_InstanceInfoBoneTransformsEXT` | Per-bone skinning transforms for skinned mesh playback, in the mesh's object space. Each one takes a vertex as the mesh stores it to its posed position, so it includes the inverse bind pose. The instance transform then places the result in the world. |
| `remixapi_InstanceInfoBonePaletteEXT` (1.3) | The bones in the engine's own matrix layout and stride ("Skinned meshes from buffers"). Takes precedence over `BoneTransformsEXT`. |
| `remixapi_InstanceInfoBlendEXT` | D3D9-style alpha test/blend state, used when the material has `useDrawCallAlphaState=true`. |
| `remixapi_InstanceInfoObjectPickingEXT` | Tags the instance with a 32-bit ID readable via the picking API. |
| `remixapi_InstanceInfoParticleSystemEXT` | Spawns a GPU particle system bound to this instance. |
| `remixapi_InstanceInfoGpuInstancingEXT` | Submits N GPU-instanced copies in one call. |
| `remixapi_InstanceInfoRayVisibilityEXT` (1.17) | Camera rays skip the instance, reflection, refraction and indirect rays see it, for particles the host also draws with `DrawParticleBatch` ("Instance ray visibility (1.17)"). |
| `remixapi_InstanceInfoDecalOrderEXT` | Sets the draw order of a decal instance (see below). |
| `remixapi_InstanceInfoWindEXT` (1.15) | Moves the mesh's vertices with a wind model each frame and refits the instance's own BLAS, or leans each placement of a GPU-instanced draw ("Instance wind (1.15)"). |

The full list of category bits is `remixapi_InstanceCategoryBit` in the
header. Most plugins only need `WORLD_MATTE`, `SKY`, `PARTICLE`, the
decal bits, and the `IGNORE_*` modifiers. `HEX_TILING` (1.13) hides the visible
repetition of an instance's tiled textures, for ground, rock and similar
(`documentation/HexTiling.md`). Older runtimes ignore the bit.

### Decal order (`remixapi_InstanceInfoDecalOrderEXT`)

```c
typedef struct remixapi_InstanceInfoDecalOrderEXT {
  remixapi_StructType sType;      // REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT
  void*               pNext;
  uint32_t            sortOrder;  // 0..255
} remixapi_InstanceInfoDecalOrderEXT;
```

Chain it on `remixapi_InstanceInfo` for `DrawInstance`,
`CreateRetainedInstance(s)` and `UpdateRetainedInstance` to choose how
overlapping decals stack, for example blood over a bullet hole over a
painted sign on one wall.

- Where decals overlap, the runtime composites them from the lowest
  `sortOrder` up, so a higher order lands on top. Decals with equal
  orders fall back to an arbitrary but stable order (geometry and
  primitive index). At most four decal layers are kept per pixel. When
  more overlap, nearly transparent layers are dropped first, then the
  lowest orders.
- `sortOrder` is 0 to 255. A larger value makes the call return
  `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` and counts as `data` in the
  runtime log's `[SceneInput]` line, with or without a decal category.
- It applies only to instances with a `DECAL_*` category bit. Other
  instances ignore it.
- Without the struct, the runtime picks the order: retained instances get
  one at creation, and `DrawInstance` decals get their draw order within
  the frame. Both wrap at 256.
- `UpdateRetainedInstance` replaces the whole description. To keep an
  order, send the struct with every update; an update without it returns
  the instance to a runtime order.
- The 32-bit bridge does not forward this struct. Its `DrawInstance`
  skips it with a warning, so decals drawn through the bridge keep the
  runtime's order.
- A runtime that predates the struct ignores it.

### Instance wind (1.15)

```c
#define REMIXAPI_WIND_MODEL_FO4_TREE  1u
#define REMIXAPI_WIND_MODEL_FO4_GRASS 2u  // revision 2
typedef struct remixapi_InstanceInfoWindEXT {  // flat, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT (0x4E56100B)
  remixapi_StructType sType;
  void*               pNext;
  uint32_t            bodySize;     // 64 for revision 1, 104 for revision 2
  uint32_t            revision;     // 1 or 2
  uint32_t            model;        // REMIXAPI_WIND_MODEL_*
  uint32_t            flags;        // 0
  float               amplitude;    // [0, 1]; 0 = rest pose (trees)
  float               leafPhase, bendPhase;   // radians (trees)
  float               ampMin, ampHalf, invHeight, leafScale;
  float               direction[3]; // unit, world space
  float               reserved[2];  // 0
  // revision 2: grass
  float               time, timePrev, speed;
  float               weight[4];    // c, gx, gy, gz in mesh space
  float               phaseOffset, gameScale;
  float               reserved2;    // 0
} remixapi_InstanceInfoWindEXT;
```

Body offsets (from `bodySize`): `model` 8, `amplitude` 16, `ampMin` 28,
`direction` 44, `time` 64, `timePrev` 68, `speed` 72, `weight` 76,
`phaseOffset` 92, `gameScale` 96, `reserved2` 100.

Chain it on `remixapi_InstanceInfo` for `DrawInstance`. Only `DrawInstance`
reads it: retained instances and `DescribeInstances` keep no per-frame state,
so they skip it and `QueryStructSupport` reports revision 0 for them. Each
frame the instance is drawn, a compute pass moves the mesh's positions with
the wind model and the instance's own BLAS is refit, as for a skinned mesh:
the instance gets geometry of its own (like the instances of a
`REMIXAPI_MESH_FLAG_DEFORMING` mesh), and the previous positions give the
motion vectors. Normals are not changed. The caller computes the phases, so
the struct is the whole state of one frame; an unchanged struct does not
update the geometry again.

`REMIXAPI_WIND_MODEL_FO4_TREE` is Fallout 4's tree wind (the `Tree_Anim`
technique), per vertex, with `p` the rest position, `n` its normal,
`w = saturate(color.a) * amplitude` and `M` the linear part of the
instance's transform:

```
L  = (sin(leafPhase + dot(normalize(n), 1) * 3) * ampHalf + ampMin) * leafScale * w
d  = M * (p + normalize(n) * L)
h  = (d.x + d.y + d.z) * invHeight
s  = sin(bendPhase - 1.5 * h)
B  = h * ((sin(pi s) * 0.3 + sin(2 pi s) + 2) * ampHalf + ampMin) / 3 * w
p' = M^-1 * (normalize(d + direction * B) * length(d))
```

From the game's constants (Wind = angle, -, previous time, current time;
WindParams = amplitude min, max, speed; TreeParams = height scale, -, leaf
amplitude, leaf frequency; `T` the world translation): `phase = T.x + T.y +
T.z`, `k = TreeParams.w * 20`, `leafPhase = Wind.w * k * WindParams.z * 5 +
phase`, `bendPhase = Wind.w * WindParams.z * k + phase` (best wrapped to one
turn in double precision), `ampMin = WindParams.x`, `ampHalf = (WindParams.y -
WindParams.x) / 2`, `invHeight = 1 / TreeParams.x`, `leafScale = TreeParams.z
* 0.035`, `direction = (cos Wind.x, sin Wind.x, 0)` in the game's world axes.
A host whose world unit is `u` game units (its transform is the game's times
`1/u`) sends `ampMin` and `ampHalf` divided by `u`, and `invHeight` and
`leafScale` times `u`; the leaf length is in object space and must not
scale.

- Read while `rtx.windDeform.enable` is on (default off); off, the struct is
  ignored and the instance renders as without it. An unknown model or an
  amplitude of 0 is also ignored, and the instance shares its mesh's geometry.
- Vertex positions must be 32-bit floats; normals 32-bit floats or the
  runtime's octahedral encoding; the color B8G8R8A8, R8G8B8A8 or
  R32G32B32A32. Otherwise the instance keeps its rest pose (a warning once).
- The first frame of an instance shows the rest pose: the BLAS is built there,
  and the wind moves it from the next frame on. Geometry shared with
  `rtx.hostImport.deviceLocalStaticMeshes` is never written; the first
  update gives the instance a copy of its own, which the wind moves.
- An instance that was not drawn in the frame before starts with no motion,
  instead of motion from the pose it had when it was last drawn.
- `rtx.maxBlasRefitsBeforeRebuild` does not rebuild wind BLASes: they were
  built at the rest pose, which every pose of the sway stays close to.
- `rtx.rebuildParticleBlas` does not rebuild wind BLASes either, for the same
  reason.
- Known limit: a wind instance's own BLAS gets no opacity micromap; its
  cutouts (leaf cards) are alpha tested while tracing. This runtime never
  refits a BLAS that holds a micromap, because refitting one led to sporadic
  device loss (PR #93), so a micromap would make every swaying tree a full
  BLAS build each frame. The Fallout 4 alpha line refits wind BLASes with
  their micromaps. A small wind mesh that lands in a merged BLAS
  (`rtx.maxPrimsInMergedBLAS`, 50,000 triangles by default) keeps its micromap there; that BLAS is built
  again whenever the wind moves, as on the Fallout 4 line.
- A non-finite field, or a body shorter than revision 1, returns
  `INVALID_ARGUMENTS`.
- `QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE,
  REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT)` answers 1 or later on a
  runtime that reads it. A flat struct; a runtime that does not know it
  ignores it.
- Cost: one compute dispatch and one BLAS refit per wind instance and frame,
  and one copy of the mesh's vertices per instance in VRAM. The `[WindDeform]`
  log line counts instances and vertices.

`REMIXAPI_WIND_MODEL_FO4_GRASS` (revision 2) is Fallout 4's grass wind as a
shear of each placement. Chain it on a `DrawInstance` that carries
`remixapi_InstanceInfoGpuInstancingEXT`: each placement's ray-tracing
transform leans toward the wind, so no geometry is copied or refit, and a
replacement mesh leans too. With `F` the placement's object-to-world transform
(its instance transform times the draw's), `t` its translation (the
placement's render position), `o` the render origin and `(c, g) = weight`:

```
ph  = (time - ((t.x + t.y + o.x + o.y) * gameScale / 128 - phaseOffset)) * speed
f   = (sin(pi sin ph) + sin(2 pi sin ph)) * 0.3 + cos(pi cos ph) * 0.2 + 1
amp = f * ampHalf + ampMin
F'  = F + direction * amp * (g.x, g.y, g.z, c)    (each row r of F gets direction[r] * ...)
```

`o` is the origin the host publishes as `__mcrtx.world_origin.x/y/z` while
`rtx.worldOrigin.enable` is on, else the scene origin of the last
`DrawRetainedInstances`, else 0 ([LargeWorldPrecision.md](LargeWorldPrecision.md),
section 4). The runtime adds it in double precision. A vertex at `p` in mesh
space moves by `direction * amp * (c + g.p)` in world space. From the game's
constants: `time` and `timePrev` are the grass wind timer of this and the
previous frame (`Wind.w`, `Wind.z`; send the same value twice while the game
is paused), `speed = WindParams.z`, `ampMin = WindParams.x / u` and `ampHalf =
(WindParams.y - WindParams.x) / 2 / u` for a host whose world unit is `u` game
units, `direction = (cos Wind.x, sin Wind.x, 0)` in world axes, and
`gameScale = u`. The game's weight is `alpha^2 / 2` of the vertex color;
`weight` is its best affine fit over the mesh's vertex positions as the mesh
holds them. The game's phase uses `(x + y) / 128` of the placement inside its
grass block, so `phaseOffset` is the block origin's `(x + y) / 128` in game
units (0 gives a phase that follows the absolute position).

- Read while `rtx.windDeform.instanceShear` is on (default off), only from a
  revision 2 body, only with GPU instancing, and only when `weight` is not all
  0. `amplitude`, `leafPhase`, `bendPhase`, `invHeight` and `leafScale` are
  not read for this model.
- The shear comes after the distance cull, so it never changes which
  placements `rtx.pointInstancer` culls.
- The previous transform uses `timePrev` and the draw's previous transform, so
  motion vectors follow the sway.
- A mesh replacement of the draw takes the weights through its
  replacement-to-object transform. A replacement with its own point instancer
  does not lean.
- `QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE,
  REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT)` answers 2 on a runtime that
  reads the grass fields.

Through the 32-bit bridge the struct travels as bytes, like every flat struct
on `DrawInstance` for callers of 1.6 or later, and the bridge's
`QueryStructSupport` answers as the runtime does. With both options off the
struct is only checked (a malformed one still returns `INVALID_ARGUMENTS`) and
otherwise ignored. An instance without it renders and costs exactly as before:
no pass, no buffer, no change to its geometry or BLAS.

---

## Scene conventions and instances by id (1.4)

```c
remixapi_ErrorCode SetSceneConventions(const remixapi_SceneConventionsInfo* info);
remixapi_ErrorCode DescribeInstances(const remixapi_InstanceDescInfo* infos, uint32_t count);
remixapi_ErrorCode UpdateInstances(const remixapi_InstanceUpdate* updates, uint32_t count);
remixapi_ErrorCode DestroyInstances(const uint64_t* ids, uint32_t count);
```

Phase 3 of the v-next API ([api-vnext-design.md](api-vnext-design.md),
sections 4.6, 4.7, 4.10 and 5). The host declares its conventions once,
names its instances with its own ids and the engine's object identity, and
changes parts of them in place. Callers that pass a version before 1.4 do not
get these slots. Through the bridge they are filled for callers that pass 1.5
or later ("v-next through the bridge"). All four may be called
from any thread. `rtx.apiRecord` does not record them yet.

### Scene conventions (1.4)

`remixapi_SceneConventionsInfo` declares how the host's v-next data is laid
out. A zero-filled struct declares what the runtime assumes without it.

| Field | Applies to | Meaning |
| :-- | :-- | :-- |
| `matrixLayout` | `DescribeInstances`, `UpdateInstances`, `MATRIX` instance streams | `REMIXAPI_MATRIX_LAYOUT_*`, as for bone palettes. `TRANSFORM_3X4` is a `remixapi_Transform`. |
| `REMIXAPI_SCENE_CONVENTIONS_FLAG_FRONT_FACE_CCW` | `CreateMeshFromBuffers` | Counter-clockwise triangles face the front on meshes that set neither front face flag. |
| `uvOrigin` | `CreateMeshFromBuffers` | `REMIXAPI_UV_ORIGIN_BOTTOM_LEFT` reads `TEXCOORD0` as `1 - v`, after scale and bias. |
| `zUp`, `leftHanded`, `unitsPerMeter` with `REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD` | `DescribeInstances`, `UpdateInstances` | The host's world. The runtime converts each v-next instance transform into its own world with one fixed matrix. `unitsPerMeter` 0 keeps the runtime's units. |

The conventions apply only to content made through these v-next calls.
`CreateMesh`, `DrawInstance`, the retained instance calls, the camera and
lights keep their meaning, and so do captures and mods of content made through
them. The runtime's world stays what `rtx.zUp`, `rtx.leftHandedCoordinateSystem`
and `rtx.sceneScale` say: the world conversion maps each declared axis to the
runtime's axis of the same meaning (right, up, forward, as the runtime derives
them from those options) and scales by `100 * rtx.sceneScale / unitsPerMeter`.
It is fixed when `SetSceneConventions` runs, so set `rtx.sceneScale` in
`rtx.conf`, or call `SetSceneConventions` a frame after `SetConfigVariable`.
A change of handedness makes the matrix a mirror. The runtime flips the facing
of mirrored instances, so their triangles keep facing out.

Because the camera is shared with old-path content, `SetupCamera` takes the
camera in the runtime's world whatever is declared. A host that converts its
world still converts its camera and lights (one matrix each per frame), but no
longer each instance.

Call it once, before the first `CreateMeshFromBuffers` or `DescribeInstances`.
A second call, or a call after v-next content exists, returns `ALREADY_EXISTS`.
An unknown layout, origin or flag, or a negative or non-finite
`unitsPerMeter`, returns `INVALID_ARGUMENTS`. The runtime logs the declared
conventions as `[RemixApi] Scene conventions` with the scale it computed.

### Instances by id (1.4)

`remixapi_InstanceDescInfo` describes a retained instance under an id the
host chooses (nonzero, unique among its live instances). The transform is in
the declared matrix layout and world. `textureTransform` maps `TEXCOORD0` as
`u' = t0 u + t1 v + t2`, `v' = t3 u + t4 v + t5`, and all zero means identity.
`REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN` describes it hidden. The chain takes
`remixapi_ObjectIdentityEXT`, `remixapi_InstanceStreamEXT` and every
`remixapi_InstanceInfo` extension that `DrawInstance` reads (material override,
blend state, bone palette or transforms, particles, object picking, GPU
instancing). With `REMIXAPI_VNEXT_FLAG_STRICT_CHAIN`, any other struct fails
the call with `UNSUPPORTED_STRUCT`.

**Identity.** A describe of a live id replaces its description and keeps the
instance's motion history and its place in the scene. Without
`remixapi_ObjectIdentityEXT` that is the whole rule. With it, the id carries
the engine object (`engineObject`, the engine's own stable id) and a
`generation` that the engine bumps when it reuses the object id for other
content:

| A describe of a live id with | Becomes |
| :-- | :-- |
| No identity, or the same engine object and generation | The same instance with a new description. History continues. |
| Another engine object or generation | A new instance under the id. The old one goes, and the new one starts without history. |
| The same, with `REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY` | The same instance with a new description. History continues across the change. |

Calls are applied in order, so a `DestroyInstances` and a `DescribeInstances`
of the same id in one frame are fine and nothing needs to be parked. The ids
are separate from the handles of `CreateRetainedInstance`, and
`DrawRetainedInstances` draws both. Ids are per process: two plugins in one
process must keep their ids apart.

**Updates in place.** `UpdateInstances` changes parts of live instances
without a new description. `flags` says which fields of
`remixapi_InstanceUpdate` it reads:

| Flag | Field | How the scene applies it |
| :-- | :-- | :-- |
| `REMIXAPI_INSTANCE_UPDATE_TRANSFORM` | `transform` (declared layout and world) | In place, as `UpdateRetainedInstances` moves an instance. |
| `REMIXAPI_INSTANCE_UPDATE_VISIBILITY` | `visible` | In place. |
| `REMIXAPI_INSTANCE_UPDATE_MATERIAL` | `material` (0 = each submesh's own) | Rebuilt from the kept description. |
| `REMIXAPI_INSTANCE_UPDATE_TEXTURE_TRANSFORM` | `textureTransform` | Rebuilt from the kept description. |
| `REMIXAPI_INSTANCE_UPDATE_CATEGORIES` | `categoryFlags` | Rebuilt from the kept description. |
| `REMIXAPI_INSTANCE_UPDATE_STREAM` | (none) | The instance stream is read again, then rebuilt. |

A rebuild reuses the instance's ray tracing instances, as a describe of a live
handle does, so motion vectors and denoiser history continue.
`REMIXAPI_INSTANCE_UPDATE_TINT` (`tint`, rebuilt from the kept description)
came with 1.6; see [Instance tints](#instance-tints-16). Callers of an older
version get `INVALID_ARGUMENTS` for it, as for any reserved bit.
Every update is checked before any of them applies: an id that is not live
returns `UNKNOWN_OBJECT` (`[SceneInput] unknownInstance`), a reserved flag or
a non-finite transform `INVALID_ARGUMENTS`. Several updates of one id in one
call apply in order.

`DestroyInstances` destroys live ids. An id that is not live is counted and
skipped, and the call returns `UNKNOWN_OBJECT` after destroying the rest.

### Instance streams (1.4)

`remixapi_InstanceStreamEXT`, chained on `remixapi_InstanceDescInfo`, places
`count` copies of the instance from a buffer range, one element every
`stride` bytes, each relative to the instance's transform as
`remixapi_InstanceInfoGpuInstancingEXT` places its copies:

- `REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX`: a matrix at `matrixOffset` in the
  declared matrix layout.
- `REMIXAPI_INSTANCE_STREAM_LAYOUT_POS_ROT_SCALE`: a float3 position at
  `positionOffset`, a float4 quaternion (x, y, z, w) at `rotationOffset`,
  which the runtime normalizes, and a float uniform scale at `scaleOffset`.
  `REMIXAPI_INSTANCE_STREAM_NO_FIELD` leaves out the rotation or the scale.

The runtime reads the elements on the calling thread during
`DescribeInstances`, and again at `UpdateInstances` with
`REMIXAPI_INSTANCE_UPDATE_STREAM`, so a host that rewrites the buffer each
frame sends one update instead of a description. The source is a
`CreateBufferFromData` buffer, or a `CreateHostBuffer` buffer read from its
memory as the host last wrote it (no `BufferWritten` needed). A D3D11 buffer
returns `UNSUPPORTED_FORMAT`, since the runtime cannot read it on the CPU. A
buffer that is not live returns `UNKNOWN_OBJECT`. A range too short for the
copies, an element field past `stride`, a stride or offset that is not a
multiple of 4, a `count` of 0 or more than
`REMIXAPI_INSTANCE_STREAM_MAX_COUNT` (65536), or a GPU instancing struct in
the same chain returns `INVALID_ARGUMENTS`.

The copies become the backend's GPU instancing transforms, so a streamed
instance renders as a `GpuInstancingEXT` instance does. What changes is who
does the work: the host hands over its buffer, and the runtime makes the
transforms in one loop on the calling thread instead of the host making
`remixapi_Transform`s. GPU-built instance lists, which would remove that loop,
are a later step.

`remixapi_ObjectIdentityEXT` and `remixapi_InstanceStreamEXT` are flat structs
(`bodySize`, `revision`, then fixed-width fields), whose bodies are the same on
x86 and x64. A body shorter than revision 1's returns `INVALID_ARGUMENTS`.

**Discovery.** `QueryStructSupport` knows `REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS`
and `REMIXAPI_FUNCTION_DESCRIBE_INSTANCES`. Through the bridge both report 0
before 1.5.

---

### Instance tints (1.6)

```c
typedef struct remixapi_InstanceTintEXT {  // flat, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT
  remixapi_StructType sType;
  void*               pNext;
  uint32_t            bodySize;  // 24
  uint32_t            revision;  // 1
  float               tint[4];
} remixapi_InstanceTintEXT;
#define REMIXAPI_INSTANCE_UPDATE_TINT 0x10u
```

Chain `remixapi_InstanceTintEXT` on `remixapi_InstanceDescInfo` (or on
`remixapi_InstanceInfo` for `DrawInstance` and the retained calls), and
`UpdateInstances` with `REMIXAPI_INSTANCE_UPDATE_TINT` changes it. The tint
multiplies the instance's albedo and emissive color by `tint[0..2]` and its
opacity by `tint[3]`, in the gamma space of the albedo texture, as a D3D9
texture factor does: the runtime sets the instance's texture factor, so one
material serves every tint.

- Components are clamped to [0, 1] and kept at 8 bits. (1, 1, 1, 1) is no tint.
- The tint replaces the texture factor of an `InstanceInfoBlendEXT`.
- The opacity is tinted while the alpha stage reads the texture alone, so a
  material whose vertex color multiplies the opacity keeps the vertex alpha
  instead of the tint's.
- A non-finite component, or a body shorter than revision 1, returns
  `INVALID_ARGUMENTS`.
- `QueryStructSupport(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES,
  REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT)` answers 1 on a runtime that reads
  it, which also takes `REMIXAPI_INSTANCE_UPDATE_TINT` from a 1.6 caller.

### Instance ray visibility (1.17)

```c
#define REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY 0x1u

typedef struct remixapi_InstanceInfoRayVisibilityEXT {  // flat, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT (0x4E56100D)
  remixapi_StructType sType;
  void*               pNext;
  uint32_t            bodySize;  // 16 for revision 1
  uint32_t            revision;  // 1
  uint32_t            flags;     // REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_*
  uint32_t            reserved;  // 0
} remixapi_InstanceInfoRayVisibilityEXT;
```

Chained on `DrawInstance`: which rays see the instance. All zero, or no
struct, is every ray. With `SECONDARY_ONLY`, camera rays pass through the
instance and reflection and refraction (PSR) rays and indirect rays still see
it. It is meant for particles that the host also draws on screen with
`DrawParticleBatch` and `REMIXAPI_PARTICLE_BATCH_FLAG_HIDE_BEHIND_PSR`
("Host particle batches"): the batch draws them on screen, the traced copy in
mirrors, glass and water, and neither is seen twice.

- **What qualifies.** Alpha-blended particles that the runtime resolves
  unordered (for example with `REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE`). A
  mesh of camera-facing quads (triangles (0, 1, 2) and (0, 2, 3) of each four
  vertices, roughly square, no zero-area padding, at most 65536 vertices)
  becomes intersection billboards and builds no triangle BLAS. Other meshes
  stay triangles, which secondary rays then hit; the log says once why.
- **When it cannot work.** With `rtx.enableBillboardOrientationCorrection`
  off, `rtx.useIntersectionBillboardsOnPrimaryRays` on or
  `rtx.enableSeparateUnorderedApproximations` off, camera rays and PSR rays
  use the same mask bits. A flagged instance is then hidden (one log line), as
  are flagged instances that are not unordered particles and the player
  model's or view model's, so the host's own copy is still the only one on
  screen. Behind a ray portal a camera ray sees the traced copy.
- **Cost.** PSR rays walk up to `rtx.unorderedResolve.psrMaxSteps` particle
  hits (default 128, as before); 32 keeps reflected smoke cheap. Indirect rays
  cannot be told apart from PSR rays by mask, so they see the instance too.
- A struct with a revision below 1, a short body, an unknown flag or a nonzero
  `reserved` rejects the instance. `QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE,
  REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT)` answers 1 on a
  runtime that reads it; a host checks it before relying on it, since other
  runtimes ignore the struct and would show the instance to camera rays. Not
  tested through the bridge. How it works:
  [RasterParticles.md](../documentation/RasterParticles.md#particles-in-reflections).

---

## D3D9 buffers and textures (1.5)

```c
remixapi_ErrorCode ImportD3D9Buffer(void* d3d9Buffer, remixapi_BufferId id, uint32_t flags);
remixapi_ErrorCode ImportD3D9TextureVNext(void* d3d9Texture, uint64_t hash, uint32_t encoding, uint32_t flags,
                                          uint64_t* out_hash, remixapi_TextureHandle* out_handle);
#define REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH 0x1u
#define REMIXAPI_D3D9_TEXTURE_IMPORT_IN_PLACE     0x2u  // 1.13
#define REMIXAPI_D3D9_TEXTURE_IMPORT_SRGB         0x4u  // 1.13
#define REMIXAPI_D3D9_TEXTURE_IMPORT_OPAQUE_ALPHA 0x8u  // 1.13
```

Phase 4 of the v-next API ([api-vnext-design.md](api-vnext-design.md),
sections 4.11 and 6.6): a host on the D3D9 path, a 64-bit one or a 32-bit
one behind the bridge, hands over the buffers and textures it created on the
registered D3D9 device instead of copying their contents. Callers that pass a
version before 1.5 do not get these slots. Both may be called from any thread.
`rtx.apiRecord` does not record them yet.

**`ImportD3D9Buffer`** names an `IDirect3DVertexBuffer9` or
`IDirect3DIndexBuffer9` of the registered device with a buffer id, for the
ranges of `CreateMeshFromBuffers` and `UpdateMeshFromBuffers`, as
`ImportD3D11Buffer` does for D3D11.

- Any pool and usage is accepted. The mesh calls copy the ranges they read in
  the device's command stream order, as a draw reads them, so a mesh sees what
  the host wrote before the call.
- MANAGED and SYSTEMMEM buffers upload the host's pending writes (their dirty
  range) before each mesh call that reads them, and before each read of a
  `DEFORMING` mesh, as the D3D9 path does before a draw.
- A DEFAULT buffer locked with `D3DLOCK_NOOVERWRITE` follows a draw's rules:
  the host does not overwrite a range that a call before the lock reads.
  `D3DLOCK_DISCARD` gives the buffer new memory and leaves earlier reads alone.
- `flags` takes `REMIXAPI_BUFFER_FLAG_IMMUTABLE` or
  `REMIXAPI_BUFFER_FLAG_HOST_WRITES` as a hint, or 0, but not both.
- The runtime keeps the buffer object alive until `ReleaseBuffer`, and
  updatable meshes keep it alive after that, so the host may release its own
  reference at once.
- Instance streams cannot read a D3D9 buffer and return `UNSUPPORTED_FORMAT`;
  use `CreateBufferFromData` or `CreateHostBuffer` for them.
- An object that is not a buffer of the registered device returns
  `INVALID_ARGUMENTS`. Without a registered D3D9 device the call returns
  `REMIX_DEVICE_WAS_NOT_REGISTERED`, and a live id returns `LIVE_OBJECT`.

**`ImportD3D9TextureVNext`** makes a texture from an `IDirect3DTexture9` of
the registered device, as `ImportD3D11TextureEx` does for D3D11. Materials
name it by its hash, as they name a `CreateTexture` texture (`"0x"` and the
hash in hexadecimal), and `DestroyTexture` frees it.

- With `hash` nonzero and no flag, the texture gets that hash.
- With `REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH` and `hash` 0, it gets the
  hash the D3D9 path gives the image, so replacements, captures and `rtx.conf`
  texture lists made for the game's own draws name it. Any other combination
  returns `INVALID_ARGUMENTS`. `out_hash`, when not null, receives the hash
  the texture got.
- `encoding` is a `REMIXAPI_TEXTURE_ENCODING_*` value, as for D3D11.
- A MANAGED texture uploads the host's pending writes first. The runtime then
  copies the image on the GPU in the device's command stream order, so later
  writes by the host do not change the texture. The copy follows the mip cap
  and the memory-pressure rules of a D3D11 import.
- `REMIXAPI_D3D9_TEXTURE_IMPORT_IN_PLACE` promises that the host will not write
  the texture again. The runtime then samples the host's own image, so the
  texture takes VRAM once. Render targets and `DYNAMIC` or `AUTOGENMIPMAP`
  textures are still copied, and so is every import while
  `rtx.hostImport.shareImmutableTextures` is off.
- `REMIXAPI_D3D9_TEXTURE_IMPORT_SRGB` reads the texels as sRGB, and
  `REMIXAPI_D3D9_TEXTURE_IMPORT_OPAQUE_ALPHA` reads alpha as 1.
- A texture with no image data yet (no upload, so no hash) returns
  `GENERAL_FAILURE`. Only 2D textures are accepted.

**Through the bridge** only the object's id crosses to the server, which
resolves it to its own D3D9 object, so no bytes are copied. See "v-next
through the bridge" below.

---

## Meshes through the bridge

`CreateMeshBatched` is the same call as `CreateMesh` through the bridge, since
neither waits for the server. A create of a hash that is still live returns the
handle that the hash already has. Skinning arrays shorter than
`bonesPerVertex * vertices_count` return `INVALID_ARGUMENTS`.

The client forwards `remixapi_MeshInfoRefreshGeometryEXT` and
`remixapi_AssetKeyEXT` on both calls, for callers of every version.

---

## Retained instances through the bridge

The 32-bit bridge client exports the retained-instance calls by name, as the
runtime does. A missing export means a bridge that predates them.

- Every call returns without waiting for the server. The client names the
  handles itself, and the server maps them to the runtime's.
- The client returns argument errors. Errors that only the runtime finds are
  logged by the server, and later calls with that handle are dropped.
- The chained structs are the ones that `DrawInstance` forwards.

---

## Host settings through the bridge

The 32-bit bridge client exports the host-settings calls by name, as the
runtime does, and `remixapi_PollHostSettings`, which only it exports.
`RegisterHostSetting`, `SetHostSettingValue` and `ClearHostSettings` return
without waiting for the server. `GetHostSettingsGeneration` and
`GetHostSettingValue` each wait for it.

Call `PollHostSettings` once per frame instead, with the generation it last
returned. An unchanged generation is answered from a copy that the server
publishes at each Present, without a wait. A changed one costs one wait and
brings every value along.

---

## v-next through the bridge (1.5)

The 32-bit bridge carries the v-next calls of 1.2 to 1.5 for callers that pass
version 1.5 or later ([api-vnext-design.md](api-vnext-design.md), section 6.6).
Older callers keep the null slots and the wire format they had. The client
fills `CreateBufferFromData`, `ReleaseBuffer`, `CreateMeshFromBuffers`,
`CreateHostBuffer`, `BufferWritten`, `UpdateMeshFromBuffers`,
`SetSceneConventions`, `DescribeInstances`, `UpdateInstances`,
`DestroyInstances`, `ImportD3D9Buffer` and `ImportD3D9TextureVNext`.
`ImportD3D11Buffer` stays null.

**Bulk data.**

- `ImportD3D9Buffer` and `ImportD3D9TextureVNext` send the bridge object's id.
  The server holds the game's buffers and textures, with what the game wrote
  through `Lock` and `Unlock`, so no bytes cross.
- `CreateBufferFromData` sends its bytes once through the bridge's data
  channel, in pieces when they are larger than one item of it.
- `CreateHostBuffer` hands the host memory of the bridge client.
  `BufferWritten` copies the range on the calling thread into a block of the
  bridge's shared heap when it is on, or into the data channel otherwise or
  when the heap is full. The server copies it into the runtime's memory for the
  buffer and calls `BufferWritten` there. The host may write the memory again
  as soon as the call returns.
- Mesh descriptions cross field by field, with their stream, attribute, index
  and submesh arrays as bytes (their layouts are the same on x86 and x64).
  Instance updates and destroyed ids cross as one item per call.

**Results.** Every call returns without waiting for the server, except
`ImportD3D9TextureVNext` with `REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH` and
a non-null `out_hash`, which waits for the hash. The client returns what it can
check: argument errors, `LIVE_OBJECT` and `UNKNOWN_OBJECT` for the buffer ids
it named, `ALREADY_EXISTS` for a second `SetSceneConventions` or one after
v-next content, and `UNSUPPORTED_STRUCT` for a strict chain that names a struct
it does not forward. Errors that only the runtime finds (formats, ranges, a
live mesh hash, unknown instance ids) are logged by the server, and the
client's handle then names nothing.

**Handles and ids.** `CreateMeshFromBuffers` and `ImportD3D9TextureVNext`
return the client's own handle numbers, as `CreateMesh` and `CreateTexture` do.
The server maps material handles (submeshes, instance updates, material
overrides) and mesh handles (instance descriptions, `UpdateMeshFromBuffers`) to
the runtime's. Buffer and instance ids cross unchanged.

**Chained structs.** The client forwards `remixapi_AssetKeyEXT` on
`CreateMeshFromBuffers`; on `DescribeInstances` the object picking, blend,
bone transform, particle system, GPU instancing, bone palette and material
override extensions; and every struct of the flat range (0x4E561000 to 0x4E561FFF) on
the four v-next functions, as its body bytes, even one it does not know. Since
1.5, `DrawInstance` also forwards bone palettes and material overrides.
`QueryStructSupport` reports these, and `TakeIgnoredStructs` the structs the
client drops.

**Since 1.6**, for callers that pass 1.6 or later, the client also forwards
every flat struct on `CreateMaterial` (`remixapi_MaterialInfoMappingEXT`) and
on `DrawInstance` (`remixapi_InstanceTintEXT`), and
`remixapi_TextureInfoHostImportEXT` on `CreateTexture` (its `vkFormat`,
`encoding` and `flags` cross as three words), so BC formats beyond
`remixapi_Format` reach the runtime as they are. `UpdateInstances` takes
`REMIXAPI_INSTANCE_UPDATE_TINT`, and `QueryFormatSupport` knows
`REMIXAPI_FORMAT_USE_TEXTURE`. Slots name textures by hash, which the bridge
passes on unchanged, so a material description names a texture that the host
created through the bridge by the hash it gave `CreateTexture`, not by the
handle the bridge returned.

**Differences from the 64-bit path.**

- Instance streams read the bytes of a host buffer's last `BufferWritten`,
  since the server reads them after the call returned.
- `QueryFormatSupport` answers from a table compiled into the client. The
  runtime accepts a format only when that table and its decode agree, and logs
  a disagreement.
- Call the v-next functions from the thread that drives the game's device, as
  the other bridge calls.

---

## Lights

### `CreateLight` / `CreateLightBatched` / `DestroyLight`

```c
remixapi_ErrorCode CreateLight(
    const remixapi_LightInfo* info,
    remixapi_LightHandle*     out_handle);
remixapi_ErrorCode CreateLightBatched(
    const remixapi_LightInfo* info,
    remixapi_LightHandle*     out_handle);
remixapi_ErrorCode DestroyLight(remixapi_LightHandle handle);
```

`CreateLight` registers a persistent light: it stays in every frame until
`DestroyLight`. `CreateLightBatched` queues the create until the end of the frame
(`Present`, `remixapi_RenderD3D11` or the D3D9 device's own `Present`).
`DestroyLight` is queued the same way. The calls for one hash count in the order you make
them: a create after a destroy replaces the light and keeps its identity for temporal
reuse, and a destroy after a create or an update removes the light. An update after a
destroy does nothing.
`remixapi_LightInfo` is the base; attach one of:

| Extension | Light shape |
| :-- | :-- |
| `remixapi_LightInfoSphereEXT` | Sphere / point with optional cone shaping. |
| `remixapi_LightInfoRectEXT` | Rectangular area light. |
| `remixapi_LightInfoDiskEXT` | Disk area light. |
| `remixapi_LightInfoCylinderEXT` | Cylinder light. |
| `remixapi_LightInfoDistantEXT` | Sun / directional. |
| `remixapi_LightInfoDomeEXT` | Image-based dome (skybox). |
| `remixapi_LightInfoUSDEXT` | USD-token-backed light; if attached, sibling EXTs and `radiance` on the base are ignored. |

`remixapi_LightInfoLightShaping` (used inside the sphere/rect/disk
EXTs) gives spotlight-style cone shaping with cone angle / softness /
focus exponent.

The sphere, rect, disk, cylinder and distant EXTs carry
`volumetricRadianceScale`. The runtime multiplies the light's radiance
by it only in the volumetrics passes (froxel integration and its light
sampling), and every other pass uses the unscaled radiance. Set it to 0
for lights that belong to a first-person view, such as a flashlight or a
muzzle flash, to keep them out of fog and volumetric scattering without
changing how they light surfaces. The light still takes part in the
volumetrics passes' light sampling, where it adds nothing. 1 is the
neutral value. The developer option
`rtx.volumetrics.debugDisableRadianceScaling` treats every scale as 1.
### Light gobos (1.8)

```c
typedef struct remixapi_LightInfoGoboEXT {  // flat, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT
  remixapi_StructType sType;
  void*               pNext;
  uint32_t            bodySize;         // 48 for revision 1
  uint32_t            revision;         // 1
  uint64_t            textureHash;      // a texture from CreateTexture or an import
  remixapi_Float3D    up;               // zero: the world up axis
  float               fovDegrees;       // zero: twice the shaping cone angle
  float               rotationDegrees;
  uint32_t            wrapMode;         // REMIXAPI_LIGHT_GOBO_WRAP_CLAMP, _REPEAT, _MIRROR or _EXTEND
  remixapi_Bool       invert;
  remixapi_Bool       useAlpha;
} remixapi_LightInfoGoboEXT;
```

Chain `remixapi_LightInfoGoboEXT` on the `remixapi_LightInfo` of a sphere light
with shaping (`CreateLight`, `CreateLightBatched`, `UpdateLightDefinition`) to
project a texture from it, as a USD light's `inputs:shaping:gobo:*` attributes do
(`documentation/LightGobos.md`). The fields mean what the USD attributes of the
same names mean, and the attributes the struct does not carry keep their
defaults.

- **The texture** is named by its hash, like the `0x<hash>` paths of a material.
  Upload it first with `CreateTexture` (a BC texture can go up as the game stores
  it, with `remixapi_TextureInfoHostImportEXT`). The light can be created before
  the texture: it renders without its gobo until a texture with that hash is
  resident, and the runtime looks the hash up each frame. Destroying the texture
  takes the gobo away again.
- **`up`** orients the image: its top faces `up`, projected across the shaping
  direction. The light's `remixapi_LightInfoSphereEXT` has no orientation of its
  own, so pass the light's up axis when the image has to turn with the light.
- A `textureHash` of 0 attaches no gobo, and a light without shaping ignores the
  struct with a one-time warning. `CreateLight` returns `INVALID_ARGUMENTS` for a
  revision below 1, a `bodySize` below 48, an unknown `wrapMode` or a value that
  is not finite.
- `QueryStructSupport` reports revision 1 on both light functions. The 32-bit
  bridge does not carry it yet.

### Bounce light of a light (1.19)

```c
typedef struct remixapi_LightInfoIndirectEXT {  // flat, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT
  remixapi_StructType sType;
  void*               pNext;
  uint32_t            bodySize;               // 16 for revision 1
  uint32_t            revision;               // 1
  float               indirectRadianceScale;  // 0 to 65504; 1 is the light's normal bounce light
  uint32_t            reserved;               // 0
} remixapi_LightInfoIndirectEXT;
```

Chain `remixapi_LightInfoIndirectEXT` on the `remixapi_LightInfo` of a sphere,
rect, disk, cylinder, distant or USD light (`CreateLight`, `CreateLightBatched`,
`UpdateLightDefinition`) to scale the light it adds after a bounce, at every
path vertex past the first surface. The first surface keeps the light's full
direct light: what the camera sees, and what it sees in mirror-like reflections and
through clear glass (primary surface replacement). Surfaces seen in other reflections,
such as a rough wet road's, get the scaled light.

Use it for lights the original game used only for direct lighting, such as street
lamps that should light the road but not wash the walls around them with their
colour. 0 removes the light's bounce light, values between 0 and 1 weaken it,
and values above 1 strengthen it.

```c
remixapi_LightInfoIndirectEXT indirect = {
  REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT, NULL, 16, 1, 0.0f, 0 };
remixapi_LightInfoSphereEXT sphere = { REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT, &indirect };
/* ... position, radius, shaping ... */
remixapi_LightInfo info = { REMIXAPI_STRUCT_TYPE_LIGHT_INFO, &sphere };
/* ... hash, radiance ... */
remix.CreateLight(&info, &handle);
```

- A light without the struct uses 1. `UpdateLightDefinition` without the struct
  sets the light back to 1.
- The bounce light reaches the screen through ReSTIR GI, SHaRC, NRC and the NEE
  cache, which all take their light from the same secondary vertices, so they
  pick up the scaled light. After a change they settle at their usual speed.
- Volumetric lighting is not affected; use `volumetricRadianceScale` for it. Dome
  lights ignore the struct.
- `CreateLight` returns `INVALID_ARGUMENTS` for a negative or non-finite factor,
  and clamps a larger one to 65504. A struct with a `revision` below 1 or a
  `bodySize` below 16 is ignored.
- A light replacement (`light_<key>` in a mod) keeps the factor of the API light
  it replaces.
- `QueryStructSupport` reports revision 1 on both light functions. The 32-bit
  bridge does not carry it yet.

### `DrawLightInstance`

```c
remixapi_ErrorCode DrawLightInstance(remixapi_LightHandle lightHandle);
```

Adds the light to the current frame. Lights from `CreateLight` are already in
every frame, so this call is optional.

### `UpdateLightDefinition`

```c
remixapi_ErrorCode UpdateLightDefinition(
    remixapi_LightHandle handle,
    const remixapi_LightInfo* info);
```

Queues a definition update for an existing handle, applied at the end of the
frame on the render thread, in place. It keeps the light's identity for temporal
reuse, which a destroy in one frame and a create in a later one loses. Through the bridge it is forwarded and
returns without waiting for the server.

### Light replacements

A mod replaces or tunes an API light the way it does a D3D9 game light: with a
prim under `/RootNode/lights` named `light_<key>`, the key written as 16
hexadecimal digits. The key is `remixapi_LightInfo::hash`, the hash the light
was created with. A host that chains `remixapi_AssetKeyEXT` on
`remixapi_LightInfo` (`CreateLight`, `CreateLightBatched`,
`UpdateLightDefinition`) gives the light a stable key: the runtime looks the
replacement up by `key`, then by each alias in order, then by the hash. The key
stays with the light until `DestroyLight`, so an update without the struct
keeps it. `assetName` is not a key on lights. The bridge does not forward the
struct on lights, so 32-bit hosts are matched by the hash.

The replacement works as it does for game lights:

- Attributes the prim does not author come from the API light. The light's
  radiance splits into `color` (brightest channel 1) and `intensity` (the
  brightest channel). A prim without a light type takes the API light's type.
- A prim without a transform stays at the API light's position and
  orientation. Child lights without a transform of their own are placed
  relative to the API light.
- `inputs:intensity = 0` turns the light off.
- Each update of the light (`UpdateLightDefinition`, or a create that re-sends
  the hash) is merged again, so tuned lights still follow the host. A hot
  reload of the mod updates every live API light.
- Dome lights are not replaced. "Enable Enhanced Lights"
  (`rtx.enableReplacementLights`) turns light replacements off for API lights
  too.

The light debug view ("Light Statistics", "Draw Light Hashes") shows an API
light's key, so a hash can be copied from there. The log names each API light
the first time a replacement matches it (`[LightReplacement]`), and
`[PerfCpu]` counts them as `apiLightsReplacedPerFrame`.

```usda
#usda 1.0

over "RootNode"
{
    over "lights"
    {
        # Tunes an API light: its shape and position stay, its color and brightness change.
        over "light_0123456789ABCDEF"
        {
            float inputs:intensity = 50
            color3f inputs:color = (1, 0.8, 0.6)
        }

        # Turns an API light off.
        over "light_00000000DEADBEEF"
        {
            float inputs:intensity = 0
        }

        # Renders an API light as a rect light at the same place.
        def RectLight "light_FEDCBA9876543210"
        {
            float inputs:width = 40
            float inputs:height = 10
            float inputs:intensity = 200
        }
    }
}
```

---

## Textures

### `CreateTexture` / `DestroyTexture`

```c
remixapi_ErrorCode CreateTexture(
    const remixapi_TextureInfo* info,
    remixapi_TextureHandle*     out_handle);
remixapi_ErrorCode DestroyTexture(remixapi_TextureHandle handle);
```

Direct CPU → GPU texture upload with a stable runtime hash. `remixapi_Format`
names a curated subset of formats — RGBA / BGRA in UNORM and SRGB, plus BC1 /
BC3 / BC5 / BC7 block-compressed variants. Its values are the enum's own: BC3
and BC5 do not have their `VkFormat` value. `info->data` holds all mip levels
sequentially, each a mip's rows of blocks tightly packed for BC formats;
`info->dataSize` is the total byte count. Nothing is decoded: a BC texture
stays BC on the GPU.

**Compressed textures as is (1.6).** Every other format goes through
`remixapi_TextureInfoHostImportEXT::vkFormat` with its `VkFormat` value: BC1
with alpha (133, 134), BC2 (135, 136), BC4 (139, 140), BC5 SNORM (142), BC6H
(143, 144) among them. `QueryFormatSupport(REMIXAPI_FORMAT_USE_TEXTURE,
vkFormat, &supported)` says which formats a runtime takes: R8, R8G8, RGBA8 and
BGRA8 (UNORM and SRGB), A2B10G10R10, RGBA16F and BC1 through BC7 in every
variant, when the device can sample them. A runtime before 1.6 returns
`INVALID_ARGUMENTS` for the use. Through the bridge the struct crosses for
callers of 1.6 or later.

Chain `remixapi_TextureInfoHostImportEXT` on `remixapi_TextureInfo` to
reproduce what a D3D11 import carries (the API recorder's replayer uses
it for recorded imports):

| Field | Meaning |
| :-- | :-- |
| `encoding` | `REMIXAPI_TEXTURE_ENCODING_*`, as for `ImportD3D11TextureEx`. |
| `vkFormat` | When nonzero, the `VkFormat` of the pixel data, overriding `format`. Any 2D sampled format the device supports. |
| `flags` | `REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE` swaps the image of the live texture registered under `hash` in place and keeps its texture-table slot, as `ReplaceD3D11TextureEx` does. Without a live texture under that hash, the texture is created normally. |

A runtime that predates the struct ignores it.

### `AddTextureHash` / `RemoveTextureHash`

```c
remixapi_ErrorCode AddTextureHash(const char* textureCategory, const char* textureHash);
remixapi_ErrorCode RemoveTextureHash(const char* textureCategory, const char* textureHash);
```

Registers a texture hash into a named category — used by the asset
replacer to match captured content against runtime classifications
(sky, terrain, UI, etc.) without needing per-frame draw-time hints.

---

### `remixapi_UpdateTexture` (named export)

```c
remixapi_ErrorCode remixapi_UpdateTexture(const remixapi_TextureUpdateInfo* infos, uint32_t count);
```

Writes rectangles of a texture made by `CreateTexture`, for painted decals, wetness masks and dynamic UI surfaces. Each
info names a texture and its rectangles. Each rectangle has a position and size at mip 0, a row pitch (0 means tightly
packed) and pixels in the texture's own format, with no conversion. The pixels are copied before the call returns, on the
calling thread.

The writes apply on the command stream, in order with your other calls. The texture keeps its handle and table slot, so
materials, meshes and BLASes are untouched. Lower mips are regenerated only for the changed rectangles, with a box filter
that reads each changed texel's whole 2x2 block, in linear space for an sRGB format. Far-apart rectangles are regenerated
apart, unless there are more than 16. Mips the host uploaded by other means are overwritten only inside those areas.

A texture with mips of its own, in a format the device can filter, gets the transfer usage this needs when it is created.
That costs no memory, so a texture that is never updated pays nothing.

| Input | Result |
| :-- | :-- |
| A compressed format, an imported D3D11 texture, or mips in a format the device cannot filter | `REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE` |
| A null array with a count, null pixels, a rectangle outside the texture, a pitch shorter than a row | `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` |
| A handle `CreateTexture` did not make or that is destroyed | `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` |

Any error applies nothing from the batch.

A `CreateTexture` for a live handle without `REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE` keeps the live image, so updates
keep writing that image. When a replacing create changes the format while an update is in flight, the update is dropped
with a warning and counted in `dropped`.

**Opacity micromaps.** With `rtx.opacityMicromap.rebakeOnTextureChange` on (the default), a patch drops the micromaps baked
from that texture and they rebake, at most `rtx.opacityMicromap.maxTextureChangeRebakesPerFrame` per frame. Until the new
bake is ready, the old one or plain any-hit tests apply. With the option off, an alpha-tested surface keeps the micromap
of the old alpha. Every patch counts, whichever channels it changes, so patching an alpha-tested texture every frame keeps
it rebaking. Keep frequently patched textures off alpha-tested materials.

The `[TextureUpdate]` log line reports the totals: `batches`, `rects`, `texels`, `mipTexels` and `dropped`.

## Configuration — `SetConfigVariable`

```c
remixapi_ErrorCode SetConfigVariable(const char* key, const char* value);
```

The string-keyed escape hatch into the runtime's `RtxOptions` system.
Any option in [`RtxOptions.md`](../RtxOptions.md) — every `rtx.*` knob
the runtime exposes — is reachable through this single function.
Values are stringified the same way they appear in `rtx.conf`
(numbers, booleans as `true`/`false`, vectors as `x, y, z`). The value goes into
the user layer, which wins over `rtx.conf` and loses to a selected graphics preset,
and the render thread applies it at a frame boundary. A value set before `Startup` is kept
and applied over the config files when the runtime loads them. A key that is not an option
returns `GENERAL_FAILURE`, and a value that the option cannot read returns `INVALID_ARGUMENTS`
and changes nothing (through the bridge the call returns `SUCCESS` regardless). An empty value
returns `SUCCESS` and leaves the option as it is.
Options documented as taking effect after a restart do not change at runtime.

```c
iface.SetConfigVariable("rtx.bloom.enable",            "true");
iface.SetConfigVariable("rtx.bloom.luminanceThreshold", "0.4");
iface.SetConfigVariable("rtx.fogColorScale",            "0.25");
```

For the full list of available keys, see [`RtxOptions.md`](../RtxOptions.md).
For the architecture (config layers, priority, persistence), see
[`RemixConfig.md`](../documentation/RemixConfig.md). For fork-side `rtx.*` namespaces
that exist specifically as plugin-tuning surfaces (e.g.
`rtx.weather.*`), see [Convention namespaces](#convention-namespaces).

The value goes to the User layer, except an option flagged `NoSave`, which goes to the Derived layer. Options
are read from layers at the end of the frame. A host that writes an option with a menu control every
frame overrides the player's change to it, so write it on change only, or use a config layer.

---

## Config layers (named exports)

```c
remixapi_ErrorCode remixapi_CreateConfigLayer(const remixapi_ConfigLayerInfoEXT* info, uint64_t* out_handle);
remixapi_ErrorCode remixapi_SetConfigLayerBlends(const remixapi_ConfigLayerBlend* blends, uint32_t count);
remixapi_ErrorCode remixapi_DestroyConfigLayer(uint64_t handle);
remixapi_ErrorCode remixapi_GetConfigValue(const char* key, char* value, uint32_t* inout_size);
```

A config layer is a sparse `.conf` file that the host fades in and out, for authored looks such as weather, time of
day and interiors. The host decides when and how fast, and the runtime only blends. Resolve each export with
`GetProcAddress`; they are not members of `remixapi_Interface`.

A layer comes from one of two sources, with the same blending and order:

- **A file:** `confPath`. The Option Layers view shows it by file name, and its save button writes to that file.
- **Values in memory:** `values_values`, `values_count` and `layerName`. The view shows it under that name, and nothing
  ever writes it to a file.

Do not use a layer for values you compute every frame. A blend change walks the option table when it is applied, and
every option the layer holds is resolved again.

```c
remixapi_ConfigLayerInfoEXT info = { REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT };
info.confPath         = L"rain.conf";
info.priority         = 10000;
info.initialStrength  = 0.0f;
info.initialThreshold = 0.5f;
uint64_t rain = 0;
if (pfnCreateConfigLayer(&info, &rain) == REMIXAPI_ERROR_CODE_SUCCESS) {
  // Each frame of the fade:
  remixapi_ConfigLayerBlend blend = { rain, fadeAmount, 0.5f };
  pfnSetConfigLayerBlends(&blend, 1);
}
```

| Rule | Behavior |
| :-- | :-- |
| Order | Higher priorities blend over lower ones. Priority is clamped to 100..10000000. That band is above `rtx.conf`, a mod's `rtx.conf`, environment overrides and derived values, and below user settings and quality presets, so a player's slider always wins. |
| Blending | Float and vector options blend by strength. Other types apply once strength reaches the threshold. |
| Persistence | A blend holds until you change it, and it can go down as well as up. Two calls in one frame: the last one counts. |
| Sharing | The same path and priority share one layer, reference counted. The layer takes the highest strength and lowest threshold of its handles. A graph component on the same layer can raise the strength but not lower it. |
| Timing | Calls apply in command-stream order, and options resolve at the end of the frame. `remixapi_GetConfigValue` sees the result after that. |
| Lifetime | `Shutdown` releases the host's layers, and the next initialization starts with none. A device registered over another without `Shutdown` keeps them and their handles, because options are process-wide. |

```c
const remixapi_ConfigLayerValue values[] = { { "rtx.fogColorScale", "0.25" }, { "rtx.bloom.enable", "True" } };
remixapi_ConfigLayerInfoEXT info = { REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT };
info.values_values    = values;
info.values_count     = 2;
info.layerName        = "Interior";
info.priority         = 10000;
info.initialStrength  = 1.0f;
info.initialThreshold = 0.5f;
```

`remixapi_CreateConfigLayer` reads and parses a file on the calling thread, and copies in-memory values during the call.

| Input | Result |
| :-- | :-- |
| A bad struct or a non-finite value | `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` |
| Both sources, or neither | `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` |
| A list with an unknown key or a value its option cannot read, or an empty list | `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS`, and nothing changes |
| A name that is empty, over 128 characters, or holds a path separator or a `.conf` ending | `REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` |
| A name in use with another priority or other values | `REMIXAPI_ERROR_CODE_ALREADY_EXISTS` |
| The same name, priority and values | Shares the layer, reference counted |
| A missing or unreadable file | `REMIXAPI_ERROR_CODE_GENERAL_FAILURE` |
| A file with an option this runtime lacks | Ignored, as in any `.conf` |
| A file with a value its known option cannot read | That value is dropped with a warning in the log |

`remixapi_SetConfigLayerBlends` checks the whole batch first. A non-finite value or a handle that is not live returns
`REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS` and applies nothing. `remixapi_DestroyConfigLayer` returns the same for a handle
that is not live.

`remixapi_GetConfigValue` returns the resolved value as `.conf` text. A null `value` reports the size including the
terminator in `*inout_size`. A buffer that is too small returns `REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL` (`0x4E560002`)
and the needed size. An unknown key returns `REMIXAPI_ERROR_CODE_GENERAL_FAILURE`.

Layers appear in the developer menu's Option Layers view, with their strength and threshold. Moving those sliders
changes the blend until the host sets it again. Saving the player's settings writes only the User layer, so a host
layer's values never reach `user.conf`. The view's save button on a file layer writes to that layer's own file. An
in-memory layer has no save button.

---

## Distortion volumes — `SetDistortionVolumes` (1.9)

```c
typedef struct remixapi_DistortionVolume {
  remixapi_Float3D position;  // the center relative to this frame's SetupCamera camera, world axes and units
  float            radius;    // world units
  float            strength;  // 0 bends nothing
} remixapi_DistortionVolume;

remixapi_ErrorCode SetDistortionVolumes(const remixapi_DistortionVolume* volumes, uint32_t count);
```

Screen distortion, such as a game's refraction or heat-haze shells, as
spheres. The call replaces the set (at most `REMIXAPI_MAX_DISTORTION_VOLUMES`,
64; the rest are dropped); the set stays until the next call, so call it every
frame it changes and with `count` 0 to clear it. The runtime neither traces nor
draws the volumes: RemixFX effects read them at binding 17
([RemixFx.md](RemixFx.md#distortion-volumes)) and decide how they bend the
view. Any thread. Not through the bridge (the slot stays null there). Returns
`INVALID_ARGUMENTS` for a null array with a nonzero count. Appended to
`remixapi_Interface` in 1.9; the runtime writes the slot only for callers that
pass 1.9 or later.

---

## Host particle batches — `DrawParticleBatch` (1.17)

```c
typedef struct remixapi_ParticleVertex {
  float    position[3];  // batch space (transform below), world units
  float    texcoord[2];
  uint32_t color;        // 0xAARRGGBB, multiplies the texture
} remixapi_ParticleVertex;

#define REMIXAPI_PARTICLE_BLEND_ALPHA    0u
#define REMIXAPI_PARTICLE_BLEND_ADDITIVE 1u

#define REMIXAPI_PARTICLE_BATCH_FLAG_KEEP_ORDER      0x1u   // drawn in the given order, not sorted
#define REMIXAPI_PARTICLE_BATCH_FLAG_UNLIT           0x2u   // no scene light, emission only
#define REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_U         0x4u
#define REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_V         0x8u
#define REMIXAPI_PARTICLE_BATCH_FLAG_HIDE_BEHIND_PSR 0x10u  // nothing drawn behind mirrors, glass, water, portals

typedef struct remixapi_ParticleBatchInfo {
  remixapi_StructType            sType;     // REMIXAPI_STRUCT_TYPE_PARTICLE_BATCH_INFO (0x4E560020)
  void*                          pNext;
  const remixapi_ParticleVertex* vertices;  // 4 per quad, around it: triangles (0, 1, 2), (0, 2, 3)
  uint32_t                       quadCount;
  uint32_t                       blendMode;
  uint32_t                       flags;
  uint32_t                       reserved0;
  uint64_t                       texture;   // texture hash, 0 = white
  float                          transform[3][4];  // batch space to world, rows; all zero = identity
  float                          emission[3];      // added to the light; times texture and colour
  float                          softDistance;     // world units, 0 = hard depth test
  float                          skyLight;         // 0..1 share of the sky provider's light
  uint32_t                       reserved1;
} remixapi_ParticleBatchInfo;

remixapi_ErrorCode DrawParticleBatch(const remixapi_ParticleBatchInfo* info);
```

Particles the host has already simulated, drawn as textured quads by the
raster particle pass over the rendered frame, after the upscaler and before
tone mapping, instead of being submitted as geometry that every ray has to
test. Use it for non-emissive effects (smoke, dust, steam, mist): the
particles are not part of the ray-traced scene, so they are not seen in
reflections, refractions or indirect light, cast no shadow and light nothing.
Effects that must light the scene stay geometry.

- **Per frame.** A batch is drawn in the frame of the next `Present`, like a
  `DrawInstance`, and must be submitted again every frame. Call it from the
  thread that calls `DrawInstance`. The vertices are copied on the call.
- **Space.** Positions are in the space of `DrawInstance` transforms; the
  optional `transform` maps the batch's own space to it (a zero matrix is the
  identity). Quads whose four corners have an alpha of 0 are skipped, so a
  host need not compact its padding, but sending live quads only is cheaper.
- **Look.** The colour is the texture times the vertex colour, linearized
  afterwards unless the texture has an sRGB format, as the path tracer
  combines them for its albedo; the alpha is their product. The light is the
  volumetric radiance cache as a traced particle takes it, plus `skyLight`
  times the sky provider's sky light (scaled by
  `rtx.particles.skyAmbientScale`, as
  `remixapi_MaterialInfoOpaqueSkyLitParticleEXT` gives it), plus `emission`.
  With the sky provider the air and fog in front of the particle apply.
  `ALPHA` covers what is behind by the alpha; `ADDITIVE` adds the light
  times the alpha and hides nothing.
- **Order.** Quads are sorted back to front within the batch (unless
  `KEEP_ORDER`), and batches are drawn farthest first by their mean depth,
  before the pass's own rain and snow.
- **Depth.** Each fragment is tested against the scene's depth with a fade over
  `softDistance`, and against mirrors, glass and water by the PSR surface's own
  distance. `HIDE_BEHIND_PSR` hides the batch behind every PSR surface, for
  particles the host also has traced, for example as a secondary-rays-only
  instance ("Instance ray visibility (1.17)").
- **Textures.** `texture` is a texture's hash, as the material texture slots
  take it (`CreateTexture`, the D3D11 and D3D9 imports). A batch whose texture
  is not loaded or not known is not drawn that frame.

Returns `INVALID_ARGUMENTS` for a null `info`, null `vertices` with a nonzero
`quadCount`, an unknown blend mode or flag, nonzero reserved fields, or a
negative emission or soft distance. Appended to `remixapi_Interface` in 1.17
(the runtime writes the slot only for callers that pass 1.17 or later) and
exported as `remixapi_DrawParticleBatch`, so a host with an older header can
find it with `GetProcAddress`; a runtime without it is a runtime to submit the
particles as geometry for. Not through the bridge (the slot stays null there),
and not recorded by the API recorder. How it works:
[RasterParticles.md](../documentation/RasterParticles.md#host-particle-batches).

---

## Game-state — `SetGameValue` / `GetGameValue`

```c
remixapi_ErrorCode SetGameValue(const char* key, const char* value);
remixapi_ErrorCode GetGameValue(
    const char* key,
    char*       out_buffer,
    uint32_t    in_buffer_size,
    uint32_t*   out_actual_size);
```

A second string-keyed channel, separate from `SetConfigVariable`. The
runtime stores `(key, value)` pairs in a thread-safe map that
**fork-side subsystems and graph components read by name**. The store
survives `Shutdown` / re-init, so callers do not have to re-populate
across device resets.

`GetGameValue` is two-call sized: pass `in_buffer_size=0` first to read
the required size from `*out_actual_size`, then call again with a sized
buffer. Missing keys return `REMIXAPI_ERROR_CODE_SUCCESS` with
`*out_actual_size == 0`.

Keys are not namespace-validated by the runtime — plugins choose them.
The convention used by fork-side subsystems is a leading double
underscore, for example `__mcrtx.world_origin.x`. See
[Convention namespaces](#convention-namespaces) for the registry.

---

## UI

### `GetUIState` / `SetUIState`

```c
remixapi_UIState GetUIState(void);
remixapi_ErrorCode SetUIState(remixapi_UIState state);
```

Toggles the runtime's developer UI between `NONE`, `BASIC`, and
`ADVANCED`. Useful for plugins that want to bind a hotkey or expose a
"show Remix UI" toggle from the host application. `GetUIState` also
returns `REMIXAPI_UI_STATE_BASIC` while the interactive first-use welcome
modal is open, so hosts that release cursor capture or block game input
whenever `GetUIState() != REMIXAPI_UI_STATE_NONE` cover the startup modal
as well.

### `DrawScreenOverlay`

```c
remixapi_ErrorCode DrawScreenOverlay(
    const void*       pPixelData,
    uint32_t          width,
    uint32_t          height,
    remixapi_Format   format,
    float             opacity);
```

Composites a CPU-side pixel buffer over the final frame at the
specified opacity. Intended for plugin-drawn HUDs or debug overlays
that need to land *after* tonemapping. It allocates a staging buffer on
every call.

### `remixapi_DrawScreenOverlayD3D11` (named export)

```c
remixapi_ErrorCode remixapi_DrawScreenOverlayD3D11(
    const remixapi_ScreenOverlayLayerD3D11* layers,  // bottom-first
    uint32_t                                count);  // <= 8; 0 clears
```

The GPU counterpart of `DrawScreenOverlay` for a native D3D11 host
(resolve it with `GetProcAddress`, like `remixapi_RenderD3D11`). Each
layer names an `ID3D11Texture2D` of the registered device. Remix copies
its mip 0 into a persistent image on the host's command stream, after
every draw the host issued before the call. There is no readback and no
per-call allocation, and the image is only recreated when the layer's
size or format changes. `REMIXAPI_SCREEN_OVERLAY_LAYER_PREMULTIPLIED`
composites the layer as premultiplied alpha, so render targets cleared to
transparent black can be passed without un-premultiplying them. `rect`
places the layer as fractions of the output; zero width or height means
the full output. The set keeps compositing every frame, over any
`DrawScreenOverlay` image, until the next call. While
`rtx.enableGpuScreenOverlay` is off, the call clears the set and returns
`GENERAL_FAILURE`.

---

## Color grading (named exports)

```c
remixapi_ErrorCode remixapi_SetColorGradePreset(const char* name, float blendSeconds);
remixapi_ErrorCode remixapi_SetColorGrade(const remixapi_ColorGradeEXT* grade, float blendSeconds);
remixapi_ErrorCode remixapi_MixColorGradePresets(const char* nameA, const char* nameB, float weight);
remixapi_ErrorCode remixapi_GetColorGrade(remixapi_ColorGradeEXT* out);
remixapi_ErrorCode remixapi_SaveColorGradePreset(const char* name, const remixapi_ColorGradeEXT* grade);
```

The tone mapper applies a color grade to the linear scene color before
the tone curve. These calls pick, set, mix, read and save grades. They are
named exports, not members of `remixapi_Interface`: resolve each with
`GetProcAddress`. 32-bit games reach them through the bridge, which
exports the same names.

`remixapi_ColorGradeEXT` (`sType` `REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT`,
`version` `REMIXAPI_COLOR_GRADE_VERSION`) holds the grade's fields. They
apply in this order, and their neutral values leave the color unchanged.
The last two shape the tone curve that follows the grade, and their
defaults are the standard curve:

| Field | Applies | Neutral | Range |
| :-- | :-- | :-- | :-- |
| `matrix[9]` | `color = matrix * color`, row-major | identity | -4..4 |
| `balance[3]` | a gain on red, green and blue | 1, 1, 1 | 0..4 |
| `saturation` | `lerp(luminance(color), color, saturation)`, BT.709 luminance | 1 | 0..4 |
| `contrast` | `0.18 * (max(color, 0) / 0.18) ^ contrast` per channel | 1 | 0.1..4 |
| `anchor` | where the curve's shoulder starts: values up to it pass through | 0.18 | 0.01..0.5 |
| `shoulder` | how the shoulder bends: higher stays straight longer, then bends later and harder | 0.01 | 0.001..1 |

Values outside a range are clamped. An `anchor` or `shoulder` of exactly 0
takes its default, so a zero-initialized struct gets the standard curve.

Above the anchor the curve is, per channel,
`anchor + range * t / (1 + t * exp(-shoulder / t^2))`, with
`range = peak - anchor` and `t = (color - anchor) / range`. The peak is 1
in SDR and peak nits / paper white nits with HDR output. Within the ranges
the curve rises monotonically and stays below the peak: it is monotonic
for any shoulder up to e / 2, and the anchor stays below the lowest peak.
Contrast pivots on mid gray (0.18) whatever the anchor.

Preset files also take a toe, `grade.toe` (default 0, range 0..0.9). It
darkens the values below the anchor and leaves the anchor and the shoulder
as they are: with `u = color / anchor` the curve below the anchor is
`color * (1 - toe * (1 - u)^2)`, which meets the anchor with slope 1 and
leaves black with slope `1 - toe`. A toe of 0 is the standard curve.
`remixapi_ColorGradeEXT` has no toe field: `SetColorGrade` and
`SaveColorGradePreset` set a toe of 0, and `GetColorGrade` leaves it out.
Presets with a toe keep it through `SetColorGradePreset` and
`MixColorGradePresets`.

Presets are the built-in "None", "Warm Amber" and "Olive Green", and the
preset files in `rtx.tonemap.gradePresetDirectory` (default
`rtx-remix/colorgrade` in the game folder). A preset file is
`<name>.conf`, in `rtx.conf` syntax:

```
grade.matrix = 1, 0, 0, 0, 1, 0, 0, 0, 1
grade.balance = 1, 1, 1
grade.saturation = 1
grade.contrast = 1
grade.anchor = 0.18
grade.shoulder = 0.01
grade.toe = 0
```

A missing key takes its neutral or default value. The developer menu's tone mapping
settings edit, save, revert and delete preset files. Built-in presets
cannot be overwritten or deleted, and Save As copies them.

- `SetColorGradePreset` blends to a preset over `blendSeconds` (0 = at
  once). An unknown name or a negative time returns `INVALID_ARGUMENTS`.
- `SetColorGrade` blends to the grade given field by field.
- `MixColorGradePresets` shows `nameA` and `nameB` mixed by `weight`
  (0 = A, 1 = B, each field interpolated linearly) at once, with no blend
  time. Call it again as the weight changes, for a day/night or an
  interior/exterior transition. The mix follows edits to either preset.
- `GetColorGrade` writes the grade on screen, part way through a blend
  included. Set `out->sType` and `out->version` first.
- `SaveColorGradePreset` writes a preset file, replacing a saved preset of
  the same name. A built-in name, or a name that is empty or not a valid
  file name, returns `INVALID_ARGUMENTS`. A file that cannot be written
  returns `GENERAL_FAILURE`.

A new grade blends from the grade on screen, also in the middle of a blend,
so it never jumps. Blends ease in and out (smoothstep) and end exactly on
their target. The grade an API call sets stays until the next call, or
until `rtx.tonemap.gradePreset` changes (the menus, or a game's `rtx.conf`
picking a default); a change of that option blends over
`rtx.tonemap.gradeBlendSeconds`. The calls are safe from any thread and
take effect at the next frame. Through the bridge,
`SetColorGrade` is asynchronous and the others wait for the runtime's
answer.

---

## Object picking

### `pick_RequestObjectPicking`

```c
typedef void (*PFN_remixapi_pick_RequestObjectPickingUserCallback)(
    const uint32_t* objectPickingValues_values,
    uint32_t        objectPickingValues_count,
    void*           callbackUserData);

remixapi_ErrorCode pick_RequestObjectPicking(
    const remixapi_Rect2D*                              pixelRegion,
    PFN_remixapi_pick_RequestObjectPickingUserCallback  callback,
    void*                                               callbackUserData);
```

Asynchronous readback of the per-pixel `objectPickingValue` set on
instances via `remixapi_InstanceInfoObjectPickingEXT`. Pass an
output-resolution rect; the callback fires (from any thread) with the
unique IDs that drew into that rect this frame.

### `pick_HighlightObjects`

```c
remixapi_ErrorCode pick_HighlightObjects(
    const uint32_t* objectPickingValues_values,
    uint32_t        objectPickingValues_count,
    uint8_t colorR, uint8_t colorG, uint8_t colorB);
```

Tints the listed picking IDs with the given RGB color in the next
frame's composite. Useful for editor-style hover highlights.

### Object picking values

- The value an instance gets from `remixapi_InstanceInfoObjectPickingEXT` is
  kept on every part (submesh) of its mesh. Picking any part returns that value,
  and `pick_HighlightObjects` with it highlights the whole mesh.
- Several instances, or parts, can share one value. Clicking one of them in
  the Remix menu selects the texture of the first one drawn with that value,
  and selecting any of their textures in the menu highlights all of them.
- An API instance the host gave no value (or 0) gets a value made by the
  runtime, with the high bit set (`0x80000000 | id`), so it can still be picked
  in the Remix menu. Each part of such a mesh gets its own made-up value. The
  made-up values change when the runtime recreates the instance, so a host
  should not store them. Hosts that assign their own values should keep the
  high bit clear so that theirs never collide with made-up ones.
- In editor mode (`remixapi_StartupInfo` with `editorModeEnabled`) the runtime
  makes up no values: an instance without one reads back as 0.

---

## Memory

### `GetVramStats`

```c
remixapi_ErrorCode GetVramStats(remixapi_VramStats* out_stats);
```

Snapshot of VRAM usage broken out by category (textures, BVH,
opacity micromaps, render targets, …) plus the driver-reported total
allocation from `VK_EXT_memory_budget`. Includes
`forkTextureCacheCount`, the size of the fork-side
`RtxTextureManager`'s sparse cache — useful for diagnosing whether
texture cache growth is in plugin uploads or fork-side streaming.

Through the bridge the call waits for the server, and the numbers are those of
the server's process. Do not call it every frame.

### `remixapi_GetMemoryReport` (named export, 1.20)

```c
remixapi_ErrorCode remixapi_GetMemoryReport(remixapi_MemoryReport* out_report);
```

Says what fills the memory. For each kind of content (`contents`, indexed with
`REMIXAPI_MEMORY_CONTENT_*`) it has the video memory, the part that nothing in
the scene uses now, what lies in system memory because video memory was full,
and how many allocations were left out for lack of room. The menu shows the same
figures under "VRAM Budget" > "Memory Report", and `remix-dxvk.log` has them in
its `[Memory] Report` lines: two minutes after the start, every ten minutes, and
when video memory runs short.

The other fields help to find a leak in a host. A count that rises for as long as
the game runs names what is never released:

| Field | What it counts | What frees it |
| :-- | :-- | :-- |
| `unusedMeshes`, `unusedMaterials`, `unusedTextures` | Objects made through this API that nothing in the scene has used for 5 minutes. A loading screen hardly counts as time. | `DestroyMesh`, `DestroyMaterial`, `DestroyTexture` |
| `releasedTextures` | Textures that the game released and that still take memory. The next two rows are part of it. | |
| `releasedTexturesInMaterials` | Those that an API material still names. The runtime keeps them, because it could not get them back. | `DestroyMaterial`, or `remixapi_UpdateMaterial` with other textures |
| `releasedTexturesForTagging` | Those that `rtx.keepTexturesForTagging` keeps. | Turning that option off |
| `releasedImportTextures` | D3D11 textures that the game released and that only a token of `remixapi_PrepareD3D11Texture` keeps. | `remixapi_ReleaseD3D11Texture` |
| `unusedGeometry` | Scene geometry without an object in the scene, with its acceleration structures. | The runtime, after `rtx.numFramesToKeepBLAS` frames. While `rtx.memory.keepOutOfView` is on, when memory runs short or when you destroy the mesh |

An unused object is not always a leak: a host that keeps meshes for a quick
return has some all the time. `unusedTextures` knows only textures that a surface
in the scene uses through its material, so a texture that is used for particles
alone counts as unused. When one of these counts rises for five minutes in a row,
the log says so, with the call that is missing, and again once the count has doubled.

Set `structSize` before the call. Any thread may call it, about once a second at
most. The figures about use are a few seconds old, and 0 with `frame` 0 until the
first look through the caches is complete. The 32-bit bridge forwards the call
and waits for the server's answer. The system memory figures are then those of
the server's process.

```c
remixapi_MemoryReport report = { sizeof(report) };
if (pfnGetMemoryReport(&report) == REMIXAPI_ERROR_CODE_SUCCESS && report.frame != 0) {
  printf("%u meshes are not in use\n", report.unusedMeshes.count);
}
```

`remixapi_GetMemoryPressure` answers another question, whether the host should
release something now. See
[`RemixApi-Migration.md`](RemixApi-Migration.md#45-textures-materials-and-vram).

### `RequestVramCompaction`

```c
remixapi_ErrorCode RequestVramCompaction(void);
```

Asks the renderer to release retained empty `VkDeviceMemory` chunks
back to the driver on the next render-thread tick. Fire at bulk
turnover events (cell transitions, fast-travel) — not every frame; the
call blocks on the next frame's `vkFreeMemory` sweep.

### `RequestTextureVramFree`

```c
remixapi_ErrorCode RequestTextureVramFree(void);
```

Forces the texture manager to demote / clear textures not currently
needed. Catches orphan cache entries whose owners died without a
matching `DestroyTexture` / `DestroyMaterial`. Same firing cadence
guidance as compaction. While `rtx.memory.keepOutOfView` is on, replacement
textures that nothing uses keep their memory until it runs short.

---

## Convention namespaces

The two string-keyed channels above (`SetConfigVariable` and
`SetGameValue` / `GetGameValue`) host **fork-side conventions** that
expose entire subsystems without needing new typed API surface. Each
convention namespace gets its own reference page so it can grow
independently of the typed C API.

| Namespace | Channel | Reference |
| :-- | :-- | :-- |
| `rtx.atmosphere.*`, `rtx.weather.*` | `SetConfigVariable` | [`RemixSkyAPI.md`](RemixSkyAPI.md) |
| `__sky.lightningStrike`, `__sky.lightningFromGame` | `SetGameValue` | [`RemixSkyAPI.md`](RemixSkyAPI.md#lightning-from-the-game-__sky) |
| `__sky.settings`, `__sky.exposureBias`, `__sky.nightCompensation` | `SetGameValue` | [`RemixSkyAPI.md`](RemixSkyAPI.md#live-sky-settings-from-the-game-__skysettings) |
| `__sky.interior`, `__sky.sealed` | `SetGameValue` | [`RemixSkyAPI.md`](RemixSkyAPI.md#interiors-__skyinterior-__skysealed) |
| `__precip.scale`, `__precip.wind`, `__precip.timeScale`, `__precip.amount` | `SetGameValue` (read while `rtx.rasterParticles.enable` is on) | [`RemixPrecipAPI.md`](../documentation/RemixPrecipAPI.md) |
| `__mcrtx.world_origin.x/y/z` | `SetGameValue` (read while `rtx.worldOrigin.enable` is on) | [`RemixApi-Migration.md`](RemixApi-Migration.md#49-game-values) |
| `__grade.saturation`, `__grade.contrast`, `__grade.brightness`, `__grade.tint` | `SetGameValue` (read while `rtx.tonemap.gameGrade` is on) | [`RemixGradeAPI.md`](../documentation/RemixGradeAPI.md) |
| `__world.id` | `SetGameValue` (read while `rtx.zones.enable` is on) | [`RemixWorldAPI.md`](../documentation/RemixWorldAPI.md) |
| `logic.*` | `SetGameValue`, and the Game Value Write components of Remix Logic graphs | [`RemixLogic.md`](../documentation/RemixLogic.md#game-values) |
| any key a RemixFx effect binds with `param.<id>.gameValue` | `SetGameValue` (read while that effect runs) | [`RemixFx.md`](RemixFx.md#binding-a-parameter-to-a-game-value) |

When a new fork-side subsystem starts publishing a `__<ns>.*`
GameStateStore convention or a `rtx.<ns>.*` ConfigVariable namespace
intended as a plugin-tuning surface, add it to this table and create a
matching `Remix<Ns>API.md` spoke page. See [`AGENTS.md`](../AGENTS.md) for
the doc-update discipline.

---

## Versioning

The runtime exports `REMIXAPI_VERSION_MAJOR`, `REMIXAPI_VERSION_MINOR`,
`REMIXAPI_VERSION_PATCH` macros in the header. Pass
`REMIXAPI_VERSION_MAKE(major, minor, patch)` to
`remixapi_InitializeLibrary` and check the return for
`REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION`.

The API version is 1.20.0. 1.6, 1.7, 1.8, 1.10 to 1.16 and 1.18 to 1.20 append no slot to `remixapi_Interface`; 1.9
appends `SetDistortionVolumes` and 1.17 appends `DrawParticleBatch`. The sType `0x4E561005` is
reserved for layered materials, which are deferred to a later version; `QueryStructSupport`
reports revision 0 for it. See "Version numbers shared with the Fallout 4 line" below for 1.14 to 1.16
and the sTypes `0x4E56100B` and `0x4E56100C`. The runtime accepts a caller with the same major
and a minor no higher than its own, and writes only the part of
`remixapi_Interface` that the caller's version knows. It also accepts a 0.1000.x caller (the
header of `rebased-9-19` and rc1), whose interface table and structs are the
same as 1.0's, and rejects every other 0.x caller (NVIDIA dxvk-remix and other
forks). The patch is not compared. The bridge client applies the same rule.
Initialization writes only the part of `remixapi_Interface` that the caller's
version knows, so a function pointer appended in a later minor version never
writes past an older caller's table. See
[`RemixApi-Migration.md`](RemixApi-Migration.md#2-version-and-compatibility).

`remixapi_StructType` values are append-only — never reorder. Adding
new EXT structs is a minor-version event; changing the layout of an
existing struct is a major-version event.

### Version numbers shared with the Fallout 4 line

The Fallout 4 alpha runtime is built from its own branch of this runtime, and
one Fallout 4 plugin binary runs on both. Version numbers, sTypes, struct
layouts, revisions and slots mean the same thing on both lines:

- 1.14 has no struct here. On the Fallout 4 line it is OpenPBR revision 5
  (thin-film IOR, metal tint), which this line's
  `remixapi_MaterialInfoOpenPbrEXT` already holds.
- 1.15 is instance wind (`remixapi_InstanceInfoWindEXT`, `0x4E56100B`,
  revisions 1 and 2) on both lines.
- 1.16 is the Fallout 4 line's translucent animated normals
  (`remixapi_MaterialInfoTranslucentAnimatedNormalEXT`, `0x4E56100C`). Dev
  does not have the struct yet: `QueryStructSupport` reports revision 0 for
  it, and `0x4E56100C` is reserved, never given to another struct.
- 1.14 to 1.16 append no interface slot, so a 1.14 to 1.16 caller gets the
  1.9 table.
- 1.17 is the same on both lines: `DrawParticleBatch` in the slot after
  `SetDistortionVolumes`, `remixapi_ParticleBatchInfo` (`0x4E560020`) and
  `remixapi_InstanceInfoRayVisibilityEXT` (`0x4E56100D`), with the same
  layouts and revisions.
- 1.18 and `0x4E56100E` are reserved for mesh levels of detail, which dev does
  not have yet.
- 1.19 is the bounce light factor of a light (`remixapi_LightInfoIndirectEXT`,
  `0x4E56100F`). 1.18 and 1.19 append no interface slot.
- 1.20 is the memory report, a named export (`remixapi_GetMemoryReport`) with a
  struct of its own that has no sType. It appends no interface slot.
- The hex tiling bit and the D3D9 texture import flags that dev added as 1.13
  are flags, not slots; the Fallout 4 line's 1.13 was OpenPBR revision 4.
  Hosts detect each feature with `QueryStructSupport`, not by the version
  number.

For the dated change log, see
[`RemixApiChangelog.md`](../documentation/RemixApiChangelog.md).

---

## See also

- [`RemixApi-Plugin-Guide.md`](../documentation/RemixApi-Plugin-Guide.md) — writing a plugin step by step, from loading the runtime to a first frame.
- [`RemixApi-Migration.md`](RemixApi-Migration.md) — moving an integration from `rebased-9-19` to this API.
- [`RemixApi-Performance.md`](RemixApi-Performance.md) — getting the best CPU and GPU performance from an integration.
- [`LargeWorldPrecision.md`](LargeWorldPrecision.md) — jitter far from the world origin, and rendering around a moving origin.
- [`RemixSDK.md`](../documentation/RemixSDK.md) — SDK setup, mental model, minimal C example.
- [`RemixApiChangelog.md`](../documentation/RemixApiChangelog.md) — dated API change log.
- [`RemixConfig.md`](../documentation/RemixConfig.md) — `RtxOptions` config-layer architecture.
- [`RtxOptions.md`](../RtxOptions.md) — auto-generated complete `rtx.*` reference.
- [`RemixSkyAPI.md`](RemixSkyAPI.md) — Sky / atmosphere plugin surface (sun, stars, moons, clouds) plus weather preset blender.
