#pragma once

#include <cstdint>
#include <vector>

#include "../dxvk_include.h"
#include "rtx_common_object.h"
#include "rtx_frontend_interface.h"
#include "rtx_host_particles.h"
#include "rtx_option.h"
#include "rtx_resources.h"
#include "rtx_tagged_particles.h"
#include "rtx_texture.h"

namespace dxvk {

  class RtxContext;
  struct DxvkContextState;

  // Raster particles: emitters simulated on the GPU and drawn in linear HDR over the path-traced frame, after the
  // upscaler and before the post-processing stack. They are not part of the ray-traced scene.
  // documentation/RasterParticles.md describes how it works and how it meets the other systems.
  class RtxRasterParticles : public CommonDeviceObject {
  public:
    RTX_OPTION("rtx.rasterParticles", bool, enable, false,
               "Simulates and draws raster particles (rain, snow and emitters a game creates) over the rendered frame. "
               "They are lit by the volumetric radiance cache, depth-tested against the scene and drawn before tone "
               "mapping, but they are not seen in reflections, refractions or shadows.");
    RTX_OPTION_ARGS("rtx.rasterParticles", int, budget, 65536,
                    "The most raster particles alive at once, over all emitters. Each takes 64 bytes of video memory. "
                    "An emitter that finds no room in the pool spawns nothing.",
                    args.minValue = 1024, args.maxValue = 1 << 20);
    RTX_OPTION_ARGS("rtx.rasterParticles", int, spawnBudget, 8192,
                    "The most raster particles spawned per frame, over all emitters. Requests above it are scaled down "
                    "evenly. Each spawn of a sheltered emitter traces up to two rays.",
                    args.minValue = 64, args.maxValue = 1 << 18);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, rain, 0.0f,
                    "Rain amount (0..1) added to the weather's own amount. With a sky provider the weather presets "
                    "set the amount (weather.rain), or the game through __precip.amount.",
                    args.minValue = 0.0f, args.maxValue = 1.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, snow, 0.0f,
                    "Snow amount (0..1) added to the weather's own amount (weather.snow, or __precip.amount).",
                    args.minValue = 0.0f, args.maxValue = 1.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, rainSpawnRate, 30000.0f,
                    "Rain drops spawned per second at a rain amount of 1, in a volume of 28 x 28 x 16 metres around "
                    "the camera.", args.minValue = 0.0f, args.maxValue = 500000.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, rainOpacity, 0.3f,
                    "Opacity of a rain streak at its centre.", args.minValue = 0.0f, args.maxValue = 1.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, rainSpeed, 9.0f,
                    "Fall speed of rain drops, in metres per second.", args.minValue = 0.0f, args.maxValue = 50.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, rainStreakSeconds, 0.025f,
                    "Length of a rain streak, as the time a drop takes to fall it. Longer streaks read as faster rain.",
                    args.minValue = 0.0f, args.maxValue = 0.5f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, snowSpawnRate, 4000.0f,
                    "Snow flakes spawned per second at a snow amount of 1, in a volume of 24 x 24 x 12 metres around "
                    "the camera.", args.minValue = 0.0f, args.maxValue = 500000.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, snowOpacity, 0.9f,
                    "Opacity of a snow flake at its centre.", args.minValue = 0.0f, args.maxValue = 1.0f);
    RTX_OPTION("rtx.rasterParticles", bool, shelter, true,
               "Precipitation stops under roofs and other cover: a spawn with geometry above it is dropped, and a drop "
               "dies where its path meets the scene. Costs up to two rays per spawn.");
    RTX_OPTION_ARGS("rtx.rasterParticles", float, lightGain, 1.0f,
                    "Multiplies the light the particles reflect.", args.minValue = 0.0f, args.maxValue = 100.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, backgroundLight, 1.0f,
                    "How much of the sky and ground around a rain drop it shows as its own light, as a water drop "
                    "refracts them. 0: lit by the volumetric radiance cache and the ambient light only. "
                    "Snow does not take it.",
                    args.minValue = 0.0f, args.maxValue = 4.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, ambient, 0.0f,
                    "A constant light, in the scene's radiance units before exposure, added to the volumetric radiance "
                    "cache's light, for scenes where that cache holds no sky light.",
                    args.minValue = 0.0f, args.maxValue = 100000.0f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, anisotropy, 0.3f,
                    "Forward scattering of the light the particles reflect (-1..1): above 0 they are brighter looking "
                    "toward a light.", args.minValue = -0.99f, args.maxValue = 0.99f);
    RTX_OPTION_ARGS("rtx.rasterParticles", float, minWidthPixels, 1.5f,
                    "Particles narrower than this many output pixels are widened and faded in proportion, so distant "
                    "ones do not flicker.", args.minValue = 0.0f, args.maxValue = 8.0f);
    RTX_OPTION("rtx.rasterParticles", bool, hideAtViewModel, true,
               "Hides particles at pixels covered by the view model (first-person hands and weapon), whose depth does "
               "not match the world camera's.");
    RTX_OPTION_ARGS("rtx.rasterParticles", int, debugView, 0,
                    "Raster particle debug view. 0: Off, 1: Overdraw (each fragment adds a constant orange).",
                    args.minValue = 0, args.maxValue = 1);

    RTX_OPTION_ARGS("rtx.rasterParticles", int, taggedParticles, 0,
                    "How the particles a game draws itself (rtx.particleTextures) are drawn. Works for Direct3D 9 games.\n"
                    "0: Path traced. 1: Automatic, which rasterizes ordinary blended particles such as smoke, dust and steam, "
                    "and path traces those that add light, such as fire and sparks. 2: All rasterized.\n"
                    "Rasterized particles cost much less, but light nothing and cast no shadows. They are missing from USD "
                    "scene captures and cannot be picked in the menu, so use 0 for both. "
                    "rtx.rasterParticleTextures and rtx.pathTracedParticleTextures choose for single textures. "
                    "Does not need rtx.rasterParticles.enable.",
                    args.minValue = 0, args.maxValue = 2);
    RTX_OPTION("rtx.rasterParticles", bool, taggedParticlesInReflections, false,
               "Keeps the game's rasterized particles visible in mirrors, water and glass, by also path tracing a copy "
               "that only reflected, refracted and indirect rays see. The copy brings back the cost of building its "
               "geometry for ray tracing every frame, and the rays that cross it. Without it, rasterized particles are "
               "missing from reflections.");

    explicit RtxRasterParticles(DxvkDevice* device);
    ~RtxRasterParticles() = default;

    void showImguiSettings();

    // Simulates and draws every live emitter into the final output. Returns at once when nothing is live.
    void dispatch(RtxContext& ctx, DxvkContextState& contextState, const Resources::RaytracingOutput& rtOutput);

    // A batch of host particles (remixapi_DrawParticleBatch) in world space.
    struct HostBatch {
      std::vector<host_particles::Vertex> vertices;
      // A texture's hash, 0 for white.
      uint64_t texture = 0;
      // remixapi_ParticleBatchInfo::flags.
      uint32_t flags = 0;
      bool additive = false;
      Vector3 emission { 0.0f };
      float softDistance = 0.0f;
      float skyLight = 0.0f;
    };

    // Queues a host batch for this frame's draw, which takes every batch queued since the last one.
    // Runs on the render thread, in order with the frame's instances.
    void queueHostBatch(RtxContext& ctx, HostBatch&& batch);

    // Queues a draw of the game's own particles for this frame's draw, as queueHostBatch does.
    // Returns Reason::None when it is queued, and else why it has to be path traced.
    // Runs on the render thread, in order with the frame's instances.
    tagged_particles::Reason queueTaggedDraw(frontend::RasterParticleDraw&& draw);

    // Any thread. A draw selected for the pass stays path traced. The log names each texture once, and the menu lists the
    // reasons.
    static void reportPathTraced(uint64_t texture, tagged_particles::Reason reason);

    // Drops the queued host batches and game draws of a frame that dispatched nothing (ray tracing off, shaders still
    // compiling), so they neither pile up nor draw at old positions once frames are ray traced again.
    // Runs on the render thread at the end of every frame.
    void onFrameEnd();

    // Graphics preset quality: 0 Low, 1 Medium, 2 High, 3 Ultra.
    static void setQualityLevel(uint32_t level);

    // This frame's rain and snow amounts (0..1) before __precip.scale: __precip.amount, else the sky provider's weather
    // presets, plus rtx.rasterParticles.rain / .snow. Also read by the surface wetness (RtxWetness).
    static void weatherPrecipitation(RtxContext& ctx, float& rain, float& snow);
    // __precip.scale (0..1, 1 when not set): 0 where the game shows no weather, such as interiors.
    static float precipitationScale();

  private:
    friend class ImGUI;

    // An emitter as described by its owner, in metres and seconds.
    struct EmitterDesc {
      uint32_t shape = 0;
      uint32_t facing = 0;
      uint32_t flags = 0;
      uint32_t seed = 0;
      uint32_t maxParticles = 4096;
      // Emitter space to world (rows), in world units. A camera volume ignores the translation.
      float transform[3][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } };
      Vector3 extentMeters { 0.0f };
      float spawnRate = 0.0f;
      float lifetimeMin = 1.0f;
      float lifetimeMax = 1.0f;
      // Base velocity in world space, metres per second.
      Vector3 velocity { 0.0f };
      float speed = 0.0f;
      float coneDegrees = 0.0f;
      Vector3 acceleration { 0.0f };
      float drag = 0.0f;
      float turbulence = 0.0f;
      float sizeStart = 0.1f;
      float sizeEnd = 0.1f;
      float sizeJitter = 0.0f;
      float stretchSeconds = 0.0f;
      Vector4 colorStart { 1.0f };
      Vector4 colorEnd { 1.0f };
      Vector3 emission { 0.0f };
      float softDistance = 0.0f;
      // Share of the frame behind the particle it shows as refracted light: water drops refract, flakes do not.
      float backgroundLight = 0.0f;
    };

    struct Emitter {
      uint64_t id = 0;
      EmitterDesc desc;
      bool enabled = true;
      bool pendingReset = true;
      bool prewarm = true;
      double carry = 0.0;
      uint32_t burst = 0;
      uint32_t offset = 0;
      uint32_t capacity = 0;
      // The counter slot, kept for the emitter's life. UINT32_MAX until it has one.
      uint32_t slot = UINT32_MAX;
    };

    // First-fit ranges of [0, size).
    class RangeAllocator {
    public:
      void reset(uint32_t size);
      // Returns UINT32_MAX when no range of the count is free.
      uint32_t allocate(uint32_t count);
      void release(uint32_t offset, uint32_t count);
      uint32_t size() const { return m_size; }
      uint32_t used() const { return m_used; }

    private:
      struct Range {
        uint32_t offset;
        uint32_t count;
      };
      std::vector<Range> m_free;
      uint32_t m_size = 0;
      uint32_t m_used = 0;
    };

    struct Statistics {
      uint32_t live = 0;
      uint32_t dropped = 0;
      uint32_t sheltered = 0;
      uint32_t landed = 0;
      uint32_t spawnsRequested = 0;
      uint32_t emitters = 0;
      float rain = 0.0f;
      float snow = 0.0f;
    };

    struct QueuedHostBatch {
      HostBatch batch;
      TextureRef texture;
    };

    struct HostStatistics {
      uint32_t batches = 0;
      uint32_t quads = 0;
      // Batches not drawn because their texture is not loaded or not known.
      uint32_t waiting = 0;
      // Quads dropped over the per-frame limits.
      uint32_t dropped = 0;
    };

    struct TaggedStatistics {
      uint32_t draws = 0;
      uint32_t triangles = 0;
    };

    // Draws the frame's host batches and the game's own particle draws.
    void drawBatches(RtxContext& ctx, DxvkContextState& contextState, const Resources::RaytracingOutput& rtOutput);
    // Returns world units per unit of the PSR surface distance in AtmosphereForeground.w, or 0 when it is not known.
    static float psrDistanceScale(const Resources::RaytracingOutput& rtOutput, bool skyActive, float skyUnitsPerKm);

    void updatePrecipitation(RtxContext& ctx, float& rain, float& snow, Vector3& windMeters, float& scale, float& timeScale);
    void syncPrecipitationEmitter(uint64_t id, bool snow, float amount, const Vector3& windMeters);
    Emitter* findEmitter(uint64_t id);
    void releaseSlice(Emitter& emitter);
    void createBuffers(RtxContext& ctx, uint32_t budget);

    std::vector<Emitter> m_emitters;
    RangeAllocator m_pool;

    Rc<DxvkBuffer> m_particles[2];
    Rc<DxvkBuffer> m_counts[2];
    Rc<DxvkBuffer> m_args;
    Rc<DxvkBuffer> m_statisticsHost;
    uint32_t m_current = 0;
    uint32_t m_frame = 0;
    float m_time = 0.0f;
    bool m_hasCamera = false;
    Vector3 m_lastCamera { 0.0f };
    Statistics m_statistics;

    std::vector<QueuedHostBatch> m_hostBatches;
    uint32_t m_hostQueuedQuads = 0;
    uint32_t m_hostDroppedQuads = 0;
    bool m_dispatchedThisFrame = false;
    std::vector<uint32_t> m_hostOrder;
    std::vector<float> m_hostDepths;
    Rc<DxvkBuffer> m_hostArgs;
    Rc<DxvkBuffer> m_hostVertices;
    Rc<DxvkBuffer> m_hostBatchTable;
    Rc<DxvkBuffer> m_hostLight;
    HostStatistics m_hostStatistics;

    std::vector<frontend::RasterParticleDraw> m_taggedDraws;
    uint32_t m_taggedQueuedTriangles = 0;
    Rc<DxvkBuffer> m_taggedVertices;
    Rc<DxvkBuffer> m_taggedLight;
    TaggedStatistics m_taggedStatistics;
  };

}
