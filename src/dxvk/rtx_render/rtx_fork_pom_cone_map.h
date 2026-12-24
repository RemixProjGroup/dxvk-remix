/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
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
#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "rtx_common_object.h"
#include "rtx_derived_texture_cache.h"
#include "rtx_option.h"
#include "rtx_texture.h"
#include "../../util/thread.h"

namespace dxvk {
  class RtxContext;

  // Derived height+cone textures for the height maps of displaced materials (rtx.displacement.mode =
  // SCCR, pom_sccr.slangh). R is a copy of the height, every mip; G is the square root of the relaxed cone ratio
  // (GPU Gems 3 ch. 18) at mip 0, in UV per unit of depth. A material points at the derived texture from its
  // creation on, so the texture index never changes (preserved instances keep the index they were built with); until its cones are ready G is 0, which
  // the march reads as "take a linear step". Generation (pom_cone_generate.comp.slang) walks candidate rays only in a
  // small near field and finds every other texel's bound with a hierarchical search of a max-height pyramid. Square
  // power-of-two maps get coarse conservative cones (one per cell of 8x8 texels or more, pom_cone_coarse.comp.slang)
  // within a frame of their copy; generated tiles replace them as they finish. rtx.displacement.coneMap.quality =
  // CoarseOnly puts coarse cones back into every map, for comparison.
  // A map that no instance uses stays while there is room (DerivedTextureRules), and its cones come back from the disk
  // cache when it is made again.
  class PomConeMapManager : public CommonDeviceObject {
  public:
    explicit PomConeMapManager(DxvkDevice* device);
    ~PomConeMapManager();

    // What G of the derived textures holds (rtx.displacement.coneMap.quality). Full: generated cones, coarse ones until
    // a map's tiles are done. CoarseOnly: coarse cones in every map that allows them (square power-of-two maps of more
    // than one tile; the others keep G = 0, a linear march, as before generation), for comparing the two; generation,
    // cache reads and twin copies pause, and no coarse cone ever reaches the disk cache.
    enum class ConeQuality : uint32_t {
      Full,
      CoarseOnly
    };

    // The texture a material displaced with `height` should use; coneAvailable says whether it is a derived one.
    // totalHeight (displaceIn + displaceOut, in UV) sets the softened edges' slope in texels (softenSteepEdges); the
    // material that queues a map sets it.
    TextureRef resolveHeight(const TextureRef& height, bool displaced, bool& coneAvailable, float totalHeight = 0.0f);

    // Records the pending cone map work. Once per frame, after the frame's materials are created, before ray tracing.
    void update(RtxContext& ctx);

    // Changes when live (API) materials must be built again to resolve their height textures: the opt-in cone settings
    // changed (softenSteepEdges, smoothWallFaces, replacementTextures), SCCR was switched on or off while one of them
    // is on, or a replacement height that was not fully loaded at a material's build has loaded. It never changes
    // while those settings are off. SceneManager::prepareSceneData rebuilds the materials in place.
    uint32_t heightGeneration() const { return m_heightGeneration.load(); }

    // What is left to do, for the settings UI.
    struct Progress {
      uint32_t pendingMaps = 0;
      // Every derived texture, by what its G holds: finished cones (generated, read from the cache or copied from a
      // twin), coarse cones (a map waiting for generation, part way through it, or in CoarseOnly), or neither (G = 0
      // where no tile is generated yet: a linear march).
      uint32_t liveMaps = 0;
      uint32_t fullMaps = 0;
      uint32_t coarseMaps = 0;
      // Tiles of 64x64 still to generate, counting maps not started yet in full (a cache hit spares them).
      uint64_t tilesRemaining = 0;
      size_t derivedBytes = 0;
    };
    Progress progress();

    // CS thread. Maps dropped because nothing used them, and how many of them were made again soon after.
    void getDropCounts(uint64_t& drops, uint64_t& returns) const {
      drops = m_rules.drops();
      returns = m_rules.returns();
    }

    // Bake now: the next update generates every queued map at bakeTexelsPerFrame until the queue is empty. Called by
    // the settings UI from any thread. Not an option write: see bakeNow.
    void requestBake() {
      m_bakeRequested = true;
    }
    // A bake is running, or was requested and not yet seen by update.
    bool baking() const {
      return m_baking || m_bakeRequested;
    }

    // Every cone in G of every derived texture is conservative: coarse cones, or cones generated without a ray walk
    // (rayStepsPerCandidate = 0), or none. A march that leaves the field (shell-traced
    // self-shadows, SCCR_SHELL_MARCH_FLAG_CONSERVATIVE_CONES) may then take cone steps. As of the last update; after a
    // switch to CoarseOnly it turns true once the coarse pass has overwritten every map's generated cones.
    bool conesConservative() const {
      return m_conesConservative;
    }

    RTX_OPTION("rtx.displacement.coneMap", bool, enable, true,
               "SCCR: generates a combined height and cone texture for the height maps of displaced materials. Only in "
               "SCCR mode (rtx.displacement.mode = 3). The other modes use the source height textures and pay nothing.");
    RTX_OPTION("rtx.displacement.coneMap", ConeQuality, quality, ConeQuality::Full,
               "SCCR: which cones the march uses. 0 = Full: generated cones, with coarse cones until a map's generation "
               "is done. 1 = CoarseOnly, for comparison: every map gets coarse cones (one cone per 8x8 texels) and "
               "generation pauses. Maps that cannot have coarse cones (not square powers of two, or a single 64x64 "
               "tile) march linearly. Coarse cones are never written to the disk cache. Switching back to Full restores "
               "the generated cones from the disk cache, or resumes generation. Uses no extra memory.");
    RTX_OPTION("rtx.displacement.coneMap", uint32_t, maxResolution, 4096,
               "SCCR: height maps larger than this on either side get no cone map and are marched linearly.");
    RTX_OPTION("rtx.displacement.coneMap", uint32_t, generateTexelsPerFrame, 16384,
               "SCCR: the number of cone map texels generated per frame, in 64x64 tiles (at least one tile), so "
               "generation never stalls a frame. The default of 4 tiles generates a 2048x2048 map in 256 frames, about "
               "4 seconds at 60 fps. Each map is generated once (see rtx.displacement.coneMap.enableDiskCache), and the "
               "PomConeMaps GPU stage shows the cost. Until a map is generated, coarse cones let the cone march work "
               "anyway.");
    // Never written by the runtime. An option set from the render thread lands in the Derived layer, which outranks the
    // Remix Config layer the settings UI writes, so a reset there would mask every later press of the button.
    RTX_OPTION_FLAG("rtx.displacement.coneMap", bool, bakeNow, false, RtxOptionFlags::NoSave,
                    "SCCR: changing this from false to true starts a bake, as the Bake now button in the Displacement "
                    "settings does: every queued cone map is generated at rtx.displacement.coneMap.bakeTexelsPerFrame "
                    "until the queue is empty. Maps that come into view later use the normal budget. The runtime does "
                    "not reset it, so a host must set it back to false before requesting another bake. Not saved.");
    RTX_OPTION("rtx.displacement.coneMap", uint32_t, bakeTexelsPerFrame, 262144,
               "SCCR: the number of cone map texels generated per frame during a bake (Bake now, or "
               "rtx.displacement.coneMap.bakeNow), in 64x64 tiles. The default of 64 tiles generates a 2048x2048 map in "
               "16 frames, at a few ms of GPU time per frame. Work is split into short dispatches, so a bake cannot "
               "cause a GPU timeout.");
    RTX_OPTION("rtx.displacement.coneMap", uint32_t, nearRadius, 2,
               "SCCR: the radius in texels (1 to 32) of the near field, where cone generation walks each candidate ray "
               "(see rtx.displacement.coneMap.rayStepsPerCandidate). A larger radius widens the cones a little, which "
               "makes the march slightly faster, at a much higher generation cost. On maps that are not square powers "
               "of two, a window of at least 8 texels is used.");
    RTX_OPTION("rtx.displacement.coneMap", uint32_t, rayStepsPerCandidate, 4,
               "SCCR: how many one-texel steps cone generation walks along each near-field candidate ray (0 to 64) to "
               "find where it leaves the height field. Fewer steps give narrower cones and a slower march, but never "
               "wrong ones. 0 gives conservative cones (no point of the height field inside any cone), which generate "
               "fastest, need a few percent more march steps and also allow shell-traced self-shadows to use the cones. "
               "A change applies to maps generated afterwards.");
    RTX_OPTION("rtx.displacement.coneMap", bool, enableDiskCache, true,
               "SCCR: keeps generated cones on disk, keyed by the height map's hash, its size and the generation "
               "settings, so each map is generated only once.");
    RTX_OPTION("rtx.displacement.coneMap", std::string, cachePath, std::string(""),
               "SCCR: the folder of the cone cache. Empty = rtx-remix/cache/pom_cone next to the logs folder.");
    RTX_OPTION("rtx.displacement.coneMap", uint32_t, cacheMaxMB, 1024,
               "SCCR: the cone cache is trimmed to this size in MB at startup, oldest files first.");
    RTX_OPTION("rtx.displacement.coneMap", bool, replacementTextures, false,
               "SCCR: replacement (streamed) height textures get cone maps too. Off (the default): they are marched "
               "without cones, and streamed like any other texture. On: each one is loaded at its full size and kept "
               "there (its video memory is no longer streamed), its cone map is made once the whole texture has "
               "loaded, and materials built before that are built again to pick it up. The cone map edits "
               "(softenSteepEdges, smoothWallFaces) reach replacement height textures only with this on. The Max "
               "quality level turns it on.");
    RTX_OPTION("rtx.displacement.coneMap", bool, softenSteepEdges, false,
               "SCCR: softens the tall, steep edges of every height map once, when its cone map is made, so walls in the "
               "relief stop stretching the texture into streaks. The ground next to an edge taller than "
               "rtx.displacement.coneMap.softenMinHeight is raised into a ramp no steeper than softenMaxAngle; smaller "
               "bumps keep their shape. The march, cones, shadows and shading all see the softened relief, at no cost "
               "per frame. Changing these settings makes every cone map again (a short hitch per map). Off by default. "
               "The Max quality level turns it on (35 degrees, curve 0.6).");
    RTX_OPTION("rtx.displacement.coneMap", float, softenMaxAngle, 35.0f,
               "SCCR soften steep edges: the steepest ramp, in degrees, as rendered: at the material's relief depth "
               "(displaceIn + displaceOut) x rtx.displacement.displacementFactor, deepened like the march with world-unit "
               "depth (referenceWorldUnitsPerUv over worldUnitsPerUv). 1 to 89.");
    RTX_OPTION("rtx.displacement.coneMap", float, softenCurve, 0.7f,
               "SCCR soften steep edges: the shape of the ramps, which still reach the same distance from the edge. "
               "1 = straight at softenMaxAngle; below 1 = steep near the top of the edge, easing into a long gentle foot "
               "(scree); above 1 = a rounded top, dropping steeply near the foot. 0.25 to 4.");
    RTX_OPTION("rtx.displacement.coneMap", float, softenCut, 0.0f,
               "SCCR soften steep edges: where the ramp goes. 0 = fills the foot of each edge (the low ground is raised, "
               "the top stays); 1 = cuts into the top (the high ground is lowered, the wall slopes inward, the foot "
               "stays); in between both, half each (a gentler ramp centred on the edge). 0 to 1.");
    RTX_OPTION("rtx.displacement.coneMap", float, worldUnitsPerUv, 0.0f,
               "SCCR soften / smooth wall angles: the world size of one UV tile on the surfaces using the height maps, "
               "which world-unit depth deepens the relief by (referenceWorldUnitsPerUv / this, within "
               "maxWorldUnitDepthScale). 0 = referenceWorldUnitsPerUv (no deepening).");
    RTX_OPTION("rtx.displacement.coneMap", float, softenMinHeight, 0.0f,
               "SCCR soften steep edges: edges lower than this share of the relief depth (0 to 1) are kept as they are, "
               "so only the big ones are softened. 0 softens every edge.");
    RTX_OPTION("rtx.displacement.coneMap", bool, smoothWallFaces, false,
               "SCCR: smooths the faces of steep walls in every height map once, when its cone map is made (after "
               "softenSteepEdges when both are on). Where the height map is steeper than smoothWallAngle it is averaged "
               "along the wall, smoothWallRadius texels either way, so the per-texel grooves the relief extrudes down a "
               "wall merge into one face. The wall keeps its height; flatter ground keeps its detail. Off by default. "
               "The Max quality level turns it on (12 degrees, 4 texels).");
    RTX_OPTION("rtx.displacement.coneMap", float, smoothWallAngle, 12.0f,
               "SCCR smooth wall faces: the steepness, in degrees as rendered (as softenMaxAngle), from which a texel "
               "counts as wall (fully from this angle, blending in from about half its slope). 1 to 89.");
    RTX_OPTION("rtx.displacement.coneMap", int, smoothWallRadius, 8,
               "SCCR smooth wall faces: how far along the wall the height is averaged, in texels either way (1 to 32).");

  private:
    struct Entry;

    // What the soften settings are now: 0 when softening is off, else a hash of them. A map made with others is made again.
    static uint64_t softenKey();
    // How much deeper the rendered relief is than the material's depth (displacementFactor, world-unit depth), so the
    // soften and smooth angles are the slopes on screen.
    static float softenDepthScale();
    // The disk cache key of a map: its source hash, with the soften settings it was made with.
    static uint64_t cacheHash(const Entry& entry);
    // The height every pass reads: the softened copy when there is one, else the source.
    static Rc<DxvkImageView> passSource(const Entry& entry);
    bool recordSoften(RtxContext& ctx, Entry& entry) const;

    bool createImage(Entry& entry) const;
    bool beginGeneration(Entry& entry) const;
    static bool hasHeight(const Entry& entry);
    static Rc<DxvkImageView> heightSource(const Entry& entry);
    Rc<DxvkImageView> mergeHeight(RtxContext& ctx, const Entry& entry) const;
    void recordCopy(RtxContext& ctx, Entry& entry, uint32_t mode) const;
    void recordPyramid(RtxContext& ctx, Entry& entry) const;
    void recordMerge(RtxContext& ctx, Entry& entry, const Rc<DxvkImageView>& height, const Rc<DxvkImageView>& cones,
                     uint32_t mode, const VkRect2D& region, uint32_t coarseShift) const;
    void recordMergeGenerated(RtxContext& ctx, Entry& entry) const;
    bool recordCoarse(RtxContext& ctx, Entry& entry) const;
    void onQualityChange();
    uint32_t recordGenerate(RtxContext& ctx, Entry& entry, uint32_t texelBudget, std::vector<VkRect2D>& runs) const;
    const Entry* findTwin(const Entry& entry, bool generating) const;
    void recordTwinCopy(RtxContext& ctx, Entry& entry, const Entry& twin) const;
    void finish(Entry& entry);
    // Lets go of the maps that no instance uses, by m_rules, twice a second.
    void releaseUnusedMaps(RtxContext& ctx);
    void dropMap(RtxContext& ctx, size_t derivedKey);
    // Another map with the same content waits for this one to be generated.
    bool hasWaitingTwin(const Entry& entry) const;
    static bool isTwin(const Entry& a, const Entry& b);
    bool allConesConservative() const;
    std::string cacheDirectory() const;
    void startCacheLoad(Entry& entry) const;
    bool applyCachedCones(RtxContext& ctx, Entry& entry);
    void storeInCache(RtxContext& ctx, const Entry& entry) const;
    void trimCache() const;

    dxvk::mutex m_mutex;
    // Bumped when live materials must resolve their height textures again (heightGeneration).
    std::atomic<uint32_t> m_heightGeneration { 0 };
    // The cone settings the live materials were resolved with (update compares).
    uint64_t m_resolvedOptionKey = 0;
    // Replacement height textures not fully resident when a material resolved them, with the width resident then (0 =
    // none); update() asks for the materials to be built again when more has loaded (under m_mutex).
    struct WaitingSource {
      Rc<ManagedTexture> texture;
      uint32_t width = 0;
    };
    std::vector<WaitingSource> m_waitingSources;
    // Frames since a waiting source last grew: past kWaitingRetryFrames the materials are built again, which asks for
    // the stuck texture's load again (resolveHeight).
    uint32_t m_waitingRetryFrames = 0;
    // resolveHeight's outcome per source height texture, logged once per change ([SCCR] Height ...).
    dxvk::mutex m_heightLogMutex;
    std::unordered_map<size_t, uint32_t> m_heightLog;
    void noteHeight(size_t sourceKey, uint32_t outcome, const std::string& text);
    // By the derived texture's unique key.
    std::unordered_map<size_t, std::unique_ptr<Entry>> m_entries;
    std::deque<size_t> m_pending;
    size_t m_totalBytes = 0;
    // The replacement height textures that resolveHeight pinned at their full size, by the derived texture's unique key.
    std::unordered_map<size_t, Rc<ManagedTexture>> m_pinnedSources;
    DerivedTextureClock m_clock;
    DerivedTextureRules<size_t> m_rules;
    std::vector<DerivedTextureRules<size_t>::Candidate> m_candidates;
    uint64_t m_lastSweepMs = 0;
    uint64_t m_lastDropLogMs = 0;
    uint64_t m_loggedDrops = 0;
    uint32_t m_generatedSinceReport = 0;
    uint32_t m_loadedSinceReport = 0;
    uint32_t m_copiedSinceReport = 0;
    uint32_t m_coarseSinceReport = 0;
    bool m_cacheTrimmed = false;
    std::atomic<bool> m_bakeRequested { false };
    std::atomic<bool> m_baking { false };
    // bakeNow as update last saw it: a bake starts on its rising edge.
    bool m_bakeOptionSeen = false;
    // quality == CoarseOnly as update last applied it.
    bool m_coarseOnly = false;
    std::atomic<bool> m_conesConservative { true };
  };
}
