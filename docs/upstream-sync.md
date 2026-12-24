# Upstream review log

Remix Plus never rebases onto `upstream` (NVIDIAGameWorks/dxvk-remix `main`). Once a month, review the upstream commits since the last-reviewed commit and record the review here. Policy: `AGENTS.md`, Upstream Policy.

How to review:
1. `git fetch upstream`, then `git log <last-reviewed>..upstream/main`.
2. Give every commit one row with a verdict and a one-line reason: **take** (port it), **skip**, or **maybe** (decide later, say what would decide it).
3. Port each take on its own branch, one feature at a time, after the license check. Fill in the port commit when it lands.
4. Add a section per review: the date, the commit range, and the table. End the file with the next last-reviewed commit.

Pass 1 used **idea** for what is now **maybe**, and its takes were cherry-picked with `-x`.

## Pass 1: 2026-10-03, `b474e56b0..324aba8f8` (15 commits)

| Upstream | Date | Subject | Decision | Notes |
| --- | --- | --- | --- | --- |
| `ec8132d67` | 09-21 | Windows on Arm build instructions | skip | ARM |
| `94ec487e2` | 09-22 | RTXIO arm64 binaries | skip | ARM |
| `273376713` | 09-22 | REMIX-5768 camera turns when swapping Remix menus | take → `78a832ca1` | Bridge DirectInput hook; helps D3D9 bridge games, not API hosts. AGENTS.md conflict: kept both. |
| `84acb5227` | 09-22 | REMIX-5178 eyes in virtual instances | take → `697b56c25` | Clean. New debug view 52 (Eye Regions), no clash with fork indices. |
| `2ccdd8212` | 09-22 | Medium test image export fix | skip | Test harness |
| `6da218ee8` | 09-23 | REMIX-5137 fallback light volumetric radiance scale | take → `8526d7618` | Clean, new option with GUI. |
| `c7d3aae50` | 09-29 | Image test metrics as post-warmup averages | skip | Test harness |
| `923c61528` | 09-29 | REMIX-4964 reduced VRAM (RTXDI, FG, PSR) | take → `0b2886492` + `ccace60d0` | Include conflict in `rtx_resources.cpp`. `m_rtxdiReservoirBuffer` is now an `AliasedBuffer`: light BVH binding adapted (`ccace60d0`). With gradients off (RR + no ReSTIR GI) RTXDI uses 2 reservoir pages; light BVH select reads and writes its own pixel in page 0, which is safe. |
| `5229c042a` | 09-29 | DLSS-NR on Windows-on-Arm | skip | ARM |
| `271925bee` | 09-30 | REMIX-4964 dead RR code, GBuffer/decal refactor, NEE cleanup | idea | 391-line `geometry_resolver.slangh` rewrite collides with fork GBuffer work (split stages, decals, PSR). Revisit when the renderer split touches the resolver. |
| `9d98e3283` | 09-30 | arm64ec API shim on WoA | skip | ARM |
| `d65fdf029` | 10-01 | ARM64 / ARM64EC GitHub artifacts | skip | CI |
| `11abe8361` | 10-01 | Output installation in GitHub workflow | skip | CI |
| `e048263db` | 10-02 | Sparse rendering: obsolete options, defaults, composite/RTXDI toggle fixes | idea | Fixes are wanted but it removes options and touches RTXDI temporal/spatial reuse next to the light BVH. Port after an in-game check that sparse rendering is used at all. |
| `324aba8f8` | 10-02 | RTXIO bump for arm64 | skip | ARM |

## Between passes: SHaRC only

The SHaRC work compared upstream's `303c81336` (SHaRC 1.8.3 integration), `90d74fbe1` and `8ce1b446f` with ours and ported them by hand (`bd59552f1` .. `90da7c67f`). The rest of the range was not reviewed.

## Between passes: DLSS Frame Generation preset, 2026-10-26

Ported by hand: the DLFG Lite half of `09808cc70` (its DLSS-NR half was ported earlier), the frame generation labels of `97355c1a1` (the DLSS-NR renames were not taken; the menu keeps its own names), and `c1a891bf8` (pipeline-handle race and command-list recycle order; the duplicate acquire wait was already fixed by `616df3dc2`). The rest of the range was not reviewed.

## Between passes: bridge correctness, 2026-10-29

Ported by hand: `3f75d648b` (bridge query completion, shared heap upload snapshots and allocator, present teardown). It corrects `8bbf141e6`, upstream's copy of our bridge transport work, which we already had in our own form. Not taken: the module bridge read position publish, the `consumeResponse` split and the bridge app tests (see the changelog entry). The rest of the range was not reviewed.

## Between passes: incremental bindless buffer descriptors, 2026-11-02

Take: `89257d282` (merge `9dd9b9398`, REMIX-6230), ported by hand in "Bindless buffer table: updates follow the changed slots". Kept from upstream: the slot list in `RetainedBufferTable`, `PendingSlotQueues`, `BindlessBufferMirror` and the unit tests. Different from upstream: registered buffers pin their backing, because a full-buffer write would otherwise rename a table buffer behind the mirror. `rtx.trackBindlessResourcesOnChange` stays, the failed-allocation recovery stays instead of a throw, and retired buffers need no snapshot resource. Measured gain: pending. The rest of the range was not reviewed.

## Between passes: material texture transforms, 2026-11-02

Ported by hand: `c5f0f8e7d` (merge `cf83c0514`), in "Material texture scale, offset, rotation and scroll". USD and MDL attribute names match upstream. Different from upstream: the API gets a new chained struct, `remixapi_MaterialInfoTextureTransformEXT`, because existing structs keep their layout, and the bridge does not forward it. The new constants enter the material hash only with a non-default value, because that hash is the default API material key. The controls stay on `RtSurface`, so retained scene transform updates keep them. The legacy surface record follows the scroll. A scrolling surface never gets a micromap, even with `rtx.opacityMicromap.buildRequests.enableAnimatedInstances`. Billboards use the new tangents only when a material control changes their UV axes, and beams apply the transform only when a material control is set, so other draws stay bit-identical. Not taken: the `(u, v, 1, 1)` padding in billboard and micromap footprint texcoords, which changes draws with a non-zero third matrix column, and the `animationTimeSeconds` helper, which is a refactor.

## Starting point, 2026-10-15

- `upstream/main` is at `029602f83` (2026-10-15).
- Last reviewed: `324aba8f8` (2026-10-02). `324aba8f8..029602f83` is 51 commits, not yet reviewed, apart from the three SHaRC commits above.

## Pass 2: 2026-10-29, `324aba8f8..0ba9973fd` (51 commits)

Ports land on four branches: fix/20261029-upstream-small-fixes, fix/20261029-upstream-rtxdi-best-light, fix/20261029-upstream-sparse-fixes and fix/20261029-upstream-crash-fixes. feat/20261029-upstream-sparse-autorate changes the sparse rendering rates and waits for a decision.

| Upstream | Date | Subject | Decision | Notes |
| --- | --- | --- | --- | --- |
| `e048263db` | 10-02 | Sparse rendering: obsolete options, defaults, composite/RTXDI toggles | taken earlier | Ported with the composite work (`8818ea230`). |
| `c4165bc3b` | 10-05 | Several improvements, optimizations and fixes | partly taken | The alpha blend 1/rate brightness fix is on fix/20261029-upstream-sparse-fixes. Maybe: the single-launch PSR resolve and the split Integrate NEE variants, which collide with our G-buffer split. |
| `ca4d79cac` | 10-06 | Sparse rendering: compact G-buffer | skip | We compact with our own active pixel list. |
| `d34850313` | 10-06 | Restructure instance identification | skip | The D3D9 v2 frontend has its own draw identity. |
| `303c81336` | 10-07 | SHaRC 1.8.3 integration | taken earlier | Hand port `bd59552f1` .. `90da7c67f`. |
| `4b31eac40` | 10-07 | Credits: Pal Mezei | take | fix/20261029-upstream-small-fixes. |
| `6fe1548b3` | 10-09 | Runtime RtxOption namespaces | maybe | 2k lines in the option system. Decide together with `5ff24bc34`. |
| `5ff24bc34` | 10-09 | Per-GPU graphics preset overrides | maybe | 3k lines. Useful for our presets, but needs `6fe1548b3`. |
| `a45396e36` | 10-09 | RTX Spark Auto defaults | skip | ARM64 hardware. |
| `90d74fbe1` | 10-11 | Cache sampling roughness behind transparent surfaces | taken earlier | `bd59552f1`. |
| `e675d2ef5` | 10-12 | Drag speed after Alt+Tab | take | fix/20261029-upstream-small-fixes. |
| `8ce1b446f` | 10-12 | SHaRC update records by preset | taken earlier | `bd59552f1`. |
| `0618cab63` | 10-12 | RTXDI spatial reuse per-pixel offsets | take | fix/20261029-upstream-rtxdi-best-light. |
| `51fef8423` | 10-12 | HDRemix publishing | skip | Packaging. |
| `e14940d58` | 10-13 | Sparse rendering auto parametrization | take, split | Fixes on fix/20261029-upstream-sparse-fixes; the rate scaling and the sparse-aware alpha search on feat/20261029-upstream-sparse-autorate (user decision). Its edit of RtxdiApplicationBridge.slangh (NVIDIA notice) is redone as a wrapper in rtxdi_application_bridge_ext.slangh. The sky probe option is not taken. |
| `ebf5cb8a8` | 10-13 | Release publishing CI | skip | CI. |
| `9919be380` | 10-13 | Shader optimization pass | partly taken | The alpha blend part with the composite work (`8818ea230`). Maybe: the rest (NRC resolve, integrate indirect, skinning). |
| `8459d80f6` | 10-13 | Comment rules in the style guide | skip | Our AGENTS.md has its own. |
| `a04738df3` | 10-13 | Bridge: x64 server fallback | skip | Only matters for ARM64 installs. |
| `57bba448d` | 10-13 | Bridge: server's Remix API init status | maybe | Helps API hosts through the bridge; check with the bridge rework. |
| `92dd62632` | 10-13 | Move publishing doc | skip | Docs. |
| `a9747db5a` | 10-13 | Nsight capture on arm64ec | skip | ARM. |
| `ab9575cb2` | 10-13 | CreateMesh refactor | skip | Refactor only. |
| `ec3146421` | 10-14 | Minimum driver 616.92 | skip | Would refuse to start on older drivers for no feature we use. |
| `196e02a88` | 10-14 | AGENTS.md refresh | skip | Docs. |
| `b205e8799` | 10-15 | Particle spawn normal normalization | take | fix/20261029-upstream-small-fixes. |
| `415d612ae` | 10-15 | Sky cube helpers moved | skip | Refactor only. |
| `3af4a39b7` | 10-16 | Sparse volumetrics on primary hits off by default | take, decision | Default flip on feat/20261029-upstream-sparse-autorate. |
| `92f79132c` | 10-16 | View distance mode for noise-free primary blend | maybe | A new view distance mode; port when a game asks for it. |
| `09808cc70` | 10-16 | DLSS NR update and DLFG Lite | taken earlier | 10-26. |
| `8d418d455` | 10-16 | arm64 package readme | skip | ARM. |
| `273a023f5` | 10-16 | Per-game SHaRC voxel size | skip | Our SHaRC options differ (`rtx.sharc.*`); set it in a game's config if wanted. |
| `9344b88d0` | 10-21 | Surface material index refactor | skip | Refactor only. |
| `97355c1a1` | 10-21 | DLSS NR / FG preset labels | taken earlier | Frame generation labels only (10-26). |
| `c8a654180` | 10-21 | Secret replacements after merges | take | fix/20261029-upstream-small-fixes. |
| `c5f0f8e7d` | 10-21 | Texture transform attributes in the material API | taken 11-02 | feat/20261102-upstream-texture-scroll. See the section below. |
| `ff38fdb93` | 10-22 | SHaRC firefly clamp 100 | skip | Our SHaRC clamps with `rtx.sharc.maxDepositRatio` (20); try 100 in a game config before changing the default. |
| `8bbf141e6` | 10-19 | Bridge per-frame IPC cost | have equivalent | Our own bridge rework (A3a sent-state cache, A4 non-blocking queries, the transport changes) covers it; the options and `d3d9_sent_state.h` are already in the trunk. |
| `da9aeaa35` | 10-20 | SetConfigVariable option mutex | take | fix/20261029-upstream-small-fixes, with its credits line. |
| `b6fc4386f` | 10-23 | Packman bootstrap 8.7.0 | skip | Packaging; take when a package needs it. |
| `c1a891bf8` | 10-26 | Pipeline-handle race, command-list recycle | taken earlier | 10-26. |
| `3f75d648b` | 10-23 | Bridge: D3D9 synchronization and bounded upload memory | maybe, high | Correctness fixes for `8bbf141e6` (query completion, upload ownership, present teardown). 2.4k lines over our bridge transport changes; needs a bridge build and 32-bit game tests. Next bridge task. |
| `eada2cb93` | 10-26 | Eye material on view models | maybe | Medium port (instance manager, eye shader); next pass. |
| `c57f4644c` | 10-27 | RTXDI best light fixes, RTXDI pin 639c99f | take | fix/20261029-upstream-rtxdi-best-light. The SDK stays unmodified; the jitter option is not added. |
| `54b144a0b` | 10-12 | HL2RTX startup responsiveness | maybe | Async NGX init and deferred workers; touches startup paths we changed. |
| `da72af6b3` | 10-27 | GPU trace skill | skip | Agent tooling. |
| `8f8ac5771` | 10-27 | HdRemix AOV outputs | skip | HdRemix. |
| `8e2dd3931` | 10-27 | Register count reductions | taken earlier | Bit-identical parts on 10-29; the rest changes images. |
| `ca69e0453` | 10-28 | Eyes under the free camera | take | fix/20261029-upstream-small-fixes. |
| `0384d427d` | 10-28 | Painkiller crash fixes | take | fix/20261029-upstream-crash-fixes, without the bone staging change, which our D3D9 path already covers. |
| `6d1b3eab3` | 10-28 | First-hit decals before cached inline PSR | skip | Builds on upstream's first-hit decal resolve before inline PSR (`geometryResolverResolveDecalBeforePSR`), which our G-buffer does not have. |

## Pass 3: 2026-11-18, `0ba9973fd..3ec3592eb` (52 commits)

Ports land on feat/20261118-upstream-ports, one commit each. Commits marked "taken earlier" or "have equivalent" were already on the trunk in our own form.

| Upstream | Date | Subject | Decision | Notes |
| --- | --- | --- | --- | --- |
| `59e78479d` | 10-30 | Skinned frozen poses and crowd motion vectors | maybe | Old-path draw call cache code. Take only if a game on the legacy lane shows frozen poses. |
| `89257d282` | 10-30 | Incremental bindless buffer descriptors | taken earlier | 11-02, see the section above. |
| `35a52d5ca` | 11-02 | DLSS-RR best-light override removed | taken → `c21df0e13` | Changes the image under DLSS-RR. |
| `d22f9608c` | 11-02 | RTXDI pin c04c1de, NVBUGS 7020086 workaround | taken → `71e4d2f78` | Pin move of the unmodified submodule. Not `dc8eb03`, which needs `b92ba2404`. Possibly the same driver fault as the one `9969d7d2d` works around in the integrate indirect kernel; untested. |
| `f9dfbae8c` | 11-02 | Color inversion post effect | skip | RemixFX covers post effects. |
| `f963a4455` | 11-02 | Bridge MultiplyTransform and state block capture | taken → `18ac2acb6` | MultiplyTransform stays unrecorded in state blocks, as in our runtime (upstream DXVK behavior). The sent-state cache forgets the transform. |
| `766c0cacf` | 11-03 | Nearest magnification for texture grid thumbnails | have equivalent | `b3a06e461`. |
| `82927c101` | 11-03 | Decals with PSR and ray-traced render targets | skip | Builds on upstream's first-hit decal resolve, which our G-buffer does not have. |
| `5331681a2` | 10-26 | Live camera emission and material opacity | skip | Port when a game needs it. |
| `f04d7182d` | 11-04 | API skinning tuple stride | have equivalent | Our own identical fix. |
| `634daa831` | 11-04 | Private meson subdirs | skip | No private subdirs here. |
| `8b31054d4` | 10-26 | Render-target camera motion reprojection | skip | Port with `5331681a2` if needed. |
| `98ea39bdb` | 11-04 | Skip API draws during capture | skip | Opposite of our design: we capture API meshes by key. Check that GH:671's crash does not reproduce. |
| `1541c0fd2` | 10-31 | Particle collision velocity | taken → `a80a1802c` | With its credits line. The AGENTS.md changes are not taken. |
| `4ea991be3` | 11-04 | Version-sized interface copy | taken → `4938c3870` | Mechanism only, with our version table (0.1000.x and 1.x). Upstream's 0.x patch rule does not apply to API 1.0. Runtime and bridge client. |
| `b3cdaca9c` | 11-04 | No refit of a pooled BLAS built with OMMs | have equivalent | `PooledBlas::hasOmm` and `rtx.mergedBlasNoRefitOfOmmBlas`. |
| `55a9cf1ce` | 11-06 | DLSS-NR image tests | skip | CI. |
| `d3327ae0c` | 11-06 | Point instancer upload savings | maybe | Small gain on top of our diffed uploads; only for mods with large point instancers. |
| `f6d7b2cbe` | 10-10 | Bridge volume texture lock pitches | have equivalent | Already on the trunk. |
| `bb2ea8b7c` | 11-06 | Surface-area particle spawn distribution | maybe | API struct needs an id in our range. |
| `10b605850` | 11-06 | Bridge server opts out of power throttling | taken → `35a644381` | |
| `b1f1618b0` | 11-06 | Eye reflections, eye whites, parallax | maybe | With `eada2cb93`; HL2-family value. |
| `6809bb070` | 11-09 | API: any 0.x patch, 0.6.3 clients | skip | Upstream's 0.x line; we reject 0.6.x. |
| `6c552c53a` | 11-09 | Per-emitter particle screen size | maybe | We have only the global `rtx.particles.minScreenSize`. |
| `a0be2f7c3` | 11-09 | Particle emitter picking | maybe | API struct needs an id in our range. |
| `63845ae64` | 11-09 | AGENTS.md documentation guidance | skip | Docs. |
| `62f5d63a5` | 11-09 | Bridge launch argument checks | have equivalent | Our server already checks them. |
| `4af259dfa` | 11-09 | Pending USD capture requests | maybe | Quality of life. |
| `878b12bc5` | 11-09 | Water simulation and water POM silhouettes | maybe | Multi-day port across the resolver and our slim variants. |
| `693b787e2` | 11-10 | Frame-rate-independent particle drag | taken → `c873399ae` | With its unit test. Our evolve pass has no rejected-spawn early-out. `documentation/particle-drag.md` is not taken. |
| `159afc39b` | 11-10 | External presenter frame latency | taken → `2f7f66763` | |
| `27d1fdedd` | 11-10 | Queued particle emitters across instance compaction | maybe | Check against retained-scene instance lifetimes first. |
| `07f5c6b37` | 11-10 | G-buffer screenshot skips unallocated subsurface buffers | taken → `d507e504d` | |
| `33ef09e0e` | 11-10 | No-swapchain handling | taken, split | The D3D9 swapchain half was already in `d5fa4e2a5`; the DLFG presenter half → `29faeb2c0`. |
| `28ca08bee` | 11-10 | Bounded unordered resolve rays at translucent surfaces | skip | Reverted upstream by `6163b6ca4`. |
| `62c1a5452` | 11-11 | USDG mesh packages | maybe | Port when mods ship `.usdg`. |
| `a7ae74674` | 11-12 | Alpha-blend dissolve | maybe | Touches alpha state, OMM and the opaque material shader; needs a preset decision. Not its ImGui file moves. |
| `b92ba2404` | 11-13 | Compact RTXDI reservoirs, sparse-aware reuse | maybe | Its own project, with `ca4d79cac` re-evaluated first. Needs RTXDI pin `dc8eb03`. |
| `bca249fcf` | 11-13 | USDG converter finalization | maybe | With `62c1a5452`. |
| `c1afa7110` | 11-14 | USDG descriptor transfer | maybe | With `62c1a5452`. |
| `6163b6ca4` | 11-16 | Revert of `28ca08bee` | skip | |
| `f04dd6d20` | 11-02 | SHaRC anisotropic roughness clamp | have equivalent | Our PR #160. |
| `9a0817a8b` | 11-02 | SHaRC duplicate slider | have equivalent | Our PR #162. |
| `2fcd29fbc` | 11-13 | SHaRC High preset update record target 65536 | maybe | Compare with our `rtx.sharc.*` preset values. |
| `32f5aa4e6` | 11-16 | SHaRC comment tidy, goldens | skip | Comments and test images. |
| `ef58374dc` | 11-13 | Visible-set dump for out-of-process tools | maybe | Rewrites the instance manager's debug output; useful for tooling. |
| `1f949b810` | 11-16 | Shader compile metric | skip | CI. |
| `e26315c91` | 11-09 | Hand-written NoSave keys kept when saving a layer | maybe | Our config layers touch the same file. |
| `d84321535` | 11-16 | Dissolve noise | maybe | With `a7ae74674`. |
| `8fc80e27f` | 11-17 | Color grading after the local tonemapper | skip | We replaced the tonemapper. |
| `22f4acb08` | 11-17 | VRAM robustness phase 0 | maybe | Take the fault injection and fallback counters as a test tool for our pressure levels. |
| `c45f785d4` | 11-17 | Experimental GPU-resident scene for API hosts | skip | A separate opt-in path; our retained scene covers all hosts. Design input for API v-next naming and stable slots. |


## Pass 4: 2026-12-10, `3ec3592eb..ac8b95871` (78 commits)

Review only; nothing is ported yet. Six commits appear twice or three times on different merge paths (the sparse rendering blue-noise change); the duplicates share their original's verdict.

| Upstream | Date | Subject | Decision | Notes |
| --- | --- | --- | --- | --- |
| `bb049623461` | 12-09 | Opaque geometry flags kept on dissolving instances | maybe | With the dissolve ports (`a7ae74674`, `953eaf13608`); fixes their code. |
| `b78718f9c26` | 12-09 | Crash reporting consent without the handler | maybe | Only if our builds turn Sentry reporting on (`enable_sentry`). |
| `25d06ac671c` | 12-09 | Remix API 0.7: texture handles, generated mesh handles, UV bounds, API sky layers | skip | Upstream's 0.x API line; we are on 1.x. Design input for texture handles and sky layers. |
| `583c6e246c5` | 12-09 | Declined crash report keeps session data | maybe | With `b78718f9c26`. |
| `c0302866b6b` | 12-09 | Frame generation artifacts (DLFG) | take | DLFG ships here. Touches the G-buffer bindings and motion output, about 1 day. |
| `59b29bd4763` | 12-09 | USDG: copy graph input dependencies | maybe | With the USDG ports (`62c1a5452`). |
| `5367af62e4c` | 12-09 | Map-load crash: graph slots allocated up front | taken → `3bf6ca1f3ad` | Dangling graph pointer on teardown; we run Remix Logic graphs. Has a unit test. Half a day. |
| `c7f4035f5ea` | 12-09 | Volumetric environment light over the upper hemisphere | maybe | Changes froxel lighting; compare with the NUMOS sky feeding volumetrics first. |
| `96fccda79f1` | 12-08 | USDG converter drops empty packages | maybe | With the USDG ports. |
| `5d6e1408687` | 12-08 | GPU camera test on main, goldens | take | With `4046a839b60` (its test). |
| `8533ecde818` | 12-04 | GPU test for primary hit reprojection and linear view Z | take | With `4046a839b60` (its test). |
| `effdcd19ef8` | 12-08 | Auto preset uses the GPU Vulkan renders on | take | Hybrid laptops get the iGPU's preset. Upstream moved the logic to `rtx_gpu_profile.*`, which we lack; port the selection only. Half a day. |
| `78c26b74505` | 12-03 | NRD linear view Z in translated world space, reset after skipped frames | take | Large open worlds far from the origin. With `4046a839b60`. |
| `ab919f7e5c2` | 11-30 | NRD view matrices relative to the camera | take | fp32 camera delta error far from the origin. Small. With `4046a839b60`. |
| `113461bae0d` | 12-07 | Two-sum comment | take | With `4046a839b60`. |
| `4046a839b60` | 12-02 | Motion vectors in translated world space | take | False motion near the eye far from the world origin. Check against our `rtx.worldOrigin` rebase. Group of 6 commits, 1-2 days. |
| `6a14cd21bb1` | 12-08 | Per-emitter subframe particle spawning | maybe | Particle quality; decide with the particle work. |
| `7ee7768344d` | 12-08 | Raw-file entries in asset packages skipped | taken → `6ab73772b48` | Avoids an assert on USD layers in packages. Small. |
| `715255f3170` | 12-08 | Two use-after-free VRAM bugs | taken → `521bb5de9ac` | Crash fixes in accel and scene managers. Small. Our dynamic BLAS retirement also covers the retained scene's geometry (`RetainedScene::freeUnusedGeometry`), which upstream does not have. The pooled-BLAS tracking on frames without instances is ported with the empty-frame clear on `port/20261210-bucket-cache-v2`. |
| `723d90d6c4c` | 12-08 | AGENTS.md personal-information rule | skip | Upstream's agent docs. |
| `d5e548ac0e0` | 12-07 | Changing geometry kept out of merged BLASes | taken → `ae5204d7682` | As a window on our volatility split, `rtx.accel.volatileGeometryFrames` (default off), not a new bucket key; our young clusters cover upstream's new-geometry window. Not measured yet. |
| `3cecc1c672c` | 12-07 | Docs for targeting invisible meshes | take | Docs and .ogn text for four components we have. Trivial. |
| `702890be460` | 12-07 | Nsight Graphics capture fixes, debug shader compilation | take | Dev tooling. Meson and `compile_shaders.py` conflicts likely. Half a day. |
| `07bdf667b7d` | 12-07 | Crash reports on next launch without Crashpad | maybe | With `b78718f9c26`. |
| `02a4bde765b` | 12-05 | Rigid mesh splitting in USDG | maybe | With the USDG ports; touches `usd_mesh_importer`. |
| `44def211995` | 12-04 | Retained Lights API | skip | Upstream 0.x API; our persistent lights cover it. Design input. |
| `ca63f889d4f` | 12-04 | Exclude depth-enabled quads from sky rasterization | maybe | Port when a D3D9 game shows the bug. |
| `0a997bfa317` | 12-04 | Point instancers culled in one dispatch | maybe | With `cc6360063b9` and `d3327ae0c`; only for mods with large point instancers. |
| `34d14756ebb` | 12-01 | Point instancer motion vectors, two missing barriers | taken → `d3c70ede61c` | Applies without `cc6360063b9`. Taken: our full-skip fast path reuses the batches, so their previous transform is refreshed at dispatch; surface buffer access bits. The TLAS barrier already had accel writes here. |
| `cc6360063b9` | 12-04 | Point instancer transforms stay on the GPU | maybe | See `0a997bfa317`. |
| `0659b252c99` | 12-04 | LF through .gitattributes | skip | We keep each file's line endings. |
| `cd89701e25a` | 12-04 | Render-target camera ray cone through screens | maybe | Needs the render-target camera (`5331681a2`/`8b31054d4`, skipped). |
| `acf9e488ae3` | 12-04 | Internal AGENTS.md for MRs | skip | Upstream process. |
| `16fa6a0e2fe` | 12-04 | Shader prewarm in image tests | skip | CI. |
| `3526ce7e4cd` | 12-03 | Bucket cache not cleared on every removal | taken → `4a22b74411b` | Removal already invalidated only its bucket here. Taken: hidden members dirty their bucket, and frames without instances run the full `AccelManager::clear()` after tracking the pooled BLASes (`trackBlases`, the empty-frame part of `715255f3170`), which also drops the TLASes so ray tracing skips those frames. |
| `cd297ca79e7` | 12-03 | SHaRC/NRC query at thin-opaque primary hits | maybe | Foliage shimmer; 44 files, option off by default. Compare with our SHaRC changes first. |
| `0fd0dec77ef` | 12-03 | G-buffer compile hitches missed by prewarming | take | Hitches. Our shader variants differ, so about 1 day. |
| `03a40407efc` | 12-03 | Own compacted BLAS for large static meshes | maybe | VRAM; compare with our BLAS pooling and measure. |
| `2b67b9fed38` | 12-03 | Texture streaming heuristics by pixel count | maybe | 19 files; compare with our streaming and VRAM pressure levels. |
| `ed6755759df` | 12-02 | Instance, surface, TLAS buffers freed on clear | taken → `daeb7334fbd` | VRAM after level changes. Small. |
| `9a4ee406b58` | 12-02 | Sparse rendering: feedback | maybe | Part of the blue-noise activity change (`65c7ce3ed14`). |
| `b7982913c3c` | 12-02 | WHITE_NOISE_OVERRIDE removed | maybe | Part of `65c7ce3ed14`. |
| `e286d5a0374` | 12-02 | Sparse rendering comments | maybe | Part of `65c7ce3ed14`. |
| `ebd9968b05b` | 12-01 | Sparse rendering comment | maybe | Part of `65c7ce3ed14`. |
| `65c7ce3ed14` | 12-01 | Sparse rendering blue-noise activity test | maybe | Decide with `e048263db` (pass 1): only if sparse rendering is used. |
| `90ede8a5c47` | 12-02 | Sky dimmed behind particles, not additive ones | maybe | Visual change across the resolver; check against the NUMOS sky in game. |
| `6c7d7948e20` | 12-02 | RTXIO 39557084 | maybe | Check with the OpenRemix RTX IO work before moving our pin. |
| `b1258e194d1` | 12-02 | USD library with AOVs | skip | Hydra test app. |
| `e7cff6e2e24` | 12-02 | (duplicate of `9a4ee406b58`) | maybe | Same change on another merge path. |
| `f62f3f93319` | 12-02 | (duplicate of `b7982913c3c`) | maybe | Same change on another merge path. |
| `3ac1059c84f` | 12-02 | (duplicate of `e286d5a0374`) | maybe | Same change on another merge path. |
| `90f959f632d` | 12-01 | (duplicate of `ebd9968b05b`) | maybe | Same change on another merge path. |
| `1a36acc7cef` | 12-01 | (duplicate of `65c7ce3ed14`) | maybe | Same change on another merge path. |
| `ba98a58d389` | 12-01 | GPU shader perf CI test | skip | CI. |
| `e4f79974b66` | 12-02 | Copilot review instructions | skip | Upstream process. |
| `483d1d65a78` | 12-01 | Single-bone skinning baked into static instances | maybe | Perf for replacement assets; 16 files. Measure on a mod that uses it. |
| `bbb852a462a` | 12-01 | (duplicate of `ebd9968b05b`) | maybe | Same change on another merge path. |
| `45913fcab19` | 12-01 | (duplicate of `65c7ce3ed14`) | maybe | Same change on another merge path. |
| `a85ca176f64` | 12-01 | Subsurface rays commit alpha-tested hits | taken → `6bc41aa2656` | RTXCR shading fix, one file. Taken as is; the comment no longer names upstream's dissolve option, which we do not have. |
| `0836e6f1749` | 11-30 | TLAS without ALLOW_UPDATE | covered | Already so: our TLAS sets ALLOW_UPDATE only with `rtx.accel.tlasRefit` (default on), which refits the TLAS and needs it. With the option off the flag is not set. Recorded on `port/20261210-host-visible-chunk-size`. |
| `4d26122a04a` | 11-29 | Less allocated unused VRAM | taken → `a228cdb0e98` | DXVK allocator chunk sizing. Small; measure VRAM. |
| `763e04c9b33` | 11-30 | Motion vectors for displaced POM surfaces | covered (SCCR mode only) | Covered only in SCCR mode (`rtx.displacement.mode` = SCCR, the default): our SCCR depth offset (`rtx.displacement.enableDepthOffset`, default on) already writes depth and motion vectors at the relief point, and its distance divides by the parallax frame's own height rate, which is upstream's `pomHeightRate` fix. RaymarchPOM and QuadtreePOM, which upstream's fix targets, still write depth and motion at the mesh here. Upstream's change repairs its `pomRayDistance` from `878b12bc5` (not ported); the raymarch return-value change is dead code here, since only SCCR reads the hit depth. Unlike upstream, which keeps linear view Z at the mesh hit (its passes invert it to get the virtual hit distance), we also move linear view Z to the relief point; a later port of upstream's PSR or reconstruction code must not assume mesh-depth view Z. Recorded on `port/20261210-pom-motion-vectors`. |
| `2341b1cc0b4` | 11-26 | Eye reflectivity option | taken → `c7eed7702db` | Same default (0.04), so no visible change. Taken; our material specular level still scales it. |
| `ff593712569` | 11-26 | Skinned mesh templates in host memory | maybe | VRAM for replacement skinned meshes; measure. |
| `f4efb1f258f` | 11-24 | Continuation ray precision from surface hits | taken → `e11285ccbd9` | Self-intersection far from the origin. Taken, adapted: also in the raster-first-hit loop; off in the TraceRay G-buffer passes while the software OMM resolve skip is on; flag in free payload bits. |
| `953eaf13608` | 11-23 | Dissolve cutout for alpha-blended surfaces | maybe | With `a7ae74674`. |
| `da24666752a` | 11-23 | Per-frame CPU lookup optimizations | taken → `316a30166ac` | Draw call cache index and bucket walk; the light conversion cache went into our `GameLights`. Legacy material defaults and OMM request statistics already had our own caches (value-compared defaults, `rtx.ommIncrementalBookkeeping`). |
| `6e161d22b2a` | 11-23 | Particle picking: push constant bank, clear buffer | maybe | With particle picking (`a0be2f7c3`). |
| `34e5d79c7b8` | 11-23 | Particle id buffer initial population | maybe | With `a0be2f7c3`. |
| `1b1c24bf787` | 11-20 | GPU and CPU crashes under VRAM pressure and invalid input | taken in parts → `4eedfcd18e0` (OMM, geometry), `2b419dd6a03` (queue, present), `8ea58a3ab23` (upscalers), `bc64fc649bf` (RTX IO), `131ec3d329b` (D3D9, API input), `1b18e6edc4b` (bridge) | Upstream BLAS pinning and unchanged-path dynamic BLAS tracking not taken: covered by `rtx.ommHoldBoundMicromaps`, `rtx.mergedBlasNoRefitOfOmmBlas` and `rtx.trackDynamicBlasOnChange`. |
| `fbde127dd16` | 11-20 | Diffusion profile SSS on view-model geometry | taken → `01b582b5850` | First-person hands. Taken; the view-model surface flag uses texture-flags bit 22 like upstream, so bits 19-21 stay free for upstream's `alphaBlendDissolve` field (`953eaf13608`) if it is ported later. |
| `01327cae7df` | 11-20 | Particle picking IDs snapshotted with geometry | maybe | With `a0be2f7c3`. |
| `a3d5ced12ba` | 11-19 | Texture streaming budget lookups and readback | partly taken → `f7b60638b83` | Settled-texture skip, cached mip limits, host-cached readback and upload sizing are taken. The mip history change under memory pressure is not: it let textures off screen keep memory that visible ones needed. Our relocation of draining textures still visits settled textures. |
| `3476e758c7a` | 11-13 | Particle birth masks | maybe | API struct needs an id in our range; 33 files. |
| `f7ab4643922` | 11-19 | Lock-free RtxOption reads on the draw path | maybe | Our option system differs. Profile our per-draw option reads first. |
| `eefaa978332` | 11-19 | GPU-instanced draw position with merged BLAS | have equivalent | `268fb5b240e` (2026-10-28) already writes the transform address into the merged bucket's copies of the geometry (`BlasBucket::tryAddInstance`), never into the shared `BlasEntry::buildGeometries`, and the per-geometry BLAS build clears a stale address. |
| `1554d27b993` | 11-18 | MathLib compile fix | skip | Ours compiles. |
| `f99c7ddf3d6` | 11-18 | Bridge and thread pool critical sections, 64 command buffers | taken → `94e2952b5b6` | LightMutex on our global client bridge mutex and the IPC writer channel; thread pool polls and padding; 64 command buffers. The d3d9_device.cpp setter half was already covered by our `SetterLock`. |

Takes, grouped for porting, with an effort guess:
- Translated world space motion vectors and NRD matrices: `4046a839b60`, `113461bae0d`, `78c26b74505`, `ab919f7e5c2`, `8533ecde818`, `5d6e1408687`. 1-2 days.
- VRAM pressure crash fixes: `1b1c24bf787`, `715255f3170`, `ed6755759df`, `4d26122a04a`, `0836e6f1749`. 3-4 days.
- Acceleration structures: `eefaa978332`, `34d14756ebb`, `3526ce7e4cd`, `d5e548ac0e0`. 1 day.
- Shading fixes: `f4efb1f258f`, `763e04c9b33`, `a85ca176f64`, `fbde127dd16`, `2341b1cc0b4`. 2 days.
- Frame generation artifacts: `c0302866b6b`. 1 day.
- CPU cost: `da24666752a`, `a3d5ced12ba`, `f99c7ddf3d6`. 2 days.
- Hitches and crashes: `0fd0dec77ef`, `5367af62e4c`, `7ee7768344d`. 1.5 days.
- Tools and docs: `effdcd19ef8`, `702890be460`, `3cecc1c672c`. 1 day.

## Pass 5: 2026-12-22, `ac8b95871..a437ee8c7` (34 commits)

The branches named here are pull requests of their own. "In parts" means that the rest does not apply here or waits for the reason given.

| Upstream | Date | Subject | Decision | Notes |
| --- | --- | --- | --- | --- |
| `ac50e03b2ee` | 12-17 | PSR miss counts shared radiance twice | taken → PR #153 | Our resolver had the same bug. No other in-place accumulation of this kind in `algorithm/` or `pass/`. |
| `17d81d12533` | 12-15 | RR guides: no refraction guide on rough refraction | taken → PR #157 | Our Ray Reconstruction guides behind refraction did not test how much the surface normals vary. |
| `1689afa9c95` | 12-12 | Unbiased blue noise tests | taken in parts → PR #157 | With `65c7ce3ed14`. The activity test made the High, Medium and Low presets 0.7, 1.3 and 2.7 % too bright. The general sampler change is a separate, smaller gain. |
| `63e281adc06` | 12-18 | Water simulation and POM silhouette fixes, indirect sky through a medium | taken in parts → PR #147 | Only the `integrator_indirect.slangh` hunk. The rest fixes `878b12bc5`, which we do not have. |
| `4a121594d35` | 12-16 | Simpler particle surface lookup | taken in parts → PR #157 | Shader half only. We have no `src/usd-plugins/usdg`, so the Tracy fix does not apply. |
| `46e4ceb8a1e` | 12-14 | RTXDI history for API lights recreated under one handle | own fix → PR #154 | We already kept the history on an update, but lost a light that was destroyed and created again in one frame, because our destroys are queued. |
| `0ae9e35afe8` | 12-11 | Importance-driven sparse rendering | maybe | 58 files, about 9,600 lines, off by default upstream. Good idea, wrong shape for us. Prototype first; decided by an equal-rate side-by-side. |
| `b978eeddaf1` | 12-17 | Colour before transparency guide for RR | maybe | We feed nothing like it. Helps path-traced particles only, not raster particles. Own project, 4-6 days, decided by a prototype on heavy smoke. |
| `0e4591d7bc8` | 12-14 | Eye texture motion in motion vectors | maybe | Same ghosting here, but only with `rtx.eye.enable` (off by default). Port with the eye group (`eada2cb93`, `b1f1618b0`) when a Source engine game is tested. 1-1.5 days. |
| `a9c00ab88d9` | 12-18 | A light can exclude player or view model from its shadows | maybe | We lack it. `ignoreViewModel` is something else (the light skips the view model). Needs our own API struct. Decided by a host wanting it, such as a headlamp or a wrist light. 1-1.5 days. |
| `d589532fc39` | 12-10 | Render-target camera motion precision, screen-space render targets | maybe | Motion half fixes `8b31054d4`, which we skipped. Screen-space half adds a D3D9 feature we lack. Decided by a game with projected render-target textures. |
| `a6ef4a65ec0` | 12-16 | View distance mode 3 fix | skip | We have modes 0-2 only (`shaders/rtx/pass/view_distance_args.h:26-28`). Goes with `92f79132c`. |
| `9e2af3dacf7` | 12-15 | POM silhouettes behind translucency, depth scale | skip | We use SCCR and have none of these options. Goes with `878b12bc5`. |
| `a5894ee531d` | 12-18 | Water disturbance API | skip | We have no water simulation. Goes with `878b12bc5`. |
| `30ba63b461f` | 12-10 | Replacement mesh BLAS instancing, one BLAS per set of geometry flags | take in parts | New to us: own BLAS for every replacement mesh, per-flag BLASes, static at once. We share the BLASes of repeated meshes from 1000 triangles up. Measure our own options first. Reading it exposed wrong solid and cutout flags in our shared BLASes, fixed in PR #157. |
| `363152230d0` | 12-11 | AGENTS.md wording, CLAUDE.md removed | skip | Upstream's own instructions. |
| `1971a97e4df` | 12-11 | Deferred initialization of replacement data | take in parts | The shorter load covers only baked USDG meshes, which we cannot read. Take the shared video memory copy and the safe RTX IO release. The rest waits for USDG (`62c1a5452`). |
| `f664a3e9fc8` | 12-11 | Video memory stability on resolution and DLSS changes | first half taken → PR #154 | We switch the upscaler instead of lowering the DLSS quality mode. The second half, freeing the old render targets before a resize, follows PR #140. |
| `9db40d7d136` | 12-15 | Capture disabled when its folder is not writable | taken → PR #154 | As a warning in the log and the menu. Capture stays available, so a wrong answer from a virtual file system cannot take it away. |
| `7027894bea3` | 12-15 | First BLAS builds of replacements spread over frames | take in parts | The planner and the admission step, without the GeometryInitializer it is built on. After `30ba63b461f`. Off by default under our rules. |
| `d4181f42f38` | 12-15 | Stable device unit tests | take in parts | Take `RtxTextureManager::onDestroy`, which breaks a reference cycle we have. Our unit tests create no device, so the test guard has no user yet. |
| `0a20353fc41` | 12-16 | Test releases its GPU buffers before shutdown | skip | Fixes a budget test we do not have. |
| `5c4ce634377` | 12-16 | Use-after-free of player and view model instances | have equivalent | We remove a dying instance from both lists in the function every destroy path uses (`rtx_instance_manager.cpp:738-744`). We cannot hit it. |
| `9eb53033f29` | 12-16 | Render buffer release cleanup | skip | Without the renames, what is left is one null check in a development-only path. |
| `b5376509ad9` | 12-16 | Clean exit | take | We leak the whole device at every shutdown. |
| `938fb1e524a` | 12-17 | No shader prewarming in unit tests | skip | Only matters for tests that create a device. Take it with the first such test. |
| `4fb16690ed1` | 12-17 | Packaged shaders | maybe | Would shrink the DLL a lot, but costs start-up time and RAM. Decided by measuring both. |
| `c578b9ac062` | 12-17 | RTX IO 0.6.39757578, works on Windows 10 again | skip | We still pin package version 7 (`packman-external.xml:21`) and never took `6c7d7948e20`. If our pin moves, go straight to this version. |
| `f044dbafcd4` | 12-21 | Texture loader thread stops after one failure | taken → PR #154 | We had the bug in one more thread, the RTX IO one. |
| `c9ec19027e9` | 12-10 | Remix API 0.7.1: config layer functions | take in parts | We have a richer version (`CreateConfigLayer`, `SetConfigLayerBlends`, `DestroyConfigLayer`), and its side fixes. Missing: the bridge does not forward them. |
| `0b6956b5d3e` | 12-14 | Create API textures from pixels in memory | skip | We have `CreateTexture` with host import, and the bridge forwards it. Mip generation at run time would be the only new part. |
| `6eb94f8c4ef` | 12-15 | Update memory texture regions in batches | skip | Our `UpdateTexture` (`public/include/remix/remix_c.h:1684`, `rtx_remix_api.cpp:5298`) also handles partial mips and re-bakes opacity micromaps. Only the bridge gap remains, see `c9ec19027e9`. |
| `728699bcba5` | 12-17 | Read resolved options; keep start-up and NoSave writes | taken in parts → PR #154 | We have `GetConfigValue`. Taken: the fixes around option writes. |
| `376a41285bb` | 12-10 | An integration sets its own Sentry tags | skip | We never upload crash reports (`src/util/util_sentry.cpp:136-140`, `docs/CHANGELOG.md:2595`). |

The **maybe** rows of the earlier passes, decided again:

| Upstream | Date | Subject | Decision | Notes |
| --- | --- | --- | --- | --- |
| `e26315c91` | 11-09 | Hand-written NoSave keys kept when saving a layer | taken → PR #154 | Every save from the menu deleted them, and comments and unknown lines too. |
| `bb049623461` | 12-09 | Opaque geometry flags kept on dissolving instances | own fix → PR #157 | We had the bug of the first hunk. The second hunk needs dissolve. |
| `57bba448d` | 10-13 | Bridge: server's Remix API init status | taken → PR #154 | We had the call through an empty function pointer. Before the first `Direct3DCreate9` our client still reports success, as hosts rely on that order. |
| `54b144a0b` | 10-12 | HL2RTX startup responsiveness | taken in parts → PR #154, PR #160 | Present through an external swapchain before the first frame: taken → PR #154. DLSS starts on a thread of its own in PR #160. |
| `ff593712569` | 11-26 | Skinned mesh templates in host memory | own version → PR #155 | Video memory for mods with many replaced characters. Its fix for a leak when memory runs out is taken → PR #154. |
| `22f4acb08` | 11-17 | VRAM robustness phase 0 | taken in parts → PR #156 | Failure injection as a test tool. Its NaN light checks are taken → PR #154. Not the Sentry and dialog parts. |
| `2b67b9fed38` | 12-03 | Texture streaming heuristics by pixel count | take | Better than our drop to the smallest mips. A project of its own. |
| `6a14cd21bb1` | 12-08 | Per-emitter subframe particle spawning | taken in parts → PR #157 | The random numbers only. |
| `65c7ce3ed14` | 12-01 | Sparse rendering blue-noise activity test | taken → PR #157 | High, Medium and Low turn sparse rendering on with Ray Reconstruction. With `1689afa9c95`. |
| `9a4ee406b58` | 12-02 | Sparse rendering: feedback | taken → PR #157 | Second half of `65c7ce3ed14`. |
| `b1f1618b0` | 11-06 | Eye reflections, eye whites, parallax | taken in parts → PR #157 | The sign of the eye normal and the height floor. The new parallax model stays with `eada2cb93`. |
| `cc6360063b9` | 12-04 | Point instancer transforms stay on the GPU | take in parts | We have the uploads solved. Left over: culled instances still point at a real BLAS. |
| `3f75d648b` | 10-23 | Bridge: D3D9 synchronization and bounded upload memory | skip for good | Already ported by hand on 2026-10-29. |
| `59e78479d` | 10-30 | Skinned frozen poses and crowd motion vectors | skip for good | Fixes the old D3D9 path, which we removed (`docs/CHANGELOG.md:2717-2725`). |
| `d3327ae0c` | 11-06 | Point instancer upload savings | skip for good | Have equivalent, on by default. Both uploads leave the GPU-written copies out (`rtx_accel_manager.cpp:4283`, `rtx_scene_manager.cpp:3779-3781`). |
| `0a997bfa317` | 12-04 | Point instancers culled in one dispatch | skip for good | Have equivalent, on by default: `rtx.pointInstancer.singleDispatch` (`rtx_point_instancer_system.h:155`). |
| `27d1fdedd` | 11-10 | Queued particle emitters across instance compaction | skip for good | Have equivalent: we resolve the emitter again when it spawns (`rtx_particle_system.cpp:895`). |
| `2fcd29fbc` | 11-13 | SHaRC High preset update record target 65536 | skip for good | Fixes a typo that we do not have. |
| `f7ab4643922` | 11-19 | Lock-free RtxOption reads on the draw path | skip for good | Have equivalent, on by default: `rtx.lockFreeScalarOptionReads` (`rtx_options.h`, `rtx_option.h:674-690`). |
| `03a40407efc` | 12-03 | Own compacted BLAS for large static meshes | skip for good | We have the mechanism (`rtx.compactStableBlas`, off by default). Whether to turn it on is part of `30ba63b461f`. |
| `cd89701e25a` | 12-04 | Render-target camera ray cone through screens | skip for good | Needs the render-target camera we skipped. |
| `6c7d7948e20` | 12-02 | RTXIO 39557084 | skip for good | Superseded by `c578b9ac062`. |
| `b78718f9c26` | 12-09 | Crash reporting consent without the handler | skip for good | We never upload crash reports. |
| `583c6e246c5` | 12-09 | Declined crash report keeps session data | skip for good | Same. |
| `07bdf667b7d` | 12-07 | Crash reports on next launch without Crashpad | skip for good | Same. |
| `b7982913c3c` | 12-02 | WHITE_NOISE_OVERRIDE removed | skip for good | Cleanup around `65c7ce3ed14`. No change in behaviour. |
| `e286d5a0374` | 12-02 | Sparse rendering comments | skip for good | Comments only. |
| `ebd9968b05b` | 12-01 | Sparse rendering comment | skip for good | Comment only. |
| `e7cff6e2e24` | 12-02 | (duplicate of `9a4ee406b58`) | skip for good | Same patch content (compared). |
| `f62f3f93319` | 12-02 | (duplicate of `b7982913c3c`) | skip for good | Same patch content (compared). |
| `3ac1059c84f` | 12-02 | (duplicate of `e286d5a0374`) | skip for good | Same patch content (compared). |
| `90f959f632d` | 12-01 | (duplicate of `ebd9968b05b`) | skip for good | Same patch content (compared). |
| `bbb852a462a` | 12-01 | (duplicate of `ebd9968b05b`) | skip for good | Same patch content (compared). |
| `1a36acc7cef` | 12-01 | (duplicate of `65c7ce3ed14`) | skip for good | Same patch content (compared). |
| `45913fcab19` | 12-01 | (duplicate of `65c7ce3ed14`) | skip for good | Same patch content (compared). |
| `4af259dfa` | 11-09 | Pending USD capture requests | own version → PR #162 | The menu and the log say why a capture is waiting. |
| `483d1d65a78` | 12-01 | Single-bone skinning baked into static instances | still maybe | CPU and GPU time for skinned replacements. 16 files that collide with our instance tracking. Measure on a mod that uses them. |
| `cd297ca79e7` | 12-03 | SHaRC/NRC query at thin-opaque primary hits | still maybe | Foliage shimmer. 44 files, about 2,100 lines, and our SHaRC is its own. A game with visible shimmer decides. |
| `90ede8a5c47` | 12-02 | Sky dimmed behind particles, not additive ones | still maybe | We already dim the sky at the primary hit (`src/dxvk/shaders/rtx/algorithm/geometry_resolver.slangh:2325`). Only the dome light sky added in the composite pass ignores particles. 19 files; write our own if a game shows it. |
| `c7f4035f5ea` | 12-09 | Volumetric environment light over the upper hemisphere | still maybe | Our volumetrics take no sky light. Not compared with haze v3, which has to come first. |
| `ca63f889d4f` | 12-04 | Exclude depth-enabled quads from sky rasterization | still maybe | We have no such code. Tiny. Write it new when a D3D9 game shows the bug. |
| `6c552c53a` | 11-09 | Per-emitter particle screen size | still maybe | We have only the global setting (`rtx_particle_system.h:207`). A mod author asking for it decides. |
| `bb2ea8b7c` | 11-06 | Surface-area particle spawn distribution | still maybe | We lack it. Needs an API struct id in our range. Best next particle feature after `6a14cd21bb1`. |
| `3476e758c7a` | 11-13 | Particle birth masks | still maybe | We lack it. 33 files. After `bb2ea8b7c`. |
| `eada2cb93` | 10-26 | Eye material on view models | still maybe | Source engine games only. With `0e4591d7bc8` when such a game is tested. |
| `a7ae74674` | 11-12 | Alpha-blend dissolve | still maybe | We have nothing like it. Needs a preset decision. 23 files, about 1,600 lines. |
| `d84321535` | 11-16 | Dissolve noise | still maybe | With `a7ae74674`. |
| `953eaf13608` | 11-23 | Dissolve cutout for alpha-blended surfaces | still maybe | With `a7ae74674`. |
| `6fe1548b3` | 10-09 | Runtime RtxOption namespaces | still maybe | Only useful for `5ff24bc34`. |
| `5ff24bc34` | 10-09 | Per-GPU graphics preset overrides | still maybe | 2.8k lines. A small version of our own may be cheaper. |
| `92f79132c` | 10-16 | View distance mode for noise-free primary blend | still maybe | A game asking for it. |
| `a0be2f7c3` | 11-09 | Particle emitter picking | still maybe | Editor feature. OpenToolkit wanting it decides. |
| `6e161d22b2a` | 11-23 | Particle picking: push constant bank, clear buffer | still maybe | With `a0be2f7c3`. |
| `34e5d79c7b8` | 11-23 | Particle id buffer initial population | still maybe | With `a0be2f7c3`. |
| `01327cae7df` | 11-20 | Particle picking IDs snapshotted with geometry | still maybe | With `a0be2f7c3`. |
| `878b12bc5` | 11-09 | Water simulation and water POM silhouettes | still maybe | 58 files, about 3,000 lines. A project of its own, or not at all. |
| `62c1a5452` | 11-11 | USDG mesh packages | still maybe | Load time gain only once mods ship `.usdg`. |
| `bca249fcf` | 11-13 | USDG converter finalization | still maybe | With `62c1a5452`. |
| `c1afa7110` | 11-14 | USDG descriptor transfer | still maybe | With `62c1a5452`. |
| `59b29bd4763` | 12-09 | USDG: copy graph input dependencies | still maybe | With `62c1a5452`. |
| `96fccda79f1` | 12-08 | USDG converter drops empty packages | still maybe | With `62c1a5452`. |
| `02a4bde765b` | 12-05 | Rigid mesh splitting in USDG | still maybe | With `62c1a5452`. |
| `b92ba2404` | 11-13 | Compact RTXDI reservoirs, sparse-aware reuse | still maybe | Its own project, after `ca4d79cac` is looked at again. |
| `ef58374dc` | 11-13 | Visible-set dump for out-of-process tools | still maybe | A tool that needs it. |

## Pass 6: 2026-12-24, `a437ee8c7..98b84ec85ec` (4 commits, 2 of them merges)

| Upstream | Date | Subject | Decision | Notes |
| --- | --- | --- | --- | --- |
| `8fe16f92ad3` | 12-22 | View models lit without the stretch of the perspective correction | taken, adapted | We had the bug. Our direct light evaluates the lobes in five places (before the shadow ray, in the split kernels and for the separate sun sample), so they share one helper. The detail normal of the second texture set follows the same frame. The change to the eye correction needs `eada2cb93`. |
| `74674a8a49d` | 12-22 | Position of the first-use guide | take | Small. `rtx.gui.firstUseGuideAnchor`, so that the guide does not cover a start-up logo. |

Last reviewed: `98b84ec85ec`.
