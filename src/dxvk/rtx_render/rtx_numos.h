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
#include <optional>

#include "rtx_common_object.h"
#include "../../util/util_vector.h"
#include "rtx_option.h"
#include "rtx_resources.h"

namespace numos {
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
    RTX_OPTION("rtx.numos", bool, logLights, false,
      "Logs the direction, strength and cloud shading of the sun and moon lights of every ray traced frame, as they are "
      "handed to the light manager. For tests: the log grows by one line per light and frame.");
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
    numos::Renderer& renderer();

    // The sky a frontend reads from the game itself (rtx.gameSky): the directions towards its sun and moon (engine
    // space), whether its moon is the night's light, and its clock. While set and rtx.atmosphere.timeCycleEnable is
    // off, it places NUMOS's sun this frame in place of rtx.atmosphere.sunElevation and sunRotation, without changing
    // those options. The moon, while it is the night's light, takes the first moon's place. The clock, when given, sets
    // the time of day the stars and the real moon turn with. Empty gives the sky back to the options. Render thread.
    struct GameSky {
      Vector3 towardSun { 0.0f, 1.0f, 0.0f };
      std::optional<Vector3> towardMoon;
      bool moonIsDominant = false;
      std::optional<float> timeOfDayHours;
      bool clockRunning = true;
    };
    void setGameSky(const std::optional<GameSky>& sky) { m_gameSky = sky; }
    // What the game's sky did in the last frame, for the menus.
    struct GameSkyState {
      bool set = false;       // a frontend gives the game's sky
      bool applied = false;   // it placed the sun (false while the time cycle runs or NUMOS is off)
      float elevationDeg = 0.0f;
      float rotationDeg = 0.0f;
      bool moonApplied = false;  // the game's moon placed the first moon
      float moonElevationDeg = 0.0f;
      float moonRotationDeg = 0.0f;
      std::optional<float> timeOfDayHours;  // the game's clock, when it gives one
      bool clockRunning = true;
    };
    const GameSkyState& gameSkyState() const { return m_gameSkyState; }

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
    std::optional<GameSky> m_gameSky;
    GameSkyState m_gameSkyState;
    bool m_postDepthDone = false;  // dispatchPostDepth ran since this frame's beginFrame
    bool m_argsCleared = false;    // the args buffer was zeroed once (it is read even while NUMOS is off)
  };

}
