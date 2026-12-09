# Path Tracing: Performance — ghosting, slow accumulation and rare-bounce darkening

Investigation of "Path Tracing: Performance: ghosting and slow accumulation" (open after the blotch fix:
NRD anti-lag and history tuning, darkening in rare-bounce areas, unclamped disocclusions). Code read on `origin/dev`
`e79177d6bc1`. No GPU run backs any number here except the offline model in
`scripts/check_sharc_deposit_bias.py`. Everything below needs the in-game A/B at the end.

The "blotch fix" is the state dev already has: `rtx.ptPerformance.reducedDenoiser` defaults off, because without
NRD's pre-pass blur the rare bright bounces of dark areas stayed as blotches.

## How performance mode feeds the temporal filters

Two paths, chosen by the upscaler:

| Path | Who filters | What performance mode changes |
| :-- | :-- | :-- |
| DLSS Ray Reconstruction (NVIDIA default) | RR | Sparse rendering at `samplingRate` 0.228 (at 2227x1238), so each pixel is shaded on average every 4.4 frames and RR fills the rest. NRD does not run. |
| NRD (DLSS-SR, FSR, XeSS, TAA-U, native; every AMD and Intel GPU) | One combined ReLAX instance (`combinedDenoiser` on) | Direct and indirect light are added in demodulation and denoised together by the `DirectAndIndirectLight` instance. |

The combined ReLAX instance takes the "Finetuned" indirect settings (`setRelaxPresetSettings`, non-direct branch):
anti-firefly on, pre-pass blur 50 px, fast history 3 frames (diffuse) and 6 (specular), fast-history clamp at
3 sigma, NRD's default anti-lag (acceleration 0.3, reset 0.5, sigma scales 4.5 / 0.5), history fix 2 frames.
Its history length is adaptive (`NrdSettings::updateAdaptiveAccumulation`): `ceil(500 ms / frame time)`, at least 15
frames. Separate denoising uses 250 ms for direct light and 450 ms for indirect light with the same 15-frame floor.

## Findings

### F1. Direct light inherits a 2x longer history in the combined instance (ghosting)

With separate denoisers direct light keeps 250 ms of history (Finetuned direct: fast history 1 frame). In the combined
instance it keeps 500 ms and a 3-frame fast history, so shadows of moving objects, muzzle flashes, flickering lights
and the player's own shadow trail about twice as long. This is the documented price of `combinedDenoiser`, and
it is the largest ghosting source on the NRD path.

### F2. The 15-frame floor stretches history in time at low frame rates (ghosting)

Performance mode is what Auto selects on the weaker GPUs, so it runs at the lowest frame rates. The floor wins below
30 fps:

| Frame rate | Combined (500 ms target) | Direct, separate (250 ms target) |
| :-- | :-- | :-- |
| 60 fps | 30 frames = 500 ms | 15 frames = 250 ms |
| 30 fps | 15 frames = 500 ms | 15 frames = 500 ms |
| 20 fps | 15 frames = 750 ms | 15 frames = 750 ms |
| 15 fps | 15 frames = 1000 ms | 15 frames = 1000 ms |

At 20 fps the combined instance trails 1.5x and direct light 3x its target time.

### F3. ReLAX anti-firefly removes the energy of rare bright samples from the history (darkening)

ReLAX's anti-firefly (`RELAX_AntiFirefly.cs.hlsl`, `runRCRS`) replaces a pixel brighter than every neighbour in its
3x3 with the brightest neighbour. It runs after history clamping and writes `Permanent::DIFF_ILLUM_PREV` and
`SPEC_ILLUM_PREV` (`Relax_DiffuseSpecular.hpp`), the history the next frame accumulates on. A rare bounce (a pixel
whose indirect ray found the one sunlit patch, or a cache miss that reached a light) is exactly such an isolated
bright pixel, so its excess is removed every frame and never accumulates. The area settles darker than the converged
path-traced value. The Finetuned preset comment already says it "just kills all the energy when using probabilistic
sampling". Performance mode makes these samples more frequent: one bounce, a cache miss that takes one light sample,
and with combined denoising the direct light samples share the same filter.

### F4. The SHARC deposit limit pins rare-bounce cells near a fixed fraction (darkening)

Performance mode takes indirect light from SHARC. `sharcDepositCeiling` (`sharc_update.slangh`) limits every deposit
to `max(maxDepositRatio * cellMean, minDepositCeiling)` (defaults 20 and 2), where `cellMean` is the cell's own
resolved value. The limit feeds back on itself: if a cell receives a bright sample R with probability p, its mean m
settles where `m = p * min(R, max(20 m, 2))`. While `20 p < 1` the `20 m` branch cannot sustain itself, so the cell
settles near `p * min(R, 2)` whatever R is. Any cell whose bright samples are rarer than one in 20 deposits is
pinned to the ceiling, and rooms lit only by bounce light through a door or window are exactly those cells.

`scripts/check_sharc_deposit_bias.py` models one cell (4 deposits a frame, 8-frame average, R = 20):

| p | ratio 20, ceiling 2 (default) | ratio 20, ceiling 8 | ratio 100, ceiling 2 | no limit |
| :-- | :-- | :-- | :-- | :-- |
| 0.10 | 1.00 of true | 1.00 | 1.03 | 1.03 |
| 0.05 | 0.31 | 0.66 | 1.03 | 1.05 |
| 0.02 | 0.12 | 0.47 | 0.67 | 1.13 |
| 0.01 | 0.12 | 0.46 | 0.35 | 1.16 |

How much this shows in game depends on R in frame units. Inside a dark interior the exposure is high, so a sunlit
patch seen through a gap is bright in frame units and is cut to 2. This applies wherever SHARC runs, not only in
performance mode, but performance mode leans on the cache hardest (one bounce, then the cache).

The `rtx.sharc.minSampleCount` description said thin cells were left out of the limit. The code holds them to the
absolute ceiling instead. The description now says so.

### F5. Disocclusions under sparse rendering start from one shaded pixel in four (slow accumulation, RR path)

With RR and sparse rendering, a newly revealed pixel is shaded only when the blue-noise mask picks it (22.8% of
frames at the reference resolution, more at lower resolutions), so a disocclusion has roughly a quarter of its pixels
shaded per frame and RR reconstructs the rest from neighbours with no history. That is the slow accumulation and
the smeared look behind moving objects and at screen edges while turning. The per-pixel rate texture
(`SparseRenderingPixelSamplingRate`) already supports a different rate per pixel, and demodulation scales by each
pixel's own rate, so shading disoccluded pixels at rate 1 is the natural fix. It needs a disocclusion test in
`active_pixel_sampling_rate.comp.slang` (reproject with the primary motion vector, compare with the previous frame's
primary position). The primary virtual motion vector is only written while NRD, RTXDI or ReSTIR GI run
(`writePrimaryVirtualMotionVector`), and the current position texture is aliased with PSR data, so binding them in
the sparse pass needs a resource-lifetime check on the GPU. Not implemented here (see the plan).

### F6. "Unclamped disocclusions" on the NRD path

ReLAX skips history clamping and anti-lag where the history is shorter than `historyFixFrameNum` + 1 (3 frames): the
pixel takes the responsive history, blurred by the history-fix pass. That is NRD's design, and the pre-pass blur
(kept on by the blotch fix) is what stops a single bright sample there from becoming a blotch. Nothing on the NRD
side is a bug. On the RR path the same complaint is F5. Two existing settings cover what is left:
`rtx.rayreconstruction.enableDisocclusionMaskBlur` (off) and, for NRD, `rtx.ptPerformance.reducedDenoiser` staying off.

### F7. Fast-history clamp width (ghosting against darkening)

The combined and indirect ReLAX instances clamp the long history into the fast history's mean ± 3 sigma (NRD's
default is 2). A wide box lets old lighting survive longer behind moving objects. A narrow one pulls rare bright
bounces down towards a fast history that mostly missed them, which is darkening again. This is a trade-off, not a
bug, so it is an A/B knob, not a default change.

## Ranked plan

| Rank | Issue | Fix | State |
| :-- | :-- | :-- | :-- |
| 1 | F4 SHARC pinning | A/B `rtx.sharc.maxDepositRatio` 100 or 0, or `minDepositCeiling` 8-16. If it helps without fireflies, raise the default in a follow-up. | Existing options. Descriptions corrected. Offline model added. |
| 2 | F3 anti-firefly darkening | `rtx.ptPerformance.denoiserSkipAntiFirefly` turns NRD anti-firefly off for the primary instances in performance mode. | Implemented, default off. |
| 3 | F1 combined history | A/B `rtx.ptPerformance.combinedDenoiser` off (exists). If the cost is acceptable on the low presets, flip it. | Existing option. |
| 4 | F2 low-fps floor | `rtx.ptPerformance.denoiserHistoryMs` caps the primary instances' history in time and lowers the floor to `denoiserMinHistoryFrames` (8, never at or below the fast history). | Implemented, default 0 (off). |
| 5 | F7 clamp width | `rtx.ptPerformance.denoiserFastHistoryClampSigma` (0 keeps 3 in ReLAX). | Implemented, default 0 (off). |
| 6 | F5 sparse disocclusions | Shade disoccluded pixels at rate 1 in the sparse sampling-rate pass. Needs GPU validation of the inputs it would bind. | Designed, not implemented. |

Every implemented change is CPU-side NRD settings applied to copies at `nrd::SetDenoiserSettings`
(`NRDContext::applyPtPerformanceHistorySettings`), like `reducedDenoiser`. No shader changed, and with the new
options at their defaults NRD receives exactly the settings it received before.

## In-game A/B

Use an NRD path for ranks 2 to 5: set the upscaler to DLSS (not Ray Reconstruction), FSR or TAA-U, with
Path Tracing: Performance on (Medium or Low preset). The options are in the developer menu under
Path Tracing: Performance, "Volumetrics and Denoising". Watch `denoiserHistoryTuned=` and `separateDenoisers=` in the
`[SceneStats]` line.

1. Rare-bounce darkening (ranks 1, 2). Stand inside a dark interior lit only through a doorway or window by the sun
   (a ruined house with a hole in the roof works well). Take screenshots after standing still for 5 s:
   - baseline;
   - `rtx.sharc.maxDepositRatio` = 100, then 0;
   - `rtx.sharc.minDepositCeiling` = 8;
   - `rtx.ptPerformance.denoiserSkipAntiFirefly` on;
   - reference: a few seconds of `rtx.useDenoiserReferenceMode` with performance mode off, for the converged
     image.
   Expect the bounce-lit walls and floor to brighten towards the reference. Look for new fireflies or boiling
   specks on walls in shade, especially with the ratio at 0.
2. Ghosting (ranks 3, 4, 5). Strafe past a lamp or an NPC so its shadow moves across a wall, and fire a weapon in a
   dark room (muzzle-flash light). Compare:
   - baseline;
   - `combinedDenoiser` off;
   - `denoiserHistoryMs` = 250 (then 150), at a low frame rate (cap with the game or a heavy scene, 20-30 fps);
   - `denoiserFastHistoryClampSigma` = 2, then 1.5.
   Expect shorter trails behind the shadow and a faster fade of the muzzle light. Note the noise each adds on flat
   walls in shade, and the GPU time of the NRD stage for `combinedDenoiser` off.
3. RR path (rank 6, before any implementation). With Ray Reconstruction on, turn quickly and walk past door frames.
   Raise `rtx.ptPerformance.samplingRate` from 0.228 to 0.35 and 0.5: if the smear at the revealed edges shrinks
   clearly, rank 6 is worth implementing.
