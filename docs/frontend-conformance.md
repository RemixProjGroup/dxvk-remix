# Frontend conformance

The cases every frontend passes before it is done. Each row is one concept: how each frontend expresses it, and the
pass test. The pass tests read backend lines only (`[SceneInput]`, `[SceneCheck]`, `[SceneStats]`, device loss, the run
finishing), so the same row holds for every frontend. A frontend is done when every row has its column filled and
passing.

Run the cases with `tools/remix_replay/d3d9v2_scenarios.sh` (`RT=<runtime folder>`; `d3d9`, `api` or scenario names).
The D3D9 column runs `remix_testhost --d3d9 <case>`, the Remix API column `remix_testhost --<case>`. Every case also
passes with no crash, no device loss and no `[SceneCheck]` mismatch, and every run that is not a case logs no
`[SceneInput]` line at all.

## Stress mode

Every case also passes under stress mode (`rtx.debug.stress.*`, off by default): random delays at the start of worker
thread pool tasks, command stream chunks and scene command drains, so the render thread lags its caller by varying
amounts, and `forceSlotReuse`, which leaves the worker pools one task slot per worker and rewinds the staged bone
matrix blocks at every draw. The seed is logged as `[Stress] on: ... seed=<n>`, and the same seed delays the same visits
of each site. `STRESS=1 SEEDS="1 2 3" d3d9v2_scenarios.sh` runs the whole list once per seed, each into
`$OUT/stress-seed<n>`, with the same checks plus the `[Stress]` line. `STRESS_DELAY_US` (3000), `STRESS_CHANCE` (0.25)
and `STRESS_SLOTS` (True) set the options.

## The input checks

The scene interface checks what crosses it (`src/dxvk/rtx_render/rtx_scene_input.h`). A check rejects the call (it has
no effect) or fixes the value the way D3D9 itself would, and counts it under its reason. A frontend that cannot read a
draw safely rasterizes it as the application made it, without ray tracing it, and counts it as a raster fallback. One
line every 300 frames, when anything was counted:

```
[SceneInput] rejected=<n> fixed=<n> [repeated=<n>] [rasterFallback=<n>] (frames <a>-<b>) <reason>=<n> ...
```

| Reason | Action | Checked at |
|---|---|---|
| `transform` | reject | `prepareInstance` (object-to-world, GPU-instance copies), `setTransform` |
| `camera` | reject | `setupCamera`, `applyDrawCamera`: a non-finite matrix, or a view that does not invert |
| `empty` | reject | `createMesh` and the API's mesh creates: no vertices, or a mesh without surfaces |
| `data` | reject | the API: null arrays with counts, a vertex or index count of 2^32 - 1 or more, more than 256 bones per vertex, too few blend indices or weights for the vertices, a decal order past 255, a bone palette with an unknown layout or a stride shorter than its matrix |
| `unknownInstance` | reject | every call that names an instance handle that is not live, and an API update-describe of one |
| `liveInstance` | reject | an API create of a live handle |
| `unknownMesh` | reject | an API destroy or `UpdateMeshFromBuffers` of a mesh that is not live |
| `bufferRange` | reject | `CreateMeshFromBuffers`: a buffer range past the end of its buffer, a vertex range past the end of a stream range, or an index range past the end of the index range. `UpdateMeshFromBuffers`: a vertex range outside the updated submeshes. `BufferWritten`: a range past the end of the buffer |
| `unknownBuffer` | reject | `CreateMeshFromBuffers`, `BufferWritten` and `ReleaseBuffer`: a buffer id that is not live |
| `format` | reject | `CreateMeshFromBuffers`: a vertex semantic, vertex or index format, decode step, stride or offset the runtime cannot decode (`QueryFormatSupport`), or a skin layout it cannot skin (more than 4 bones, indices without weights or with too few components, no normals) |
| `liveMesh` | repeat | an API create of a live mesh hash without the refresh extension (it keeps its first geometry). Normal for clients that re-send meshes, so it is counted apart from the rejections |
| `position` | fix | `createMesh` and the API's mesh creates: a non-finite position becomes 0, and its triangles collapse |
| `index` | fix | the same: a triangle with an index past the vertex count collapses |
| `textureTransform` | fix | `prepareInstance`, `setTextureTransform`: a non-finite one becomes identity |
| `clipPlane` | fix | `prepareInstance`: a non-finite clip plane is dropped |
| `bone` | fix | `prepareInstance`: a non-finite bone becomes identity |
| `bonesMissing` | fix | `prepareInstance`: bones the vertices name (`SkinningDesc::usedBones`) but the call lacks become identity |
| `bonesLimit` | fix | `prepareInstance`: bones past 256 are dropped |
| `boneIndex` | fix | the API's mesh creates: a blend index of 256 or more becomes 0. Buffer meshes do the same on the GPU without counting it |
| `vertexRange` | raster fallback | the D3D9 frontend: a draw whose indices reach past a vertex stream it reads for ray tracing, whose first vertex does not fit in 32 bits, or that no vertex stream with a stride holds in full (`frontend::reportInput`) |
| `indexRange` | raster fallback | the D3D9 frontend: an indexed draw whose index range reaches past its index buffer (`frontend::reportInput`) |

The interface sees a frontend's data only after the frontend has read it. Every frontend therefore bounds its own reads
of the application's raw buffers before it hands anything over: the D3D9 frontend checks every vertex stream's range
against its buffer before it copies (`D3D9Rtx::verticesInRange`), rasterizes a draw that fails and reports it as
`vertexRange`. The check is exact: per element the ray tracing copy reads, the last vertex ends at
`first + stride * (n - 1) + offset + size`. At least one stream with a stride has to hold the whole range, so a corrupt
index cannot size the vertex count and its allocations past a real buffer. Before it reads the indices, the frontend
checks the index range against the index buffer and reports a draw that fails as `indexRange`. A new frontend does the
same for its own buffer reads.

An unindexed API surface whose vertex count is not a multiple of 3 is not rejected (upstream rejects it): it is built
as before, and the one or two vertices past its last whole triangle are part of no triangle. The runtime logs one
`[RemixApi] Mesh 0x... surface <n> has no indices and <count> vertices` warning per mesh handle, and does not count it
in the `[SceneInput]` line.

## Catalogue

| ID | Concept | D3D9 | Remix API | OpenGL | Pass |
|---|---|---|---|---|---|
| bad-values | Broken values from the client | `--d3d9 bad-values` (table below) | `--bad-values` (table below) | | `[SceneInput]` counts equal the injected counts; the good objects' `[SceneStats]` surfaces and hidden equal the `--clean` run's |
| lifecycle | Calls in unexpected orders | `--d3d9 lifecycle` (table below) | `--lifecycle` (table below) | | `[SceneInput]` counts equal the injected counts; `[SceneCheck]` shows no instance with another mesh's geometry |
| mesh-buffers | Meshes from the client's own buffers and layout | (D3D9 draws are its own buffers already) | `--mesh-buffers`: four cubes in a row from one cube's data, through `CreateMesh`, `CreateMeshFromBuffers` in the `CreateMesh` layout, a compact layout (half positions, SNORM8 normals, swizzled colors, UNORM16 texture coordinates in a second stream, 16-bit indices, two submeshes with `baseVertex`, one buffer at offsets) and, with `--d3d11`, the compact layout from an IMMUTABLE D3D11 buffer; the buffers are released after the creates; `--mesh-buffers-reference` makes the same calls and draws the `CreateMesh` cube in all four places | | `mesh-buffers: N calls, 0 unexpected results`; `[SceneInput]` counts 2 `unknownBuffer`, 1 `bufferRange`, 2 `format`, 1 `liveMesh`; the screenshot of a static frame matches the `--mesh-buffers-reference` run's |
| mesh-deform | Meshes whose vertices the client rewrites, read again from its buffers | (D3D9 draws are its own buffers already) | `--mesh-deform`: four cubes in a row whose top corners rise and fall, through `CreateMesh` re-created with `RefreshGeometryEXT` every frame, an UPDATABLE buffer mesh with two submeshes from a `CreateHostBuffer` buffer (`BufferWritten`, `UpdateMeshFromBuffers`), a DEFORMING buffer mesh from a host buffer (`BufferWritten` only), and a DEFORMING mesh drawn with `DrawInstance`, from a DYNAMIC D3D11 buffer mapped with DISCARD each frame with `--d3d11` and from a host buffer otherwise; `--mesh-deform-reference` makes the same calls and draws the `CreateMesh` cube in all four places | | `mesh-deform: N calls, 0 unexpected results`; `[SceneInput]` counts 1 `unknownBuffer`, 2 `bufferRange`, 1 `unknownMesh`; the screenshots of a static frame and of a moving frame (frame `frames - 60`) match the `--mesh-deform-reference` run's; `[SceneHistory]` resets equal the reference run's (none for the four cubes), so motion vectors and history hold |
| mesh-skin | Skinned meshes in the client's own blend formats and bone layouts | (D3D9 draws are its own buffers already) | `--mesh-skin`: four two-bone cubes whose top half turns and shifts, through `CreateMesh` skinning with `InstanceInfoBoneTransformsEXT`, and buffer meshes with float2 weights and UINT8 indices (bones as `TRANSFORM_3X4`), half2 weights with the implied last weight and UINT16 indices in a 32-byte compact vertex (`ROW_VECTOR_4X3`), and one float weight with the implied last weight and BGRA-ordered UINT8 indices on a retained instance (`COLUMN_MAJOR_4X4`, 80-byte stride); `--mesh-skin-reference` draws the `CreateMesh` cube with `InstanceInfoBoneTransformsEXT` in all four places | | `mesh-skin: N calls, 0 unexpected results`; `[SceneInput]` counts 6 `format`, 2 `data`; the screenshots of a static frame and of a moving frame match the `--mesh-skin-reference` run's |
| instance-ids | Instances under the client's own ids and engine identity, changed in place | (D3D9 draws have no ids) | `--instance-ids`: six cubes in a row at z = 7 described with `DescribeInstances` and `ObjectIdentityEXT`; `UpdateInstances` changes one cube's transform every frame, one's visibility every 20 frames, one's material every 30, one's texture transform every frame and one's categories every 50; the sixth gets a new generation with `INHERIT_HISTORY` at frame 100, one without it at frame 200, and a destroy and a describe in one frame at frame 300; `--instance-ids-reference` describes each change again in full, without identities, with a destroy and a describe for the generation that does not inherit. Run 660 frames | | `instance-ids: N calls, 0 unexpected results`; `[SceneInput]` counts 3 `unknownInstance`, 1 `transform`, 2 `data`; the screenshots of a static frame match the reference run's; the `instances made` count of the frame-600 `[SceneRetained]` line equals the reference run's (history resets equal, while `rebuilt in place` differs) |
| conventions | Content in the client's own axes, units, matrix layout, texture origin and winding | (D3D9 draws are in the application's space already) | `--conventions`: the runtime set to meters (`rtx.sceneScale` 0.01); at frame 5 `SetSceneConventions` declares a Z-up, left-handed, centimeter world with `ROW_VECTOR_4X4` matrices, bottom-left texture coordinates and counter-clockwise front faces, then a buffer mesh in those conventions and three instances by id at z = -3, the third turned every frame with `UpdateInstances`; `--conventions-reference` declares nothing, converts the texture coordinates and the transforms on the CPU and draws the cubes as `CreateRetainedInstance` instances of a `FRONT_FACE_CCW` buffer mesh. Runs without the other v-next cases | | `conventions: N calls, 0 unexpected results`; `[SceneInput]` counts 1 `data`; the log's `[RemixApi] Scene conventions` line shows scale 0.010000; the screenshots of a static frame and of a moving frame match the reference run's |
| instance-streams | Many copies of an instance from the client's placement buffer | (D3D9 instancing is not split per copy yet) | `--instance-streams`: two grids of 16 small cubes at y = 2.4, each one instance by id with `InstanceStreamEXT`: a static grid from a `CreateBufferFromData` buffer in the `POS_ROT_SCALE` layout and a turning grid in the `MATRIX` layout from a `CreateHostBuffer` buffer rewritten each frame and read again with `UpdateInstances` (`REMIXAPI_INSTANCE_UPDATE_STREAM`); `--instance-streams-reference` draws the 32 cubes as individual `CreateRetainedInstance` instances with transforms made on the CPU | | `instance-streams: N calls, 0 unexpected results`; `[SceneInput]` counts 2 `unknownBuffer`, 4 `data`, 1 `bufferRange`, 1 `format`, 1 `unknownInstance`; the screenshots of a static frame and of a moving frame match the reference run's |
| d3d9-buffers | Meshes and textures from the client's own D3D9 buffers and textures | (D3D9 draws read them already) | `--d3d9-buffers`: the host registers its own D3D9 device and adds four cubes in a row at z = -8.5: a `CreateMesh` cube, a mesh from a MANAGED vertex buffer written after `ImportD3D9Buffer` and a MANAGED 32-bit index buffer, a mesh from a DEFAULT write-only vertex buffer, and an UPDATABLE mesh read again with `UpdateMeshFromBuffers` after the MANAGED buffer is written again; all use a MANAGED texture imported with `ImportD3D9TextureVNext` under the runtime's hash, which must equal `dxvk_GetTextureHash`; the host's references go once the meshes exist; `--d3d9-buffers-reference` draws the `CreateMesh` cube in all four places and imports the texture under its own hash | | `d3d9-buffers: N calls, 0 unexpected results`; the screenshot of a static frame matches the `--d3d9-buffers-reference` run's |
| material-mapping | Materials that read the client's textures as they are, through a description of channels, scale and bias, opacity and vertex color | (D3D9 materials are the frontend's own) | `--material-mapping`: five cubes in a row at y = 3.6, z = -1 with `MaterialInfoMappingEXT`: an albedo scaled and biased (0.5, 0.25) with its opacity from its luminance (alpha-tested), roughness from G of a packed map inverted, metalness from its B scaled and biased, and a constant vertex color multiplying the albedo (`MULTIPLY_RGB`); an opacity from R of a mask (an alpha slot) and a normal map with X in A and Y in G flipped, read as tangent X / Y; an albedo through a two-texel palette at its luminance, tinted and floored; an opacity from the largest of the albedo's R, G and B (`ALPHA_SOURCE_ALBEDO_MAX_RGB`, alpha-tested), which keeps dark blue squares that a luminance alpha cuts; and with `MaterialInfoMappingAlbedoEXT`, a gradient through an sRGB palette's second row by its G, linearized, at u = pow(G, 1 / 2.2), looked up in linear space and shaded by 1.8 x G, under a made albedo hash that a second material shares and drops at once. It also sends the case's rejections (unknown channel, reserved slot flag, second texture coordinate set, alpha texture without `ALPHA_SOURCE_SLOT`, short body, alpha source without an albedo, normal encoding, unknown alpha source, unknown palette input, reserved palette flag, short made-albedo body, negative palette gamma, no opaque material). `--material-mapping-reference` draws the same cubes with materials whose textures the host converted on the CPU into the layout the material reads | | `material-mapping: N calls, 0 unexpected results`; the screenshot of a static frame matches the `--material-mapping-reference` run's (to 1 of 255 per channel, the rounding of the vertex color and palette filtering) |
| instance-tint | One material in several tints, per instance | (D3D9 tints are texture stage state already) | `--instance-tint`: four cubes in a row at y = 3.6, z = 1 of one alpha-tested material: two instances by id with `InstanceTintEXT` (one with a tint alpha that cuts the texture's 0.6-alpha half), one whose tint `UpdateInstances` turns on and off every 40 frames (`REMIXAPI_INSTANCE_UPDATE_TINT`), and one drawn with `DrawInstance` and `InstanceTintEXT` every frame; it also sends the case's rejections (short tint body, NaN tint in a description and in an update). `--instance-tint-reference` uses materials whose textures the host tinted on the CPU, switched by describing the instance again and by `InstanceInfoMaterialOverrideEXT`. Not with `--conventions` | | `instance-tint: N calls, 0 unexpected results`; the screenshot of a static frame matches the `--instance-tint-reference` run's |
| bc-textures | Block-compressed textures uploaded as they are | (D3D9 textures keep their formats already) | `--bc-textures`: six cubes in a row at y = 4.8, z = 0 from BC textures with mips: BC1 (`remixapi_Format`), BC1 with punch-through alpha (`VkFormat` 133), BC2 (135), BC3 (`remixapi_Format`), BC4 (139), each as the albedo (the alpha ones alpha-tested), and the BC4 texture as a smoothness map through a material description (roughness from R inverted, made on the GPU). The blocks use only their endpoints, so every decoder gives the same texels. It also asks `QueryFormatSupport(REMIXAPI_FORMAT_USE_TEXTURE)` for each `VkFormat`. `--bc-textures-reference` uploads the same images as RGBA8, the smoothness map converted to roughness on the CPU | | `bc-textures: N calls, 0 unexpected results`; the screenshot of a static frame matches the `--bc-textures-reference` run's |
| instancing | One call, many instances | test pending | test pending | | N instances, stable identity across frames, positions match |
| multi-output | More than one output surface | `--d3d9 multi-output`: an additional swapchain presents a crate into a second window every frame; `--clean` leaves it out for the reference; `--d3d9 multi-output-extra` presents the scene only through an additional swapchain | (none yet) | | One scene frame per main present: `[SceneStats]` lines, `[D3D9v2]` interval frames and surfaces equal the single-output run's |
| caller-threads | Calls from more than one thread | test pending | `--caller-threads 4`: 32 `DrawInstance` calls a frame and two meshes (`CreateMeshBatched` and `CreateMesh`), split over four threads; `--caller-threads 1` is the reference | | Same results as single-threaded: `[SceneStats]` surfaces, hidden and line count equal the single-thread run's |
| reset-under-lag | Device or context loss while the backend lags | test pending | (none yet) | | Identity survives as in the `reset` scenario |
| skinned-view | Skinned draws whose view carries the character's root | `--d3d9 skinned-view-root`: four fixed-function skinned characters of one mesh, two materials and a fixed pose each, whose root translation is in the draw's view matrix and whose bones hold only the pose, far from the origin; plus a prop that uses one bone of the palette (the runtime bakes it and skips the skinning pass), also with its root in the view; on odd frames the prop and the characters are drawn before the ground, and the camera jumps back once at frame 450 | (none yet: API skinning has no per-draw view) | | One `Camera cut detected` line, the jump's, whose `[D3D9v2] camera cut kept` line names a non-skinned draw; `skinSwaps=0` and `skinAmbiguous=0` in every `[D3D9v2] inputs` line, and under 1.1 `updates` per frame in the last (the prop's); no aged release in the `[D3D9v2] direct` lines after the first |
| ring-reorder | Look-alike objects without handles, reordered every frame | `--d3d9 ring-reorder`: 16 quads of one texture and one index buffer written in world space into one dynamic ring (NOOVERWRITE, DISCARD at the wrap) in a new shuffled order every frame, each moving at most 0.005 units per frame, 3 units apart | (none: API instances have handles) | | In the last `[D3D9v2] direct` line: `accepted=0 released=0`, `historyResets=0 (jumps 0)`, and `refitMotionMax` at most the largest move the testhost prints (no geometry refit from another object's draw, motion within the real movement) |
| ring-static | Static objects streamed through a ring of discarded buffers | `--d3d9 ring-static`: 72 alpha-tested objects of one texture (48 identical quads 3 units apart, 24 meshes of three shapes, two with the same counts), 24 of them drawn a second time as an additive pass, 96 draws a frame; each draw locks the next of 8 dynamic write-only vertex and index buffer pairs in the default pool with DISCARD at an offset that changes every frame and copies the same bytes; the objects outside the orbiting camera's view are skipped (anti-culling on) and the draw order is rotated by 40 objects more every frame; `--precombined` puts world * view into WORLD with an identity VIEW (`rtx.fusedWorldViewMode` 2); `rtx.opacityMicromap.enable` on | (none: API instances have handles) | | In the last interval: `accepted=0 released=0` and `historyResets=0 (jumps 0)` in the `[D3D9v2] direct` line, interval `handovers=0` and `dropped=0` in the `[D3D9v2] inputs` line, no `rasterFallback`, `topologyResets=0` in the `[OmmTopology]` lines from frame 300; without `--precombined` also `repeat` at least 95% of `draws` |
| topology-churn-omm | A retained alpha-tested object whose triangles change every frame | `--d3d9 topology-churn-omm`: a fence of 10 cutout quads in one dynamic buffer, rewritten every frame and drawn alpha tested with 14 triangles on even frames and 20 on odd ones, `rtx.opacityMicromap.enable` on | test pending (a mesh refresh with another triangle count) | | No `[OmmBake] rejected` line; `staleTexelTables=0` and `topologyResets` > 0 in the `[OmmTopology]` lines (the micromap data follows the in-place rebuilds; the second needs micromap support) |
| soak | Long sessions | test pending | test pending | | `[SceneSoak]` memory and table sizes flat after warm-up; no counter wraps |

### texture-update

`--texture-update` (`api-texture-update`). The default scene plus a 256 texel RGBA8 sRGB texture with mips on a retained
cube, with a 16x16 rectangle written every frame from `--event-frame` for 100 frames. Expectation:
`texture-update: N calls, 0 unexpected results`, which includes a compressed texture, a stale handle, a rectangle outside
the texture and a short pitch. The last `[TextureUpdate]` line shows `dropped=0` and at most 150 mip texels per rectangle,
and the `[PerfCpu]` window of frames 300-599 shows `created:0.00`.

### material-update

`--material-update` (`api-material-update`, 1020 frames). The default scene held still, so the runtime sees an
unchanged scene unless the case changes it, plus retained, per-frame and material-override cubes of one material and a
retained cube of a second one, with `rtx.coreMaterial.gpuCheck` on. From frame 320 to 580 the emissive and roughness of
the first material change every frame and nothing else does. At frame 620 the second material's cube is destroyed, at
650 the material is updated with no user, at 680 the cube is created again, and at 710 the material is updated back to
its first value. At 740 an alpha test change of the first material falls back to a rebuild, and from 760 to 880 its
parameters change every frame again. Expectation: `material-update: N calls, 0 unexpected results`, which includes a
type change, a stale handle and a bad struct. The last `[MaterialUpdate]` totals show `rebuilt=1` and `inPlace=383`,
and the first shows `staticUploads` of at least 200, which are uploads only the updates caused while the scene stood
still. The `[CoreMaterial] check` lines of frames 600 and 900 show `mismatches=0`, so the uploaded records hold the
updated values, and the `gpuCheck` lines show `mismatches=0`. The `[PerfCpu]` window of frames 300-599 shows
`created:0.00` and a transient `built:0.00`.

### config-layers

`--config-layers` (`api-config-layers`). The default scene plus a `.conf` written beside the testhost that sets
`rtx.emissiveIntensity`. From `--event-frame` on, the testhost reads the option back after each step. It checks strength
1, a fade to 0.5, a lower 0.25 that must hold for 20 frames without another call, the option's own value after the
destroy, and the return codes for a missing file, a bad struct, a non-finite blend, a stale handle and a small buffer.
Then an in-memory layer sets the same option, and the option follows it until its destroy. Its return codes cover both
sources, neither, an unknown key, an invalid value, a bad name, and a name in use with other values.
Expectation: `config-layers: N calls, 0 unexpected results`.

### bad-values

From frame 400 on (`--event-frame`). Each D3D9 draw has buffers of its own, so the frontend cannot take it for another
draw. `--clean` sends the same calls with valid values.

| Concept | D3D9 | Remix API | OpenGL | Pass |
|---|---|---|---|---|
| Non-finite object-to-world | NaN world matrix (one draw), infinite world matrix (one draw) | `DrawInstance` NaN and infinite transforms, `CreateRetainedInstance` NaN, `UpdateRetainedInstances` NaN on a live instance | | `transform` = 2 (D3D9), 5 with the next row (API); the API returns `INVALID_ARGUMENTS` for the first three |
| Non-finite GPU-instance copy | (none: D3D9 instancing is not split per copy yet) | `DrawInstance` with one NaN copy in `InstanceInfoGpuInstancingEXT` | | counted in `transform` |
| Non-finite camera | (not injected: a NaN view changes the frontend's camera classification) | a second `SetupCamera` with a NaN position after the good one | | `camera` = 1; the good camera stays |
| Non-finite vertex positions | two NaN / infinite positions in a crate's vertex buffer | the same in a `CreateMesh` cube | | `position` = 1 |
| Index past the vertex count | `DrawIndexedPrimitive` with `NumVertices` 4 and indices up to 23: D3D9 takes the index range, so nothing reaches the interface | one index of 1000 in a `CreateMesh` cube | | `index` = 1 (API), 0 (D3D9) |
| Index past the vertex buffer | one index of 5000 in a 24-vertex buffer | (the API copies only the vertices it is given, see the row above) | | `vertexRange` = 1 of the 2 (D3D9), rasterized |
| A vertex stream shorter than the draw | the crate's texcoords in a second stream that holds 23 of its 24 vertices | (the same as the row above) | | `vertexRange` = 2 and `rasterFallback=2` (D3D9) with the row above: rasterized, never dropped, never ray traced |
| Empty draws | `DrawIndexedPrimitive` with no primitives: dropped by the D3D9 runtime | a mesh with one empty surface beside a good one, a mesh without surfaces | | `empty` = 2 (API), 0 (D3D9) |
| Arrays that do not match their counts | (none in D3D9) | too few blend indices for the vertices, a bone array of null with a count of 2 | | `data` = 2 (API), 4 with the next row |
| A value out of its range | (none: the D3D9 frontend makes its own decal orders) | decal order 256 in `InstanceInfoDecalOrderEXT` on `DrawInstance` and `CreateRetainedInstance` | | counted in `data`; the API returns `INVALID_ARGUMENTS` for both |
| Blend index past the bone limit | (D3D9 indices are bytes) | blend index 300 in a skinned `CreateMesh` | | `boneIndex` = 1 (API) |
| Bones past the set range | blend index 5 while the game sets bones 0-2: unset D3D9 bones are identity in the device state, which the frontend sends | a skinned mesh naming bones 0-1 drawn with one bone, for ten frames | | `bonesMissing` = 10 (API), 0 (D3D9) |
| Non-finite bone | (none: D3D9 bones are world matrices, covered above) | a NaN in bone 1 | | `bone` = 1 (API) |
| Too many bones | (D3D9 has at most 256) | 300 bones | | `bonesLimit` = 1 (API) |

### lifecycle

At frame 400 (`--event-frame`), and frame 410 for the reused mesh hash.

| Concept | D3D9 | Remix API | OpenGL | Pass |
|---|---|---|---|---|
| Destroy unknown | (D3D9 reference counting rules it out) | `DestroyRetainedInstances` of a handle never created, `DestroyMesh` of a hash never created | | 1 `unknownInstance`, 1 `unknownMesh` |
| Destroy twice | (ruled out by reference counting) | `DestroyRetainedInstances` and `DestroyMesh` twice | | 1 `unknownInstance`, 1 `unknownMesh` |
| Update after destroy | (ruled out by reference counting) | `UpdateRetainedInstances` and `UpdateRetainedInstance` of a destroyed handle | | 2 `unknownInstance`; the instance does not come back |
| A buffer address reused | the crate's buffers released, then up to 16 buffers a frame created for 60 frames until one lands at the old address, with a taller box in it. The runtime keeps a released buffer alive while its frontend tracks it, so the address has not come back so far; the testhost prints whether it did | a live mesh hash created again with a taller cube (dropped), then destroyed and created with it and its instance described again | | 1 `liveMesh` (API); no `[SceneCheck]` "geometry differs from the description's mesh" |
| Create and destroy in one frame | a crate drawn from buffers created and released before the frame's Present, for ten frames | `CreateMeshBatched`, `DestroyMesh` of it before the next draw, then the hash with other geometry and an instance of it | | no further `liveMesh`: the destroy drops the pending create |

## Existing D3D9 scenarios

The D3D9 scenarios test behavior the D3D9 frontend must keep from the removed D3D9 path. They
run in the same script, and each now also passes `no [SceneInput] line`. They become rows here when a second frontend
expresses their concept.
