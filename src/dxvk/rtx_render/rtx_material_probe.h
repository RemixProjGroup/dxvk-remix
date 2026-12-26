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

// The material probe: finds a shader draw's surface colour texture by replaying the draw with one texture's colour
// forced at a time and measuring the answers (documentation/ShaderMaterialProbe.md). It owns the probe atlas, the
// reduce pass, the readback ring and the store of recipes per shader pair. The frontend builds the recipe key, picks
// the candidate textures, schedules probes and reads recipes. The render thread runs the passes and reads the results
// back when their GPU work has finished, never waiting for it.

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "rtx_common_object.h"
#include "rtx_material_probe_math.h"
#include "rtx_material_probe_schedule.h"
#include "rtx_option.h"
#include "rtx_resources.h"

namespace dxvk {
  class DxvkBuffer;
  class RtxContext;
  class ImGUI;

  namespace frontend {
    struct RasterDrawInfo;
    struct RasterPass;
  }

  // One stage of a measurement on one draw, as the frontend scheduled it.
  struct MaterialProbeJob {
    uint64_t key = 0;
    uint64_t surface = 0;
    uint64_t variant = 0;
    // The textures the draw binds, without its placement.
    uint64_t textureSet = 0;
    uint64_t vertexShader = 0;
    uint64_t pixelShader = 0;
    uint32_t stage = 1;
    uint32_t candidates = 0;
    // The frontend's slot of each candidate, for the recipe and the log.
    std::array<uint32_t, material_probe::kMaxCandidates> slots {};
    uint32_t flaggedMask = 0;
    // The candidates that are never the paint by the shader's instructions: those whose colour shows only inside the draw's
    // highlights, and those no light multiplies beside a lit one, such as a glow.
    uint32_t highlightMask = 0;
    uint32_t keptTextures = 0;
    // The pixel shader can show the colour of a candidate outside highlightMask with this draw's constants
    // (canShowTexture). The frontend sets it for stage 1.
    bool texturesCanShow = false;
    material_probe::BlendClass blend = material_probe::BlendClass::Opaque;
    bool sourceAlpha = false;
    std::vector<material_probe::Pass> passes;
    // The part of the draw's viewport each tile shows, in 0..1 of its width and height.
    std::array<float, 4> box { 0.f, 0.f, 1.f, 1.f };
    bool zoomed = false;
    // The job only reads the plain pass's output alpha, for a blended draw without candidate textures (opacity()).
    bool opacityOnly = false;
    // Pixel shader float constants the passes of an emission job set to zero: those only ever added to the colour, such as
    // fog's colour (DxsoSurfaceColour::addedConstants), so its readings are fog-neutral. A pass with addedWhite sets them
    // to one.
    std::vector<uint32_t> zeroedConstants;
    // The job measures the emission of the candidate emissionCandidate (emission()), keyed by surface.
    bool emissionOnly = false;
    // The first pass of the emission job has the emission map white (emissionPattern).
    bool whiteEmissionMap = false;
    uint32_t emissionCandidate = 0;
  };

  class MaterialProbe : public CommonDeviceObject {
    friend class ImGUI;
  public:
    RTX_OPTION("rtx.materialProbe", bool, enable, false,
               "Finds the surface colour texture of world-space captured shader draws by measuring them: each new pair of "
               "vertex and pixel shader is replayed a few times into a small off-screen target with one texture's colour "
               "forced to white, black or one channel, and the answers decide which texture is the surface colour, which "
               "draws are only light or shadow passes and which mix several textures. The sampler names in "
               "rtx.worldSpaceCapture.albedoSamplers still take precedence. Needs rtx.worldSpaceCapture.enable and autoDetect.");
    RTX_OPTION("rtx.materialProbe", bool, guessPaint, false,
               "A draw without a measured answer takes the texture that most lights and other textures multiply as its colour, "
               "never a light map or a glow beside such a texture, and a surface in view is measured again within 120 frames. "
               "Off, such a draw takes its first possible texture and can wait thousands of frames, so walls can be black "
               "until they are measured. Ground that blends several textures follows rtx.materialProbe.guessGroundPaint.");
    RTX_OPTION("rtx.materialProbe", bool, guessGroundPaint, false,
               "Does the same as rtx.materialProbe.guessPaint for ground whose shader blends several textures, such as "
               "terrain, roads and paths. Such ground shows only one of its textures until it is measured, whichever is taken.");
    RTX_OPTION("rtx.materialProbe", bool, bakeGround, false,
               "Bakes measured ground into the terrain cascades without its lighting: a shader pair whose measurements show "
               "layers (a composite, or a colour texture that responds on one surface and not on another) draws ground when "
               "most of its captured surface faces up and hardly any faces down. Its draws, and the other colour passes over the same surface, "
               "are each replayed three times per scratch tile (as they are, with their colour textures white, and black) and "
               "baked as the ratio, so the cascades hold surface colour, with masks and layer weights as the game draws them. "
               "rtx.terrainTextures still adds terrain by texture. Needs rtx.materialProbe.enable and "
               "rtx.terrainBaker.enableBaking.");
    RTX_OPTION("rtx.materialProbe", float, groundStackGap, 0.3f,
               "With rtx.materialProbe.bakeGround: how far, in meters (see rtx.sceneScale), a ground candidate must lie above "
               "another candidate to keep its own material instead of the terrain cascades, such as a floor over the terrain "
               "under a house or a storey over a floor. A candidate counts as stacked when another candidate's whole box lies "
               "more than this below it, under at least half of its box across the up axis.");
    RTX_OPTION("rtx.materialProbe", bool, groundStackByTriangles, false,
               "With rtx.materialProbe.groundStackGap: compares the triangles of two candidates, seen from above, instead of their "
               "bounding boxes. A tile then no longer counts as stacked above a distant slope whose box reaches under it, "
               "while a floor with ground below it still does. A candidate whose mesh the game has moved is forgotten at its old "
               "place.");
    RTX_OPTION("rtx.materialProbe", bool, groundNeedsOpaqueBase, false,
               "With rtx.materialProbe.bakeGround: a ground candidate that is not a line joins the bake only once a pass over "
               "it has drawn opaque and written depth. Blended passes over the ground write nothing where no opaque pass did, "
               "so a surface drawn only blended would show empty cascades; it keeps its own material instead.");
    RTX_OPTION("rtx.materialProbe", int, groundFlipDelayFrames, 0,
               "With rtx.materialProbe.bakeGround: frames a ground candidate's new verdict or kind must hold before its passes "
               "follow it. Until then they keep the previous one, and a verdict that changes back within the delay is never "
               "shown. 0 follows every change at once.");
    RTX_OPTION("rtx.materialProbe", bool, groundKeepsRoute, false,
               "With rtx.materialProbe.bakeGround: a draw that was baked as ground stays baked while its measured answer is "
               "missing, and leaves the bake only after its answer has named no surface colour for 300 of its frames in a row. A "
               "draw that waits for the camera shows the paint of its last bake for up to 8 frames. Off, such a draw shows its "
               "own material at once, so patches of ground can flash while the camera turns.");
    RTX_OPTION("rtx.materialProbe", bool, groundFromShaderLayers, false,
               "With rtx.materialProbe.bakeGround: a surface whose pixel shader paints one colour texture over another by the "
               "upper one's own mask, such as a road with its markings, also counts as ground in layers. Without it, such a "
               "surface shows only one of its textures unless the measurements find its layers. Turn it on when roads lose "
               "their markings. More ground is then baked.");
    RTX_OPTION("rtx.materialProbe", bool, groundBeforeAnswer, false,
               "With rtx.materialProbe.groundFromShaderLayers: ground whose pixel shader shows its layers is baked with them at "
               "once instead of showing one of them until it is measured, which can take minutes. The measured answer takes "
               "over once it is final. A new piece of such ground shows the paint already baked in its place for up to 8 frames, "
               "and a layer of several paints blended over baked ground is left out until it is measured.");
    RTX_OPTION("rtx.materialProbe", bool, groundWeightedPaints, true,
               "With rtx.materialProbe.groundFromShaderLayers: a pass whose pixel shader mixes several paints by the channels of "
               "one weight map, with that map's sum as its alpha, such as hand-painted ground, is a ground layer with all its "
               "paints. Such a pass is ray traced even when rtx.worldSpaceCapture.skipRepeatPasses would keep it raster over a "
               "mesh traced already, and it is hidden where it does not join the ground bake, since one of its paints alone is "
               "wrong. Turn it off when blended passes over terrain show up where they should not.");
    RTX_OPTION("rtx.materialProbe", bool, groundVertexWeights, false,
               "With rtx.materialProbe.groundFromShaderLayers and groundBeforeAnswer: a surface whose pixel shader adds up several "
               "paints, each multiplied by its own weight from the vertices, is a ground layer with all its paints. The shader "
               "alone decides, so such ground is baked at once and no measurement can take a paint away or leave the surface "
               "with a single one. Many games mix their terrain like this. Turn it on when pieces of terrain show one texture "
               "only.");
    RTX_OPTION("rtx.materialProbe", float, groundSkirtHeight, 0.f,
               "With rtx.materialProbe.bakeGround: how tall, in meters (see rtx.sceneScale), vertical strips on a piece of "
               "ground may be to count as skirts, which games hang from the edges of ground tiles to hide gaps. Skirts do not "
               "count when a piece of ground is judged by how much of it faces up, so tiles with many of them are still baked. "
               "Keep it below the height of a wall. 0 turns it off.");
    RTX_OPTION("rtx.materialProbe", bool, groundWholeMesh, false,
               "With rtx.materialProbe.bakeGround: games draw one ground tile in several pieces, one for each set of textures. "
               "Once one piece of a tile is baked, its other pieces are baked too, also those that are steep, small or painted "
               "with a single texture. Without it such a piece keeps its own material, and the layers the game fades over it are "
               "missing, so sand, grass and rock meet in hard edges. Pieces that face down, such as overhangs, are left out. "
               "More ground is then baked.");
    RTX_OPTION("rtx.materialProbe", float, groundMinFootprint, 1.f,
               "With rtx.materialProbe.bakeGround: the smallest area, in world units squared across the up axis, a captured "
               "surface must cover to be baked as ground. Smaller flat layered surfaces, such as a rug or a table top, keep "
               "their own material.");
    RTX_OPTION("rtx.materialProbe", int, groundDebugOutput, 0,
               "With rtx.materialProbe.bakeGround, for debugging: what a ground draw writes into the terrain cascades in "
               "place of its ratio. 0 the ratio, 1 the plain pass, 2 the pass with its colour textures white, 3 with them "
               "black, 4 white minus black, 5 a colour per surface where its draw passed the depth test and wrote colour last "
               "(the census logs each surface's colour). Each draw overwrites the texels it covers, without blending.");
    RTX_OPTION("rtx.materialProbe", bool, measureEmission, false,
               "Measures how strongly a world-space captured draw's emission map (named by "
               "rtx.worldSpaceCapture.emissiveSamplers) adds to its output, and makes the draw emit its colour texture times "
               "that amount, times rtx.worldSpaceCapture.emissiveIntensity. The draw is replayed with its colour textures "
               "white and the emission map as it is and black; the difference is the amount, with the shader's own fog taken "
               "out. A draw whose amount is about zero, such as a lamp switched off, emits nothing. Each surface is measured "
               "again every 120 frames. Until it is measured the draw emits nothing.");
    RTX_OPTION("rtx.materialProbe", bool, measureSmallEmission, false,
               "With rtx.materialProbe.measureEmission: measures a surface that covers too little of the screen again, zoomed in "
               "on it, as colours and opacities already are. Without it small lit things, such as a lamp across the room or the "
               "display of a clock, are never measured and stay dark. A surface that is hidden at the moment is passed over for "
               "60 frames, so it does not keep the others waiting.");
    RTX_OPTION("rtx.materialProbe", bool, emissionPattern, false,
               "With rtx.materialProbe.measureEmission: a surface emits its emission map times its colour texture, texel by "
               "texel, so only the lit parts of it glow, such as the shade of a lamp and not its metal holder. What the shader "
               "multiplies the map by is measured with the map white. A map whose effect changes over the surface, such as the "
               "one that lets skin glow toward a light, belongs to the game's lighting and does not emit. Off, the whole surface "
               "emits its colour times the average of the map. Surfaces measured before the option changed are measured again "
               "within 120 frames. Turning it on makes maps in mid tones darker, so rtx.worldSpaceCapture.emissiveIntensity may "
               "need a new value.");
    RTX_OPTION("rtx.materialProbe", bool, logCensus, false,
               "Logs every 300 frames how the measured draws were decided (by answer, provisional answers, ties, picked "
               "textures without a known texture coordinate, disagreements with the shader analysis) and one line per "
               "finished measurement with the mean output of each pass. For tuning, costs some CPU time.");

    RTX_OPTION("rtx.materialProbe", bool, logGroundOutside, false,
               "With rtx.materialProbe.bakeGround: logs every 300 frames the ground tiles that were drawn outside the terrain "
               "cascades, with the reason, and those whose triangles were measured only in part, with their bounds. Also counts the "
               "ground draws whose bake gave nothing, with or without bakeGround. For finding "
               "why a patch of ground looks different from its surroundings.");

    explicit MaterialProbe(DxvkDevice* device);

    // A stored answer for one recipe key. Immutable once stored: a new answer replaces the object.
    struct Recipe {
      material_probe::Rung rung = material_probe::Rung::Unknown;
      material_probe::Status status = material_probe::Status::Valid;
      material_probe::PickRule rule = material_probe::PickRule::Only;
      // The frontend's slot of the albedo texture, for Single and Composite.
      uint32_t albedoSlot = UINT32_MAX;
      // A composite's member slots, as a mask, when the votes of several surfaces made it one.
      uint32_t memberSlots = 0;
      // Until a second measurement on another placement or texture set agrees.
      bool provisional = true;
      bool provenUnlit = false;
      // Evidence of layers over the key's surfaces (a composite answer, or a colour slot that responds on one surface
      // and is silent on another). Sticky: once set it stays. A ground candidate when its surface also lies flat.
      bool layered = false;
      // The frontend slots a ground bake keeps real: those measured as tone, data, cut or blend on any surface. It
      // forces every other candidate white and black.
      uint32_t realSlots = 0;
      // The frontend slots that responded as colour or tone on any colour surface. A forced slot outside them was never
      // seen to reach the colour; the ground census counts those.
      uint32_t respondedSlots = 0;
      // The frontend slots measured as data and never as colour or tone. A key whose measurements gave no answer keeps
      // them out of the choice made without one.
      uint32_t notColourSlots = 0;
      // Where the draw's answer comes from: the key's answer, measured on the draw's texture set too (Key); the set's own
      // answer, which differs from the key's (Set); or the key's answer carried to a set not measured yet, provisional
      // until the set is measured (Unmeasured). Or the frontend read it from the shader's instructions, without measuring
      // the draw (Shader).
      enum class Source : uint8_t { Key, Set, Unmeasured, Shader };
      Source source = Source::Key;
      uint32_t generation = 0;
      // Placement and texture set of the measured draw.
      uint64_t variant = 0;
      // The measured draw's covered pixels at full resolution, estimated from its tile.
      float pixels = 0.f;
      uint32_t candidates = 0;
      std::array<uint32_t, material_probe::kMaxCandidates> slots {};
      std::array<material_probe::Role, material_probe::kMaxCandidates> roles {};
    };

    using Job = MaterialProbeJob;

    // What the frontend knows about a draw it may measure.
    struct DrawDesc {
      uint64_t key = 0;
      uint64_t surface = 0;
      uint64_t variant = 0;
      // The textures the draw binds, without its placement.
      uint64_t textureSet = 0;
      uint64_t vertexShader = 0;
      uint64_t pixelShader = 0;
      uint32_t frame = 0;
      // Changes whenever the main camera moved or turned noticeably (Scheduler::Request::view).
      uint32_t view = 0;
      // See Scheduler::Request::quickRetry.
      bool quickRetry = false;
      uint32_t candidates = 0;
      std::array<uint32_t, material_probe::kMaxCandidates> slots {};
      uint32_t flaggedMask = 0;
      // See MaterialProbeJob::highlightMask.
      uint32_t highlightMask = 0;
      uint32_t keptTextures = 0;
      material_probe::BlendClass blend = material_probe::BlendClass::Opaque;
      bool sourceAlpha = false;
      // The frontend wants the draw's output alpha (opacity()), also when it has no candidate texture.
      bool opacityWanted = false;
      // The frontend read the colour texture from the shader's instructions, so only opacity and emission are measured.
      bool colourKnown = false;
      // The candidate holding the draw's named emission map, for rtx.materialProbe.measureEmission, or -1.
      int32_t emissionCandidate = -1;
      // The pixel shader's added-only constants, such as fog's colour: the emission job reads its fog through them.
      std::vector<uint32_t> addedConstants;
      // A hash of the inputs the emission path reads: the pixel shader's constants but the added-only ones, and its
      // textures. A change measures the surface's emission again (material_probe::emissionDue).
      uint64_t emissionInputs = 0;
      // For the log of keys without an answer.
      uint32_t primitiveCount = 0;
      uint32_t instanceCount = 1;
      bool indexed = false;
    };

    // How the frontend used a draw's answer, for the census. Frontend thread.
    struct Use {
      uint64_t vertexShader = 0;
      uint64_t pixelShader = 0;
      const Recipe* recipe = nullptr;
      // The shader analysis proved the material and took precedence.
      bool staticAnalysis = false;
      // The shader analysis and the recipe both answered and differ.
      bool disagreement = false;
      // A recipe's albedo texture whose texture coordinate the shader analysis cannot prove.
      bool unprovenCoordinate = false;
      // The draw has no candidate texture, so it is never measured.
      bool noCandidates = false;
      // The draw has no answer yet and is not ray traced.
      bool droppedWithoutRecipe = false;
    };

    // Frontend thread. The current answer for a key's draw with the given texture set, or null. A set the key was not
    // measured on gets the key's answer marked provisional; a set whose own measurement differs keeps its own.
    std::shared_ptr<const Recipe> recipe(uint64_t key, uint64_t textureSet) const;

    // Frontend thread. Whether the draw needs no schedule() call in every frame (Scheduler::settled).
    bool settled(const DrawDesc& draw) const;

    // The slot of the last colour answer any key with this pixel shader got, or UINT32_MAX. A key without an answer of its
    // own can go by it: the same instructions read the same textures.
    uint32_t shaderAnswer(uint64_t pixelShader) const;
    // Frontend thread. A job when the draw is to be measured now, else null.
    std::shared_ptr<const Job> schedule(const DrawDesc& draw);
    // Frontend thread. The mean output alpha of the key's plain pass where it covers, from 0 to 1, as the last
    // measurement of an alpha-blended draw that reads source alpha found it; below 0 when none did.
    float opacity(uint64_t key) const;
    // Frontend thread. The emission amount the last emission measurement of the surface found (RGB, in the game's
    // output units, with the colour textures white and fog taken out). False when the surface was never measured, or when
    // the emission map of its key proved to be part of the lighting.
    bool emission(uint64_t key, uint64_t surface, std::array<float, 3>& amount) const;
    // Render thread. A vertex buffer that holds one white vertex color, for the ground bake's reference passes.
    const Rc<DxvkBuffer>& whiteVertexColor(RtxContext& ctx);
    // Frontend thread.
    void noteUse(const Use& use);
    // Frontend thread, once per frame: revalidation turns and the census line.
    void endFrontendFrame(uint32_t frame);

    // Render thread. Prepares the atlas and a readback slot for the job.
    // Returns false when the job is dropped, as no readback slot is free. The key is scheduled again later.
    bool begin(RtxContext& ctx, const std::shared_ptr<const Job>& job);
    // Any thread. A job that will never be replayed: its key waits for its next draw.
    void drop(const std::shared_ptr<const Job>& job);
    // Render thread, after begin. Binds the atlas, turns blending and depth off and calls draw once per pass with the
    // pass's tile as viewport and scissor. gameViewport is the draw's own viewport, which each tile shows. The caller
    // saves and restores the render targets, viewports, blend and depth state.
    void drawPasses(RtxContext& ctx, const VkViewport& gameViewport, const std::function<void(const frontend::RasterPass&)>& draw);
    // Render thread, after drawPasses. Reduces the atlas into the job's readback slot.
    void reduce(RtxContext& ctx);
    // Render thread. Reads every finished readback and stores what it found.
    void collect();

    // A plain sentence about the probe's state for the menu.
    std::string summary() const;

  private:
    struct KeyState {
      std::shared_ptr<const Recipe> recipe;
      // Per measured texture set: its latest measured answer, and the recipe its draws use. Rebuilt when the key's
      // recipe changes.
      struct SetAnswer {
        material_probe::SteadyAnswer answer;
        std::shared_ptr<const Recipe> recipe;
      };
      std::unordered_map<uint64_t, SetAnswer> sets;
      // The key's recipe for sets not measured yet.
      std::shared_ptr<const Recipe> unmeasured;
      uint32_t generation = 0;
      // The stage 1 reading that stage 2 continues.
      material_probe::Stage1Reading stage1;
      bool layered = false;
      // See Recipe::notColourSlots.
      material_probe::SlotEvidence evidence;
      uint64_t vertexShader = 0;
      uint64_t pixelShader = 0;
      // The last draw that asked for a stage.
      uint32_t primitiveCount = 0;
      uint32_t instanceCount = 1;
      bool indexed = false;
    };

    struct Readback {
      Rc<DxvkBuffer> buffer;
      std::shared_ptr<const Job> job;
      uint32_t tileWidth = 0;
      uint32_t tileHeight = 0;
      bool pending = false;
    };

    void finish(const Job& job, const material_probe::Stage1Reading& stage1, const material_probe::Decision& decision,
                const std::vector<material_probe::Tile>& tiles);
    // Under m_mutex, which they unlock: a stage that covered too few texels runs again zoomed in on its box when it
    // covered some; a stage that ended without an answer moves on to another surface.
    void lowCoverage(const Job& job, const std::vector<material_probe::Tile>& tiles, uint32_t tileWidth, uint32_t tileHeight,
                     std::unique_lock<dxvk::mutex>& lock);
    void fail(const Job& job, material_probe::Failure failure, const std::vector<material_probe::Tile>& tiles,
              std::unique_lock<dxvk::mutex>& lock);
    // Logs the first kEndsLogged ends of each reason per key. reason 0 is a zoomed retry, 1 + Failure the others.
    void logEnd(const Job& job, uint32_t reason, const char* text, const std::vector<material_probe::Tile>& tiles,
                std::unique_lock<dxvk::mutex>& lock);
    // Frontend thread: one line per key seen for a while without an answer, with the reason.
    void logUnanswered(uint32_t frame);
    // pRecipe is null for a stage 1 that found colour textures, so stage 2 follows.
    void logMeasurement(const Job& job, const Recipe* pRecipe, const material_probe::Stage1Reading* stage1,
                        const material_probe::Decision* decision, const std::vector<material_probe::Tile>& tiles,
                        const char* outcome = "") const;
    void logCensusLine();
    // Under m_mutex: the recipes of the key's texture sets, from its recipe and each set's measured answer.
    static void updateSetRecipes(KeyState& state);

    // Under m_mutex: a job for a draw without candidates that only reads its output alpha.
    std::shared_ptr<const Job> scheduleOpacity(const DrawDesc& draw);
    // Under m_mutex: a job that measures the emission of the draw's emission candidate, or null when it is not due.
    std::shared_ptr<const Job> scheduleEmission(const DrawDesc& draw);

    mutable dxvk::mutex m_mutex;
    std::unordered_map<uint64_t, KeyState> m_keys;
    // See shaderAnswer().
    std::unordered_map<uint64_t, uint32_t> m_shaderAnswers;
    // Per key, the measured output alpha of blended draws (opacity()) and when to measure it. Under m_mutex.
    material_probe::OpacitySchedule m_opacity;
    // The keys whose zoomed opacity reading is logged. Under m_mutex.
    std::unordered_set<uint64_t> m_zoomedOpacityLogged;
    // Per surface, the measured emission amount (emission()). Under m_mutex.
    struct EmissionState {
      std::array<float, 3> amount {};
      // The shader's own fog factor at the measured texels: 1 is no fog.
      float fogFactor = 1.f;
      bool measured = false;
      uint32_t frame = 0;
      bool pending = false;
      // The draw's emissionInputs at the last measurement.
      uint64_t inputs = 0;
    };
    std::unordered_map<uint64_t, EmissionState> m_emission;
    // The keys whose emission map proved to be part of the lighting (emissionIsEven). They never emit. Under m_mutex.
    std::unordered_set<uint64_t> m_litEmissionMaps;
    uint32_t m_emissionJobFrame = UINT32_MAX;
    material_probe::EmissionRetries m_emissionRetries;
    // Render thread.
    Rc<DxvkBuffer> m_whiteVertexColor;
    material_probe::Scheduler m_scheduler;
    material_probe::ZoomBoxes m_zoom;
    std::atomic<uint32_t> m_frame { 0 };

    // Render thread.
    Resources::Resource m_atlas;
    std::vector<Readback> m_readbacks;
    int32_t m_current = -1;

    // Frontend thread: the census since the last line. Index 0 counts draws decided by the shader analysis, 1 to 6 by
    // rung, 7 draws without candidates, 8 and 9 unknown answers (colour texture also cuts, unexplained coverage), 10 draws
    // dropped before any answer, which are also counted in another slot, 11 draws of keys not measured yet.
    struct Census {
      std::array<uint64_t, 12> draws {};
      std::array<double, 12> pixels {};
      uint64_t provisional = 0;
      uint64_t ownSet = 0;
      uint64_t unmeasuredSet = 0;
      uint64_t contributionPicks = 0;
      uint64_t unprovenCoordinates = 0;
      std::map<std::pair<uint64_t, uint64_t>, uint32_t> disagreements;
      uint32_t frames = 0;
    } m_census;
    // Counted under m_mutex.
    uint32_t m_jobsStarted = 0;
    uint32_t m_jobsFinished = 0;
    uint32_t m_replaced = 0;
    uint32_t m_reprobes = 0;
    uint32_t m_ruleOneDiffers = 0;
    uint32_t m_ambiguousMeasurements = 0;
    std::unordered_set<uint64_t> m_ruleOneKeys;
    // Ends without an answer since the last census line: zoomed retry, then by Failure.
    std::array<uint32_t, 5> m_ends {};
    std::unordered_map<uint64_t, std::array<uint32_t, 5>> m_endsLogged;
  };
}
