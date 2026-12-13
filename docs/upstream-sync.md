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
| `715255f3170` | 12-08 | Two use-after-free VRAM bugs | take | Crash fixes in accel and scene managers. Small. |
| `7ee7768344d` | 12-08 | Raw-file entries in asset packages skipped | taken → `6ab73772b48` | Avoids an assert on USD layers in packages. Small. |
| `715255f3170` | 12-08 | Two use-after-free VRAM bugs | taken → `521bb5de9ac` | Crash fixes in accel and scene managers. Small. Our dynamic BLAS retirement also covers the retained scene's geometry (`RetainedScene::freeUnusedGeometry`), which upstream does not have. The pooled-BLAS tracking on frames without instances is ported with the empty-frame clear on `port/20261210-bucket-cache-v2`. |
| `7ee7768344d` | 12-08 | Raw-file entries in asset packages skipped | take | Avoids an assert on USD layers in packages. Small. |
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
| `3526ce7e4cd` | 12-03 | Bucket cache not cleared on every removal | take | CPU cost on instance removal. Small. |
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
| `763e04c9b33` | 11-30 | Motion vectors for displaced POM surfaces | take | Small, two shaders. |
| `0836e6f1749` | 11-30 | TLAS without ALLOW_UPDATE | covered | Already so: our TLAS sets ALLOW_UPDATE only with `rtx.accel.tlasRefit` (default on), which refits the TLAS and needs it. With the option off the flag is not set. Recorded on `port/20261210-host-visible-chunk-size`. |
| `4d26122a04a` | 11-29 | Less allocated unused VRAM | taken → `a228cdb0e98` | DXVK allocator chunk sizing. Small; measure VRAM. |
| `763e04c9b33` | 11-30 | Motion vectors for displaced POM surfaces | covered (SCCR mode only) | Covered only in SCCR mode (`rtx.displacement.mode` = SCCR, the default): our SCCR depth offset (`rtx.displacement.enableDepthOffset`, default on) already writes depth and motion vectors at the relief point, and its distance divides by the parallax frame's own height rate, which is upstream's `pomHeightRate` fix. RaymarchPOM and QuadtreePOM, which upstream's fix targets, still write depth and motion at the mesh here. Upstream's change repairs its `pomRayDistance` from `878b12bc5` (not ported); the raymarch return-value change is dead code here, since only SCCR reads the hit depth. Unlike upstream, which keeps linear view Z at the mesh hit (its passes invert it to get the virtual hit distance), we also move linear view Z to the relief point; a later port of upstream's PSR or reconstruction code must not assume mesh-depth view Z. Recorded on `port/20261210-pom-motion-vectors`. |
| `0836e6f1749` | 11-30 | TLAS without ALLOW_UPDATE | take | We rebuild the TLAS every frame anyway. Trivial; check VRAM. |
| `4d26122a04a` | 11-29 | Less allocated unused VRAM | take | DXVK allocator chunk sizing. Small; measure VRAM. |
| `2341b1cc0b4` | 11-26 | Eye reflectivity option | taken → `c7eed7702db` | Same default (0.04), so no visible change. Taken; our material specular level still scales it. |
| `ff593712569` | 11-26 | Skinned mesh templates in host memory | maybe | VRAM for replacement skinned meshes; measure. |
| `f4efb1f258f` | 11-24 | Continuation ray precision from surface hits | take | Self-intersection far from the origin. Our resolver differs; 1 day. |
| `953eaf13608` | 11-23 | Dissolve cutout for alpha-blended surfaces | maybe | With `a7ae74674`. |
| `da24666752a` | 11-23 | Per-frame CPU lookup optimizations | taken → `316a30166ac` | Draw call cache index and bucket walk; the light conversion cache went into our `GameLights`. Legacy material defaults and OMM request statistics already had our own caches (value-compared defaults, `rtx.ommIncrementalBookkeeping`). |
| `6e161d22b2a` | 11-23 | Particle picking: push constant bank, clear buffer | maybe | With particle picking (`a0be2f7c3`). |
| `34e5d79c7b8` | 11-23 | Particle id buffer initial population | maybe | With `a0be2f7c3`. |
| `1b1c24bf787` | 11-20 | GPU and CPU crashes under VRAM pressure and invalid input | taken in parts → `4eedfcd18e0` (OMM, geometry), `2b419dd6a03` (queue, present), `8ea58a3ab23` (upscalers), `bc64fc649bf` (RTX IO), `131ec3d329b` (D3D9, API input), `1b18e6edc4b` (bridge) | Upstream BLAS pinning and unchanged-path dynamic BLAS tracking not taken: covered by `rtx.ommHoldBoundMicromaps`, `rtx.mergedBlasNoRefitOfOmmBlas` and `rtx.trackDynamicBlasOnChange`. |
| `fbde127dd16` | 11-20 | Diffusion profile SSS on view-model geometry | take | First-person hands. Small. |
| `1b1c24bf787` | 11-20 | GPU and CPU crashes under VRAM pressure and invalid input | take | 42 files across D3D9, bridge and DXVK. Split into parts. 2-3 days. |
| `fbde127dd16` | 11-20 | Diffusion profile SSS on view-model geometry | taken → `01b582b5850` | First-person hands. Taken; the view-model surface flag uses texture-flags bit 22 like upstream, so bits 19-21 stay free for upstream's `alphaBlendDissolve` field (`953eaf13608`) if it is ported later. |
| `01327cae7df` | 11-20 | Particle picking IDs snapshotted with geometry | maybe | With `a0be2f7c3`. |
| `a3d5ced12ba` | 11-19 | Texture streaming budget lookups and readback | partly taken → `f7b60638b83` | Settled-texture skip, cached mip limits, host-cached readback and upload sizing are taken. The mip history change under memory pressure is not: it let textures off screen keep memory that visible ones needed. Our relocation of draining textures still visits settled textures. |
| `3476e758c7a` | 11-13 | Particle birth masks | maybe | API struct needs an id in our range; 33 files. |
| `f7ab4643922` | 11-19 | Lock-free RtxOption reads on the draw path | maybe | Our option system differs. Profile our per-draw option reads first. |
| `eefaa978332` | 11-19 | GPU-instanced draw position with merged BLAS | have equivalent | `268fb5b240e` (2026-10-28) already writes the transform address into the merged bucket's copies of the geometry (`BlasBucket::tryAddInstance`), never into the shared `BlasEntry::buildGeometries`, and the per-geometry BLAS build clears a stale address. |
| `1554d27b993` | 11-18 | MathLib compile fix | skip | Ours compiles. |
| `f99c7ddf3d6` | 11-18 | Bridge and thread pool critical sections, 64 command buffers | take | Bridge games' CPU cost. Half a day to 1 day. |

Takes, grouped for porting, with an effort guess:
- Translated world space motion vectors and NRD matrices: `4046a839b60`, `113461bae0d`, `78c26b74505`, `ab919f7e5c2`, `8533ecde818`, `5d6e1408687`. 1-2 days.
- VRAM pressure crash fixes: `1b1c24bf787`, `715255f3170`, `ed6755759df`, `4d26122a04a`, `0836e6f1749`. 3-4 days.
- Acceleration structures: `eefaa978332`, `34d14756ebb`, `3526ce7e4cd`, `d5e548ac0e0`. 1 day.
- Shading fixes: `f4efb1f258f`, `763e04c9b33`, `a85ca176f64`, `fbde127dd16`, `2341b1cc0b4`. 2 days.
- Frame generation artifacts: `c0302866b6b`. 1 day.
- CPU cost: `da24666752a`, `a3d5ced12ba`, `f99c7ddf3d6`. 2 days.
- Hitches and crashes: `0fd0dec77ef`, `5367af62e4c`, `7ee7768344d`. 1.5 days.
- Tools and docs: `effdcd19ef8`, `702890be460`, `3cecc1c672c`. 1 day.

Last reviewed: `ac8b95871`.
