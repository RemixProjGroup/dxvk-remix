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

// The material probe's pass layouts and the reading of its answers: candidate roles, colour groups and the rung a
// shader pair's draws get. Pure functions over the per-tile statistics of the probe atlas, with no device state, so
// the unit tests run them on made-up tiles. How the probe works: documentation/ShaderMaterialProbe.md.

#include <array>
#include <cstdint>
#include <vector>

namespace dxvk {
  namespace material_probe {

    // Candidates of one draw, the 2D textures whose colour a probe forces.
    constexpr uint32_t kMaxCandidates = 6;
    // Colour candidates whose pairs stage 2 measures. More are cut to the strongest ones, so stage 2 fits the atlas.
    constexpr uint32_t kMaxPairCandidates = 3;
    // Tiles of the probe atlas, 8 x 4. A stage never has more passes.
    constexpr uint32_t kTileColumns = 8;
    constexpr uint32_t kTileRows = 4;
    constexpr uint32_t kTiles = kTileColumns * kTileRows;
    // A stage counts only with at least this many covered texels.
    constexpr uint32_t kMinCoverage = 64;
    // The value the atlas is cleared to in every channel, the lowest finite half float. A texel is covered when any
    // channel differs from it.
    constexpr float kSentinel = -65504.f;
    // The reduce shader writes this many 32-bit words per tile: sum RGBA, minimum RGBA, maximum RGBA, covered texel
    // count, bounding box (x0, y0, x1, y1 in texels of the tile, inclusive), one spare word. 72 bytes.
    constexpr uint32_t kTileWords = 18;

    // What a pass does with one candidate's colour channels. Alpha is never forced.
    enum class Op : uint8_t {
      Real,
      White,
      Black,
      Red,    // red one, green and blue zero
      Green,
      Blue,
    };

    enum class Role : uint8_t {
      None,    // no response
      Colour,  // each channel moves only its own output channel, and the channels add up
      Tone,    // each channel moves only its own output channel, but the channels do not add up
      Data,    // any other response, such as a normal, shine or mask texture
      Cut,     // forcing its colour changes which texels are covered, so it stays real
      Blend,   // forcing its colour changes the output alpha of a source-alpha blend, so it stays real
    };

    // The blend classes of the recipe key.
    enum class BlendClass : uint8_t {
      Opaque,
      Alpha,
      Multiply,
      Additive,
    };

    // What a shader pair's draws get. The numbers are the plan's rungs (documentation/ShaderMaterialProbe.md, "Rungs").
    enum class Rung : uint8_t {
      Unknown = 6,     // no valid measurement, the draw keeps today's behaviour
      Single = 1,      // one colour texture
      LightPass = 2,   // no colour texture and a multiply blend: dropped
      Untextured = 3,  // no colour texture: an untextured surface
      Composite = 5,   // a colour group of two or more textures: its dominant texture
    };

    // The rule that decided between several colour groups (documentation/ShaderMaterialProbe.md, "Picking the colour
    // texture").
    enum class PickRule : uint8_t {
      Only,          // one group: a strong vote
      Lit,           // the only lit group, reported only
      Strength,      // a response at least kClearRatio times the next one: a strong vote
      Contribution,  // a contribution to the plain picture at least kClearRatio times the next one: a normal vote
      Ambiguous,     // neither: no vote
    };

    // A pick is clear when the chosen group's response or contribution is at least this many times the next group's.
    constexpr float kClearRatio = 3.f;

    // Why a stage gave no answer, or that it did.
    enum class Status : uint8_t {
      Valid,
      LowCoverage,  // too few covered texels: retried zoomed in on the surface
      TooDark,      // too dark to tell: retried later
      Unexplained,  // covered texel counts differ in a way no single candidate explains: rung 6
      ColourCut,    // the colour texture also drives coverage or opacity through its colour channels: rung 6
      NoSignal,     // a blended draw that adds nothing where it was probed, or a surface hidden in fog: retried on another
    };

    // The reduce shader's statistics of one tile.
    struct Tile {
      std::array<float, 4> sum {};
      std::array<float, 4> minimum {};
      std::array<float, 4> maximum {};
      uint32_t count = 0;
      std::array<uint32_t, 4> box {};

      std::array<float, 4> mean() const;
      // Reads one tile of the reduce shader's output, kTileWords words.
      static Tile read(const uint32_t* words);
    };

    // One pass: an operation per candidate, and whether every kept colour-format texture is forced black.
    struct Pass {
      std::array<Op, kMaxCandidates> ops {};
      bool keptBlack = false;
      // The job's zeroed constants are set to one instead of zero for this pass (an emission job's fog reading).
      bool addedWhite = false;
    };

    // Stage 1, roles: the plain pass, then per candidate white, black, red only, green only and blue only.
    std::vector<Pass> stage1Passes(uint32_t candidates);
    uint32_t stage1Pass(uint32_t candidate, Op op);

    // Per-candidate result of stage 1.
    struct CandidateReading {
      Role role = Role::None;
      // White minus black, RGB.
      std::array<float, 3> response {};
      float strength = 0.f;  // the largest channel of |response|
      // Plain minus black, RGB: what the real texture adds to the real picture, from the same stage's passes.
      std::array<float, 3> contribution {};
      float contributionStrength = 0.f;  // the largest channel of |contribution|
      // Forcing the colour changed the covered texel count, or a source-alpha blend's output alpha.
      bool coverage = false;
      bool alpha = false;
      // The candidate is flagged as written at run time (uncompressed with one mip level, or uploaded again).
      bool flagged = false;
    };

    struct Stage1Reading {
      Status status = Status::Valid;
      uint32_t candidates = 0;
      std::array<CandidateReading, kMaxCandidates> reading {};
      // The brightest mean channel of the stage, at least 1/255.
      float scale = 1.f / 255.f;
      uint32_t coverage = 0;  // covered texels of the plain pass
      std::array<uint32_t, 4> box {};
      // Candidates that stay real in stage 2: cut and blend.
      uint32_t keptMask = 0;
      // Colour and tone candidates, strongest first, at most kMaxPairCandidates.
      std::vector<uint32_t> colour;
      // Every colour and tone candidate, also those past kMaxPairCandidates.
      uint32_t colourMask = 0;
    };

    // Passes of one stage whose covered texel counts differ by at most this many cover the same texels: single texels at
    // a surface's edge come and go between passes that change nothing about its shape. A texture that cuts changes the
    // count by far more.
    constexpr uint32_t kCoverageNoise = 2;
    bool coverageDiffers(uint32_t a, uint32_t b);

    // What a key's stage 1 readings said about its sampler slots, over all its measurements, also those that gave no
    // answer. A slot read as data and never as colour or tone is not the surface colour, so the choice made without an
    // answer leaves it out.
    struct SlotEvidence {
      uint32_t data = 0;
      uint32_t colour = 0;
      void add(const Stage1Reading& stage1, const std::array<uint32_t, kMaxCandidates>& slots);
      uint32_t notColour() const;
    };

    // Stage 2, structure, for a valid stage 1. Passes: joint white and joint black over every colour and tone candidate
    // (every candidate not kept when there are none), then per candidate of stage1.colour white, black, and white and
    // black with the kept colour-format textures and every other flagged candidate black, then per pair (i, j) of
    // stage1.colour i black j white, i white j black, both black. Cut and blend candidates stay real throughout.
    std::vector<Pass> stage2Passes(const Stage1Reading& stage1);

    // tiles: the stage's tiles in stage1Passes order. sourceAlpha: the blend or alpha test reads the source alpha, so a
    // change of the output alpha drives opacity. flaggedMask: candidates written at run time.
    Stage1Reading readStage1(const Tile* tiles, uint32_t candidates, BlendClass blend, bool sourceAlpha, uint32_t flaggedMask);

    // Makes the candidates whose colour shows only inside a highlight (dxsoHighlightSamplers), that only correct another's
    // colour (dxsoCorrectionSamplers), or that no light multiplies beside a lit one, such as a glow (dxsoUnlitSamplers),
    // data. When nothing else
    // responded, the draw showed its highlight and none of its paint, as a surface without light on it does: the reading
    // becomes TooDark and says nothing about the surface colour.
    void demoteHighlights(Stage1Reading& stage1, uint32_t candidates);

    // How a blended layer over another surface is traced. A ray passes an ordinary alpha blended surface by starting again
    // behind it, which also skips a surface in the same plane, so the ground under a painted layer became a hole.
    enum class LayerTrace : uint8_t {
      // As an ordinary blended surface.
      Surface,
      // As a decal, collected apart and blended onto the surface that is hit, with its colour texture's alpha as outline.
      Decal,
      // Not at all: the surface below shows alone, with the layer's paint where the ground bake put it.
      BelowOnly,
    };
    struct LayerDraw {
      // Source alpha over one minus source alpha.
      bool alphaBlend = false;
      bool depthWrite = false;
      // rtx.worldSpaceCapture.litPremultipliedLayers gave it that blend.
      bool madeLit = false;
      // A pass of baked ground. Its baked material is opaque, so it covers what lies below wherever it is drawn.
      bool baked = false;
      bool particle = false;
      // The shader's output alpha is the alpha of the colour texture and nothing else (dxsoAlphaIsTextureAlpha).
      bool ownOutline = false;
      // An opaque surface lies in the same plane: an opaque pass over the same mesh, or one from the same vertices.
      bool opaqueBelow = false;
      // That opaque pass drew the very mesh of the layer, and the mesh is a ground candidate of the terrain bake. The layer
      // is then paint of that ground whatever its vertex buffer looks like, baked or not.
      bool overGroundBase = false;
    };
    LayerTrace layerTrace(const LayerDraw& draw);

    // The paint of a draw the probe has no answer for, so that a surface never waits in the colour of its light map or its
    // glow. One bit per slot in the masks. paints: the textures that can be the paint. mostLit: those of them the most
    // lights multiply (dxsoMostLitSamplers), and mostLitNotData the same without the slots measured as data.
    // runtimeWritten: textures the game writes as it runs, which hold light more often than paint, so they lose a tie.
    // lastAnswer: the slot another draw with the same shader was measured to take its colour from, or UINT32_MAX; it
    // decides when the instructions do not. Returns UINT32_MAX when nothing tells.
    uint32_t guessPaint(uint32_t paints, uint32_t mostLit, uint32_t mostLitNotData, uint32_t runtimeWritten, uint32_t lastAnswer);

    // One colour group: product members, the dominant one, and its strength. A product group, such as a colour times a
    // detail texture, is answered as its dominant member alone. Only the layers of a proven unlit draw make a composite.
    struct Group {
      uint32_t members = 0;  // candidate mask, flagged members removed when an unflagged one remains
      uint32_t size = 0;     // members before the flagged ones were removed
      uint32_t dominant = 0;
      float strength = 0.f;
      bool unlit = false;
      bool flagged = false;  // every member is flagged
      bool layers = false;   // separate terms of one colour direction, merged into one composite
    };

    struct Decision {
      Status status = Status::Valid;
      Rung rung = Rung::Unknown;
      uint32_t albedo = UINT32_MAX;  // candidate index for Single and Composite
      // Candidate mask of the answer: the dominant member alone, or the layers of a proven unlit draw.
      uint32_t members = 0;
      PickRule rule = PickRule::Only;
      // The pick's vote: strong (rules Only and Strength) or normal (rule Contribution). An ambiguous measurement does
      // not vote, and its rung is Unknown.
      bool strong = false;
      bool ambiguous = false;
      // Proven unlit: the joint white pass is 1 and the joint black pass 0 at every covered texel.
      bool provenUnlit = false;
      std::vector<Group> groups;
      // What rule 1 (lit groups before unlit ones) would have picked, and whether that differs from the pick. Rule 1
      // is reported only.
      uint32_t ruleOnePick = UINT32_MAX;
      bool ruleOneDiffers = false;
      // Each colour candidate's own response on the stage 2 draw (white minus black), by candidate index.
      std::array<std::array<float, 3>, kMaxCandidates> own {};
    };

    // The pick between the two strongest colour groups, from their dominant members' stage 1 readings: Strength,
    // Contribution or Ambiguous. pickNext is set when the contribution rule picks the weaker response.
    PickRule pickClear(const CandidateReading& strongest, const CandidateReading& next, bool& pickNext);

    // The decision without colour candidates, from stage 1 alone: a light pass or an untextured surface.
    // texturesCanShow: the shader can show a colour texture with the draw's constants (canShowTexture). When none of the
    // textures then changes the picture, the surface is hidden, as deep in fog, and gives no signal.
    Decision decideWithoutColour(const Stage1Reading& stage1, BlendClass blend, bool texturesCanShow = false);

    // tiles: stage 2's tiles in stage2Passes order, for stage1.colour and stage1.keptMask. keptTextures: kept
    // colour-format textures (cube and 2D) the kept-black passes force. Without any, no group can be shown unlit.
    Decision readStage2(const Stage1Reading& stage1, const Tile* tiles, uint32_t keptTextures, BlendClass blend);

    // D3D9 signed texture formats (bump and normal maps such as Q8W8V8U8). They hold data, never surface colour, and a
    // forced colour cannot stand for their negative texels, so they are never candidates.
    bool isSignedFormat(uint32_t d3dFormat);

    // The average colour of one level of a texture as it is stored, without any conversion to linear, and how far its
    // brightness spreads around it (standard deviation).
    struct AverageColour {
      bool valid = false;
      std::array<float, 3> colour {};
      float spread = 0.f;
    };

    // Reads DXT1, DXT3, DXT5, A8R8G8B8 and X8R8G8B8 levels. rowPitch is the distance between rows of blocks or texels.
    // The result is invalid for any other format and for data that is too short.
    AverageColour averageColour(const uint8_t* pData, size_t size, uint32_t width, uint32_t height, uint32_t rowPitch, uint32_t d3dFormat);

    struct AlphaShares {
      // How much of what a texture shows is half transparent: of its texels with an alpha of at least 1/8, the share
      // below 7/8. A leaf has such texels only along its edge, a window pane or smoke almost everywhere.
      float soft = 1.f;
      // The share of all texels with an alpha below 1/8.
      float clear = 0.f;
      // How many of the read texels have an alpha in each 32nd of its range.
      std::array<uint16_t, 32> levels {};
    };

    // Reads DXT1, DXT3, DXT5, A8R8G8B8, A4R4G4B4 and A1R5G5B5 levels, a large one at 32 by 32 evenly spread places.
    // The shares keep their defaults for any other format, for data that is too short, and where nothing is visible.
    AlphaShares alphaShares(const uint8_t* pData, size_t size, uint32_t width, uint32_t height, uint32_t rowPitch, uint32_t d3dFormat);

    // The alpha from which a blended cut-out is solid, so that it covers as much as the blend did: the texels at or above
    // it are as many as the alphas from the game's own test on add up to. Returns 128 for a texture that was not read.
    uint8_t solidAlpha(const AlphaShares& shares, uint8_t test);

    const char* roleName(Role role);
    const char* rungName(Rung rung);
    const char* ruleName(PickRule rule);
    const char* statusName(Status status);

    // Emission of a named emission map (rtx.materialProbe.measureEmission). See documentation/ShaderMaterialProbe.md,
    // "Emission of named emission maps".
    // A surface is measured again when the inputs of its draw change (the constants and textures it reads), at most
    // once per kEmissionInputFrames and only in even frames, so odd frames stay free for surfaces never measured. A
    // lamp switched on lights within a few frames. Without a change it is measured again after kEmissionRemeasureFrames
    // (about 2 seconds), which catches inputs the draw's description does not hold.
    constexpr uint32_t kEmissionRemeasureFrames = 120;
    constexpr uint32_t kEmissionInputFrames = 10;
    // The lowest fog factor the amount is divided by.
    constexpr float kLowestFogFactor = 0.05f;
    // An amount whose mean over red, green and blue is below this emits nothing (a lamp switched off).
    constexpr float kEmissionOff = 1.f / 512.f;

    // The three passes, every colour candidate white: the emission candidate as it is, black, and black with the
    // added-only constants at one. With whiteMap the first pass has it white, so the amount is what the shader multiplies
    // the emission map by.
    std::vector<Pass> emissionPasses(uint32_t candidates, uint32_t emissionCandidate, bool whiteMap = false);

    struct EmissionReading {
      bool valid = false;
      // Real minus black, divided by the fog factor, RGB.
      std::array<float, 3> amount {};
      // 1 is no fog.
      float fogFactor = 1.f;
    };
    // Reads the three tiles of emissionPasses. Invalid when the first two cover fewer than kMinCoverage texels. The
    // fog factor is 1 minus the mean rise of the third pass over the second, clamped to kLowestFogFactor..1, and 1
    // when the shader has no added-only constants or the third pass covers too little.
    EmissionReading readEmission(const Tile* tiles, bool addedConstants);

    // Whether a white emission map lifts the darkest covered texel at least half as much as the mean one. A light adds the
    // same everywhere. A map that a shader weighs by the direction to a light, such as the glow of skin, adds next to
    // nothing to the texels turned away from it, so it is part of the lighting.
    bool emissionIsEven(const Tile& white, const Tile& black);

    // Whether a surface is due for an emission measurement in this frame. inputsChanged: the draw's inputs differ from
    // those of the last measurement.
    bool emissionDue(bool measured, bool pending, uint32_t measuredFrame, uint32_t lastJobFrame, uint32_t frame,
                     bool inputsChanged);

    struct EmissionColour {
      // The strongest of red, green and blue, or 0 when their mean is below kEmissionOff or not finite.
      float level = 0.f;
      // The amount divided by the level, in steps of 1/16. Every tint makes a texture of its own, so a colour that moves
      // by rounding keeps its texture.
      std::array<float, 3> tint { 1.f, 1.f, 1.f };
    };
    // Splits an amount into its strength before the calibration factor and its tint.
    EmissionColour emissionColour(const std::array<float, 3>& amount);

    // What a blended sheet becomes from its measured output alpha. See documentation/WorldSpaceShaderCapture.md,
    // "Blended sheets as glass".
    enum class GlassDecision {
      Waiting,             // not measured yet, so it stays opaque
      Opaque,              // the alpha is at or above kOpaqueSheet, so it hides the scene
      Glass,               // glass whose transmittance is 1 minus the opacity
      CoverageNotInAlpha,  // the alpha is about zero and does not weight the scene behind, so it stays opaque
    };
    struct GlassAnswer {
      GlassDecision decision = GlassDecision::Waiting;
      // The measured alpha in steps of 1/64, so a remeasured sheet keeps its material when its alpha only moved by
      // rounding. Set for Glass.
      float opacity = 0.f;
    };
    constexpr float kOpaqueSheet = 0.95f;
    constexpr float kClearSheet = 1.f / 32.f;
    // measured is below zero while the sheet is not measured. alphaWeightsScene: the blend's destination factor is
    // the inverse source alpha, so the alpha is the share of the scene the sheet covers, also at zero.
    GlassAnswer glassDecision(float measured, bool alphaWeightsScene);

    // What happens to a draw whose pixel shader has a named emission sampler, in the order the checks run.
    enum class EmissionRoute {
      Measured,      // measured by the probe (rtx.materialProbe.measureEmission)
      Unbound,       // no texture is bound to the named sampler: nothing emits
      FixedIntensity,// measureEmission is off: the emission map emits at rtx.worldSpaceCapture.emissiveIntensity
      ProbeOff,      // the probe does not run on the draw: the emission map emits at the fixed intensity
      NotCandidate,  // the emission map is not among the probe's candidates: nothing emits
    };
    // emissionCandidate: the candidate index of the emission map, or -1.
    EmissionRoute emissionRoute(bool bound, bool measureOn, bool probeActive, int32_t emissionCandidate);
    const char* emissionRouteText(EmissionRoute route);

  } // namespace material_probe
} // namespace dxvk
