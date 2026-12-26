/*
* Copyright (c) 2023, NVIDIA CORPORATION. All rights reserved.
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

#include "rtx_context.h"
#include "rtx_geometry_utils.h"
#include "rtx_ground_ratio.h"
#include "rtx_level_budget.h"
#include "rtx_resources.h"
#include "rtx_mipmap.h"
#include "../util/util_struct_hash.h"

#include <array>
#include <functional>
#include <unordered_map>

namespace dxvk {
  namespace frontend {
    struct RasterDrawInfo;
    struct RasterPass;
  }

  class TerrainBaker {
  public:
    TerrainBaker() { }
    ~TerrainBaker() { }

    // Bakes a frontend's draw into the cascades: draw runs once per cascade of every material channel baked.
    // Returns true when the albedo channel was baked.
    bool bakeDrawCall(Rc<RtxContext> rtxContext, const DxvkContextState& dxvkCtxState, const frontend::RasterDrawInfo& info,
                      const std::function<void(const frontend::RasterPass&)>& draw, OpaqueMaterialData* replacementMaterial,
                      Matrix4& textureTransformOut);
    TerrainArgs getTerrainArgs() const;

    void onFrameEnd(Rc<DxvkContext> ctx);
    void prepareSceneData(Rc<RtxContext> ctx);

    const RtxMipmap::Resource& getTerrainTexture(ReplacementMaterialTextureType::Enum textureType) const;
    const MaterialData* getMaterialData() const;
    const Rc<DxvkSampler>& getTerrainSampler() const;

    // True if any cascade image was created or resized during the current frame.
    // Used by SceneManager to keep terrain draws on the dynamic path for one
    // frame after the cascade set changes so the per-frame surface-material
    // pre-creation cache picks up the new cascade indices instead of reusing
    // a stale entry that was built when the cascade set was incomplete.
    bool cascadeCompositionChangedThisFrame() const {
      return m_cascadeCompositionChangedThisFrame;
    }

    void showImguiSettings() const;
    // rtx.worldSpaceCapture.reportIntervalFrames: logs each cascade level's decisions since the last report when write is
    // set, then clears them.
    void logLevelReport(bool write);

    //
    // RTX OPTIONS
    
    friend class ImGUI; // <-- we want to modify these values directly.

    // Note: call needsTerrainBaking() to check if baking is enabled
    RTX_OPTION("rtx.terrainBaker", bool, enableBaking, true, "[Experimental] Enables runtime baking of blended terrains from top down (i.e. in an opposite direction of \"rtx.zUp\").\n"
                                                             "It bakes multiple blended albedo terrain textures into a single texture sampled during ray tracing. The system requires \"Terrain Textures\" to contain hashes of the terrain textures to apply.\n"
                                                              "Only use this system if the game renders terrain surfaces with multiple blended surfaces on top of each other (i.e. sand mixed with dirt, grass, snow, etc.).\n"
                                                              "Requirement: the baked terrain surfaces must not be placed vertically in the game world. Horizontal surfaces will have the best image quality. Requires \"rtx.zUp\" to be set properly.");

    RTX_OPTION("rtx.terrainBaker", bool, clearTerrainBeforeBaking, false, "Performs a clear on the terrain texture before it is baked to in a frame.");
    RTX_OPTION("rtx.terrainBaker", bool, bakeOnlyChangedLevels, false,
               "Bakes a cascade level only in frames after its draws or its placement changed. Each level keeps a key of the draws "
               "baked into it, from their geometry, material, textures, blend states and the ground bake's answer; while the key "
               "and the level's placement stay the same the level keeps its texels, so a still camera over an unchanged scene "
               "bakes nothing. A change is baked one frame later. Pixel shader constants are not part of the key. Has no effect "
               "with \"rtx.terrainBaker.clearTerrainBeforeBaking\".");
    RTX_OPTION("rtx.terrainBaker", int, maxLevelBakesPerFrame, 2,
               "With \"rtx.terrainBaker.bakeOnlyChangedLevels\", the most cascade levels that bake in one frame. When more "
               "levels want to bake, such as when a moving camera re-centres several at once, the finest level bakes and the "
               "others take turns in the next frames, those that waited longest first. A level that waits keeps showing its "
               "last bake at the place it was baked, so its contents can lag a frame or two behind. A level that holds no "
               "usable bake, changed its size or moved more than an eighth of its width bakes at once. 0 bakes every level "
               "that wants to. With the ground bake and \"rtx.terrainBaker.maxGroundTilesPerFrame\" above 0, that limit "
               "applies instead.");
    RTX_OPTION("rtx.terrainBaker", bool, bakeOnlyUncoveredTexels, true,
               "With \"rtx.terrainBaker.bakeOnlyChangedLevels\" and the ground bake (\"rtx.materialProbe.bakeGround\"), a cascade "
               "level that moved with the camera by whole texels bakes only the band of texels the move uncovered and keeps the "
               "paint it carried over for the rest, instead of baking every draw again over the whole level. Where the draws "
               "over the kept texels differ from those of the bake that made them, the whole level bakes again afterwards. The "
               "baked ground looks the same as without it; only the GPU time of the bake drops.");
    RTX_OPTION("rtx.terrainBaker", int, maxGroundTilesPerFrame, 0,
               "With \"rtx.terrainBaker.bakeOnlyChangedLevels\" and the ground bake (\"rtx.materialProbe.bakeGround\"), the most "
               "ground bake work that baking levels take in one frame, in tiles of up to 1024 x 1024 texels. It takes the place "
               "of \"rtx.terrainBaker.maxLevelBakesPerFrame\". A level whose draws changed bakes in parts over the next frames "
               "and keeps its last bake in the parts not reached yet, so a change can show a few frames late and in pieces. A "
               "level that moved bakes its new edge, or all of itself, in one frame when the limit leaves room, and keeps "
               "showing its last bake where it was made until then. A level that holds no usable bake or moved more than an "
               "eighth of its width bakes at once. When nothing else bakes in a frame, one part bakes even if it takes more. "
               "Lower values spread the bake over more frames and cut its spikes. 0 leaves the limit to "
               "\"rtx.terrainBaker.maxLevelBakesPerFrame\".");
    RTX_OPTION("rtx.terrainBaker", bool, keepBakingBounds, false,
               "With \"rtx.terrainBaker.bakeOnlyChangedLevels\", the height range the cascade levels bake and the area they "
               "cover follow the terrain drawn in the frame only when it reaches past them, with an eighth of room to spare, "
               "or when they have been more than twice as large as needed for 300 frames. The game draws only the terrain in "
               "view, so while the camera turns, the terrain's top, height and reach change from frame to frame, and every "
               "change makes every level bake whole in one frame. With this option the levels keep their height range and "
               "size, so a turning camera bakes only the levels that moved. The baked ground looks the same; the last level "
               "can cover a little more ground at a slightly lower resolution.");
    RTX_OPTION("rtx.terrainBaker", bool, debugDisableBaking , false, "Force disables rebaking every frame. Used for debugging only.")
    RTX_OPTION("rtx.terrainBaker", bool, debugDisableBinding, false, "Force disables binding of the baked terrain texture to the terrain meshes. Used for debugging only.");
    RTX_OPTION("rtx.terrainBaker", bool, disableBackFaceCulling, false, "Disables back-face culling for baked terrain instances. When enabled, all terrain will render as double-sided.");

    // Returns shared enablement composed of multiple enablement inputs
    static bool needsTerrainBaking();

    struct Material {
      friend class ImGUI; // <-- we want to modify these values directly.
      friend class TerrainBaker; // <-- we want to modify these values directly.

      RTX_OPTION("rtx.terrainBaker.material", bool, replacementSupportInPS, true, 
                 "Enables reading of secondary PBR replacement textures in pixel shaders when supported.\n"
                 "Current support is limitted to fixed function pipelines and programmable shaders with Shader Model 1.0.\n"
                 "When set to false or unsupported, an extra compute shader is used to preproces the secondary textures to make them compatible at an expense of performance and quality instead.\n"
                 "Requires \"rtx.terrainBaker.material.replacementSupportInPS_fixedFunction = True\" to apply for draw calls with fixed function graphics pipeline.\n"
                 "Requires \"rtx.terrainBaker.material.replacementSupportInPS_programmableShaders = True\" to apply for draw calls with programmable graphics pipeline.");
      RTX_OPTION("rtx.terrainBaker.material", bool, replacementSupportInPS_fixedFunction, true, 
                 "Enables reading of secondary PBR replacement textures in pixel shaders for games with fixed function graphics pipelines.\n"
                 "When set to false, an extra compute shader is used to preproces the secondary textures to make them compatible at an expense of performance and quality instead.\n"
                 "This parameter must be set at launch to apply.");
      RTX_OPTION_ENV("rtx.terrainBaker.material", bool, replacementSupportInPS_programmableShaders, true, "RTX_TERRAIN_BAKER_PS_REPLACEMENT_SUPPORT_IN_PROGRAMMABLE_SHADERS",
                 "[Experimental] Enables reading of secondary PBR replacement textures in pixel shaders for games with programmable graphics pipelines.\""
                 "When set to false, an extra compute shader is used to preproces the secondary textures to make them compatible at an expense of performance and quality instead.\n"
                 "This parameter must be set at launch to apply. The current support for this is limitted to draw calls with programmable shaders with Shader Model 1.0 only.\n"
                 "Draw calls with Shader Model 2.0+ will use the preprocessing compute pass.");
      RTX_OPTION("rtx.terrainBaker.material", bool, bakeReplacementMaterials, true, "Enables baking of replacement materials when they are present.");
      // ToDo disable by default
      RTX_OPTION_ENV("rtx.terrainBaker.material", bool, bakeSecondaryPBRTextures, true, "RTX_TERRAIN_BAKER_BAKE_SECONDARY_PBR_TEXTURES", 
                     "Enables baking of secondary textures in replacement materials when they are present.\n"
                     "Secondary textures are all PBR textures except for albedoOpacity. So that includes normal, roughness, etc.");
      RTX_OPTION("rtx.terrainBaker.material", uint32_t, maxResolutionToUseForReplacementMaterials, 8192, 
                 "Max resolution to use for preprocessing and baking of input replacement material textures other than color opacity which is used as is.\n"
                 "Applies only to a case when a preprocessing compute shader is used to support baking of secondary PBR materials.\n"
                 "Replacement materials need to be preprocessed prior to baking them and limitting the max resolution allows to balance the quality vs performance cost.");

      struct Properties {
        friend class ImGUI;
        friend class TerrainBaker; // <-- we want to modify these values directly.

        RTX_OPTION("rtx.terrainBaker.material.properties", float, roughnessAnisotropy, 0.f, "Roughness anisotropy. Valid range is <-1, 1>, where 0 is isotropic.");
        RTX_OPTION("rtx.terrainBaker.material.properties", float, emissiveIntensity, 0.f, "Emissive intensity.");
        RTX_OPTION("rtx.terrainBaker.material.properties", float, roughnessConstant, 0.7f, "Perceptual roughness constant. Valid range is <0, 1>.");
        RTX_OPTION("rtx.terrainBaker.material.properties", float, metallicConstant, 0.1f, "Metallic constant. Valid range is <0, 1>.");
        RTX_OPTION("rtx.terrainBaker.material.properties", Vector3, emissiveColorConstant, Vector3(0.0f, 0.0f, 0.0f), "Emissive color constant. Should be a color in sRGB colorspace with gamma encoding.");
        RTX_OPTION("rtx.terrainBaker.material.properties", bool, enableEmission, false, "A flag to determine if emission is enabled.");
        RTX_OPTION("rtx.terrainBaker.material.properties", float, displaceInFactor, 1.f,
                   "The max depth and height the baked terrain can support will be larger than the max \n"
                   "of any incoming draw call, which results in a loss of detail. When this is \n"
                   "too low, the displacement will lack detail. When it is too high, the lowest \n"
                   "and highest parts of the POM will flatten out.  This affects both displaceIn \n"
                   "and displaceOut, despite the name.");
      };
    };

    static struct CascadeMap {
      friend class ImGUI; // <-- we want to modify these values directly.
      friend class TerrainBaker; // <-- we want to modify these values directly.

      RTX_OPTION("rtx.terrainBaker.cascadeMap", bool, useTerrainBBOX, true, "Uses terrain's bounding box to calculate the cascade map's scene footprint.");
      RTX_OPTION("rtx.terrainBaker.cascadeMap", float, defaultHalfWidth, 1000.f, "Cascade map square's default half width around the camera [meters]. Used when the terrain's BBOX couldn't be estimated.");
      RTX_OPTION("rtx.terrainBaker.cascadeMap", float, defaultHeight, 1000.f, "Cascade map baker's camera default height above the in-game camera [meters]. Used when the terrain's BBOX couldn't be estimated.");
      RTX_OPTION("rtx.terrainBaker.cascadeMap", float, levelHalfWidth, 10.f, "First cascade level square's half width around the camera [meters].");
      RTX_OPTION_ARGS("rtx.terrainBaker.cascadeMap", uint32_t, maxLevels, 8, "Max number of cascade levels.",
                      args.minValue = 1,
                      args.maxValue = 16,
                      args.environment = "RTX_TERRAIN_BAKER_MAX_CASCADE_LEVELS");
      RTX_OPTION_ARGS("rtx.terrainBaker.cascadeMap", uint32_t, levelResolution, 4096, "Texture resolution per cascade level.",
                      args.minValue = 1,
                      args.maxValue = 32 * 1024,
                      args.environment = "RTX_TERRAIN_BAKER_LEVEL_RESOLUTION");
      RTX_OPTION("rtx.terrainBaker.cascadeMap", bool, expandLastCascade, true, 
                 "Expands the last cascade's footprint to cover the whole cascade map.\n"
                 "This ensures whole terrain surface has valid baked texture data to sample from\n"
                 "even if there isn't enough cascades generated (due to the current settings or limitations).");
    } cascadeMap;
    
    // RTX OPTIONS

  private:
    struct BakingParameters {
      uint32_t numCascades;
      uint2 cascadeMapSize;
      VkExtent2D cascadeLevelResolution;
      VkExtent2D cascadeMapResolution;

      Matrix4 sceneView;  // View matrix for a camera looking along scene's forward axis
      Matrix4 inverseSceneView;
      std::vector<Matrix4> bakingCameraOrthoProjection;  // Ortho projections to bake for all cascades
      Matrix4 viewToCascade0TextureSpace; // Matrix transforming viwe coordinates to 1st cascade texture space
      float zNear;
      float zFar;
      float lastCascadeScale; // Scale applied on last cascade's size to expand it to cover the whole cascade map span
      // Each level's center minus level 0's, in level 0's texture space (TerrainArgs::cascadeOffsets). Zero unless the
      // levels snap (rtx.terrainBaker.bakeOnlyChangedLevels).
      std::array<Vector2, 16> cascadeOffsets {};
      // Where each level lies, to carry its ground paint over when it moves.
      std::array<ground_ratio::LevelPlace, 16> levelPlaces {};
      // A key per level of everything that decides where a texel lies in the world except its centre: its size, the level
      // resolution and the atlas layout. A bake can stay at its old centre only while this is the same.
      // The baking camera's height and depth range move no texel, so they are left out.
      std::array<uint64_t, 16> levelFrames {};
      uint32_t frameIndex = kInvalidFrameIndex;  // Frame index for which the parameters have been calculated
    };
    // Bakes a ground draw as the ratio of its plain, white and black passes (documentation/ShaderMaterialProbe.md,
    // "Ground composites"). Returns false, having drawn nothing, when the draw's blend state cannot be resolved.
    bool bakeGroundRatio(Rc<RtxContext> ctx, const DxvkContextState& dxvkCtxState, const frontend::RasterDrawInfo& info,
                         const std::function<void(const frontend::RasterPass&)>& draw);
    void logGroundStats(Rc<DxvkContext> ctx);
    // rtx.terrainBaker.bakeOnlyChangedLevels: the key of a draw's inputs, and the levels it changes.
    uint64_t drawInputs(const DxvkContextState& dxvkCtxState, const frontend::RasterDrawInfo& info,
                        const OpaqueMaterialData* replacementMaterial, uint32_t frame) const;
    void addLevelInputs(uint32_t level, uint64_t inputs);
    bool levelBakes(uint32_t level) const;
    void decideLevels();
    // rtx.terrainBaker.maxLevelBakesPerFrame: holds back levels past the frame's budget (documentation/TerrainSystem.md,
    // "Bake budget").
    void scheduleLevels(bool kept);
    // Sets a level's texels to bake in this frame from its blocks, or from the band its move uncovered.
    void setBakeRects(uint32_t level, uint32_t blocks);
    // Whether the draws over the texels a level kept when it moved are those of the bake that made them.
    bool keptDrawsMatch(uint32_t level) const;
    // The texels a level's paint covers (LevelState::painted): moved with the paint, grown by this frame's bake, and the
    // blocks where this frame's draws cover texels outside them.
    void movePaint(uint32_t level, const ground_ratio::LevelShift& shift);
    void addPaint(uint32_t level);
    uint32_t findUnpainted(uint32_t level) const;
    void endLevels(uint32_t frame);
    bool gatherAndPreprocessReplacementTextures(Rc<RtxContext> ctx, const frontend::RasterDrawInfo& info, OpaqueMaterialData* replacementMaterial, std::vector<RtxGeometryUtils::TextureConversionInfo>& replacementTextures);
    void updateMaterialData(Rc<RtxContext> ctx);
    void onFrameBegin(Rc<RtxContext> ctx, const DxvkContextState& dxvkCtxState);
    void registerTerrainMesh(Rc<RtxContext> ctx, const DxvkContextState& dxvkCtxState, const frontend::RasterDrawInfo& info);
    void calculateTerrainBBOX(const uint32_t currentFrameIndex);
    void calculateBakingParameters(Rc<RtxContext> ctx, const DxvkContextState& dxvkCtxState);
    void updateTextureFormat(const DxvkContextState& dxvkCtxState);
    void calculateCascadeMapResolution(const Rc<DxvkDevice>& device);
    const RtxMipmap::Resource& getTerrainTexture(Rc<DxvkContext> ctx, RtxTextureManager& textureManager, ReplacementMaterialTextureType::Enum textureType, uint32_t width, uint32_t height);
    void clearMaterialTexture(Rc<DxvkContext> ctx, ReplacementMaterialTextureType::Enum textureType);
    static bool isPSReplacementSupportEnabled(const frontend::RasterDrawInfo& info);
    VkClearColorValue getClearColor(ReplacementMaterialTextureType::Enum textureType);

    BakingParameters m_bakingParams;
    // The camera's position across the up axis along the scene's right and forward axes, and the view's center there,
    // which is the camera's own unless the levels snap.
    float m_cameraRight = 0.f;
    float m_cameraForward = 0.f;
    float m_snapRight = 0.f;
    float m_snapForward = 0.f;
    float m_levelZeroHalfWidth = 1.f;
    // rtx.terrainBaker.keepBakingBounds: the terrain's height range along the scene's up axis and the half width the
    // cascade levels cover around the camera.
    level_budget::KeptSpan m_keptHeight;
    level_budget::KeptSpan m_keptReach;

    struct TextureKey {
      uint16_t width;
      uint16_t height;
      uint16_t /*ReplacementMaterialTextureType::Enum*/ textureType;
      
      XXH64_hash_t calculateHash() const {
        return hashStructByMemory<TextureKey,
            &TextureKey::width,
            &TextureKey::height,
            &TextureKey::textureType>(*this);
      }
    };

    fast_unordered_cache<Resources::Resource> m_stagingTextureCache;

    // Replacement textures with an sRGB format, read without the sampler's decode. The cascades hold gamma-encoded colour
    // like the game's own textures, and the renderer decodes it at the hit. By the cookie of the texture's own view.
    struct EncodedTexture {
      TextureRef texture;
      uint32_t lastFrame = 0;
    };
    std::unordered_map<uint64_t, EncodedTexture> m_encodedTextures;
    TextureRef& encodedTexture(const Rc<RtxContext>& ctx, TextureRef& texture);

    VkFormat m_terrainRtColorFormat = VK_FORMAT_UNDEFINED;

    class AxisAlignedBoundingBoxLink {
    public:
      AxisAlignedBoundingBoxLink(const AxisAlignedBoundingBox& objectBounds, const Matrix4& objectToWorld);
      AxisAlignedBoundingBox calculateAABBInWorldSpace();

    private:
      const AxisAlignedBoundingBox aabbObjectSpace;
      const Matrix4 objectToWorld;
    };

    std::list<AxisAlignedBoundingBoxLink> m_terrainMeshBBOXes;

    // Terrain BBOX found during previous frame
    AxisAlignedBoundingBox m_bakedTerrainBBOX = {
      -Vector3(cascadeMap.defaultHalfWidth()),
      Vector3(cascadeMap.defaultHalfWidth()) };          

    // Frame index for which the terrain BBOX has been calculated
    // -1 to avoid aliasing on frame 0, since this value is checked for a match a frame later
    uint32_t m_terrainBBOXFrameIndex = kInvalidFrameIndex - 1;

    // Since blending of anything but the material textures is not supported 
    // baked terrain uses the first material data properties it sees in a frame
    bool m_hasInitializedMaterialDataThisFrame = false;

    // Made optional since it requires valid explicit parameters specified on construction
    std::optional<MaterialData> m_materialData;

    float m_currFrameMaxDisplaceIn = 0.f;
    float m_prevFrameMaxDisplaceIn = 0.f;

    float m_currFrameMaxDisplaceOut = 0.f;
    float m_prevFrameMaxDisplaceOut = 0.f;

    // Set to true when m_materialData needs to be updated to reflect latest changes.
    bool m_needsMaterialDataUpdate = false;

    // Tracks per-frame cascade image creation/resizing. Cleared in onFrameEnd.
    bool m_cascadeCompositionChangedThisFrame = false;
    
    // Set to true when a button is clicked in the GUI, tracks all incoming uv densities for a frame and changes displaceInFactor to the resulting value.
    bool m_calculatingDisplaceInFactor = false;
    float m_calculatedDisplaceInFactor = 1.0f;
    // UI button click may come in mid frame, so set a transient bool, then start actually calculating it next frame.
    mutable bool m_calculateDisplaceInFactorNextFrame = false;

    struct BakedTexture {
      // Baked texture needs to be retained for at least a frame after it was baked so that 
      // a bound terrain material is consistent (i.e. bounds same texture types) across all draw calls
      // even if a draw does not bake into all PBR textures that all draws combined in a frame do.
      // Note the consistency is only ensured for a frame in which no new texture types have been added.
      // 1: means current frame only
      const uint8_t kNumFramesToRetainBakedTexture = 2;
      
      RtxMipmap::Resource texture;
      uint8_t numFramesToRetain = 0;

      bool isBaked() {
        return numFramesToRetain > 0;
      }

      void markAsBaked() {
        numFramesToRetain = kNumFramesToRetainBakedTexture;
      }

      void onFrameEnd(Rc<DxvkContext> ctx);

    };

    BakedTexture m_materialTextures[ReplacementMaterialTextureType::Count];

    // Per cascade level (rtx.terrainBaker.bakeOnlyChangedLevels): the key of the draws that went into it this frame, the
    // key and placement of the bake it holds, and whether it bakes in this frame.
    static constexpr uint16_t kUnknownTiles = 0xFFFF;
    enum class LevelDecision : uint8_t { Kept, EveryLevel, Unbaked, Recentred, Uncovered, Spread, Refresh, Deferred, Count };
    // A draw that went into a level, for keptDrawsMatch. A draw without ground bounds goes into all of it.
    struct LevelDraw {
      uint64_t inputs = 0;
      Vector3 min;
      Vector3 max;
      bool everywhere = false;
    };
    struct LevelState {
      uint64_t frameInputs = 0;
      uint64_t placement = 0;
      uint64_t bakedInputs = 0;
      uint64_t bakedPlacement = 0;
      bool valid = false;
      bool bakes = true;
      // The place of the bake the level holds and its texels in the cascade image. Without width it holds none.
      ground_ratio::LevelPlace bakedPlace;
      VkRect2D bakedTexels {};
      // BakingParameters::levelFrames of the bake the level holds.
      uint64_t bakedFrame = 0;
      // The frames the level has waited for its bake under rtx.terrainBaker.maxLevelBakesPerFrame.
      uint32_t waited = 0;
      // Why the level bakes in this frame, for logLevelReport.
      LevelDecision decision = LevelDecision::Unbaked;
      // The texels that bake in this frame, in the level's own texel space. Ground draws are clipped to them.
      std::vector<ground_ratio::Rect> bakeRects;
      // The blocks (ground_ratio::BlockGrid) that bake in this frame, and those a bake spread over frames has left.
      uint32_t frameBlocks = 0;
      uint32_t pendingBlocks = 0;
      // A spread bake is under way, started with or last continued with these draws.
      bool spreading = false;
      uint64_t pendingInputs = 0;
      // The level moved and bakes only the band it uncovered (rtx.terrainBaker.bakeOnlyUncoveredTexels), keeping keptRect.
      bool uncoveredOnly = false;
      // The level bakes all its texels in one frame: it cannot carry its paint over to where it is now unmoved.
      bool wholeOnly = true;
      // The level had to bake whole after some draws of the frame had passed it by, so it bakes again.
      bool rebake = false;
      ground_ratio::LevelShift shift;
      ground_ratio::Rect keptRect;
      // Per block, the scratch tiles its last whole bake took (kUnknownTiles before one), and those of this frame.
      std::array<uint16_t, ground_ratio::kMaxLevelBlocks> blockTiles;
      std::array<uint16_t, ground_ratio::kMaxLevelBlocks> frameBlockTiles {};
      // The draws that went into the level in this frame and in the bake it holds, in draw order.
      std::vector<LevelDraw> frameDraws;
      std::vector<LevelDraw> bakedDraws;
      // Per block, the texels each draw painted into the level, as its footprint under paintedWorldToClip, clipped to the
      // texels it baked into and to the block, and keyed by paintKey.
      std::array<std::vector<level_budget::Painted<ground_ratio::Rect>>, ground_ratio::kMaxLevelBlocks> painted;
      Matrix4 paintedWorldToClip;
      // The blocks where a draw of the last frame covers texels the level's paint does not (documentation/TerrainSystem.md,
      // Unpainted texels). They bake first and cannot wait for the bake budget.
      uint32_t unpaintedBlocks = 0;
      LevelState() {
        blockTiles.fill(kUnknownTiles);
      }
    };
    std::vector<LevelState> m_levels;
    // The level's pending blocks in the order they bake: those with unpainted texels first.
    static std::vector<uint32_t> bakeOrder(const LevelState& level, const ground_ratio::BlockGrid& grid);
    static void clearPaint(LevelState& level);
    // A key for the mesh a draw paints: its ground bounds, or one key for all draws that go into all of a level.
    static uint64_t paintKey(const LevelDraw& draw);
    // Per level, the frames with terrain draws that kept it and that baked it, by reason, since the last report.
    std::vector<std::array<uint32_t, size_t(LevelDecision::Count)>> m_levelDecisions;
    // Why a level could not wait for its bake under a bake budget, by level bakes since the last report, and the frames
    // in which three or more levels could not wait.
    enum class UrgentReason : uint8_t { NoBake, TexelsMoved, FrameChanged, MovedFar, Count };
    std::array<uint32_t, size_t(UrgentReason::Count)> m_urgentReasons {};
    uint32_t m_urgentFrames = 0;
    // The next level the periodic refresh rebakes, and the frame of the last refresh.
    uint32_t m_refreshLevel = 0;
    uint32_t m_lastRefreshFrame = 0;
    // The texture types of the last frame that baked, kept alive while every level skips.
    uint32_t m_typesBaked = 0;
    uint32_t m_typesBakedThisFrame = 0;
    bool m_levelsDrawnThisFrame = false;
    // Levels baked and skipped since the last stats line, and in the last frame with terrain draws.
    struct LevelStats {
      uint64_t baked = 0;
      uint64_t skipped = 0;
      uint32_t lastBaked = 0;
      uint32_t lastLevels = 0;
      // Ground scratch tiles of the frame being baked and of the last frame with terrain draws.
      uint32_t frameTiles = 0;
      uint32_t lastTiles = 0;
    } m_levelStats;

    Rc<DxvkSampler> m_terrainSampler;

    // The ground ratio bake's scratch tile: the plain pass (with its alpha, cleared to a sentinel that marks covered
    // texels), and the white and black passes.
    Resources::Resource m_groundPlain;
    Resources::Resource m_groundWhite;
    Resources::Resource m_groundBlack;
    // The plain pass's depth in the scratch tile, which the white and black passes test equal against.
    Rc<DxvkImage> m_groundDepth;
    Rc<DxvkImageView> m_groundDepthView;
    // One height key per albedo cascade texel (ground_ratio::kEmptyHeight where no pass wrote depth), in the albedo
    // cascades' layout.
    Resources::Resource m_groundHeight;
    // One cascade level's paint, while it moves to the level's new place.
    Resources::Resource m_groundMoved;
    void ensureGroundMoved(Rc<RtxContext> ctx, const VkExtent3D& size, VkFormat format);
    // With rtx.materialProbe.logCensus: the ground draws baked in the sampled frame, per level, in draw order, for the
    // line naming which surfaces drew over which.
    struct GroundWrite {
      uint64_t surface = 0;
      uint32_t level = 0;
      int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
      bool blended = false;
      bool depthTest = false;
      bool depthWrite = false;
      uint32_t depthOp = 7;
    };
    std::vector<GroundWrite> m_groundWrites;
    void logGroundWriters(uint32_t frame);
    // The frame whose baking levels were last cleared for the ground bake.
    uint32_t m_groundLevelsPrepared = kInvalidFrameIndex;
    // With the ground bake: clears the colour and height of every level that bakes in this frame, once, before any draw
    // goes into them.
    void prepareGroundLevels(Rc<RtxContext> ctx);
    // Ground bake counts since the last stats line, and the GPU time of the ground bakes of one sampled frame.
    struct GroundStats {
      uint64_t draws = 0;
      uint64_t tiles = 0;
      uint64_t unsupportedBlend = 0;
      uint64_t skippedDraws = 0;
      uint32_t frames = 0;
      bool bakedThisFrame = false;
      // Timestamp pairs around each ground bake of the sampled frame, read a few frames later.
      std::vector<Rc<DxvkGpuQuery>> queries;
      uint32_t queriesUsed = 0;
      uint32_t sampledFrame = UINT32_MAX;
      uint32_t sampledDraws = 0;
      double lastSampleMs = -1.0;
      uint32_t lastSampleDraws = 0;
      uint32_t lastSampleFrame = 0;
    } m_groundStats;
  };
}