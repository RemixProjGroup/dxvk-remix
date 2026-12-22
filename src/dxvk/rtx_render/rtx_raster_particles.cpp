#include "rtx_raster_particles.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "dxvk_device.h"
#include "dxvk_context.h"
#include "dxvk_context_state.h"
#include "dxvk_scoped_annotation.h"
#include "rtx_context.h"
#include "rtx_fork_game_state.h"
#include "rtx_imgui.h"
#include "rtx_materials.h"
#include "rtx_options.h"
#include "rtx_particle_system.h"
#include "rtx_numos.h"
#include "rtx_numos_weather.h"
#include "rtx_pre_exposure.h"
#include "rtx_scene_types.h"
#include "rtx_render/rtx_shader_manager.h"
#include "rtx_texture_manager.h"
#include "../util/util_global_time.h"

#include "rtx/pass/common_binding_indices.h"
#include "rtx/pass/particles/raster_particles_common.h"
#include "rtx/pass/composite/composite_binding_indices.h"
#include "rtx/concept/surface/legacy_surface_shared.h"

#include <rtx_shaders/raster_particles_simulate.h>
#include <rtx_shaders/raster_particles_spawn.h>
#include <rtx_shaders/raster_particles_vertex.h>
#include <rtx_shaders/raster_particles_fragment.h>
#include <rtx_shaders/raster_particles_host_light.h>
#include <rtx_shaders/raster_particles_host_vertex.h>
#include <rtx_shaders/raster_particles_host_fragment.h>
#include <rtx_shaders/raster_particles_tagged_gather.h>
#include <rtx_shaders/raster_particles_tagged_vertex.h>
#include <rtx_shaders/raster_particles_tagged_fragment.h>

// The composite's air inputs besides the far field, for rasterParticleAir (raster_particles_light.slangh) and the host
// particles' per-pixel air (raster_particles_host_air.slangh).
#define RASTER_PARTICLES_AIR_BINDINGS \
  TEXTURE3D(COMPOSITE_SKY_AP_NEAR_SCATTER_INPUT) \
  TEXTURE3D(COMPOSITE_SKY_AP_FROXEL_AUX_INPUT) \
  TEXTURE2D(COMPOSITE_SKY_AP_TILE_DEPTH_INPUT) \
  TEXTURE2D(COMPOSITE_SKY_HAZE_REFERENCE_INPUT) \
  TEXTURE2DARRAY(COMPOSITE_SKY_HAZE_SHAPING_ATLAS_INPUT) \
  SAMPLER(COMPOSITE_SKY_HAZE_SHAPING_SAMPLER) \
  TEXTURE3D(COMPOSITE_SKY_HAZE_FAR_SUN_INPUT) \
  STRUCTURED_BUFFER(COMPOSITE_SKY_AP_LIGHTS_INPUT) \
  STRUCTURED_BUFFER(COMPOSITE_SKY_AP_LIGHT_CLUSTERS_INPUT)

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
        RASTER_PARTICLES_AIR_BINDINGS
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
        RASTER_PARTICLES_AIR_BINDINGS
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
        TEXTURE2D(RASTER_PARTICLES_BINDING_PRIMARY_SURFACE_FLAGS)
        TEXTURE2D(RASTER_PARTICLES_BINDING_ATMOSPHERE_FOREGROUND)
      END_PARAMETER()

      INTERFACE_INPUT_SLOTS(7);
      INTERFACE_OUTPUT_SLOTS(1);
    };

    class RasterParticlesHostLightShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesHostLightShader, VK_SHADER_STAGE_COMPUTE_BIT, raster_particles_host_light)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_HOST_ARGS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_HOST_VERTICES)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_HOST_BATCHES)
        RW_STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_HOST_LIGHT)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_Y)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_SCATTER_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_TRANSMITTANCE_INPUT)
        SAMPLER(COMPOSITE_SKY_AP_SAMPLER)
        RASTER_PARTICLES_AIR_BINDINGS
      END_PARAMETER()
    };

    class RasterParticlesHostVertexShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesHostVertexShader, VK_SHADER_STAGE_VERTEX_BIT, raster_particles_host_vertex)

      PUSH_CONSTANTS(RasterHostParticleDrawArgs)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_HOST_ARGS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_HOST_VERTICES)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_HOST_LIGHT)
      END_PARAMETER()

      INTERFACE_OUTPUT_SLOTS(9);
    };

    class RasterParticlesHostFragmentShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesHostFragmentShader, VK_SHADER_STAGE_FRAGMENT_BIT, raster_particles_host_fragment)

      PUSH_CONSTANTS(RasterHostParticleDrawArgs)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_HOST_ARGS)
        SAMPLER2D(RASTER_PARTICLES_BINDING_HOST_TEXTURE)
        TEXTURE2D(RASTER_PARTICLES_BINDING_LINEAR_VIEW_Z)
        TEXTURE2D(RASTER_PARTICLES_BINDING_SHARED_FLAGS)
        TEXTURE2D(RASTER_PARTICLES_BINDING_PRIMARY_SURFACE_FLAGS)
        TEXTURE2D(RASTER_PARTICLES_BINDING_ATMOSPHERE_FOREGROUND)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_Y)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_SCATTER_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_TRANSMITTANCE_INPUT)
        SAMPLER(COMPOSITE_SKY_AP_SAMPLER)
        RASTER_PARTICLES_AIR_BINDINGS
      END_PARAMETER()

      INTERFACE_INPUT_SLOTS(9);
      INTERFACE_OUTPUT_SLOTS(1);
    };

    class RasterParticlesTaggedGatherShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesTaggedGatherShader, VK_SHADER_STAGE_COMPUTE_BIT, raster_particles_tagged_gather)

      PUSH_CONSTANTS(RasterTaggedParticleGatherArgs)

      BEGIN_PARAMETER()
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_GATHER_POSITIONS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_GATHER_TEXCOORDS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_GATHER_COLORS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_GATHER_INDICES)
        RW_STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_GATHER_OUTPUT)
      END_PARAMETER()
    };

    class RasterParticlesTaggedVertexShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesTaggedVertexShader, VK_SHADER_STAGE_VERTEX_BIT, raster_particles_tagged_vertex)

      PUSH_CONSTANTS(RasterTaggedParticleDrawArgs)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_HOST_ARGS)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_HOST_VERTICES)
        STRUCTURED_BUFFER(RASTER_PARTICLES_BINDING_HOST_LIGHT)
      END_PARAMETER()

      INTERFACE_OUTPUT_SLOTS(9);
    };

    class RasterParticlesTaggedFragmentShader : public ManagedShader {
      SHADER_SOURCE(RasterParticlesTaggedFragmentShader, VK_SHADER_STAGE_FRAGMENT_BIT, raster_particles_tagged_fragment)

      PUSH_CONSTANTS(RasterTaggedParticleDrawArgs)

      BEGIN_PARAMETER()
        COMMON_RAYTRACING_BINDINGS
        CONSTANT_BUFFER(RASTER_PARTICLES_BINDING_HOST_ARGS)
        SAMPLER2D(RASTER_PARTICLES_BINDING_HOST_TEXTURE)
        TEXTURE2D(RASTER_PARTICLES_BINDING_LINEAR_VIEW_Z)
        TEXTURE2D(RASTER_PARTICLES_BINDING_SHARED_FLAGS)
        TEXTURE2D(RASTER_PARTICLES_BINDING_PRIMARY_SURFACE_FLAGS)
        TEXTURE2D(RASTER_PARTICLES_BINDING_ATMOSPHERE_FOREGROUND)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_Y)
        SAMPLER3D(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_SCATTER_INPUT)
        TEXTURE3D(COMPOSITE_SKY_AP_FAR_TRANSMITTANCE_INPUT)
        SAMPLER(COMPOSITE_SKY_AP_SAMPLER)
        RASTER_PARTICLES_AIR_BINDINGS
      END_PARAMETER()

      INTERFACE_INPUT_SLOTS(9);
      INTERFACE_OUTPUT_SLOTS(1);
    };

    // Per-frame limits of host particle batches. Batches over them are dropped and counted.
    constexpr uint32_t kMaxHostQuads = 1u << 18;
    constexpr uint32_t kMaxHostBatches = 4096;
    // Per-frame limits of the game's own particle draws. Draws over them are path traced.
    constexpr uint32_t kMaxTaggedTriangles = 1u << 18;
    constexpr uint32_t kMaxTaggedDraws = 4096;

    static_assert(sizeof(RasterHostParticleVertex) == 32 && sizeof(RasterTaggedParticleGatherArgs) == 128 &&
                  sizeof(RasterTaggedParticleDrawArgs) == 48, "the shaders' layouts");
    static_assert(tagged_particles::kBlendZero == VK_BLEND_FACTOR_ZERO && tagged_particles::kBlendOne == VK_BLEND_FACTOR_ONE &&
                  tagged_particles::kBlendSrcAlpha == VK_BLEND_FACTOR_SRC_ALPHA &&
                  tagged_particles::kBlendOneMinusSrcAlpha == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA &&
                  tagged_particles::kBlendOpAdd == VK_BLEND_OP_ADD &&
                  tagged_particles::kWriteRgb == (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT));
    static_assert(tagged_particles::kFormatBgra8 == VK_FORMAT_B8G8R8A8_UNORM && tagged_particles::kFormatHalf2 == VK_FORMAT_R16G16_SFLOAT &&
                  tagged_particles::kFormatFloat2 == VK_FORMAT_R32G32_SFLOAT && tagged_particles::kFormatFloat3 == VK_FORMAT_R32G32B32_SFLOAT &&
                  tagged_particles::kFormatFloat4 == VK_FORMAT_R32G32B32A32_SFLOAT);
    static_assert(tagged_particles::kTopologyList == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST &&
                  tagged_particles::kTopologyStrip == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP &&
                  tagged_particles::kTopologyFan == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN);

    // The game draws that were selected for the pass and stay path traced, by texture, and why.
    struct PathTracedTexture {
      tagged_particles::Reason reason = tagged_particles::Reason::None;
      // The option generation of the report. A changed option decides every draw again, so older reports are out of date.
      uint64_t generation = 0;
    };
    constexpr size_t kMaxPathTracedTextures = 4096;
    std::mutex g_pathTracedMutex;
    std::unordered_map<uint64_t, PathTracedTexture> g_pathTraced;

    tagged_particles::Blend classifyBlend(const LegacyMaterialData& material) {
      const DxvkBlendMode& mode = material.blendMode;
      return tagged_particles::classifyBlend(mode.enableBlending, mode.colorSrcFactor, mode.colorDstFactor, mode.colorBlendOp,
                                             mode.writeMask, RtxOptions::enableEmissiveBlendModeTranslation());
    }

    // The texture stage as LegacyTextureOps reads it (legacy_surface.slangh), packed as Surface packs it.
    uint32_t packTextureOps(const LegacyMaterialData& material) {
      return (uint32_t(material.textureColorArg1Source) & 0x3) | ((uint32_t(material.textureColorArg2Source) & 0x3) << 2) |
             ((uint32_t(material.textureColorOperation) & 0x7) << 4) | ((uint32_t(material.textureAlphaArg1Source) & 0x3) << 7) |
             ((uint32_t(material.textureAlphaArg2Source) & 0x3) << 9) | ((uint32_t(material.textureAlphaOperation) & 0x7) << 11) |
             (material.isTextureFactorBlend ? LEGACY_SURFACE_FLAG_TEXTURE_FACTOR_BLEND : 0u) |
             (material.isVertexColorBakedLighting ? LEGACY_SURFACE_FLAG_VERTEX_COLOR_BAKED_LIGHTING : 0u);
    }

    tagged_particles::Attribute attributeOf(const RasterBuffer& buffer) {
      if (!buffer.defined()) {
        return {};
      }
      return { uint32_t(buffer.vertexFormat()), buffer.offsetFromSlice(), buffer.stride() };
    }

    // Row r of a matrix that multiplies column vectors.
    vec4 matrixRow(const Matrix4& m, uint32_t r) {
      return vec4(m[0][r], m[1][r], m[2][r], m[3][r]);
    }

    // Returns a device-local storage buffer of at least the given size, the given one when it is large enough.
    Rc<DxvkBuffer> deviceBuffer(RtxContext& ctx, const Rc<DxvkBuffer>& current, VkDeviceSize size, const char* name) {
      if (current != nullptr && current->info().size >= size) {
        return current;
      }
      DxvkBufferCreateInfo info;
      info.size = 4096;
      while (info.size < size) {
        info.size *= 2;
      }
      info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
      info.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
      info.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
      return ctx.getDevice()->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::RTXBuffer, name);
    }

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

    // Returns a host-visible buffer of at least the given size, the given one when it is large enough. Each frame writes
    // a fresh slice of it (DxvkBuffer::allocSlice), so frames in flight keep theirs.
    Rc<DxvkBuffer> hostVisibleBuffer(RtxContext& ctx, const Rc<DxvkBuffer>& current, VkDeviceSize size,
                                     VkBufferUsageFlags usage, const char* name) {
      if (current != nullptr && current->info().size >= size) {
        return current;
      }
      VkDeviceSize rounded = 4096;
      while (rounded < size) {
        rounded *= 2;
      }
      DxvkBufferCreateInfo info;
      info.size = rounded;
      info.usage = usage;
      info.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
      info.access = usage == VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT ? VK_ACCESS_UNIFORM_READ_BIT : VK_ACCESS_SHADER_READ_BIT;
      return ctx.getDevice()->createBuffer(info, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                           DxvkMemoryStats::Category::RTXBuffer, name);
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

  void RtxRasterParticles::queueHostBatch(RtxContext& ctx, HostBatch&& batch) {
    const uint32_t quads = uint32_t(batch.vertices.size() / 4);
    if (!quads) {
      return;
    }
    if (m_hostBatches.size() >= kMaxHostBatches || m_hostQueuedQuads + quads > kMaxHostQuads) {
      m_hostDroppedQuads += quads;
      return;
    }

    QueuedHostBatch queued;
    if (batch.texture) {
      // Tracked synchronously, as light gobos are, so every mip stays resident while the batch draws.
      RtxTextureManager& textureManager = ctx.getCommonObjects()->getTextureManager();
      TextureRef keyed;
      if (textureManager.findTextureByUniqueKey(size_t(batch.texture), keyed) && keyed.isValid() &&
          keyed.getImageHash() == batch.texture) {
        uint32_t textureIndex = UINT32_MAX;
        textureManager.addTexture(keyed, SAMPLER_FEEDBACK_INVALID, false, textureIndex);
        queued.texture = keyed;
      }
    }
    queued.batch = std::move(batch);
    m_hostQueuedQuads += quads;
    m_hostBatches.push_back(std::move(queued));
  }

  tagged_particles::Reason RtxRasterParticles::queueTaggedDraw(frontend::RasterParticleDraw&& draw) {
    using tagged_particles::Reason;
    const RasterGeometry& geometry = *draw.geometry;
    const DxvkImageView* view = draw.material->getColorTexture().getImageView();
    if (view == nullptr || view->info().type != VK_IMAGE_VIEW_TYPE_2D) {
      return Reason::Texture;
    }
    if (!classifyBlend(*draw.material).supported) {
      return Reason::Blend;
    }
    if (!tagged_particles::geometryReadable(geometry.topology, attributeOf(geometry.positionBuffer),
                                            attributeOf(geometry.texcoordBuffer), attributeOf(geometry.color0Buffer))) {
      return Reason::Geometry;
    }
    const uint32_t triangles = tagged_particles::triangleCount(
      geometry.topology, geometry.usesIndices() ? geometry.indexCount : geometry.vertexCount);
    if (triangles == 0) {
      return Reason::None;
    }
    if (m_taggedDraws.size() >= kMaxTaggedDraws || m_taggedQueuedTriangles + triangles > kMaxTaggedTriangles) {
      return Reason::Limit;
    }
    m_taggedQueuedTriangles += triangles;
    m_taggedDraws.push_back(std::move(draw));
    return Reason::None;
  }

  void RtxRasterParticles::reportPathTraced(uint64_t texture, tagged_particles::Reason reason) {
    const uint64_t generation = g_rtxOptionResolveGeneration.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(g_pathTracedMutex);
    const auto found = g_pathTraced.find(texture);
    if (found != g_pathTraced.end()) {
      found->second = { reason, generation };
      return;
    }
    if (g_pathTraced.size() >= kMaxPathTracedTextures) {
      return;
    }
    g_pathTraced.emplace(texture, PathTracedTexture { reason, generation });
    Logger::info(str::format("[RasterParticles] particles with texture 0x", std::hex, texture, std::dec, " stay path traced because ",
                             tagged_particles::reasonText(reason), ". Logged once per texture."));
  }

  void RtxRasterParticles::onFrameEnd() {
    if (!m_dispatchedThisFrame) {
      m_taggedDraws.clear();
      m_taggedQueuedTriangles = 0;
      m_hostBatches.clear();
      m_hostQueuedQuads = 0;
      m_hostDroppedQuads = 0;
    }
    m_dispatchedThisFrame = false;
  }

  float RtxRasterParticles::psrDistanceScale(const Resources::RaytracingOutput& rtOutput, bool skyActive, float skyUnitsPerKm) {
    // The geometry resolver stores the distance in km while the sky provider runs (cb.skyMode 1), else in world units.
    if (rtOutput.m_raytraceArgs.skyMode != 1) {
      return 1.0f;
    }
    return skyActive && skyUnitsPerKm > 0.0f ? skyUnitsPerKm : 0.0f;
  }

  void RtxRasterParticles::drawBatches(RtxContext& ctx, DxvkContextState& contextState, const Resources::RaytracingOutput& rtOutput) {
    std::vector<QueuedHostBatch> batches = std::move(m_hostBatches);
    m_hostBatches.clear();
    m_hostStatistics = {};
    m_hostStatistics.dropped = m_hostDroppedQuads;
    m_hostQueuedQuads = 0;
    m_hostDroppedQuads = 0;
    std::vector<frontend::RasterParticleDraw> tagged = std::move(m_taggedDraws);
    m_taggedDraws.clear();
    m_taggedStatistics = {};
    m_taggedQueuedTriangles = 0;
    if (batches.empty() && tagged.empty()) {
      return;
    }

    ScopedCpuProfileZone();

    const RtCamera& camera = ctx.getSceneManager().getCamera();
    const Vector3 cameraPosition = camera.getPosition();
    const Vector3 forward = normalize(camera.getDirection());
    const float cameraArray[3] = { cameraPosition.x, cameraPosition.y, cameraPosition.z };
    const float forwardArray[3] = { forward.x, forward.y, forward.z };

    // Each drawable batch's quads in back-to-front order, one after another in m_hostOrder, and the batches' mean depths.
    std::vector<uint32_t> drawable;
    std::vector<uint32_t> orderOffset;
    std::vector<float> meanDepths;
    m_hostOrder.clear();
    std::vector<uint32_t> order;
    for (uint32_t i = 0; i < batches.size(); ++i) {
      const QueuedHostBatch& queued = batches[i];
      if (queued.batch.texture && queued.texture.getImageView() == nullptr) {
        ++m_hostStatistics.waiting;
        continue;
      }
      const bool keepOrder = (queued.batch.flags & REMIXAPI_PARTICLE_BATCH_FLAG_KEEP_ORDER) != 0;
      meanDepths.push_back(host_particles::orderQuads(queued.batch.vertices, cameraArray, forwardArray, keepOrder, order, m_hostDepths));
      orderOffset.push_back(uint32_t(m_hostOrder.size()));
      m_hostOrder.insert(m_hostOrder.end(), order.begin(), order.end());
      drawable.push_back(i);
    }
    if (drawable.empty() && tagged.empty()) {
      return;
    }

    // Draws of a world space capture arrive late, so the game's order is restored here.
    std::stable_sort(tagged.begin(), tagged.end(), [](const auto& a, const auto& b) { return a.order < b.order; });

    const std::vector<uint32_t> drawOrder = host_particles::orderBatches(meanDepths);
    const uint32_t vertexCount = uint32_t(m_hostOrder.size() * 4);
    const uint32_t drawCount = uint32_t(drawable.size());

    ScopedGpuProfileZone(&ctx, "Raster Host Particles");
    ctx.setFramePassStage(RtxFramePassStage::RasterParticles);

    // The game's draws: a corner list per draw, each from its own slice of one buffer.
    struct TaggedRange {
      uint32_t firstVertex;
      uint32_t corners;
    };
    std::vector<TaggedRange> taggedRanges;
    taggedRanges.reserve(tagged.size());
    uint32_t taggedVertexCount = 0;
    for (const frontend::RasterParticleDraw& draw : tagged) {
      const RasterGeometry& geometry = *draw.geometry;
      const uint32_t triangles = tagged_particles::triangleCount(
        geometry.topology, geometry.usesIndices() ? geometry.indexCount : geometry.vertexCount);
      taggedRanges.push_back({ taggedVertexCount, triangles * 3 });
      taggedVertexCount += align(triangles * 3, uint32_t(RASTER_TAGGED_PARTICLES_VERTEX_ALIGNMENT));
      m_taggedStatistics.triangles += triangles;
    }
    m_taggedStatistics.draws = uint32_t(tagged.size());
    if (!tagged.empty()) {
      m_taggedVertices = deviceBuffer(ctx, m_taggedVertices, VkDeviceSize(taggedVertexCount) * sizeof(RasterHostParticleVertex),
                                      "Raster Tagged Particle Vertices");
      // Two uvec4 per corner (raster_particles_host_light.comp.slang).
      m_taggedLight = deviceBuffer(ctx, m_taggedLight, VkDeviceSize(taggedVertexCount) * 2 * sizeof(uvec4),
                                   "Raster Tagged Particle Light");
      ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, RasterParticlesTaggedGatherShader::getShader());
      for (uint32_t i = 0; i < tagged.size(); ++i) {
        const frontend::RasterParticleDraw& draw = tagged[i];
        const RasterGeometry& geometry = *draw.geometry;
        const TaggedRange& range = taggedRanges[i];
        const bool hasColor = geometry.color0Buffer.defined();
        const bool hasIndices = geometry.usesIndices();
        const bool index16 = hasIndices && geometry.indexBuffer.indexType() == VK_INDEX_TYPE_UINT16;

        RasterTaggedParticleGatherArgs gather {};
        for (uint32_t row = 0; row < 3; ++row) {
          gather.objectToWorld[row] = matrixRow(draw.objectToWorld, row);
        }
        for (uint32_t row = 0; row < 2; ++row) {
          gather.textureTransform[row] = matrixRow(draw.textureTransform, row);
        }
        gather.positionOffset = uint32_t(geometry.positionBuffer.offsetFromSlice() / 4);
        gather.positionStride = geometry.positionBuffer.stride() / 4;
        gather.texcoordOffset = uint32_t(geometry.texcoordBuffer.offsetFromSlice() / 4);
        gather.texcoordStride = geometry.texcoordBuffer.stride() / 4;
        if (hasColor) {
          gather.colorOffset = uint32_t(geometry.color0Buffer.offsetFromSlice() / 4);
          gather.colorStride = geometry.color0Buffer.stride() / 4;
          gather.flags |= RASTER_TAGGED_PARTICLES_COLOR;
        }
        if (hasIndices) {
          gather.indexOffset = uint32_t(geometry.indexBuffer.offsetFromSlice() / (index16 ? 2 : 4));
          gather.flags |= index16 ? RASTER_TAGGED_PARTICLES_INDEX16 : RASTER_TAGGED_PARTICLES_INDEX32;
        }
        gather.flags |= geometry.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ? RASTER_TAGGED_PARTICLES_STRIP : 0u;
        gather.flags |= geometry.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN ? RASTER_TAGGED_PARTICLES_FAN : 0u;
        gather.flags |= geometry.texcoordBuffer.vertexFormat() == VK_FORMAT_R16G16_SFLOAT ? RASTER_TAGGED_PARTICLES_HALF_TEXCOORD : 0u;
        gather.cornerCount = range.corners;
        gather.vertexCount = geometry.vertexCount;
        // The batch table holds the host batches first.
        gather.batch = drawCount + i;
        gather.outputCount = align(range.corners, uint32_t(RASTER_TAGGED_PARTICLES_VERTEX_ALIGNMENT));

        ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_GATHER_POSITIONS, geometry.positionBuffer);
        ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_GATHER_TEXCOORDS, geometry.texcoordBuffer);
        // The shader does not read the colors or indices a draw lacks.
        ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_GATHER_COLORS, hasColor ? geometry.color0Buffer : geometry.positionBuffer);
        // An odd number of 16-bit indices ends inside the last dword the shader reads, which has to be in the bound range.
        const DxvkBufferSlice& indices = hasIndices ? static_cast<const DxvkBufferSlice&>(geometry.indexBuffer) : geometry.positionBuffer;
        ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_GATHER_INDICES,
                               DxvkBufferSlice(indices.buffer(), indices.offset(),
                                               std::min<VkDeviceSize>(align(indices.length(), VkDeviceSize(4)),
                                                                      indices.buffer()->info().size - indices.offset())));
        ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_GATHER_OUTPUT,
                               DxvkBufferSlice(m_taggedVertices, VkDeviceSize(range.firstVertex) * sizeof(RasterHostParticleVertex),
                                               VkDeviceSize(gather.outputCount) * sizeof(RasterHostParticleVertex)));
        ctx.pushConstants(0, sizeof(gather), &gather);
        ctx.dispatch((gather.outputCount + 63) / 64, 1, 1);
      }
      // The scene's passes write some of these buffers in later frames, so none stays bound for writing.
      ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_GATHER_OUTPUT, DxvkBufferSlice());
    }

    m_hostVertices = hostVisibleBuffer(ctx, m_hostVertices, VkDeviceSize(vertexCount) * sizeof(RasterHostParticleVertex),
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "Raster Host Particle Vertices");
    m_hostBatchTable = hostVisibleBuffer(ctx, m_hostBatchTable, VkDeviceSize(drawCount + tagged.size()) * sizeof(RasterHostParticleBatch),
                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, "Raster Host Particle Batches");
    m_hostArgs = hostVisibleBuffer(ctx, m_hostArgs, sizeof(RasterHostParticleArgs), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                   "Raster Host Particle Args");
    // Two uvec4 per corner (raster_particles_host_light.comp.slang).
    m_hostLight = deviceBuffer(ctx, m_hostLight, VkDeviceSize(vertexCount) * 2 * sizeof(uvec4), "Raster Host Particle Light");

    // The vertices in drawing order, and one batch table entry and one draw per batch.
    struct Draw {
      uint32_t firstVertex;
      uint32_t quads;
      uint32_t batch;
    };
    std::vector<Draw> draws;
    draws.reserve(drawCount);
    const float preExposure = PreExposure::get();
    const float skyScale = RtxParticleSystemManager::skyAmbientScale();
    const DxvkBufferSliceHandle vertexSlice = m_hostVertices->allocSlice();
    const DxvkBufferSliceHandle batchSlice = m_hostBatchTable->allocSlice();
    RasterHostParticleVertex* vertexOut = static_cast<RasterHostParticleVertex*>(vertexSlice.mapPtr);
    RasterHostParticleBatch* batchOut = static_cast<RasterHostParticleBatch*>(batchSlice.mapPtr);
    uint32_t written = 0;
    for (uint32_t d = 0; d < drawCount; ++d) {
      const uint32_t slot = drawOrder[d];
      const HostBatch& batch = batches[drawable[slot]].batch;
      const uint32_t quads = uint32_t(batch.vertices.size() / 4);
      const uint32_t* quadOrder = m_hostOrder.data() + orderOffset[slot];
      for (uint32_t q = 0; q < quads; ++q) {
        const host_particles::Vertex* corners = &batch.vertices[size_t(quadOrder[q]) * 4];
        for (uint32_t c = 0; c < 4; ++c) {
          RasterHostParticleVertex& out = vertexOut[written + q * 4 + c];
          out.position = vec4(corners[c].position[0], corners[c].position[1], corners[c].position[2], 0.0f);
          out.texcoord = vec2(corners[c].texcoord[0], corners[c].texcoord[1]);
          out.color = corners[c].color;
          out.batch = d;
        }
      }
      RasterHostParticleBatch& table = batchOut[d];
      table.emission = toVec4(batch.emission * preExposure, std::clamp(batch.skyLight, 0.0f, 1.0f) * skyScale);
      table.kind = uvec4 { batch.flags | (batch.additive ? RASTER_HOST_PARTICLES_FLAG_ADDITIVE : 0u), 0, 0, 0 };
      draws.push_back({ written, quads, drawable[slot] });
      written += quads * 4;
    }
    // The game's draws follow the host batches in the table. They take no sky light, as the path tracer gives its legacy
    // particles none, and additive ones emit what the path tracer's emissive blend override gives them.
    std::vector<tagged_particles::Blend> taggedBlends;
    taggedBlends.reserve(tagged.size());
    for (uint32_t i = 0; i < tagged.size(); ++i) {
      const tagged_particles::Blend blend = classifyBlend(*tagged[i].material);
      const float emission = blend.additive ? std::max(RtxOptions::emissiveBlendOverrideEmissiveIntensity(), 0.0f) * preExposure : 0.0f;
      RasterHostParticleBatch& table = batchOut[drawCount + i];
      table.emission = vec4(emission, emission, emission, 0.0f);
      table.kind = uvec4 { blend.additive ? RASTER_HOST_PARTICLES_FLAG_ADDITIVE | RASTER_HOST_PARTICLES_FLAG_UNLIT : 0u, 0, 0, 0 };
      taggedBlends.push_back(blend);
    }
    ctx.invalidateBuffer(m_hostVertices, vertexSlice);
    ctx.invalidateBuffer(m_hostBatchTable, batchSlice);
    m_hostStatistics.batches = drawCount;
    m_hostStatistics.quads = written / 4;

    // The sky provider's air, fog and light, as the emitter path binds them.
    uint32_t skyActive = 0;
    uint32_t skyHostOverride = 0;
    uint32_t skyCloudsValid = 0;
    float skyUnitsPerKm = 0.0f;
    float skyRadianceScale = 1.0f;
    ctx.bindCommonRayTracingResources(rtOutput);
    ctx.getCommonObjects()->metaNumos().bindCompositeResources(ctx, skyActive, skyUnitsPerKm, skyRadianceScale,
                                                               skyHostOverride, skyCloudsValid);
    const bool cameraInMedium = rtOutput.m_raytraceArgs.startInMediumMaterialIndex != SURFACE_INDEX_INVALID;

    const RtxGlobalVolumetrics& globalVolumetrics = ctx.getCommonObjects()->metaGlobalVolumetrics();
    const Resources::Resource& radianceY = globalVolumetrics.getCurrentVolumeAccumulatedRadianceY();
    const Resources::Resource& radianceCoCg = globalVolumetrics.getCurrentVolumeAccumulatedRadianceCoCg();
    const bool froxelLight = radianceY.view != nullptr && radianceCoCg.view != nullptr;

    const VkExtent3D outputExtent = rtOutput.m_finalOutput.resource(Resources::AccessType::Read).image->info().extent;
    const VkExtent3D renderExtent = rtOutput.m_primaryLinearViewZ.image->info().extent;

    RasterHostParticleArgs args {};
    args.cameraPosition = toVec4(cameraPosition, froxelLight ? 1.0f : 0.0f);
    args.media = vec4(skyActive && !skyHostOverride && !cameraInMedium ? 1.0f : 0.0f, skyRadianceScale > 0.0f ? 1.0f / skyRadianceScale : 0.0f,
                      skyActive ? 1.0f : 0.0f, psrDistanceScale(rtOutput, skyActive != 0, skyUnitsPerKm));
    args.resolution = uvec4 { outputExtent.width, outputExtent.height, renderExtent.width, renderExtent.height };
    args.counts = uvec4 { vertexCount, uint32_t(debugView()), hideAtViewModel() ? 1u : 0u, 0 };
    float jitter[2] = { 0.0f, 0.0f };
    camera.getJittering(jitter);
    args.exposure = vec4(preExposure, jitter[0], jitter[1], 0.0f);
    const auto writeArgs = [&]() {
      const DxvkBufferSliceHandle argsSlice = m_hostArgs->allocSlice();
      std::memcpy(argsSlice.mapPtr, &args, sizeof(args));
      ctx.invalidateBuffer(m_hostArgs, argsSlice);
    };

    // The light of every corner. The froxel radiance and the air bound here stay bound for the draws, whose fragment
    // shader reads them at every pixel.
    Rc<DxvkSampler> linearSampler = ctx.getResourceManager().getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_HOST_ARGS, DxvkBufferSlice(m_hostArgs));
    ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_HOST_BATCHES, DxvkBufferSlice(m_hostBatchTable));
    // The corners and their light, of the host batches or of the game's draws.
    const auto bindCorners = [&](bool taggedDraws) {
      ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_HOST_VERTICES, DxvkBufferSlice(taggedDraws ? m_taggedVertices : m_hostVertices));
      ctx.bindResourceBuffer(RASTER_PARTICLES_BINDING_HOST_LIGHT, DxvkBufferSlice(taggedDraws ? m_taggedLight : m_hostLight));
    };
    ctx.bindResourceView(RASTER_PARTICLES_BINDING_RADIANCE_Y, froxelLight ? radianceY.view : nullptr, nullptr);
    ctx.bindResourceView(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG, froxelLight ? radianceCoCg.view : nullptr, nullptr);
    ctx.bindResourceSampler(RASTER_PARTICLES_BINDING_RADIANCE_Y, linearSampler);
    ctx.bindResourceSampler(RASTER_PARTICLES_BINDING_RADIANCE_CO_CG, linearSampler);
    ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, RasterParticlesHostLightShader::getShader());
    if (vertexCount != 0) {
      writeArgs();
      bindCorners(false);
      ctx.dispatch((vertexCount + 63) / 64, 1, 1);
    }
    if (taggedVertexCount != 0) {
      args.counts.x = taggedVertexCount;
      writeArgs();
      bindCorners(true);
      ctx.dispatch((taggedVertexCount + 63) / 64, 1, 1);
    }

    // The draws: the game's in its own order, with the host batches between them, farthest first. Untextured batches
    // sample white.
    std::vector<float> hostDepths;
    hostDepths.reserve(drawCount);
    for (uint32_t slot : drawOrder) {
      hostDepths.push_back(meanDepths[slot]);
    }
    std::vector<tagged_particles::Depth> taggedDepths;
    taggedDepths.reserve(tagged.size());
    for (const frontend::RasterParticleDraw& draw : tagged) {
      tagged_particles::Depth depth;
      depth.known = draw.centre.has_value();
      depth.value = depth.known ? dot(*draw.centre - cameraPosition, forward) : 0.0f;
      taggedDepths.push_back(depth);
    }
    Rc<DxvkImageView> white;
    for (const Draw& draw : draws) {
      if (batches[draw.batch].texture.getImageView() == nullptr) {
        white = ctx.getResourceManager().getWhiteTexture(Rc<DxvkContext>(&ctx));
        break;
      }
    }
    {
      const DxvkContextState stateCopy = contextState;

      ctx.bindResourceView(RASTER_PARTICLES_BINDING_LINEAR_VIEW_Z, rtOutput.m_primaryLinearViewZ.view, nullptr);
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_SHARED_FLAGS, rtOutput.m_sharedFlags.view, nullptr);
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_PRIMARY_SURFACE_FLAGS, rtOutput.m_primarySurfaceFlags.view, nullptr);
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_ATMOSPHERE_FOREGROUND, rtOutput.m_atmosphereForeground.view, nullptr);
      setupRasterState(ctx, rtOutput.m_finalOutput.resource(Resources::AccessType::ReadWrite));
      const auto drawTagged = [&](uint32_t index) {
        const frontend::RasterParticleDraw& draw = tagged[index];
        const LegacyMaterialData& material = *draw.material;
        const tagged_particles::Blend& blend = taggedBlends[index];
        DxvkImageView* view = material.getColorTexture().getImageView();
        ctx.bindResourceView(RASTER_PARTICLES_BINDING_HOST_TEXTURE, Rc<DxvkImageView>(view), nullptr);
        // The game's own filter and address modes.
        ctx.bindResourceSampler(RASTER_PARTICLES_BINDING_HOST_TEXTURE, material.getSampler() != nullptr
          ? material.getSampler()
          : ctx.getResourceManager().getSampler(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT));

        RasterTaggedParticleDrawArgs drawArgs {};
        drawArgs.firstVertex = taggedRanges[index].firstVertex;
        drawArgs.flags = (blend.additive ? RASTER_HOST_PARTICLES_FLAG_ADDITIVE | RASTER_HOST_PARTICLES_FLAG_UNLIT : 0u) |
                         (blend.invertAlpha ? RASTER_HOST_PARTICLES_FLAG_INVERT_ALPHA : 0u) |
                         (blend.ignoreAlpha ? RASTER_HOST_PARTICLES_FLAG_IGNORE_ALPHA : 0u) |
                         (draw.copyInScene ? RASTER_HOST_PARTICLES_FLAG_HIDE_BEHIND_PSR : 0u) |
                         (draw.clipPlane.has_value() ? RASTER_HOST_PARTICLES_FLAG_CLIP_PLANE : 0u);
        if (RtxOptions::linearizeSrgbTextures() && TextureUtils::isSRGB(view->info().format)) {
          drawArgs.flags |= RASTER_HOST_PARTICLES_FLAG_TEXTURE_LINEAR;
        }
        drawArgs.softness = std::max(RtxOptions::particleSoftnessFactor(), 0.0f);
        drawArgs.tFactor = material.tFactor;
        if (draw.clipPlane.has_value()) {
          drawArgs.clipPlane = toVec4(*draw.clipPlane);
        }
        drawArgs.textureOps = packTextureOps(material);
        drawArgs.alphaTest = uint32_t(material.alphaTestCompareOp) | (uint32_t(material.alphaTestReferenceValue) << 8);
        ctx.pushConstants(0, sizeof(drawArgs), &drawArgs);
        ctx.draw(taggedRanges[index].corners, 1, 0, 0);
      };

      int bound = -1;
      for (const tagged_particles::Draw& item : tagged_particles::mergeDraws(taggedDepths, hostDepths)) {
        if (bound != int(item.tagged)) {
          bound = int(item.tagged);
          bindCorners(item.tagged);
          ctx.bindShader(VK_SHADER_STAGE_VERTEX_BIT, item.tagged ? RasterParticlesTaggedVertexShader::getShader()
                                                                 : RasterParticlesHostVertexShader::getShader());
          ctx.bindShader(VK_SHADER_STAGE_FRAGMENT_BIT, item.tagged ? RasterParticlesTaggedFragmentShader::getShader()
                                                                   : RasterParticlesHostFragmentShader::getShader());
        }
        if (item.tagged) {
          drawTagged(item.index);
          continue;
        }
        const Draw& draw = draws[item.index];
        const QueuedHostBatch& queued = batches[draw.batch];
        DxvkImageView* view = queued.texture.getImageView();
        if (view == nullptr) {
          ctx.bindResourceView(RASTER_PARTICLES_BINDING_HOST_TEXTURE, white, nullptr);
        } else {
          ctx.bindResourceView(RASTER_PARTICLES_BINDING_HOST_TEXTURE, Rc<DxvkImageView>(view), nullptr);
        }
        const uint32_t flags = queued.batch.flags;
        ctx.bindResourceSampler(RASTER_PARTICLES_BINDING_HOST_TEXTURE, ctx.getResourceManager().getSampler(
          VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR,
          (flags & REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_U) != 0 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT,
          (flags & REMIXAPI_PARTICLE_BATCH_FLAG_CLAMP_V) != 0 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT,
          VK_SAMPLER_ADDRESS_MODE_REPEAT));

        RasterHostParticleDrawArgs drawArgs {};
        drawArgs.firstVertex = draw.firstVertex;
        drawArgs.flags = flags | (queued.batch.additive ? RASTER_HOST_PARTICLES_FLAG_ADDITIVE : 0u);
        if (view != nullptr && RtxOptions::linearizeSrgbTextures() && TextureUtils::isSRGB(view->info().format)) {
          drawArgs.flags |= RASTER_HOST_PARTICLES_FLAG_TEXTURE_LINEAR;
        }
        drawArgs.softScale = queued.batch.softDistance > 0.0f ? 1.0f / queued.batch.softDistance : 0.0f;
        ctx.pushConstants(0, sizeof(drawArgs), &drawArgs);
        ctx.draw(draw.quads * 6, 1, 0, 0);
      }

      contextState = stateCopy;
    }
  }

  void RtxRasterParticles::dispatch(RtxContext& ctx, DxvkContextState& contextState, const Resources::RaytracingOutput& rtOutput) {
    m_dispatchedThisFrame = true;
    // Host batches are drawn whenever a host submits them: the API call is their opt-in. The game's own draws have their
    // mode and texture lists.
    drawBatches(ctx, contextState, rtOutput);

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
    args.flags = uvec4 { uint32_t(debugView()), hideAtViewModel() ? 1u : 0u, skyHostOverride, 0 };
    float jitter[2] = { 0.0f, 0.0f };
    camera.getJittering(jitter);
    args.jitter = vec4(jitter[0], jitter[1], 0.0f, 0.0f);
    args.media = vec4(skyActive && !cameraInMedium ? 1.0f : 0.0f, skyRadianceScale > 0.0f ? 1.0f / skyRadianceScale : 0.0f,
                      cameraInMedium ? 1.0f : 0.0f, psrDistanceScale(rtOutput, skyActive != 0, skyUnitsPerKm));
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
      ctx.bindResourceView(RASTER_PARTICLES_BINDING_PRIMARY_SURFACE_FLAGS, rtOutput.m_primarySurfaceFlags.view, nullptr);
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

    // Host batches draw whether or not the emitters are enabled.
    ImGui::Text("Host particle batches: %u, quads: %u", m_hostStatistics.batches, m_hostStatistics.quads);
    ImGui::Text("Host batches waiting for a texture: %u, quads over the limit: %u", m_hostStatistics.waiting,
                m_hostStatistics.dropped);

    static const char* kTaggedModes[] = { "Path Traced", "Automatic", "Rasterize All" };
    int taggedMode = std::clamp(taggedParticles(), 0, 2);
    if (ImGui::Combo("Game Particles", &taggedMode, kTaggedModes, 3)) {
      taggedParticlesObject().setDeferred(taggedMode);
    }
    RemixGui::SetTooltipToLastWidgetOnHover("How the particles a game draws itself (Particle Texture in the texture tagging menu) are drawn. "
                                            "Automatic rasterizes smoke, dust and steam, and path traces fire and sparks, which light the scene. "
                                            "Rasterized particles are much cheaper, but light nothing and cast no shadows.");
    RemixGui::Checkbox("Show Rasterized Game Particles in Reflections", &taggedParticlesInReflectionsObject());
    RemixGui::SetTooltipToLastWidgetOnHover("Also path traces a copy that only reflections, refractions and indirect light see. "
                                            "It costs about as much as path tracing the particles, except for the part the camera sees directly.");
    ImGui::Text("Rasterized game particle draws: %u, triangles: %u", m_taggedStatistics.draws, m_taggedStatistics.triangles);
    {
      uint32_t counts[size_t(tagged_particles::Reason::Count)] = {};
      uint32_t total = 0;
      {
        const uint64_t generation = g_rtxOptionResolveGeneration.load(std::memory_order_acquire);
        std::lock_guard<std::mutex> lock(g_pathTracedMutex);
        for (const auto& [texture, entry] : g_pathTraced) {
          if (entry.generation == generation) {
            ++counts[size_t(entry.reason)];
            ++total;
          }
        }
      }
      ImGui::Text("Particle textures that stay path traced: %u", total);
      for (size_t r = 0; total != 0 && r < size_t(tagged_particles::Reason::Count); ++r) {
        if (counts[r] != 0) {
          ImGui::TextWrapped("  %u because %s", counts[r], tagged_particles::reasonText(tagged_particles::Reason(r)));
        }
      }
    }
    RemixGui::Separator();

    RemixGui::Checkbox("Enable Rain, Snow and Emitters", &enableObject());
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
