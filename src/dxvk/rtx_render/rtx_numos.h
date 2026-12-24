#pragma once

#include <string>

// Fork: the NUMOS sky provider (submodules/numos) in Remix, while rtx.skyMode is Numos.
//
// Frame flow (rtx_context.cpp):
//   updateRaytraceArgsConstantBuffer  -> beginFrame: settings, camera and scene inputs, NUMOS's
//                                        pre-scene GPU work, the args CB, the sun/moon/lightning
//                                        lights, and the sky fields of RaytraceArgs.
//   bindCommonRayTracingResources     -> bindCommonResources: NUMOS's outputs at slots 200-213.
//   right after dispatchPathTracing   -> dispatchPostDepth: the screen-space clouds, which read this
//                                        frame's primary linear view Z.
//   composite                         -> outputs() / gpu() / argsBuffer() for the cloud composite and
//                                        the aerial perspective.
//
// NUMOS's AtmosphereArgs reach the shaders in their own constant buffer (skyArgs), never inside
// RaytraceArgs. Radiance NUMOS produces carries its pre-exposure (FrameOutputs::radianceScale); the
// lights get it divided out here and the shaders through RaytraceArgs::skyRadianceUnscale.

#include <memory>

#include "rtx_common_object.h"
#include "rtx_option.h"
#include "rtx_resources.h"

namespace numos {
  struct AtmosphereArgs;
  struct FrameInputs;
  struct FrameOutputs;
  struct Settings;
  struct WeatherSnapshot;
  class Renderer;
  enum class PassId : uint32_t;
}

struct RaytraceArgs;  // shared C++/Slang struct, global namespace

namespace dxvk {

  class RtxContext;
  class NumosGpu;

  // How much of the v3 haze's fog the indirect rays that reach the sky see (rtx.skyProvider.indirectHaze).
  enum class IndirectHaze : int {
    Off = 0,
    Automatic,
    Full,
  };

  class RtxNumos : public CommonDeviceObject {
  public:
    RTX_OPTION_FLAG("rtx.skyProvider", bool, argsProbe, false, RtxOptionFlags::NoSave,
      "Diagnostic: paint every sky miss green when the ray tracing passes read this frame's NUMOS AtmosphereArgs "
      "from their constant buffer (skyArgs), red when they read anything else (a stale or unbound buffer).");
    RTX_OPTION_FLAG("rtx.skyProvider", uint32_t, worldChangeCount, 0, RtxOptionFlags::NoSave,
      "Host signal: bump this (any new value) when the world under the camera may be a different one (a save "
      "loaded, an interior or another worldspace entered), through the remix API's SetConfigVariable. The sky "
      "provider then discards what it measured about the old world (NUMOS's automatic ground level), and the VRAM "
      "budget releases GPU memory the old world held (see rtx.vramBudget.enable). A teleport "
      "that moves the camera far (rtx.atmosphere.cloudAnchorCutKm) is detected without it.");
    RTX_OPTION("rtx.skyProvider", IndirectHaze, indirectHaze, IndirectHaze::Full,
      "How much of the v3 haze's fog the sky light gathered by indirect rays passes through. 0: Off, the indirect "
      "rays see the sky without fog. 1: Automatic, the fog fades out of the indirect sky light while the fog is thin "
      "(its vertical optical depth from the ground below rtx.skyProvider.indirectHazeMinFogDepth) and is fully in "
      "from twice that depth. 2: Full, every indirect ray that reaches the sky is fogged. Off and thin fog in "
      "Automatic skip the fog's cost on every indirect sky ray, which is large where much of the sky is visible. "
      "Reflections in mirrors, glass and water, and the camera's view of the sky, always keep the full fog.");
    RTX_OPTION_ARGS("rtx.skyProvider", float, indirectHazeMinFogDepth, 0.05f,
      "Automatic indirect haze (rtx.skyProvider.indirectHaze 1): the fog's vertical optical depth from the ground "
      "up, below which the indirect sky light skips the fog. The fog is fully in from twice this depth. A clear "
      "day's thin ground fog is about 0.02. 0 keeps the fog whenever there is any.",
      args.minValue = 0.0f, args.maxValue = 10.0f);
    RTX_OPTION("rtx.numos", bool, cloudMotionVectors, true,
      "Gives pixels where the clouds hide the surface behind them the clouds' own depth and screen-space motion "
      "vectors, which the upscalers, ray reconstruction and frame generation read. Without it they move the clouds "
      "with the geometry under them. The clouds are reprojected as fixed in the world, without their wind drift.");
    RTX_OPTION_ARGS("rtx.numos", float, cloudMotionVectorCoverage, 0.5f,
      "The cloud opacity (1 - transmittance) from which a pixel takes the clouds' motion vectors and depth "
      "(rtx.numos.cloudMotionVectors). The motion vectors blend from the surface's to the clouds' over 0.15 either "
      "side of it, and the depth switches at the value itself.",
      args.minValue = 0.0f, args.maxValue = 1.0f);
    RTX_OPTION("rtx.numos", bool, gameFogInHaze, false,
      "V3 haze: adds the game's own fog (the fixed-function fog it draws) to the haze. The haze's fog becomes the "
      "denser of the configured fog and the game's, and takes the game's fog colour as the game's fog gets the "
      "denser one. Distances follow the game's units (rtx.atmosphere.unitsPerMeter). The game's fog fades in and "
      "out over about half a second. Turn it on for games whose fog matters to the look (weather, interiors, "
      "night), since the v3 haze replaces the game's fog. Underwater fog (denser than "
      "rtx.volumetrics.waterFogDensityThreshold) and fog replaced by a translucent medium are left out.");

    explicit RtxNumos(DxvkDevice* device);
    ~RtxNumos();

    // True while rtx.skyMode selects NUMOS and its shaders loaded.
    bool active() const;

    // True while rtx.skyMode selects NUMOS and rtx.atmosphere.hazeMode selects its v3 haze or the haze
    // reference. The haze then owns the air in front of every pixel: Remix's volumetrics are off (only the
    // consumer cache stays, for particles and decals) and the depth-based fog is not applied. Render thread.
    static bool hazeReplacesVolumetrics();

    // Registers every NUMOS pass the settings can dispatch for compilation while rtx.skyMode selects NUMOS
    // (RtxInitializer's shader prewarm). Only the selected cloud render variant is registered.
    void prewarmShaders();

    void beginFrame(RtxContext& ctx, RaytraceArgs& constants);
    void setMissLinearViewZ(float missLinearViewZ) { m_missLinearViewZ = missLinearViewZ; }
    void dispatchPostDepth(RtxContext& ctx, const Resources::RaytracingOutput& rtOutput);
    void bindCommonResources(RtxContext& ctx);
    // The composite's NUMOS inputs (composite_binding_indices.h) and its CompositeArgs sky fields.
    void bindCompositeResources(RtxContext& ctx, uint32_t& skyProviderActive, float& skyWorldUnitsPerKm,
                                float& skyRadianceScale, uint32_t& skyHostSkyOverride, uint32_t& skyCloudsValid);

    // This frame's outputs, or null while NUMOS is not rendering.
    const numos::FrameOutputs* outputs() const;
    // The composite folds NUMOS's layer (clouds, aerial perspective) into the upscaler's
    // bias-current-colour mask this frame (CompositeArgs::skyWriteBiasMask): NUMOS is rendering and the
    // active upscaler reads the mask (DLSS, Ray Reconstruction, FSR). The upscalers pass the mask whenever
    // this holds, their own anti-ghost option aside.
    bool writesUpscalerBiasMask() const;
    // The composite gives cloud-covered pixels the clouds' depth and motion vectors this frame
    // (CompositeArgs::cloudMotionVectors): NUMOS is rendering and rtx.numos.cloudMotionVectors is on.
    bool writesCloudMotionVectors() const;
    NumosGpu& gpu();
    const Rc<DxvkBuffer>& argsBuffer() const { return m_argsBuffer; }
    // The weight of the v3 haze's fog on the indirect sky light this frame (rtx.skyProvider.indirectHaze), and the fog's
    // vertical optical depth it was taken from.
    float indirectHazeWeight() const { return m_indirectHazeWeight; }
    float indirectHazeFogDepth() const { return m_indirectHazeFogDepth; }
    numos::Renderer& renderer();

  private:
    struct Impl;  // NUMOS types stay out of this header, which dxvk_objects.h spreads everywhere

    void loadNightSky();
    // Whether the pass's pipeline has compiled. Never waits for the compile.
    bool pipelineReady(RtxContext& ctx, numos::PassId pass);
    // Whether every pass NUMOS cannot render without has its pipeline compiled.
    bool corePipelinesReady(RtxContext& ctx);
    // Switches off, in this frame's settings, the optional passes whose pipelines are still compiling.
    void holdBackUncompiledPasses(RtxContext& ctx, numos::Settings& settings);
    void syncLights(RtxContext& ctx, const numos::FrameOutputs& outputs);
    // Sets m_indirectHazeWeight from rtx.skyProvider.indirectHaze and this frame's fog.
    void updateIndirectHazeWeight(const numos::AtmosphereArgs& args);
    void dropLights();
    void gatherLocalLights(RtxContext& ctx);
    // Bakes the gobos of the lights gatherLocalLights gave a layer into the haze's light shaping atlas.
    void bakeShapingAtlas(RtxContext& ctx, const Resources::RaytracingOutput& rtOutput);
    // Reads the strikes the game reports (__sky.lightningStrike) into this frame's inputs.
    void readGameLightning(numos::Settings& settings, numos::FrameInputs& in);
    // Fills the game's fog (rtx.numos.gameFogInHaze, rtx_numos_game_fog.h) into this frame's inputs.
    void readGameFog(RtxContext& ctx, bool cut, numos::FrameInputs& in);

    std::unique_ptr<Impl> m_impl;
    Rc<DxvkBuffer> m_argsBuffer;
    bool m_rendering = false;
    bool m_nightSkyLoaded = false;
    float m_missLinearViewZ = 0.0f;
    uint32_t m_frameIndex = 0;
    uint32_t m_lastCameraCutFrame = 0;
    uint32_t m_lastWorldChangeCount = 0;  // rtx.skyProvider.worldChangeCount last seen
    std::string m_lastGameStrike;         // the last __sky.lightningStrike value seen
    bool m_hostSkyOverride = false;
    bool m_postDepthDone = false;  // dispatchPostDepth ran since this frame's beginFrame
    bool m_argsCleared = false;    // the args buffer was zeroed once (it is read even while NUMOS is off)
    float m_indirectHazeWeight = 1.0f;
    float m_indirectHazeFogDepth = 0.0f;
  };

}
