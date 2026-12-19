#include "rtx_raster_particles.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "dxvk_device.h"
#include "dxvk_context.h"
#include "dxvk_context_state.h"
#include "dxvk_scoped_annotation.h"
#include "rtx_context.h"
#include "rtx_fork_game_state.h"
#include "rtx_imgui.h"
#include "rtx_numos.h"
#include "rtx_numos_weather.h"
#include "rtx_pre_exposure.h"
#include "rtx_render/rtx_shader_manager.h"
#include "../util/util_global_time.h"

#include "rtx/pass/common_binding_indices.h"
#include "rtx/pass/particles/raster_particles_common.h"
#include "rtx/pass/composite/composite_binding_indices.h"

#include <rtx_shaders/raster_particles_simulate.h>
#include <rtx_shaders/raster_particles_spawn.h>
#include <rtx_shaders/raster_particles_vertex.h>
#include <rtx_shaders/raster_particles_fragment.h>

namespace dxvk {

  namespace {

    class RasterParticlesSimulateShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesSimulateShader, VK_SHADER_STAGE_COMPUTE_BIT, raster_particles_simulate)

      // The sky share rays' alpha test reads the surfaces' textures.
      BINDLESS_ENABLED()

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_ARGS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_SOURCE)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_SOURCE_COUNTS)
        RW_STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_TARGET)
        RW_STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_TARGET_COUNTS)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_Y)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG)
        SAMPLER2D(RASTER_PARTICLES_BINDING_BACKGROUND)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_SCATTER_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_TRANSMITTANCE_INPUT)
        SAMPLER(COMPOSITE_SKY_AP_SAMPLER)
      END_PARAMETER()
    };

    class RasterParticlesSpawnShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesSpawnShader, VK_SHADER_STAGE_COMPUTE_BIT, raster_particles_spawn)

      // The shelter rays' alpha test reads the surfaces' textures.
      BINDLESS_ENABLED()

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_ARGS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_SOURCE)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_SOURCE_COUNTS)
        RW_STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_TARGET)
        RW_STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_TARGET_COUNTS)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_Y)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG)
        SAMPLER2D(RASTER_PARTICLES_BINDING_BACKGROUND)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_SCATTER_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_TRANSMITTANCE_INPUT)
        SAMPLER(COMPOSITE_SKY_AP_SAMPLER)
      END_PARAMETER()
    };

    class RasterParticlesVertexShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesVertexShader, VK_SHADER_STAGE_VERTEX_BIT, raster_particles_vertex)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_ARGS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_TARGET)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_TARGET_COUNTS)
      END_PARAMETER()

      INTERFACE_OUTPUT_SLOTS(7);
    };

    class RasterParticlesFragmentShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesFragmentShader, VK_SHADER_STAGE_FRAGMENT_BIT, raster_particles_fragment)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_ARGS)
        TEXTURE2D(RASTER_PARTICLES_BINDING_LINEAR_VIEW_Z)
        TEXTURE2D(RASTER_PARTICLES_BINDING_SHARED_FLAGS)
        TEXTURE2D(RASTER_PARTICLES_BINDING_ATMOSPHERE_FOREGROUND)
      END_PARAMETER()

      INTERFACE_INPUT_SLOTS(7);
      INTERFACE_OUTPUT_SLOTS(1);
    };

    constexpr uint64_t kRainEmitterId = 1;
    constexpr uint64_t kSnowEmitterId = 2;
    constexpr uint32_t kStatisticsFrames = 8;
    constexpr VkDeviceSize kCounterBytes = RASTER_PARTICLES_COUNTER_SIZE * sizeof(uint32_t);
    // A camera that moves farther than this in one frame has cut to a new place.
    constexpr float kCameraCutMeters = 10.0f;

    float readGameFloat(const char* key, float fallback) {
      std::string value;
      float result = fallback;
      if (fork_game_state::GameStateStore::get().tryGet(key, value)) {
        if (std::sscanf(value.c_str(), "%f", &result) != 1 || !std::isfinite(result)) {
          result = fallback;
        }
      }
      return result;
    }

    bool readGameFloats(const char* key, float* out, int count) {
      std::string value;
      if (!fork_game_state::GameStateStore::get().tryGet(key, value)) {
        return false;
      }
      float v[3] = { 0.0f, 0.0f, 0.0f };
      const int read = std::sscanf(value.c_str(), "%f %f %f", &v[0], &v[1], &v[2]);
      if (read < count) {
        return false;
      }
      for (int i = 0; i < count; ++i) {
        if (!std::isfinite(v[i])) {
          return false;
        }
        out[i] = v[i];
      }
      return true;
    }

    vec4 toVec4(const Vector3& v, float w) {
      return vec4(v.x, v.y, v.z, w);
    }

    vec4 toVec4(const Vector4& v) {
      return vec4(v.x, v.y, v.z, v.w);
    }

    void setupRasterState(RtxContext& ctx, const Resources::Resource& output) {
      DxvkInputAssemblyState iaState;
      iaState.primitiveTopology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      iaState.primitiveRestart = VK_FALSE;
      iaState.patchVertexCount = 0;
      ctx.setInputAssemblyState(iaState);

      DxvkRasterizerState rsState;
      rsState.polygonMode = VK_POLYGON_MODE_FILL;
      rsState.cullMode = VK_CULL_MODE_NONE;
      rsState.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
      rsState.depthClipEnable = VK_FALSE;
      rsState.depthBiasEnable = VK_FALSE;
      rsState.conservativeMode = VK_CONSERVATIVE_RASTERIZATION_MODE_DISABLED_EXT;
      rsState.sampleCount = VK_SAMPLE_COUNT_1_BIT;
      ctx.setRasterizerState(rsState);

      DxvkMultisampleState msState;
      msState.sampleMask = 0xffffffff;
      msState.enableAlphaToCoverage = VK_FALSE;
      ctx.setMultisampleState(msState);

      VkStencilOpState stencilOp;
      stencilOp.failOp = VK_STENCIL_OP_KEEP;
      stencilOp.passOp = VK_STENCIL_OP_KEEP;
      stencilOp.depthFailOp = VK_STENCIL_OP_KEEP;
      stencilOp.compareOp = VK_COMPARE_OP_ALWAYS;
      stencilOp.compareMask = 0xFFFFFFFF;
      stencilOp.writeMask = 0xFFFFFFFF;
      stencilOp.reference = 0;

      DxvkDepthStencilState dsState;
      dsState.enableDepthTest = VK_FALSE;
      dsState.enableDepthWrite = VK_FALSE;
      dsState.enableStencilTest = VK_FALSE;
      dsState.depthCompareOp = VK_COMPARE_OP_ALWAYS;
      dsState.stencilOpFront = stencilOp;
      dsState.stencilOpBack = stencilOp;
      ctx.setDepthStencilState(dsState);

      DxvkLogicOpState loState;
      loState.enableLogicOp = VK_FALSE;
      loState.logicOp = VK_LOGIC_OP_NO_OP;
      ctx.setLogicOpState(loState);

      // Premultiplied over. An additive particle writes an alpha of 0, so one blend state serves both kinds.
      DxvkBlendMode blendMode;
      blendMode.enableBlending = VK_TRUE;
      blendMode.colorSrcFactor = VK_BLEND_FACTOR_ONE;
      blendMode.colorDstFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
      blendMode.colorBlendOp = VK_BLEND_OP_ADD;
      blendMode.alphaSrcFactor = VK_BLEND_FACTOR_ZERO;
      blendMode.alphaDstFactor = VK_BLEND_FACTOR_ONE;
      blendMode.alphaBlendOp = VK_BLEND_OP_ADD;
      blendMode.writeMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
      ctx.setBlendMode(0, blendMode);

      VkViewport viewport;
      viewport.x = 0.f;
      viewport.y = 0.f;
      viewport.width = float(output.image->info().extent.width);
      viewport.height = float(output.image->info().extent.height);
      viewport.minDepth = 0.0f;
      viewport.maxDepth = 1.0f;

      VkRect2D scissor;
      scissor.offset = { 0, 0 };
      scissor.extent = { output.image->info().extent.width, output.image->info().extent.height };
      ctx.setViewports(1, &viewport, &scissor);

      DxvkRenderTargets renderTargets;
      renderTargets.color[0].view = output.view;
      renderTargets.color[0].layout = VK_IMAGE_LAYOUT_GENERAL;
      ctx.bindRenderTargets(renderTargets);

      ctx.setInputLayout(0, nullptr, 0, nullptr);

      ctx.bindShader(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, nullptr);
      ctx.bindShader(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, nullptr);
      ctx.bindShader(VK_SHADER_STAGE_GEOMETRY_BIT, nullptr);
    }

  }

  void RtxRasterParticles::RangeAllocator::reset(uint32_t size) {
    m_size = size;
    m_used = 0;
    m_free.clear();
    if (size) {
      m_free.push_back({ 0, size });
    }
  }

  uint32_t RtxRasterParticles::RangeAllocator::allocate(uint32_t count) {
    if (!count) {
      return UINT32_MAX;
    }
    for (auto it = m_free.begin(); it != m_free.end(); ++it) {
      if (it->count >= count) {
        const uint32_t offset = it->offset;
        it->offset += count;
        it->count -= count;
        if (!it->count) {
          m_free.erase(it);
        }
        m_used += count;
        return offset;
      }
    }
    return UINT32_MAX;
  }

  void RtxRasterParticles::RangeAllocator::release(uint32_t offset, uint32_t count) {
    if (!count) {
      return;
    }
    auto it = std::lower_bound(m_free.begin(), m_free.end(), offset,
                               [](const Range& range, uint32_t value) { return range.offset < value; });
    it = m_free.insert(it, { offset, count });
    m_used -= count;
    auto next = it + 1;
    if (next != m_free.end() && it->offset + it->count == next->offset) {
      it->count += next->count;
      m_free.erase(next);
    }
    if (it != m_free.begin()) {
      auto previous = it - 1;
      if (previous->offset + previous->count == it->offset) {
        previous->count += it->count;
        m_free.erase(it);
      }
    }
  }

  RtxRasterParticles::RtxRasterParticles(DxvkDevice* device)
    : CommonDeviceObject(device) {
  }

  void RtxRasterParticles::setQualityLevel(uint32_t level) {
    static constexpr int kBudget[4] = { 32768, 65536, 131072, 131072 };
    static constexpr int kSpawnBudget[4] = { 4096, 8192, 8192, 16384 };
    level = std::min(level, 3u);
    budgetObject().setDeferred(kBudget[level]);
    spawnBudgetObject().setDeferred(kSpawnBudget[level]);
  }

  RtxRasterParticles::Emitter* RtxRasterParticles::findEmitter(uint64_t id) {
    for (auto& emitter : m_emitters) {
      if (emitter.id == id) {
        return &emitter;
      }
    }
    return nullptr;
  }

  void RtxRasterParticles::releaseSlice(Emitter& emitter) {
    if (emitter.capacity) {
      m_pool.release(emitter.offset, emitter.capacity);
    }
    emitter.offset = 0;
    emitter.capacity = 0;
    emitter.pendingReset = true;
  }

  void RtxRasterParticles::weatherPrecipitation(RtxContext& ctx, float& rainAmount, float& snowAmount) {
    float weatherRain = 0.0f;
    float weatherSnow = 0.0f;
    float amount[2];
    if (readGameFloats("__precip.amount", amount, 2)) {
      weatherRain = amount[0];
      weatherSnow = amount[1];
    } else if (ctx.getCommonObjects()->metaNumos().active()) {
      ctx.getCommonObjects()->metaNumosWeather().precipitation(weatherRain, weatherSnow);
    }
    rainAmount = std::clamp(rain() + std::clamp(weatherRain, 0.0f, 1.0f), 0.0f, 1.0f);
    snowAmount = std::clamp(snow() + std::clamp(weatherSnow, 0.0f, 1.0f), 0.0f, 1.0f);
  }

  float RtxRasterParticles::precipitationScale() {
    return std::clamp(readGameFloat("__precip.scale", 1.0f), 0.0f, 1.0f);
  }

  void RtxRasterParticles::updatePrecipitation(RtxContext& ctx, float& rainAmount, float& snowAmount, Vector3& windMeters,
                                               float& scale, float& timeScale) {
    weatherPrecipitation(ctx, rainAmount, snowAmount);
    scale = precipitationScale();
    timeScale = std::max(readGameFloat("__precip.timeScale", 1.0f), 0.0f);

    float wind[3] = { 0.0f, 0.0f, 0.0f };
    readGameFloats("__precip.wind", wind, 3);
    windMeters = Vector3(wind[0], wind[1], wind[2]);

    rainAmount *= scale;
    snowAmount *= scale;
  }

  void RtxRasterParticles::syncPrecipitationEmitter(uint64_t id, bool isSnow, float amount, const Vector3& windMeters) {
    Emitter* emitter = findEmitter(id);
    if (emitter == nullptr) {
      if (amount <= 0.0f) {
        return;
      }
      m_emitters.push_back({});
      emitter = &m_emitters.back();
      emitter->id = id;
    }

    // Up is the scene's up axis. The camera volume's axes are two horizontal directions and up.
    const Vector3 up = normalize(SceneManager::getSceneUp());
    const Vector3 helper = std::abs(up.z) < 0.999f ? Vector3(0.0f, 0.0f, 1.0f) : Vector3(1.0f, 0.0f, 0.0f);
    const Vector3 a = normalize(cross(helper, up));
    const Vector3 b = cross(up, a);

    EmitterDesc& d = emitter->desc;
    d = EmitterDesc {};
    d.shape = RASTER_PARTICLES_SHAPE_CAMERA_VOLUME;
    for (int r = 0; r < 3; ++r) {
      d.transform[r][0] = a[r];
      d.transform[r][1] = b[r];
      d.transform[r][2] = up[r];
      d.transform[r][3] = 0.0f;
    }
    d.flags = RASTER_PARTICLES_FLAG_PRECIPITATION | (shelter() ? RASTER_PARTICLES_FLAG_SHELTER : 0);
    d.coneDegrees = 180.0f;
    if (!isSnow) {
      d.facing = RASTER_PARTICLES_FACING_VELOCITY;
      d.seed = 7919u;
      d.maxParticles = 32768;
      d.extentMeters = Vector3(14.0f, 14.0f, 8.0f);
      d.spawnRate = rainSpawnRate() * amount;
      const float speed = std::max(rainSpeed(), 0.1f);
      // Long enough to fall through the whole volume.
      d.lifetimeMin = d.lifetimeMax = 2.0f * d.extentMeters.z / speed + 0.5f;
      d.velocity = up * -speed + windMeters;
      d.speed = 0.06f * speed;
      d.sizeStart = d.sizeEnd = 0.012f;
      d.sizeJitter = 0.3f;
      d.stretchSeconds = rainStreakSeconds();
      d.colorStart = d.colorEnd = Vector4(0.75f, 0.78f, 0.82f, rainOpacity());
      d.softDistance = 0.2f;
      d.backgroundLight = backgroundLight();
    } else {
      d.facing = RASTER_PARTICLES_FACING_CAMERA;
      d.flags |= RASTER_PARTICLES_FLAG_DIFFUSE_LIGHT;
      d.seed = 15838u;
      d.maxParticles = 32768;
      d.extentMeters = Vector3(12.0f, 12.0f, 6.0f);
      d.spawnRate = snowSpawnRate() * amount;
      d.lifetimeMin = d.lifetimeMax = 14.0f;
      d.velocity = up * -1.0f + windMeters;
      d.speed = 0.2f;
      d.acceleration = up * -0.6f + windMeters * 0.6f;
      d.drag = 0.6f;
      d.turbulence = 0.8f;
      d.sizeStart = d.sizeEnd = 0.03f;
      d.sizeJitter = 0.5f;
      d.colorStart = d.colorEnd = Vector4(0.92f, 0.93f, 0.96f, snowOpacity());
      d.softDistance = 0.2f;
    }
    emitter->enabled = amount > 0.0f;
  }

  void RtxRasterParticles::createBuffers(RtxContext& ctx, uint32_t budget) {
    const Rc<DxvkDevice>& device = ctx.getDevice();
    for (uint32_t i = 0; i < 2; ++i) {
      DxvkBufferCreateInfo info;
      info.size = VkDeviceSize(budget) * sizeof(RasterParticle);
      info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
      info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
      m_particles[i] = device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Raster Particles Pool");

      info.size = kCounterBytes;
      info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
      info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
      m_counts[i] = device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Raster Particles Counts");
      ctx.clearBuffer(m_counts[i], 0, kCounterBytes, 0);
    }

    if (m_args == nullptr) {
      DxvkBufferCreateInfo info;
      info.size = sizeof(RasterParticleArgs);
      info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
      info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT;
      m_args = device->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, "Raster Particles Args");

      info.size = kCounterBytes * kStatisticsFrames;
      info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
      info.access = VK_ACCESS_TRANSFER_WRITE_BIT;
      m_statisticsHost = device->createBuffer(info, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, DxvkMemoryStats::Category::RTXBuffer, "Raster Particles Statistics");
      std::memset(m_statisticsHost->mapPtr(0), 0, info.size);
    }
  }

  void RtxRasterParticles::dispatch(RtxContext& ctx, DxvkContextState& contextState, const Resources::RaytracingOutput& rtOutput) {
    if (!enable()) {
      if (!m_emitters.empty() || m_particles[0] != nullptr) {
        m_emitters.clear();
        m_pool.reset(0);
        m_particles[0] = m_particles[1] = nullptr;
        m_counts[0] = m_counts[1] = nullptr;
        m_statistics = {};
      }
      return;
    }

    ScopedCpuProfileZone();

    float rainAmount;
    float snowAmount;
    Vector3 windMeters;
    float scale;
    float timeScale;
    updatePrecipitation(ctx, rainAmount, snowAmount, windMeters, scale, timeScale);
    syncPrecipitationEmitter(kRainEmitterId, false, rainAmount, windMeters);
    syncPrecipitationEmitter(kSnowEmitterId, true, snowAmount, windMeters);
    m_statistics.rain = rainAmount;
    m_statistics.snow = snowAmount;

    const float seconds = std::clamp(GlobalTime::get().deltaTime(), 0.0f, 0.25f) * timeScale;
    m_time += seconds;

    const uint32_t budgetCount = uint32_t(std::clamp(budget(), 1024, 1 << 20));
    if (m_pool.size() != budgetCount || m_particles[0] == nullptr) {
      m_pool.reset(budgetCount);
      for (auto& emitter : m_emitters) {
        emitter.offset = 0;
        emitter.capacity = 0;
        emitter.pendingReset = true;
        emitter.prewarm = true;
      }
      createBuffers(ctx, budgetCount);
    }

    // A camera cut leaves every camera volume empty, so they start again, prewarmed.
    const RtCamera& camera = ctx.getSceneManager().getCamera();
    const Vector3 cameraPosition = camera.getPosition();
    const float unitsPerMeter = RtxOptions::getMeterToWorldUnitScale();
    const Vector3 cameraDelta = m_hasCamera ? cameraPosition - m_lastCamera : Vector3(0.0f);
    if (!m_hasCamera || length(cameraDelta) > kCameraCutMeters * unitsPerMeter) {
      for (auto& emitter : m_emitters) {
        if (emitter.desc.shape == RASTER_PARTICLES_SHAPE_CAMERA_VOLUME) {
          emitter.pendingReset = true;
          emitter.prewarm = true;
        }
      }
    }
    m_hasCamera = true;
    m_lastCamera = cameraPosition;

    // Emitters that stopped spawning keep their slice until their last particle is gone, then leave.
    for (auto it = m_emitters.begin(); it != m_emitters.end();) {
      if (!it->enabled && (it->pendingReset || it->carry < -double(it->desc.lifetimeMax))) {
        releaseSlice(*it);
        it = m_emitters.erase(it);
      } else {
        ++it;
      }
    }

    // Slices, counter slots and this frame's spawns.
    struct Work {
      Emitter* emitter;
      uint32_t slot;
      uint32_t spawn;
      float prewarmSeconds;
      bool reset;
    };
    std::vector<Work> work;
    uint32_t requested = 0;
    uint32_t dropped = 0;
    for (auto& emitter : m_emitters) {
      if (emitter.slot == UINT32_MAX) {
        for (uint32_t candidate = 0; candidate < RASTER_PARTICLES_MAX_EMITTERS; ++candidate) {
          const bool taken = std::any_of(m_emitters.begin(), m_emitters.end(), [&](const Emitter& e) { return e.slot == candidate; });
          if (!taken) {
            emitter.slot = candidate;
            emitter.pendingReset = true;
            break;
          }
        }
        if (emitter.slot == UINT32_MAX) {
          continue;
        }
      }
      const uint32_t wanted = std::min(emitter.desc.maxParticles, budgetCount);
      if (emitter.capacity && emitter.capacity != wanted) {
        releaseSlice(emitter);
      }
      if (!emitter.capacity) {
        const uint32_t offset = m_pool.allocate(wanted);
        if (offset == UINT32_MAX) {
          continue;
        }
        emitter.offset = offset;
        emitter.capacity = wanted;
        emitter.pendingReset = true;
        emitter.prewarm = true;
      }

      Work w { &emitter, emitter.slot, 0, 0.0f, emitter.pendingReset };
      const EmitterDesc& d = emitter.desc;
      if (emitter.enabled) {
        if (emitter.carry < 0.0) {
          emitter.carry = 0.0;
        }
        if (emitter.prewarm && d.spawnRate > 0.0f) {
          // A lifetime's worth of particles at once, or for a camera volume the share that would still be inside it.
          float residence = 0.5f * (d.lifetimeMin + d.lifetimeMax);
          if (d.shape == RASTER_PARTICLES_SHAPE_CAMERA_VOLUME) {
            const float fall = std::abs(dot(d.velocity, normalize(SceneManager::getSceneUp())));
            residence = std::min(residence, d.extentMeters.z / std::max(fall, 0.1f));
          }
          w.spawn = uint32_t(std::min<double>(double(d.spawnRate) * residence, emitter.capacity));
          w.prewarmSeconds = residence;
          emitter.prewarm = false;
        } else {
          emitter.carry += double(d.spawnRate) * seconds;
          const double whole = std::floor(emitter.carry);
          emitter.carry -= whole;
          uint64_t spawn = uint64_t(whole) + emitter.burst;
          if (spawn > emitter.capacity) {
            dropped += uint32_t(spawn - emitter.capacity);
            spawn = emitter.capacity;
          }
          w.spawn = uint32_t(spawn);
          requested += w.spawn;
        }
        emitter.burst = 0;
      } else {
        // Counts down the time since the emitter stopped, so it leaves once its particles are gone.
        emitter.carry = std::min(emitter.carry, 0.0) - seconds;
      }
      emitter.pendingReset = false;
      work.push_back(w);
    }

    // The spawn budget is shared in proportion to what each emitter asked for. Prewarm spawns are outside it.
    const uint32_t spawnBudgetCount = uint32_t(std::max(spawnBudget(), 64));
    if (requested > spawnBudgetCount) {
      const double ratio = double(spawnBudgetCount) / requested;
      for (auto& w : work) {
        if (w.prewarmSeconds == 0.0f) {
          const uint32_t take = uint32_t(w.spawn * ratio);
          dropped += w.spawn - take;
          w.spawn = take;
        }
      }
    }
    m_statistics.spawnsRequested = requested;
    m_statistics.emitters = uint32_t(m_emitters.size());

    if (work.empty()) {
      m_statistics.live = 0;
      return;
    }

    ScopedGpuProfileZone(&ctx, "Raster Particles");
    ctx.setFramePassStage(RtxFramePassStage::RasterParticles);

    // The GPU finds an emitter by binary search over slice offsets and over first spawn indices, so the work is
    // sorted by offset and the spawn ranges follow the same order.
    std::sort(work.begin(), work.end(), [](const Work& l, const Work& r) { return l.emitter->offset < r.emitter->offset; });

    RasterParticleArgs args {};
    uint32_t poolEnd = 0;
    uint32_t spawns = 0;
    const float preExposure = PreExposure::get();
    for (uint32_t i = 0; i < work.size(); ++i) {
      const Work& w = work[i];
      const Emitter& emitter = *w.emitter;
      const EmitterDesc& d = emitter.desc;
      RasterParticleEmitterGpu& g = args.emitters[i];
      for (int r = 0; r < 3; ++r) {
        g.transform[r] = vec4(d.transform[r][0], d.transform[r][1], d.transform[r][2], d.transform[r][3]);
      }
      g.extent = toVec4(d.extentMeters * unitsPerMeter, 0.0f);
      g.kind = uvec4 { d.shape, d.facing, d.flags, 0 };
      g.slice = uvec4 { emitter.offset, emitter.capacity, spawns, w.spawn };
      g.velocity = toVec4(d.velocity * unitsPerMeter, d.speed * unitsPerMeter);
      // The cone is around the emitter's z axis.
      g.axis = vec4(d.transform[0][2], d.transform[1][2], d.transform[2][2], std::cos(std::clamp(d.coneDegrees, 0.0f, 180.0f) * 3.14159265f / 180.0f));
      g.acceleration = toVec4(d.acceleration * unitsPerMeter, d.drag);
      g.motion = vec4(d.lifetimeMin, d.lifetimeMax, d.turbulence * unitsPerMeter, d.stretchSeconds);
      g.size = vec4(d.sizeStart * unitsPerMeter, d.sizeEnd * unitsPerMeter, std::clamp(d.sizeJitter, 0.0f, 1.0f), d.softDistance * unitsPerMeter);
      g.colorStart = toVec4(d.colorStart);
      g.colorEnd = toVec4(d.colorEnd);
      g.emission = toVec4(d.emission * preExposure, 0.0f);
      g.state = vec4(w.reset ? 1.0f : 0.0f, w.prewarmSeconds, d.backgroundLight, 0.0f);
      g.misc = uvec4 { d.seed, w.slot, 0, 0 };
      poolEnd = std::max(poolEnd, emitter.offset + emitter.capacity);
      spawns += w.spawn;
    }

    const RtxGlobalVolumetrics& globalVolumetrics = ctx.getCommonObjects()->metaGlobalVolumetrics();
    const Resources::Resource& radianceY = globalVolumetrics.getCurrentVolumeAccumulatedRadianceY();
    const Resources::Resource& radianceCoCg = globalVolumetrics.getCurrentVolumeAccumulatedRadianceCoCg();
    const bool froxelLight = radianceY.view != nullptr && radianceCoCg.view != nullptr;
    const bool tlasValid = ctx.getResourceManager().getTLAS(Tlas::Opaque).accelStructure.ptr() != nullptr;

    const Vector3 right = normalize(camera.getRight());
    const Vector3 cameraUp = normalize(camera.getUp());
    const Vector3 sceneUp = normalize(SceneManager::getSceneUp());

    const VkExtent3D outputExtent = rtOutput.m_finalOutput.resource(Resources::AccessType::Read).image->info().extent;
    const VkExtent3D renderExtent = rtOutput.m_primaryLinearViewZ.image->info().extent;

    args.counts = uvec4 { uint32_t(work.size()), m_frame, poolEnd, spawns };
    args.time = vec4(seconds, m_time, minWidthPixels(), lightGain());
    args.cameraPosition = toVec4(cameraPosition, tlasValid ? 1.0f : 0.0f);
    args.cameraDelta = toVec4(cameraDelta, froxelLight ? 1.0f : 0.0f);
    args.cameraRight = toVec4(right, 0.0f);
    args.cameraUp = toVec4(cameraUp, preExposure);
    args.worldUp = toVec4(sceneUp, unitsPerMeter);
    args.ambient = vec4(ambient() * preExposure, ambient() * preExposure, ambient() * preExposure, anisotropy());
    args.resolution = uvec4 { outputExtent.width, outputExtent.height, renderExtent.width, renderExtent.height };
    args.flags = uvec4 { uint32_t(debugView()), hideAtViewModel() ? 1u : 0u, 0, 0 };

    // The sky provider's air and fog in front of each particle, from the composite's inputs. NUMOS works in its own
    // radiance scale (x R) on the pre-exposed image (x P): skyRadianceScale = R / P.
    uint32_t skyActive = 0;
    uint32_t skyHostOverride = 0;
    uint32_t skyCloudsValid = 0;
    float skyUnitsPerKm = 0.0f;
    float skyRadianceScale = 1.0f;
    ctx.getCommonObjects()->metaNumos().bindCompositeResources(ctx, skyActive, skyUnitsPerKm, skyRadianceScale,
                                                               skyHostOverride, skyCloudsValid);
    const bool cameraInMedium = rtOutput.m_raytraceArgs.startInMediumMaterialIndex != SURFACE_INDEX_INVALID;
    args.media = vec4(skyActive && !cameraInMedium ? 1.0f : 0.0f, skyRadianceScale > 0.0f ? 1.0f / skyRadianceScale : 0.0f,
                      cameraInMedium ? 1.0f : 0.0f, skyActive ? skyUnitsPerKm : 0.0f);
    ++m_frame;

    const VkDeviceSize argsBytes = offsetof(RasterParticleArgs, emitters) + sizeof(RasterParticleEmitterGpu) * work.size();
    const DxvkBufferSliceHandle argsSlice = m_args->allocSlice();
    ctx.invalidateBuffer(m_args, argsSlice);
    ctx.writeToBuffer(m_args, 0, argsBytes, &args);

    const uint32_t source = m_current;
    const uint32_t target = m_current ^ 1;

    ctx.bindCommonRayTracingResources(rtOutput);
    ctx.clearBuffer(m_counts[target], 0, kCounterBytes, 0);

    Rc<DxvkSampler> linearSampler = ctx.getResourceManager().getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_ARGS, DxvkBufferSlice(m_args));
    ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_SOURCE, DxvkBufferSlice(m_particles[source]));
    ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_SOURCE_COUNTS, DxvkBufferSlice(m_counts[source]));
    ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_TARGET, DxvkBufferSlice(m_particles[target]));
    ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_TARGET_COUNTS, DxvkBufferSlice(m_counts[target]));
    if (froxelLight) {
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_RADIANCE_Y, radianceY.view, nullptr);
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG, radianceCoCg.view, nullptr);
    } else {
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_RADIANCE_Y, nullptr, nullptr);
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG, nullptr, nullptr);
    }
    ctx.bindResourceSampler(RASTER_PARTICLES_BINDING_RADIANCE_Y, linearSampler);
    ctx.bindResourceSampler(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG, linearSampler);
    ctx.bindResourceView(RASTER_PARTICLES_BINDING_BACKGROUND, rtOutput.m_finalOutput.resource(Resources::AccessType::Read).view, nullptr);
    ctx.bindResourceSampler(RASTER_PARTICLES_BINDING_BACKGROUND, linearSampler);

    if (poolEnd) {
      ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, RasterParticlesSimulateShader::getShader());
      ctx.dispatch((poolEnd + 63) / 64, 1, 1);
    }
    if (spawns) {
      ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, RasterParticlesSpawnShader::getShader());
      ctx.dispatch((spawns + 63) / 64, 1, 1);
    }

    // The draw.
    {
      const DxvkContextState stateCopy = contextState;

      ctx.bindResourceView(RASTER_PARTICLES_BINDING_LINEAR_VIEW_Z, rtOutput.m_primaryLinearViewZ.view, nullptr);
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_SHARED_FLAGS, rtOutput.m_sharedFlags.view, nullptr);
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_ATMOSPHERE_FOREGROUND, rtOutput.m_atmosphereForeground.view, nullptr);
      setupRasterState(ctx, rtOutput.m_finalOutput.resource(Resources::AccessType::ReadWrite));
      ctx.bindShader(VK_SHADER_STAGE_VERTEX_BIT, RasterParticlesVertexShader::getShader());
      ctx.bindShader(VK_SHADER_STAGE_FRAGMENT_BIT, RasterParticlesFragmentShader::getShader());
      ctx.draw(poolEnd * 6, 1, 0, 0);

      contextState = stateCopy;
    }

    // Statistics come back through a ring of host copies, read once the GPU is long done with them.
    const uint32_t frameId = ctx.getDevice()->getCurrentFrameId();
    ctx.copyBuffer(m_statisticsHost, (frameId % kStatisticsFrames) * kCounterBytes, m_counts[target], 0, kCounterBytes);
    {
      const uint32_t* counts = reinterpret_cast<const uint32_t*>(m_statisticsHost->mapPtr(((frameId + 1) % kStatisticsFrames) * kCounterBytes));
      uint32_t live = 0;
      for (const Work& w : work) {
        live += std::min(counts[w.slot], w.emitter->capacity);
      }
      m_statistics.live = live;
      m_statistics.dropped = counts[RASTER_PARTICLES_COUNTER_DROPPED] + dropped;
      m_statistics.sheltered = counts[RASTER_PARTICLES_COUNTER_SHELTERED];
      m_statistics.landed = counts[RASTER_PARTICLES_COUNTER_LANDED];
    }

    m_current = target;
  }

  void RtxRasterParticles::showImguiSettings() {
    if (!RemixGui::CollapsingHeader("Raster Particles")) {
      return;
    }
    ImGui::PushID("rasterParticles");
    ImGui::Indent();

    RemixGui::Checkbox("Enable", &enableObject());
    ImGui::BeginDisabled(!enable());

    RemixGui::DragInt("Particle Budget", &budgetObject(), 256.0f, 1024, 1 << 20, "%d", ImGuiSliderFlags_AlwaysClamp);
    RemixGui::DragInt("Spawn Budget per Frame", &spawnBudgetObject(), 64.0f, 64, 1 << 18, "%d", ImGuiSliderFlags_AlwaysClamp);

    if (RemixGui::CollapsingHeader("Precipitation")) {
      RemixGui::DragFloat("Rain", &rainObject(), 0.01f, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Snow", &snowObject(), 0.01f, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::Checkbox("Shelter", &shelterObject());
      RemixGui::DragFloat("Rain Drops per Second", &rainSpawnRateObject(), 100.0f, 0.0f, 500000.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Rain Opacity", &rainOpacityObject(), 0.01f, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Rain Speed (m/s)", &rainSpeedObject(), 0.1f, 0.0f, 50.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Rain Streak Length (s)", &rainStreakSecondsObject(), 0.001f, 0.0f, 0.5f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Snow Flakes per Second", &snowSpawnRateObject(), 10.0f, 0.0f, 500000.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Snow Opacity", &snowOpacityObject(), 0.01f, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    }

    if (RemixGui::CollapsingHeader("Look")) {
      RemixGui::DragFloat("Light Gain", &lightGainObject(), 0.01f, 0.0f, 100.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Background Light", &backgroundLightObject(), 0.01f, 0.0f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Ambient Light", &ambientObject(), 0.01f, 0.0f, 100000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Anisotropy", &anisotropyObject(), 0.01f, -0.99f, 0.99f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::DragFloat("Minimum Width (px)", &minWidthPixelsObject(), 0.05f, 0.0f, 8.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      RemixGui::Checkbox("Hide at View Model", &hideAtViewModelObject());
    }

    static const char* kDebugViews[] = { "Off", "Overdraw" };
    int view = std::clamp(debugView(), 0, 1);
    if (ImGui::Combo("Debug View", &view, kDebugViews, 2)) {
      debugViewObject().setDeferred(view);
    }

    ImGui::Text("Emitters: %u, live particles: %u", m_statistics.emitters, m_statistics.live);
    ImGui::Text("Rain %.2f, snow %.2f", m_statistics.rain, m_statistics.snow);
    ImGui::Text("Spawns this frame: %u, dropped: %u", m_statistics.spawnsRequested, m_statistics.dropped);
    ImGui::Text("Spawns under cover: %u, paths that meet the scene: %u", m_statistics.sheltered, m_statistics.landed);

    ImGui::EndDisabled();
    ImGui::Unindent();
    ImGui::PopID();
  }

}
