# Remix API v-next: describe, don't convert

Design doc, 2026-11-05, ABI section revised 2026-11-07. Status: API 1.1 to 1.7 are implemented on this line. 1.7 holds the engine palette lookups and named made albedos (7.7) only; Phase 5b (layered materials) is deferred to a later version, and its sType 0x4E561005 is reserved for it (7.6). The version history is in `documentation/RemixApiChangelog.md` and the reference in `docs/RemixApi.md`. Error codes renumbered 2026-12-07 (section 3.3, R6).

Sources read (read only): `dxvk-remix` `dev` @ `d5fa4e2a5` (`public/include/remix/remix_c.h`, `src/dxvk/rtx_render/rtx_remix_api.cpp`, `rtx_frontend_interface.h`, `rtx_scene_interface.h`, `rtx_scene_types.h`, `rtx_remix_pnext.h`, `shaders/rtx/pass/interleave_geometry.h`, `src/frontends/api/api_d3d11_host.cpp`, `bridge/src/client/remix_api.cpp`, `docs/RemixApi-Migration.md`, `docs/frontend-conformance.md`); another runtime line's bridge `remixapi_ImportD3D9Texture`; and two kinds of plugin: an open-world plugin on the D3D11 host path and a D3D9 wrapper plugin behind the bridge.

---

## 1. Summary

Plugins today reshape engine data to fit the API: they decode vertices into a fixed 64-byte vertex, widen indices, transpose matrices, hash content to get identity, decode BC textures to RGBA to bake tints, and mirror the scene to drive the retained calls. The runtime then undoes much of this. The backend does not need any of it: `RasterGeometry` already takes any buffer slice with an offset, stride and `VkFormat`, 16-bit indices and shared buffers. The fixed layout exists only in the API layer.

v-next adds a second way in. The plugin hands over its own buffers, a description of their layout, a stable engine identity, its conventions (declared once) and its material parameters. The runtime converts on the GPU or on its own threads.

Four parts, in priority order:

1. **Meshes from the engine's buffers** plus a layout description, update ranges, native skinning data and conventions declared once.
2. **Engine handles instead of hashes**, with a defined lifetime and a defined path to replacement assets.
3. **Bridge fixes**: light updates, discovery, reporting of dropped structs, and buffer references instead of byte streams.
4. **Material descriptions**: texture slot mapping, tints, palettes, alpha sources, layers, compressed textures kept as is.

Everything is additive. No existing call changes behavior. New entry points are slots appended to `remixapi_Interface` in new 1.x minor versions, which the runtime only hands to callers that pass that version (section 3).

Expected effect on such plugins, once they drop support for older runtimes: the conversion code goes away (vertex and index re-packing, skinning replays, hash bookkeeping), and with it game-thread CPU time, streaming hitches tied to conversion, and the VRAM of converted copies.

---

## 2. Principles

- **Describe, don't convert.** The plugin says what its data is. It does not change it.
- **Conversion runs where it is cheap.** Per-vertex work runs on the GPU (compute, once per create or update). Per-object work runs on a runtime worker or the CS thread. Nothing new runs on the game thread.
- **Reference, don't copy.** Data already on the device (D3D11 buffers in a D3D11 host, D3D9 buffers behind the bridge) is referenced by handle. Only CPU-born data is copied, once.
- **Identity is the engine's.** The plugin names objects with ids the engine already has. Content hashing is a fallback, never the identity.
- **New behavior lives on new calls.** Old calls keep their exact behavior, including quirks, for every client.
- **Ignorable or rejected, never silently wrong.** An extension struct that an older runtime may ignore must leave a sane fallback. When ignoring would be wrong, the feature is a new function, which an older runtime does not have.

---

## 3. ABI and versioning rules

### 3.1 What exists today

- `remixapi_InitializeLibrary` accepts a caller whose major equals the runtime's and whose minor is at most the runtime's, whatever its patch (plus the 0.1000.x special case). The runtime is 1.0.0.
- Runtimes built before the port of upstream `4ea991be3` fill a 328-byte `remixapi_Interface` and write all of it with `*out_result = interf;`, whatever the caller's version.
- With that port, the runtime and the bridge client write only the prefix that the caller's version knows (`remixapi_version::clientInterfaceSize`). A caller newer than the runtime gets the runtime's whole table.
- Newer features are already optional named exports (`remixapi_ImportD3D11TextureEx`, `remixapi_GetMemoryPressure`, ...), probed with `GetProcAddress`. Some have a `Get...Version()` export.
- Fork sTypes and error codes live from `0x4E560000` on (sTypes `0x4E560001`–`0x4E56000D` and error codes `0x4E560001`–`0x4E560002` are used).
- The runtime's pNext walker skips unknown sTypes silently. The bridge client logs "Unknown sType. Skipping." and drops them.

### 3.2 Where new functions go

Two routes were weighed for the v-next entry points.

- **A separate extension table** behind a named export (`remixapi_GetVNextInterface`), sized by the caller. It was the only safe route while the runtime wrote the whole main table: a grown table would have overrun every older client.
- **Slots appended to `remixapi_Interface`** in a new 1.x minor version. With the version-sized copy, the runtime never writes more than the caller's version knows.

v-next appends slots. Both directions are safe:

| Case | What happens |
|---|---|
| Old plugin (1.0) on a new runtime (1.1+) | The runtime writes the 328-byte 1.0 prefix. Nothing past the plugin's struct is touched. |
| New plugin (1.1) on a new runtime | The plugin passes 1.1 and gets the 1.1 table. |
| New plugin (1.1) on an old runtime (1.0, any build) | The runtime rejects 1.1 with `INCOMPATIBLE_VERSION` before it writes anything. The plugin retries with 1.0 and gets the 328-byte prefix. The new slots keep the zeros the loader put there. |
| Old plugin on an old runtime | Unchanged. |

The third row is the one that matters for shipped runtimes. They write 328 bytes unconditionally, which is safe for a larger struct, and they reject a newer minor without writing. A 1.0 caller is never handed v-next slots, even by a new runtime, so the version a plugin passes is its opt-in.

Appending wins over the extension table because:
- it is one mechanism, the one upstream uses and documents (RemixSDK.md, "Extensibility"), with one version number instead of a version plus a table revision;
- the bridge client fills the same table through the same `remixapi_InitializeLibrary`, with no new export in `d3d9_lss.def`;
- the opt-in is the version the plugin passes, which every runtime already checks, instead of a call to a new export.

Bumping only the patch version, so that old runtimes accept a new plugin without a retry, was rejected. It would make a plugin load on a runtime that lacks the slots it was built for, with nothing but null slots to tell it so. It would also break the documented meaning of a minor bump.

### 3.3 Rules for v-next

**R1. New functions are appended slots.** Each phase appends its slots to the end of `remixapi_Interface` and bumps `REMIXAPI_VERSION_MINOR`, and `clientInterfaceSize` gets a branch for that version. Slots are never inserted, reordered, removed or reused. A slot the runtime does not implement, or that the current setup cannot serve (the bridge has no D3D11 import), is null. New functions are also exported by name, as every API function is.

**R2. Version.** Phase 0 takes the header to 1.1.0. A 1.1 runtime accepts 1.0 and 1.1 callers, as the current rule says. A 1.0 runtime rejects a 1.1 caller. The header adds `REMIXAPI_VERSION_BASELINE` (= 1.0.0) and a loader that tries the header's version first and a minimum version second:

```c
#define REMIXAPI_VERSION_BASELINE REMIXAPI_VERSION_MAKE(1, 0, 0)

// Like remixapi_lib_loadRemixDllAndInitialize, but when the runtime rejects the header's version with
// REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION, it initializes again with minVersion. The slots that the accepted
// version does not know stay null. out_version, when not null, receives the accepted version.
inline remixapi_ErrorCode REMIXAPI_CALL remixapi_lib_loadRemixDllAndInitializeMinVersion(
  const wchar_t*      remixD3D9DllPath,
  uint64_t            minVersion,
  remixapi_Interface* out_remixInterface,
  remixapi_HMODULE*   out_remixDll,
  uint64_t*           out_version);
```

The existing loader is unchanged: it still passes the header's version and fails on an older runtime.

**R3. Detection.** A plugin detects v-next in three steps:

1. Initialize with the header's version, falling back to `REMIXAPI_VERSION_BASELINE` (R2). An accepted baseline means an older runtime: use the old path.
2. Check that the slots it needs are non-null.
3. For each extension struct it wants to chain, call `QueryStructSupport` (3.4). This is also the answer through the bridge.

**R4. Old runtimes.** A v-next plugin on an old runtime gets null slots and keeps its old path. Consequence: plugin lines are only deleted once a plugin requires a v-next runtime. Until then the plugin carries both paths.

**R5. Old clients.** They pass an older version, never see the new slots and never chain the new sTypes. Every existing function keeps its behavior, including:
- `CreateMesh` of a live hash is still ignored (`liveMesh` repeat) unless `RefreshGeometryEXT` is chained;
- unknown sTypes on old calls are still skipped, by the runtime and by the bridge;
- the bridge's `UpdateLightDefinition` stub still returns failure for clients that did not opt in (6.2).

**R6. sType and error ranges.**
- `0x4E560100`–`0x4E560FFF`: v-next structs that the bridge serializes field by field (they hold pointers).
- `0x4E561000`–`0x4E561FFF`: v-next **flat** extension structs (3.5). The bridge may forward these even when it does not know them.
- Error codes from `0x4E560003` on, returned only by new functions, each added in the phase that first returns it. `0x4E560002` is `REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL` (`GetGameValue`), so `UNSUPPORTED_STRUCT` takes `0x4E560004`:

```c
REMIXAPI_ERROR_CODE_UNSUPPORTED_FORMAT  = 0x4E560003, // a vertex, index or texture format the runtime cannot decode
REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT  = 0x4E560004, // a chained struct is unknown and the call asked for a strict chain
REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT      = 0x4E560005, // a buffer, mesh or instance id that is not live
REMIXAPI_ERROR_CODE_LIVE_OBJECT         = 0x4E560006, // a create of an id that is live with the same generation
REMIXAPI_ERROR_CODE_WRONG_THREAD        = 0x4E560007, // planned: a D3D11-sourced call off the immediate-context thread
```

These are appended to `remixapi_ErrorCode`. Appending enum values is additive.

**R7. Strict chains.** Every new "info" struct has a `flags` field with `REMIXAPI_VNEXT_FLAG_STRICT_CHAIN`. With it, an unknown sType in the chain fails the call with `UNSUPPORTED_STRUCT`. Without it, unknown structs are skipped and counted (3.4). Old functions have no such flag and keep skipping.

**R8. Threads.** New calls may come from any thread, except calls that take D3D11 objects. Those run on the host's immediate-context thread, like `remixapi_PrepareD3D11Texture`, because the runtime records them into that context's command stream. That is what orders them against the game's own writes.

**R9. Bridge.** The 32-bit bridge client fills the same appended slots. New bridge commands are appended to the command enum. Their values are never reused. The client and server must come from one build, as today. Every v-next bridge command is asynchronous, with ids chosen by the client. Because client and server come from one build, the client answers the discovery queries itself, from the structs it forwards and the server runtime's table compiled into it, with no round trip. Old clients never send the new commands.

**R10. Recording.** `rtx.apiRecord` and `remix_replay` record every new call that changes the scene. A recording made with such calls needs a replay tool that knows them. Older recordings replay unchanged. The discovery queries change nothing and are not recorded.

### 3.4 Discovery and reporting

Phase 0 appends these two slots (1.1):

```c
// Functions whose info structs take a pNext chain. Values are stable and only appended.
#define REMIXAPI_FUNCTION_CREATE_MATERIAL         1u
#define REMIXAPI_FUNCTION_CREATE_MESH             2u  // CreateMesh and CreateMeshBatched
#define REMIXAPI_FUNCTION_SETUP_CAMERA            3u
#define REMIXAPI_FUNCTION_DRAW_INSTANCE           4u
#define REMIXAPI_FUNCTION_CREATE_LIGHT            5u  // CreateLight and CreateLightBatched
#define REMIXAPI_FUNCTION_CREATE_TEXTURE          6u
#define REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION 7u
#define REMIXAPI_FUNCTION_RETAINED_INSTANCE       8u  // CreateRetainedInstance(s) and UpdateRetainedInstance

// The revision of a struct type the runtime reads on the given function, or 0 when it would skip it.
// The function's own root struct (e.g. MATERIAL_INFO for CreateMaterial) reports 1.
// Through the bridge, the answer is the server runtime's, and 0 when the bridge would drop the struct or
// does not forward the function. An unknown function returns INVALID_ARGUMENTS.
// This replaces scanning the bridge DLL for log strings.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_QueryStructSupport)(
  uint32_t function, remixapi_StructType sType, uint32_t* out_revision);

// The structs skipped since the last call, on any of the functions above: one entry per (function, sType)
// with a count. Skipping itself is unchanged; this only reports it. Through the bridge, the entries are the
// client's own drops (droppedByBridge = 1), since the server runtime reads every struct the client forwards.
// Writes up to capacity entries and removes them from the log. With out_entries null, only reports how many
// entries are waiting. The log keeps up to 64 distinct pairs between calls.
typedef struct remixapi_IgnoredStruct {
  uint32_t            function;
  remixapi_StructType sType;
  uint32_t            count;
  uint32_t            droppedByBridge;  // 1 = the bridge client dropped it, 0 = the runtime skipped it
} remixapi_IgnoredStruct;
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_TakeIgnoredStructs)(
  remixapi_IgnoredStruct* out_entries, uint32_t capacity, uint32_t* out_count);
```

`QueryFormatSupport` came with Phase 1, with the decode cases it reports on. A slot whose every answer is "no" would invite plugins to cache that answer.

```c
// Whether CreateMeshFromBuffers decodes a format for a use.
#define REMIXAPI_FORMAT_USE_VERTEX_BASE 0x100u  // + remixapi_VertexSemantic; format is a VkFormat value
#define REMIXAPI_FORMAT_USE_INDEX       0x200u  // format is a VkIndexType value
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_QueryFormatSupport)(
  uint32_t use, uint32_t format, remixapi_Bool* out_supported);
```

`REMIXAPI_FORMAT_USE_TEXTURE` (0x300) came with Phase 5a (1.6): the `VkFormat` values that textures take as they are (7.5).

The slots each phase appends, in order (each phase is its own minor version):

| Phase | Slots |
|---|---|
| 0 | `QueryStructSupport`, `TakeIgnoredStructs` |
| 1 | `QueryFormatSupport`, `CreateBufferFromData`, `ImportD3D11Buffer`, `ReleaseBuffer`, `CreateMeshFromBuffers` |
| 2 | `CreateHostBuffer`, `BufferWritten`, `UpdateMeshFromBuffers` |
| 3 | `SetSceneConventions`, `DescribeInstances`, `UpdateInstances`, `DestroyInstances` |
| 4 | `ImportD3D9Buffer`, `ImportD3D9TextureVNext` (as built, 1.5; `UpdateLight` moved to a later minor, 4.11) |
| 5a | None. 1.6 adds structs, `REMIXAPI_INSTANCE_UPDATE_TINT` and a format use (7.5). |

### 3.5 Flat extension structs

A flat struct can cross the bridge without the bridge knowing it. Rules:
- It starts with `sType`, `pNext`, then `uint32_t bodySize` (bytes from `bodySize` to the end of the struct) and `uint32_t revision`.
- After that, only fixed-width fields: `uint32_t`, `int32_t`, `uint64_t`, `float`. No pointers, no `bool`, no enums (use `uint32_t`). A `uint64_t` sits at an 8-byte offset from `bodySize`. Padding is explicit.
- Object references are 64-bit ids, never pointers.

With those rules the body is byte-identical on x86 and x64 (MSVC aligns `uint64_t` to 8 in structs on both). Both builds `static_assert` the body size. The bridge client forwards an unknown sType in the flat range as `(sType, bodySize, body bytes)`, and the server rebuilds it with its own `pNext`. A newer runtime behind an older bridge build then gets new flat structs. That would have avoided the "SpecGlossEXT dropped" case.

---

## 4. Part 1: meshes from the engine's buffers

### 4.1 What the backend already has

- `RasterGeometry` holds position, normal, texcoord, color, index, blend weight and blend index `RasterBuffer`s, each a buffer slice with offset, stride and `VkFormat`. It takes 16-bit indices and shared buffers.
- `SceneInterface::createMesh(RasterGeometry&, const DxvkBuffer* adopt, const RasterGeometry* previous)` copies each referenced range once into a runtime-owned buffer, or keeps referencing an adopted buffer. `previous`, the object's last mesh with adopted positions, hands its index buffer on while the topology stays the same.
- `interleave_geometry` (compute) already decodes `R16G16_SFLOAT`, `R8G8B8A8_UNORM`, `A2B10G10R10_SNORM_PACK32` and the 32-bit float formats into the canonical layout.
- `generateTriangleList` (compute) turns strips and fans into lists.
- `gpu_skinning` skins on the GPU from float weights and byte indices.
- The D3D11 host path already resolves `ID3D11Texture2D` objects of the registered device to `DxvkImage`s, recorded in order on the host's immediate context (`api_d3d11_host.cpp`).

So the missing pieces are the API surface, a buffer import, a few decode cases in the interleave pass, and lifetime and hazard rules.

### 4.2 Buffers

```c
// Caller-chosen buffer id, nonzero, unique among the caller's live buffers. Choosing it on the caller side means no
// round trip, which matters through the bridge. An engine pointer or resource id is a good choice.
typedef uint64_t remixapi_BufferId;

typedef struct remixapi_BufferRange {
  remixapi_BufferId buffer;
  uint64_t          offset;   // bytes
  uint64_t          size;     // bytes; 0 = to the end of the buffer
} remixapi_BufferRange;

// The host promises no further writes. The runtime may reference the buffer instead of copying it.
#define REMIXAPI_BUFFER_FLAG_IMMUTABLE    0x1u
// Phase 2: the host rewrites the buffer (a DYNAMIC D3D11 buffer). Meshes that reference it copy at create, and
// read it again on UpdateMeshFromBuffers or, with REMIXAPI_MESH_FLAG_DEFORMING, once per frame that draws them.
#define REMIXAPI_BUFFER_FLAG_HOST_WRITES  0x2u

// Phase 1: copies size bytes of host memory into a runtime buffer once. The host may free data on return.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateBufferFromData)(
  const void* data, uint64_t size, remixapi_BufferId id, uint32_t flags);

// An ID3D11Buffer of the registered D3D11 device (remixapi_RegisterD3D11Device). Immediate-context thread only.
// IMMUTABLE and DEFAULT buffers are accepted; DYNAMIC buffers only with HOST_WRITES (Phase 2). The runtime keeps the
// buffer's memory alive until ReleaseBuffer. Meshes keep their own copies.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ImportD3D11Buffer)(
  void* d3d11Buffer, remixapi_BufferId id, uint32_t flags);

// An IDirect3DVertexBuffer9 or IDirect3DIndexBuffer9 of the Remix D3D9 device. Through the bridge, the host passes
// the bridge's own object; only its id crosses the process boundary, never the bytes.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ImportD3D9Buffer)(
  void* d3d9Buffer, remixapi_BufferId id, uint32_t flags);

// A buffer the host fills from the CPU. out_mapped stays valid until ReleaseBuffer. Writes become visible to the
// runtime only through BufferWritten. Through the bridge (Phase 4) the memory is a block of the bridge's shared heap,
// so the host writes straight into memory the server reads.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateHostBuffer)(
  uint64_t size, remixapi_BufferId id, uint32_t flags, void** out_mapped);

// The host changed [offset, offset + size) of a host buffer. The runtime copies the range on the calling thread.
// Ordered with the calls around it. D3D11 buffers do not take it (4.9).
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_BufferWritten)(
  remixapi_BufferId id, uint64_t offset, uint64_t size);

// The id becomes free. Meshes made from the buffer keep what they need.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_ReleaseBuffer)(remixapi_BufferId id);
```

What the runtime does:
- **D3D11 import:** checks that the buffer belongs to the registered device and resolves it to its `DxvkBuffer`. Ranges are read when `CreateMeshFromBuffers` copies them, at that call's point in the immediate context's command stream, so a later `UpdateSubresource` does not change a mesh made before it. The copy is required: DXVK creates D3D11 vertex and index buffers without storage-buffer usage, so the decode pass cannot bind them.
- **Data copy (`CreateBufferFromData`):** a host-visible runtime buffer, filled once on the calling thread. It is the only source a host without a D3D11 device has in Phase 1 (the Startup path, the API's own D3D9 device, test hosts). `CreateHostBuffer` (Phase 2) adds memory the host keeps writing.
- **D3D9 import:** resolves the D3D9 buffer to its `DxvkBuffer`. MANAGED and SYSTEMMEM buffers flush their dirty ranges to the GPU first, as the D3D9 frontend does at draw time.
- **Host buffer:** plain host memory for the host to write, and a device-local `DxvkBuffer` that meshes read. `BufferWritten` copies the range into a staging buffer on the calling thread and records the copy into the device buffer in command-stream order, so the GPU never reads memory the host may be writing (4.9). Through the bridge, the server copies the written ranges from shared memory into a `DxvkBuffer` on a worker. Importing the shared block with `VK_EXT_external_memory_host` would remove that copy; it is an option to measure, not part of the first step.

### 4.3 Layout and mesh creation

```c
typedef enum remixapi_VertexSemantic {
  REMIXAPI_VERTEX_SEMANTIC_POSITION      = 0,
  REMIXAPI_VERTEX_SEMANTIC_NORMAL        = 1,
  REMIXAPI_VERTEX_SEMANTIC_TANGENT       = 2,
  REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0     = 3,
  REMIXAPI_VERTEX_SEMANTIC_COLOR0        = 4,
  REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS = 5,
  REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES = 6,
  REMIXAPI_VERTEX_SEMANTIC_TEXCOORD1     = 7,
  REMIXAPI_VERTEX_SEMANTIC_LAYER_WEIGHTS = 8,  // per-vertex material layer weights (7.4)
} remixapi_VertexSemantic;

// Non-affine decode steps, applied before scale and bias.
#define REMIXAPI_VERTEX_DECODE_SWIZZLE_BGRA        0x1u  // read .bgra as .rgba (Phase 1)
#define REMIXAPI_VERTEX_DECODE_IMPLIED_LAST_WEIGHT 0x2u  // weights: one more weight = 1 - sum(others) (Phase 2, built)
// 0x4u is unused: the canonical layout keeps three components of positions and normals, so a 4th is always dropped.
#define REMIXAPI_VERTEX_DECODE_OCTAHEDRAL          0x8u  // normals: 2-component octahedral (later)

typedef struct remixapi_VertexAttribute {
  uint32_t semantic;   // remixapi_VertexSemantic
  uint32_t stream;     // index into remixapi_MeshDescInfo::streams_values
  uint32_t offset;     // bytes from the start of the vertex in that stream, a multiple of 4
  uint32_t format;     // VkFormat value, e.g. 97 = R16G16B16A16_SFLOAT, 37 = R8G8B8A8_UNORM
  uint32_t decode;     // REMIXAPI_VERTEX_DECODE_*
  uint32_t _reserved;
  float    scale[4];   // value = decoded * scale + bias. An all-zero scale means 1.
  float    bias[4];    // e.g. a UNORM normal: scale 2, bias -1
} remixapi_VertexAttribute;

typedef struct remixapi_VertexStream {
  remixapi_BufferRange range;
  uint32_t             stride;  // bytes, a nonzero multiple of 4
  uint32_t             _reserved;
} remixapi_VertexStream;

typedef struct remixapi_IndexDesc {
  remixapi_BufferRange range;     // buffer 0 = no index buffer (non-indexed)
  uint32_t             indexType; // VkIndexType: 0 = UINT16, 1 = UINT32
  uint32_t             topology;  // VkPrimitiveTopology: TRIANGLE_LIST in Phase 1
} remixapi_IndexDesc;

// One surface: an index range of the shared buffers with its own material.
typedef struct remixapi_SubmeshDesc {
  uint32_t firstIndex;
  uint32_t indexCount;
  int32_t  baseVertex;    // added to every index, as in DrawIndexed. Phase 1: 0 <= baseVertex <= firstVertex
  uint32_t firstVertex;   // the vertex range the indices use (after baseVertex), for bounds checks and BLAS input
  uint32_t vertexCount;
  uint32_t flags;         // REMIXAPI_SUBMESH_FLAG_*
  uint64_t material;      // a remixapi_MaterialHandle value, 0 = none
  remixapi_Float3D boundsMin;  // object space; required unless REMIXAPI_MESH_FLAG_RUNTIME_BOUNDS
  remixapi_Float3D boundsMax;
} remixapi_SubmeshDesc;

#define REMIXAPI_MESH_FLAG_DEFORMING       0x1u   // Phase 2: re-read the vertex ranges once per frame that draws the mesh
#define REMIXAPI_MESH_FLAG_FRONT_FACE_CCW  0x2u   // counter-clockwise triangles face the front, clockwise otherwise
#define REMIXAPI_MESH_FLAG_RUNTIME_BOUNDS  0x4u   // later: the runtime computes bounds; they arrive a frame or two late
#define REMIXAPI_MESH_FLAG_UPDATABLE       0x8u   // Phase 2: UpdateMeshFromBuffers may re-read the mesh (4.9)
#define REMIXAPI_VNEXT_FLAG_STRICT_CHAIN   0x80000000u

typedef struct remixapi_MeshDescInfo {
  remixapi_StructType             sType;     // REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO (0x4E560101)
  void*                           pNext;     // remixapi_AssetKeyEXT, remixapi_ObjectIdentityEXT
  uint32_t                        flags;     // REMIXAPI_MESH_FLAG_*, REMIXAPI_VNEXT_FLAG_STRICT_CHAIN
  uint32_t                        _reserved;
  uint64_t                        hash;      // the handle value, as remixapi_MeshInfo::hash
  const remixapi_VertexStream*    streams_values;
  uint32_t                        streams_count;
  const remixapi_VertexAttribute* attributes_values;
  uint32_t                        attributes_count;
  remixapi_IndexDesc              indices;
  const remixapi_SubmeshDesc*     submeshes_values;
  uint32_t                        submeshes_count;
} remixapi_MeshDescInfo;

// Makes a mesh from buffer ranges and a layout. The handle works everywhere a remixapi_MeshHandle does today:
// DrawInstance, the retained calls, InstanceInfoMaterialOverrideEXT, DestroyMesh.
// Unlike CreateMesh, a create of a live hash fails with LIVE_OBJECT instead of being ignored.
// D3D11-sourced: immediate-context thread only.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_CreateMeshFromBuffers)(
  const remixapi_MeshDescInfo* info, remixapi_MeshHandle* out_handle);
```

The key choice: the new call returns an ordinary `remixapi_MeshHandle`. A plugin can switch mesh creation over first and keep its instance code. That is what makes Phase 1 small.

What the runtime does, and where:

| Step | Where |
|---|---|
| Check ranges: `offset + stride * (vertexCount - 1) + attrOffset + attrReadSize <= range size`, index ranges likewise | caller thread, CPU, per submesh (cheap) |
| Allocate every runtime buffer (copies, decoded vertices, triangle lists), so a failed allocation is a return code | caller thread |
| Copy the part of each referenced range that the submeshes read into a runtime buffer | GPU copy, recorded in order |
| Decode attributes into the canonical layout (positions float3, normals, texcoord float2, color BGRA8), one buffer per submesh | GPU, `interleave_geometry` exact decode, once per create |
| Rebase each submesh's indices to its first vertex; 16-bit kept when the submesh has fewer than 65536 vertices | GPU (`generateTriangleList` on a list, with `minVertex`) |
| Collapse triangles with an index outside the submesh's vertices | GPU, in the same pass |
| Geometry hashes for BLAS caching | the runtime's per-create hashes, as for `CreateMesh` |
| Bounds | from the submesh |
| BLAS build | as today. With `rtx.hostImport.deviceLocalStaticMeshes` the decoded buffers are used in place, with 32-bit indices |

New decode cases in `interleave_geometry` (Phase 1, an exact-decode branch next to the D3D9 one): `R16G16B16A16_SFLOAT` and `R16G16B16_SFLOAT`, `R16G16(B16A16)_UNORM/SNORM`, `R8G8B8A8_SNORM`, `A2B10G10R10_UNORM`, scale and bias per attribute, and the BGRA swizzle. The D3D9 decode keeps its own meaning of `R8G8B8A8_UNORM` (mapped to -1..1 for D3D9 normals), which is why the exact decode is a separate branch. Octahedral normals and `R8G8_SNORM` come later. The surface already keeps an octahedral normal path (`R32_UINT`), so octahedral input is a decode, not a new surface format.

Validation becomes new `[SceneInput]` reasons: `bufferRange` (reject), `unknownBuffer` (reject), `format` (reject). Each has a row in `docs/frontend-conformance.md`. A `gpuIndex` fix, counted from a GPU counter read back a frame late, is left for later: Phase 1 collapses such triangles without counting them.

### 4.4 Update ranges and deforming meshes

```c
typedef struct remixapi_MeshUpdateInfo {
  remixapi_StructType sType;        // REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO (0x4E560102)
  void*               pNext;
  uint32_t            flags;        // REMIXAPI_VNEXT_FLAG_STRICT_CHAIN
  uint32_t            submesh;      // ~0u = all
  uint32_t            firstVertex;  // in the numbering of remixapi_SubmeshDesc::firstVertex
  uint32_t            vertexCount;  // 0 = each selected submesh's whole range
} remixapi_MeshUpdateInfo;

// Re-reads a vertex range of an UPDATABLE mesh from the buffers it was made from. The topology stays, so the BLAS is
// refit, the instance keeps its history and motion vectors come from the previous positions. Replaces whole-mesh
// re-sends through RefreshGeometryEXT, which keeps working as it does.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_UpdateMeshFromBuffers)(
  remixapi_MeshHandle mesh, const remixapi_MeshUpdateInfo* info);
```

`REMIXAPI_MESH_FLAG_DEFORMING` re-reads the ranges once per frame that draws the mesh instead, for data the engine rewrites every frame. Both run as a GPU decode plus refit. Nothing crosses the bridge except the call.

As built (Phase 2): the command stream copies the range again from the mesh's sources into its copies, decodes the touched submeshes into new decoded buffers, and hands the result to `AssetReplacer::registerExternalMesh` as a geometry refresh (the RefreshGeometryEXT path). That path keeps every geometry hash but the position hash, so the draw finds its BLAS entry, `processGeometryInfo` takes `kUpdateBVH`, swaps the entry's history buffers and refits. The entry's previous positions are therefore the last frame's, and a second update in one frame keeps them (`refreshThisFrame`). A deforming mesh is read by the first `DrawInstance` that names it in a frame, and by `DrawRetainedInstances` (all deforming meshes, before the retained scene drains), deduplicated on the command stream by frame id. Its instances are described with `deforming`, so each owns its geometry and gets its own BLAS at once (the accel manager's promotion).

### 4.5 Skinning as the engine has it

Weights and indices are attributes in the layout: for example `R8G8B8A8_UNORM` weights, `R16G16B16_SFLOAT` weights with `IMPLIED_LAST_WEIGHT`, `R8G8B8A8_UINT` or `R16G16B16A16_UINT` indices. `bonesPerVertex` follows from the component count. The runtime decodes them on the GPU into the float weights and byte indices `gpu_skinning` reads. Indices of 256 or more become 0, as the `boneIndex` fix does, but are not counted (4.9).

Bones come in the engine's own layout:

```c
#define REMIXAPI_MATRIX_LAYOUT_TRANSFORM_3X4  0u  // remixapi_Transform: 3 rows of 4, column vectors
#define REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X3 1u  // D3D-style: 4 rows of 3, translation in the last row
#define REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X4 2u
#define REMIXAPI_MATRIX_LAYOUT_COLUMN_MAJOR_4X4 3u

// Chain on remixapi_InstanceInfo (DrawInstance, retained calls) or remixapi_InstanceDescInfo, instead of
// InstanceInfoBoneTransformsEXT. The runtime converts while it copies, on the calling thread (4.9).
typedef struct remixapi_InstanceInfoBonePaletteEXT {
  remixapi_StructType sType;       // REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT (0x4E560105)
  void*               pNext;
  const void*         data;        // boneCount matrices, stride bytes apart
  uint32_t            boneCount;
  uint32_t            stride;
  uint32_t            layout;      // REMIXAPI_MATRIX_LAYOUT_*
  uint32_t            firstBone;   // lowest bone index the vertices use
} remixapi_InstanceInfoBonePaletteEXT;
```

A later revision can add a `remixapi_BufferRange` source, so bones the engine keeps in a GPU constant buffer are read on the GPU. That needs the bone hash, which the CPU computes today, to come from the caller or to be dropped for such instances. It is listed as an open question, not part of the first phases.

### 4.6 Conventions declared once

As built (Phase 3, API 1.4):

```c
#define REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD  0x1u
#define REMIXAPI_SCENE_CONVENTIONS_FLAG_FRONT_FACE_CCW 0x2u
#define REMIXAPI_UV_ORIGIN_TOP_LEFT    0u  // D3D
#define REMIXAPI_UV_ORIGIN_BOTTOM_LEFT 1u  // OpenGL

typedef struct remixapi_SceneConventionsInfo {
  remixapi_StructType sType;          // REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO (0x4E560103)
  void*               pNext;
  uint32_t            flags;          // REMIXAPI_SCENE_CONVENTIONS_FLAG_*, REMIXAPI_VNEXT_FLAG_STRICT_CHAIN
  uint32_t            matrixLayout;   // REMIXAPI_MATRIX_LAYOUT_* of every transform a v-next instance call takes
  uint32_t            uvOrigin;       // REMIXAPI_UV_ORIGIN_*
  remixapi_Bool       zUp;            // CONVERT_WORLD only
  remixapi_Bool       leftHanded;     // CONVERT_WORLD only
  float               unitsPerMeter;  // CONVERT_WORLD only; 0 = the runtime's
} remixapi_SceneConventionsInfo;

// Once, before the first CreateMeshFromBuffers or DescribeInstances. A second call returns ALREADY_EXISTS.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_SetSceneConventions)(
  const remixapi_SceneConventionsInfo* info);
```

Every convention is scoped to content made through v-next calls:
- **Input conventions.** `matrixLayout` applies to `DescribeInstances`, `UpdateInstances` and `MATRIX` instance streams. `FRONT_FACE_CCW` sets the default front face, and `uvOrigin` the texture origin (`1 - v`, folded into the attribute's scale and bias), of meshes made by `CreateMeshFromBuffers` after the call. `DrawInstance`'s `remixapi_Transform` keeps its meaning.
- **World axes and units.** With `CONVERT_WORLD`, the runtime converts each v-next instance transform into its own world with one fixed matrix: each declared axis (right, up, forward, derived from `zUp` and `leftHanded` with the rule `SceneManager` applies to `rtx.zUp` and `rtx.leftHandedCoordinateSystem`) goes to the runtime's axis of the same meaning, scaled by `100 * rtx.sceneScale / unitsPerMeter`. The global options are never written. The matrix is fixed when the call runs.

Why the draft's global `setWorldAxes` was dropped: `rtx.zUp`, `rtx.leftHandedCoordinateSystem` and `rtx.sceneScale` do not transform anything. They tell the runtime how to read the space that all content shares (sky, volumetrics, the free camera, captures, anti-culling). Writing them from the API would change how old-path content, captures and mods made in the plugin's converted space are read. A plugin that converts today keeps that space as the runtime's world and declares its engine's world, so v-next content lands where its converted content did, and captures and mod placement do not move. A plugin that wants the runtime to read its engine space natively sets the options in `rtx.conf`, as today, and declares nothing.

What stays with the host: the camera and lights. `SetupCamera` is shared with old-path content, so converting it for v-next callers would move every old-path instance in the view. A host with `CONVERT_WORLD` still converts its camera and lights, one matrix each per frame, and no longer each instance. The conversion is a mirror when the handedness differs; the instance manager already flips the facing of mirrored transforms (`isMirrorTransform`), so no winding change is needed.

### 4.7 Instance data streams

As built (Phase 3, API 1.4):

```c
#define REMIXAPI_INSTANCE_STREAM_LAYOUT_MATRIX        0u  // a matrix in the declared matrixLayout at matrixOffset
#define REMIXAPI_INSTANCE_STREAM_LAYOUT_POS_ROT_SCALE 1u  // float3 position, float4 quaternion, float scale
#define REMIXAPI_INSTANCE_STREAM_NO_FIELD             0xFFFFFFFFu
#define REMIXAPI_INSTANCE_STREAM_MAX_COUNT            65536u

// Chain on remixapi_InstanceDescInfo only. Flat struct.
typedef struct remixapi_InstanceStreamEXT {
  remixapi_StructType  sType;        // REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT (0x4E561002)
  void*                pNext;
  uint32_t             bodySize;     // 64
  uint32_t             revision;     // 1
  remixapi_BufferRange range;
  uint32_t             stride;
  uint32_t             count;
  uint32_t             layout;
  uint32_t             matrixOffset;
  uint32_t             positionOffset;
  uint32_t             rotationOffset;
  uint32_t             scaleOffset;
  uint32_t             _reserved;
} remixapi_InstanceStreamEXT;
```

The runtime reads the elements on the calling thread, from a `CreateBufferFromData` buffer (host-visible) or from the memory of a `CreateHostBuffer` buffer, and turns them into the description's GPU instancing transforms (`SceneInstanceDesc::gpuInstancing`), relative to the instance as `InstanceInfoGpuInstancingEXT`'s are. `UpdateInstances` with `REMIXAPI_INSTANCE_UPDATE_STREAM` reads the same range again. D3D11 buffers return `UNSUPPORTED_FORMAT`.

The gain without GPU-built instances is small, and the shape is built over the existing path on purpose. The backend's instancing is a CPU list of transforms (`instancesToObject`), so a pure-GPU source would need a GPU-driven instance list (open question 10). What the plugin saves is the conversion into `remixapi_Transform` and an array of its own; the runtime's loop costs what the old path's copy cost. The struct is flat and names a buffer, so a later GPU source changes the runtime, not the plugin.

### 4.8 Where Phase 1 departs from the first draft

Each change was made when the code showed that the draft would not work as written.

- **`CreateBufferFromData` added.** The draft's only Phase 1 source was a D3D11 import, so a host without a D3D11 device (the Startup path, the API's own D3D9 device, the test apps) could not use `CreateMeshFromBuffers`, and nothing outside a D3D11 game could test it. A one-shot copy of host memory needs none of the write rules of `CreateHostBuffer`, which stays in Phase 2.
- **Ranges are read at mesh creation, not at import.** Phase 1 copies at create, and DXVK's D3D11 vertex and index buffers lack storage-buffer usage, so the decode cannot read them in place. The import only names the buffer.
- **`IGNORE_W` dropped.** The canonical layout keeps three components of positions and normals, so a 4th is always dropped and the flag would have no effect.
- **`FRONT_FACE_CW` became `FRONT_FACE_CCW`.** Without `SetSceneConventions` (Phase 3) there is no declared convention to override, and a buffer mesh must default to what `CreateMesh` does (clockwise) to render the same. Phase 3's convention can set the default, and the flag then flips it.
- **Triangle lists only, and `0 <= baseVertex <= firstVertex`.** D3D11 strips are cut with restart indices (`0xFFFF`, `0xFFFFFFFF`), which `generateTriangleList` does not handle. Indices are rebased by `firstVertex - baseVertex` on the GPU so that each submesh decodes only its own vertices, which needs that difference to be 0 or more.
- **Offsets and strides are multiples of 4.** `interleave_geometry` addresses 32-bit words.
- **Semantics the backend does not keep fail.** Tangents, a second texture coordinate set, skinning and layer weights have no place in the backend's geometry yet. A mesh that names them fails with `UNSUPPORTED_FORMAT` instead of rendering without them, so a skinned mesh is never shown in its bind pose by mistake. `QueryFormatSupport` answers 0 for them.
- **Colors take no scale or bias.** They are packed to 8 bits per channel.
- **Not recorded.** `rtx.apiRecord` does not record the buffer calls yet (risk 11). The runtime logs a warning once when they are used while recording.
- **No `position` fix.** `CreateMesh` replaces non-finite positions on the CPU. Buffer meshes are decoded on the GPU, so non-finite positions reach the BLAS as the host sent them.

### 4.9 Where Phase 2 departs from the first draft

- **`REMIXAPI_MESH_FLAG_UPDATABLE` added.** An updatable mesh must keep references to its sources (the D3D11 buffer's memory stays alive after `ReleaseBuffer`) and must not be aliased by its BLAS entry (`rtx.hostImport.deviceLocalStaticMeshes` keeps an aliased buffer as the previous positions, so rewriting it would erase the motion). Making every buffer mesh updatable would cost static meshes both, so the host says which meshes change. `DEFORMING` implies it.
- **`DEFORMING` reads once per frame, not at every draw.** A mesh drawn several times a frame (instances, shadows, reflections drawn by the engine) would be decoded and refit once per draw for the same data. The runtime reads it at the first `DrawInstance` that names it in a frame and at `DrawRetainedInstances`, which covers both ways a mesh is drawn.
- **`BufferWritten` copies on the calling thread.** A copy recorded on the command stream from the host's memory would run on the GPU frames later, after the host may have written the next frame's data. The runtime copies the range into a staging buffer during the call, so the host may write again on return, and the device buffer that meshes read changes in command-stream order. That makes host buffers correct without any rule about when the host may write; the cost is one CPU copy of the written range.
- **`BufferWritten` takes only host buffers.** D3D11 buffers are read in the immediate context's stream order, which already orders them against the host's writes, so there is nothing for the call to do. It returns `INVALID_ARGUMENTS` for them instead of a silent success.
- **New decoded buffers on each read.** Rewriting the decoded vertices in place would race with GPU skinning, which records into a context of its own and reads the decoded vertices as its bind pose. Each read gets new decoded buffers, as a `RefreshGeometryEXT` mesh does; the copies of the sources are rewritten in place, since only the main context reads them.
- **The palette converts on the calling thread.** `data` is valid only during the call, so the runtime copies it there anyway. It converts each bone during that copy, which costs what the copy costs.
- **At most 4 bones per vertex.** The skin decode writes three float weights and one word of byte indices per vertex, which with the implied last weight covers 4 bones. Engines that skin with more per vertex keep the CPU path for those meshes (`UNSUPPORTED_FORMAT`).
- **A skinned buffer mesh needs normals.** `gpu_skinning` writes skinned normals and reads the bind-pose normals, and has no path for a mesh without them.
- **No padding of missing bones.** For `CreateMesh` meshes the runtime knows the highest blend index from the CPU copy and pads a short pose with identity (`bonesMissing`). A buffer mesh's indices exist only on the GPU, so the palette must cover them. A bone the palette lacks adds nothing to the vertex, as in `gpu_skinning` for any bone past the sent count.
- **Indices of 256 or more are not counted.** They become 0 on the GPU, like `boneIndex`, but counting them would need a GPU counter read back a frame late, as for `gpuIndex` (4.8).
- **Not recorded.** `rtx.apiRecord` records the palette (it is chained on recorded instance calls), but not `CreateHostBuffer`, `BufferWritten` or `UpdateMeshFromBuffers` (risk 11).

### 4.10 Where Phase 3 departs from the first draft

Each change was made when the code showed that the draft would not work as written, or would be unsafe.

- **Conventions are scoped, and `setWorldAxes` is gone** (4.6). The draft wrote the global options, which change how old-path content, captures and mods are read. The world conversion is now a matrix on v-next instance transforms only, so nothing global changes, and open question 6 (which of `rtx.conf` and the call wins) no longer arises: `rtx.conf` describes the runtime's world, and the call describes the host's.
- **The camera and lights are not converted.** `SetupCamera` and the light calls are shared with old-path content. A host that converts its world keeps converting its camera and lights.
- **`frontFace` became a flag, and `REMIXAPI_MESH_FLAG_FRONT_FACE_CW` was added.** A zero-initialized `VkFrontFace` field would mean counter-clockwise, which is not what a zero-filled struct should declare. With a declared counter-clockwise default, a mesh needs a way to say clockwise, so the mesh flags became absolute (`CCW` or `CW`, never both) instead of the flip that 4.8 foresaw.
- **`visible` became `REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN`.** A zero-filled description should describe a visible instance.
- **`remixapi_InstanceDescInfo` gained `textureTransform`.** A describe replaces the whole description, so a texture transform set by an update would be lost on the next describe unless the description can carry it. There is no texture transform extension struct.
- **A describe of a live id with the same identity re-describes; it does not fail with `LIVE_OBJECT`.** Failing it would make plugins track which ids they described, the bookkeeping v-next removes. The identity decides history instead: another engine object or generation starts a new instance (a new handle in the retained scene), and `INHERIT_HISTORY` keeps the handle, so the new description is a re-describe of the same entry and history continues the way it does for any re-describe. This uses the scene's own commands (create, describe, destroy) and needs no `inheritHistory` call between two built entries, which would have to wait a frame for the new entry to build.
- **Identity is on instances only.** Meshes already have a caller-chosen key (the hash, which `CreateMeshFromBuffers` refuses to reuse while live) and lights and materials wait for their phases. `ObjectIdentityEXT` on other roots is reported 0 by `QueryStructSupport`.
- **Updates in place map onto two paths.** Transform and visibility use the scene's in-place commands (`setTransform`, `setVisible`), as `UpdateRetainedInstances` does. Material, texture transform, categories and streams re-describe the entry from a description the API keeps per id. `RetainedScene::setTextureTransform` and `setResolvedMaterial` were not used: the first changes only direct-lane instances and the second takes a resolved material, which the API path resolves per submesh in the build. A re-describe reuses the entry's RT instances (`buildDirect` passes them back to `processSceneObject`), so history is the same as for an in-place change. The `[SceneRetained]` line counts instances made and rebuilt in place, so a test can compare history resets with a reference.
- **No tint.** The backend's albedo tint is a material property (`OpaqueAlbedoTintEXT`, `rtx.hostImport.enableMaterialAlbedoTint`), not a per-instance one. A per-instance tint would need a material per (material, tint) pair or a surface field, which belongs to the material phase (Phase 5). `REMIXAPI_INSTANCE_UPDATE_TINT` (0x10) is reserved and the `tint` field is not read, so the struct does not change when it lands.
- **`REMIXAPI_INSTANCE_UPDATE_STREAM` added.** A host that rewrites its placements each frame would otherwise send the whole description again.
- **Instance streams chain on `remixapi_InstanceDescInfo` only.** On `remixapi_InstanceInfo` an older runtime would skip the struct and draw one copy, which is not a sane fallback (principle 6). `DescribeInstances` is a new function, which an older runtime does not have.
- **The stream reads host memory directly for host buffers.** The draft's host buffers are seen only through `BufferWritten`, which copies into a device buffer the CPU cannot read. The placements are read during the call, so reading the host's memory then is what the host wrote, with no staging copy.
- **Asset names are a key only on `CreateMeshFromBuffers`** (5.3). Deriving a key on `CreateMesh` would add a lookup path to an old call.
- **Not recorded.** `rtx.apiRecord` does not record the four calls yet (risk 11). The runtime's warning names them.

### 4.11 Where Phase 4 departs from the first draft

- **`ImportD3D9TextureVNext` is written fresh.** The draft ports a game-port runtime line's `remixapi_ImportD3D9Texture`, which is not on this branch. The function is new and builds on what the runtime already has: the D3D9 texture's image and sample view (`D3D9CommonTexture`), its first-upload hash (`DxvkImage::getHash`, set by `SetupForRtx`), the managed upload (`PreLoadAll`), and the import that D3D11 textures use (`remix_api::importTexture`). Its signature is `(d3d9Texture, hash, encoding, flags, out_hash, out_handle)`.
- **`REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH` is the opt-in, and `hash` must then be 0.** A zero hash without the flag, or the flag with a nonzero hash, is rejected, so a forgotten hash never turns into the runtime's by accident.
- **`out_hash` added.** With the runtime's hash the host does not know the hash materials need to name the texture (`"0x..."`). On a 64-bit host the handle's value is the hash, but through the bridge the handle is the bridge's own id. Through the bridge, a call with the flag and a non-null `out_hash` waits for the server; every other call stays asynchronous (R9).
- **The texture is always copied.** The D3D11 import shares IMMUTABLE images and DEFAULT images copy-on-write through marks on the D3D11 texture object. D3D9 textures have no such marks, and a D3D9 texture can always be locked again, so the import takes the copy path.
- **D3D9 buffers keep a private reference on the D3D9 object.** MANAGED and SYSTEMMEM buffers need their `D3D9CommonBuffer` to upload pending writes, so holding the `DxvkBuffer` alone, as the D3D11 import does, is not enough. A private reference keeps the object alive after the host releases its last public one, which the bridge server does when the game destroys the buffer. The uploads run on the calling thread before each read is queued (create, update, and the per-frame read of a deforming mesh), never on the command stream, which must not release D3D9 objects.
- **Instance streams cannot read D3D9 buffers.** The runtime reads streams on the CPU, and a D3D9 buffer's memory is device-local or renamed on discard. They return `UNSUPPORTED_FORMAT`, as D3D11 buffers do.
- **`UpdateLight` and `LightInfoFixedFunctionEXT` move to a later minor.** Light updates through the bridge already work with `UpdateLightDefinition` (6.5), and the struct needs its own conversion path. Slots are only appended, so the move costs nothing.
- **Runtime-derived D3D9 geometry asset keys (5.3, step 3) are not built.** The runtime's geometry hash needs the vertex declaration and draw parameters that a D3D9 draw has and a buffer mesh does not, and computing it from the buffers would read device-local memory. Plugins on the D3D9 path pass their keys or names (steps 1 and 2), as D3D11 plugins do.
- **Not recorded.** `rtx.apiRecord` does not record the two calls yet (risk 11). The runtime's warning names `ImportD3D9Buffer`.

---

## 5. Part 2: engine handles instead of hashes

### 5.1 The problem

Today a mesh handle is the plugin's hash. A repeated create of a live hash is silently ignored. A destroy and a re-create can race when the plugin queues them. The runtime then assigns its own random geometry hashes. Plugins hash content to get identity, keep park/cancel queues, and re-implement the runtime's asset hash rules so mods match.

### 5.2 API

```c
// Chain on remixapi_MeshDescInfo, remixapi_InstanceDescInfo, remixapi_MaterialInfo or remixapi_LightInfo. Flat.
// engineObject is the engine's own stable id (an object pointer, a form id, a resource id). generation changes when
// the engine reuses that id for different content. Identity is (kind, engineObject, generation).
#define REMIXAPI_OBJECT_IDENTITY_FLAG_INHERIT_HISTORY 0x1u  // a new generation continues the old one's history

typedef struct remixapi_ObjectIdentityEXT {
  remixapi_StructType sType;        // REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT (0x4E561001)
  void*               pNext;
  uint32_t            bodySize;
  uint32_t            revision;     // 1
  uint64_t            engineObject;
  uint32_t            generation;
  uint32_t            flags;        // REMIXAPI_OBJECT_IDENTITY_FLAG_*
} remixapi_ObjectIdentityEXT;

// A retained instance keyed by a caller id.
typedef struct remixapi_InstanceDescInfo {
  remixapi_StructType            sType;     // REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO (0x4E560104)
  void*                          pNext;     // ObjectIdentityEXT, BonePaletteEXT, InstanceStreamEXT,
                                            // TextureTransformEXT, MaterialOverrideEXT, BlendEXT, ...
  uint64_t                       id;        // caller id, nonzero
  uint32_t                       flags;
  remixapi_InstanceCategoryFlags categoryFlags;
  remixapi_MeshHandle            mesh;
  float                          transform[16];  // in the declared matrixLayout (only the first 12 for 3x4 layouts)
  remixapi_Bool                  doubleSided;
  remixapi_Bool                  visible;
} remixapi_InstanceDescInfo;

// Create or replace. A describe of a live id replaces its description and keeps its visibility and history.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DescribeInstances)(
  const remixapi_InstanceDescInfo* infos, uint32_t count);

#define REMIXAPI_INSTANCE_UPDATE_TRANSFORM         0x01u
#define REMIXAPI_INSTANCE_UPDATE_VISIBILITY        0x02u
#define REMIXAPI_INSTANCE_UPDATE_MATERIAL          0x04u
#define REMIXAPI_INSTANCE_UPDATE_TEXTURE_TRANSFORM 0x08u
#define REMIXAPI_INSTANCE_UPDATE_TINT              0x10u
#define REMIXAPI_INSTANCE_UPDATE_CATEGORIES        0x20u

typedef struct remixapi_InstanceUpdate {
  uint64_t id;
  uint32_t flags;               // REMIXAPI_INSTANCE_UPDATE_*
  uint32_t visible;
  float    transform[16];       // declared matrixLayout
  uint64_t material;            // remixapi_MaterialHandle value; 0 = the mesh's own
  float    textureTransform[6]; // 2x3, applied to TEXCOORD0
  float    tint[4];             // multiplies albedo and opacity
  remixapi_InstanceCategoryFlags categoryFlags;
  uint32_t _reserved;
} remixapi_InstanceUpdate;

typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_UpdateInstances)(
  const remixapi_InstanceUpdate* updates, uint32_t count);
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_DestroyInstances)(
  const uint64_t* ids, uint32_t count);
```

As built (API 1.4), the structs differ from the draft as 4.10 lists: `remixapi_InstanceDescInfo` has `flags` with `REMIXAPI_INSTANCE_DESC_FLAG_HIDDEN` instead of `visible`, a `textureTransform`, and a `_reserved` word, and `remixapi_InstanceUpdate` reserves the tint flag (read from 1.6 on, 7.5) and adds `REMIXAPI_INSTANCE_UPDATE_STREAM`. The draft mapped them one to one onto the scene interface (`describeInstance`, `setTransform`, `setVisible`, `setResolvedMaterial`, `setTextureTransform`, `destroyInstance`, `inheritHistory`); the build uses the retained scene's command queue (create, describe, update, destroy) and re-describes for the changes the scene cannot apply in place (4.10). Instance ids live in their own table (id to internal handle), so they cannot collide with handles that `CreateRetainedInstance` hands out. The two kinds of retained instance coexist and are drawn by the same `DrawRetainedInstances` / frame command.

Lifetime rules:
- Calls are ordered. A destroy followed by a create of the same id is fine in any frame. There is nothing to park.
- A describe of a live id with the same identity, or without one, replaces the description and keeps history. With another engine object or generation it replaces the object, which starts without history; with `INHERIT_HISTORY` it keeps motion history (4.10).
- A destroy of an unknown id is counted (`unknownInstance`) and has no effect on the others. The call returns `UNKNOWN_OBJECT`.
- Every v-next call is non-throwing: errors are return codes. Plugins do not need structured exception wrappers around them.

### 5.3 Mapping to replacement assets

Identity and asset key are separate. Identity says "the same object as last frame". The asset key says "what a mod replaces". Lookup order for a v-next mesh:

1. `remixapi_AssetKeyEXT::key`, then its `aliases` (exists today; old keys stay matchable through aliases).
2. A key derived from `remixapi_AssetKeyEXT::assetName` with a documented, fixed rule (normalized lowercase path, XXH3-64). This lets mods name engine assets by path (for example a mesh file path) without the plugin hashing anything.
3. For D3D9-sourced meshes, the runtime's own geometry asset hash over the referenced D3D9 buffers, computed on a worker from the CPU copy the D3D9 device already holds. This is the same rule the D3D9 path uses, so captures and mods made against D3D9 keep matching.
4. Otherwise no replacement.

Step 3 is not possible for D3D11 IMMUTABLE buffers without a GPU readback. Plugins on D3D11 supply keys or names (steps 1–2).

As built (API 1.4), steps 1 and 2 are in place for `CreateMeshFromBuffers`: the name-derived key is appended after the aliases, so a hash key or alias always wins and mods made against hash-keyed content keep matching. The rule is `remixapi_asset_name::key` (`src/util/util_remix_api_asset_name.h`): ASCII lowercase, backslashes to slashes, runs of slashes collapsed, leading `./` and slashes and a trailing slash removed, XXH3-64 with seed 0, and 1 for a hash of 0. `CreateMesh` keeps using the name for logs and captures only. Engine object ids are not asset keys: identity says "the same object", and a mod replaces an asset, which many objects share. Step 3 was not built in Phase 4 (4.11).

---

## 6. Part 3: bridge fixes

### 6.1 Discovery and dropped structs

- The bridge client fills the discovery slots (`QueryStructSupport`, `TakeIgnoredStructs`, and `QueryFormatSupport` from Phase 1). Client and server come from one build, so the client answers from the structs it forwards and the server runtime's table, which is compiled into both.
- The client keeps counting the sTypes it drops (it already logs them) and reports them through `TakeIgnoredStructs`. Old calls still drop them; nothing about their result changes.
- Unknown sTypes in the flat range (3.5) are forwarded as bytes. Known v-next structs are serialized field by field.

### 6.2 Light updates

`UpdateLightDefinition` and `AutoInstancePersistentLights` were stubs in the bridge client that returned failure. The first draft forwarded them only for clients that initialized with version 1.1 or later. Dev forwards them for every client version, with the runtime's documented behavior, so no opt-in is needed.

v-next also adds a light call that does not need the stub at all:

```c
// Chain on remixapi_LightInfo: the light in the fixed-function model (D3DLIGHT9 fields), which the runtime already
// converts for the D3D9 path. Flat.
typedef struct remixapi_LightInfoFixedFunctionEXT {
  remixapi_StructType sType;       // REMIXAPI_STRUCT_TYPE_LIGHT_INFO_FIXED_FUNCTION_EXT (0x4E561004)
  void*               pNext;
  uint32_t            bodySize;
  uint32_t            revision;    // 1
  uint32_t            type;        // 1 point, 2 spot, 3 directional (D3DLIGHTTYPE)
  uint32_t            _pad;
  float               diffuse[4];
  float               position[3];
  float               direction[3];
  float               range;
  float               falloff;
  float               attenuation[3];
  float               theta;       // radians
  float               phi;         // radians
} remixapi_LightInfoFixedFunctionEXT;

// Create or update the light keyed by the ObjectIdentityEXT chained on info. Ordered, asynchronous through the bridge.
typedef remixapi_ErrorCode(REMIXAPI_PTR* PFN_remixapi_UpdateLight)(const remixapi_LightInfo* info);
```

The runtime routes this through `frontend::FixedFunctionLight` and its existing conversion, with the identity and asset key given explicitly. Nothing is packed into unused D3DLIGHT9 fields.

### 6.3 Bulk data over the bridge

The bridge itself is cheap (measured on one D3D9 wrapper plugin: 0.1 ms per frame of client sends). The cost is the copying around it. Three mechanisms, in order of preference:

1. **References to objects the server already holds.** `ImportD3D9Buffer` and `ImportD3D9TextureVNext` send the bridge object id. No bytes cross. This follows the existing `remixapi_ImportD3D9Texture` on a game-port runtime line, which sends only an object id, a hash and flags.
2. **Shared-heap host buffers.** `CreateHostBuffer` allocates from the bridge's `SharedHeap` (it already backs textures and buffers when `UseSharedHeap` is on). The host writes in place; `BufferWritten` sends only the range. The server copies on a worker, or imports the memory directly (an option to measure).
3. **The existing chunked stream** for anything else, as `CreateMesh` uses now.

Server-side handling of v-next commands moves off the device thread where possible: decode, hashing and bone conversion go to a worker, and only the scene commands run on the device thread.

As built (Phase 4), mechanism 2 differs: the host's memory is the bridge client's own and `BufferWritten` copies the range into the shared heap (6.6).

### 6.4 What the bridge does not fix

D3D9 state setters for draws the wrapper later drops still cross the bridge. That is a hook placement problem in the wrapper, not an API problem. Not covered here.

### 6.5 Where Phase 1b departs from the first draft

- **No flat forwarding yet.** The header defines no flat struct and no flat sType range, so the client has nothing to forward as bytes, and the server would have no way to tell a flat struct from any other unknown one. Flat forwarding comes with the first flat struct, together with the range that marks it.
- **`UpdateLight` waits for Phase 4.** The forwarding of `UpdateLightDefinition` updates a light in place through the bridge already, so the new call is not needed for that, and it lands with `LightInfoFixedFunctionEXT`.
- **`UpdateLightDefinition` does not wait for the server.** Like the other forwarded calls, the client checks what the runtime checks before it queues the update (handle, `info`, `sType`) and returns. A light the runtime then cannot convert shows only in the server's log. A round trip per light update would cost a frame's worth of waits for a scene with many moving lights.
- **`QueryFormatSupport` answers through the bridge.** It is the one 1.2 slot the client fills, and it answers 0 for every format of a known use, which is true while the bridge has no `CreateMeshFromBuffers`. The answer changes with the bridge build, never with the frame, so caching it is correct.
- **The D3D9 host path fixes ride along.** `Shutdown` no longer releases a game's own device (only devices made through the API's `IDirect3D9Ex` are released in full), and the game's `Present` ends the frame, so the begin-scene callback fires every frame. Both are runtime fixes, not bridge ones.

### 6.6 Where Phase 4's bridge transport departs from the first draft

- **Host buffers are client memory, and `BufferWritten` copies on the calling thread.** The draft's shared-heap host buffer, which the host writes in place while `BufferWritten` sends only the range, conflicts with 4.9: the host may write again as soon as `BufferWritten` returns, and the server reads later. The client copies the range into a shared-heap block (or into the data channel when the heap is off or full), as the bridge's own buffer uploads snapshot a locked range, and the server frees the block in command order. The copy costs one memcpy of the written range on the game thread; address space for the host buffer is the same as before.
- **The server copies on its command thread, not on a worker.** The runtime copies the range again into a staging buffer, so a worker would only move one memcpy. Moving it off the thread is left for a measurement (open question 8).
- **Only clients of 1.5 or later get the transport.** Clients of 1.2 to 1.4 saw null slots through the bridge, and some fall back on that. Filling their slots would change what an existing client sees, as the light stubs would have (6.2), so the opt-in is the version, as for light updates. `QueryFormatSupport` and `QueryStructSupport` answer per client version.
- **Results are the client's checks.** Every call is asynchronous (R9). The client tracks the buffer ids it named, so `LIVE_OBJECT` and `UNKNOWN_OBJECT` on buffers, and `ALREADY_EXISTS` on conventions, match the runtime. Errors only the runtime finds are logged by the server. `ImportD3D9TextureVNext` with the runtime-hash flag and an `out_hash` is the one call that waits, since the host needs that hash to name the texture.
- **Flat forwarding is in place.** The client forwards every struct of the flat range on the four v-next functions as `(sType, body)`, and the server rebuilds it with its own header, so a newer runtime behind this bridge gets flat structs the bridge does not know (3.5). `remixapi_AssetKeyEXT`, which holds pointers, is serialized field by field on `CreateMeshFromBuffers`.
- **Bone palettes and material overrides cross.** Without them a skinned buffer mesh or a per-instance material could not be used through the bridge. They are forwarded on `DescribeInstances` and, for 1.5 clients, on `DrawInstance`. `InstanceInfoGpuInstancingEXT` is not; instance streams replace it.
- **Instance streams read the last `BufferWritten`.** The runtime reads a host buffer's memory as the host last wrote it (4.10), but through the bridge the server reads after the call returned, when the host may be writing the next frame. It reads what the last `BufferWritten` delivered instead, which is deterministic.
- **Command values.** The new commands follow the light commands of 6.5 in the command enum, so the values after them move. Client and server come from one build (R9), so no value is read by a build that assigns it differently.
- **`QueryFormatSupport` answers from a shared table.** The format support of the decode lives in the runtime's compute-shader headers, which the x86 client cannot include. The table in `util_remix_api_discovery.h` is compiled into both, and the runtime accepts a format only when the table and its decode agree (a disagreement is logged), so the bridge's answer cannot claim more than the runtime decodes.

---

## 7. Part 4: material descriptions

### 7.1 Principle

Textures stay as the engine stored them (BC formats included). The engine's material parameters go in as data, plus a mapping. The runtime evaluates the mapping in the material shader (a few ALU ops per sample) or once at material creation.

### 7.2 Slot mapping, tints, palettes, alpha

```c
#define REMIXAPI_TEXTURE_CHANNEL_R         0u
#define REMIXAPI_TEXTURE_CHANNEL_G         1u
#define REMIXAPI_TEXTURE_CHANNEL_B         2u
#define REMIXAPI_TEXTURE_CHANNEL_A         3u
#define REMIXAPI_TEXTURE_CHANNEL_LUMINANCE 4u

typedef struct remixapi_TextureSlot {
  uint64_t texture;      // remixapi_TextureHandle value, 0 = unused
  uint32_t encoding;     // REMIXAPI_TEXTURE_ENCODING_* (existing values, plus new ones appended)
  uint32_t channel;      // scalar slots: REMIXAPI_TEXTURE_CHANNEL_*
  float    scale;        // value = sample * scale + bias; scale 0 means 1
  float    bias;
  uint32_t texcoordSet;  // 0 or 1
  uint32_t flags;        // REMIXAPI_TEXTURE_SLOT_FLAG_SRGB, _CLAMP_U, _CLAMP_V, _INVERT
} remixapi_TextureSlot;

#define REMIXAPI_ALPHA_SOURCE_ALBEDO_ALPHA     0u
#define REMIXAPI_ALPHA_SOURCE_ALBEDO_LUMINANCE 1u
#define REMIXAPI_ALPHA_SOURCE_SLOT             2u   // the alpha slot
#define REMIXAPI_ALPHA_SOURCE_NONE             3u   // opaque, e.g. BC1 data whose alpha means something else

#define REMIXAPI_VERTEX_COLOR_IGNORE           0u
#define REMIXAPI_VERTEX_COLOR_MULTIPLY_ALBEDO  1u
#define REMIXAPI_VERTEX_COLOR_ALPHA_ONLY       2u

// Chain on remixapi_MaterialInfo (with OpaqueEXT). Flat. A runtime without it uses the base fields, so the plugin
// fills those with a usable fallback. Check QueryStructSupport before relying on it.
typedef struct remixapi_MaterialInfoMappingEXT {
  remixapi_StructType  sType;        // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT (0x4E561003)
  void*                pNext;
  uint32_t             bodySize;
  uint32_t             revision;     // 1
  remixapi_TextureSlot albedo;
  remixapi_TextureSlot normal;
  remixapi_TextureSlot roughness;
  remixapi_TextureSlot metallic;
  remixapi_TextureSlot emissive;
  remixapi_TextureSlot alpha;
  remixapi_TextureSlot height;
  uint32_t             alphaSource;  // REMIXAPI_ALPHA_SOURCE_*
  uint32_t             vertexColor;  // REMIXAPI_VERTEX_COLOR_*
  float                albedoTint[3];
  float                albedoFloor;  // per-channel minimum after tint (gamma), 0 = off
  uint64_t             paletteTexture;  // albedo = palette(luminance(albedo), paletteRow); 0 = off
  float                paletteRow;      // 0..1
  uint32_t             alphaTestOp;     // VkCompareOp; ALWAYS = no test
  float                alphaTestRef;    // 0..1
  uint32_t             blendMode;       // REMIXAPI_BLEND_MODE_*: opaque, alpha, additive, multiplicative
  uint32_t             _pad;
} remixapi_MaterialInfoMappingEXT;
```

- The slot `encoding` reuses `REMIXAPI_TEXTURE_ENCODING_*` and appends values: `SMOOTHNESS_IN_ALPHA`, `GLOSS_IN_NORMAL_ALPHA`, `NORMAL_OCTAHEDRAL`.
- `alphaTestOp`, `alphaTestRef` and `blendMode` describe an engine alpha property directly, instead of the D3D9 texture-stage model of `InstanceInfoBlendEXT` (which stays).
- The tint is the same math as `OpaqueAlbedoTintEXT`. That struct stays.

As built (API 1.6), the slot and the mapping differ from the draft as 7.5 lists: `texture` is a texture's hash, the slot has no clamp flags and its `encoding` is read on the normal slot only, the mapping has no alpha test or blend fields and ends in `paletteRow` and `_reserved` (272 bytes of body), and its sType is 0x4E561003. A per-instance tint is `remixapi_InstanceTintEXT` (0x4E561004) and `REMIXAPI_INSTANCE_UPDATE_TINT`.

### 7.3 Compressed textures as is

- Append to `remixapi_Format`: `BC2_UNORM/SRGB` (DXT3), `BC4_UNORM/SNORM`, `BC5_SNORM`, `BC6H_UFLOAT/SFLOAT`. `TextureInfoHostImportEXT::vkFormat` already takes any sampled format; the enum makes it explicit.
- `ImportD3D9TextureVNext` ports a game-port runtime line's `remixapi_ImportD3D9Texture` to `dev` and adds one flag: `REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH` (hash 0 = the runtime computes its own D3D9 image hash, so `rtx.conf` texture lists apply unchanged). It is a new function, so the old one's argument checks stay as they are.

As built, Phase 4 brought `ImportD3D9TextureVNext` (4.11), and Phase 5a takes the other formats through `TextureInfoHostImportEXT::vkFormat` instead of new `remixapi_Format` values (7.5).

### 7.4 Layers (deferred; see 7.6)

```c
#define REMIXAPI_LAYER_MASK_VERTEX_WEIGHT  0u  // LAYER_WEIGHTS attribute, component maskChannel
#define REMIXAPI_LAYER_MASK_TEXTURE        1u  // maskTexture, channel maskChannel
#define REMIXAPI_LAYER_MASK_LAYER_ALPHA    2u  // the layer's own albedo alpha

typedef struct remixapi_MaterialLayer {
  remixapi_TextureSlot albedo;
  remixapi_TextureSlot normal;
  remixapi_TextureSlot roughness;
  float                tint[3];
  uint32_t             maskSource;   // REMIXAPI_LAYER_MASK_*
  uint64_t             maskTexture;
  uint32_t             maskChannel;
  uint32_t             _pad;
} remixapi_MaterialLayer;

// Chain on remixapi_MaterialInfo after MappingEXT. Layers blend over the base in order:
// value = lerp(value, layer, mask). Up to REMIXAPI_MATERIAL_MAX_LAYERS (proposed 4; terrain may need more).
typedef struct remixapi_MaterialInfoLayersEXT {
  remixapi_StructType          sType;   // REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_LAYERS_EXT (0x4E560106)
  void*                        pNext;
  const remixapi_MaterialLayer* layers_values;
  uint32_t                     layers_count;
  uint32_t                     normalizeVertexWeights;  // 1 = weights sum to 1 (terrain)
} remixapi_MaterialInfoLayersEXT;
```

This is the largest runtime change in the doc: a new surface material variant, more texture reads per hit, and the opacity micromap and terrain baker paths must learn it. It goes last.

### 7.5 Where Phase 5a departs from the first draft

Each change was made when the code showed that the draft would not work as written, or would be unsafe.

- **The mapping runs once, on the GPU, when the material is created, not in the material shader.** The material code is shared by every path of the path tracer, and the 64-byte core material record has no room for a channel, scale and bias per slot, so evaluating the mapping per hit would have changed the shared material paths. A slot the material reads as it is uses the texture itself (BC included). Any other slot is made into an RGBA8 texture with the source's mips by a compute pass (`material_texture_prep`) that samples the sources as they are, so nothing is decoded on the CPU and the shared material code is unchanged. The cost is the made textures' memory, and a source changed later is not seen until the material is created again.
- **Slots name textures by hash, not by handle.** Through the bridge a texture handle is the bridge's own id, while materials and the runtime know textures by the hash given to `CreateTexture`. A hash crosses the bridge unchanged inside a flat struct.
- **No clamp flags.** A material has one sampler, so wrap modes stay on `remixapi_MaterialInfo`.
- **`SRGB` is for scalar slots only.** Color slots are read in gamma, as the material reads them, and reject the flag. A scalar slot with it is linearized before `INVERT`, scale and bias.
- **`texcoordSet` must be 0.** The backend keeps one texture coordinate set (4.8).
- **No new encodings.** A channel and `INVERT` express smoothness in alpha and gloss in the normal map's alpha, and the octahedral normal is the runtime's own encoding. The normal slot reads X from R or A and Y from G, `INVERT` flips Y, and `encoding` says whether X / Y are tangent-space (`NORMAL_TANGENT_XY`). A normal that only needs that encoding gets a second name for the same image, nothing made.
- **No alpha test or blend fields.** `remixapi_MaterialInfoOpaqueEXT` already holds them as material properties, and a zero-filled `VkCompareOp` would be `NEVER`, which hides the surface.
- **A zero-filled tint is no tint**, as a zero scale is 1. The tint goes to the material's albedo tint (the math of `OpaqueAlbedoTintEXT`), except with `albedoFloor`, which follows the tint and so bakes both into the made texture.
- **The vertex color uses the instance's texture stage state.** It sets the stages that are the default, as a D3D9 stage that modulates by the diffuse color does, so no shader changes. `REMIXAPI_VERTEX_COLOR_MULTIPLY_RGB` was added, since a mode for color without alpha was missing. The `AssetReplacer` keeps each API material's vertex color use.
- **A per-instance tint is the instance's texture factor.** The backend's texture factor multiplies the albedo per instance, so a material per (material, tint) pair is not needed. It is 8 bits per channel, clamped to [0, 1], and also scales the emissive color, as a D3D9 texture factor does. `remixapi_InstanceTintEXT` carries it on a description, since a describe replaces the whole description (as for `textureTransform`, 4.10), and `REMIXAPI_INSTANCE_UPDATE_TINT` reads `tint`. The bit was reserved before 1.6, so callers of older versions keep its rejection.
- **No new `remixapi_Format` values.** The enum's BC3 and BC5 values are not their `VkFormat` values (135, 136 and 139 are BC2_UNORM, BC2_SRGB and BC4_UNORM in Vulkan), so BC2 and BC4 could not be appended under their `VkFormat` values. `TextureInfoHostImportEXT::vkFormat` already takes any sampled format, and `REMIXAPI_FORMAT_USE_TEXTURE` reports which, from a table shared with the bridge and the device's answer. The bridge carries the struct's three words on `CreateTexture` for 1.6 callers.
- **No new slot.** Phase 5a adds structs, a flag and a format use, so 1.6 appends nothing to `remixapi_Interface`. The minor version is the opt-in for the tint flag and for the bridge's forwarding of flat structs on `CreateMaterial` and `DrawInstance` and of `TextureInfoHostImportEXT`.
- **The sTypes are 0x4E561003 (mapping) and 0x4E561004 (instance tint)**, the next free values of the flat range.
- **Not recorded.** `rtx.apiRecord` does not record the mapping or the tint yet (risk 11). The runtime logs a warning once for the mapping.

### 7.6 Layered materials (Phase 5b): deferred

The layered-material struct of Phase 5b (a per-hit blend of up to four albedo, normal and roughness layers in the opaque
material) is deferred to a later API version. Its storage in the surface material extension entry overlapped the detail
layers and clear coat (`remixapi_MaterialInfoOpaqueDetailLayersEXT`, `remixapi_MaterialInfoOpaqueClearCoatEXT`), so it
needs the second extension entry (the BSDF entry, `documentation/SurfaceMaterialExtension.md`), which reserves bit 8
and words 16-25 for the layer list. Its sType, 0x4E561005, is reserved for it: until it ships, a client that chains it
gets revision 0 from `QueryStructSupport` and the struct is skipped, and no other struct is ever given that value.
Version 1.7 holds only the engine lookups and named made albedos of 7.7. The Phase 5b text in this document describes
the design, not the current runtime.

### 7.7 Engine lookups and named made albedos (1.7)

A plugin that moved its remaining CPU texture conversions onto 5a's pass found three gaps. Each is filled additively: a new alpha source behind a revision of the mapping, and a new flat struct, so 1.6 mappings make the same textures under the same keys.

- **Palette lookups as shaders do them.** 5a's palette reads u from the luminance of the stored values. Engine shaders read it from one channel of the sampled (linearized) value, raise it to a gamma, look the palette up in linear space and may shade the entry by the gray value (blended hair, for example). A luminance lookup changes the colors, worst in the darks and on BC1, whose green has more bits than red and blue. `remixapi_MaterialInfoMappingAlbedoEXT` (0x4E561006) adds the input channel, an sRGB input flag, the gamma, a linear lookup flag and the shade multiplier, which the pass applies in the same place as before. A pre-warped 256-entry palette made on the host would fold the gamma and the shade in, but not the channel or the linear filtering, and it would put CPU work back.
- **An opacity from the brightest channel.** Masks that mark the background black in every channel, as some distant-object atlases do, keep a texel when any channel is bright. Rec. 709 luminance cuts dark blue and dark red texels that belong to the object, so `REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB` takes the largest of R, G and B. The value needs no new field, so the mapping keeps its body and reports revision 2.
- **Made albedos under the caller's hash.** A made texture was keyed by the material, so moving a converted texture to the pass changed the hash that `rtx.conf` texture lists, replacements and captures match. `madeHash` registers the made albedo under the hash the host gave its converted texture. Two materials can now name one made texture, so the pass counts the materials that hold each made texture and drops its table entry with the last one. A made texture keyed by the material has one holder, as before.
- **No memory is saved.** A made albedo is an RGBA8 copy with the source's mips, and the source stays as long as the host keeps it. These cases move the host's decode to the GPU. They do not shrink the textures.
- **No hue-preserving floor.** The one host that asked for one used it to work around metals whose albedo is near black. That is not engine behavior, so the host moved to the per-channel `albedoFloor`.

---

## 8. Where conversion runs

| Work plugins do today | Under v-next | Runs on |
|---|---|---|
| Vertex decode to the 64-byte vertex | layout descriptor | GPU, once per create |
| Index widening, strip/fan to list | index type + topology | GPU (or not at all for 16-bit lists) |
| Readback of buffers already on the device | buffer import | nowhere (GPU copy or reference) |
| Splitting shared buffers into compacted meshes | submesh ranges | nowhere |
| Content hashing for identity | engine ids | nowhere |
| Matrix transpose, axis swap, winding flip | conventions once | one matrix at instance build |
| Whole-mesh re-sends for morphs | range updates | GPU decode + refit |
| Bone composing into the API layout | bone palette in engine layout | CS thread, per bone |
| CPU vertex-shader replay of instanced draws | instance streams | CS thread / server worker |
| Host-side scene mirror for retained calls | ids + partial updates | runtime scene (already has change tracking) |
| BC decode + bake of tints, palettes, alpha | mapping + layers | GPU, once per material create (5a); material shader (5b) |
| Re-implementing runtime hash rules | runtime derives keys | runtime worker |
| Probing the bridge DLL for features | discovery queries | one query at init |

---

## 9. Phased plan

Sizes are rough agent-days for the runtime side, at LLM pace.

**Phase 0: ABI groundwork (~1 day).**
- Make `InitializeLibrary` copy only the caller's table size (the port of upstream `4ea991be3`).
- Header 1.1 with the `QueryStructSupport` and `TakeIgnoredStructs` slots, in the runtime and in the bridge client.
- `REMIXAPI_VERSION_BASELINE` and the minimum-version loader.
- sType and error ranges, stated in the header. The error codes come with the phases that return them.
- No recorder entries: the discovery queries change nothing.

**Phase 1: static meshes from D3D11 buffers. The first step for a D3D11 plugin (~3–5 days). Implemented as API 1.2.**
- `QueryFormatSupport` for the decode cases below.
- `ImportD3D11Buffer` for IMMUTABLE and DEFAULT buffers, copy at create (GPU copy, in order on the host's context). `CreateBufferFromData` for hosts without a D3D11 device (4.8).
- `CreateMeshFromBuffers`: triangle lists, 16/32-bit indices, submesh ranges, plugin bounds, per-mesh front face. No skinning, no deforming.
- Interleave decode: half4/half3 positions, 8- and 16-bit UNORM/SNORM and 10:10:10:2 formats, scale/bias, BGRA swizzle.
- The result is a normal `remixapi_MeshHandle`, so the plugin keeps its instance, material and retained code unchanged.
- New conformance rows (`bufferRange`, `unknownBuffer`, `format`) and a `remix_testhost` case (`--mesh-buffers`).
- Plugin side: one switch, old path kept as fallback.

**Phase 1b, in parallel (bridge, ~1–2 days).** Flat forwarding, opt-in forwarding of `UpdateLightDefinition` and `AutoInstancePersistentLights`. This touches only the bridge and is independent of Phase 1.

**Phase 2: deforming and skinned meshes (~3–4 days). Implemented as API 1.3.**
- `UpdateMeshFromBuffers`, `REMIXAPI_MESH_FLAG_UPDATABLE` and `_DEFORMING`, DYNAMIC D3D11 buffers (slice captured in stream order), host buffers (`CreateHostBuffer`, `BufferWritten`).
- Skin attribute decode (a skin mode of `interleave_geometry`); `InstanceInfoBonePaletteEXT`.
- `remix_testhost` cases `--mesh-deform` and `--mesh-skin`, each with a reference mode.

**Phase 3: identity, conventions, instance data (~4–6 days). Implemented as API 1.4.**
- `ObjectIdentityEXT`, `DescribeInstances` / `UpdateInstances` / `DestroyInstances`.
- `SetSceneConventions`.
- `InstanceStreamEXT`, per-instance texture transform (the tint moved to Phase 5, 4.10).
- Asset-key lookup order of 5.3, including path-derived keys.
- `remix_testhost` cases `--instance-ids`, `--conventions` and `--instance-streams`, each with a reference mode.

**Phase 4: D3D9 sources over the bridge (~4–6 days). Implemented as API 1.5.**
- `ImportD3D9Buffer` (bridge object ids, MANAGED dirty-range flush), host buffers whose written ranges cross in the shared heap (6.6), `ImportD3D9TextureVNext` (written fresh with the runtime-hash flag, 4.11).
- Bridge transport for the v-next calls of Phases 1 to 3 (6.6).
- `UpdateLight` with `LightInfoFixedFunctionEXT`: moved to a later minor (4.11).
- Runtime-derived D3D9 geometry asset keys on a worker: not built (4.11).
- `remix_testhost` case `--d3d9-buffers` with a reference mode.

**Phase 5: materials (~3–4 days for 5a, ~5–8 days for 5b).**
- 5a: `MaterialInfoMappingEXT` (slots, alpha source, tint, palette, albedo floor), per-instance tint (`InstanceTintEXT`, `REMIXAPI_INSTANCE_UPDATE_TINT`), BC formats through `TextureInfoHostImportEXT::vkFormat` with `REMIXAPI_FORMAT_USE_TEXTURE`. Implemented as API 1.6 (7.5). `remix_testhost` cases `--material-mapping`, `--instance-tint` and `--bc-textures`, each with a reference mode.
- 5b: `MaterialInfoLayersEXT` for terrain and layered materials (hair, decals). Deferred to a later version (7.6); its sType 0x4E561005 is reserved for it.

Every phase lands with a `docs/CHANGELOG.md` entry, `docs/RemixApi.md` and migration-guide sections, a conformance row, and a dev-menu counter for the new `[SceneInput]` reasons.

---

## 10. Risks

1. **GPU write hazards on referenced buffers.** D3D11 DYNAMIC buffers with `MAP_DISCARD` are renamed by DXVK; DEFAULT buffers can be written by copies, UAVs or stream-out. Phase 1 avoids this: only IMMUTABLE and DEFAULT, copied at create, in command-stream order. Referencing without a copy, and automatic write tracking, are later and need care.
2. **Lifetime.** The runtime holding an engine buffer keeps its memory alive after the engine frees it. Free-at-release rules and VRAM accounting (`GetMemoryPressure`) must include imported buffers.
3. **Bounds and hashes without CPU data.** The runtime needs bounds and geometry hashes on the CPU at instance build. GPU-only data gives neither. The design asks the plugin for bounds and derives hashes from ids. A plugin that lies about bounds gets wrong culling and anti-culling.
4. **Mods and captures made against converted data.** Existing replacements are keyed by hashes of the converted vertices and authored in the plugin's converted space. Switching to engine buffers changes runtime-computed hashes, and switching world axes changes the capture space. Mitigation: plugins pass their old keys as `AssetKeyEXT` aliases where they can compute them cheaply, and the world conversion of `SetSceneConventions` is scoped to v-next content (4.6), so the capture space does not move. This needs a decision per game (open question 1).
5. **Two paths to maintain.** Old calls keep their code (copies, repacking, the 64-byte layout) for old clients. The runtime gets bigger, not smaller, and each change to shared backend code must be tested through both.
6. **Plugins keep both paths too** until they drop old runtimes. The line savings arrive only then.
7. **Format coverage.** Every engine format the plugin passes must decode on the GPU. A missing case fails with `UNSUPPORTED_FORMAT`, and the plugin falls back to its CPU path for that mesh. `QueryFormatSupport` lets it decide up front.
8. **Bridge address space.** Shared-heap host buffers take 32-bit address space in the game process, which is already tight in some games. Host buffers should be small and short-lived; geometry should come from `ImportD3D9Buffer` instead.
9. **Divergent lines.** Some features this design builds on exist only on a game line (D3D9 texture import, retained calls in the bridge, terrain layers). They must reach `dev` first, or v-next forks again.
10. **Layered materials** touch the surface material format, the shaders, opacity micromaps and the terrain baker. Biggest runtime risk; last phase. (Deferred, 7.6.)
11. **Recording and replay.** New calls that reference GPU buffers must be recorded with their data (a GPU readback at record time). Without that, replays of v-next sessions are incomplete.
12. **Testing on one GPU vendor.** Decode and skinning changes run in compute shaders. Shader regressions on other vendors would only show through the existing AMD checks (RGA) unless other hardware is used.

---

## 11. Where the additive constraint was hard

1. **Growing the interface table.** Older runtimes write the full 328-byte table regardless of the caller's version, so an old runtime could not have served a larger table safely, and a new runtime could not have handed one to an old client. Solved by the version-sized copy in new runtimes, and by old runtimes rejecting a newer minor before they write (3.2).
2. **Minor version bump.** A 1.0 runtime rejects a 1.1 caller. Solved by the minimum-version loader: a 1.1-built plugin retries with 1.0 (the old part of the table and the old structs are identical) and finds the new slots null.
3. **The bridge's light stubs.** Making `UpdateLightDefinition` work changes what an existing call returns. Gated behind the v-next opt-in, plus a new `UpdateLight` call that does not depend on it.
4. **Silently dropped structs.** Failing old calls on unknown sTypes would break clients that chain structs an older bridge does not know. Kept as is; reporting added (`TakeIgnoredStructs`), strictness only on new calls.
5. **Mesh dedup semantics.** `CreateMesh` ignores a live hash. Engine-identity semantics (create of a live id fails, generations replace) live only on new calls.
6. **World axes and units.** These are global runtime options. Setting them through v-next would also affect old-path content, captures and mods. Solved by not setting them: the declared world is converted into the runtime's with one matrix on v-next instance transforms (4.6).
7. **Runtime bug fixes on old calls** (for example lights that stop updating unless marked dynamic). A fix changes an existing call's observed behavior. Needs a decision: fix for everyone as a bug, or only for v-next callers (open question 4).

---

## 12. Open questions

1. Asset-key migration per game: keep old content hashes as aliases (plugin cost), or re-key mods with a tool?
2. Should the runtime reference IMMUTABLE buffers instead of copying them in Phase 1? Saves VRAM, adds lifetime risk.
3. Bones from a GPU buffer: drop the CPU bone hash for such instances, or let the caller supply one?
4. Fix runtime bugs on old calls for everyone, or only on v-next paths?
5. Caller-chosen ids with two plugins in one process: reserve id bits per plugin, or namespace ids per `InitializeLibrary` call?
6. ~~`rtx.conf` versus `SetSceneConventions` for world axes and units: which wins when both are set?~~ Neither: `rtx.conf` describes the runtime's world and the call the host's, and the runtime converts one into the other (4.6).
7. Maximum layer count, and whether terrain needs more than 4 layers per surface.
8. Import shared-heap memory with `VK_EXT_external_memory_host`, or copy on a worker? Needs a measurement.
9. Geomorph (lerp of two position streams) for distant LOD: a mesh feature, or out of scope?
10. A GPU-driven instance list (counts produced on the GPU) for instance streams: needed, or is a host-readable source enough?
11. Should v-next instances and `CreateRetainedInstance` handles converge later, or stay separate tables?

---

## 13. What this design does not cover

- **Residency and budgets per engine object.** The runtime owning what is resident, so plugins stop guessing VRAM and stop culling for Remix. Separate design.
- **Culling.** Plugins still decide what to describe. v-next only makes describing cheap.
- **Capturing draws** (stream-out of the engine's vertex shader output). A different approach to skinning and wind; separate.
- **Particles as engine systems.** v-next gives deforming buffers and instance streams; it does not map engine particle systems onto the runtime's particle simulation.
- **Shader graphs.** Layers cover lerp-by-mask materials. Arbitrary engine pixel shaders are not interpreted.
- **Water, sky and fog** descriptions.
- **Hook placement in wrappers** (D3D9 state setters for dropped draws crossing the bridge).
- **Removing old API paths.** Nothing old is deleted.
- **OpenGL and Vulkan host buffers.** Only D3D9, D3D11 and CPU memory sources. The buffer-id model leaves room for more.
- **Upstreaming.** This is a fork extension in the fork's sType range.

---

## 14. Prior art and licences

The design borrows ideas, not code:
- **Vulkan** vertex input descriptions (binding plus attribute, offset, format), `VkFormat`, `VkIndexType`, `VkPrimitiveTopology`, `VkFrontFace` and `VkCompareOp` values, and the `sType`/`pNext` extension pattern. The values are used as plain numbers, as `remix_c.h` already does for `remixapi_Format`. The Vulkan-Headers submodule (`include/vulkan/LICENSE.md`) says: "Files in this repository fall under one of these licenses: `Apache-2.0`, `MIT`", and "the files using `MIT` license also fall under `Apache-2.0`". No header text is copied.
- **D3D11 input layouts** (`D3D11_INPUT_ELEMENT_DESC`) and **glTF accessors** (component format plus normalized flag, offset, stride) as models for the layout descriptor. Concepts only; no text or code is taken from Microsoft documentation or the glTF specification.
- **The existing Remix API** (MIT, NVIDIA copyright header in `remix_c.h`). New declarations go into the same MIT-licensed header, in its style.

If an implementation later copies code from any of these (for example format tables or decode functions), its licence is read and quoted first, and the notice goes in with that change.

---

