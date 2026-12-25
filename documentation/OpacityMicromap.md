# Opacity Micromap

Opacity Micromap (OMM) optimizes ray tracing by skipping transparent surface ray interactions due to opacity texture cutouts. OMMs encode opacity at a microtriangle level in a triangle and there can be thousands of microtriangles generated per a triangle. This is similar to many texels from a texture being applied to a triangle. OMMs need to be pre-built for a triangle and are encoded during a bottom level acceleration structure (BLAS) construction for a GPU driver to use during ray tracing. Any transparent parts of the surface due to opacity texture and/or texture and vertex blending will be skipped by the driver. Without OMMs such hits would be returned as opaque hits to the ray tracing shader code and depend on the ray tracer to resolve the opacity and skip the hit, returning the execution to continue ray tracing to the driver. OMMs avoid this unnecessary roundtrip altogether and, thus, provide a performance speed up. In cases, where there is a lot of triangles with opacity cutouts and, especially, with multiple layers of such geometry (i.e. for fences, particles, foliage, etc.) the performance uplift in Remix can be in the order of 10% or higher. While older NVIDIA architectures benefit from this feature as well, the speed ups due to OMMs is higher on Ada (40**) GPUs.

OMMs are enabled by default in Remix and generated at runtime. This can be controlled via GUI or rtx.conf parameter [rtx.opacityMicromap.enable](../RtxOptions.md). OMMs are generated at runtime at a throttled pace so as to limit amount of GPU resources being used for them. It can take several seconds to generate OMMs for a scene. OMMs require enough free VRAM to get generated and, thus, their generation is dependant on enough VRAM being available. Disabling OMMs also releases the generated OMMs. Therefore, if you want to double check performance impact ON/OFF, it is advised to simply disable OMMs being bound via [rtx.opacityMicromap.enableBinding](../RtxOptions.md) so that they are not release in the process.

How a mesh gets its OMM:
- A mesh asks for an OMM once the request filter (`rtx.opacityMicromap.buildRequests`) has seen it on enough frames. Its texel footprints are computed on the frames that draw it, a budget of triangles per frame at a time.
- With `rtx.opacityMicromap.building.adaptiveSubdivision` the subdivision level is the one at which micro-triangles are about one opacity texel across, up to `rtx.opacityMicromap.building.subdivisionLevel`.
- A mesh whose 4-state OMM would be larger than `rtx.opacityMicromap.cache.maxItemSizeMB` gets a lower level. The level stays high enough that `conservativeEstimation.minValidOMMTrianglesInMeshPercentage` of its triangles need at most `conservativeEstimation.maxTexelTapsPerMicroTriangle` texel taps per micro-triangle, because a mesh below that is rejected. Only a mesh that the whole OMM budget could never hold at that level goes lower. These rules are in `src/dxvk/rtx_render/rtx_omm_coverage_rules.h`.
- With `rtx.opacityMicromap.building.minMaxBake.enable` (off by default) the bake uses a min/max copy of the opacity texture, see below. 4-state OMMs then get at most level `rtx.opacityMicromap.building.minMaxBake.maxSubdivisionLevel`, and none of them is rejected for its texel taps.
- The bake queue is ordered by triangle count, smallest first. It spends `rtx.opacityMicromap.building.maxMicroTrianglesToBakeMillionPerSecond` per second, weighted by texel taps and texture size. The request that has waited longest (60 frames or more) gets half of each frame's budget first, so a large mesh finishes even while new small meshes keep arriving.
- A request waits in the queue as long as the instance it is baked from exists. When that instance goes away, other instances with the same OMM ask again (`rtx.opacityMicromap.rerequestLostMicromaps`). Evictions only free OMMs that hold memory.
- The `[OmmCoverage]` log line (with `rtx.profile.detailedLogging`) gives the alpha-tested triangles by stage, so a log shows which of these steps holds coverage back.

## Baking from a min/max copy of the texture

The bake decides for every micro-triangle whether all texels under it are transparent, all are opaque, or neither ("unknown", which rays alpha test). Reading all these texels is most of its cost, although most micro-triangles lie in an even area. With `rtx.opacityMicromap.building.minMaxBake.enable`:

1. Remix builds a copy of the opacity texture once. Its first level holds the lowest and highest opacity of every 4x4 texels, and every further level merges 2x2 cells, down to one cell. The copy of a 2048x2048 texture has 0.67 MiB. All copies together hold at most 32 MiB, and one is released about two seconds after the last bake that used it.
2. The bake tests the four micro-triangles that share a parent (eight in a 2-state OMM) against at most nine cells, then each of them alone. When the cells are all transparent or all opaque, so are the texels.
3. A micro-triangle the cells cannot settle is baked from its texels as without the copy. Its state is the same.
4. A micro-triangle with more texels than `conservativeEstimation.maxTexelTapsPerMicroTriangle` is unknown without the copy. With it, up to 64 finer cells are tested. This is why a lower subdivision level works: each level less needs a quarter of the bake work and memory.

Level 6 is a trade. It leaves more of each triangle to the alpha test than level 8, but far more triangles get an OMM at all. Raise `minMaxBake.maxSubdivisionLevel` when a scene is fully covered and memory is left.

A mesh is baked without the copy when the copy cannot bound its opacity: ray portals (two textures), opacity that depends on the texture's color (color and emissive blend modes), alpha tests other than always, never, greater and greater or equal, mirrored or bordered address modes, repeating textures whose size is no power of two, and textures with float opacity. Split billboards also keep the normal bake.

`rtx.opacityMicromap.building.minMaxBake.check` bakes everything both ways and logs `[OmmMinMaxCheck]` every 300 frames. `different` and `contradicted` must be 0. The rules both the shaders and the unit test use are in `src/dxvk/shaders/rtx/pass/opacity_micromap/opacity_chain_shared.h`.

## Authoring advice

To take the best advantage of OMMs, author your assets considering following:
- Make transparent regions of assets resolve to opacity of 0 (i.e. fully transparent).
- Reuse UVs across triangles so that a same OMM can apply to multiple triangles in a geometry. Repeating textures are your friend. This reduces OMM build times and runtime memory cost.
- Avoid thin triangles.
- Avoid generating triangles with very high frequency of opaque and transparent regions changing back and forth across a triangle (i.e. a mesh in a high density fence, but represented with only few triangles). In such cases, tesselate your geometry further to lower the opacity frequency within a triangle. OMMs in Remix are generated roughly at up to 256x256 microtriangles per triangle. It is important that a good portion of such microtriangles correspond to fully transparent regions. If the underlying opacity for a triangle has a higher frequency of opaque and transparent features than the 256x256 and microtriangles cover areas that are both opaque and transparent, such microtriangles will be marked as non-transparent. In that case, there will be no speed up since the geometry is essentially treated as opaque by the driver. Therefore, make sure your geometry is tessellated enough such that opaque/transparent regions appear at a frequency lower than that and, preferably, end up with multiple neighboring microtriangles falling into the same opaque/transparent category.

Caveats:
- Similar to other instance tracking cases in Remix, the runtime hashes OMM signatures and uses the hashes to differentiate among the OMMs. However, although it's rarely the case, but should two OMMs hash collide they will be treated as equal. This will result in an incorrect OMM being bound for a triangle and, thus, having wrong opacity cutouts being applied. In that case, a triangle can appear transparent in areas where it should be opaque. If that happens, tag such texture as [rtx.opacityMicromapIgnoreTextures](../RtxOptions.md) to avoid generating OMMs for them and report this as an issue on github.
## GPUs without VK_EXT_opacity_micromap

Hardware OMMs need the `VK_EXT_opacity_micromap` Vulkan extension, which current AMD and Intel drivers do not expose. On such GPUs Remix can use software OMMs instead: the micromaps are baked the same way, kept in GPU buffers, and the ray tracing shaders look up a hit's micro-triangle there before they run the alpha test. Transparent micro-triangles are then skipped without a texture read, and opaque ones are accepted without one. The image is the same as with hardware OMMs.

- Turn on [rtx.alphaBake.softwareOmmAuto](../RtxOptions.md) ("Software Micromaps Without the Extension" in the Opacity Micromap section of the Remix menu). It does nothing on GPUs that have the extension.
- It uses visibility (shadow) rays and the primary/PSR rays. The other software OMM options in Opacity Micromap Diagnostics add more ray types (`rtx.alphaBake.softwareOmmResolveSkipIndirect`, `rtx.alphaBake.softwareOmmTraversal`). They cost time on NVIDIA and have not been measured on other GPUs yet.
- Software OMMs use the same VRAM budget as hardware OMMs ([rtx.opacityMicromap.cache.maxVidmemSizePercentage](../RtxOptions.md)).
- The `[SoftOmm]` log lines report the stores every 300 frames. `rtx.alphaBake.softwareOmmCounters` adds per-pass counts of how many candidates the lookup resolved.
- To try it on a GPU with the extension, set `rtx.alphaBake.softwareOmmSimulateNoExtension = True` and restart.
