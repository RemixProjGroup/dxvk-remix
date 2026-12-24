#pragma once

#include <chrono>

#include "d3d9_include.h"
#include "d3d9_state.h"

#include "d3d9_util.h"
#include "d3d9_buffer.h"

#include "d3d9_rtx.h"
#include "d3d9_device.h"
#include "d3d9_swapchain.h"

#include "../util/util_fastops.h"
#include "../util/util_math.h"
#include "../util/util_worker_scaling.h"
#include "d3d9_rtx_utils.h"
#include "d3d9_texture.h"
#include "d3d9_shader_light.h"
#include "d3d9_shader_matrix.h"
#include "../dxvk/rtx_render/rtx_frontend_interface.h"
#include "../dxvk/rtx_render/rtx_option_layer.h"
#include "../dxvk/rtx_render/rtx_raster_particles.h"
#include "../dxvk/rtx_render/rtx_terrain_baker.h"
#include "../dxvk/rtx_render/rtx_types.h"
#include "../dxvk/rtx_render/rtx_geometry_utils.h"
#include "../dxvk/rtx_render/rtx_image_utils.h"
#include "../dxvk/dxvk_perf_counters.h"
#if REMIX_D3D9_FRONTEND
#include "../frontends/d3d9/d3d9_camera.h"
#endif

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>

namespace dxvk {
  static const bool s_isDxvkResolutionEnvVarSet = (env::getEnvVar("DXVK_RESOLUTION_WIDTH") != "") || (env::getEnvVar("DXVK_RESOLUTION_HEIGHT") != "");
  
  // We only look at RT 0 currently.
  const uint32_t kRenderTargetIndex = 0;

  #define CATEGORIES_REQUIRE_DRAW_CALL_STATE  InstanceCategories::Sky, InstanceCategories::Terrain
  #define CATEGORIES_REQUIRE_GEOMETRY_COPY    InstanceCategories::Terrain, InstanceCategories::WorldUI

#if REMIX_D3D9_FRONTEND
  namespace {
    // A draw's camera inputs as the D3D9 frontend's CS-thread preparation sees them. In rtx.fusedWorldViewMode View the
    // world-view matrix becomes the world matrix and the camera is identity. In World mode the D3D9 matrices already
    // have that form.
    translator::CameraInputs frontendCameraInputs(const DrawCallTransforms& transforms) {
      translator::CameraInputs camera;
      const bool fusedView = RtxOptions::fusedWorldViewMode() == FusedWorldViewMode::View;
      camera.worldToView = fusedView ? Matrix4() : transforms.worldToView;
      camera.viewToProjection = transforms.viewToProjection;
      camera.objectToWorld = fusedView ? transforms.objectToView : transforms.objectToWorld;
      camera.objectToView = transforms.objectToView;
      camera.preCombined = RtxOptions::resolvePreCombinedMatrices() && isIdentityExact(camera.worldToView);
      return camera;
    }

    // Returns the diagonal of the box of the vertices at pFirst, in world units.
    // Returns 0 when the vertices do not fit the buffer or the size is not finite.
    float drawnExtent(const RasterBuffer& positions, const float* pFirst, uint32_t vertexCount, const Matrix4& objectToWorld) {
      const VkDeviceSize end = positions.offsetFromSlice() + VkDeviceSize(positions.stride()) * (VkDeviceSize(vertexCount) - 1) + 3 * sizeof(float);
      if (vertexCount == 0 || end > positions.length()) {
        return 0.f;
      }
      Vector3 low(std::numeric_limits<float>::infinity());
      Vector3 high(-std::numeric_limits<float>::infinity());
      const uint8_t* pVertex = reinterpret_cast<const uint8_t*>(pFirst);
      for (uint32_t i = 0; i < vertexCount; ++i, pVertex += positions.stride()) {
        const float* pPosition = reinterpret_cast<const float*>(pVertex);
        for (uint32_t axis = 0; axis < 3; ++axis) {
          low[axis] = std::min(low[axis], pPosition[axis]);
          high[axis] = std::max(high[axis], pPosition[axis]);
        }
      }
      const float scale = std::max({ length(objectToWorld[0].xyz()), length(objectToWorld[1].xyz()), length(objectToWorld[2].xyz()) });
      const float extent = scale * length(high - low);
      return std::isfinite(extent) ? extent : 0.f;
    }
  }
#endif

  // World-space shader capture, see documentation/WorldSpaceShaderCapture.md.
  namespace {
    std::string trimName(const std::string& name) {
      const size_t first = name.find_first_not_of(" \t");
      if (first == std::string::npos) {
        return std::string();
      }
      const size_t last = name.find_last_not_of(" \t");
      return name.substr(first, last - first + 1);
    }

    // Returns the texture stage of the first sampler in names that the shader declares.
    // Returns UINT32_MAX when it declares none of them.
    uint32_t findSamplerStage(const std::vector<DxsoCtab::Constant>& ctab, const std::vector<std::string>& names) {
      constexpr uint32_t kSamplerRegisterSet = 3;
      for (const std::string& name : names) {
        for (const DxsoCtab::Constant& constant : ctab) {
          if (constant.registerSet == kSamplerRegisterSet && constant.name == name && constant.registerIndex < caps::TextureStageCount) {
            return constant.registerIndex;
          }
        }
      }
      return UINT32_MAX;
    }

    // Returns the trimmed, non-empty entries of a comma-separated list.
    std::vector<std::string> splitNameList(const std::string& list) {
      std::vector<std::string> names;
      size_t start = 0;
      while (start <= list.size()) {
        size_t end = list.find(',', start);
        if (end == std::string::npos) {
          end = list.size();
        }
        std::string name = trimName(list.substr(start, end - start));
        if (!name.empty()) {
          names.push_back(std::move(name));
        }
        start = end + 1;
      }
      return names;
    }

    // Returns nullptr when the constant table has no constant of that name.
    const DxsoCtab::Constant* findCtabConstant(const std::vector<DxsoCtab::Constant>& ctab, const std::string& name) {
      if (name.empty()) {
        return nullptr;
      }
      for (const DxsoCtab::Constant& constant : ctab) {
        if (constant.name == name && constant.registerCount > 0) {
          return &constant;
        }
      }
      return nullptr;
    }

    const DxsoCtab::Constant* findCtabMatrix(const std::vector<DxsoCtab::Constant>& ctab, const std::string& name) {
      const auto* pConstant = findCtabConstant(ctab, name);
      return pConstant != nullptr && pConstant->isMatrix() ? pConstant : nullptr;
    }

    Vector4 identityRow(uint32_t row) {
      Vector4 value(0.f);
      if (row < 4) {
        value[row] = 1.f;
      }
      return value;
    }

    // True when the matrix maps positions without perspective, within the precision of a matrix divided out of
    // another one.
    bool isAffineTransform(const Matrix4& matrix) {
      const float scale = std::max({ length(matrix[0].xyz()), length(matrix[1].xyz()), length(matrix[2].xyz()), 1e-6f });
      const float tolerance = 1e-3f * scale;
      return std::abs(matrix[0].w) < tolerance && std::abs(matrix[1].w) < tolerance && std::abs(matrix[2].w) < tolerance &&
             std::abs(matrix[3].w - 1.f) < 1e-3f;
    }

    // True when the two matrices are equal within a relative tolerance.
    bool isNearMatrix(const Matrix4& a, const Matrix4& b) {
      for (uint32_t row = 0; row < 4; ++row) {
        for (uint32_t column = 0; column < 4; ++column) {
          const float x = a[row][column];
          const float y = b[row][column];
          if (std::abs(x - y) > 1e-3f * std::max({ 1.f, std::abs(x), std::abs(y) })) {
            return false;
          }
        }
      }
      return true;
    }

    // True for an affine matrix without scale: a rotation and a translation, as a view matrix is.
    bool isRigidTransform(const Matrix4& matrix) {
      if (!isAffineTransform(matrix)) {
        return false;
      }
      for (uint32_t row = 0; row < 3; ++row) {
        if (std::abs(length(matrix[row].xyz()) - 1.f) > 1e-2f) {
          return false;
        }
        for (uint32_t other = row + 1; other < 3; ++other) {
          if (std::abs(dot(matrix[row].xyz(), matrix[other].xyz())) > 1e-2f) {
            return false;
          }
        }
      }
      return true;
    }

    // True for a D3D perspective projection, which keeps x and y apart and writes view z to w.
    bool isPerspectiveProjection(const Matrix4& m) {
      return shaderMatrixIsProjection(m);
    }

    // True when the affine matrix is identity within the precision of a matrix divided out of another one.
    // The translation tolerance is in world units.
    bool isIdentityTransform(const Matrix4& matrix) {
      for (uint32_t row = 0; row < 3; ++row) {
        for (uint32_t column = 0; column < 3; ++column) {
          if (std::abs(matrix[row][column] - (row == column ? 1.f : 0.f)) > 1e-3f) {
            return false;
          }
        }
      }
      return length(matrix[3].xyz()) < 1e-2f;
    }

    // Returns the affine matrix rounded to 1/4096 in its rotation and scale and to 1/256 world units in its translation.
    Matrix4 snapTransform(const Matrix4& matrix) {
      Matrix4 snapped;
      for (uint32_t row = 0; row < 4; ++row) {
        const float step = row < 3 ? 4096.f : 256.f;
        for (uint32_t column = 0; column < 3; ++column) {
          snapped[row][column] = std::round(matrix[row][column] * step) / step;
        }
        snapped[row].w = row < 3 ? 0.f : 1.f;
      }
      return snapped;
    }

    // Reads a matrix constant as D3D9 stores fixed-function transforms: one register per row.
    // Rows the constant does not hold are taken from identity.
    Matrix4 loadConstantMatrix(const D3D9ShaderConstantsVSSoftware& constants, const DxsoCtab::Constant& constant) {
      const uint32_t count = constant.registerIndex < caps::MaxFloatConstantsVS
        ? std::min(constant.registerCount, caps::MaxFloatConstantsVS - constant.registerIndex) : 0;
      return loadShaderMatrix(count ? &constants.fConsts[constant.registerIndex] : nullptr, count, constant.transposed);
    }

    // The value of the constant's register at the row, for a matrix in the layout loadConstantMatrix returns.
    Vector4 constantRegister(const DxsoCtab::Constant& constant, const Matrix4& matrix, uint32_t row) {
      return row < 4 ? (constant.transposed ? transpose(matrix)[row] : matrix[row]) : Vector4(0.f);
    }

#if REMIX_D3D9_FRONTEND  // DrawParameters and the replay exist only with the D3D9 frontend.
    // Re-issues the draw bound on the context with the patched vertex shader constants and the capture in world space,
    // then restores both constant buffers. The vertex shader moves the replay's vertices out of view.
    void replayWorldSpaceCapture(DxvkContext& ctx, const DrawParameters& params, const std::vector<std::pair<uint32_t, Vector4>>& patches,
                                 const DxvkBufferSlice& capturedVertices) {
      if (capturedVertices.defined()) {
        ctx.bindResourceBuffer(getVertexCaptureBufferSlot(), capturedVertices);
      }
      const uint32_t constantSlot = computeResourceSlotId(DxsoProgramType::VertexShader, DxsoBindingType::ConstantBuffer, DxsoConstantBuffers::VSConstantBuffer);
      const uint32_t captureSlot = computeResourceSlotId(DxsoProgramType::VertexShader, DxsoBindingType::ConstantBuffer, DxsoConstantBuffers::VSVertexCaptureData);
      const Rc<DxvkBuffer> constantBuffer = ctx.getShaderResourceSlot(constantSlot).bufferSlice.buffer();
      const Rc<DxvkBuffer> captureBuffer = ctx.getShaderResourceSlot(captureSlot).bufferSlice.buffer();
      const auto drawOnce = [&]() {
        if (params.indexCount == 0) {
          ctx.DxvkContext::draw(params.vertexCount, params.instanceCount, params.vertexOffset, 0);
        } else {
          ctx.DxvkContext::drawIndexed(params.indexCount, params.instanceCount, params.firstIndex, params.vertexOffset, 0);
        }
      };
      // The buffer must hold the registers the replay patches.
      uint32_t lastRegister = 0;
      for (const auto& [reg, value] : patches) {
        lastRegister = std::max(lastRegister, reg);
      }
      const size_t requiredConstantBytes = offsetof(D3D9ShaderConstantsVSHardware, fConsts) + (size_t(lastRegister) + 1) * sizeof(Vector4);
      if (constantBuffer == nullptr || captureBuffer == nullptr || constantBuffer->info().size < requiredConstantBytes) {
        static uint32_t s_skipLogs = 0;
        if (s_skipLogs < 20) {
          ++s_skipLogs;
          Logger::warn(str::format("[WorldSpaceCapture] replay skipped: constants ", constantBuffer == nullptr ? std::string("missing")
                                   : str::format(constantBuffer->info().size, " bytes of ", requiredConstantBytes),
                                   ", capture data ", captureBuffer == nullptr ? "missing" : "bound",
                                   ". The draw's own capture is kept."));
        }
        // A draw whose own capture went to the scratch buffer is drawn again into the captured vertices.
        if (capturedVertices.defined()) {
          drawOnce();
        }
        return;
      }

      const size_t constantSize = size_t(constantBuffer->info().size);
      std::vector<uint8_t> previousConstants(constantSize);
      std::memcpy(previousConstants.data(), constantBuffer->mapPtr(0), constantSize);
      const D3D9RtxVertexCaptureData previousCapture = *static_cast<const D3D9RtxVertexCaptureData*>(captureBuffer->mapPtr(0));

      const DxvkBufferSliceHandle patchedConstants = constantBuffer->allocSlice();
      ctx.invalidateBuffer(constantBuffer, patchedConstants);
      std::memcpy(patchedConstants.mapPtr, previousConstants.data(), constantSize);
      Vector4* pRegisters = reinterpret_cast<D3D9ShaderConstantsVSHardware*>(patchedConstants.mapPtr)->fConsts;
      for (const auto& [reg, value] : patches) {
        if (reg < caps::MaxFloatConstantsVS) {
          pRegisters[reg] = value;
        }
      }

      const DxvkBufferSliceHandle worldSpaceCapture = captureBuffer->allocSlice();
      ctx.invalidateBuffer(captureBuffer, worldSpaceCapture);
      D3D9RtxVertexCaptureData& capture = *static_cast<D3D9RtxVertexCaptureData*>(worldSpaceCapture.mapPtr);
      capture = previousCapture;
      capture.worldSpace = 1;

      drawOnce();

      const DxvkBufferSliceHandle restoredConstants = constantBuffer->allocSlice();
      ctx.invalidateBuffer(constantBuffer, restoredConstants);
      std::memcpy(restoredConstants.mapPtr, previousConstants.data(), constantSize);

      const DxvkBufferSliceHandle restoredCapture = captureBuffer->allocSlice();
      ctx.invalidateBuffer(captureBuffer, restoredCapture);
      *static_cast<D3D9RtxVertexCaptureData*>(restoredCapture.mapPtr) = previousCapture;
    }
#endif
  }

  XXH64_hash_t D3D9Rtx::hashVertexShaderFloatConstants(uint32_t registerCount, XXH64_hash_t seed,
                                                       const DxsoConstantMask* pKept) const {
    const D3D9ShaderConstantsVSSoftware& constants = d3d9State().vsConsts;
    if (!m_worldSpaceDraw.active) {
      return XXH3_64bits_withSeed(&constants.fConsts[0], registerCount * sizeof(Vector4), seed);
    }
    const uint32_t selector = captureTexcoordSelector();
    if (selector != 0) { seed = XXH3_64bits_withSeed(&selector, sizeof(selector), seed); }
    const uint32_t count = std::min<uint32_t>(registerCount, caps::MaxFloatConstantsVS);
    std::array<Vector4, caps::MaxFloatConstantsVS> registers;
    std::memcpy(registers.data(), &constants.fConsts[0], count * sizeof(Vector4));
    for (const auto& [reg, value] : m_worldSpaceDraw.stableRegisters) {
      if (reg < count) {
        registers[reg] = value;
      }
    }
    // A patched register holds identity or the object's transform, which is recomputed from the camera each frame and
    // differs in its last bits while the object stays still. The rounded placement stands in for it, so the hash
    // changes only when the object moves.
    for (const auto& [reg, value] : m_worldSpaceDraw.patches) {
      if (reg < count) {
        registers[reg] = Vector4(0.f);
      }
    }
    seed = XXH3_64bits_withSeed(&m_worldSpaceDraw.placement, sizeof(m_worldSpaceDraw.placement), seed);
    // The constants of an object that moves with the camera, such as a held weapon, do not change when it moves.
    if (m_worldSpaceDraw.eyeRelative && !m_worldSpaceDraw.placedByConstants) {
      const Matrix4 eye = snapTransform(Matrix4(m_worldSpaceDraw.eye));
      seed = XXH3_64bits_withSeed(&eye, sizeof(eye), seed);
    }
    for (const uint32_t reg : m_worldSpaceDraw.unhashed) {
      if (reg < count) {
        registers[reg] = Vector4(0.f);
      }
    }
    if (pKept != nullptr) {
      for (uint32_t reg = 0; reg < count; reg++) {
        if (((*pKept)[reg / 64] & (uint64_t(1) << (reg % 64))) == 0) {
          registers[reg] = Vector4(0.f);
        }
      }
    }
    return XXH3_64bits_withSeed(registers.data(), count * sizeof(Vector4), seed);
  }

  bool D3D9Rtx::capturedConstantMask(DxsoConstantMask& mask) const {
    // The outputs here mirror what prepareVertexCapture takes from the capture.
    const D3D9CommonShader* pShader = d3d9State().vertexShader->GetCommonShader();
    const DxsoOutputConstants& outputs = pShader->GetCaptureInfo().analysis.outputConstants;
    if (!outputs.valid) {
      return false;
    }
    mask = {};
    outputs.addOutput(DxsoUsage::Position, 0, mask);
    const uint32_t selector = captureTexcoordSelector();
    outputs.addOutput(DxsoUsage::Texcoord, selector != 0 ? (selector & 0xff) - 1 : 0, mask);
    DxsoUsage normalUsage = DxsoUsage::Normal;
    uint32_t normalUsageIndex = 0;
    if (capturesOutputNormal(pShader) && pShader->GetCapturedNormal(normalUsage, normalUsageIndex)) {
      outputs.addOutput(normalUsage, normalUsageIndex, mask);
    }
    if (d3d9State().pixelShader == nullptr || WorldSpaceCapture::captureVertexColor() || WorldSpaceCapture::recoverLitMaterials()) {
      outputs.addOutput(DxsoUsage::Color, 0, mask);
    }
    return true;
  }

  const DxsoConstantMask* D3D9Rtx::keptConstants(DxsoConstantMask& storage) const {
    if (!m_worldSpaceDraw.active || !WorldSpaceCapture::hashCapturedConstantsOnly() || !capturedConstantMask(storage)) {
      return nullptr;
    }
    return &storage;
  }

  XXH64_hash_t D3D9Rtx::hashVertexShaderConstants(XXH64_hash_t seed, const DxsoConstantMask* pKept) const {
    const D3D9ConstantSets& cb = m_parent->m_consts[DxsoProgramTypes::VertexShader];
    seed = hashVertexShaderFloatConstants(cb.meta.maxConstIndexF, seed, pKept);
    seed = XXH3_64bits_withSeed(&d3d9State().vsConsts.iConsts[0], cb.meta.maxConstIndexI * sizeof(int) * 4, seed);
    return XXH3_64bits_withSeed(&d3d9State().vsConsts.bConsts[0], cb.meta.maxConstIndexB * sizeof(uint32_t) / 32, seed);
  }

  XXH64_hash_t D3D9Rtx::meshRangeKey(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext) const {
    const auto& stream = vertexContext[0];
    const D3D9CommonBuffer* indices = drawContext.Indexed ? GetCommonBuffer(d3d9State().indices) : nullptr;
    ShaderMeshRange range;
    if (stream.pVBO != nullptr) {
      range.vertexBuffer = stream.pVBO->remixResourceId;
      range.vertexVersion = stream.pVBO->remixContentVersion;
    }
    if (indices != nullptr) {
      range.indexBuffer = indices->remixResourceId;
      range.indexVersion = indices->remixContentVersion;
      range.indexFormat = uint32_t(indices->Desc()->Format);
    }
    range.vertexOffset = stream.offset;
    range.vertexStride = stream.stride;
    range.baseVertex = drawContext.BaseVertexIndex;
    range.startIndex = drawContext.StartIndex;
    range.primitiveCount = drawContext.PrimitiveCount;
    range.primitiveType = uint32_t(drawContext.PrimitiveType);
    return range.key();
  }

  XXH64_hash_t D3D9Rtx::worldSpacePlaceKey() const {
    if (!m_worldSpaceDraw.eyeRelative) {
      return XXH3_64bits(&m_worldSpaceDraw.placement, sizeof(m_worldSpaceDraw.placement));
    }
    // The placement does not tell copies of a mesh apart, but the constants that reach the position do.
    DxsoConstantMask position;
    positionConstants(position);
    XXH64_hash_t key = 0;
    for (uint32_t reg = 0; reg < caps::MaxFloatConstantsVS; ++reg) {
      const bool patched = std::any_of(m_worldSpaceDraw.patches.begin(), m_worldSpaceDraw.patches.end(),
                                       [&](const auto& patch) { return patch.first == reg; });
      if (((position[reg / 64] >> (reg % 64)) & 1u) != 0 && !patched) {
        key = XXH3_64bits_withSeed(&d3d9State().vsConsts.fConsts[reg], sizeof(Vector4), key);
      }
    }
    return key;
  }

  bool D3D9Rtx::positionConstants(DxsoConstantMask& mask) const {
    const DxsoOutputConstants& outputs = d3d9State().vertexShader->GetCommonShader()->GetCaptureInfo().analysis.outputConstants;
    mask = {};
    if (outputs.valid && outputs.addOutput(DxsoUsage::Position, 0, mask)) {
      return true;
    }
    mask.fill(~uint64_t(0));
    return false;
  }

  void D3D9Rtx::noteSceneMesh(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext, bool unchanged) {
#if REMIX_D3D9_FRONTEND
    const uint64_t handle = m_frontendDecision.handle;
    if (!WorldSpaceCapture::shadowPassKeepsObjects() || handle == 0) {
      return;
    }
    // Only meshes that drew the same as in the last frame are kept. An animated mesh, such as a character, is a new
    // object at every pose, and keeping its earlier poses would leave copies of it behind.
    const XXH64_hash_t key = meshRangeKey(vertexContext, drawContext);
    if (!unchanged) {
      m_sceneMeshHandles.erase(key);
      return;
    }
    SceneMeshHandles& entry = m_sceneMeshHandles[key];
    // Objects drawn from the range in an earlier frame and not since are no longer what the game draws from it.
    if (entry.frame != m_shadowFrame) {
      entry.handles = {};
    }
    entry.frame = m_shadowFrame;
    if (std::find(entry.handles.begin(), entry.handles.end(), handle) != entry.handles.end()) {
      return;
    }
    // A mesh range drawn as more objects than there are slots keeps its latest ones.
    std::rotate(entry.handles.rbegin(), entry.handles.rbegin() + 1, entry.handles.rend());
    entry.handles[0] = handle;
#endif
  }

  void D3D9Rtx::noteShadowCaster(const DrawContext& drawContext) {
#if REMIX_D3D9_FRONTEND
    if (!WorldSpaceCapture::shadowPassKeepsObjects() || !m_parent->UseProgrammableVS() || m_sceneMeshHandles.empty()) {
      return;
    }
    const auto& rs = d3d9State().renderStates;
    if (!rs[D3DRS_ZENABLE] || !rs[D3DRS_ZWRITEENABLE] || d3d9State().depthStencil == nullptr) {
      return;
    }

    // A shadow map is drawn with its color writes off, or into a square or small target. The camera's scene is not.
    constexpr DWORD rgbWriteMask = D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE;
    const bool colorOff = (rs[ColorWriteIndex(kRenderTargetIndex)] & rgbWriteMask) == 0;
    bool shadowTarget = colorOff || d3d9State().renderTargets[kRenderTargetIndex] == nullptr;
    if (!shadowTarget && m_activePresentParams.has_value()) {
      const auto extent = d3d9State().renderTargets[kRenderTargetIndex]->GetSurfaceExtent();
      shadowTarget = extent.width == extent.height || extent.width * 2 < m_activePresentParams->BackBufferWidth;
    }
    if (!shadowTarget) {
      return;
    }

    const auto& stream = d3d9State().vertexBuffers[0];
    VertexContext vertices[caps::MaxStreams] = {};
    vertices[0].pVBO = GetCommonBuffer(stream.vertexBuffer);
    vertices[0].offset = stream.offset;
    vertices[0].stride = stream.stride;
    ++m_shadowDraws;
    const auto found = m_sceneMeshHandles.find(meshRangeKey(vertices, drawContext));
    if (found == m_sceneMeshHandles.end()) {
      return;
    }
    ++m_shadowMatchedDraws;
    for (const uint64_t handle : found->second.handles) {
      if (handle != 0 && m_shadowKeptThisFrame.insert(handle).second) {
        m_frontendApp.keepAlive(handle);
      }
    }
#endif
  }

  void D3D9Rtx::trackChangingConstants(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext) {
    const D3D9CommonShader* pShader = d3d9State().vertexShader->GetCommonShader();
    const uint32_t registerCount = std::min<uint32_t>(m_parent->m_consts[DxsoProgramTypes::VertexShader].meta.maxConstIndexF,
                                                      caps::MaxFloatConstantsVS);
    // The mesh range, without the shader, counts the passes of one mesh in a frame.
    const XXH64_hash_t meshKey = meshRangeKey(vertexContext, drawContext);
    const uint32_t pass = ++m_worldSpaceMeshPasses[meshKey];

    {
      const auto& rs = d3d9State().renderStates;
      const bool blend = rs[D3DRS_ALPHABLENDENABLE] != 0;
      struct { uint32_t width = 0; uint32_t height = 0; } extent;
      if (d3d9State().renderTargets[kRenderTargetIndex] != nullptr) {
        const auto& surfaceExtent = d3d9State().renderTargets[kRenderTargetIndex]->GetSurfaceExtent();
        extent.width = surfaceExtent.width;
        extent.height = surfaceExtent.height;
      }
      const std::string state = str::format("pass", std::min<uint32_t>(pass, 4), pass >= 4 ? "+" : "",
                                            " blend=", blend ? str::format(rs[D3DRS_SRCBLEND], "/", rs[D3DRS_DESTBLEND]) : std::string("off"),
                                            " zwrite=", rs[D3DRS_ZWRITEENABLE], " zfunc=", rs[D3DRS_ZFUNC],
                                            " colorwrite=", std::hex, rs[D3DRS_COLORWRITEENABLE], std::dec,
                                            " rt=", extent.width, "x", extent.height);
      const LegacyMaterialData& material = m_activeDrawCallState.getMaterialData();
      const std::string materialState = str::format(
        " alphatest=", material.alphaTestEnabled ? str::format(uint32_t(material.alphaTestCompareOp), "/", uint32_t(material.alphaTestReferenceValue)) : std::string("off"),
        " texture=", material.usesTexture() ? "yes" : "no");
      ++m_worldSpacePassStates[state + materialState];

      const XXH64_hash_t texture = material.getColorTexture().getImageHash();
      if (pass <= 2) {
        ++m_worldSpacePassTextures[pass - 1][texture];
      }
      if (pass == 1) {
        m_worldSpaceFirstPassTexture[meshKey] = texture;
      } else if (pass == 2) {
        const auto first = m_worldSpaceFirstPassTexture.find(meshKey);
        if (first != m_worldSpaceFirstPassTexture.end() && first->second == texture) {
          ++m_worldSpaceSecondPassSameTexture;
        } else {
          ++m_worldSpaceSecondPassOtherTexture;
        }
      }
    }

    // Compares a draw with the same pass of the same mesh and shader in the previous frame.
    const uint64_t key[3] = { meshKey, pShader->GetBytecodeHash(), pass };
    const XXH64_hash_t drawKey = XXH3_64bits(key, sizeof(key));
    const Vector4* pCurrent = &d3d9State().vsConsts.fConsts[0];

    if (m_worldSpacePreviousConstants.size() > 16384) {
      m_worldSpacePreviousConstants.clear();
    }
    std::vector<Vector4>& previous = m_worldSpacePreviousConstants[drawKey];
    if (previous.size() == registerCount) {
      ++m_worldSpaceComparedDraws;
      std::vector<bool> named(registerCount, false);
      bool anyChange = false;

      // The registers the capture change test hashes as they are: kept, and neither patched nor ignored.
      DxsoConstantMask keptStorage;
      const DxsoConstantMask* pKept = keptConstants(keptStorage);
      std::vector<bool> hashed(registerCount, true);
      for (uint32_t reg = 0; reg < registerCount && pKept != nullptr; ++reg) {
        hashed[reg] = ((*pKept)[reg / 64] & (uint64_t(1) << (reg % 64))) != 0;
      }
      for (const auto& [reg, value] : m_worldSpaceDraw.patches) {
        if (reg < registerCount) {
          hashed[reg] = false;
        }
      }
      for (const uint32_t reg : m_worldSpaceDraw.unhashed) {
        if (reg < registerCount) {
          hashed[reg] = false;
        }
      }

      for (const DxsoCtab::Constant& constant : pShader->GetCtabConstants()) {
        bool changed = false;
        bool hashedChanged = false;
        for (uint32_t row = 0; row < constant.registerCount; ++row) {
          const uint32_t reg = constant.registerIndex + row;
          if (reg < registerCount) {
            named[reg] = true;
            const bool differs = std::memcmp(&previous[reg], &pCurrent[reg], sizeof(Vector4)) != 0;
            changed |= differs;
            hashedChanged |= differs && hashed[reg];
          }
        }
        if (changed) {
          ++m_worldSpaceChangedNames[constant.name];
          anyChange = true;
        }
        if (hashedChanged) {
          ++m_worldSpaceRecapturingNames[str::format(std::hex, pShader->GetBytecodeHash(), std::dec, ":", constant.name)];
        }
      }
      for (uint32_t reg = 0; reg < registerCount; ++reg) {
        if (!named[reg] && std::memcmp(&previous[reg], &pCurrent[reg], sizeof(Vector4)) != 0) {
          ++m_worldSpaceChangedUnnamed;
          anyChange = true;
        }
      }
      m_worldSpaceChangedDraws += anyChange ? 1 : 0;
    }
    previous.assign(pCurrent, pCurrent + registerCount);
  }

  void D3D9Rtx::logChangingConstants() {
    for (const auto& [mesh, passes] : m_worldSpaceMeshPasses) {
      ++m_worldSpacePassHistogram[std::min<uint32_t>(passes, 4) - 1];
    }
    m_worldSpaceMeshPasses.clear();
    m_worldSpaceFirstPassTexture.clear();

    if (!WorldSpaceCapture::logChangingConstants() || ++m_worldSpaceLogFrames < 300) {
      return;
    }

    for (uint32_t passIndex = 0; passIndex < 2; ++passIndex) {
      std::vector<std::pair<XXH64_hash_t, uint32_t>> textures(m_worldSpacePassTextures[passIndex].begin(), m_worldSpacePassTextures[passIndex].end());
      std::sort(textures.begin(), textures.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
      std::string textureList;
      for (size_t i = 0; i < textures.size() && i < 8; ++i) {
        textureList += str::format(" 0x", std::hex, textures[i].first, std::dec, "=", textures[i].second);
      }
      Logger::info(str::format("[WorldSpaceCapture] pass ", passIndex + 1, " color textures (", textures.size(), " distinct):", textureList,
                               passIndex == 1 ? str::format(" | second pass same texture as first: ", m_worldSpaceSecondPassSameTexture,
                                                            ", other: ", m_worldSpaceSecondPassOtherTexture) : std::string()));
      m_worldSpacePassTextures[passIndex].clear();
    }
    m_worldSpaceSecondPassSameTexture = 0;
    m_worldSpaceSecondPassOtherTexture = 0;

    Logger::info(str::format("[WorldSpaceCapture] cameras per frame: average ",
                             m_worldSpaceCameraFrames != 0 ? float(m_worldSpaceCameraSum) / float(m_worldSpaceCameraFrames) : 0.f,
                             ", most ", m_worldSpaceCameraMax, " | shared camera constants: world ", m_worldSpaceSharedAccepted,
                             ", objects ", m_worldSpaceSharedObjects, ", rejected ", m_worldSpaceSharedRejected,
                             " | last frame:", m_worldSpaceLastFrameCameras));
    m_worldSpaceSharedAccepted = 0;
    m_worldSpaceSharedObjects = 0;

    std::vector<std::pair<XXH64_hash_t, WorldSpaceShaderDraws>> shaders(m_worldSpaceShaderDraws.begin(), m_worldSpaceShaderDraws.end());
    std::sort(shaders.begin(), shaders.end(), [](const auto& a, const auto& b) { return a.second.draws > b.second.draws; });
    std::string shaderList;
    for (size_t i = 0; i < shaders.size() && i < 24; ++i) {
      shaderList += str::format(" ", std::hex, shaders[i].first, std::dec, "=", shaders[i].second.captured, "/", shaders[i].second.draws,
                                " new=", shaders[i].second.newKeys, " dyn=", shaders[i].second.dynamic);
    }
    Logger::info(str::format("[WorldSpaceCapture] captured/all draws per vertex shader:", shaderList));
    logDrawCensus();
    m_worldSpaceShaderDraws.clear();
    m_worldSpaceSharedRejected = 0;
    m_worldSpaceCameraFrames = 0;
    m_worldSpaceCameraSum = 0;
    m_worldSpaceCameraMax = 0;

    std::vector<std::pair<std::string, uint32_t>> states(m_worldSpacePassStates.begin(), m_worldSpacePassStates.end());
    std::sort(states.begin(), states.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string stateList;
    for (size_t i = 0; i < states.size() && i < 16; ++i) {
      stateList += str::format(" [", states[i].first, "]=", states[i].second);
    }
    Logger::info(str::format("[WorldSpaceCapture] passes per mesh over ", m_worldSpaceLogFrames, " frames: 1x=",
                             m_worldSpacePassHistogram[0], " 2x=", m_worldSpacePassHistogram[1], " 3x=", m_worldSpacePassHistogram[2],
                             " 4+x=", m_worldSpacePassHistogram[3], " | pass states:", stateList));
    m_worldSpacePassHistogram = {};
    m_worldSpacePassStates.clear();
    std::vector<std::pair<std::string, uint32_t>> names(m_worldSpaceChangedNames.begin(), m_worldSpaceChangedNames.end());
    std::sort(names.begin(), names.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string list;
    for (const auto& [name, count] : names) {
      list += str::format(" ", name, "=", count);
    }
    Logger::info(str::format("[WorldSpaceCapture] changing constants over ", m_worldSpaceLogFrames, " frames: ",
                             m_worldSpaceChangedDraws, " of ", m_worldSpaceComparedDraws, " compared draws changed |",
                             list.empty() ? std::string(" none") : list, " | unnamed registers=", m_worldSpaceChangedUnnamed));
    m_worldSpaceChangedNames.clear();
    m_worldSpaceChangedUnnamed = 0;

    std::vector<std::pair<std::string, uint32_t>> recapturing(m_worldSpaceRecapturingNames.begin(), m_worldSpaceRecapturingNames.end());
    std::sort(recapturing.begin(), recapturing.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string recapturingList;
    for (size_t i = 0; i < recapturing.size() && i < 16; ++i) {
      recapturingList += str::format(" ", recapturing[i].first, "=", recapturing[i].second);
    }
    Logger::info(str::format("[WorldSpaceCapture] changed constants that the capture change test hashes, per vertex shader:",
                             recapturingList.empty() ? std::string(" none") : recapturingList));
    m_worldSpaceRecapturingNames.clear();
    m_worldSpaceComparedDraws = 0;
    m_worldSpaceChangedDraws = 0;
    m_worldSpaceLogFrames = 0;
  }

  void D3D9Rtx::observeAutoCamera(const std::vector<DxsoCtab::Constant>& ctab) {
    // A saved binding skips discovery only when this shader supplies a valid camera for it.
    const D3D9ShaderConstantsVSSoftware& constants = d3d9State().vsConsts;
    const auto* pView = findCtabMatrix(ctab, WorldSpaceCapture::worldToViewConstant());
    const auto* pProjection = findCtabMatrix(ctab, WorldSpaceCapture::viewToProjectionConstant());
    const auto* pCombined = findCtabMatrix(ctab, WorldSpaceCapture::worldToProjectionConstant());
    Matrix4 configuredView;
    Matrix4 configuredProjection;
    const bool validPair = pView != nullptr && isRigidTransform(loadConstantMatrix(constants, *pView)) &&
      ((pProjection != nullptr && isPerspectiveProjection(loadConstantMatrix(constants, *pProjection))) ||
       (pCombined != nullptr && shaderCameraCombinedCandidate(loadConstantMatrix(constants, *pCombined))));
    const bool validCombined = pCombined != nullptr && shaderCameraCombinedCandidate(loadConstantMatrix(constants, *pCombined)) &&
      splitShaderCamera(loadConstantMatrix(constants, *pCombined), configuredView, configuredProjection);
    if (m_autoCameraPhase == AutoCameraPhase::FindCamera && !WorldSpaceCapture::cameraConstants().empty() &&
        (validPair || (validCombined && !pCombined->traced))) {
      m_autoCameraPhase = AutoCameraPhase::ClassifyConstants;
      for (const std::string& name : splitNameList(WorldSpaceCapture::cameraConstants())) {
        m_autoCameraSettled.insert(name);
      }
      for (const std::string& name : splitNameList(WorldSpaceCapture::sharedCameraConstants())) {
        m_autoCameraSettled.insert(name);
      }
    }
    if (m_autoCameraPhase == AutoCameraPhase::FindCamera && !m_loggedInvalidAutoCamera &&
        pCombined != nullptr && isPerspectiveProjection(loadConstantMatrix(constants, *pCombined)) && !validPair) {
      m_loggedInvalidAutoCamera = true;
      Logger::info(str::format("[AutoCamera] saved combined binding ", WorldSpaceCapture::worldToProjectionConstant(),
                               " is projection-only; continuing camera discovery"));
    }
    constexpr uint32_t kFloatRegisterSet = 2;

    // The camera as the game sends it, not rebuilt from its parts, so that equal constants compare equal.
    if (m_autoCameraPhase == AutoCameraPhase::ClassifyConstants) {
      const DxsoCtab::Constant* pCombined = findCtabMatrix(ctab, WorldSpaceCapture::worldToProjectionConstant());
      const DxsoCtab::Constant* pView = findCtabMatrix(ctab, WorldSpaceCapture::worldToViewConstant());
      const DxsoCtab::Constant* pProjection = findCtabMatrix(ctab, WorldSpaceCapture::viewToProjectionConstant());
      // A combined constant in a shader without the view constant can hold an object times the camera. Its draws set the
      // reference when they resolve the frame camera (resolveWorldSpaceCapture).
      if (pCombined != nullptr && !pCombined->traced && pView != nullptr &&
          shaderCameraCombinedCandidate(loadConstantMatrix(constants, *pCombined))) {
        m_autoCameraReference = loadConstantMatrix(constants, *pCombined);
        m_hasAutoCameraReference = true;
      } else if (pView != nullptr && pProjection != nullptr) {
        m_autoCameraReference = loadConstantMatrix(constants, *pProjection) * loadConstantMatrix(constants, *pView);
        m_hasAutoCameraReference = true;
      }
    }
    const WorldSpaceFrameCamera* pMainCamera = m_worldSpaceFrameCamera.resolved ? &m_worldSpaceFrameCamera.camera
      : m_worldSpaceHasMainCamera ? &m_worldSpaceMainCamera : nullptr;
    for (const DxsoCtab::Constant& constant : ctab) {
      if (constant.registerSet != kFloatRegisterSet || !constant.isMatrix() ||
          constant.registerIndex + constant.registerCount > caps::MaxFloatConstantsVS || m_autoCameraSettled.count(constant.name) != 0) {
        continue;
      }
      const Matrix4 matrix = loadConstantMatrix(constants, constant);
      AutoCameraName& stats = m_autoCameraNames[constant.name];
      stats.observe(matrix, d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash());
      stats.traced = constant.traced;
      if (WorldSpaceCapture::logChangingConstants() && stats.draws == 1) {
        Logger::info(str::format("[AutoCamera] matrix ", constant.name, " c", constant.registerIndex,
                                 " count=", constant.registerCount, " transposed=", constant.transposed,
                                 " traced=", constant.traced, " values=", matrix[0], ";", matrix[1], ";", matrix[2], ";", matrix[3]));
      }
      stats.perspective += shaderMatrixHasPerspective(matrix);
      if (isRigidTransform(matrix) && !isIdentityTransform(matrix)) {
        ++stats.rigid;
      }
      if (isPerspectiveProjection(matrix)) {
        ++stats.projection;
      }
      Matrix4 splitView;
      Matrix4 splitProjection;
      if (shaderCameraCombinedCandidate(matrix) && splitShaderCamera(matrix, splitView, splitProjection)) {
        ++stats.combined;
      }
      if (m_autoCameraPhase == AutoCameraPhase::ClassifyConstants && pMainCamera != nullptr && m_hasAutoCameraReference) {
        const Matrix4& worldToProjection = m_autoCameraReference;
        // Draws whose matrix takes camera-relative positions are placed by resolveRelativeClip.
        const bool cameraRelative = WorldSpaceCapture::relativeClipMatrices() &&
          shaderCameraAtOrigin(matrix, inverseAffine(pMainCamera->worldToView)[3].xyz());
        if (isNearMatrix(matrix, pMainCamera->worldToView) || isNearMatrix(matrix, pMainCamera->viewToProjection) ||
            isNearMatrix(matrix, worldToProjection)) {
          ++stats.equalsCamera;
        } else if (!cameraRelative && !isAffineTransform(matrix) && isAffineTransform(inverse(worldToProjection) * matrix)) {
          ++stats.holdsCamera;
        }
      }
    }
  }

  void D3D9Rtx::advanceAutoCamera() {
    for (auto& [name, stats] : m_autoCameraNames) {
      stats.finishFrame();
    }
    constexpr uint32_t kPhaseFrames = 90;
    constexpr uint32_t kMinDraws = 20;
    if (++m_autoCameraFrames < kPhaseFrames) {
      return;
    }
    const auto isShared = [](const AutoCameraName& stats) {
      return stats.shared();
    };
    const auto mostly = [](uint32_t count, const AutoCameraName& stats) { return count * 10 >= stats.draws * 9; };
    // With rtx.worldSpaceCapture.saveDiscoveredBindings off, the bindings go to the derived layer, which is never saved,
    // so neither this code nor a later save from the menu writes them to rtx.conf.
    RtxOptionLayer* pRtxConf = RtxOptionLayer::getRtxConfLayer();
    const bool saveBindings = WorldSpaceCapture::saveDiscoveredBindings() && pRtxConf != nullptr;
    const RtxOptionLayer* pTarget = saveBindings ? pRtxConf : RtxOptionLayer::getDerivedLayer();

    if (m_autoCameraPhase == AutoCameraPhase::FindCamera) {
      const std::string* pView = nullptr;
      const std::string* pProjection = nullptr;
      uint32_t viewDraws = 0;
      uint32_t projectionDraws = 0;
      for (const auto& [name, stats] : m_autoCameraNames) {
        if (stats.draws < kMinDraws) {
          continue;
        }
        if (mostly(stats.rigid, stats) && isShared(stats) && stats.draws > viewDraws) {
          pView = &name;
          viewDraws = stats.draws;
        }
        if (mostly(stats.projection, stats) && stats.draws > projectionDraws) {
          pProjection = &name;
          projectionDraws = stats.draws;
        }
      }
      // The dominant perspective source can provide a combined camera when separate bindings cover fewer draws.
      const std::string* pCombined = nullptr;
      uint32_t combinedDraws = 0;
      for (const auto& [name, stats] : m_autoCameraNames) {
        const bool sharedCamera = stats.traced ? stats.hasCameraConsensus() : isShared(stats);
        if (stats.combined >= kMinDraws && uint64_t(stats.combined) * 10 >= uint64_t(stats.perspective) * 9 && sharedCamera && stats.combined > combinedDraws) {
          pCombined = &name;
          combinedDraws = stats.combined;
        }
      }
      if (pCombined != nullptr && (pView == nullptr || pProjection == nullptr || combinedDraws > std::min(viewDraws, projectionDraws))) {
        const auto& statistics = m_autoCameraNames.at(*pCombined);
        if (statistics.traced) {
          WorldSpaceFrameCamera camera;
          if (!splitShaderCamera(statistics.dominantMatrix, camera.worldToView, camera.viewToProjection)) {
            return;
          }
          m_worldSpaceMainCamera = camera;
          m_worldSpaceHasMainCamera = true;
          m_autoCameraReference = statistics.dominantMatrix;
          m_hasAutoCameraReference = true;
          Logger::info(str::format("[AutoCamera] register consensus dominant=", statistics.dominantSum,
                                   " runnerUp=", statistics.runnerUpSum, " multiShaderFrames=", statistics.diverseDominantFrames,
                                   "/", statistics.frames, "; preserving object transforms in replay"));
        }
        Logger::info(str::format("[AutoCamera] combined view and projection ", *pCombined, " (", combinedDraws, " draws)"));
        WorldSpaceCapture::worldToProjectionConstantObject().setImmediately(*pCombined, pTarget);
        WorldSpaceCapture::worldToViewConstantObject().setImmediately("", pTarget);
        WorldSpaceCapture::viewToProjectionConstantObject().setImmediately("", pTarget);
        WorldSpaceCapture::cameraConstantsObject().setImmediately(*pCombined, pTarget);
        if (saveBindings) {
          pRtxConf->save();
        }
        m_autoCameraPhase = AutoCameraPhase::ClassifyConstants;
        m_autoCameraNames.clear();
        m_autoCameraFrames = 0;
        return;
      }
      if (pView == nullptr || pProjection == nullptr) {
        // No camera yet, such as in a menu. The counts start over so the 3D frames decide.
        if (m_autoCameraFrames >= kPhaseFrames * 4) {
          Logger::info(str::format("[AutoCamera] no view and projection matrix found yet (view ", pView != nullptr ? *pView : "none",
                                   ", projection ", pProjection != nullptr ? *pProjection : "none", "), still looking"));
          if (WorldSpaceCapture::logChangingConstants()) {
            for (const auto& [name, stats] : m_autoCameraNames) {
              Logger::info(str::format("[AutoCamera] candidate ", name, " draws=", stats.draws, " rigid=", stats.rigid,
                                       " projection=", stats.projection, " perspective=", stats.perspective, " combined=", stats.combined,
                                       " shared=", stats.shared(), " values/frame=", float(stats.distinctSum) / std::max(stats.frames, 1u),
                                       " dominant=", stats.dominantSum, " runnerUp=", stats.runnerUpSum,
                                       " multiShaderFrames=", stats.diverseDominantFrames, "/", stats.frames));
            }
          }
          m_autoCameraNames.clear();
          m_autoCameraFrames = 0;
        }
        return;
      }
      Logger::info(str::format("[AutoCamera] view ", *pView, " (", viewDraws, " draws), projection ", *pProjection, " (",
                               projectionDraws, " draws)"));
      WorldSpaceCapture::worldToViewConstantObject().setImmediately(*pView, pTarget);
      WorldSpaceCapture::viewToProjectionConstantObject().setImmediately(*pProjection, pTarget);
      WorldSpaceCapture::worldToProjectionConstantObject().setImmediately("", pTarget);
      WorldSpaceCapture::cameraConstantsObject().setImmediately(*pView + ", " + *pProjection, pTarget);
      if (saveBindings) {
        pRtxConf->save();
      }
      m_autoCameraPhase = AutoCameraPhase::ClassifyConstants;
      m_autoCameraNames.clear();
      m_autoCameraFrames = 0;
      return;
    }

    // ClassifyConstants: the other matrices are compared with the camera found above, for the whole session, since
    // shaders that use other registers for the camera, such as those of characters, can first appear much later.
    m_autoCameraFrames = 0;
    constexpr uint32_t kSettleDraws = 600;
    std::vector<std::string> camera = splitNameList(WorldSpaceCapture::cameraConstants());
    std::vector<std::string> shared = splitNameList(WorldSpaceCapture::sharedCameraConstants());
    std::string summary;
    bool changed = false;
    for (auto it = m_autoCameraNames.begin(); it != m_autoCameraNames.end();) {
      const std::string& name = it->first;
      const AutoCameraName& stats = it->second;
      bool settled = false;
      if (std::find(camera.begin(), camera.end(), name) != camera.end() ||
          std::find(shared.begin(), shared.end(), name) != shared.end()) {
        settled = true;
      } else if (stats.draws >= kMinDraws && stats.equalsCamera * 4 >= stats.draws * 3) {
        camera.push_back(name);
        summary += str::format(" ", name, "=camera");
        settled = changed = true;
      } else if (stats.draws >= kMinDraws && mostly(stats.equalsCamera + stats.holdsCamera, stats) && stats.holdsCamera > 0) {
        shared.push_back(name);
        summary += str::format(" ", name, "=object*camera");
        settled = changed = true;
      } else if (stats.draws >= kSettleDraws) {
        if (stats.rigid + stats.projection + stats.combined > 0 || stats.equalsCamera + stats.holdsCamera > 0) {
          summary += str::format(" ", name, "=other(draws ", stats.draws, " equal ", stats.equalsCamera, " holds ", stats.holdsCamera,
                                 " combined ", stats.combined, " values/frame ",
                                 stats.frames > 0 ? float(stats.distinctSum) / float(stats.frames) : 0.f, ")");
        }
        settled = true;
      }
      if (settled) {
        m_autoCameraSettled.insert(name);
        it = m_autoCameraNames.erase(it);
      } else {
        ++it;
      }
    }
    if (!changed) {
      if (!summary.empty()) {
        Logger::info(str::format("[AutoCamera] settled:", summary));
      }
      return;
    }
    const auto joinNames = [](const std::vector<std::string>& names) {
      std::string joined;
      for (const std::string& name : names) {
        joined += joined.empty() ? name : ", " + name;
      }
      return joined;
    };
    WorldSpaceCapture::cameraConstantsObject().setImmediately(joinNames(camera), pTarget);
    WorldSpaceCapture::sharedCameraConstantsObject().setImmediately(joinNames(shared), pTarget);
    const bool saved = saveBindings && pRtxConf->save();
    Logger::info(str::format("[AutoCamera] classified:", summary, " | cameraConstants = ", joinNames(camera),
                             " | sharedCameraConstants = ", joinNames(shared), saved ? " | saved to rtx.conf" : " | not saved"));
  }

  bool D3D9Rtx::worldSpaceCaptureEnabled() const {
    if (!WorldSpaceCapture::enable()) {
      return false;
    }
    // A software or mixed vertex processing device uploads its vertex constants into separate float, int and bool
    // buffers, which the replay cannot read or patch.
    if (m_parent->CanSWVP()) {
      ONCE(Logger::warn("[WorldSpaceCapture] The device uses software or mixed vertex processing, which the capture does "
                        "not support. Its draws stay on the path they have without the capture."));
      return false;
    }
    // The capture's vertex shader code is compiled in when the device is created (DxsoOptions::worldSpaceCapture).
    // Shaders compiled without it cannot be replayed, so an option turned on later waits for the next start.
    if (!m_parent->GetDxsoOptions().worldSpaceCapture) {
      ONCE(Logger::warn("[WorldSpaceCapture] rtx.worldSpaceCapture.enable was turned on after the device was created. "
                        "The vertex shaders were compiled without the capture's code, so it takes effect at the next start."));
      return false;
    }
    return true;
  }

  bool D3D9Rtx::resolveWorldSpaceCapture(DrawCallTransforms& transformData, XXH64_hash_t meshKey) {
    m_worldSpaceDraw.active = false;
    m_worldSpaceDraw.vertexLightingResolved = false;
    m_worldSpaceDraw.deferSubmission = false;
    m_worldSpaceDraw.deferredSerial = 0;
    m_worldSpaceDraw.placement = Matrix4();
    m_worldSpaceDraw.patches.clear();
    m_worldSpaceDraw.unhashed.clear();
    m_worldSpaceDraw.eyeRelative = false;
    m_worldSpaceDraw.stableRegisters.clear();
    m_worldSpaceDraw.placedByConstants = false;
    m_worldSpaceDraw.ownCamera = false;
    m_worldSpaceDraw.cameraUnconfirmed = false;
    m_worldSpaceDraw.relativeMultiply = false;

    if (!worldSpaceCaptureEnabled() || !m_parent->UseProgrammableVS() || !useVertexCapture() ||
        d3d9State().vertexShader == nullptr) {
      return false;
    }

    if (m_worldSpaceNames.cameraSource != WorldSpaceCapture::cameraConstants()) {
      m_worldSpaceNames.cameraSource = WorldSpaceCapture::cameraConstants();
      m_worldSpaceNames.camera = splitNameList(m_worldSpaceNames.cameraSource);
    }
    if (m_worldSpaceNames.substituteSource != WorldSpaceCapture::substituteConstants()) {
      m_worldSpaceNames.substituteSource = WorldSpaceCapture::substituteConstants();
      m_worldSpaceNames.substitutes.clear();
      for (const std::string& pair : splitNameList(m_worldSpaceNames.substituteSource)) {
        const size_t separator = pair.find('=');
        if (separator != std::string::npos) {
          m_worldSpaceNames.substitutes.emplace_back(trimName(pair.substr(0, separator)), trimName(pair.substr(separator + 1)));
        }
      }
    }
    if (m_worldSpaceNames.sharedCameraSource != WorldSpaceCapture::sharedCameraConstants()) {
      m_worldSpaceNames.sharedCameraSource = WorldSpaceCapture::sharedCameraConstants();
      m_worldSpaceNames.sharedCamera = splitNameList(m_worldSpaceNames.sharedCameraSource);
    }
    if (m_worldSpaceNames.unprojectSource != WorldSpaceCapture::unprojectConstants()) {
      m_worldSpaceNames.unprojectSource = WorldSpaceCapture::unprojectConstants();
      m_worldSpaceNames.unproject = splitNameList(m_worldSpaceNames.unprojectSource);
    }
    if (m_worldSpaceNames.objectToViewSource != WorldSpaceCapture::objectToViewConstants()) {
      m_worldSpaceNames.objectToViewSource = WorldSpaceCapture::objectToViewConstants();
      m_worldSpaceNames.objectToView = splitNameList(m_worldSpaceNames.objectToViewSource);
    }
    if (m_worldSpaceNames.boolGatedSource != WorldSpaceCapture::boolGatedConstants()) {
      m_worldSpaceNames.boolGatedSource = WorldSpaceCapture::boolGatedConstants();
      m_worldSpaceNames.boolGated.clear();
      for (const std::string& pair : splitNameList(m_worldSpaceNames.boolGatedSource)) {
        const size_t separator = pair.find(':');
        if (separator != std::string::npos) {
          m_worldSpaceNames.boolGated.emplace_back(trimName(pair.substr(0, separator)), trimName(pair.substr(separator + 1)));
        }
      }
    }
    if (m_worldSpaceNames.ignoredSource != WorldSpaceCapture::ignoredConstants()) {
      m_worldSpaceNames.ignoredSource = WorldSpaceCapture::ignoredConstants();
      m_worldSpaceNames.ignored = splitNameList(m_worldSpaceNames.ignoredSource);
    }

    const D3D9CommonShader* pShader = d3d9State().vertexShader->GetCommonShader();
    const std::vector<DxsoCtab::Constant>& ctab = pShader->GetCtabConstants();
    const D3D9ShaderConstantsVSSoftware& constants = d3d9State().vsConsts;

    if (WorldSpaceCapture::autoDetect() && m_autoCameraPhase != AutoCameraPhase::Done) {
      observeAutoCamera(ctab);
    }

    // A combined constant can carry the shared camera on some draws and an object times that camera on others: a traced
    // register, or a discovered combined constant in a shader without a world-to-view constant. Each draw's constant is
    // divided by the frame's camera, so the replay writes world positions and every draw shares one camera.
    // See documentation/WorldSpaceShaderCapture.md, "Per-object combined matrices".
    const DxsoCtab::Constant* pRegisterCombined = findCtabMatrix(ctab, WorldSpaceCapture::worldToProjectionConstant());
    const bool registerCombined = WorldSpaceCapture::autoDetect() && pRegisterCombined != nullptr &&
      (pRegisterCombined->traced || findCtabMatrix(ctab, WorldSpaceCapture::worldToViewConstant()) == nullptr);
    std::optional<WorldSpaceFrameCamera> registerCamera;
    // The projection a combined-register draw is unprojected with, when it is not the frame camera's, as a weapon's.
    std::optional<Matrix4> registerOwnProjection;
    if (registerCombined) {
      const Matrix4 combined = loadConstantMatrix(constants, *pRegisterCombined);
      if (!shaderMatrixHasPerspective(combined)) {
        return false;
      }
      const uint64_t sourceParts[2] = { meshKey, pShader->GetBytecodeHash() };
      const XXH64_hash_t source = XXH3_64bits(sourceParts, sizeof(sourceParts));
      WorldSpaceFrameCamera candidate;
      const auto& rs = d3d9State().renderStates;
      const bool splits = splitShaderCamera(combined, candidate.worldToView, candidate.viewToProjection);
      const bool validCamera = splits && m_worldSpaceHasMainCamera &&
        similarShaderProjection(candidate.viewToProjection, m_worldSpaceMainCamera.viewToProjection);
      if (splits && !validCamera && m_worldSpaceHasMainCamera) {
        registerOwnProjection = candidate.viewToProjection;
      }
      // A named combined constant holds the camera. A traced one can hold an object's transform times the camera.
      if (validCamera && !pRegisterCombined->traced) {
        recordFrameCamera(candidate);
      }
      if (splits && m_worldSpaceHasMainCamera && !pRegisterCombined->traced) {
        recordCameraHandover(candidate, validCamera);
      }
      // Without a main camera yet, the votes of the frame choose one when it ends.
      if (splits && (validCamera || !m_worldSpaceHasMainCamera)) {
        const Matrix4 parts[2] = { candidate.worldToView, candidate.viewToProjection };
        const XXH64_hash_t key = XXH3_64bits(parts, sizeof(parts));
        if (rs[D3DRS_ZENABLE] && rs[D3DRS_ZWRITEENABLE] && !rs[D3DRS_ALPHABLENDENABLE]) {
          auto& vote = m_worldSpaceFrameCameras[key];
          candidate.draws = vote.draws + 1;
          vote = candidate;
        }
        const auto [entry, inserted] = m_worldSpaceCameraSources.emplace(source, key);
        if (!inserted && entry->second != key) {
          entry->second = 0;
        }
      }
      if (!m_worldSpaceHasMainCamera) {
        return false;
      }
      if (!m_worldSpaceFrameCamera.committed) {
        // Camera-relative draws need this frame's camera, also in a fast move and in any world unit.
        // It must lie within a centimetre or twice the last step, and within twice the last turn.
        float reach = 1.f;
        float minFacing = 0.99f;
        if (WorldSpaceCapture::relativeClipMatrices()) {
          reach = 0.01f * RtxOptions::getMeterToWorldUnitScale();
          if (m_worldSpaceHasPreviousMainCamera) {
            const Matrix4 last = inverseAffine(m_worldSpaceMainCamera.worldToView);
            const Matrix4 before = inverseAffine(m_worldSpacePreviousMainCamera.worldToView);
            const float lastTurn = std::clamp(dot(normalize(last[2].xyz()), normalize(before[2].xyz())), 0.f, 1.f);
            reach = std::max(reach, 2.f * length(last[3].xyz() - before[3].xyz()));
            minFacing = std::min(minFacing, 2.f * lastTurn * lastTurn - 1.f);
          }
        }
        const bool selected = m_worldSpaceFrameCamera.resolve(validCamera ? &candidate : nullptr, m_worldSpaceMainCamera,
                                                            m_worldSpaceMainCameraSources.count(source) != 0, reach, minFacing);
        if (selected) {
          m_autoCameraReference = combined;
          m_hasAutoCameraReference = true;
        } else if (!m_worldSpaceFrameCamera.current) {
          m_autoCameraReference = m_worldSpaceFrameCamera.camera.viewToProjection * m_worldSpaceFrameCamera.camera.worldToView;
        }
      }
      registerCamera = m_worldSpaceFrameCamera.resolved ? m_worldSpaceFrameCamera.camera : m_worldSpaceMainCamera;
    }

    // Camera constants are replaced with what is left of them after dividing out the main camera: identity for a draw
    // of the main camera, and the object's own transform for a draw whose camera constants hold it, such as an effect
    // drawn with an object-to-view matrix under the world-to-view name.
    const WorldSpaceFrameCamera* pMainCamera = m_worldSpaceFrameCamera.resolved ? &m_worldSpaceFrameCamera.camera
      : m_worldSpaceHasMainCamera ? &m_worldSpaceMainCamera : nullptr;
    // The camera an accepted traced slot splits into, which is this frame's value rather than the main camera's.
    std::optional<WorldSpaceFrameCamera> tracedSlotCamera;
    // A shader with the projection constant but neither the world-to-view nor the combined constant projects positions
    // that are already in view space: an object-to-view matrix, or bones the engine moved into view space, came first.
    // Identity for its projection would leave the replay in view space, which follows the camera, so the projection is
    // replaced with the main camera's view-to-world matrix instead and the replay writes world positions.
    // An affine camera constant, such as an object-to-view matrix or a second copy of the view, in a shader placed by the
    // combined constant is replaced with the frame camera's view-to-world times its value: the object-to-world matrix,
    // or identity for the view itself. In a shader without the combined constant it is left as the game sets it, and
    // the projection becomes view-to-world (below), which also covers a view constant that is not on the position's path.
    // Projections are told apart by value, since discovery can name the camera with the combined constant alone.
    std::optional<WorldSpaceFrameCamera> viewSpaceCamera;
    const bool shaderHasView = findCtabMatrix(ctab, WorldSpaceCapture::worldToViewConstant()) != nullptr;
    const auto isAffineCameraConstant = [&](const std::string& name) {
      const DxsoCtab::Constant* pConstant = findCtabMatrix(ctab, name);
      if (pConstant == nullptr || pConstant->traced || name == WorldSpaceCapture::worldToProjectionConstant()) {
        return false;
      }
      const Matrix4 value = loadConstantMatrix(constants, *pConstant);
      return !shaderMatrixHasPerspective(value) && isAffineTransform(value);
    };
    const bool hasAffineCameraConstant = registerCombined && !shaderHasView &&
      std::any_of(m_worldSpaceNames.camera.begin(), m_worldSpaceNames.camera.end(), isAffineCameraConstant);
    const bool projectionOnlyShader = !registerCombined && pMainCamera != nullptr && !shaderHasView &&
      findCtabMatrix(ctab, WorldSpaceCapture::worldToProjectionConstant()) == nullptr &&
      std::none_of(m_worldSpaceNames.objectToView.begin(), m_worldSpaceNames.objectToView.end(),
                   [&](const std::string& name) { return findCtabMatrix(ctab, name) != nullptr; });
    for (const std::string& name : m_worldSpaceNames.camera) {
      const DxsoCtab::Constant* pConstant = findCtabMatrix(ctab, name);
      if (pConstant == nullptr || (projectionOnlyShader && isAffineCameraConstant(name))) {
        continue;
      }
      if (registerCombined && name == WorldSpaceCapture::worldToProjectionConstant()) {
        const Matrix4 combined = loadConstantMatrix(constants, *pConstant);
        if (!shaderMatrixHasPerspective(combined)) {
          continue;
        }
        // A draw with a projection of its own, as a weapon drawn with another near plane, is unprojected with it.
        Matrix4 residual = registerOwnProjection.has_value()
          ? shaderObjectToWorld(combined, registerCamera->worldToView, *registerOwnProjection, nullptr)
          : shaderObjectToWorld(combined, registerCamera->worldToView, registerCamera->viewToProjection,
                                m_worldSpaceFrameCamera.current ? &m_autoCameraReference : nullptr);
        if (!isAffineTransform(residual)) {
          ++m_autoCameraRejected;
          m_worldSpaceDraw.patches.clear();
          return false;
        }
        m_worldSpaceDraw.placement = isIdentityTransform(residual) ? Matrix4() : snapTransform(residual);
        for (uint32_t row = 0; row < pConstant->registerCount; ++row) {
          m_worldSpaceDraw.patches.emplace_back(pConstant->registerIndex + row, constantRegister(*pConstant, residual, row));
        }
        ++m_autoCameraAccepted;
        continue;
      }
      // A register named by the trace holds the camera in most shaders that use it, but not in all, so it is replaced
      // only while its value is the camera.
      if (pConstant->traced && pConstant->registerCount == 4 && pMainCamera != nullptr) {
        const Matrix4 value = loadConstantMatrix(constants, *pConstant);
        Matrix4 splitView;
        Matrix4 splitProjection;
        const bool splits = splitShaderCamera(value, splitView, splitProjection);
        // A slot that holds only the projection splits into a view at the origin, which is no camera's position.
        const bool carriesView = splits && !isPerspectiveProjection(value);
        // Opaque depth-writing draws vote for the frame's camera with the camera they split, as combined-register draws
        // do, so a scene drawn only through traced slots outvotes a small camera such as a 3D logo's. An object's
        // transform times the camera splits into a camera of its own, which gathers only that object's draws.
        const auto& rs = d3d9State().renderStates;
        if (carriesView && rs[D3DRS_ZENABLE] && rs[D3DRS_ZWRITEENABLE] && !rs[D3DRS_ALPHABLENDENABLE]) {
          const Matrix4 parts[2] = { splitView, splitProjection };
          WorldSpaceFrameCamera& vote = m_worldSpaceFrameCameras[XXH3_64bits(parts, sizeof(parts))];
          vote.worldToView = splitView;
          vote.viewToProjection = splitProjection;
          ++vote.draws;
        }
        TracedSlotHistory& history = m_tracedSlotHistory[pShader->GetBytecodeHash() ^ (uint64_t(pConstant->registerIndex) << 56)];
        constexpr uint32_t kTrustedAccepts = 120;
        const bool trusted = history.accepted >= kTrustedAccepts && history.rejected == 0;
        const bool isCamera = trusted || (m_hasAutoCameraReference && isNearMatrix(value, m_autoCameraReference)) ||
                              isNearMatrix(value, pMainCamera->viewToProjection * pMainCamera->worldToView) ||
                              isNearMatrix(value, pMainCamera->worldToView) || isNearMatrix(value, pMainCamera->viewToProjection) ||
                              (splits && shaderCamerasNear(splitView, pMainCamera->worldToView, 1.f, 0.99f)) ||
                              (carriesView && isMainCameraInMotion(splitView)) ||
                              (!splits && isRigidTransform(value) && isMainCameraInMotion(value));
        // A rejection counts only while the camera stands still, when a value that is not the camera holds something else,
        // such as an object's transform. In motion it can be the camera having moved further than the test allows.
        const bool cameraStill = !m_worldSpaceHasPreviousMainCamera ||
          shaderCamerasNear(m_worldSpaceMainCamera.worldToView, m_worldSpacePreviousMainCamera.worldToView, 0.01f, 0.9999f);
        if (!trusted && isCamera) {
          ++history.accepted;
        } else if (!trusted && cameraStill) {
          ++history.rejected;
        }
        if (!isCamera) {
          ++m_autoCameraRejected;
          continue;
        }
        ++m_autoCameraAccepted;

        // The main camera is chosen when the previous frame ends, so in motion it is a frame behind. This draw's camera
        // places the draw and, near the main camera, becomes the current frame camera that later draws divide by.
        if (carriesView) {
          WorldSpaceFrameCamera drawCamera;
          drawCamera.worldToView = splitView;
          drawCamera.viewToProjection = splitProjection;
          tracedSlotCamera = drawCamera;
          recordFrameCamera(drawCamera);
          if (WorldSpaceCapture::autoDetect() && !m_worldSpaceFrameCamera.committed && m_worldSpaceHasMainCamera &&
              isMainCameraInMotion(splitView) &&
              similarShaderProjection(splitProjection, m_worldSpaceMainCamera.viewToProjection)) {
            m_worldSpaceFrameCamera.camera = drawCamera;
            m_worldSpaceFrameCamera.resolved = true;
            m_worldSpaceFrameCamera.current = true;
            // A current frame camera makes combined-register draws divide by the reference, so it takes this value,
            // the camera as the game sends it.
            m_autoCameraReference = value;
            m_hasAutoCameraReference = true;
          }
        }
      }
      if (WorldSpaceCapture::autoDetect() && name == WorldSpaceCapture::worldToProjectionConstant() &&
          !shaderCameraCombinedCandidate(loadConstantMatrix(constants, *pConstant))) {
        continue;
      }
      Matrix4 residual;
      const bool isView = name == WorldSpaceCapture::worldToViewConstant();
      const Matrix4 value = loadConstantMatrix(constants, *pConstant);
      const bool isProjection = name == WorldSpaceCapture::viewToProjectionConstant() || isPerspectiveProjection(value);
      if (isProjection && projectionOnlyShader && pConstant->registerCount == 4 && isPerspectiveProjection(value)) {
        residual = inverseAffine(pMainCamera->worldToView);
        viewSpaceCamera = *pMainCamera;
      } else if (pMainCamera != nullptr && hasAffineCameraConstant && isAffineCameraConstant(name)) {
        residual = inverseAffine(pMainCamera->worldToView) * value;
        viewSpaceCamera = *pMainCamera;
        if (!registerCombined) {
          m_worldSpaceDraw.placement = isIdentityTransform(residual) ? Matrix4() : snapTransform(residual);
        }
      }
      if (WorldSpaceCapture::cameraResiduals() && pMainCamera != nullptr && !isProjection && pConstant->registerCount == 4 &&
          pConstant->registerIndex + pConstant->registerCount <= caps::MaxFloatConstantsVS) {
        const Matrix4 reference = isView ? pMainCamera->worldToView : pMainCamera->viewToProjection * pMainCamera->worldToView;
        const Matrix4 candidate = inverse(reference) * loadConstantMatrix(constants, *pConstant);
        if (isAffineTransform(candidate)) {
          residual = candidate;
          m_worldSpaceDraw.placement = isIdentityTransform(candidate) ? Matrix4() : snapTransform(candidate);
        }
      }
      for (uint32_t row = 0; row < pConstant->registerCount; ++row) {
        m_worldSpaceDraw.patches.emplace_back(pConstant->registerIndex + row, constantRegister(*pConstant, residual, row));
      }
    }

    // An object-to-view constant becomes object-to-world by dividing out the draw's own world-to-view constant,
    // or the main camera's when the shader has none.
    const DxsoCtab::Constant* pDrawView = findCtabMatrix(ctab, WorldSpaceCapture::worldToViewConstant());
    for (const std::string& name : m_worldSpaceNames.objectToView) {
      const DxsoCtab::Constant* pConstant = findCtabMatrix(ctab, name);
      if (pConstant == nullptr || pConstant->registerCount != 4 ||
          pConstant->registerIndex + pConstant->registerCount > caps::MaxFloatConstantsVS) {
        continue;
      }
      if (pDrawView == nullptr && pMainCamera == nullptr) {
        ++m_autoCameraRejected;
        continue;
      }
      const Matrix4 worldToView = pDrawView != nullptr ? loadConstantMatrix(constants, *pDrawView) : pMainCamera->worldToView;
      const Matrix4 objectToWorld = inverse(worldToView) * loadConstantMatrix(constants, *pConstant);
      if (!isAffineTransform(objectToWorld)) {
        ++m_autoCameraRejected;
        continue;
      }
      m_worldSpaceDraw.placement = isIdentityTransform(objectToWorld) ? Matrix4() : snapTransform(objectToWorld);
      for (uint32_t row = 0; row < pConstant->registerCount; ++row) {
        m_worldSpaceDraw.patches.emplace_back(pConstant->registerIndex + row, constantRegister(*pConstant, objectToWorld, row));
      }
    }

    // A source with fewer registers than its target lacks rows the shader never reads, such as the translation of a
    // matrix the shader uses for normals only. Those rows are taken from identity, which places the geometry correctly
    // only when the missing rows are identity in the game, as for geometry stored in world space. A shared camera
    // constant target is left to the shared camera constants instead, which recover the whole matrix.
    const char* pSubstituteNote = nullptr;
    std::optional<WorldSpaceFrameCamera> substituteCamera;
    for (const auto& [targetName, sourceName] : m_worldSpaceNames.substitutes) {
      const DxsoCtab::Constant* pTarget = findCtabConstant(ctab, targetName);
      if (pTarget == nullptr) {
        continue;
      }
      const DxsoCtab::Constant* pSource = findCtabConstant(ctab, sourceName);
      if (pSource == nullptr) {
        pSubstituteNote = "substitute source missing";
        continue;
      }
      const bool sharedTarget = std::find(m_worldSpaceNames.sharedCamera.begin(), m_worldSpaceNames.sharedCamera.end(), targetName) !=
        m_worldSpaceNames.sharedCamera.end();

      // A three-register object-to-world source read with dot products is a whole affine transform, with its translation
      // in the fourth component of each row. Dividing it out of a shared camera target gives this draw's own camera,
      // so the draw does not depend on the camera an earlier draw of the frame set.
      if (sharedTarget && pSource->registerCount == 3 && pSource->transposed && pTarget->registerCount == 4 &&
          sourceName == WorldSpaceCapture::objectToWorldConstant() && pMainCamera != nullptr &&
          pTarget->registerIndex + pTarget->registerCount <= caps::MaxFloatConstantsVS) {
        const Matrix4 objectToWorld = loadConstantMatrix(constants, *pSource);
        Matrix4 view;
        Matrix4 projection;
        const bool splits = isAffineTransform(objectToWorld) && std::abs(determinant(objectToWorld)) > 1e-12 &&
          splitShaderCamera(loadConstantMatrix(constants, *pTarget) * inverseAffine(objectToWorld), view, projection);
        const bool mainProjection = splits && similarShaderProjection(projection, pMainCamera->viewToProjection);
        const WorldSpaceFrameCamera camera { view, projection };
        if (mainProjection) {
          recordFrameCamera(camera);
        }
        if (splits) {
          recordCameraHandover(camera, mainProjection);
        }
        // Only a second view in the scene makes a camera that moved further than its last step doubtful.
        if (mainProjection && (isMainCameraInMotion(view) || m_cameraHandover.onlyView(camera))) {
          substituteCamera = camera;
          m_worldSpaceDraw.placement = isIdentityTransform(objectToWorld) ? Matrix4() : snapTransform(objectToWorld);
          for (uint32_t row = 0; row < pTarget->registerCount; ++row) {
            m_worldSpaceDraw.patches.emplace_back(pTarget->registerIndex + row, constantRegister(*pTarget, objectToWorld, row));
          }
          pSubstituteNote = "substitute source completed to an affine transform, camera divided out of the target";
          continue;
        }
      }
      if (pSource->registerCount < pTarget->registerCount) {
        if (sharedTarget) {
          pSubstituteNote = "substitute source shorter, matrix taken from the shared camera constants";
          continue;
        }
        pSubstituteNote = "substitute source shorter, missing rows taken from identity";
      }
      if (sharedTarget) {
        m_worldSpaceDraw.placement = loadConstantMatrix(constants, *pSource);
      }
      for (uint32_t row = 0; row < pTarget->registerCount; ++row) {
        const uint32_t sourceReg = pSource->registerIndex + row;
        const bool fromSource = row < pSource->registerCount && sourceReg < caps::MaxFloatConstantsVS;
        m_worldSpaceDraw.patches.emplace_back(pTarget->registerIndex + row, fromSource ? constants.fConsts[sourceReg] : identityRow(row));
      }
    }

    std::optional<WorldSpaceFrameCamera> sharedCamera = substituteCamera.has_value() ? substituteCamera : registerCamera;
    std::optional<Matrix4> measuredPlacement;
    bool dividedByFrameCamera = false;

    // The draw's own camera is this frame's camera, so later draws that divide the frame camera out need not wait.
    if (substituteCamera.has_value() && m_worldSpaceHasMainCamera && !m_worldSpaceFrameCamera.committed &&
        !m_worldSpaceFrameCamera.current) {
      m_worldSpaceFrameCamera.camera = *substituteCamera;
      m_worldSpaceFrameCamera.resolved = true;
      m_worldSpaceFrameCamera.current = true;
    }
    // Geometry stored in world space is drawn with a combined matrix that holds only the camera, so most draws share
    // one value in a frame. An object with a world matrix of its own has the camera matrix multiplied into its own,
    // and dividing the camera out recovers its object-to-world matrix.
    for (const std::string& name : m_worldSpaceNames.sharedCamera) {
      const DxsoCtab::Constant* pConstant = findCtabMatrix(ctab, name);
      if (pConstant == nullptr || pConstant->registerIndex + pConstant->registerCount > caps::MaxFloatConstantsVS) {
        continue;
      }
      const bool replaced = std::any_of(m_worldSpaceDraw.patches.begin(), m_worldSpaceDraw.patches.end(),
                                        [&](const auto& patch) { return patch.first == pConstant->registerIndex; });
      if (replaced || pConstant->registerCount < 4) {
        continue;
      }
      // Screen-space passes share a matrix too, without perspective: their output w does not depend on the position.
      const Matrix4 objectToProjection = loadConstantMatrix(constants, *pConstant);
      if (!shaderMatrixHasPerspective(objectToProjection)) {
        ++m_worldSpaceSharedRejected;
        continue;
      }
      // The camera constants of the main camera give the camera exactly, while this constant can also hold the
      // transform of geometry stored in a frame of its own, such as a ship turned around in the level.
      const WorldSpaceFrameCamera* pReference = m_worldSpaceFrameCamera.resolved ? &m_worldSpaceFrameCamera.camera
        : m_worldSpaceHasMainCamera ? &m_worldSpaceMainCamera : nullptr;
      if (pReference == nullptr) {
        ++m_worldSpaceSharedRejected;
        continue;
      }
      const uint64_t projectionSource[2] = { meshKey, pShader->GetBytecodeHash() };
      const uint64_t sourceKey = XXH3_64bits(projectionSource, sizeof(projectionSource));
      Matrix4 drawProjection = pReference->viewToProjection;
      if (WorldSpaceCapture::autoDetect()) {
        const auto& rs = d3d9State().renderStates;
        m_sceneProjection.observeProjection(drawProjection);
        if (rs[D3DRS_ZENABLE] && rs[D3DRS_ZWRITEENABLE] && !rs[D3DRS_ALPHABLENDENABLE]) {
          m_sceneProjection.observe(sourceKey, objectToProjection);
        }
        drawProjection = m_sceneProjection.projectionFor(sourceKey, objectToProjection, drawProjection);
      }
      Matrix4 objectToWorld = shaderObjectToWorld(objectToProjection, pReference->worldToView, drawProjection);
      if (!isAffineTransform(objectToWorld)) {
        ++m_worldSpaceSharedRejected;
        continue;
      }
      measuredPlacement = objectToWorld;
      dividedByFrameCamera = true;
      const bool identityPlacement = isIdentityTransform(objectToWorld);
      m_worldSpaceSharedAccepted += identityPlacement;
      m_worldSpaceSharedObjects += !identityPlacement;

      // Placement is a matching key. The replay retains the unrounded transform.
      m_worldSpaceDraw.placement = identityPlacement ? Matrix4() : snapTransform(objectToWorld);
      sharedCamera = *pReference;
      sharedCamera->viewToProjection = drawProjection;
      for (uint32_t row = 0; row < pConstant->registerCount; ++row) {
        m_worldSpaceDraw.patches.emplace_back(pConstant->registerIndex + row, constantRegister(*pConstant, objectToWorld, row));
      }
    }

    const DxsoCtab::Constant* pWorldToView = findCtabMatrix(ctab, WorldSpaceCapture::worldToViewConstant());
    const DxsoCtab::Constant* pViewToProjection = findCtabMatrix(ctab, WorldSpaceCapture::viewToProjectionConstant());
    const DxsoCtab::Constant* pWorldToProjection = findCtabMatrix(ctab, WorldSpaceCapture::worldToProjectionConstant());
    // Without a world-to-view constant, a combined world-to-projection constant is split into its two parts.
    Matrix4 splitView;
    Matrix4 splitProjection;
    const bool splitCamera = !registerCombined && pWorldToView == nullptr && pWorldToProjection != nullptr &&
      (!WorldSpaceCapture::autoDetect() || shaderCameraCombinedCandidate(loadConstantMatrix(constants, *pWorldToProjection))) &&
      splitShaderCamera(loadConstantMatrix(constants, *pWorldToProjection), splitView, splitProjection);
    const bool hasNamedCamera = !registerCombined && (splitCamera ||
      (pWorldToView != nullptr && (pViewToProjection != nullptr || pWorldToProjection != nullptr)));
    const bool unproject = m_worldSpaceHasMainCamera &&
      std::any_of(m_worldSpaceNames.unproject.begin(), m_worldSpaceNames.unproject.end(),
                  [&](const std::string& name) { return findCtabConstant(ctab, name) != nullptr; });
    const bool firstDraw = m_worldSpaceLoggedShaders.size() < 512 && m_worldSpaceLoggedShaders.insert(pShader->GetBytecodeHash()).second;
    std::optional<WorldSpaceFrameCamera> relativeCamera;
    std::string relativeNote;
    if (WorldSpaceCapture::relativeClipMatrices() && m_worldSpaceDraw.patches.empty() && !unproject && !registerCombined &&
        !hasNamedCamera && !sharedCamera.has_value() && !tracedSlotCamera.has_value() && !viewSpaceCamera.has_value()) {
      relativeCamera = resolveRelativeClip(ctab, pMainCamera, firstDraw ? &relativeNote : nullptr);
    }
    // A draw whose camera constants all became identity writes world positions and is drawn with the frame camera, not
    // with the camera of whichever draw came before it.
    const bool frameCameraOnly = !hasNamedCamera && !sharedCamera.has_value() && !tracedSlotCamera.has_value() &&
      !viewSpaceCamera.has_value() && !m_worldSpaceDraw.patches.empty() && pMainCamera != nullptr;
    const bool hasCamera = hasNamedCamera || sharedCamera.has_value() || tracedSlotCamera.has_value() || viewSpaceCamera.has_value() ||
      relativeCamera.has_value() || frameCameraOnly;
    if (hasCamera) {
      if (!hasNamedCamera) {
        const WorldSpaceFrameCamera& drawCamera = tracedSlotCamera.has_value() ? *tracedSlotCamera
          : viewSpaceCamera.has_value() ? *viewSpaceCamera
          : relativeCamera.has_value() ? *relativeCamera
          : sharedCamera.has_value() ? *sharedCamera
          : *pMainCamera;
        m_worldSpaceWorldToView = drawCamera.worldToView;
        m_worldSpaceViewToProjection = drawCamera.viewToProjection;
      } else if (splitCamera) {
        m_worldSpaceWorldToView = splitView;
        m_worldSpaceViewToProjection = splitProjection;
      } else {
        m_worldSpaceWorldToView = loadConstantMatrix(constants, *pWorldToView);
        m_worldSpaceViewToProjection = pViewToProjection != nullptr
          ? loadConstantMatrix(constants, *pViewToProjection)
          : loadConstantMatrix(constants, *pWorldToProjection) * inverse(m_worldSpaceWorldToView);
      }
      m_worldSpaceHasCamera = true;

      if (hasNamedCamera) {
        const Matrix4 cameraParts[2] = { m_worldSpaceWorldToView, m_worldSpaceViewToProjection };
        WorldSpaceFrameCamera& frameCamera = m_worldSpaceFrameCameras[XXH3_64bits(cameraParts, sizeof(cameraParts))];
        frameCamera.worldToView = m_worldSpaceWorldToView;
        frameCamera.viewToProjection = m_worldSpaceViewToProjection;
        ++frameCamera.draws;
        recordFrameCamera(frameCamera);

        // The current scene camera must match both the view and projection, so a weapon camera at the same position
        // cannot replace it. Shared-matrix draws use this same camera when removing their projection.
        if (m_worldSpaceHasMainCamera && !m_worldSpaceFrameCamera.committed &&
            isMainCameraInMotion(m_worldSpaceWorldToView) &&
            similarShaderProjection(m_worldSpaceViewToProjection, m_worldSpaceMainCamera.viewToProjection)) {
          m_worldSpaceFrameCamera.camera = frameCamera;
          m_worldSpaceFrameCamera.resolved = true;
          m_worldSpaceFrameCamera.current = true;
        }
      }
    }

    if (firstDraw) {
      const char* pCameraDescription = "none";
      if (hasNamedCamera) {
        pCameraDescription = pViewToProjection != nullptr ? "view+projection" : "view+combined";
      } else if (viewSpaceCamera.has_value()) {
        pCameraDescription = "projection of view-space positions (replaced with the main camera's view-to-world)";
      } else if (relativeCamera.has_value()) {
        pCameraDescription = "divided out of a camera-relative clip matrix";
      } else if (substituteCamera.has_value()) {
        pCameraDescription = "the draw's own, divided out of the shared camera constant";
      } else if (sharedCamera.has_value()) {
        pCameraDescription = "shared";
      }
      // The matrices of the constant table, so a log shows what a shader offers when no camera constant matches.
      std::string matrices;
      for (const DxsoCtab::Constant& constant : ctab) {
        if (constant.isMatrix()) {
          matrices += str::format(matrices.empty() ? "" : ", ", constant.name, " c", constant.registerIndex, "x",
                                  constant.registerCount, constant.traced ? " traced" : "");
        }
      }
      Logger::info(str::format("[WorldSpaceCapture] vertex shader ", std::hex, pShader->GetBytecodeHash(), std::dec,
                               ": ", ctab.size(), " named constants (matrices: ", matrices.empty() ? std::string("none") : matrices,
                               "), ", m_worldSpaceDraw.patches.size(), " registers replaced, camera ",
                               pCameraDescription,
                               m_worldSpaceDraw.patches.empty() ? std::string(" -> not ray traced (no named camera constant)")
                                 : std::string(" -> world space"),
                               pSubstituteNote != nullptr ? str::format(" (", pSubstituteNote, ")") : std::string(),
                               !relativeNote.empty() ? str::format(" (", relativeNote, ")") : std::string()));
    }

    // An effect shader that uses the camera for more than placing its vertices is drawn as the game draws it, and its
    // captured clip positions are turned back into world space with the main camera.
    if (unproject) {
      m_worldSpaceDraw.patches.clear();
      m_worldSpaceDraw.placement = Matrix4();
    }

    WorldSpaceShaderDraws& shaderDraws = m_worldSpaceShaderDraws[pShader->GetBytecodeHash()];
    ++shaderDraws.draws;
    if (m_worldSpaceDraw.patches.empty() ? !unproject : !hasCamera) {
      m_worldSpaceDraw.patches.clear();
      return false;
    }
    ++shaderDraws.captured;

    for (const std::string& name : m_worldSpaceNames.ignored) {
      if (const DxsoCtab::Constant* pConstant = findCtabConstant(ctab, name)) {
        for (uint32_t row = 0; row < pConstant->registerCount; ++row) {
          m_worldSpaceDraw.unhashed.push_back(pConstant->registerIndex + row);
        }
      }
    }

    // A float constant gated by a bool the draw leaves off is not read by the shader.
    for (const auto& [floatName, boolName] : m_worldSpaceNames.boolGated) {
      const DxsoCtab::Constant* pFloat = findCtabConstant(ctab, floatName);
      if (pFloat == nullptr) {
        continue;
      }
      constexpr uint32_t kBoolRegisterSet = 0;
      bool enabled = true;
      for (const DxsoCtab::Constant& constant : ctab) {
        if (constant.registerSet == kBoolRegisterSet && constant.name == boolName) {
          const uint32_t index = constant.registerIndex;
          enabled = index < caps::MaxOtherConstantsSoftware && ((constants.bConsts[index / 32] >> (index % 32)) & 1u) != 0;
          break;
        }
      }
      if (!enabled) {
        for (uint32_t row = 0; row < pFloat->registerCount; ++row) {
          m_worldSpaceDraw.unhashed.push_back(pFloat->registerIndex + row);
        }
      }
    }

    // Registers the shader does not declare keep the values of other draws.
    auto declared = m_declaredRegisters.find(pShader->GetBytecodeHash());
    if (declared == m_declaredRegisters.end()) {
      std::vector<bool> mask;
      constexpr uint32_t kFloatRegisterSet = 2;
      for (const DxsoCtab::Constant& constant : ctab) {
        // A traced matrix is not a declaration: a shader whose table was stripped declares nothing, so every register
        // it may read, such as its bones, is hashed.
        if (constant.registerSet != kFloatRegisterSet || constant.traced) {
          continue;
        }
        if (mask.empty()) {
          mask.assign(caps::MaxFloatConstantsVS, false);
        }
        for (uint32_t row = 0; row < constant.registerCount && constant.registerIndex + row < caps::MaxFloatConstantsVS; ++row) {
          mask[constant.registerIndex + row] = true;
        }
      }
      declared = m_declaredRegisters.emplace(pShader->GetBytecodeHash(), std::move(mask)).first;
    }
    if (!declared->second.empty()) {
      for (uint32_t reg = 0; reg < caps::MaxFloatConstantsVS; ++reg) {
        if (!declared->second[reg]) {
          m_worldSpaceDraw.unhashed.push_back(reg);
        }
      }
    }

    // The compiler can put a shader's own literals into rows of a constant-table matrix the shader never reads, such
    // as the third row of a projection whose depth it does not use. Patching those rows would overwrite the literals.
    const DxsoDefinedConstants& literals = pShader->GetConstants();
    if (!literals.empty()) {
      auto& patches = m_worldSpaceDraw.patches;
      patches.erase(std::remove_if(patches.begin(), patches.end(), [&](const auto& patch) {
        return std::any_of(literals.begin(), literals.end(), [&](const DxsoDefinedConstant& literal) { return literal.uboIdx == patch.first; });
      }), patches.end());
    }

    const bool useMainCamera = (WorldSpaceCapture::singleCamera() || unproject) && m_worldSpaceHasMainCamera;
    const WorldSpaceFrameCamera& mainCamera = m_worldSpaceFrameCamera.resolved ? m_worldSpaceFrameCamera.camera : m_worldSpaceMainCamera;
    transformData.objectToWorld = Matrix4();
    transformData.worldToView = useMainCamera ? mainCamera.worldToView : m_worldSpaceWorldToView;
    transformData.viewToProjection = useMainCamera ? mainCamera.viewToProjection : m_worldSpaceViewToProjection;
    m_worldSpaceDraw.active = true;
    m_worldSpaceDraw.texcoordSelector = findTexcoordSelector();
    if (WorldSpaceCapture::autoDetect()) {
      if (const Matrix4* projection = m_sceneProjection.sceneProjection()) {
        m_activeDrawCallState.shaderMainFov = 2.f * std::atan(1.f / std::abs((*projection)[1].y));
      }
    }
    const auto& rs = d3d9State().renderStates;
    if (WorldSpaceCapture::autoDetect() && WorldSpaceCapture::logChangingConstants() && measuredPlacement.has_value() &&
        meshKey != 0 && rs[D3DRS_ZENABLE] && rs[D3DRS_ZWRITEENABLE] && !rs[D3DRS_ALPHABLENDENABLE]) {
      const uint64_t source[2] = { meshKey, pShader->GetBytecodeHash() };
      m_sceneMotion.observe(XXH3_64bits(source, sizeof(source)), *measuredPlacement);
    }
    // A view-space draw, or a draw whose placement divided out the frame camera, waits for this frame's camera while the
    // camera moves. Placed with the previous frame's camera, it would lag behind the rest of the scene and change its
    // identity in every frame. A still camera needs no correction, so those draws keep their identity across frames.
    const bool placedByFrameCamera = viewSpaceCamera.has_value() || dividedByFrameCamera ||
      (relativeCamera.has_value() && !m_worldSpaceDraw.ownCamera) || (unproject && WorldSpaceCapture::relativeClipMatrices());
    const bool needsCurrentCamera = registerCombined || m_worldSpaceDraw.cameraUnconfirmed ||
      (placedByFrameCamera && mainCameraMoved());
    m_worldSpaceDraw.deferSubmission = needsCurrentCamera && !m_worldSpaceFrameCamera.current;
    m_worldSpaceDraw.reference.worldToView = transformData.worldToView;
    m_worldSpaceDraw.reference.viewToProjection = transformData.viewToProjection;
    // The camera position of a draw that waits is the last frame's, so its registers would give wrong world values.
    if (m_worldSpaceDraw.eyeRelative && !m_worldSpaceDraw.deferSubmission) {
      stabilizeEyeRegisters(meshKey);
    }
    return true;
  }

  void D3D9Rtx::stabilizeEyeRegisters(XXH64_hash_t meshKey) {
    // Only registers that count in the hashes are followed. Others can hold values that another draw left there.
    DxsoConstantMask mask;
    if (keptConstants(mask) == nullptr) {
      mask.fill(~uint64_t(0));
    }
    const auto leaveOut = [&mask](uint32_t reg) {
      if (reg < caps::MaxFloatConstantsVS) {
        mask[reg / 64] &= ~(uint64_t(1) << (reg % 64));
      }
    };
    for (const auto& [reg, value] : m_worldSpaceDraw.patches) {
      leaveOut(reg);
    }
    for (const uint32_t reg : m_worldSpaceDraw.unhashed) {
      leaveOut(reg);
    }

    const XXH64_hash_t shader = d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash();
    const uint64_t source[2] = { meshKey, shader };
    const uint32_t count = std::min<uint32_t>(m_parent->m_consts[DxsoProgramTypes::VertexShader].meta.maxConstIndexF, caps::MaxFloatConstantsVS);
    m_worldSpaceDraw.stableRegisters = m_eyeRegisters.stabilize(shader, XXH3_64bits(source, sizeof(source)), m_worldSpaceDraw.eye,
                                                                &d3d9State().vsConsts.fConsts[0], count, mask.data());

    DxsoConstantMask position;
    m_worldSpaceDraw.placedByConstants = positionConstants(position) &&
      std::any_of(m_worldSpaceDraw.stableRegisters.begin(), m_worldSpaceDraw.stableRegisters.end(),
                  [&](const auto& stable) { return ((position[stable.first / 64] >> (stable.first % 64)) & 1u) != 0; });
  }

  std::optional<D3D9Rtx::WorldSpaceFrameCamera> D3D9Rtx::resolveRelativeClip(const std::vector<DxsoCtab::Constant>& ctab,
                                                                            const WorldSpaceFrameCamera* pMainCamera,
                                                                            std::string* pNote) {
    const auto keepRaster = [&](const char* pReason) {
      ++m_relativeClipCounts.raster;
      if (pNote != nullptr) {
        *pNote = pReason;
      }
      return std::nullopt;
    };
    if (pMainCamera == nullptr) {
      return keepRaster("no main camera yet to test its matrices against");
    }
    // Only the scene's own viewport is drawn with the main camera.
    const D3DVIEWPORT9& viewport = d3d9State().viewport;
    const auto& pTarget = d3d9State().renderTargets[kRenderTargetIndex];
    if (pTarget == nullptr || uint64_t(viewport.Width) * 4 < uint64_t(pTarget->GetSurfaceExtent().width) * 3 ||
        uint64_t(viewport.Height) * 4 < uint64_t(pTarget->GetSurfaceExtent().height) * 3) {
      return keepRaster("viewport smaller than the scene's");
    }

    const XXH64_hash_t shader = d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash();
    const D3D9ShaderConstantsVSSoftware& constants = d3d9State().vsConsts;
    DxsoConstantMask position;
    positionConstants(position);
    struct Fit {
      const DxsoCtab::Constant* pMatrix = nullptr;
      Matrix4 objectToWorld;
      WorldSpaceFrameCamera camera;
      // The register that holds the camera position, or -1.
      int32_t eyeRegister = -1;
      uint32_t count = 0;
    };
    Fit own;
    Fit exact;
    Fit general;
    const auto learned = m_relativeEyeRegisters.find(shader);
    const bool eyeKnown = learned != m_relativeEyeRegisters.end();
    const int32_t learnedRegister = eyeKnown ? int32_t(learned->second) : -1;
    const Vector3 mainForward = normalize(inverseAffine(pMainCamera->worldToView)[2].xyz());
    for (const DxsoCtab::Constant& constant : ctab) {
      constexpr uint32_t kFloatRegisterSet = 2;
      if (!constant.isMatrix() || constant.registerSet != kFloatRegisterSet || constant.registerCount != 4 ||
          constant.registerIndex + constant.registerCount > caps::MaxFloatConstantsVS) {
        continue;
      }
      bool reachesPosition = false;
      DxsoConstantMask others;
      others.fill(~uint64_t(0));
      for (uint32_t reg = constant.registerIndex; reg < constant.registerIndex + constant.registerCount; ++reg) {
        const uint64_t bit = uint64_t(1) << (reg % 64);
        reachesPosition = reachesPosition || (position[reg / 64] & bit) != 0;
        others[reg / 64] &= ~bit;
      }
      if (!reachesPosition) {
        continue;
      }
      const Matrix4 clip = loadConstantMatrix(constants, constant);

      // The draw's own camera needs no other draw's, so it is right before the frame camera is known.
      DxsoConstantMask positionOthers = others;
      for (size_t i = 0; i < position.size(); ++i) {
        positionOthers[i] &= position[i];
      }
      WorldSpaceFrameCamera camera;
      const int32_t ownRegister = m_frameCameras.confirmEye(clip, shader, &constants.fConsts[0], caps::MaxFloatConstantsVS,
                                                            positionOthers.data(), learnedRegister, camera);
      // A light's matrix or another view's looks another way or has another projection.
      if (ownRegister >= 0 && similarShaderProjection(camera.viewToProjection, pMainCamera->viewToProjection) &&
          dot(normalize(inverseAffine(camera.worldToView)[2].xyz()), mainForward) > 0.5f) {
        own = { &constant, Matrix4(constants.fConsts[ownRegister].xyz()), camera, ownRegister, own.count + 1 };
      }

      const ShaderRelativeClip solved = solveShaderRelativeClip(clip, pMainCamera->worldToView, pMainCamera->viewToProjection);
      if (solved.exact) {
        // The register holds the exact position the game subtracted. The one read back from the matrix is rounded.
        const Vector3 eye = solved.objectToWorld[3].xyz();
        const int32_t eyeRegister = findShaderEyeRegister(&constants.fConsts[0], caps::MaxFloatConstantsVS, others.data(), eye, false);
        exact = { &constant, Matrix4(eyeRegister >= 0 ? constants.fConsts[eyeRegister].xyz() : eye), *pMainCamera, eyeRegister,
                  exact.count + 1 };
      } else if (solved.accepted) {
        general = { &constant, solved.objectToWorld, *pMainCamera, -1, general.count + 1 };
      }
    }
    // A relative read c[a0 + n] makes every matrix above n look as if it reached the position, and a projection alone
    // passes the general test, so the stricter fits come first.
    const Fit& fit = own.count == 1 ? own : exact.count != 0 ? exact : general;
    if (fit.count != 1) {
      return keepRaster(fit.count == 0 ? "no matrix is the main camera times a placement" : "several matrices fit the main camera");
    }

    m_worldSpaceDraw.eyeRelative = &fit != &general;
    m_worldSpaceDraw.eye = fit.objectToWorld[3].xyz();
    m_worldSpaceDraw.ownCamera = &fit == &own;
    m_worldSpaceDraw.cameraUnconfirmed = m_worldSpaceDraw.eyeRelative && fit.eyeRegister < 0 && eyeKnown;
    constexpr size_t kMaxEyeRegisterShaders = 4096;
    if (fit.eyeRegister >= 0 && (eyeKnown || m_relativeEyeRegisters.size() < kMaxEyeRegisterShaders)) {
      m_relativeEyeRegisters[shader] = uint32_t(fit.eyeRegister);
    }
    if (m_worldSpaceDraw.ownCamera) {
      recordFrameCamera(fit.camera);
      if (mainCameraMoved() && m_worldSpaceHasMainCamera && !m_worldSpaceFrameCamera.committed && !m_worldSpaceFrameCamera.current) {
        m_worldSpaceFrameCamera.camera = fit.camera;
        m_worldSpaceFrameCamera.resolved = true;
        m_worldSpaceFrameCamera.current = true;
      }
    }

    m_worldSpaceDraw.placement = m_worldSpaceDraw.eyeRelative || isIdentityTransform(fit.objectToWorld) ? Matrix4()
      : snapTransform(fit.objectToWorld);
    for (uint32_t row = 0; row < fit.pMatrix->registerCount; ++row) {
      m_worldSpaceDraw.patches.emplace_back(fit.pMatrix->registerIndex + row, constantRegister(*fit.pMatrix, fit.objectToWorld, row));
    }

    const auto& rs = d3d9State().renderStates;
    const auto src = rs[D3DRS_SRCBLEND];
    const auto dst = rs[D3DRS_DESTBLEND];
    m_worldSpaceDraw.relativeMultiply = rs[D3DRS_ALPHABLENDENABLE] && !rs[D3DRS_ZWRITEENABLE] && rs[D3DRS_BLENDOP] == D3DBLENDOP_ADD &&
      ((src == D3DBLEND_DESTCOLOR && (dst == D3DBLEND_ZERO || dst == D3DBLEND_SRCCOLOR)) || (src == D3DBLEND_ZERO && dst == D3DBLEND_SRCCOLOR));

    ++(m_worldSpaceDraw.ownCamera ? m_relativeClipCounts.ownCamera
       : m_worldSpaceDraw.eyeRelative ? m_relativeClipCounts.exact : m_relativeClipCounts.general);
    if (pNote != nullptr) {
      *pNote = str::format(fit.pMatrix->name, " c", fit.pMatrix->registerIndex,
                           m_worldSpaceDraw.eyeRelative ? " takes positions relative to the camera" : " is the main camera times a placement",
                           fit.eyeRegister >= 0 ? str::format(", camera position in c", fit.eyeRegister) : std::string(),
                           m_worldSpaceDraw.relativeMultiply ? ", left out as a multiplying blend" : "");
    }
    return fit.camera;
  }

  void D3D9Rtx::recordFrameCamera(const WorldSpaceFrameCamera& camera) {
    if (WorldSpaceCapture::relativeClipMatrices()) {
      m_frameCameras.record(camera, d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash());
    }
  }

  void D3D9Rtx::logRelativeClips() {
    if (!WorldSpaceCapture::relativeClipMatrices() || !WorldSpaceCapture::logChangingConstants()) {
      m_relativeClipCounts = RelativeClipCounts();
      return;
    }
    if (++m_relativeClipCounts.frames < 300) {
      return;
    }
    const RelativeClipCounts& counts = m_relativeClipCounts;
    Logger::info(str::format("[WorldSpaceCapture] camera-relative draws, last 300 frames: placed with their own camera ", counts.ownCamera,
                             ", with the frame camera ", counts.exact, ", by an object transform ", counts.general,
                             ", multiplying blends left out ", counts.multiply, ", no camera fits (raster) ", counts.raster,
                             " | frames whose main camera came from the objects ", counts.objectVotes, ", from nothing ", counts.noVotes));
    m_relativeClipCounts = RelativeClipCounts();
  }

  void D3D9Rtx::recordCameraHandover(const WorldSpaceFrameCamera& camera, bool mainProjection) {
    const auto& rs = d3d9State().renderStates;
    if (!WorldSpaceCapture::relativeClipMatrices() || !WorldSpaceCapture::autoDetect() || !rs[D3DRS_ZENABLE] ||
        !rs[D3DRS_ZWRITEENABLE] || rs[D3DRS_ALPHABLENDENABLE] || rs[D3DRS_COLORWRITEENABLE] == 0) {
      return;
    }
    m_cameraHandover.record(camera, d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash(), mainProjection);
    const ShaderCameraPose* pMoved = m_cameraHandover.movedPlanes(m_worldSpaceMainCamera);
    if (pMoved == nullptr || !isMainCameraInMotion(pMoved->worldToView)) {
      return;
    }
    // The rest of this frame goes by the moved planes.
    m_worldSpaceMainCamera.viewToProjection = pMoved->viewToProjection;
    m_worldSpaceFrameCamera.resolved = m_worldSpaceFrameCamera.current;
    m_sceneProjection.reset();
    m_cameraHandover.takeMovedPlanes();
  }

  bool D3D9Rtx::voteCameraHandover() {
    if (!WorldSpaceCapture::relativeClipMatrices() || !m_worldSpaceHasMainCamera) {
      m_cameraHandover.reset();
      return false;
    }
    const auto vote = [this](const ShaderDrawnCamera& drawn) {
      const Matrix4 parts[2] = { drawn.camera.worldToView, drawn.camera.viewToProjection };
      WorldSpaceFrameCamera& camera = m_worldSpaceFrameCameras[XXH3_64bits(parts, sizeof(parts))];
      camera.worldToView = drawn.camera.worldToView;
      camera.viewToProjection = drawn.camera.viewToProjection;
      camera.draws = drawn.draws;
    };
    bool objectVotes = false;
    if (const ShaderDrawnCamera* pNext = m_cameraHandover.finishFrame()) {
      // The scene projection was validated for the projection the game left.
      m_sceneProjection.reset();
      m_worldSpaceFrameCameras.clear();
      vote(*pNext);
      constexpr uint32_t kMaxLogs = 20;
      if (m_cameraHandoverLogs < kMaxLogs) {
        ++m_cameraHandoverLogs;
        Logger::info(str::format("[WorldSpaceCapture] frame ", m_d3d9FrameIndex, ": the main camera follows another projection that ",
                                 pNext->draws, " draws agree on"));
      }
    } else if (m_worldSpaceFrameCameras.empty()) {
      for (const ShaderDrawnCamera& drawn : m_cameraHandover.mainVotes()) {
        vote(drawn);
        objectVotes = true;
      }
      ++(objectVotes ? m_relativeClipCounts.objectVotes : m_relativeClipCounts.noVotes);
    }
    m_cameraHandover.reset();
    return objectVotes;
  }

  void D3D9Rtx::logSceneMotion() {
    if (!WorldSpaceCapture::autoDetect() || !WorldSpaceCapture::logChangingConstants()) {
      m_sceneMotion.reset();
      m_sceneMotionLogFrame = 0;
      return;
    }
    const auto motion = m_sceneMotion.finishFrame();
    if (++m_sceneMotionLogFrame % 60 != 0 || !m_worldSpaceHasMainCamera) {
      return;
    }
    const auto eye = inverseAffine(m_worldSpaceMainCamera.worldToView)[3].xyz();
    const float angle = std::acos(std::clamp((motion.motion[0].x + motion.motion[1].y + motion.motion[2].z - 1.f) * 0.5f, -1.f, 1.f));
    Logger::info(str::format("[SceneMotion] frame ", m_sceneMotionLogFrame, " camera eye=", eye,
      " | sources=", motion.sources, " ambiguous=", motion.ambiguous, " matched=", motion.matched,
      " rigid=", motion.rigid, " common=", motion.commonMotion, " votes=", motion.motionVotes,
      " delta=", motion.motion[3].xyz(), " angleRadians=", angle,
      " | translation votes=", motion.translationVotes, " placement=", motion.translation[3].xyz(),
      " | measured only; no camera or geometry correction applied"));
  }

  bool D3D9Rtx::isMainCameraInMotion(const Matrix4& worldToView) const {
    return m_worldSpaceHasMainCamera &&
      shaderCameraInMotion(worldToView, m_worldSpaceMainCamera.worldToView,
                           m_worldSpaceHasPreviousMainCamera ? &m_worldSpacePreviousMainCamera.worldToView : nullptr);
  }

  bool D3D9Rtx::mainCameraMoved() const {
    return m_worldSpaceHasPreviousMainCamera &&
      !isNearMatrix(m_worldSpaceMainCamera.worldToView, m_worldSpacePreviousMainCamera.worldToView);
  }

  void D3D9Rtx::endWorldSpaceCameraFrame() {
    if (WorldSpaceCapture::logChangingConstants() && ++m_shaderLightLogFrames >= 300) {
      Logger::info(str::format("[ShaderLights] last frame: ", m_shaderLightsThisFrame.size(), " unique lights, ",
                               m_shaderLightPassesReplaced, " lighting passes replaced, ", m_shaderDiffusePassesPromoted,
                               " diffuse modulation passes restored as opaque materials"));
      m_shaderLightLogFrames = 0;
    }
    m_shaderLightPassesReplaced = 0;
    m_shaderDiffusePassesPromoted = 0;
    if (WorldSpaceCapture::autoDetect() && WorldSpaceCapture::logChangingConstants() && ++m_autoCameraLogFrames >= 300) {
      Logger::info(str::format("[AutoCamera] last 300 frames: traced camera slots replaced ", m_autoCameraAccepted, ", rejected ",
                               m_autoCameraRejected, " (value is not the main camera), frame cameras now ", m_worldSpaceFrameCameras.size(),
                               ", main camera ", m_worldSpaceHasMainCamera ? "set" : "none",
                               ", frame reference current=", m_worldSpaceCurrentCameraFrames,
                               " previous=", m_worldSpacePreviousCameraFrames,
                               " known sources=", m_worldSpaceMainCameraSources.size()));
      m_worldSpaceCurrentCameraFrames = 0;
      m_worldSpacePreviousCameraFrames = 0;
#if REMIX_D3D9_FRONTEND
      Logger::info(str::format("[WorldSpaceCapture] pending-camera draws queued=", m_worldSpaceDeferredQueued,
                               " submitted=", m_worldSpaceDeferredResolved.exchange(0)));
      m_worldSpaceDeferredQueued = 0;
#endif
      m_autoCameraLogFrames = 0;
      m_autoCameraAccepted = 0;
      m_autoCameraRejected = 0;
    }
    if (WorldSpaceCapture::autoDetect() && m_autoCameraPhase != AutoCameraPhase::Done && !m_autoCameraNames.empty()) {
      advanceAutoCamera();
    }
    m_worldSpaceFrameCamera.resolved = false;
    m_worldSpaceFrameCamera.current = false;
    m_worldSpaceFrameCamera.committed = false;
    m_frameCameras.reset();
    m_eyeRegisters.finishFrame();
    logRelativeClips();
    m_shaderLightsThisFrame.clear();
    submitVertexColorLights();

    // rtx.worldSpaceCapture.shadowPassKeepsObjects: mesh ranges no pass drew for a while are forgotten.
    ++m_shadowFrame;
    if (WorldSpaceCapture::shadowPassKeepsObjects() && WorldSpaceCapture::logChangingConstants() && m_shadowFrame % 300 == 0) {
      Logger::info(str::format("[ShadowKeep] last 300 frames: ", m_shadowDraws, " shadow-map draws, ", m_shadowMatchedDraws,
                               " of them matched ray traced objects, ", m_shadowKeptThisFrame.size(), " objects kept last frame, ",
                               m_sceneMeshHandles.size(), " mesh ranges known"));
      m_shadowDraws = 0;
      m_shadowMatchedDraws = 0;
    }
    m_shadowKeptThisFrame.clear();
    if (m_sceneMeshHandles.size() > 65536) {
      for (auto it = m_sceneMeshHandles.begin(); it != m_sceneMeshHandles.end();) {
        it = it->second.frame + 600 < m_shadowFrame ? m_sceneMeshHandles.erase(it) : std::next(it);
      }
    }
    m_worldSpacePreviousFrameKeys.swap(m_worldSpaceFrameKeys);
    m_worldSpaceFrameKeys.clear();

#if REMIX_D3D9_FRONTEND
    // A skipped capture the frontend could not use was dropped, so the next frame captures every draw again.
    const uint32_t captureMismatches = m_frontend.skippedCaptureMismatches();
    m_captureInputsPrevious.swap(m_captureInputsCurrent);
    m_captureInputsCurrent.clear();
    if (captureMismatches != m_skippedCaptureMismatches) {
      m_skippedCaptureMismatches = captureMismatches;
      m_captureInputsPrevious.clear();
    }
#endif

    const bool objectVotes = voteCameraHandover();
    ShaderProjectionResolver::Result projectionResult;
    if (WorldSpaceCapture::autoDetect()) {
      for (const auto& [key, camera] : m_worldSpaceFrameCameras) {
        m_sceneProjection.observeProjection(camera.viewToProjection);
      }
      projectionResult = m_sceneProjection.finishFrame();
#if REMIX_D3D9_FRONTEND
      // The replay patches can change after validation even when the game's original constants did not.
      m_frontendVsConstantsVersion = ~uint64_t(0);
#endif
      if (projectionResult.changed || (WorldSpaceCapture::logChangingConstants() && m_d3d9FrameIndex % 60 == 0)) {
        const Matrix4* projection = m_sceneProjection.sceneProjection();
        const float fov = projection != nullptr ? 2.f * std::atan(1.f / std::abs((*projection)[1].y)) * 57.2957795f : 0.f;
        Logger::info(str::format("[SceneProjection] validated=", projectionResult.validated,
          " matched=", projectionResult.matched, " support=", projectionResult.support,
          " runnerUp=", projectionResult.runnerUp, " candidates=", projectionResult.candidates, " fovY=", fov,
          " error=", projectionResult.error, " runnerError=", projectionResult.runnerError,
          " pending=", projectionResult.pendingFrames, " badFrames=", projectionResult.badFrames));
        for (uint32_t c = 0; c < projectionResult.candidates; ++c) {
          const auto& score = projectionResult.scores[c];
          Logger::info(str::format("[SceneProjectionCandidate] fovY=", score.fov,
            " error=", score.error, " support=", score.support));
        }
      }
    } else {
      m_sceneProjection.reset();
    }
    if (m_worldSpaceFrameCameras.empty()) {
      return;
    }
    // The main camera follows the previous one: the camera nearest to it in position and direction wins, so a second
    // view elsewhere in the scene cannot take over on a frame where it has as many draws. Without a previous camera, or
    // when every camera is far from it (a cut), the camera with the most draws wins.
    const WorldSpaceFrameCamera* pMain = nullptr;
    const WorldSpaceFrameCamera* pNearest = nullptr;
    float nearestScore = std::numeric_limits<float>::infinity();
    const Matrix4 previousViewToWorld = inverseAffine(m_worldSpaceMainCamera.worldToView);
    std::string cameras;
    for (const auto& [key, camera] : m_worldSpaceFrameCameras) {
      if (pMain == nullptr || camera.draws > pMain->draws) {
        pMain = &camera;
      }
      if (m_worldSpaceHasMainCamera) {
        const Matrix4 candidate = inverseAffine(camera.worldToView);
        const float distance = length(candidate[3].xyz() - previousViewToWorld[3].xyz());
        const float facing = dot(normalize(candidate[2].xyz()), normalize(previousViewToWorld[2].xyz()));
        if (facing > 0.5f) {
          const float score = distance + (1.f - facing) * 10.f;
          if (score < nearestScore || (std::abs(score - nearestScore) < 1e-4f && pNearest != nullptr && camera.draws > pNearest->draws)) {
            nearestScore = score;
            pNearest = &camera;
          }
        }
      }
      const Matrix4 viewToWorld = inverseAffine(camera.worldToView);
      const Vector3 position = viewToWorld[3].xyz();
      const Vector3 forward = viewToWorld[2].xyz();
      const float fovY = camera.viewToProjection[1][1] != 0.f ? 2.f * std::atan(1.f / camera.viewToProjection[1][1]) * 57.2957795f : 0.f;
      cameras += str::format(" [draws=", camera.draws, " pos=", position.x, ",", position.y, ",", position.z,
                             " fwd=", forward.x, ",", forward.y, ",", forward.z, " fovY=", fovY, "]");
    }
    // rtx.worldSpaceCapture.autoDetect: a small scene's camera, such as a menu's, gives way to a camera with more than twice
    // its draws, such as a cutscene's, even when it stays put.
    if (WorldSpaceCapture::autoDetect() && pNearest != nullptr && pNearest->draws * 2 < pMain->draws) {
      pNearest = nullptr;
    }
    m_worldSpacePreviousMainCamera = m_worldSpaceMainCamera;
    m_worldSpaceHasPreviousMainCamera = m_worldSpaceHasMainCamera;
    m_worldSpaceMainCamera = pNearest != nullptr ? *pNearest : *pMain;
    // The vote the main camera came from. Its sources are the draws that place geometry stored in world space, whatever
    // projection the main camera takes below.
    const Matrix4 votedParts[2] = { m_worldSpaceMainCamera.worldToView, m_worldSpaceMainCamera.viewToProjection };
    XXH64_hash_t mainKey = XXH3_64bits(votedParts, sizeof(votedParts));
    if (WorldSpaceCapture::autoDetect()) {
      if (const Matrix4* projection = m_sceneProjection.sceneProjection()) {
        const ShaderCameraPose* supportedView = nullptr;
        for (const auto& [key, camera] : m_worldSpaceFrameCameras) {
          if (m_sceneProjection.supportsView(camera.worldToView) &&
              (supportedView == nullptr || camera.draws > supportedView->draws)) {
            supportedView = &camera;
            mainKey = key;
          }
        }
        if (supportedView != nullptr) {
          m_worldSpaceMainCamera = *supportedView;
          m_worldSpaceMainCamera.viewToProjection = *projection;
        }
      }
    }
    m_worldSpaceHasMainCamera = true;
    // A validated scene projection and an independently supplied coincident camera with another FOV establish view-model support.
    // Explicit option values, including false, take precedence over discovery.
    if (WorldSpaceCapture::autoDetect() && m_sceneProjection.sceneProjection() != nullptr && !RtxOptions::ViewModel::enable()) {
      bool authored = false;
      RtxOptions::ViewModel::enableObject().forEachLayerValue([&](const RtxOptionLayer* layer, const GenericValue&) {
        authored |= layer != RtxOptionLayer::getDefaultLayer();
        return !authored;
      }, std::nullopt, true);
      if (!authored) {
        for (const auto& [key, camera] : m_worldSpaceFrameCameras) {
          if (m_sceneProjection.supportsView(camera.worldToView) &&
              isNearMatrix(camera.worldToView, m_worldSpaceMainCamera.worldToView) &&
              !similarShaderProjection(camera.viewToProjection, m_worldSpaceMainCamera.viewToProjection)) {
            // The same layer choice as in advanceAutoCamera.
            RtxOptionLayer* pRtxConf = RtxOptionLayer::getRtxConfLayer();
            const bool saveBindings = WorldSpaceCapture::saveDiscoveredBindings() && pRtxConf != nullptr;
            if (saveBindings) {
              // The value must be in the layer before the save, so it is set this frame.
              RtxOptions::ViewModel::enableObject().setImmediately(true, pRtxConf);
              pRtxConf->save();
            } else {
              RtxOptions::ViewModel::enableObject().setDeferred(true, RtxOptionLayer::getDerivedLayer());
            }
            Logger::info("[SceneProjection] enabled view-model handling for a distinct coincident camera; authored settings take precedence.");
            break;
          }
        }
      }
    }
    // The objects' draws name no sources, so the last ones stay known.
    if (!objectVotes) {
      m_worldSpaceMainCameraSources.clear();
    }
    for (const auto& [source, camera] : m_worldSpaceCameraSources) {
      if (camera == mainKey) {
        m_worldSpaceMainCameraSources.insert(source);
      }
    }
    m_worldSpaceCameraSources.clear();

    const uint32_t count = uint32_t(m_worldSpaceFrameCameras.size());
    ++m_worldSpaceCameraFrames;
    m_worldSpaceCameraSum += count;
    m_worldSpaceCameraMax = std::max(m_worldSpaceCameraMax, count);
    m_worldSpaceLastFrameCameras = std::move(cameras);
    m_worldSpaceFrameCameras.clear();
  }

  namespace {
    // True when processVertices may copy the element for ray tracing. The color is taken only for some textures, so it
    // counts as taken.
    bool takenForRayTracing(const D3DVERTEXELEMENT9& element, DWORD texcoordIndex) {
      switch (element.Usage) {
      case D3DDECLUSAGE_POSITIONT:
      case D3DDECLUSAGE_POSITION:
      case D3DDECLUSAGE_BLENDWEIGHT:
      case D3DDECLUSAGE_BLENDINDICES:
      case D3DDECLUSAGE_NORMAL:
      case D3DDECLUSAGE_COLOR:
        return element.UsageIndex == 0;
      case D3DDECLUSAGE_TEXCOORD:
        return texcoordIndex <= MAXD3DDECLUSAGEINDEX && element.UsageIndex == texcoordIndex;
      default:
        return false;
      }
    }
  }

  namespace {
    uint32_t resolveD3D9GeometryWorkerCount() {
      const uint32_t hardwareThreads = thread::hardware_concurrency();
      const uint32_t workers = worker_scaling::resolveGeometryWorkerCount(
        D3D9Rtx::numGeometryProcessingThreads(),
        hardwareThreads);
      Logger::info(str::format("[D3D9Rtx] Geometry worker threads: ", workers, " (", hardwareThreads, " logical processors)"));
      return workers;
    }
  }

  // Without the D3D9 frontend, no device converts its draws.
  D3D9Rtx::D3D9Rtx(D3D9DeviceEx* d3d9Device, bool enableDrawCallConversion)
    : m_rtStagingData(d3d9Device->GetDXVKDevice(), "RtxStagingDataAlloc: D3D9", (VkMemoryPropertyFlagBits) (VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
    , m_parent(d3d9Device)
    , m_enableDrawCallConversion(REMIX_D3D9_FRONTEND && enableDrawCallConversion)
    , m_pGeometryWorkers(REMIX_D3D9_FRONTEND && enableDrawCallConversion ? std::make_unique<GeometryProcessor>(static_cast<uint8_t>(resolveD3D9GeometryWorkerCount()), "geometry-processing") : nullptr) {
  }

  void D3D9Rtx::SkinningMatrixPool::clear() {
    m_blockIndex = 0;
    m_nextIndexInBlock = 0;
  }

  D3D9Rtx::SkinningMatrixPool::Staged::Staged(Block& block, const Matrix4* pMatrices)
    : m_pBlock(&block)
    , m_pMatrices(pMatrices) {
    m_pBlock->m_readers.fetch_add(1, std::memory_order_relaxed);
  }

  D3D9Rtx::SkinningMatrixPool::Staged::Staged(Staged&& other) noexcept
    : m_pBlock(std::exchange(other.m_pBlock, nullptr))
    , m_pMatrices(std::exchange(other.m_pMatrices, nullptr)) {
  }

  D3D9Rtx::SkinningMatrixPool::Staged::~Staged() {
    if (m_pBlock != nullptr) {
      m_pBlock->m_readers.fetch_sub(1, std::memory_order_release);
    }
  }

  D3D9Rtx::SkinningMatrixPool::Staged D3D9Rtx::SkinningMatrixPool::stageBones(const Matrix4* source, size_t matrixCount) {
    assert(matrixCount <= kMatricesPerBlock);
    if (matrixCount == 0) {
      return Staged();
    }
    // Under stress (rtx.debug.stress.forceSlotReuse) every copy starts at the first block that no task reads.
    if (stress::active() && stress::forceSlotReuse()) {
      clear();
    }
    for (;;) {
      if (m_blockIndex == m_blocks.size()) {
        m_blocks.push_back(std::make_unique<Block>());
      }

      // A block is entered only when no task of an earlier frame still reads from it.
      const bool stillRead = m_nextIndexInBlock == 0 && m_blocks[m_blockIndex]->m_readers.load(std::memory_order_acquire) != 0;
      if (stillRead || m_nextIndexInBlock + matrixCount > kMatricesPerBlock) {
        ++m_blockIndex;
        m_nextIndexInBlock = 0;
        continue;
      }
      break;
    }
    Block& block = *m_blocks[m_blockIndex];
    Matrix4* const dest = block.m_matrices.data() + m_nextIndexInBlock;
    memcpy(dest, source, matrixCount * sizeof(Matrix4));
    m_nextIndexInBlock += matrixCount;
    return Staged(block, dest);
  }

  void D3D9Rtx::Initialize() {
#if REMIX_D3D9_FRONTEND
    // D3D9 frontend: the app-thread half reads what the CS-thread half did with its handovers.
    m_frontendApp.connect(m_frontend);
#endif

    m_vsVertexCaptureData = m_parent->CreateConstantBuffer(false,
                                        sizeof(D3D9RtxVertexCaptureData),
                                        DxsoProgramType::VertexShader,
                                        DxsoConstantBuffers::VSVertexCaptureData);
  }

  const Direct3DState9& D3D9Rtx::d3d9State() const {
    return *m_parent->GetRawState();
  }

  template<typename T>
  void D3D9Rtx::copyIndices(const uint32_t indexCount, T*& pIndicesDst, T* pIndices, uint32_t& minIndex, uint32_t& maxIndex) {
    ScopedCpuProfileZone();

    assert(indexCount >= 3);

    // Find min/max index
    {
      ScopedCpuProfileZoneN("Find min/max");

      fast::findMinMax<T>(indexCount, pIndices, minIndex, maxIndex);
    }

    // Modify the indices if the min index is non-zero
    {
      ScopedCpuProfileZoneN("Copy indices");

      if (minIndex != 0) {
        fast::copySubtract<T>(pIndicesDst, pIndices, indexCount, (T) minIndex);
      } else {
        memcpy(pIndicesDst, pIndices, sizeof(T) * indexCount);
      }
    }
  }

  template<typename T>
  DxvkBufferSlice D3D9Rtx::processIndexBuffer(const uint32_t indexCount, const uint32_t startIndex, const IndexContext& indexCtx, uint32_t& minIndex, uint32_t& maxIndex) {
    ScopedCpuProfileZone();

    const uint32_t indexStride = sizeof(T);
    const size_t numIndexBytes = size_t(indexCount) * indexStride;
    const size_t indexOffset = size_t(indexStride) * startIndex;

    auto processing = [this, &indexCtx, indexCount](const size_t offset, const size_t size) -> D3D9CommonBuffer::RemixIndexBufferMemoizationData {
      D3D9CommonBuffer::RemixIndexBufferMemoizationData result;

      // Get our slice of the staging ring buffer
      result.slice = m_rtStagingData.alloc(CACHE_LINE_SIZE, size);

      // Acquire prevents the staging allocator from re-using this memory
      result.slice.buffer()->acquire(DxvkAccess::Read);

      const uint8_t* pBaseIndex = (uint8_t*) indexCtx.indexBuffer.mapPtr + offset;

      T* pIndices = (T*) pBaseIndex;
      T* pIndicesDst = (T*) result.slice.mapPtr(0);
      copyIndices<T>(indexCount, pIndicesDst, pIndices, result.min, result.max);

      return result;
    };

    if (enableIndexBufferMemoization() && indexCtx.ibo != nullptr) {
      // If we have an index buffer, we can utilize memoization
      D3D9CommonBuffer::RemixIboMemoizer& memoization = indexCtx.ibo->remixMemoization;
      const auto result = memoization.memoize(indexOffset, numIndexBytes, processing);
      minIndex = result.min;
      maxIndex = result.max;
      return result.slice;
    }

    // No index buffer (so no memoization) - this could be a DrawPrimitiveUP call (where IB data is passed inline)
    const auto result = processing(indexOffset, numIndexBytes);
    minIndex = result.min;
    maxIndex = result.max;
    return result.slice;
  }

  static Rc<DxvkBuffer> createVertexCaptureBuffer(DxvkDevice* pDevice, const VkDeviceSize size) {
    DxvkBufferCreateInfo info;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    info.access = VK_ACCESS_TRANSFER_READ_BIT;
    info.stages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    info.size = size;
    return pDevice->createBuffer(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, DxvkMemoryStats::Category::AppBuffer, "Vertex Capture Buffer");
  }

  // Allocates a new device-local buffer per shader-capture draw.
  DxvkBufferSlice D3D9Rtx::captureScratch() {
    // Out-of-range writes of the draws bound to it stay inside the buffer or are dropped (robustBufferAccess),
    // so its size does not limit them. Nothing reads it.
    constexpr VkDeviceSize kScratchSize = 64 * 1024;
    if (m_captureScratch == nullptr) {
      m_captureScratch = createVertexCaptureBuffer(m_parent->GetDXVKDevice().ptr(), kScratchSize);
    }
    return DxvkBufferSlice(m_captureScratch);
  }

  DxvkBufferSlice D3D9Rtx::allocVertexCaptureBuffer(const VkDeviceSize size) {
    perf::countD3D9(perf::D3D9Ctr::CaptureBuffersCreated);
    return DxvkBufferSlice(createVertexCaptureBuffer(m_parent->GetDXVKDevice().ptr(), size));
  }

  bool D3D9Rtx::hasReadableInputTexcoords() const {
    if (d3d9State().vertexDecl == nullptr) { return false; }
    for (const auto& element : d3d9State().vertexDecl->GetElements()) {
      if (element.Usage == D3DDECLUSAGE_TEXCOORD && element.UsageIndex == 0) {
        return RtxGeometryUtils::isTexcoordFormatValid(DecodeDecltype(D3DDECLTYPE(element.Type)));
      }
    }
    return false;
  }

  uint32_t D3D9Rtx::findTexcoordSelector() {
    if (!WorldSpaceCapture::autoDetect() || d3d9State().pixelShader == nullptr || d3d9State().vertexShader == nullptr ||
        (!useVertexCapturedTexcoords() && hasReadableInputTexcoords())) {
      return 0;
    }
    const uint32_t stage = findAlbedoStage();
    if (stage == kNoAlbedoStage) { return 0; }
    const DxsoSamplerTexcoord& coord = d3d9State().pixelShader->GetCommonShader()->GetSamplerTexcoord(stage);
    if (coord.texcoord < 0) { return 0; }
    const auto& outputs = d3d9State().vertexShader->GetCommonShader()->GetOsgn();
    for (uint32_t i = 0; i < outputs.elemCount; ++i) {
      if (outputs.elems[i].semantic.usage == DxsoUsage::Texcoord &&
          outputs.elems[i].semantic.usageIndex == uint32_t(coord.texcoord)) {
        return uint32_t(coord.texcoord + 1) | (coord.swizzle << 8);
      }
    }
    return 0;
  }

  bool D3D9Rtx::capturesOutputNormal(const D3D9CommonShader* pVertexShader) {
    DxsoUsage normalUsage = DxsoUsage::Normal;
    uint32_t normalUsageIndex = 0;
    if (pVertexShader == nullptr || !pVertexShader->GetCapturedNormal(normalUsage, normalUsageIndex)) {
      return false;
    }
    const DxsoIsgn& osgn = pVertexShader->GetOsgn();
    for (uint32_t i = 0; i < osgn.elemCount; i++) {
      if (osgn.elems[i].semantic.usage == normalUsage && osgn.elems[i].semantic.usageIndex == normalUsageIndex) {
        return true;
      }
    }
    return false;
  }

  void D3D9Rtx::applyGeneratedNormalCategory() {
    if (WorldSpaceCapture::smoothNormals()) {
      m_activeDrawCallState.categories.set(InstanceCategories::SmoothNormals);
    }
  }

  void D3D9Rtx::prepareVertexCapture(const int vertexIndexOffset) {
    ScopedCpuProfileZone();

    static_assert(sizeof(CapturedVertex) == 48, "The injected shader code is expecting this exact structure size to work correctly, see emitVertexCaptureWrite in dxso_compiler.cpp");

    auto BoundShaderHas = [&](const D3D9CommonShader* shader, DxsoUsage usage, bool inOut)-> bool {
      if (shader == nullptr)
        return false;

      const auto& sgn = inOut ? shader->GetIsgn() : shader->GetOsgn();
      for (uint32_t i = 0; i < sgn.elemCount; i++) {
        const auto& decl = sgn.elems[i];
        if (decl.semantic.usageIndex == 0 && decl.semantic.usage == usage)
          return true;
      }
      return false;
    };

    // Get common shaders to query what data we can capture
    const D3D9CommonShader* vertexShader = d3d9State().vertexShader.ptr() != nullptr ? d3d9State().vertexShader->GetCommonShader() : nullptr;

    RasterGeometry& geoData = m_activeDrawCallState.geometryData;

    // Known stride for vertex capture buffers
    const uint32_t stride = sizeof(CapturedVertex);
    const size_t vertexCaptureDataSize = align(size_t(geoData.vertexCount) * stride, CACHE_LINE_SIZE);

    DxvkBufferSlice slice = allocVertexCaptureBuffer(vertexCaptureDataSize);

    geoData.positionBuffer = RasterBuffer(slice, 0, stride, VK_FORMAT_R32G32B32A32_SFLOAT);
    assert(geoData.positionBuffer.offset() % 4 == 0);

    if ((captureTexcoordSelector() != 0 || BoundShaderHas(vertexShader, DxsoUsage::Texcoord, false))
        && (useVertexCapturedTexcoords() || !geoData.texcoordBuffer.defined() || !RtxGeometryUtils::isTexcoordFormatValid(geoData.texcoordBuffer.vertexFormat()))) {
      // By default we only capture VS output texcoords when the input vertex declaration didn't
      // already provide them.  Overriding valid input texcoords with the VS output is opt-in
      // (useVertexCapturedTexcoords), since the data a VS writes to the :TEXCOORD attribute isn't
      // always actual UVs and its memory layout can't be assumed for all games.
      const uint32_t texcoordOffset = offsetof(CapturedVertex, texcoord0);
      geoData.texcoordBuffer = RasterBuffer(slice, texcoordOffset, stride, VK_FORMAT_R32G32_SFLOAT);
      assert(geoData.texcoordBuffer.offset() % 4 == 0);
    }

    // Check if we should/can get normals.  We don't see a lot of games sending normals to pixel shader, so we must capture from the IA output (or Vertex input)
    // A world-space captured draw has no world matrix for its input normals, so it takes them only from
    // rtx.worldSpaceCapture.normalOutput and generates them otherwise.
    if (capturesOutputNormal(vertexShader)) {
      const uint32_t normalOffset = offsetof(CapturedVertex, normal0);
      geoData.normalBuffer = RasterBuffer(slice, normalOffset, stride, VK_FORMAT_R32G32B32_SFLOAT);
    } else if (m_worldSpaceDraw.active) {
      geoData.normalBuffer = RasterBuffer();
      applyGeneratedNormalCategory();
    } else if ((BoundShaderHas(vertexShader, DxsoUsage::Normal, false) || BoundShaderHas(vertexShader, DxsoUsage::Normal, true)) && useVertexCapturedNormals()) {
      const uint32_t normalOffset = offsetof(CapturedVertex, normal0);
      geoData.normalBuffer = RasterBuffer(slice, normalOffset, stride, VK_FORMAT_R32G32B32_SFLOAT);
      assert(geoData.normalBuffer.offset() % 4 == 0);
    } else {
      geoData.normalBuffer = RasterBuffer();
    }

    // Check if we should/can get colors
    const bool worldSpaceColor = m_worldSpaceDraw.active &&
      (WorldSpaceCapture::captureVertexColor() || WorldSpaceCapture::recoverLitMaterials());
    if (BoundShaderHas(vertexShader, DxsoUsage::Color, false) && (d3d9State().pixelShader.ptr() == nullptr || worldSpaceColor)) {
      const uint32_t colorOffset = offsetof(CapturedVertex, color0);
      geoData.color0Buffer = RasterBuffer(slice, colorOffset, stride, VK_FORMAT_B8G8R8A8_UNORM);
      assert(geoData.color0Buffer.offset() % 4 == 0);
    }

    auto constants = m_vsVertexCaptureData->allocSlice();

    // Upload
    auto& data = *reinterpret_cast<D3D9RtxVertexCaptureData*>(constants.mapPtr);
    data.invProj = inverse(m_activeDrawCallState.transformData.viewToProjection);
    data.viewToWorld = inverseAffine(m_activeDrawCallState.transformData.worldToView);
    data.worldToObject = inverseAffine(m_activeDrawCallState.transformData.objectToWorld);
    data.normalTransform = m_activeDrawCallState.transformData.objectToWorld;
    data.baseVertex = (uint32_t)std::max(0, vertexIndexOffset);
    data.worldSpace = 0;
    data.texcoordSelector = captureTexcoordSelector();
    data.unlitVertexColor = m_worldSpaceDraw.vertexLightingResolved;

    // A replayed draw's own capture goes to the scratch buffer, and only the replay writes the captured vertices. Both
    // write the same vertices with no ordering between them, and in motion the draw's own capture, rebuilt with the main
    // camera, differs from the replay's.
    const bool replayed = m_worldSpaceDraw.active && !m_worldSpaceDraw.patches.empty();
    if (replayed) {
      m_worldSpaceDraw.capturedVertices = slice;
    }
    m_parent->EmitCs([cVertexDataSlice = replayed ? captureScratch() : slice,
                      cConstantBuffer = m_vsVertexCaptureData,
                      cConstants = constants](DxvkContext* ctx) {
      // Bind the new constants to buffer
      ctx->invalidateBuffer(cConstantBuffer, cConstants);

      // Invalidate rest of the members
      // customWorldToProjection is not invalidated as its use is controlled by D3D9SpecConstantId::CustomVertexTransformEnabled being enabled
      ctx->bindResourceBuffer(getVertexCaptureBufferSlot(), cVertexDataSlice);
    });
  }

  bool D3D9Rtx::verticesInRange(const VertexContext vertexContext[caps::MaxStreams], int64_t firstVertex, uint32_t vertexCount) const {
    if (vertexCount == 0) {
      return true;
    }
    // The vertex offset is passed on as an int.
    if (firstVertex < std::numeric_limits<int32_t>::min() || firstVertex > std::numeric_limits<int32_t>::max()) {
      return false;
    }
    // A stream with a stride that holds the range limits the vertex count to its buffer's size. Without one, a corrupt
    // index can make the count, and the allocations sized by it, up to 4 billion vertices.
    bool bounded = false;
    for (const auto& element : d3d9State().vertexDecl->GetElements()) {
      const VertexContext& ctx = vertexContext[element.Stream];
      if (ctx.mappedSlice.handle == VK_NULL_HANDLE) {
        continue;
      }
      // 64-bit, so a large index or a negative base vertex cannot wrap around. The last vertex has to hold the element,
      // not a whole stride. processVertices copies whole strides in 32-bit sizes, so those have to fit as well.
      const int64_t first = int64_t(ctx.offset) + int64_t(ctx.stride) * firstVertex;
      const int64_t end = first + int64_t(ctx.stride) * (int64_t(vertexCount) - 1) + int64_t(element.Offset) +
                          int64_t(GetDecltypeSize(D3DDECLTYPE(element.Type)));
      const bool inRange = first >= 0 && end <= int64_t(ctx.mappedSlice.length) && end - first <= int64_t(UINT32_MAX) &&
                           int64_t(ctx.stride) * int64_t(vertexCount) <= int64_t(UINT32_MAX);
      // An element ray tracing does not read may be shorter than the range, as a per-instance stream is.
      if (!inRange && takenForRayTracing(element, m_texcoordIndex)) {
        return false;
      }
      bounded |= inRange && ctx.stride > 0;
    }
    return bounded;
  }

  void D3D9Rtx::processVertices(const VertexContext vertexContext[caps::MaxStreams], int vertexIndexOffset, RasterGeometry& geoData) {
    DxvkBufferSlice streamCopies[caps::MaxStreams] {};

    // Process vertex buffers from CPU
    for (const auto& element : d3d9State().vertexDecl->GetElements()) {
      // Get vertex context
      const VertexContext& ctx = vertexContext[element.Stream];

      if (ctx.mappedSlice.handle == VK_NULL_HANDLE)
        continue;

      ScopedCpuProfileZoneN("Process Vertices");
      const int32_t vertexOffset = ctx.offset + ctx.stride * vertexIndexOffset;
      const uint32_t numVertexBytes = ctx.stride * geoData.vertexCount;
      // verticesInRange lets the last vertex end after its elements, so its stride can reach past the buffer. Such a
      // stream is copied, with the bytes past the buffer zeroed.
      const uint32_t availableBytes = uint32_t(std::min<int64_t>(int64_t(numVertexBytes),
                                                                 int64_t(ctx.mappedSlice.length) - int64_t(vertexOffset)));

      // TODO: Simplify this by refactoring RasterGeometry to contain an array of RasterBuffer's
      RasterBuffer* targetBuffer = nullptr;
      switch (element.Usage) {
      case D3DDECLUSAGE_POSITIONT:
      case D3DDECLUSAGE_POSITION:
        if (element.UsageIndex == 0)
          targetBuffer = &geoData.positionBuffer;
        break;
      case D3DDECLUSAGE_BLENDWEIGHT:
        if (element.UsageIndex == 0)
          targetBuffer = &geoData.blendWeightBuffer;
        break;
      case D3DDECLUSAGE_BLENDINDICES:
        if (element.UsageIndex == 0)
          targetBuffer = &geoData.blendIndicesBuffer;
        break;
      case D3DDECLUSAGE_NORMAL:
        if (element.UsageIndex == 0)
          targetBuffer = &geoData.normalBuffer;
        break;
      case D3DDECLUSAGE_TEXCOORD:
        if (m_texcoordIndex <= MAXD3DDECLUSAGEINDEX && element.UsageIndex == m_texcoordIndex)
          targetBuffer = &geoData.texcoordBuffer;
        break;
      case D3DDECLUSAGE_COLOR:
        if (element.UsageIndex == 0 &&
            !RtxOptions::ignoreAllVertexColorBakedLighting()) {
          const XXH64_hash_t colorHash = m_activeDrawCallState.materialData.getColorTexture().getImageHash();
          if (!getTextureListInfo(colorHash)->ignoreBakedLighting) {
            targetBuffer = &geoData.color0Buffer;
          }
        }
        break;
      }

      if (targetBuffer != nullptr) {
        assert(!targetBuffer->defined());

        // Positions from a dynamic vertex buffer or user-pointer (UP) data.
        if (targetBuffer == &geoData.positionBuffer) {
          m_activeDrawCallState.dynamicSource = ctx.pVBO == nullptr || (ctx.pVBO->Desc()->Usage & D3DUSAGE_DYNAMIC) != 0;
        }

        // Only do once for each stream
        if (!streamCopies[element.Stream].defined()) {
          // Deep clonning a buffer object is not cheap (320 bytes to copy and other work). Set a min-size threshold.
          const uint32_t kMinSizeToClone = 512;

          // Check if buffer is actualy a d3d9 orphan
          const bool isOrphan = !(ctx.buffer.getSliceHandle() == ctx.mappedSlice);
          const bool canUseBuffer = ctx.canUseBuffer && m_forceGeometryCopy == false;

          if (canUseBuffer && !isOrphan && availableBytes == numVertexBytes) {
            // Use the buffer directly if it is not an orphan
            if (ctx.pVBO != nullptr && ctx.pVBO->NeedsUpload())
              m_parent->FlushBuffer(ctx.pVBO);

            streamCopies[element.Stream] = ctx.buffer.subSlice(vertexOffset, numVertexBytes);
          } else if (canUseBuffer && numVertexBytes > kMinSizeToClone && availableBytes == numVertexBytes) {
            // Create a clone for the orphaned physical slice
            auto clone = ctx.buffer.buffer()->clone();
            clone->rename(ctx.mappedSlice);
            streamCopies[element.Stream] = DxvkBufferSlice(clone, ctx.buffer.offset() + vertexOffset, numVertexBytes);
          } else {
            streamCopies[element.Stream] = m_rtStagingData.alloc(CACHE_LINE_SIZE, numVertexBytes);

            // Acquire prevents the staging allocator from re-using this memory
            streamCopies[element.Stream].buffer()->acquire(DxvkAccess::Read);

            memcpy(streamCopies[element.Stream].mapPtr(0), (uint8_t*) ctx.mappedSlice.mapPtr + vertexOffset, availableBytes);
            if (availableBytes < numVertexBytes) {
              memset(static_cast<uint8_t*>(streamCopies[element.Stream].mapPtr(0)) + availableBytes, 0, numVertexBytes - availableBytes);
            }
          }
        }

        *targetBuffer = RasterBuffer(streamCopies[element.Stream], element.Offset, ctx.stride, DecodeDecltype(D3DDECLTYPE(element.Type)));
        assert(targetBuffer->offset() % 4 == 0);
      }
    }
  }

  bool D3D9Rtx::processRenderState(XXH64_hash_t meshKey) {
    DrawCallTransforms& transformData = m_activeDrawCallState.transformData;

    // When games use vertex shaders, the object to world transforms can be unreliable, and so we can ignore them.
    const bool useObjectToWorldTransform = !m_parent->UseProgrammableVS() || (m_parent->UseProgrammableVS() && useVertexCapture() && useWorldMatricesForShaders());
    transformData.objectToWorld = useObjectToWorldTransform ? d3d9State().transforms[GetTransformIndex(D3DTS_WORLD)] : Matrix4();

    transformData.worldToView = d3d9State().transforms[GetTransformIndex(D3DTS_VIEW)];
    transformData.viewToProjection = d3d9State().transforms[GetTransformIndex(D3DTS_PROJECTION)];

    // The capture replay removes camera constants so that the shader writes world positions.
    resolveWorldSpaceCapture(transformData, meshKey);
    collectVertexShaderLights();
    collectPixelShaderLights();

    transformData.objectToView = transformData.worldToView * transformData.objectToWorld;

    // Some games pass invalid matrices which D3D9 apparently doesnt care about.
    // since we'll be doing inversions and other matrix operations, we need to 
    // sanitize those or there be nans.
    transformData.sanitize();

    updateClipPlanes();
    emitDirtyLights();

    // Stencil state is important to Remix
    m_activeDrawCallState.stencilEnabled = d3d9State().renderStates[D3DRS_STENCILENABLE];

    // Process textures
    if (m_parent->UseProgrammablePS()) {
      return processTextures<false>();
    } else {
      return processTextures<true>();
    }
  }

  void D3D9Rtx::updateClipPlanes() {
    DrawCallTransforms& transformData = m_activeDrawCallState.transformData;
    if (m_flags.test(D3D9RtxFlag::DirtyClipPlanes)) {
      m_flags.clr(D3D9RtxFlag::DirtyClipPlanes);

      // Find one truly enabled clip plane because we don't support more than one
      transformData.enableClipPlane = false;
      if (d3d9State().renderStates[D3DRS_CLIPPLANEENABLE] != 0) {
        for (int i = 0; i < caps::MaxClipPlanes; ++i) {
          // Check the enable bit
          if ((d3d9State().renderStates[D3DRS_CLIPPLANEENABLE] & (1 << i)) == 0)
            continue;

          // Make sure that the plane equation is not degenerate
          const Vector4 plane = Vector4(d3d9State().clipPlanes[i].coeff);
          if (lengthSqr(plane.xyz()) > 0.f) {
            if (transformData.enableClipPlane) {
              ONCE(Logger::info(str::format("[RTX-Compatibility-Info] Using more than 1 user clip plane is not supported.")));
              break;
            }

            transformData.enableClipPlane = true;
            transformData.clipPlane = plane;
          }
        }
      }
    }

  }

  void D3D9Rtx::emitDirtyLights() {
    if (m_flags.test(D3D9RtxFlag::DirtyLights)) {
      m_flags.clr(D3D9RtxFlag::DirtyLights);

#if REMIX_D3D9_FRONTEND
      std::vector<D3DLIGHT9> activeLightsRT;
      for (auto idx : d3d9State().enabledLightIndices) {
        if (idx == UINT32_MAX)
          continue;
        activeLightsRT.push_back(d3d9State().lights[idx].value());
      }

      // The frontend translates them.
      m_parent->EmitCs([activeLightsRT, this](DxvkContext* ctx) {
          m_frontend.lights(static_cast<RtxContext*>(ctx), activeLightsRT.data(), uint32_t(activeLightsRT.size()));
        });
#endif
    }
  }

  D3D9Rtx::DrawCallType D3D9Rtx::makeDrawCallType(const DrawContext& drawContext) {
    // Track the drawcall index so we can use it in rtx_context
    m_activeDrawCallState.drawCallID = m_drawCallID++;
    m_activeDrawCallState.isDrawingToRaytracedRenderTarget = false;
    m_activeDrawCallState.isUsingRaytracedRenderTarget = false;

    if (m_drawCallID < (uint32_t)RtxOptions::drawCallRange().x ||
        m_drawCallID > (uint32_t)RtxOptions::drawCallRange().y) {
      return { RtxGeometryStatus::Ignored, false };
    }
    noteShadowCaster(drawContext);

    // Raytraced Render Target Support
    // If the bound texture for this draw call is one that has been used as a render target then store its id
    if (RtxOptions::RaytracedRenderTarget::enable()) {
      for (uint32_t i : bit::BitMask(m_parent->GetActiveRTTextures())) {
        D3D9CommonTexture* texture = GetCommonTexture(d3d9State().textures[i]);
        // A render target texture has no image while the device is lost, as when the game is in the background.
        if (texture == nullptr || texture->GetImage() == nullptr) {
          continue;
        }
        if (lookupHash(RtxOptions::raytracedRenderTargetTextures(), texture->GetImage()->getDescriptorHash())) {
          m_activeDrawCallState.isUsingRaytracedRenderTarget = true;
        }
      }
    }

    if (m_parent->UseProgrammableVS() && !useVertexCapture()) {
      ONCE(Logger::info("[RTX-Compatibility-Info] Skipping draw call with shader usage as vertex capture is not enabled."));
      return { RtxGeometryStatus::Ignored, false };
    }

    if (drawContext.PrimitiveCount == 0) {
      ONCE(Logger::info("[RTX-Compatibility-Info] Skipped invalid drawcall, primitive count was 0."));
      return { RtxGeometryStatus::Ignored, false };
    }

    // Only certain draw calls are worth raytracing
    if (!isPrimitiveSupported(drawContext.PrimitiveType)) {
      ONCE(Logger::info(str::format("[RTX-Compatibility-Info] Trying to raytrace an unsupported primitive topology [", drawContext.PrimitiveType, "]. Ignoring.")));
      return { RtxGeometryStatus::Ignored, false };
    }

    if (!RtxOptions::enableAlphaTest() && m_parent->IsAlphaTestEnabled()) {
      ONCE(Logger::info(str::format("[RTX-Compatibility-Info] Raytracing an alpha-tested draw call when alpha-tested objects disabled in RT. Ignoring.")));
      return { RtxGeometryStatus::Ignored, false };
    }

    if (!RtxOptions::enableAlphaBlend() && d3d9State().renderStates[D3DRS_ALPHABLENDENABLE]) {
      ONCE(Logger::info(str::format("[RTX-Compatibility-Info] Raytracing an alpha-blended draw call when alpha-blended objects disabled in RT. Ignoring.")));
      return { RtxGeometryStatus::Ignored, false };
    }
    
    if (m_activeOcclusionQueries > 0) {
      ONCE(Logger::info(str::format("[RTX-Compatibility-Info] Trying to raytrace an occlusion query. Ignoring.")));
      return { RtxGeometryStatus::Rasterized, false };
    }

    if (d3d9State().renderTargets[kRenderTargetIndex] == nullptr) {
      ONCE(Logger::info("[RTX-Compatibility-Info] Skipped drawcall, as no color render target bound."));
      return { RtxGeometryStatus::Ignored, false };
    }

    {
      D3D9CommonTexture* rtTexture = GetCommonTexture(d3d9State().renderTargets[kRenderTargetIndex]->GetBaseTexture());
      if (rtTexture != nullptr && rtTexture->GetImage() == nullptr) {
        ONCE(Logger::info("[RTX-Compatibility-Info] Skipped drawcall, render target has no GPU image (possibly a depth-only pass)."));
        return { RtxGeometryStatus::Ignored, false };
      }
    }

    constexpr DWORD rgbWriteMask = D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE;
    if ((d3d9State().renderStates[ColorWriteIndex(kRenderTargetIndex)] & rgbWriteMask) != rgbWriteMask) {
      ONCE(Logger::info("[RTX-Compatibility-Info] Skipped drawcall, colour write disabled."));
      return { RtxGeometryStatus::Ignored, false };
    }

    // Ensure present parameters for the swapchain have been cached
    // Note: This assumes that ResetSwapChain has been called at some point before this call, typically done after creating a swapchain.
    assert(m_activePresentParams.has_value());

    // Attempt to detect shadow mask draws and ignore them
    // Conditions: non-textured flood-fill draws into a small quad render target
    if (((d3d9State().textureStages[0][D3DTSS_COLOROP] == D3DTOP_SELECTARG1 && d3d9State().textureStages[0][D3DTSS_COLORARG1] != D3DTA_TEXTURE) ||
         (d3d9State().textureStages[0][D3DTSS_COLOROP] == D3DTOP_SELECTARG2 && d3d9State().textureStages[0][D3DTSS_COLORARG2] != D3DTA_TEXTURE))) {
      const auto& rtExt = d3d9State().renderTargets[kRenderTargetIndex]->GetSurfaceExtent();
      // If rt is a quad at least 4 times smaller than backbuffer and the format is invalid format, then it is likely a shadow mask
      if (rtExt.width == rtExt.height && rtExt.width < m_activePresentParams->BackBufferWidth / 4 &&
          Resources::getFormatCompatibilityCategory(d3d9State().renderTargets[kRenderTargetIndex]->GetImageView(false)->imageInfo().format) == RtxTextureFormatCompatibilityCategory::InvalidFormatCompatibilityCategory) {
        ONCE(Logger::info("[RTX-Compatibility-Info] Skipped shadow mask drawcall."));
        return { RtxGeometryStatus::Ignored, false };
      }
    }

    // Raytraced Render Target
    // If this isn't the primary render target but we have used this render target before then 
    // store the current camera matrices in case this render target is intended to be used as 
    // a texture for some geometry later
    if (RtxOptions::RaytracedRenderTarget::enable()) {
      D3D9CommonTexture* texture = GetCommonTexture(d3d9State().renderTargets[kRenderTargetIndex]->GetBaseTexture());
      if (texture && texture->GetImage() != nullptr && lookupHash(RtxOptions::raytracedRenderTargetTextures(), texture->GetImage()->getDescriptorHash())) {
        m_activeDrawCallState.isDrawingToRaytracedRenderTarget = true;
        return { RtxGeometryStatus::RayTraced, false };
      }
    }

    if (!s_isDxvkResolutionEnvVarSet) {
      // NOTE: This can fail when setting DXVK_RESOLUTION_WIDTH or HEIGHT
      const bool isPrimary = isRenderTargetPrimary(*m_activePresentParams, d3d9State().renderTargets[kRenderTargetIndex]->GetCommonTexture()->Desc());

      if (!isPrimary) {
        const D3D9_COMMON_TEXTURE_DESC* pDesc = d3d9State().renderTargets[kRenderTargetIndex]->GetCommonTexture()->Desc();
        const uint32_t width = pDesc->Width;
        const uint32_t height = pDesc->Height;
        const bool sceneSized = width * 4 >= m_activePresentParams->BackBufferWidth * 3 &&
                                height * 4 >= m_activePresentParams->BackBufferHeight && width != height;
        const bool offscreenScene = WorldSpaceCapture::offscreenScene() && m_parent->UseProgrammableVS() && sceneSized;
        if (WorldSpaceCapture::logChangingConstants() && m_loggedOffscreenTargets.size() < 32 &&
            m_loggedOffscreenTargets.insert((uint64_t(width) << 32) | height).second) {
          Logger::info(str::format("[OffscreenTarget] ", width, "x", height, " format ", pDesc->Format, " (back buffer ",
                                   m_activePresentParams->BackBufferWidth, "x", m_activePresentParams->BackBufferHeight, ") -> ",
                                   offscreenScene ? "ray traced as the scene" : "raster"));
        }
        if (!offscreenScene) {
          ONCE(Logger::info("[RTX-Compatibility-Info] Found a draw call to a non-primary, non-raytraced render target. Falling back to rasterization"));
          return { RtxGeometryStatus::Rasterized, false };
        }
        // Only depth-tested geometry makes a target the scene. A flat screen pass into a scene-sized target, such as a
        // fade or a copy, would otherwise let the next read of it inject before any scene geometry was drawn.
        if (d3d9State().renderStates[D3DRS_ZENABLE]) {
          m_offscreenSceneTarget = d3d9State().renderTargets[kRenderTargetIndex]->GetCommonTexture()->GetImage();
        }
      }
    }

    // Detect stencil shadow draws and ignore them
    // Conditions: passingthrough stencil is enabled with increment or decrement z-fail action
    if (d3d9State().renderStates[D3DRS_STENCILENABLE] == TRUE &&
        d3d9State().renderStates[D3DRS_STENCILFUNC] == D3DCMP_ALWAYS &&
        (d3d9State().renderStates[D3DRS_STENCILZFAIL] == D3DSTENCILOP_DECR || d3d9State().renderStates[D3DRS_STENCILZFAIL] == D3DSTENCILOP_INCR ||
         d3d9State().renderStates[D3DRS_STENCILZFAIL] == D3DSTENCILOP_DECRSAT || d3d9State().renderStates[D3DRS_STENCILZFAIL] == D3DSTENCILOP_INCRSAT) &&
        d3d9State().renderStates[D3DRS_ZWRITEENABLE] == FALSE) {
      ONCE(Logger::info("[RTX-Compatibility-Info] Skipped stencil shadow drawcall."));
      return { RtxGeometryStatus::Ignored, false };
    }

    if (m_parent->UseProgrammableVS()) {
      logUiTextureBindings(findAlbedoStage());
    }

    // Check UI only to the primary render target
    m_censusUi = false;
    if (isAutoUiDraw()) {
      autoTagTexture(autoCategoryTexture(), RtxOptions::uiTexturesObject(), "UI");
      m_censusUi = true;
      return { RtxGeometryStatus::Rasterized, true };
    }
    if (isRenderingUI()) {
      m_censusUi = true;
      return {
        RtxGeometryStatus::Rasterized,
        true, // UI rendering detected => trigger RTX injection
      };
    }

    // TODO(REMIX-760): Support reverse engineering pre-transformed vertices
    if (d3d9State().vertexDecl != nullptr) {
      if (d3d9State().vertexDecl->TestFlag(D3D9VertexDeclFlag::HasPositionT)) {
        if (preTransformedVerticesIsUI()) {
          return { RtxGeometryStatus::Rasterized, true };
        } else {
          ONCE(Logger::info("[RTX-Compatibility-Info] Skipped drawcall, using pre-transformed vertices which isn't currently supported."));
          return { RtxGeometryStatus::Rasterized, false };
        }
      }
    }

    if (worldSpaceCaptureEnabled() && WorldSpaceCapture::rasterizeBlendedEffects() && m_parent->UseProgrammableVS() &&
        d3d9State().vertexShader != nullptr && d3d9State().renderStates[D3DRS_ALPHABLENDENABLE] &&
        !d3d9State().renderStates[D3DRS_ZWRITEENABLE] && d3d9State().viewport.MinZ < RtxOptions::skyMinZThreshold() &&
        !checkBoundTextureCategory(RtxOptions::skyBoxTextures()) &&
        findCtabMatrix(d3d9State().vertexShader->GetCommonShader()->GetCtabConstants(), WorldSpaceCapture::worldToViewConstant()) == nullptr) {
      return { RtxGeometryStatus::Rasterized, false };
    }

    return { RtxGeometryStatus::RayTraced, false };
  }

  bool D3D9Rtx::checkBoundTextureCategory(const fast_unordered_set& textureCategory) const {
    const uint32_t usedSamplerMask = m_parent->m_psShaderMasks.samplerMask | m_parent->m_vsShaderMasks.samplerMask;
    const uint32_t usedTextureMask = m_parent->m_activeTextures & usedSamplerMask;
    for (uint32_t idx : bit::BitMask(usedTextureMask)) {
      if (!d3d9State().textures[idx]) {
        continue;
      }

      auto texture = GetCommonTexture(d3d9State().textures[idx]);

      const XXH64_hash_t texHash = texture->GetSampleView(false)->image()->getHash();
      if (textureCategory.find(texHash) != textureCategory.end()) {
        return true;
      }
    }

    return false;
  }

  bool D3D9Rtx::isRenderingUI() {
    if (!m_parent->UseProgrammableVS() && orthographicIsUI()) {
      // Here we assume drawcalls with an orthographic projection are UI calls (as this pattern is common, and we can't raytrace these objects).
      const bool isOrthographic = (d3d9State().transforms[GetTransformIndex(D3DTS_PROJECTION)][3][3] == 1.0f);
      const bool zWriteEnabled = d3d9State().renderStates[D3DRS_ZWRITEENABLE];
      if (isOrthographic && !zWriteEnabled) {
        return true;
      }
    }

    // Check if UI texture bound (same loop as checkBoundTextureCategory(), cached lookup).
    const uint32_t usedSamplerMask = m_parent->m_psShaderMasks.samplerMask | m_parent->m_vsShaderMasks.samplerMask;
    const uint32_t usedTextureMask = m_parent->m_activeTextures & usedSamplerMask;
    for (uint32_t idx : bit::BitMask(usedTextureMask)) {
      if (!d3d9State().textures[idx]) {
        continue;
      }
      const XXH64_hash_t texHash = GetCommonTexture(d3d9State().textures[idx])->GetSampleView(false)->image()->getHash();
      if (getTextureListInfo(texHash)->ui) {
        return true;
      }
    }
    return false;
  }

  // Caches the texture category lists per texture hash, rebuilt when any option value changes.
  const D3D9Rtx::TextureListInfo* D3D9Rtx::getTextureListInfo(const XXH64_hash_t& textureHash) {
    // Any option value change bumps the generation (after the new value is in place): rebuild lazily.
    const uint64_t generation = g_rtxOptionResolveGeneration.load(std::memory_order_acquire);
    if (generation != m_textureListCacheGeneration) {
      if (!m_textureListCache.empty()) {
        m_textureListCache.clear();
        perf::countD3D9(perf::D3D9Ctr::TexListCacheResets);
      }
      m_textureListCacheGeneration = generation;
    }

    auto it = m_textureListCache.find(textureHash);
    if (it != m_textureListCache.end()) {
      perf::countD3D9(perf::D3D9Ctr::TexListCacheHits);
      return &it->second;
    }
    perf::countD3D9(perf::D3D9Ctr::TexListCacheMisses);

    // Bounded: a game streaming unique textures forever cannot grow this without limit.
    if (m_textureListCache.size() >= kMaxTextureListCacheEntries) {
      m_textureListCache.clear();
    }

    TextureListInfo info;
    info.categories = DrawCallState::computeTextureListCategories(textureHash);
    if (lookupHash(RtxOptions::smoothNormalsTextures(), textureHash)) {
      info.categories.set(InstanceCategories::SmoothNormals);
    }
    info.lightmap = lookupHash(RtxOptions::lightmapTextures(), textureHash);
    info.ignoreBakedLighting = lookupHash(RtxOptions::ignoreBakedLightingTextures(), textureHash);
    info.ui = lookupHash(RtxOptions::uiTextures(), textureHash);
    info.rasterParticle = lookupHash(RtxOptions::rasterParticleTextures(), textureHash);
    info.pathTracedParticle = lookupHash(RtxOptions::pathTracedParticleTextures(), textureHash);
    return &m_textureListCache.emplace(textureHash, info).first->second;
  }

  XXH64_hash_t D3D9Rtx::buildGeometryHashMemoizationKey(const RasterGeometry& geoData,
                                                        const VertexContext vertexContext[caps::MaxStreams],
                                                        const IndexContext& indexContext,
                                                        const uint32_t startIndex,
                                                        const int vertexIndexOffset,
                                                        const uint32_t maxIndexValue) const {
    // Shader-capture draws are excluded outright. Their vertex positions are produced on the GPU
    // and their hash folds in vertex shader constants, neither of which passes through the CPU
    // write-lock that drives remixContentVersion - so a stale entry could not be detected.
    if (m_parent->UseProgrammableVS()) {
      return 0;
    }

    // Inline index data (DrawPrimitiveUP and friends) has no buffer object to version against.
    const bool isIndexed = indexContext.indexType != VK_INDEX_TYPE_NONE_KHR;
    if (isIndexed && indexContext.ibo == nullptr) {
      return 0;
    }

    XXH64_hash_t key = kEmptyHash;

    // The hash generation rule selects which components are computed at all, so a runtime change to
    // it must produce a different key.
    const uint32_t hashRule = RtxOptions::geometryHashGenerationRule().raw();
    key = XXH3_64bits_withSeed(&hashRule, sizeof(hashRule), key);

    for (uint32_t i = 0; i < caps::MaxStreams; i++) {
      const VertexContext& stream = vertexContext[i];

      // Every stream participates in the key, including inactive ones: a stream appearing or
      // disappearing between draws changes which bytes get hashed.
      struct {
        const void* vbo;
        uint64_t contentVersion;
        uint32_t offset;
        uint32_t stride;
        uint32_t canUseBuffer;
        uint32_t pad;  // explicit, so no indeterminate padding byte is hashed
      } streamKey = { stream.pVBO, stream.pVBO ? stream.pVBO->remixContentVersion : 0ull,
                      stream.offset, stream.stride, stream.canUseBuffer ? 1u : 0u, 0u };
      static_assert(sizeof(streamKey) == 32, "no implicit padding");

      // A stream backed by inline data rather than a buffer object cannot be versioned.
      if (stream.pVBO == nullptr && stream.stride != 0) {
        return 0;
      }

      key = XXH3_64bits_withSeed(&streamKey, sizeof(streamKey), key);
    }

    // The vertex declaration places the regions in the streams, and the first texture stage's texcoord index picks the
    // texcoord element (processVertices), so a draw of the same bytes with another of either hashes other data.
    const D3D9VertexDecl* decl = d3d9State().vertexDecl.ptr();
    struct {
      const void* ibo;
      uint64_t iboContentVersion;
      XXH64_hash_t declaration;
      uint32_t indexType;
      uint32_t startIndex;
      uint32_t indexCount;
      uint32_t vertexCount;
      uint32_t maxIndexValue;
      int32_t vertexIndexOffset;
      uint32_t topology;
      uint32_t texcoordIndex;
    } drawKey = { indexContext.ibo,
                  indexContext.ibo ? indexContext.ibo->remixContentVersion : 0ull,
                  decl != nullptr ? decl->GetRemixElementsHash() : 0ull,
                  (uint32_t) indexContext.indexType,
                  startIndex,
                  geoData.indexCount,
                  geoData.vertexCount,
                  maxIndexValue,
                  vertexIndexOffset,
                  (uint32_t) geoData.topology,
                  uint32_t(m_texcoordIndex) };
    static_assert(sizeof(drawKey) == 56, "no implicit padding");

    key = XXH3_64bits_withSeed(&drawKey, sizeof(drawKey), key);

    // 0 is the sentinel for "not eligible", so never hand it back as a real key.
    return key == 0 ? 1 : key;
  }

  PrepareDrawFlags D3D9Rtx::internalPrepareDraw(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext) {
    PrepareDrawFlags flags = 0;
    if (!prepareDrawHead(drawContext, flags)) {
      return flags;
    }
    return prepareDrawBody(indexContext, vertexContext, drawContext);
  }

  bool D3D9Rtx::prepareDrawHead(const DrawContext& drawContext, PrepareDrawFlags& flags) {
    m_activeDrawCallState.shaderMainFov = 0.f;
    ScopedCpuProfileZone();

    // Deferred lighting consumes scene buffers and must not trigger the HUD injection boundary.
    if (ShaderLights::replacePasses() && worldSpaceCaptureEnabled() && RtxOptions::enableRaytracing() &&
        m_worldSpaceHasCamera && isShaderLightPass()) {
      ++m_shaderLightPassesReplaced;
      flags = PrepareDrawFlag::Ignore;
      return false;
    }

    // rtx.worldSpaceCapture.logChangingConstants: draws into the offscreen scene target, before and after the injection.
    if ((m_injectedSceneTarget != nullptr || m_offscreenSceneTarget != nullptr) &&
        d3d9State().renderTargets[kRenderTargetIndex] != nullptr) {
      const D3D9CommonTexture* pBound = d3d9State().renderTargets[kRenderTargetIndex]->GetCommonTexture();
      const DxvkImage* pBoundImage = pBound != nullptr ? pBound->GetImage().ptr() : nullptr;
      if (m_injectedSceneTarget != nullptr && pBoundImage == m_injectedSceneTarget.ptr()) {
        ++m_sceneDrawsAfterInject;
      } else if (m_offscreenSceneTarget != nullptr && pBoundImage == m_offscreenSceneTarget.ptr()) {
        ++m_sceneDrawsBeforeInject;
      }
    }

    // RTX was injected => treat everything else as rasterized,
    // unless this draw targets a raytraced render target (e.g. render-to-texture
    // in games that draw UI before 3D content).
    if (m_rtxInjectTriggered) {
      traceDrawAfterInject();

      // Depth-tested geometry that reads the injected scene target while drawing into another scene-sized target shows
      // that the injected target was a prepass buffer, and the real scene follows.
      notePrepassRead(m_injectedSceneTarget);
      bool isRaytracedRenderTarget = false;
      if (RtxOptions::RaytracedRenderTarget::enable()) {
        D3D9CommonTexture* texture = GetCommonTexture(d3d9State().renderTargets[kRenderTargetIndex]->GetBaseTexture());
        if (texture && texture->GetImage() != nullptr && lookupHash(RtxOptions::raytracedRenderTargetTextures(), texture->GetImage()->getDescriptorHash())) {
          isRaytracedRenderTarget = true;
        }
      }
      if (!isRaytracedRenderTarget) {
        flags = RtxOptions::skipDrawCallsPostRTXInjection()
                ? PrepareDrawFlag::Ignore
                : PrepareDrawFlag::PreserveDrawCallAndItsState;
        return false;
      }
    }

    // The game reads the finished offscreen scene target, as its post effects and copy to the screen do, so the ray
    // traced image goes into it first. Other targets drawn in between, such as shadow maps, do not read it.
    if (m_offscreenSceneTarget != nullptr) {
      bool readsScene = false;
      for (uint32_t stage = 0; stage < caps::TextureStageCount && !readsScene; ++stage) {
        if (d3d9State().textures[stage] != nullptr) {
          const D3D9CommonTexture* pTexture = GetCommonTexture(d3d9State().textures[stage]);
          readsScene = pTexture != nullptr && pTexture->GetImage().ptr() == m_offscreenSceneTarget.ptr();
        }
      }
      const auto& renderStates = d3d9State().renderStates;
      const bool screenPass = renderStates[D3DRS_ZENABLE] == D3DZB_FALSE && !renderStates[D3DRS_ZWRITEENABLE];
      if (readsScene && !screenPass) {
        notePrepassRead(m_offscreenSceneTarget);
      }
      if (readsScene && screenPass && !isRecentPrepassShape(*m_offscreenSceneTarget)) {
        const VkExtent2D extent = d3d9State().renderTargets[kRenderTargetIndex] != nullptr
          ? d3d9State().renderTargets[kRenderTargetIndex]->GetSurfaceExtent() : VkExtent2D { 0, 0 };
        m_sceneInjectTrigger = str::format("a draw into ", extent.width, "x", extent.height, " reading the scene");
        m_injectedSceneTarget = m_offscreenSceneTarget;
        triggerInjectRTX(m_offscreenSceneTarget);
        m_rtxInjectTriggered = true;
        m_offscreenSceneTarget = nullptr;
        flags = PrepareDrawFlag::PreserveDrawCallAndItsState;
        return false;
      }
    }

    const auto [status, triggerRtxInjection] = makeDrawCallType(drawContext);

    // When raytracing is enabled we want to completely remove the ignored drawcalls from further processing as early as possible
    const PrepareDrawFlags prepareFlagsForIgnoredDraws = RtxOptions::enableRaytracing()
                                                         ? PrepareDrawFlag::Ignore
                                                         : PrepareDrawFlag::PreserveDrawCallAndItsState;

    if (status == RtxGeometryStatus::Ignored) {
      flags = prepareFlagsForIgnoredDraws;
      return false;
    }

    if (triggerRtxInjection) {
      // Bind all resources required for this drawcall to context first (i.e. render targets)
      m_parent->PrepareDraw(drawContext.PrimitiveType);

      // An offscreen scene target the game has drawn this frame and not read yet takes the ray traced image, also when
      // the boundary draw goes elsewhere, since the game copies that target to the screen later, over any earlier output.
      const bool drawsIntoScene = m_offscreenSceneTarget != nullptr;
      if (WorldSpaceCapture::logChangingConstants()) {
        const auto& renderStates = d3d9State().renderStates;
        m_sceneInjectTrigger = str::format("UI boundary vs=", std::hex,
          m_parent->UseProgrammableVS() ? d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash() : 0,
          " ps=", m_parent->UseProgrammablePS() ? d3d9State().pixelShader->GetCommonShader()->GetBytecodeHash() : 0,
          std::dec, " ztest=", renderStates[D3DRS_ZENABLE], " zwrite=", renderStates[D3DRS_ZWRITEENABLE]);
      }
      if (drawsIntoScene) {
        m_injectedSceneTarget = m_offscreenSceneTarget;
      }
      triggerInjectRTX(drawsIntoScene ? m_offscreenSceneTarget : nullptr);
      m_offscreenSceneTarget = nullptr;

      m_rtxInjectTriggered = true;
      flags = PrepareDrawFlag::PreserveDrawCallAndItsState;
      return false;
    }

    if (status == RtxGeometryStatus::Rasterized) {
      flags = PrepareDrawFlag::PreserveDrawCallAndItsState;
      return false;
    }
    return true;
  }

  PrepareDrawFlags D3D9Rtx::prepareDrawBody(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext) {
    ScopedCpuProfileZone();
    const PrepareDrawFlags prepareFlagsForIgnoredDraws = RtxOptions::enableRaytracing()
                                                         ? PrepareDrawFlag::Ignore
                                                         : PrepareDrawFlag::PreserveDrawCallAndItsState;

    m_forceGeometryCopy = RtxOptions::useBuffersDirectly() == false;
    m_forceGeometryCopy |= m_parent->GetOptions()->allowDiscard == false;

    // The packet we'll send to RtxContext with information about geometry
    RasterGeometry& geoData = m_activeDrawCallState.geometryData;
    geoData = {};
    m_activeDrawCallState.futureGeometryHashes = Future<GeometryHashes>();
    m_activeDrawCallState.futureBoundingBox = Future<AxisAlignedBoundingBox>();
    m_activeDrawCallState.futureSkinningData = Future<SkinningData>();
    geoData.cullMode = DecodeCullMode(D3DCULL(d3d9State().renderStates[D3DRS_CULLMODE]));
    geoData.frontFace = VK_FRONT_FACE_CLOCKWISE;
    geoData.topology = DecodeInputAssemblyState(drawContext.PrimitiveType).primitiveTopology;

    // This can be negative!! 64-bit, so adding the minimum index cannot wrap around (verticesInRange checks the sum).
    int64_t firstVertex = drawContext.BaseVertexIndex;

    // Process index buffer
    uint32_t minIndex = 0, maxIndex = 0;
    perf::ApiScope perfIndexScope { perf::Api::D3D9Index }; // [PerfApi] rtx.profile.detailedLogging
    if (indexContext.indexType != VK_INDEX_TYPE_NONE_KHR) {
      geoData.indexCount = GetVertexCount(drawContext.PrimitiveType, drawContext.PrimitiveCount);

      // D3D9 does not check the index range against the index buffer, and the copy below would read past it.
      const size_t indexStride = indexContext.indexType == VK_INDEX_TYPE_UINT16 ? 2 : 4;
      if ((size_t(drawContext.StartIndex) + geoData.indexCount) * indexStride > indexContext.indexBuffer.length) {
        ONCE(Logger::info("[RTX-Compatibility-Info] Rasterized a draw without ray tracing it: its index range reaches past its index buffer."));
        frontend::reportInput(*m_parent->GetDXVKDevice(), SceneInput::IndexRange);
        return PrepareDrawFlag::PreserveDrawCallAndItsState;
      }

      if (indexContext.indexType == VK_INDEX_TYPE_UINT16)
        geoData.indexBuffer = RasterBuffer(processIndexBuffer<uint16_t>(geoData.indexCount, drawContext.StartIndex, indexContext, minIndex, maxIndex), 0, 2, indexContext.indexType);
      else
        geoData.indexBuffer = RasterBuffer(processIndexBuffer<uint32_t>(geoData.indexCount, drawContext.StartIndex, indexContext, minIndex, maxIndex), 0, 4, indexContext.indexType);

      // Unlikely, but invalid
      if (maxIndex == minIndex) {
        ONCE(Logger::info("[RTX-Compatibility-Info] Skipped invalid drawcall, no triangles detected in index buffer."));
        return prepareFlagsForIgnoredDraws;
      }

      geoData.vertexCount = maxIndex - minIndex + 1;
      firstVertex += minIndex;
    } else {
      geoData.vertexCount = GetVertexCount(drawContext.PrimitiveType, drawContext.PrimitiveCount);
    }
    perfIndexScope.stop();

    if (geoData.vertexCount == 0) {
      ONCE(Logger::info("[RTX-Compatibility-Info] Skipped invalid drawcall, no vertices detected."));
      return prepareFlagsForIgnoredDraws;
    }

    if (RtxOptions::RaytracedRenderTarget::enable()) {
      // If this draw call has an RT texture bound
      if (m_activeDrawCallState.isUsingRaytracedRenderTarget) {
        // We validate this state below
        m_activeDrawCallState.isUsingRaytracedRenderTarget = false;
        // Try and find the has of the positions
        for (uint32_t i : bit::BitMask(m_parent->GetActiveRTTextures())) {
          D3D9CommonTexture* texture = GetCommonTexture(d3d9State().textures[i]);
          if (texture == nullptr || texture->GetImage() == nullptr) {
            continue;
          }
          auto hash = texture->GetImage()->getDescriptorHash();
          if (lookupHash(RtxOptions::raytracedRenderTargetTextures(), hash)) {
            // Mark this as a valid Raytraced Render Target draw call
            m_activeDrawCallState.isUsingRaytracedRenderTarget = true;
          }
        }
      }
    }

    m_activeDrawCallState.categories = 0;
    m_activeDrawCallState.materialData = {};
    m_rasterParticleDraw = false;

    // Fetch all the legacy state (colour modes, alpha test, etc...)
    setLegacyMaterialState(m_parent, m_parent->m_alphaSwizzleRTs & (1 << kRenderTargetIndex), m_activeDrawCallState.materialData);

    // Fetch fog state 
    setFogState(m_parent, m_activeDrawCallState.fogState);

    // Fetch all the render state and send it to rtx context (textures, transforms, etc.)
    {
      const perf::ApiScope perfTexturesScope { perf::Api::D3D9Textures }; // [PerfApi] rtx.profile.detailedLogging
      if (!processRenderState(worldSpaceCaptureEnabled() ? meshRangeKey(vertexContext, drawContext) : kEmptyHash)) {
        return prepareFlagsForIgnoredDraws;
      }
    }

    // With world-space capture on, a shader draw without a world-space plan would be un-projected through fixed-function
    // transforms the game never set. D3D9 draws it, and it is not ray traced.
    if (worldSpaceCaptureEnabled() && m_parent->UseProgrammableVS() && !m_worldSpaceDraw.active) {
      return WorldSpaceCapture::skipUnplannedDraws() ? prepareFlagsForIgnoredDraws : PrepareDrawFlag::PreserveDrawCallAndItsState;
    }

    // The path tracer casts the shadow such a blend draws.
    if (m_worldSpaceDraw.active && m_worldSpaceDraw.relativeMultiply) {
      ++m_relativeClipCounts.multiply;
      m_worldSpaceDraw = WorldSpaceCaptureDraw();
      return prepareFlagsForIgnoredDraws;
    }

    if (m_worldSpaceDraw.active && WorldSpaceCapture::autoDetect() && WorldSpaceCapture::skipRepeatPasses() &&
        d3d9State().pixelShader != nullptr && vertexContext[0].pVBO != nullptr) {
      // Multipass layouts can bind different vertex streams for the same index range.
      const uint64_t source = indexContext.ibo != nullptr ? reinterpret_cast<uint64_t>(indexContext.ibo)
        : reinterpret_cast<uint64_t>(vertexContext[0].pVBO);
      const uint64_t sourceVersion = indexContext.ibo != nullptr
        ? indexContext.ibo->remixContentVersion : vertexContext[0].pVBO->remixContentVersion;
      const uint64_t parts[] = { source, sourceVersion,
        uint64_t(indexContext.indexType), uint64_t(int64_t(drawContext.BaseVertexIndex)), drawContext.StartIndex,
        drawContext.PrimitiveCount, uint64_t(drawContext.PrimitiveType), worldSpacePlaceKey() };
      const XXH64_hash_t surfaceKey = XXH3_64bits(parts, sizeof(parts));
      auto& surface = m_shaderLightingSurfaces[surfaceKey];
      const auto& rs = d3d9State().renderStates;
      const auto& roles = d3d9State().pixelShader->GetCommonShader()->GetSamplerRoles();
      ShaderPassBlend blend = ShaderPassBlend::Other;
      if (!rs[D3DRS_ALPHABLENDENABLE]) {
        blend = ShaderPassBlend::Opaque;
      } else if (rs[D3DRS_BLENDOP] == D3DBLENDOP_ADD) {
        const auto src = rs[D3DRS_SRCBLEND];
        const auto dst = rs[D3DRS_DESTBLEND];
        if ((src == D3DBLEND_DESTCOLOR && (dst == D3DBLEND_ZERO || dst == D3DBLEND_SRCCOLOR)) ||
            (src == D3DBLEND_ZERO && dst == D3DBLEND_SRCCOLOR)) {
          blend = ShaderPassBlend::Modulate;
        } else if (dst == D3DBLEND_ONE) {
          blend = ShaderPassBlend::Additive;
        }
      }
      const auto action = surface.passes.observe(roles.normalMask != 0, roles.colorMask != 0, blend,
                                                rs[D3DRS_ZENABLE] != 0, rs[D3DRS_ZWRITEENABLE] != 0);
      if (action == ShaderPassAction::LightingOnly) {
        if (m_activeDrawCallState.materialData.normalTexture.isValid()) {
          surface.normal = m_activeDrawCallState.materialData.normalTexture;
        }
        ++m_shaderLightPassesReplaced;
        m_worldSpaceDraw = WorldSpaceCaptureDraw();
        return rs[D3DRS_ZWRITEENABLE] ? PrepareDrawFlag::PreserveDrawCallAndItsState : PrepareDrawFlag::Ignore;
      }
      if (action == ShaderPassAction::DiffuseMaterial) {
        auto& material = m_activeDrawCallState.materialData;
        material.blendMode.enableBlending = false;
        m_activeDrawCallState.zWriteEnable = true;
        if (!material.normalTexture.isValid() && surface.normal.isValid()) {
          material.normalTexture = surface.normal;
        }
        const auto texture = material.getColorTexture().getImageHash();
        if (getTextureListInfo(texture)->categories.isClear()) {
          m_activeDrawCallState.removeCategory(InstanceCategories::Particle);
          m_activeDrawCallState.removeCategory(InstanceCategories::DecalStatic);
        }
        ++m_shaderDiffusePassesPromoted;
      }
    }

    // A prepass that writes depth, normals or occlusion for the game's deferred lighting has no albedo, and the
    // draw's color pass covers the same surface.
    // rtx.worldSpaceCapture.autoDetect without albedo sampler names: a draw whose pixel shader reads no real texture.
    if (m_worldSpaceDraw.active && WorldSpaceCapture::skipAlbedoLessDraws() && isAlbedoLessShaderDraw()) {
      m_worldSpaceDraw = WorldSpaceCaptureDraw();
      return WorldSpaceCapture::skipUnplannedDraws() ? prepareFlagsForIgnoredDraws : PrepareDrawFlag::PreserveDrawCallAndItsState;
    }
    // Every instance of an instanced draw writes the same captured vertices, so the captured mesh would switch between
    // instances from frame to frame. The draw stays raster.
    if (m_worldSpaceDraw.active && m_parent->GetInstanceCount() > 1) {
      const uint64_t shader = d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash();
      if (m_worldSpaceInstancedShaders.size() < 64 && m_worldSpaceInstancedShaders.insert(shader).second) {
        Logger::info(str::format("[WorldSpaceCapture] vertex shader ", std::hex, shader, std::dec, " draws ",
                                 m_parent->GetInstanceCount(), " instances in one draw -> raster"));
        // rtx.worldSpaceCapture.logChangingConstants: what places the instances, for checking a new engine's layout.
        if (WorldSpaceCapture::logChangingConstants()) {
          std::string details;
          for (const DxsoCtab::Constant& constant : d3d9State().vertexShader->GetCommonShader()->GetCtabConstants()) {
            if (constant.isMatrix()) {
              const Matrix4 value = loadConstantMatrix(d3d9State().vsConsts, constant);
              details += str::format(" ", constant.name, " c", constant.registerIndex, "x", constant.registerCount,
                                     "=", value[0], ";", value[1], ";", value[2], ";", value[3]);
            }
          }
          details += " | patched:";
          for (const auto& [reg, value] : m_worldSpaceDraw.patches) {
            details += str::format(" c", reg, "=", value);
          }
          details += " | elements:";
          for (const auto& element : d3d9State().vertexDecl->GetElements()) {
            details += str::format(" s", element.Stream, "+", element.Offset, " usage ", uint32_t(element.Usage), "/",
                                   uint32_t(element.UsageIndex), " type ", uint32_t(element.Type), " freq 0x", std::hex,
                                   d3d9State().streamFreq[element.Stream], std::dec);
          }
          Logger::info(str::format("[WorldSpaceCapture] instanced vertex shader ", std::hex, shader, std::dec, ":", details));
        }
      }
      m_worldSpaceDraw = WorldSpaceCaptureDraw();
      return PrepareDrawFlag::PreserveDrawCallAndItsState;
    }
    if (m_worldSpaceDraw.active && WorldSpaceCapture::logChangingConstants()) {
      trackChangingConstants(vertexContext, drawContext);
    } else if (!WorldSpaceCapture::logChangingConstants() && !m_worldSpacePreviousConstants.empty()) {
      m_worldSpacePreviousConstants.clear();
    }

    // A later opaque pass of a mesh already ray traced this frame would add a second, coplanar copy of it. Instances at
    // another placement or with other bones are separate meshes and are all kept.
    if (m_worldSpaceDraw.active && WorldSpaceCapture::skipRepeatPasses()) {
      // Instances of one skinned model share a mesh range and differ only in their bones, which a shader keeps in its
      // largest constant array. Its first bones tell the instances apart and match across the passes of one instance.
      XXH64_hash_t boneKey = kEmptyHash;
      const DxsoCtab::Constant* pBones = nullptr;
      for (const DxsoCtab::Constant& constant : d3d9State().vertexShader->GetCommonShader()->GetCtabConstants()) {
        constexpr uint32_t kFloatRegisterSet = 2;
        if (constant.registerSet == kFloatRegisterSet && constant.registerCount > 4 &&
            (pBones == nullptr || constant.registerCount > pBones->registerCount)) {
          pBones = &constant;
        }
      }
      if (pBones != nullptr && pBones->registerIndex < caps::MaxFloatConstantsVS) {
        constexpr uint32_t kBoneRegisters = 12;
        const uint32_t count = std::min({ uint32_t(pBones->registerCount), kBoneRegisters,
                                          uint32_t(caps::MaxFloatConstantsVS) - uint32_t(pBones->registerIndex) });
        boneKey = XXH3_64bits(&d3d9State().vsConsts.fConsts[pBones->registerIndex], count * sizeof(Vector4));
      }
      const XXH64_hash_t rangeKey = meshRangeKey(vertexContext, drawContext);
      const uint64_t meshParts[3] = { rangeKey, worldSpacePlaceKey(), boneKey };
      const XXH64_hash_t meshKey = XXH3_64bits(meshParts, sizeof(meshParts));
      const auto& rs = d3d9State().renderStates;
      const bool normalLighting = WorldSpaceCapture::autoDetect() && d3d9State().pixelShader != nullptr &&
        d3d9State().pixelShader->GetCommonShader()->GetSamplerRoles().normalMask;
      const bool additive = rs[D3DRS_ALPHABLENDENABLE] && rs[D3DRS_DESTBLEND] == D3DBLEND_ONE;
      if (normalLighting && additive && !rs[D3DRS_ZWRITEENABLE] && m_worldSpaceSentMeshes.count(meshKey)) {
        ++m_shaderLightPassesReplaced;
        m_worldSpaceDraw = WorldSpaceCaptureDraw();
        return PrepareDrawFlag::Ignore;
      }
      // A later pass that writes no depth, or tests depth with less-equal or equal, layers onto the surface the first
      // pass placed, whether or not it blends. Its copy would share the triangles but not the shading normals.
      const bool depthRedraw = rs[D3DRS_ZFUNC] == D3DCMP_LESSEQUAL || rs[D3DRS_ZFUNC] == D3DCMP_EQUAL;
      const bool repeatPass = rs[D3DRS_ZWRITEENABLE] == 0 || depthRedraw;
      if (repeatPass && rangeKey != 0 && m_worldSpaceSentMeshes.count(meshKey) != 0) {
        m_worldSpaceDraw = WorldSpaceCaptureDraw();
        return PrepareDrawFlag::PreserveDrawCallAndItsState;
      }
      if (rangeKey != 0) {
        m_worldSpaceSentMeshes.insert(meshKey);
      }
    }

    // Max offseted index value within a buffer slice that geoData contains
    const uint32_t maxOffsetedIndex = maxIndex - minIndex;

    // A draw whose indices reach past its vertex buffers would read past them here and on the GPU, so it is not ray
    // traced. D3D9 draws it, so it stays a raster draw.
    if (!verticesInRange(vertexContext, firstVertex, geoData.vertexCount)) {
      ONCE(Logger::info("[RTX-Compatibility-Info] Rasterized a draw without ray tracing it: its indices reach past its vertex buffer."));
      frontend::reportInput(*m_parent->GetDXVKDevice(), SceneInput::VertexRange);
      return PrepareDrawFlag::PreserveDrawCallAndItsState;
    }
    const int vertexIndexOffset = int(firstVertex);

    // Copy all the vertices into a staging buffer.  Assign fields of the geoData structure.
    {
      const perf::ApiScope perfVerticesScope { perf::Api::D3D9Vertices }; // [PerfApi] rtx.profile.detailedLogging
      m_activeDrawCallState.dynamicSource = false; // set by processVertices
      m_preparedVertexOffset = vertexIndexOffset;
      processVertices(vertexContext, vertexIndexOffset, geoData);
    }

    perf::ApiScope perfHashScope { perf::Api::D3D9HashSchedule }; // [PerfApi] rtx.profile.detailedLogging

    // Identify every input this draw call's geometry hash is derived from, so an unchanged draw can
    // reuse the previous result instead of re-hashing identical bytes. Returns 0 when the draw is
    // not eligible, which forces the original full re-hash.
    const XXH64_hash_t geometryHashMemoizationKey =
      buildGeometryHashMemoizationKey(geoData, vertexContext, indexContext, drawContext.StartIndex,
                                      vertexIndexOffset, maxOffsetedIndex);

    m_activeDrawCallState.futureGeometryHashes = computeHash(geoData, maxOffsetedIndex, geometryHashMemoizationKey);
    m_activeDrawCallState.futureBoundingBox = computeAxisAlignedBoundingBox(geoData);
    
    // Process skinning data
    m_activeDrawCallState.futureSkinningData = processSkinning(geoData);

    // Hash material data
    m_activeDrawCallState.materialData.updateCachedHash();
    perfHashScope.stop();

    // For shader based drawcalls we also want to capture the vertex shader output
    const bool needVertexCapture = m_parent->UseProgrammableVS() && useVertexCapture();
    m_activeDrawCallState.vertexCaptured = needVertexCapture;
    // A vertex shader that samples textures can move vertices by texture contents the geometry hash does not cover.
    const bool vertexTextures = (m_parent->m_vsShaderMasks.samplerMask & m_parent->m_activeTextures) != 0;
    // A sampled render target is recreated by games at scene cuts with a texture hash equal to the old one, so an
    // unchanged description would keep a material that holds the released target, and its memory, alive.
    bool samplesRenderTarget = false;
    const uint32_t sampled = !m_worldSpaceDraw.active ? 0u
      : (m_parent->m_psShaderMasks.samplerMask | m_parent->m_vsShaderMasks.samplerMask) & m_parent->m_activeTextures;
    for (uint32_t stage : bit::BitMask(sampled)) {
      const D3D9CommonTexture* pTexture = d3d9State().textures[stage] != nullptr ? GetCommonTexture(d3d9State().textures[stage]) : nullptr;
      if (pTexture != nullptr && (pTexture->IsRenderTarget() || pTexture->IsDepthStencil())) {
        samplesRenderTarget = true;
        break;
      }
    }
    m_activeDrawCallState.worldSpaceCaptured = needVertexCapture && m_worldSpaceDraw.active && !m_worldSpaceDraw.patches.empty() &&
                                               !m_worldSpaceDraw.deferSubmission && !vertexTextures && !samplesRenderTarget;

    // rtx.rasterParticles.taggedParticles, rtx.rasterParticleTextures: without them no draw is looked at.
    const bool rasterParticlesActive = RtxOptions::enableAlphaBlend() &&
      tagged_particles::active(tagged_particles::modeFromOption(RtxRasterParticles::taggedParticles()),
                               RtxOptions::rasterParticleTextures().empty());
    tagged_particles::Reason rasterParticle = rasterParticlesActive ? rasterParticleReason() : tagged_particles::Reason::NotSelected;

    // A world-space capture whose inputs equal the last frame's would write the same vertices again, which the scene
    // already has: the capture and its replay are skipped, and the frontend keeps the scene's geometry.
    bool captureSkipped = false;
#if REMIX_D3D9_FRONTEND
    // The scene does not hold the vertices of a particle the raster pass draws, so those are captured every frame.
    if (m_activeDrawCallState.worldSpaceCaptured && rasterParticle != tagged_particles::Reason::None) {
      const XXH64_hash_t inputs = captureInputsKey(indexContext, vertexContext, drawContext);
      if (inputs != kEmptyHash) {
        const uint64_t slotParts[2] = { meshRangeKey(vertexContext, drawContext), d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash() };
        const XXH64_hash_t slot = XXH3_64bits(slotParts, sizeof(slotParts));
        const auto previous = m_captureInputsPrevious.find(slot);
        captureSkipped = previous != m_captureInputsPrevious.end() && previous->second == inputs;
        m_captureInputsCurrent[slot] = inputs;
        // The placement of a camera-relative draw does not tell where its lights stand.
        if (VertexColorLights::enable() && !m_worldSpaceDraw.eyeRelative) {
          scanVertexColorLights(slot, inputs, vertexContext, vertexIndexOffset);
        }
      }
    }
#endif
    m_activeDrawCallState.worldSpaceCaptureSkipped = captureSkipped;
    m_worldSpaceDraw.captureSkipped = captureSkipped;
    if (needVertexCapture && !captureSkipped) {
      const perf::ApiScope perfCaptureScope { perf::Api::D3D9VertexCapture }; // [PerfApi] rtx.profile.detailedLogging
      prepareVertexCapture(vertexIndexOffset);
    } else if (captureSkipped && m_worldSpaceDraw.active && !capturesOutputNormal(d3d9State().vertexShader->GetCommonShader())) {
      // A skipped capture keeps the scene's geometry, which must keep the categories its capture set. A category that
      // changes between frames makes the scene regenerate the mesh's normals.
      applyGeneratedNormalCategory();
    }

    m_activeDrawCallState.usesVertexShader = m_parent->UseProgrammableVS();
    m_activeDrawCallState.usesPixelShader = m_parent->UseProgrammablePS();

    if (m_activeDrawCallState.usesVertexShader) {
      m_activeDrawCallState.programmableVertexShaderInfo = d3d9State().vertexShader->GetCommonShader()->GetInfo();
    }
    
    if (m_activeDrawCallState.usesPixelShader) {
      m_activeDrawCallState.programmablePixelShaderInfo = d3d9State().pixelShader->GetCommonShader()->GetInfo();
    }
    
    m_activeDrawCallState.cameraType = translator::CameraClass::Unknown;
    m_activeDrawCallState.vertexBlend = !m_parent->UseProgrammableVS() && d3d9State().renderStates[D3DRS_VERTEXBLEND] != D3DVBF_DISABLE;
    m_activeDrawCallState.hasSkinningView = false;

    m_activeDrawCallState.minZ = std::clamp(d3d9State().viewport.MinZ, 0.0f, 1.0f);
    m_activeDrawCallState.maxZ = std::clamp(d3d9State().viewport.MaxZ, 0.0f, 1.0f);

    m_activeDrawCallState.zWriteEnable = d3d9State().renderStates[D3DRS_ZWRITEENABLE];
    m_activeDrawCallState.zEnable = d3d9State().renderStates[D3DRS_ZENABLE] == D3DZB_TRUE;
    
    // Now that the DrawCallState is complete, we can use heuristics for detection
    m_activeDrawCallState.setupCategoriesForHeuristics(m_seenCameraPositionsPrev.size(),
                                                       m_seenCameraPositions);

    if (rasterParticlesActive) {
      if (rasterParticle == tagged_particles::Reason::None) {
        const auto attribute = [](const RasterBuffer& buffer) {
          return buffer.defined() ? tagged_particles::Attribute { uint32_t(buffer.vertexFormat()), buffer.offsetFromSlice(), buffer.stride() }
                                  : tagged_particles::Attribute {};
        };
        if (m_activeDrawCallState.categories.test(InstanceCategories::Sky)) {
          rasterParticle = tagged_particles::Reason::Sky;
        } else if (m_activeDrawCallState.futureSkinningData.valid() || m_activeDrawCallState.vertexBlend) {
          rasterParticle = tagged_particles::Reason::Skinned;
        } else if (!tagged_particles::geometryReadable(uint32_t(geoData.topology), attribute(geoData.positionBuffer),
                                                       attribute(geoData.texcoordBuffer), attribute(geoData.color0Buffer))) {
          rasterParticle = tagged_particles::Reason::Geometry;
        }
      }
      m_rasterParticleDraw = rasterParticle == tagged_particles::Reason::None;
      // A draw nobody selected is no news.
      if (!m_rasterParticleDraw && rasterParticle != tagged_particles::Reason::NotSelected &&
          rasterParticle != tagged_particles::Reason::KeepPathTraced) {
        RtxRasterParticles::reportPathTraced(m_activeDrawCallState.getMaterialData().getColorTexture().getImageHash(), rasterParticle);
      }
    }

    if (RtxOptions::fogIgnoreSky() && m_activeDrawCallState.categories.test(InstanceCategories::Sky)) {
      m_activeDrawCallState.fogState.mode = frontend::FogMode::None;
    }

    // Ignore sky draw calls that are being drawn to a Raytraced Render Target
    // Raytraced Render Target scenes just use the same sky as the main scene, no need to duplicate them
    if (m_activeDrawCallState.isDrawingToRaytracedRenderTarget && m_activeDrawCallState.categories.test(InstanceCategories::Sky)) {
      return prepareFlagsForIgnoredDraws;
    }

#if REMIX_D3D9_FRONTEND
    if (m_worldSpaceDraw.active && m_worldSpaceDraw.deferSubmission) {
      if (m_activeDrawCallState.categories.test(InstanceCategories::Sky)) {
        m_worldSpaceDraw.deferSubmission = false;
      } else {
        m_worldSpaceDraw.deferredSerial = ++m_worldSpaceDeferredSerial;
        ++m_worldSpaceDeferredQueued;
      }
    }
#endif
    if (m_worldSpaceDraw.active && !m_worldSpaceDraw.deferSubmission &&
        !m_activeDrawCallState.categories.test(InstanceCategories::Sky) &&
        m_worldSpaceFrameCamera.resolved && !m_worldSpaceFrameCamera.committed) {
      m_worldSpaceFrameCamera.commit();
      m_worldSpaceCurrentCameraFrames += m_worldSpaceFrameCamera.current;
      m_worldSpacePreviousCameraFrames += !m_worldSpaceFrameCamera.current;
      if (!m_worldSpaceFrameCamera.current && WorldSpaceCapture::logChangingConstants() && m_worldSpacePreviousCameraFrames % 300 == 1) {
        const auto& rs = d3d9State().renderStates;
        const auto extent = d3d9State().renderTargets[kRenderTargetIndex]->GetSurfaceExtent();
        const uint64_t sourceParts[2] = { meshRangeKey(vertexContext, drawContext),
          d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash() };
        const auto source = XXH3_64bits(sourceParts, sizeof(sourceParts));
        Logger::info(str::format("[AutoCamera] first accepted capture retained previous reference: vs=", std::hex,
                                 d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash(), std::dec,
                                 " known=", m_worldSpaceMainCameraSources.count(source),
                                 " zwrite=", rs[D3DRS_ZWRITEENABLE], " blend=", rs[D3DRS_ALPHABLENDENABLE],
                                 " target=", extent.width, "x", extent.height));
      }
    }
    const bool preserveOriginalDraw = needVertexCapture;

    return
      PrepareDrawFlag::CommitToRayTracing |
      (m_activeDrawCallState.testCategoryFlags(CATEGORIES_REQUIRE_DRAW_CALL_STATE) ? PrepareDrawFlag::ApplyDrawState : 0) |
      (preserveOriginalDraw ? PrepareDrawFlag::PreserveDrawCallAndItsState : 0);
  }

#if REMIX_D3D9_FRONTEND
  ShaderCameraPose D3D9Rtx::pendingWorldCamera() const {
    if (m_worldSpaceFrameCamera.current) {
      return m_worldSpaceFrameCamera.camera;
    }
    const ShaderCameraPose* pCamera = &m_worldSpaceMainCamera;
    uint32_t mostDraws = 0;
    for (const auto& [key, camera] : m_worldSpaceFrameCameras) {
      if (camera.draws > mostDraws) {
        mostDraws = camera.draws;
        pCamera = &camera;
      }
    }
    return *pCamera;
  }

  void D3D9Rtx::flushWorldSpaceCaptures(RtxContext& ctx, const ShaderCameraPose& camera, bool feedCamera) {
    if (m_pendingWorldCaptures.empty()) {
      return;
    }
    if (feedCamera) {
      frontends::d3d9::applyDrawCamera(ctx, frontend::CameraView::Main, camera.worldToView, camera.viewToProjection, {});
    }
    for (auto& capture : m_pendingWorldCaptures) {
      const Matrix4 correction = shaderCaptureReferenceTransform(capture.reference, camera);
      auto& state = capture.state;
      auto& geometry = state.geometryData;
      if (correction != Matrix4() && geometry.positionBuffer.defined()) {
        // Captured normals already use the game's world basis. Only the provisional positions need correction.
        const auto& positions = geometry.positionBuffer;
        RaytraceGeometry corrected;
        corrected.vertexCount = geometry.vertexCount;
        corrected.positionBuffer = RaytraceBuffer(static_cast<const DxvkBufferSlice&>(positions), positions.offsetFromSlice(),
                                                  positions.stride(), positions.vertexFormat());
        ctx.getCommonObjects()->metaGeometryUtils().dispatchViewModelCorrection(&ctx, corrected, correction);
      }
      if (state.futureGeometryHashes.valid()) {
        auto hashes = state.futureGeometryHashes.get();
        const uint64_t stamp = XXH3_64bits_withSeed(&correction, sizeof(correction), capture.serial);
        hashes[HashComponents::VertexPosition] = XXH3_64bits_withSeed(&stamp, sizeof(stamp), hashes[HashComponents::VertexPosition]);
        hashes[HashComponents::VertexShader] = XXH3_64bits_withSeed(&stamp, sizeof(stamp), hashes[HashComponents::VertexShader]);
        hashes.precombine();
        state.futureGeometryHashes = Future<GeometryHashes>::ready(std::move(hashes));
      }
      state.transformData.worldToView = camera.worldToView;
      state.transformData.viewToProjection = camera.viewToProjection;
      state.transformData.objectToView = camera.worldToView * state.transformData.objectToWorld;
      m_frontend.commit(&ctx, capture.params, state, capture.mode, capture.handle);
      m_worldSpaceDeferredResolved.fetch_add(1, std::memory_order_relaxed);
    }
    m_pendingWorldCaptures.clear();
  }
#endif

  namespace {
    // A texture as [InjectTrace] names it: its size and format, and whether it holds the injected ray traced image.
    std::string describeTraceTexture(const D3D9CommonTexture* pTexture, const Rc<DxvkImage>& injected) {
      if (pTexture == nullptr) {
        return "none";
      }
      const D3D9_COMMON_TEXTURE_DESC* pDesc = pTexture->Desc();
      const bool scene = injected != nullptr && pTexture->GetImage() == injected;
      return str::format(pDesc->Width, "x", pDesc->Height, " ", pDesc->Format, scene ? " (scene, ray traced)" : "");
    }
  }

  void D3D9Rtx::notePrepassRead(const Rc<DxvkImage>& source) {
    if (!WorldSpaceCapture::offscreenScene() || source == nullptr || !d3d9State().renderStates[D3DRS_ZENABLE] ||
        d3d9State().renderTargets[kRenderTargetIndex] == nullptr) {
      return;
    }
    const D3D9CommonTexture* pTarget = d3d9State().renderTargets[kRenderTargetIndex]->GetCommonTexture();
    const bool otherSceneSized = pTarget != nullptr && pTarget->GetImage() != source &&
      pTarget->Desc()->Width * 4 >= m_activePresentParams->BackBufferWidth * 3 &&
      pTarget->Desc()->Height * 4 >= m_activePresentParams->BackBufferHeight;
    bool readsSource = false;
    for (uint32_t stage = 0; stage < caps::TextureStageCount && otherSceneSized && !readsSource; ++stage) {
      const D3D9CommonTexture* pTexture = d3d9State().textures[stage] != nullptr ? GetCommonTexture(d3d9State().textures[stage]) : nullptr;
      readsSource = pTexture != nullptr && pTexture->GetImage() == source;
    }
    if (!readsSource) {
      return;
    }
    const auto [entry, added] = m_prepassSceneShapes.insert_or_assign(sceneTargetShape(*source), m_d3d9FrameIndex);
    if (added) {
      Logger::info(str::format("[OffscreenInject] ", pTarget->Desc()->Width, "x", pTarget->Desc()->Height,
                               " scene drawn while reading a scene-sized target, whose shape is now treated as a prepass buffer"));
    }
  }

  bool D3D9Rtx::isRecentPrepassShape(const DxvkImage& image) const {
    // A couple of frames bridge the read that comes before the frame's own material pass confirms the pattern again.
    constexpr uint32_t kRecentFrames = 2;
    const auto found = m_prepassSceneShapes.find(sceneTargetShape(image));
    return found != m_prepassSceneShapes.end() && m_d3d9FrameIndex - found->second <= kRecentFrames;
  }

  void D3D9Rtx::traceStretchRect(const D3D9CommonTexture* pSource, const D3D9CommonTexture* pDest) {
    if (!WorldSpaceCapture::logChangingConstants() || m_injectTraceLines == 0 || m_injectedSceneTarget == nullptr) {
      return;
    }
    --m_injectTraceLines;
    Logger::info(str::format("[InjectTrace] frame ", m_d3d9FrameIndex, " StretchRect ", describeTraceTexture(pSource, m_injectedSceneTarget),
                             " -> ", describeTraceTexture(pDest, m_injectedSceneTarget)));
  }

  void D3D9Rtx::traceDrawAfterInject() {
    if (!WorldSpaceCapture::logChangingConstants() || m_injectTraceLines == 0 || m_injectedSceneTarget == nullptr) {
      return;
    }
    --m_injectTraceLines;
    const D3D9CommonTexture* pTarget = d3d9State().renderTargets[kRenderTargetIndex] != nullptr
      ? d3d9State().renderTargets[kRenderTargetIndex]->GetCommonTexture() : nullptr;
    std::string textures;
    for (uint32_t stage = 0; stage < 4; ++stage) {
      if (d3d9State().textures[stage] != nullptr) {
        textures += str::format(" s", stage, "=", describeTraceTexture(GetCommonTexture(d3d9State().textures[stage]), m_injectedSceneTarget));
      }
    }
    const auto& rs = d3d9State().renderStates;
    Logger::info(str::format("[InjectTrace] frame ", m_d3d9FrameIndex, " draw into ", describeTraceTexture(pTarget, m_injectedSceneTarget),
                             " vs=", std::hex, m_parent->UseProgrammableVS() ? d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash() : 0,
                             " ps=", m_parent->UseProgrammablePS() ? d3d9State().pixelShader->GetCommonShader()->GetBytecodeHash() : 0, std::dec,
                             " ztest=", rs[D3DRS_ZENABLE], " blend=", rs[D3DRS_ALPHABLENDENABLE] ? str::format(rs[D3DRS_SRCBLEND], "/", rs[D3DRS_DESTBLEND]) : std::string("off"),
                             " |", textures.empty() ? std::string(" no textures") : textures));
  }

  void D3D9Rtx::triggerInjectRTX(const Rc<DxvkImage>& targetImage) {
    // Flush any pending game and RTX work
    m_parent->Flush();

    // Send command to inject RTX
#if REMIX_D3D9_FRONTEND
    m_parent->EmitCs([cReflexFrameId = GetReflexFrameId(), this, batch = m_frontendApp.takeFrameBatch(),
                      camera = pendingWorldCamera(), feedCamera = !m_worldSpaceFrameCamera.committed,
                      cBound = sceneCommandsIssued(*m_parent->GetDXVKDevice()), cTarget = targetImage](DxvkContext* ctx) {
      flushWorldSpaceCaptures(*static_cast<RtxContext*>(ctx), camera, feedCamera);
      m_frontend.flush(static_cast<RtxContext*>(ctx), batch);
      static_cast<RtxContext*>(ctx)->setInjectionSceneCommandBound(cBound);
      static_cast<RtxContext*>(ctx)->injectRTX(cReflexFrameId, cTarget);
    });
#else
    m_parent->EmitCs([cReflexFrameId = GetReflexFrameId(), cBound = sceneCommandsIssued(*m_parent->GetDXVKDevice()),
                      cTarget = targetImage](DxvkContext* ctx) {
      static_cast<RtxContext*>(ctx)->setInjectionSceneCommandBound(cBound);
      static_cast<RtxContext*>(ctx)->injectRTX(cReflexFrameId, cTarget);
    });
#endif
  }

  void D3D9Rtx::CommitGeometryToRT(const DrawContext& drawContext) {
#if REMIX_D3D9_FRONTEND
    ScopedCpuProfileZone();
    const frontends::d3d9::Decision decision = std::exchange(m_frontendDecision, frontends::d3d9::Decision());
    if (decision.skip) {
      // Nothing is queued: the scene owns this object and nothing changed, or the frontend dropped the draw. The draw's
      // hash futures are dropped unread (the workers still run them and release their buffer references). Only the per-draw parts
      // are cleared: the rest of the state carries across draws (the clip plane is recomputed only when
      // DirtyClipPlanes is set), so resetting all of it lost an enabled user clip plane for every later draw.
      m_activeDrawCallState.geometryData = RasterGeometry();
      m_activeDrawCallState.futureGeometryHashes = Future<GeometryHashes>();
      m_activeDrawCallState.futureBoundingBox = Future<AxisAlignedBoundingBox>();
      m_activeDrawCallState.futureSkinningData = Future<SkinningData>();
      return;
    }
    const perf::ApiScope perfCommitScope { perf::Api::D3D9Commit }; // [PerfApi] rtx.profile.detailedLogging
    auto drawInfo = m_parent->GenerateDrawInfo(drawContext.PrimitiveType, drawContext.PrimitiveCount, m_parent->GetInstanceCount());

    DrawParameters params;
    params.instanceCount = drawInfo.instanceCount;
    params.vertexOffset = drawContext.BaseVertexIndex;
    params.firstIndex = drawContext.StartIndex;
    // DXVK overloads the vertexCount/indexCount in DrawInfo
    if (drawContext.Indexed) {
      params.indexCount = drawInfo.vertexCount; 
    } else {
      params.vertexCount = drawInfo.vertexCount;
    }

    submitActiveDrawCallState();

    // Without the world-space capture nothing is replayed, and the vertex capture slot keeps its binding.
    if (!worldSpaceCaptureEnabled()) {
      m_parent->EmitCs([params, this, mode = decision.mode, handle = decision.handle](DxvkContext* ctx) {
        assert(dynamic_cast<RtxContext*>(ctx));
        DrawCallState drawCallState;
        // DrawCallState has no move operations, so a plain pop would leave the draw's textures and buffers in the ring.
        if (m_drawCallStateQueue.popAndClear(drawCallState)) {
          m_frontend.commit(static_cast<RtxContext*>(ctx), params, drawCallState, mode, handle);
        }
      });
      return;
    }

    const bool deferWorldCapture = m_worldSpaceDraw.active && m_worldSpaceDraw.deferSubmission;
    const auto captureReference = m_worldSpaceDraw.reference;
    const auto captureSerial = m_worldSpaceDraw.deferredSerial;
    const bool cameraReady = m_worldSpaceFrameCamera.committed;
    const auto frameCamera = m_worldSpaceFrameCamera.camera;
    std::vector<std::pair<uint32_t, Vector4>> worldSpacePatches;
    DxvkBufferSlice capturedVertices;
    if (m_worldSpaceDraw.active) {
      // A skipped capture has nothing to replay into.
      if (!m_worldSpaceDraw.captureSkipped) {
        worldSpacePatches = std::move(m_worldSpaceDraw.patches);
      }
      capturedVertices = m_worldSpaceDraw.capturedVertices;
      m_worldSpaceDraw = WorldSpaceCaptureDraw();
    }

    m_parent->EmitCs([params, this, mode = decision.mode, handle = decision.handle,
                      deferWorldCapture, captureReference, captureSerial, cameraReady, frameCamera,
                      cWorldSpacePatches = std::move(worldSpacePatches), cCapturedVertices = capturedVertices,
                      cScratch = captureScratch()](DxvkContext* ctx) {
      assert(dynamic_cast<RtxContext*>(ctx));
      // The draw's own capture went to the scratch buffer. The replay binds the captured vertices and writes them with
      // the camera removed.
      if (!cWorldSpacePatches.empty()) {
        replayWorldSpaceCapture(*ctx, params, cWorldSpacePatches, cCapturedVertices);
      }
      // Every vertex shader writes its capture on every draw, so later raster draws write to the scratch buffer instead
      // of this draw's vertices.
      ctx->bindResourceBuffer(getVertexCaptureBufferSlot(), cScratch);
      DrawCallState drawCallState;
      // DrawCallState has no move operations, so a plain pop would leave the draw's textures and buffers in the ring.
      if (m_drawCallStateQueue.popAndClear(drawCallState)) {
        auto& rtx = *static_cast<RtxContext*>(ctx);
        if (deferWorldCapture) {
          m_pendingWorldCaptures.push_back({ params, std::move(drawCallState), mode, handle, captureReference, captureSerial });
        } else {
          if (cameraReady) {
            flushWorldSpaceCaptures(rtx, frameCamera, false);
          }
          m_frontend.commit(&rtx, params, drawCallState, mode, handle);
        }
      }
    });
#endif
  }

  void D3D9Rtx::submitActiveDrawCallState() {
    // We must be prepared for `push` failing here, this can happen, since we're pushing to a circular buffer, which 
    //  may not have room for new entries.  In such cases, we trust that the consumer thread will make space for us, and
    //  so we may just need to wait a little bit.
    while (!m_drawCallStateQueue.push(std::move(m_activeDrawCallState))) {
      perf::countD3D9(perf::D3D9Ctr::QueueFullSpins);
      Sleep(0);
    }
  }

  Future<SkinningData> D3D9Rtx::processSkinning(const RasterGeometry& geoData) {
    ScopedCpuProfileZone();

    if (m_parent->UseProgrammableVS()) {
      return Future<SkinningData>();
    }

    // Some games set vertex blend without enough data to actually do the blending, handle that logic below.

    const bool hasBlendWeight = geoData.blendWeightBuffer.defined();
    const bool hasBlendIndices = d3d9State().vertexDecl != nullptr ? d3d9State().vertexDecl->TestFlag(D3D9VertexDeclFlag::HasBlendIndices) : false;
    const bool indexedVertexBlend = hasBlendIndices && d3d9State().renderStates[D3DRS_INDEXEDVERTEXBLENDENABLE];

    if (d3d9State().renderStates[D3DRS_VERTEXBLEND] == D3DVBF_DISABLE) {
      return Future<SkinningData>();
    }

    if (d3d9State().renderStates[D3DRS_VERTEXBLEND] != D3DVBF_0WEIGHTS) {
      if (!hasBlendWeight) {
        return Future<SkinningData>();
      }
    } else if (!indexedVertexBlend) {
      return Future<SkinningData>();
    }

    // We actually have skinning data now, process it!

    uint32_t numBonesPerVertex = 0;
    switch (d3d9State().renderStates[D3DRS_VERTEXBLEND]) {
    case D3DVBF_0WEIGHTS: numBonesPerVertex = 1; break;
    case D3DVBF_1WEIGHTS: numBonesPerVertex = 2; break;
    case D3DVBF_2WEIGHTS: numBonesPerVertex = 3; break;
    case D3DVBF_3WEIGHTS: numBonesPerVertex = 4; break;
    }

    const uint32_t vertexCount = geoData.vertexCount;

    HashQuery blendIndices;
    // Analyze the vertex data and find the min and max bone indices used in this mesh.
    // The min index is used to detect a case when vertex blend is enabled but there is just one bone used in the mesh,
    // so we can drop the skinning pass. That is processed in DrawCallState::finalizeSkinningData.
    if (indexedVertexBlend && geoData.blendIndicesBuffer.defined()) {
      auto& buffer = geoData.blendIndicesBuffer;

      blendIndices.pBase = (uint8_t*) buffer.mapPtr(buffer.offsetFromSlice());
      blendIndices.elementSize = imageFormatInfo(buffer.vertexFormat())->elementSize;
      blendIndices.stride = buffer.stride();
      blendIndices.size = blendIndices.stride * vertexCount;
      blendIndices.ref = buffer.buffer().ptr();

      // Acquire prevents the staging allocator from re-using this memory
      blendIndices.ref->acquire(DxvkAccess::Read);
      // Make sure we hold on to this reference while the hashing is in flight
      blendIndices.ref->incRef();
    } else {
      blendIndices.ref = nullptr;
    }

    // Copy bones up to the max bone we have registered so far.
    const uint32_t maxBone = m_maxBone > 0 ? m_maxBone : 255;
    const uint32_t startBoneTransform = GetTransformIndex(D3DTS_WORLDMATRIX(0));

    const uint32_t nMat = maxBone + 1;
    SkinningMatrixPool::Staged bones = m_stagedBones.stageBones(d3d9State().transforms.data() + startBoneTransform, nMat);

    return m_pGeometryWorkers->ScheduleOrRun([bones = std::move(bones), nMat, blendIndices, numBonesPerVertex, vertexCount]()->SkinningData {
      ScopedCpuProfileZone();
      uint32_t numBones = numBonesPerVertex;

      int minBoneIndex = 0;
      if (blendIndices.ref) {
        const uint8_t* pBlendIndices = blendIndices.pBase;
        // Find out how many bone indices are specified for each vertex.
        // This is needed to find out the min bone index and ignore the padding zeroes.
        int maxBoneIndex = -1;
        if (!getMinMaxBoneIndices(pBlendIndices, blendIndices.stride, vertexCount, numBonesPerVertex, minBoneIndex, maxBoneIndex)) {
          minBoneIndex = 0;
          maxBoneIndex = 0;
        }
        numBones = maxBoneIndex + 1;

        // Release this memory back to the staging allocator
        blendIndices.ref->release(DxvkAccess::Read);
        blendIndices.ref->decRef();
      }

      // Pass bone data to RT back-end

      SkinningData skinningData;
      skinningData.pBoneMatrices.reserve(numBones);

      // Blend indices can name bones above the highest world matrix the game has set, which are not staged. Those
      // matrices are still at their initial identity in the D3D9 state.
      const Matrix4* const boneMatrices = bones.matrices();
      for (uint32_t n = 0; n < numBones; n++) {
        skinningData.pBoneMatrices.push_back(n < nMat ? boneMatrices[n] : Matrix4());
      }

      skinningData.minBoneIndex = minBoneIndex;
      skinningData.numBones = numBones;
      skinningData.numBonesPerVertex = numBonesPerVertex;
      skinningData.computeHash(); // Computes the hash and stores it in the skinningData itself

      return skinningData;
    });
  }

  bool D3D9Rtx::applyShaderAlphaTest(uint32_t colorStage) {
    auto& material = m_activeDrawCallState.materialData;
    if (!WorldSpaceCapture::alphaTestFromShader() || !material.alphaTestEnabled || !m_parent->UseProgrammablePS()) {
      return true;
    }
    const D3D9CommonShader* pShader = d3d9State().pixelShader->GetCommonShader();
    DxsoAlphaOutput alpha = pShader->GetCaptureInfo().analysis.alphaOutput;
    if (alpha.kind == DxsoAlphaOutput::Kind::Unknown && alpha.drawConstants.any()) {
      const float* pConstants = reinterpret_cast<const float*>(d3d9State().psConsts.fConsts);
      XXH64_hash_t key = pShader->GetBytecodeHash();
      for (uint32_t reg = 0; reg < caps::MaxFloatConstantsPS; ++reg) {
        if (alpha.drawConstants[reg]) {
          key = XXH3_64bits_withSeed(&pConstants[reg * 4], 4 * sizeof(float), key);
        }
      }
      auto found = m_alphaOutputs.find(key);
      if (found == m_alphaOutputs.end()) {
        // A fade constant can take a new value in every draw, so a full cache starts over.
        if (m_alphaOutputs.size() >= 4096) {
          m_alphaOutputs.clear();
        }
        found = m_alphaOutputs.emplace(key, pShader->AnalyzeAlphaOutput(pConstants, caps::MaxFloatConstantsPS)).first;
      }
      alpha = found->second;
    }

    // Ray tracing tests the color texture's alpha, so a test on another texture stays as it is.
    const DxsoAlphaTest original { material.alphaTestCompareOp, material.alphaTestReferenceValue };
    DxsoAlphaTest test = original;
    if ((alpha.kind == DxsoAlphaOutput::Kind::Texture && (alpha.sampler != colorStage || alpha.channel != 3)) ||
        !translateAlphaTest(alpha, test)) {
      return true;
    }
    if (WorldSpaceCapture::logChangingConstants() && m_loggedAlphaTests.size() < 200 &&
        m_loggedAlphaTests.insert(pShader->GetBytecodeHash()).second) {
      Logger::info(str::format("[WorldSpaceCapture] pixel shader ", std::hex, pShader->GetBytecodeHash(), std::dec,
                               " alpha test ", uint32_t(original.compareOp), "/", uint32_t(original.reference),
                               " becomes ", uint32_t(test.compareOp), "/", uint32_t(test.reference), " on the color texture"));
    }
    material.alphaTestEnabled = test.compareOp != VK_COMPARE_OP_ALWAYS;
    material.alphaTestCompareOp = test.compareOp;
    material.alphaTestReferenceValue = test.reference;
    return test.compareOp != VK_COMPARE_OP_NEVER;
  }

  void D3D9Rtx::applyMaterialColor() {
    if (WorldSpaceCapture::materialColorConstants().empty()) {
      if (m_worldSpaceDraw.active && WorldSpaceCapture::autoDetect() && d3d9State().pixelShader != nullptr) {
        const auto& base = d3d9State().pixelShader->GetCommonShader()->GetBaseColor(WorldSpaceCapture::recoverLitMaterials());
        if (base.valid && base.constant >= 0 && uint32_t(base.constant) < caps::MaxFloatConstantsPS) {
          const auto& color = d3d9State().psConsts.fConsts[base.constant];
          const auto channel = [](float value) { return uint32_t(std::clamp(value, 0.f, 1.f) * 255.f + 0.5f); };
          auto& material = m_activeDrawCallState.materialData;
          material.tFactor = 0xff000000u | (channel(color.x) << 16) | (channel(color.y) << 8) | channel(color.z);
          material.isTextureFactorBlend = true;
        }
      }
      return;
    }
    if (m_worldSpaceNames.materialColorSource != WorldSpaceCapture::materialColorConstants()) {
      m_worldSpaceNames.materialColorSource = WorldSpaceCapture::materialColorConstants();
      m_worldSpaceNames.materialColor = splitNameList(m_worldSpaceNames.materialColorSource);
    }
    static constexpr uint32_t kFloatRegisterSet = 2;
    const auto find = [](const D3D9CommonShader* pShader, const std::string& name) -> const DxsoCtab::Constant* {
      if (pShader == nullptr) {
        return nullptr;
      }
      for (const DxsoCtab::Constant& constant : pShader->GetCtabConstants()) {
        if (constant.registerSet == kFloatRegisterSet && constant.registerCount > 0 && constant.name == name) {
          return &constant;
        }
      }
      return nullptr;
    };
    const D3D9CommonShader* pPixelShader = d3d9State().pixelShader != nullptr ? d3d9State().pixelShader->GetCommonShader() : nullptr;
    const D3D9CommonShader* pVertexShader = d3d9State().vertexShader != nullptr ? d3d9State().vertexShader->GetCommonShader() : nullptr;
    const XXH64_hash_t pixelShaderHash = pPixelShader != nullptr ? pPixelShader->GetBytecodeHash() : 0;
    const bool log = WorldSpaceCapture::logChangingConstants() && m_loggedMaterialColorShaders.size() < 256 &&
                     m_loggedMaterialColorShaders.insert(pixelShaderHash).second;
    for (const std::string& name : m_worldSpaceNames.materialColor) {
      Vector4 color;
      const char* source = nullptr;
      if (const DxsoCtab::Constant* pConstant = find(pPixelShader, name); pConstant != nullptr && pConstant->registerIndex < caps::MaxFloatConstantsPS) {
        color = d3d9State().psConsts.fConsts[pConstant->registerIndex];
        source = "ps";
      } else if (const DxsoCtab::Constant* pConstant = find(pVertexShader, name); pConstant != nullptr && pConstant->registerIndex < caps::MaxFloatConstantsVS) {
        color = d3d9State().vsConsts.fConsts[pConstant->registerIndex];
        source = "vs";
      } else {
        continue;
      }
      if (log) {
        Logger::info(str::format("[MaterialColor] pixel shader ", std::hex, pixelShaderHash, std::dec, ": ", name, " from ", source,
                                 " = ", color.x, ",", color.y, ",", color.z, ",", color.w));
      }
      const auto channel = [](float value) { return uint32_t(std::clamp(value, 0.f, 1.f) * 255.f + 0.5f); };
      LegacyMaterialData& material = m_activeDrawCallState.materialData;
      material.tFactor = (0xffu << 24) | (channel(color.x) << 16) | (channel(color.y) << 8) | channel(color.z);
      material.isTextureFactorBlend = true;
      return;
    }
    if (log) {
      std::string names;
      for (const D3D9CommonShader* pShader : { pPixelShader, pVertexShader }) {
        if (pShader == nullptr) {
          continue;
        }
        for (const DxsoCtab::Constant& constant : pShader->GetCtabConstants()) {
          if (constant.registerSet == kFloatRegisterSet && constant.name.find("diffuse") != std::string::npos) {
            names += str::format(" ", pShader == pPixelShader ? "ps:" : "vs:", constant.name, "@c", constant.registerIndex, "x", constant.registerCount);
          }
        }
      }
      Logger::info(str::format("[MaterialColor] pixel shader ", std::hex, pixelShaderHash, std::dec, ": none found | diffuse-like constants:",
                               names.empty() ? std::string(" none") : names));
    }
  }

  bool D3D9Rtx::isAlbedoLessShaderDraw() {
    if (d3d9State().pixelShader == nullptr) {
      return false;
    }
    if (WorldSpaceCapture::albedoSamplers().empty()) {
      const D3D9CommonShader* pShader = d3d9State().pixelShader->GetCommonShader();
      const auto roles = pShader->GetSamplerRoles();
      const auto& base = pShader->GetBaseColor(WorldSpaceCapture::recoverLitMaterials());

      // A blended layer whose color comes only from masks, cube maps or the rendered screen is a lighting,
      // reflection or screen-space pass over a surface, not a surface of its own.
      if (WorldSpaceCapture::autoDetect() && roles.analyzed && d3d9State().renderStates[D3DRS_ALPHABLENDENABLE]) {
        bool surfaceColor = false;
        const uint32_t colorSamplers = roles.colorMask & pShader->GetShaderMask().samplerMask;
        for (uint32_t stage = 0; stage < caps::TextureStageCount; ++stage) {
          if ((colorSamplers & (1u << stage)) == 0 || d3d9State().textures[stage] == nullptr) {
            continue;
          }
          D3D9CommonTexture* pTexture = GetCommonTexture(d3d9State().textures[stage]);
          if (pTexture->IsRenderTarget() || pTexture->IsDepthStencil()) {
            return true;
          }
          surfaceColor |= pTexture->GetType() == D3DRTYPE_TEXTURE;
        }
        if (!surfaceColor && !(base.valid && base.sampler < 0)) {
          return true;
        }
      }

      if (WorldSpaceCapture::autoDetect() && base.valid && base.sampler < 0) { return false; }
      return WorldSpaceCapture::autoDetect() && findAutoAlbedoStage() == kNoAlbedoStage;
    }
    findAlbedoStage();
    return m_albedoLessShaders.count(d3d9State().pixelShader->GetCommonShader()->GetBytecodeHash()) != 0;
  }

  uint32_t D3D9Rtx::findAutoAlbedoStage() const {
    if (!WorldSpaceCapture::autoDetect() || d3d9State().pixelShader == nullptr) {
      return kNoAlbedoStage;
    }
    const auto* pShader = d3d9State().pixelShader->GetCommonShader();
    const auto& base = pShader->GetBaseColor(WorldSpaceCapture::recoverLitMaterials());
    if (base.valid) {
      if (base.sampler < 0) { return kNoAlbedoStage; }
      auto* pTexture = GetCommonTexture(d3d9State().textures[base.sampler]);
      if (pTexture != nullptr && pTexture->GetType() == D3DRTYPE_TEXTURE && !pTexture->IsRenderTarget() && !pTexture->IsDepthStencil()) {
        return uint32_t(base.sampler);
      }
    }
    const auto roles = pShader->GetSamplerRoles();
    const uint32_t samplers = pShader->GetShaderMask().samplerMask & ~roles.normalMask;
    // Proven color inputs include small constant-color textures. Cubemaps cannot supply a 2D diffuse material.
    for (uint32_t pass = 0; pass < 2; ++pass) {
      const uint32_t candidates = pass == 0 ? samplers & roles.colorMask : samplers & ~roles.colorMask;
      for (uint32_t stage = 0; stage < caps::TextureStageCount; ++stage) {
        if ((candidates & (1u << stage)) == 0 || d3d9State().textures[stage] == nullptr) {
          continue;
        }
        D3D9CommonTexture* pTexture = GetCommonTexture(d3d9State().textures[stage]);
        if (pTexture != nullptr && pTexture->GetType() == D3DRTYPE_TEXTURE && !pTexture->IsRenderTarget() && !pTexture->IsDepthStencil() &&
            (pass == 0 || (pTexture->Desc()->Width > 4 && pTexture->Desc()->Height > 4))) {
          return stage;
        }
      }
    }
    return kNoAlbedoStage;
  }

  uint32_t D3D9Rtx::findAlbedoStage() {
    if (WorldSpaceCapture::albedoSamplers().empty() || d3d9State().pixelShader == nullptr) {
      return findAutoAlbedoStage();
    }
    if (m_worldSpaceNames.albedoSource != WorldSpaceCapture::albedoSamplers()) {
      m_worldSpaceNames.albedoSource = WorldSpaceCapture::albedoSamplers();
      m_worldSpaceNames.albedo = splitNameList(m_worldSpaceNames.albedoSource);
      m_albedoStages.clear();
      m_albedoLessShaders.clear();
    }
    const D3D9CommonShader* pShader = d3d9State().pixelShader->GetCommonShader();
    const auto cached = m_albedoStages.find(pShader->GetBytecodeHash());
    if (cached != m_albedoStages.end()) {
      return cached->second;
    }
    constexpr uint32_t kSamplerRegisterSet = 3;
    uint32_t stage = kNoAlbedoStage;
    const std::vector<DxsoCtab::Constant>& ctab = pShader->GetCtabConstants();
    for (const std::string& name : m_worldSpaceNames.albedo) {
      const auto found = std::find_if(ctab.begin(), ctab.end(), [&](const DxsoCtab::Constant& constant) {
        return constant.registerSet == kSamplerRegisterSet && constant.name == name && constant.registerIndex < caps::TextureStageCount;
      });
      if (found != ctab.end()) {
        stage = found->registerIndex;
        break;
      }
    }
    m_albedoStages.emplace(pShader->GetBytecodeHash(), stage);

    std::string samplers;
    for (const DxsoCtab::Constant& constant : ctab) {
      if (constant.registerSet == kSamplerRegisterSet) {
        samplers += str::format(" ", constant.name, "=s", constant.registerIndex);
      }
    }
    if (stage == kNoAlbedoStage && !samplers.empty()) {
      m_albedoLessShaders.insert(pShader->GetBytecodeHash());
    }
    Logger::info(str::format("[WorldSpaceCapture] pixel shader ", std::hex, pShader->GetBytecodeHash(), std::dec, ": albedo ",
                             stage != kNoAlbedoStage ? str::format("s", stage) : std::string("none"), " | samplers:",
                             samplers.empty() ? std::string(" none") : samplers));
    return stage;
  }

  D3D9Rtx::PbrStages D3D9Rtx::findPbrStages() {
    if ((WorldSpaceCapture::normalSamplers().empty() && WorldSpaceCapture::glossSamplers().empty() &&
         WorldSpaceCapture::emissiveSamplers().empty()) || d3d9State().pixelShader == nullptr) {
      return PbrStages {};
    }
    if (m_worldSpaceNames.normalSource != WorldSpaceCapture::normalSamplers() ||
        m_worldSpaceNames.glossSource != WorldSpaceCapture::glossSamplers() ||
        m_worldSpaceNames.emissiveSource != WorldSpaceCapture::emissiveSamplers()) {
      m_worldSpaceNames.normalSource = WorldSpaceCapture::normalSamplers();
      m_worldSpaceNames.normal = splitNameList(m_worldSpaceNames.normalSource);
      m_worldSpaceNames.glossSource = WorldSpaceCapture::glossSamplers();
      m_worldSpaceNames.gloss = splitNameList(m_worldSpaceNames.glossSource);
      m_worldSpaceNames.emissiveSource = WorldSpaceCapture::emissiveSamplers();
      m_worldSpaceNames.emissive = splitNameList(m_worldSpaceNames.emissiveSource);
      m_pbrStages.clear();
    }
    const D3D9CommonShader* pShader = d3d9State().pixelShader->GetCommonShader();
    const auto cached = m_pbrStages.find(pShader->GetBytecodeHash());
    if (cached != m_pbrStages.end()) {
      return cached->second;
    }
    PbrStages stages;
    stages.normal = findSamplerStage(pShader->GetCtabConstants(), m_worldSpaceNames.normal);
    stages.gloss = findSamplerStage(pShader->GetCtabConstants(), m_worldSpaceNames.gloss);
    stages.emissive = findSamplerStage(pShader->GetCtabConstants(), m_worldSpaceNames.emissive);
    m_pbrStages.emplace(pShader->GetBytecodeHash(), stages);
    return stages;
  }

  void D3D9Rtx::scanVertexColorLights(XXH64_hash_t slot, XXH64_hash_t inputs, const VertexContext vertexContext[caps::MaxStreams],
                                      int vertexIndexOffset) {
    // Settings that change what a scan gathers start the grid over.
    const float threshold = VertexColorLights::threshold();
    const float minWarmth = VertexColorLights::minWarmth();
    const float cellSize = std::max(VertexColorLights::cellSize(), 0.01f);
    const std::string& worldConstant = VertexColorLights::worldMatrixRegister();
    const float settingParts[3] = { threshold, minWarmth, cellSize };
    const XXH64_hash_t settings = XXH3_64bits_withSeed(worldConstant.data(), worldConstant.size(),
                                                       XXH3_64bits(settingParts, sizeof(settingParts)));
    if (settings != m_vertexLightSettings) {
      m_vertexLightSettings = settings;
      m_vertexLightCells.clear();
      m_vertexLightScanned.clear();
      m_vertexLightSlotScans.clear();
      m_vertexLightsDirty = true;
    }

    // A slot scanned with many inputs moves or animates, and its light would smear along its path.
    constexpr uint32_t kMaxScansPerSlot = 3;
    if (m_vertexLightScanned.count(inputs) || m_vertexLightSlotScans[slot] >= kMaxScansPerSlot) {
      return;
    }
    if (m_vertexLightScanned.size() > 1u << 20) {
      return;
    }
    m_vertexLightScanned.insert(inputs);
    ++m_vertexLightSlotScans[slot];

    const D3DVERTEXELEMENT9* pPosition = nullptr;
    const D3DVERTEXELEMENT9* pColor = nullptr;
    for (const auto& element : d3d9State().vertexDecl->GetElements()) {
      if (element.Stream >= caps::MaxStreams) {
        continue;
      }
      // The lowest usage index of each wins.
      if (element.Usage == D3DDECLUSAGE_POSITION && (pPosition == nullptr || element.UsageIndex < pPosition->UsageIndex)) {
        pPosition = &element;
      } else if (element.Usage == D3DDECLUSAGE_COLOR && (pColor == nullptr || element.UsageIndex < pColor->UsageIndex)) {
        pColor = &element;
      } else if (element.Usage == D3DDECLUSAGE_BLENDINDICES) {
        ++m_vertexLightSkippedSkinned;  // Skinned meshes move.
        return;
      }
    }
    const XXH64_hash_t shaderHash = d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash();
    uint32_t& shaderLogs = m_vertexLightShaderLogs[shaderHash];
    const bool logScan = WorldSpaceCapture::logChangingConstants() && shaderLogs < 4 && m_vertexLightShaderLogs.size() <= 64;
    if (pPosition == nullptr || pColor == nullptr) {
      ++m_vertexLightSkippedUncolored;
      if (logScan) {
        ++shaderLogs;
        std::string elements;
        for (const auto& element : d3d9State().vertexDecl->GetElements()) {
          elements += str::format(" usage ", uint32_t(element.Usage), "/", uint32_t(element.UsageIndex), " type ", uint32_t(element.Type), ";");
        }
        Logger::info(str::format("[VertexColorLights] no position or color in VS 0x", std::hex, shaderHash, std::dec, ":", elements));
      }
      return;
    }
    const bool positionSupported = pPosition->Type == D3DDECLTYPE_FLOAT3 || pPosition->Type == D3DDECLTYPE_FLOAT4;
    const bool colorSupported = pColor->Type == D3DDECLTYPE_D3DCOLOR || pColor->Type == D3DDECLTYPE_UBYTE4N ||
                                pColor->Type == D3DDECLTYPE_FLOAT4 || pColor->Type == D3DDECLTYPE_FLOAT3;
    if (!positionSupported || !colorSupported) {
      if (m_vertexLightUnsupportedLogs < 8) {
        ++m_vertexLightUnsupportedLogs;
        Logger::info(str::format("[VertexColorLights] skipped a draw: position type ", uint32_t(pPosition->Type),
                                 ", color type ", uint32_t(pColor->Type), " are not read"));
      }
      return;
    }

    // The world matrix: the named register's rows, else the placement the capture found.
    Matrix4 objectToWorld = m_worldSpaceDraw.placement;
    if (!worldConstant.empty() && (worldConstant[0] == 'c' || worldConstant[0] == 'C')) {
      const uint32_t reg = uint32_t(std::atoi(worldConstant.c_str() + 1));
      if (reg + 3 <= caps::MaxFloatConstantsVS) {
        const Vector4* pRows = &d3d9State().vsConsts.fConsts[reg];
        // Shaders that use the register for something else can hold rows that place nothing.
        const bool placesVertices = length(pRows[0].xyz()) > 1e-4f && length(pRows[1].xyz()) > 1e-4f && length(pRows[2].xyz()) > 1e-4f;
        if (placesVertices) {
          // Matrix4 is column-major: element [column][row].
          objectToWorld = Matrix4();
          for (uint32_t row = 0; row < 3; ++row) {
            for (uint32_t column = 0; column < 4; ++column) {
              objectToWorld[column][row] = pRows[row][column];
            }
          }
        }
      }
    }

    const uint32_t vertexCount = m_activeDrawCallState.getGeometryData().vertexCount;
    const auto streamBase = [&](const D3DVERTEXELEMENT9& element, VkDeviceSize elementSize, const uint8_t*& pBase, uint32_t& stride) {
      const VertexContext& stream = vertexContext[element.Stream];
      if (stream.mappedSlice.mapPtr == nullptr || stream.stride == 0) {
        return false;
      }
      const int64_t start = int64_t(stream.offset) + int64_t(stream.stride) * vertexIndexOffset + element.Offset;
      const int64_t end = start + int64_t(stream.stride) * (int64_t(vertexCount) - 1) + int64_t(elementSize);
      if (start < 0 || vertexCount == 0 || end > int64_t(stream.mappedSlice.length)) {
        return false;
      }
      pBase = static_cast<const uint8_t*>(stream.mappedSlice.mapPtr) + start;
      stride = stream.stride;
      return true;
    };
    const uint8_t* pPositions = nullptr;
    const uint8_t* pColors = nullptr;
    uint32_t positionStride = 0;
    uint32_t colorStride = 0;
    const VkDeviceSize colorSize = pColor->Type == D3DDECLTYPE_FLOAT4 ? 16 : pColor->Type == D3DDECLTYPE_FLOAT3 ? 12 : 4;
    if (!streamBase(*pPosition, 12, pPositions, positionStride) || !streamBase(*pColor, colorSize, pColors, colorStride)) {
      return;
    }

    float colorScale = 1.f;
    const std::string& scaleConstant = VertexColorLights::colorScaleConstant();
    if (!scaleConstant.empty() && (scaleConstant[0] == 'c' || scaleConstant[0] == 'C')) {
      const uint32_t reg = uint32_t(std::atoi(scaleConstant.c_str() + 1));
      if (reg < caps::MaxFloatConstantsVS) {
        colorScale = d3d9State().vsConsts.fConsts[reg].x;
      }
    }
    // Shaders that use the register for something else can hold any value there.
    if (!std::isfinite(colorScale) || colorScale <= 0.f || colorScale > 16.f) {
      colorScale = 1.f;
    }

    uint32_t lit = 0;
    float maxPeak = 0.f;
    float maxWarmth = -1.f;
    Vector3 brightest;
    for (uint32_t i = 0; i < vertexCount; ++i) {
      Vector3 color;
      const uint8_t* pC = pColors + size_t(i) * colorStride;
      if (pColor->Type == D3DDECLTYPE_D3DCOLOR) {
        color = Vector3(pC[2], pC[1], pC[0]) * (1.f / 255.f);
      } else if (pColor->Type == D3DDECLTYPE_UBYTE4N) {
        color = Vector3(pC[0], pC[1], pC[2]) * (1.f / 255.f);
      } else {
        std::memcpy(&color, pC, sizeof(color));
      }
      color *= colorScale;
      const float peak = std::max({ color.x, color.y, color.z });
      if (peak > maxPeak) {
        maxPeak = peak;
        brightest = color;
      }
      maxWarmth = std::max(maxWarmth, color.x - color.z);
      if (peak < threshold || color.x - color.z < minWarmth) {
        continue;
      }
      Vector3 position;
      std::memcpy(&position, pPositions + size_t(i) * positionStride, sizeof(position));
      const Vector4 world = objectToWorld * Vector4(position, 1.f);
      if (!std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z)) {
        continue;
      }
      const int64_t cx = int64_t(std::floor(world.x / cellSize));
      const int64_t cy = int64_t(std::floor(world.y / cellSize));
      const int64_t cz = int64_t(std::floor(world.z / cellSize));
      const uint64_t key = (uint64_t(cx & 0x1FFFFF) << 42) | (uint64_t(cy & 0x1FFFFF) << 21) | uint64_t(cz & 0x1FFFFF);
      VertexLightCell& cell = m_vertexLightCells[key];
      const float weight = peak - threshold + 0.05f;
      cell.position += world.xyz() * weight;
      cell.color += color * weight;
      cell.weight += weight;
      ++cell.vertices;
      ++lit;
    }
    if (lit) {
      m_vertexLightsDirty = true;
    }
    if (logScan) {
      ++shaderLogs;
      Logger::info(str::format("[VertexColorLights] scan VS 0x", std::hex, shaderHash, std::dec, ": ", vertexCount,
                               " vertices, color usage index ", uint32_t(pColor->UsageIndex), " type ", uint32_t(pColor->Type), ", scale ", colorScale,
                               ", brightest (", brightest.x, ", ", brightest.y, ", ", brightest.z, "), max warmth ", maxWarmth,
                               ", lit ", lit, ", world origin (", objectToWorld[3].x, ", ", objectToWorld[3].y, ", ", objectToWorld[3].z, ")"));
    }
  }

  void D3D9Rtx::submitVertexColorLights() {
    if (!VertexColorLights::enable()) {
      return;
    }
    const float buildParts[3] = { VertexColorLights::minVertices(), VertexColorLights::range(), VertexColorLights::intensity() };
    const XXH64_hash_t build = XXH3_64bits(buildParts, sizeof(buildParts));
    if (build != m_vertexLightBuild) {
      m_vertexLightBuild = build;
      m_vertexLightsDirty = true;
    }

    if (m_vertexLightsDirty) {
      m_vertexLightsDirty = false;
      const auto unpack = [](uint64_t key, int64_t axis) {
        const int64_t value = int64_t((key >> (42 - 21 * axis)) & 0x1FFFFF);
        return value >= (1 << 20) ? value - (1 << 21) : value;
      };
      const auto pack = [](int64_t x, int64_t y, int64_t z) {
        return (uint64_t(x & 0x1FFFFF) << 42) | (uint64_t(y & 0x1FFFFF) << 21) | uint64_t(z & 0x1FFFFF);
      };

      // Each cell that outweighs its 26 neighbors becomes one light.
      std::vector<std::pair<float, const VertexLightCell*>> peaks;
      for (const auto& [key, cell] : m_vertexLightCells) {
        if (float(cell.vertices) < VertexColorLights::minVertices()) {
          continue;
        }
        const int64_t x = unpack(key, 0);
        const int64_t y = unpack(key, 1);
        const int64_t z = unpack(key, 2);
        bool peak = true;
        for (int64_t dx = -1; dx <= 1 && peak; ++dx) {
          for (int64_t dy = -1; dy <= 1 && peak; ++dy) {
            for (int64_t dz = -1; dz <= 1 && peak; ++dz) {
              if (dx == 0 && dy == 0 && dz == 0) {
                continue;
              }
              const uint64_t neighborKey = pack(x + dx, y + dy, z + dz);
              const auto neighbor = m_vertexLightCells.find(neighborKey);
              if (neighbor != m_vertexLightCells.end() &&
                  (neighbor->second.weight > cell.weight || (neighbor->second.weight == cell.weight && neighborKey > key))) {
                peak = false;
              }
            }
          }
        }
        if (peak) {
          peaks.emplace_back(cell.weight, &cell);
        }
      }
      constexpr size_t kMaxLights = 256;
      std::sort(peaks.begin(), peaks.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
      if (peaks.size() > kMaxLights) {
        peaks.resize(kMaxLights);
      }

      m_vertexLights.clear();
      for (const auto& [weight, pCell] : peaks) {
        const Vector3 position = pCell->position / pCell->weight;
        Vector3 color = pCell->color / pCell->weight;
        color = color / std::max({ color.x, color.y, color.z, 1e-4f }) * VertexColorLights::intensity();
        D3DLIGHT9 light = {};
        light.Type = D3DLIGHT_POINT;
        light.Diffuse = { color.x, color.y, color.z, 1.f };
        light.Position = { position.x, position.y, position.z };
        light.Range = VertexColorLights::range();
        light.Attenuation0 = 1;
        m_vertexLights.push_back(light);
      }
    }

    if (WorldSpaceCapture::logChangingConstants() && ++m_vertexLightLogFrames >= 300) {
      m_vertexLightLogFrames = 0;
      Logger::info(str::format("[VertexColorLights] ", m_vertexLightCells.size(), " lit cells from ", m_vertexLightScanned.size(),
                               " scanned draws (", m_vertexLightSkippedUncolored, " without position or color, ",
                               m_vertexLightSkippedSkinned, " skinned), ", m_vertexLights.size(), " lights"));
    }
    if (m_vertexLights.empty()) {
      return;
    }
#if REMIX_D3D9_FRONTEND
    m_parent->EmitCs([lights = m_vertexLights, this](DxvkContext* ctx) {
      m_frontend.lights(static_cast<RtxContext*>(ctx), lights.data(), uint32_t(lights.size()));
    });
#endif
  }

  Rc<DxvkImageView> D3D9Rtx::specGlossRepacked(D3D9CommonTexture& gloss) {
    const Rc<DxvkImageView> source = gloss.GetSampleView(false);
    if (source == nullptr || gloss.GetImage() == nullptr) {
      return nullptr;
    }
    // The repack is keyed by the texture's content hash. A texture without one is left as it is.
    const XXH64_hash_t key = gloss.GetImage()->getHash();
    if (key == kEmptyHash) {
      return nullptr;
    }
    const auto found = m_specGlossRepacked.find(key);
    if (found != m_specGlossRepacked.end()) {
      return found->second;
    }
    if (m_specGlossRepacked.size() > 1024) {
      m_specGlossRepacked.clear();
    }

    const VkExtent3D extent = source->image()->mipLevelExtent(source->info().minLevel);
    DxvkImageCreateInfo desc;
    desc.type = VK_IMAGE_TYPE_2D;
    desc.format = VK_FORMAT_R8G8B8A8_UNORM;
    desc.flags = 0;
    desc.sampleCount = VK_SAMPLE_COUNT_1_BIT;
    desc.extent = { extent.width, extent.height, 1 };
    desc.numLayers = 1;
    desc.mipLevels = 1;
    desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    desc.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    desc.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    desc.tiling = VK_IMAGE_TILING_OPTIMAL;
    desc.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    const Rc<DxvkDevice>& device = m_parent->GetDXVKDevice();
    const Rc<DxvkImage> image = device->createImage(desc, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                    DxvkMemoryStats::Category::RTXMaterialTexture, "Repacked spec/gloss map");

    DxvkImageViewCreateInfo viewInfo;
    viewInfo.type = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = desc.format;
    viewInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
    viewInfo.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.minLevel = 0;
    viewInfo.numLevels = 1;
    viewInfo.minLayer = 0;
    viewInfo.numLayers = 1;
    const Rc<DxvkImageView> repacked = device->createImageView(image, viewInfo);

    m_parent->EmitCs([cSource = source, cRepacked = repacked, cImage = image](DxvkContext* ctx) {
      ctx->changeImageLayout(cImage, VK_IMAGE_LAYOUT_GENERAL);
      ctx->getCommonObjects()->metaImageUtils().specGlossRepack(Rc<DxvkContext>(ctx), cSource, cRepacked);
    });
    m_specGlossRepacked.emplace(key, repacked);
    return repacked;
  }

  void D3D9Rtx::applyGlow() {
    LegacyMaterialData& material = m_activeDrawCallState.materialData;
    const TextureRef& color = material.getColorTexture();
    DxvkImageView* pColor = color.getImageView();
    if (pColor == nullptr) {
      return;
    }
    GlowTexture& glow = m_glowTextures[color.getImageHash()];
    RtxImageUtils::GlowShape shape;
    shape.threshold = Glow::threshold();
    shape.softness = Glow::softness();
    shape.exponent = Glow::exponent();
    shape.warmth = Glow::warmth();
    shape.normalize = Glow::normalize();
    if (glow.view == nullptr || !(glow.shape == shape)) {
      const VkExtent3D extent = pColor->image()->mipLevelExtent(pColor->info().minLevel);

      DxvkImageCreateInfo desc;
      desc.type = VK_IMAGE_TYPE_2D;
      desc.format = VK_FORMAT_R16G16B16A16_SFLOAT;
      desc.flags = 0;
      desc.sampleCount = VK_SAMPLE_COUNT_1_BIT;
      desc.extent = { extent.width, extent.height, 1 };
      desc.numLayers = 1;
      desc.mipLevels = 1;
      desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
      desc.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
      desc.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
      desc.tiling = VK_IMAGE_TILING_OPTIMAL;
      desc.layout = VK_IMAGE_LAYOUT_UNDEFINED;
      const Rc<DxvkDevice>& device = m_parent->GetDXVKDevice();
      const Rc<DxvkImage> image = device->createImage(desc, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                      DxvkMemoryStats::Category::RTXMaterialTexture, "Glow texture");

      DxvkImageViewCreateInfo viewInfo;
      viewInfo.type = VK_IMAGE_VIEW_TYPE_2D;
      viewInfo.format = desc.format;
      viewInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
      viewInfo.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
      viewInfo.minLevel = 0;
      viewInfo.numLevels = 1;
      viewInfo.minLayer = 0;
      viewInfo.numLayers = 1;
      glow.view = device->createImageView(image, viewInfo);
      glow.shape = shape;

      m_parent->EmitCs([cSource = Rc<DxvkImageView>(pColor), cGlow = glow.view, cImage = image, shape](DxvkContext* ctx) {
        ctx->changeImageLayout(cImage, VK_IMAGE_LAYOUT_GENERAL);
        ctx->getCommonObjects()->metaImageUtils().glowMask(Rc<DxvkContext>(ctx), cSource, cGlow, shape);
      });
    }
    material.emissiveTexture = TextureRef(glow.view);
    material.emissiveIntensity = Glow::intensity();
  }

  void D3D9Rtx::applyPbrTextures() {
    PbrStages stages = findPbrStages();
    if (stages.normal == kNoAlbedoStage && m_worldSpaceDraw.active && WorldSpaceCapture::autoDetect() &&
        WorldSpaceCapture::normalSamplers().empty() && d3d9State().pixelShader != nullptr) {
      const uint32_t normals = d3d9State().pixelShader->GetCommonShader()->GetSamplerRoles().normalMask;
      for (uint32_t stage : bit::BitMask(normals)) {
        auto* pTexture = GetCommonTexture(d3d9State().textures[stage]);
        if (pTexture != nullptr && pTexture->GetType() == D3DRTYPE_TEXTURE && !pTexture->IsRenderTarget() && !pTexture->IsDepthStencil()) {
          stages.normal = stage;
          break;
        }
      }
    }
    const auto boundTexture = [&](uint32_t stage) -> D3D9CommonTexture* {
      if (stage == kNoAlbedoStage || d3d9State().textures[stage] == nullptr) {
        return nullptr;
      }
      return GetCommonTexture(d3d9State().textures[stage]);
    };
    LegacyMaterialData& material = m_activeDrawCallState.materialData;
    if (D3D9CommonTexture* pNormal = boundTexture(stages.normal)) {
      material.normalTexture = TextureRef(normalMapView(pNormal->GetSampleView(false)), kInvalidTextureKey, 0, HostTextureEncoding::NormalTangentXY);
      ONCE(Logger::info(str::format("[WorldSpaceCapture] normal map format ", pNormal->Desc()->Format)));
    }
    if (D3D9CommonTexture* pGloss = boundTexture(stages.gloss)) {
      material.roughnessTexture = TextureRef(pGloss->GetSampleView(false));
      material.roughnessEncoding = static_cast<uint8_t>(HostTextureEncoding::SmoothnessInRed);
      ONCE(Logger::info(str::format("[WorldSpaceCapture] gloss map format ", pGloss->Desc()->Format)));
      if (WorldSpaceCapture::glossInAlpha()) {
        if (const Rc<DxvkImageView> repacked = specGlossRepacked(*pGloss); repacked != nullptr) {
          material.roughnessTexture = TextureRef(repacked);
          material.roughnessEncoding = static_cast<uint8_t>(HostTextureEncoding::SmoothnessInGreen);
          material.specularMetalStrength = std::clamp(WorldSpaceCapture::specularMetalStrength(), 0.f, 1.f);
        }
      }
    }
    if (D3D9CommonTexture* pEmissive = boundTexture(stages.emissive)) {
      const bool srgb = d3d9State().samplerStates[stages.emissive][D3DSAMP_SRGBTEXTURE] & 0x1;
      material.emissiveTexture = TextureRef(pEmissive->GetSampleView(srgb));
      material.emissiveIntensity = WorldSpaceCapture::emissiveIntensity();
    }
  }

  void D3D9Rtx::applyShaderEmission() {
    if (!ShaderEmission::enable() || !m_worldSpaceDraw.active || d3d9State().pixelShader == nullptr) { return; }
    if (m_emissionSelectionSource != ShaderEmission::shaders()) {
      m_emissionSelectionSource = ShaderEmission::shaders();
      m_emissionShaders.clear();
      m_emissionLogged.clear();
      for (const auto& token : splitNameList(m_emissionSelectionSource)) {
        try {
          size_t end = 0;
          uint64_t hash = std::stoull(token, &end, 16);
          if (end == token.size()) { m_emissionShaders.insert(hash); }
        } catch (const std::exception&) { Logger::warn(str::format("[ShaderEmission] invalid shader hash: ", token)); }
      }
    }
    const auto* shader = d3d9State().pixelShader->GetCommonShader();
    const uint64_t hash = shader->GetBytecodeHash();
    const bool selected = m_emissionShaders.count(hash) != 0;
    const bool first = m_emissionLogged.size() < 256 && m_emissionLogged.insert(hash).second;
    if (!selected && !first) { return; }
    const auto* math = shader->GetMath();
    if (!math) { return; }
    // The analysis accepts any register below 256, but pixel shaders have caps::MaxFloatConstantsPS.
    const auto constants = [&](uint32_t reg) {
      if (reg >= caps::MaxFloatConstantsPS) {
        return std::array<float,4> { 0.f,0.f,0.f,0.f };
      }
      const Vector4& c = d3d9State().psConsts.fConsts[reg];
      return std::array<float,4> { c.x,c.y,c.z,c.w };
    };
    std::array<float,3> color;
    int sampler = -1;
    std::string reason;
    const bool supported = math->emission(constants, color, sampler, reason);
    if (first) {
      Logger::info(str::format("[ShaderEmission] PS 0x", std::hex, hash, std::dec,
                               selected ? " selected: " : " candidate: ", supported ? "supported uniform/texture expression" : reason));
    }
    if (!selected || !supported) { return; }
    auto& material = m_activeDrawCallState.materialData;
    if (sampler >= 0) {
      auto* texture = GetCommonTexture(d3d9State().textures[sampler]);
      if (!texture || texture->GetType() != D3DRTYPE_TEXTURE || texture->IsRenderTarget() || texture->IsDepthStencil()) { return; }
      bool srgb = d3d9State().samplerStates[sampler][D3DSAMP_SRGBTEXTURE] & 1;
      material.emissiveTexture = TextureRef(texture->GetSampleView(srgb));
    } else { material.emissiveTexture = TextureRef(); }
    float peak = std::max({ color[0],color[1],color[2] });
    const float scale = ShaderEmission::intensityScale();
    if (!std::isfinite(scale) || scale < 0 || !std::isfinite(peak * scale)) { return; }
    material.hasShaderEmission = true;
    // Legacy emissive textures use the surface combiner for their tint.
    const Vector3 tint = peak > 0 ? Vector3(color[0],color[1],color[2]) / peak : Vector3(0.f);
    const auto channel = [](float value) { return uint32_t(std::clamp(value,0.f,1.f) * 255.f + .5f); };
    material.tFactor = 0xff000000u | (channel(tint.x) << 16) | (channel(tint.y) << 8) | channel(tint.z);
    material.isTextureFactorBlend = true;
    material.textureColorArg1Source = RtTextureArgSource::Texture;
    material.textureColorArg2Source = RtTextureArgSource::None;
    material.textureColorOperation = DxvkRtTextureOperation::SelectArg1;
    material.shaderEmissionColor = Vector3(1.f);
    material.emissiveIntensity = peak * scale;
  }

  Rc<DxvkImageView> D3D9Rtx::normalMapView(const Rc<DxvkImageView>& view) {
    if (WorldSpaceCapture::normalMapLayout() != 1 || view == nullptr) {
      return view;
    }
    const auto found = m_swizzledNormalViews.find(view.ptr());
    if (found != m_swizzledNormalViews.end() && found->second.first == view) {
      return found->second.second;
    }
    if (m_swizzledNormalViews.size() > 4096) {
      m_swizzledNormalViews.clear();
    }

    // The new swizzle composes with the view's own, which maps D3D9 formats onto Vulkan ones.
    DxvkImageViewCreateInfo info = view->info();
    const auto component = [](VkComponentSwizzle channel, VkComponentSwizzle mapped) {
      return mapped == VK_COMPONENT_SWIZZLE_IDENTITY ? channel : mapped;
    };
    const VkComponentMapping source = info.swizzle;
    info.swizzle.r = component(VK_COMPONENT_SWIZZLE_A, source.a);
    info.swizzle.g = component(VK_COMPONENT_SWIZZLE_G, source.g);
    info.swizzle.b = VK_COMPONENT_SWIZZLE_ZERO;
    info.swizzle.a = VK_COMPONENT_SWIZZLE_ONE;
    Rc<DxvkImageView> swizzled = m_parent->GetDXVKDevice()->createImageView(view->image(), info);
    m_swizzledNormalViews[view.ptr()] = { view, swizzled };
    return swizzled;
  }

  D3D9Rtx::ShaderProjection D3D9Rtx::vertexShaderProjection() const {
    if (!m_parent->UseProgrammableVS() || d3d9State().vertexShader == nullptr) {
      return ShaderProjection::None;
    }
    ShaderProjection projection = ShaderProjection::None;
    for (const DxsoCtab::Constant& constant : d3d9State().vertexShader->GetCommonShader()->GetCtabConstants()) {
      constexpr uint32_t kFloatRegisterSet = 2;
      if (constant.registerSet != kFloatRegisterSet || !constant.isMatrix() || constant.registerCount != 4 ||
          constant.registerIndex + 4 > caps::MaxFloatConstantsVS) {
        continue;
      }
      if (shaderMatrixHasPerspective(loadConstantMatrix(d3d9State().vsConsts, constant))) {
        return ShaderProjection::Perspective;
      }
      projection = ShaderProjection::Orthographic;
    }
    return projection;
  }

  XXH64_hash_t D3D9Rtx::autoCategoryTexture() {
    const uint32_t albedoStage = findAlbedoStage();
    const uint32_t stage = albedoStage != kNoAlbedoStage ? albedoStage : 0;
    if (d3d9State().textures[stage] == nullptr) {
      return kEmptyHash;
    }
    return GetCommonTexture(d3d9State().textures[stage])->GetImage()->getHash();
  }

  bool D3D9Rtx::isAutoUiDraw() {
    if (!WorldSpaceCapture::autoCategories() || !m_parent->UseProgrammableVS()) {
      return false;
    }
    const auto& rs = d3d9State().renderStates;
    const XXH64_hash_t texture = autoCategoryTexture();
    if (texture == kEmptyHash) {
      return false;
    }
    const TextureListInfo* pLists = getTextureListInfo(texture);
    if (!pLists->categories.isClear() || pLists->ui || pLists->lightmap) {
      return false;
    }
    // Scene-buffer passes can have the same screen transform as HUD draws. Explicit UI texture tags are handled by
    // isRenderingUI, so a generated UI render target can still be marked by its author.
    for (uint32_t stage : bit::BitMask(m_parent->m_psShaderMasks.samplerMask)) {
      const D3D9CommonTexture* pInput = GetCommonTexture(d3d9State().textures[stage]);
      if (pInput != nullptr && (pInput->IsRenderTarget() || pInput->IsDepthStencil())) {
        return false;
      }
    }
    const ShaderProjection projection = vertexShaderProjection();
    // Depth-tested perspective geometry can use an identity view or a different projection during multipass rendering.
    if (projection == ShaderProjection::Orthographic ||
        (projection == ShaderProjection::Perspective && rs[D3DRS_ZENABLE] == D3DZB_FALSE)) {
      return true;
    }
    // A shader whose constant table names no matrix places vertices with vectors, such as per-window transforms read
    // with relative addressing. Without a depth test that is screen-space UI. A shader without a table says nothing.
    const std::vector<DxsoCtab::Constant>& constants = d3d9State().vertexShader->GetCommonShader()->GetCtabConstants();
    const bool namesNoMatrix = !constants.empty() &&
      std::none_of(constants.begin(), constants.end(), [](const DxsoCtab::Constant& constant) { return constant.isMatrix(); });
    return projection == ShaderProjection::None && namesNoMatrix && rs[D3DRS_ZENABLE] == D3DZB_FALSE;
  }

  bool D3D9Rtx::isShaderLightPass() {
    if (!m_parent->UseProgrammablePS() || d3d9State().pixelShader == nullptr) {
      return false;
    }
    if (m_shaderLightPassSource != ShaderLights::passSamplers()) {
      m_shaderLightPassSource = ShaderLights::passSamplers();
      m_shaderLightPassNames = splitNameList(m_shaderLightPassSource);
      m_shaderLightPassMasks.clear();
    }
    if (m_shaderLightPassNames.empty()) {
      return false;
    }
    const D3D9CommonShader* pShader = d3d9State().pixelShader->GetCommonShader();
    auto found = m_shaderLightPassMasks.find(pShader->GetBytecodeHash());
    if (found == m_shaderLightPassMasks.end()) {
      uint32_t mask = 0;
      for (const std::string& name : m_shaderLightPassNames) {
        const DxsoCtab::Constant* pSampler = findCtabConstant(pShader->GetCtabConstants(), name);
        if (pSampler == nullptr || pSampler->registerSet != 3 || pSampler->registerIndex >= caps::MaxTexturesPS ||
            (pShader->GetShaderMask().samplerMask & (1u << pSampler->registerIndex)) == 0) {
          mask = 0;
          break;
        }
        mask |= 1u << pSampler->registerIndex;
      }
      found = m_shaderLightPassMasks.emplace(pShader->GetBytecodeHash(), mask).first;
    }
    if (!found->second) {
      return false;
    }
    for (uint32_t stage : bit::BitMask(found->second)) {
      const D3D9CommonTexture* pTexture = GetCommonTexture(d3d9State().textures[stage]);
      if (pTexture == nullptr || (!pTexture->IsRenderTarget() && !pTexture->IsDepthStencil())) {
        return false;
      }
    }
    return true;
  }

  void D3D9Rtx::collectVertexShaderLights() {
    if (!ShaderLights::vertexShaderLights() || !m_worldSpaceDraw.active || d3d9State().vertexShader == nullptr) { return; }
    const auto* shader = d3d9State().vertexShader->GetCommonShader();
    const auto* math = shader->GetMath();
    if (!math || math->pointLights.empty() || math->positionInput < 0) { return; }
    const auto constants = [&](uint32_t reg) {
      const auto& c = d3d9State().vsConsts.fConsts[reg];
      return std::array<float,4> { c.x,c.y,c.z,c.w };
    };
    const auto replayConstants = [&](uint32_t reg) {
      for (const auto& patch : m_worldSpaceDraw.patches) {
        if (patch.first == reg) { const auto& c = patch.second; return std::array<float,4> { c.x,c.y,c.z,c.w }; }
      }
      return constants(reg);
    };
    const Matrix4& worldToView = m_worldSpaceFrameCamera.resolved ? m_worldSpaceFrameCamera.camera.worldToView
      : m_worldSpaceHasMainCamera ? m_worldSpaceMainCamera.worldToView : m_worldSpaceWorldToView;
    const auto positionsAgree = [](const Vector3& a, const Vector3& b) {
      float magnitude = std::max({ 1.f,std::abs(a.x),std::abs(a.y),std::abs(a.z),std::abs(b.x),std::abs(b.y),std::abs(b.z) });
      float epsilon = 0.002f + magnitude * 0.0000005f;
      return std::abs(a.x - b.x) <= epsilon && std::abs(a.y - b.y) <= epsilon && std::abs(a.z - b.z) <= epsilon;
    };
    std::vector<ShaderLightData> lights;
    for (const auto& plan : math->pointLights) {
      const uint32_t permutations[6][3] { { 0,1,2 },{ 0,2,1 },{ 1,0,2 },{ 1,2,0 },{ 2,0,1 },{ 2,1,0 } };
      const uint32_t permutationCount = plan.falloffSlope ? 6 : 1;
      bool worlds[6] { true,true,true,true,true,true }, views[6] { true,true,true,true,true,true };
      const std::array<float,4> probes[] { { 0,0,0,1 },{ .7f,.2f,-.4f,1 },{ -1,.8f,.3f,1 },{ .4f,-.5f,1.2f,1 },{ 0,2,.5f,1 } };
      for (const auto& probe : probes) {
        const auto inputs = [&](uint32_t reg, std::array<float,4>& value) {
          if (reg != uint32_t(math->positionInput)) { return false; }
          value = probe; return true;
        };
        float captured[4], surface[3];
        if (!math->evaluateMany(math->position.data(),4,replayConstants,captured,inputs) ||
            !math->evaluateMany(plan.surfacePosition.data(),3,constants,surface,inputs) || std::abs(captured[3]) < 1e-6f) {
          return;
        }
        Vector3 p = Vector3(captured[0],captured[1],captured[2]) / captured[3];
        for (uint32_t i = 0; i < permutationCount; ++i) {
          Vector3 original(surface[permutations[i][0]],surface[permutations[i][1]],surface[permutations[i][2]]);
          worlds[i] &= positionsAgree(original,p);
          views[i] &= positionsAgree(original,(worldToView * Vector4(p,1.f)).xyz());
        }
      }
      uint32_t permutation = 0;
      while (permutation < permutationCount && !worlds[permutation] && !views[permutation]) { ++permutation; }
      if (permutation == permutationCount) { return; }
      const bool world = worlds[permutation];
      uint32_t roots[10] = { plan.position[0],plan.position[1],plan.position[2],plan.color[0],plan.color[1],plan.color[2],
        plan.falloffSlope ? plan.falloffOffset : plan.inverseRangeSquared,plan.falloffSlope,plan.wrapScale,plan.wrapBias };
      float values[10];
      if (!math->evaluateMany(roots,plan.falloffSlope ? 10 : 7,constants,values)) { return; }
      ShaderLightData light;
      light.position = Vector3(values[permutations[permutation][0]],values[permutations[permutation][1]],values[permutations[permutation][2]]);
      light.color = Vector3(values[3],values[4],values[5]) * ShaderLights::intensityScale();
      if (light.color.x < 0 || light.color.y < 0 || light.color.z < 0) { return; }
      if (light.color.x == 0 && light.color.y == 0 && light.color.z == 0) { continue; }
      if (plan.falloffSlope) {
        if (values[6] <= 0 || values[7] >= 0 || values[8] <= 0 || values[9] < 0) { return; }
        light.range = -values[6] / values[7];
        light.color *= std::clamp(values[8] + values[9],0.f,1.f);
      } else {
        if (values[6] <= 0) { return; }
        light.range = 1.f / std::sqrt(values[6]);
      }
      if (!transformShaderLight(light,world ? Matrix4() : inverseAffine(worldToView))) { return; }
      lights.push_back(light);
    }
    m_worldSpaceDraw.vertexLightingResolved = true;
    if (m_vertexLightsLogged.size() < 128 && m_vertexLightsLogged.insert(shader->GetBytecodeHash()).second) {
      Logger::info(str::format("[ShaderVertexLights] VS 0x",std::hex,shader->GetBytecodeHash(),std::dec,
                               ": ",lights.size()," point lights; world/view coordinates validated against replay; source COLOR",
                               math->lightColorSemantic, math->unlitColorInput >= 0 ? ", unlit COLOR0 captured" : ", material COLOR0 preserved"));
    }
    for (const auto& data : lights) {
      const Vector4 key[3] = { Vector4(data.position,data.range),Vector4(data.color,0.f),Vector4(0.f) };
      if (!m_shaderLightsThisFrame.insert(XXH3_64bits(key,sizeof(key))).second) { continue; }
      D3DLIGHT9 light = {};
      light.Type = D3DLIGHT_POINT;
      light.Diffuse = { data.color.x,data.color.y,data.color.z,1.f };
      light.Position = { data.position.x,data.position.y,data.position.z };
      light.Range = data.range;
      light.Attenuation0 = 1;
#if REMIX_D3D9_FRONTEND
      m_parent->EmitCs([light,this](DxvkContext* ctx) { m_frontend.lights(static_cast<RtxContext*>(ctx),&light,1); });
#endif
    }
  }

  void D3D9Rtx::collectPixelShaderLights() {
    if (!ShaderLights::pixelShaderLights() || !m_worldSpaceDraw.active || d3d9State().vertexShader == nullptr ||
        d3d9State().pixelShader == nullptr || !m_parent->UseProgrammablePS()) {
      return;
    }
    const auto* pixelShader = d3d9State().pixelShader->GetCommonShader();
    const auto* pixelMath = pixelShader->GetMath();
    const auto* vertexMath = d3d9State().vertexShader->GetCommonShader()->GetMath();
    if (!pixelMath || pixelMath->pointLights.empty() || !vertexMath || vertexMath->positionInput < 0) {
      return;
    }
    const auto vertexConstants = [&](uint32_t reg) {
      const auto& c = d3d9State().vsConsts.fConsts[reg];
      return std::array<float,4> { c.x,c.y,c.z,c.w };
    };
    const auto replayConstants = [&](uint32_t reg) {
      for (const auto& patch : m_worldSpaceDraw.patches) {
        if (patch.first == reg) { const auto& c = patch.second; return std::array<float,4> { c.x,c.y,c.z,c.w }; }
      }
      return vertexConstants(reg);
    };
    const auto pixelConstants = [&](uint32_t reg) {
      if (reg >= caps::MaxFloatConstantsPS) {
        return std::array<float,4> { 0.f,0.f,0.f,0.f };
      }
      const auto& c = d3d9State().psConsts.fConsts[reg];
      return std::array<float,4> { c.x,c.y,c.z,c.w };
    };

    // The vertex shader output that writes a pixel shader input component, matched by semantic.
    const auto traceInput = [&](uint32_t node, uint32_t& vertexNode) {
      const auto& input = pixelMath->nodes[node];
      if (input.op != DxsoMathOp::Input || input.reg >= 16 || pixelMath->inputSemantics[input.reg] < 0) { return false; }
      for (uint32_t output = 0; output < 16; ++output) {
        if (vertexMath->outputSemantics[output] == pixelMath->inputSemantics[input.reg]) {
          vertexNode = vertexMath->outputs[output][input.component];
          return vertexNode != 0;
        }
      }
      return false;
    };

    const Matrix4& worldToView = m_worldSpaceFrameCamera.resolved ? m_worldSpaceFrameCamera.camera.worldToView
      : m_worldSpaceHasMainCamera ? m_worldSpaceMainCamera.worldToView : m_worldSpaceWorldToView;
    const auto positionsAgree = [](const Vector3& a, const Vector3& b) {
      float magnitude = std::max({ 1.f,std::abs(a.x),std::abs(a.y),std::abs(a.z),std::abs(b.x),std::abs(b.y),std::abs(b.z) });
      float epsilon = 0.002f + magnitude * 0.0000005f;
      return std::abs(a.x - b.x) <= epsilon && std::abs(a.y - b.y) <= epsilon && std::abs(a.z - b.z) <= epsilon;
    };
    std::vector<ShaderLightData> lights;
    const char* pFailure = nullptr;
    bool reusedSpace = false;
    const uint32_t permutations[6][3] { { 0,1,2 },{ 0,2,1 },{ 1,0,2 },{ 1,2,0 },{ 2,0,1 },{ 2,1,0 } };
    for (const auto& plan : pixelMath->pointLights) {
      // The light position registers and components, in the order of the surface position's axes.
      uint32_t layout[6] = {};
      for (uint32_t lane = 0; lane < 3; ++lane) {
        const auto& position = pixelMath->nodes[plan.position[lane]];
        const auto& surfaceInput = pixelMath->nodes[plan.surfacePosition[lane]];
        layout[lane * 2] = position.op == DxsoMathOp::Constant ? position.reg : ~0u;
        layout[lane * 2 + 1] = surfaceInput.op == DxsoMathOp::Input ? surfaceInput.component : ~0u;
      }
      const XXH64_hash_t layoutKey = XXH3_64bits(layout, sizeof(layout));

      uint32_t surface[3];
      if (!traceInput(plan.surfacePosition[0], surface[0]) || !traceInput(plan.surfacePosition[1], surface[1]) ||
          !traceInput(plan.surfacePosition[2], surface[2])) {
        const auto known = m_pixelLightSpaces.find(layoutKey);
        if (known == m_pixelLightSpaces.end()) {
          pFailure = "surface position is not a vertex shader output, and no shader with these light registers was validated yet";
          break;
        }
        reusedSpace = true;
        uint32_t roots[10] = { plan.position[0],plan.position[1],plan.position[2],plan.color[0],plan.color[1],plan.color[2],
          plan.falloffOffset,plan.falloffSlope,plan.wrapScale,plan.wrapBias };
        float values[10];
        if (!pixelMath->evaluateMany(roots,10,pixelConstants,values)) {
          pFailure = "light constants are not finite";
          break;
        }
        const uint32_t* order = permutations[known->second.permutation];
        ShaderLightData light;
        light.position = Vector3(values[order[0]],values[order[1]],values[order[2]]);
        light.color = Vector3(values[3],values[4],values[5]) * ShaderLights::intensityScale();
        if (light.color.x <= 0 && light.color.y <= 0 && light.color.z <= 0) { continue; }
        if (light.color.x < 0 || light.color.y < 0 || light.color.z < 0 || values[6] <= 0 || values[7] >= 0) { continue; }
        light.range = -values[6] / values[7];
        light.color *= std::clamp(values[8] + values[9],0.f,1.f);
        if (!transformShaderLight(light,known->second.world ? Matrix4() : inverseAffine(worldToView))) { continue; }
        lights.push_back(light);
        continue;
      }

      // The light's axes can be in any order of the surface position's, so each order is checked against the replay.
      bool worlds[6] { true,true,true,true,true,true }, views[6] { true,true,true,true,true,true };
      const std::array<float,4> probes[] { { 0,0,0,1 },{ .7f,.2f,-.4f,1 },{ -1,.8f,.3f,1 },{ .4f,-.5f,1.2f,1 },{ 0,2,.5f,1 } };
      bool evaluated = true;
      for (const auto& probe : probes) {
        const auto inputs = [&](uint32_t reg, std::array<float,4>& value) {
          if (reg != uint32_t(vertexMath->positionInput)) { return false; }
          value = probe; return true;
        };
        float captured[4], original[3];
        if (!vertexMath->evaluateMany(vertexMath->position.data(),4,replayConstants,captured,inputs) ||
            !vertexMath->evaluateMany(surface,3,vertexConstants,original,inputs) || std::abs(captured[3]) < 1e-6f) {
          evaluated = false;
          break;
        }
        const Vector3 p = Vector3(captured[0],captured[1],captured[2]) / captured[3];
        for (uint32_t i = 0; i < 6; ++i) {
          const Vector3 value(original[permutations[i][0]],original[permutations[i][1]],original[permutations[i][2]]);
          worlds[i] &= positionsAgree(value,p);
          views[i] &= positionsAgree(value,(worldToView * Vector4(p,1.f)).xyz());
        }
      }
      if (!evaluated) {
        pFailure = "surface position needs inputs other than the vertex position";
        break;
      }
      uint32_t permutation = 0;
      while (permutation < 6 && !worlds[permutation] && !views[permutation]) { ++permutation; }
      if (permutation == 6) {
        pFailure = "surface position agrees with neither the captured world position nor the view";
        break;
      }
      const bool world = worlds[permutation];
      m_pixelLightSpaces[layoutKey] = { permutation, world };

      uint32_t roots[10] = { plan.position[0],plan.position[1],plan.position[2],plan.color[0],plan.color[1],plan.color[2],
        plan.falloffOffset,plan.falloffSlope,plan.wrapScale,plan.wrapBias };
      float values[10];
      if (!pixelMath->evaluateMany(roots,10,pixelConstants,values)) {
        pFailure = "light constants are not finite";
        break;
      }
      ShaderLightData light;
      light.position = Vector3(values[permutations[permutation][0]],values[permutations[permutation][1]],values[permutations[permutation][2]]);
      light.color = Vector3(values[3],values[4],values[5]) * ShaderLights::intensityScale();
      // Unused light slots carry black or a falloff that never lights anything.
      if (light.color.x <= 0 && light.color.y <= 0 && light.color.z <= 0) { continue; }
      if (light.color.x < 0 || light.color.y < 0 || light.color.z < 0 || values[6] <= 0 || values[7] >= 0) { continue; }
      light.range = -values[6] / values[7];
      light.color *= std::clamp(values[8] + values[9],0.f,1.f);
      if (!transformShaderLight(light,world ? Matrix4() : inverseAffine(worldToView))) { continue; }
      lights.push_back(light);
    }
    const uint64_t outcome = pFailure != nullptr ? 1 : reusedSpace ? 2 : 3;
    if (m_pixelLightsLogged.size() < 256 && m_pixelLightsLogged.insert(pixelShader->GetBytecodeHash() ^ outcome).second) {
      Logger::info(str::format("[ShaderPixelLights] PS 0x",std::hex,pixelShader->GetBytecodeHash(),std::dec,": ",
                               pixelMath->pointLights.size()," light slots, ",
                               pFailure != nullptr ? std::string("not used: ") + pFailure
                               : str::format(lights.size()," lit now", reusedSpace ? ", space taken from a validated shader" : ", space validated")));
    }
    if (pFailure != nullptr) {
      return;
    }
    for (const auto& data : lights) {
      const Vector4 key[3] = { Vector4(data.position,data.range),Vector4(data.color,0.f),Vector4(0.f) };
      if (!m_shaderLightsThisFrame.insert(XXH3_64bits(key,sizeof(key))).second) { continue; }
      D3DLIGHT9 light = {};
      light.Type = D3DLIGHT_POINT;
      light.Diffuse = { data.color.x,data.color.y,data.color.z,1.f };
      light.Position = { data.position.x,data.position.y,data.position.z };
      light.Range = data.range;
      light.Attenuation0 = 1;
#if REMIX_D3D9_FRONTEND
      m_parent->EmitCs([light,this](DxvkContext* ctx) { m_frontend.lights(static_cast<RtxContext*>(ctx),&light,1); });
#endif
    }
  }

  void D3D9Rtx::collectShaderLight() {
    if (!ShaderLights::enable() || !m_parent->UseProgrammablePS() || d3d9State().pixelShader == nullptr) {
      return;
    }
    if (!ShaderLights::passSamplers().empty() && !isShaderLightPass()) {
      return;
    }
    const std::vector<DxsoCtab::Constant>& ctab = d3d9State().pixelShader->GetCommonShader()->GetCtabConstants();
    const auto findFloat = [&](const std::string& name) -> const DxsoCtab::Constant* {
      const DxsoCtab::Constant* pConstant = findCtabConstant(ctab, name);
      return pConstant != nullptr && pConstant->registerSet == 2 &&
             pConstant->registerIndex < caps::MaxFloatConstantsPS ? pConstant : nullptr;
    };
    const DxsoCtab::Constant* pColor = findFloat(ShaderLights::colorConstant());
    if (pColor == nullptr) {
      return;
    }
    const D3D9ShaderConstantsPS& constants = d3d9State().psConsts;
    ShaderLightData data;
    data.color = constants.fConsts[pColor->registerIndex].xyz() * ShaderLights::intensityScale();
    Matrix4 positionToLight;
    bool hasVolume = false;
    if (const DxsoCtab::Constant* pVolume = findFloat(ShaderLights::volumeTransformConstant());
        pVolume != nullptr && pVolume->registerCount >= 3 && pVolume->registerCount <= 4 &&
        pVolume->registerIndex + pVolume->registerCount <= caps::MaxFloatConstantsPS) {
      for (uint32_t row = 0; row < pVolume->registerCount; ++row) {
        positionToLight[row] = constants.fConsts[pVolume->registerIndex + row];
      }
      if (pVolume->transposed) {
        positionToLight = transpose(positionToLight);
      }
      hasVolume = true;
    }
    if (!hasVolume && !ShaderLights::volumeTransformColumns().empty()) {
      const std::vector<std::string> columns = splitNameList(ShaderLights::volumeTransformColumns());
      hasVolume = columns.size() == 3;
      for (uint32_t column = 0; column < columns.size() && hasVolume; ++column) {
        const DxsoCtab::Constant* pColumn = findFloat(columns[column]);
        if (pColumn == nullptr || pColumn->registerCount != 1) {
          hasVolume = false;
          break;
        }
        positionToLight[column] = constants.fConsts[pColumn->registerIndex];
      }
      positionToLight = transpose(positionToLight);
    }
    if (!hasVolume) {
      if (const DxsoCtab::Constant* pDirection = findFloat(ShaderLights::directionConstant())) {
        data.directional = true;
        data.direction = -constants.fConsts[pDirection->registerIndex].xyz();
      } else if (const DxsoCtab::Constant* pPosition = findFloat(ShaderLights::positionConstant())) {
        data.position = constants.fConsts[pPosition->registerIndex].xyz();
        if (const DxsoCtab::Constant* pFalloff = findFloat(ShaderLights::falloffConstant())) {
          const Vector4 falloff = constants.fConsts[pFalloff->registerIndex];
          data.range = falloff.x + (falloff.y > 0.f ? 1.f / falloff.y : 0.f);
        }
      } else {
        return;
      }
    }
    Matrix4 toWorld;
    if (ShaderLights::viewSpace()) {
      if (!m_worldSpaceHasCamera) {
        return;
      }
      const Matrix4& worldToView = m_worldSpaceFrameCamera.resolved ? m_worldSpaceFrameCamera.camera.worldToView
        : m_worldSpaceHasMainCamera ? m_worldSpaceMainCamera.worldToView : m_worldSpaceWorldToView;
      toWorld = inverseAffine(worldToView);
    }
    if (!transformShaderLight(data, toWorld, hasVolume ? &positionToLight : nullptr)) {
      return;
    }

    // Several material or shadow passes can describe the same light.
    const Vector4 key[3] = { Vector4(data.position, data.range), Vector4(data.color, data.directional), Vector4(data.direction, 0.f) };
    if (!m_shaderLightsThisFrame.insert(XXH3_64bits(key, sizeof(key))).second) {
      return;
    }

    D3DLIGHT9 light = {};
    light.Type = data.directional ? D3DLIGHT_DIRECTIONAL : D3DLIGHT_POINT;
    light.Diffuse = { data.color.x, data.color.y, data.color.z, 1.f };
    light.Position = { data.position.x, data.position.y, data.position.z };
    light.Direction = { data.direction.x, data.direction.y, data.direction.z };
    light.Range = data.range;
    light.Attenuation0 = 1.f;
#if REMIX_D3D9_FRONTEND
    m_parent->EmitCs([light, this](DxvkContext* ctx) {
      m_frontend.lights(static_cast<RtxContext*>(ctx), &light, 1);
    });
#endif
  }

  void D3D9Rtx::autoTagTexture(XXH64_hash_t texture, RtxOption<fast_unordered_set>& list, const char* listName) {
    if (!WorldSpaceCapture::autoTagTextures() || texture == kEmptyHash || !m_autoTaggedTextures.insert(texture).second) {
      return;
    }
    // A tag or a removal the person made in any of these lists is their choice and stays as it is.
    for (RtxOption<fast_unordered_set>* pList : { &RtxOptions::uiTexturesObject(), &RtxOptions::worldSpaceUiTexturesObject(),
                                                  &RtxOptions::particleTexturesObject(), &RtxOptions::skyBoxTexturesObject(),
                                                  &RtxOptions::decalTexturesObject(), &RtxOptions::ignoreTexturesObject(),
                                                  &RtxOptions::rasterParticleTexturesObject(),
                                                  &RtxOptions::pathTracedParticleTexturesObject() }) {
      bool hasOpinion = false;
      pList->forEachLayerValue([&](const RtxOptionLayer*, const GenericValue&) {
        hasOpinion = true;
        return false;
      }, texture, true);
      if (hasOpinion) {
        return;
      }
    }
    list.addHash(texture);
    Logger::info(str::format("[AutoCategories] tagged texture 0x", std::hex, texture, std::dec, " as ", listName));
  }

  tagged_particles::Reason D3D9Rtx::rasterParticleReason() {
    static_assert(tagged_particles::kOpDisable == D3DTOP_DISABLE && tagged_particles::kOpSelectArg1 == D3DTOP_SELECTARG1 &&
                  tagged_particles::kOpSelectArg2 == D3DTOP_SELECTARG2 && tagged_particles::kOpModulate == D3DTOP_MODULATE &&
                  tagged_particles::kOpAdd == D3DTOP_ADD && tagged_particles::kArgDiffuse == D3DTA_DIFFUSE &&
                  tagged_particles::kArgCurrent == D3DTA_CURRENT && tagged_particles::kArgTexture == D3DTA_TEXTURE &&
                  tagged_particles::kArgTFactor == D3DTA_TFACTOR);

    const LegacyMaterialData& material = m_activeDrawCallState.getMaterialData();
    const XXH64_hash_t texture = material.getColorTexture().getImageHash();
    const TextureListInfo& lists = *getTextureListInfo(texture);
    const CategoryFlags& categories = m_activeDrawCallState.categories;

    tagged_particles::Facts facts;
    facts.particle = categories.test(InstanceCategories::Particle);
    facts.alwaysRaster = lists.rasterParticle;
    facts.alwaysPathTraced = lists.pathTracedParticle;
    const tagged_particles::Mode mode = tagged_particles::modeFromOption(RtxRasterParticles::taggedParticles());
    // Most draws end here.
    if (!facts.alwaysRaster && (!facts.particle || mode == tagged_particles::Mode::PathTraced)) {
      return tagged_particles::Reason::NotSelected;
    }

    facts.blend = tagged_particles::classifyBlend(material.blendMode.enableBlending, material.blendMode.colorSrcFactor,
                                                  material.blendMode.colorDstFactor, material.blendMode.colorBlendOp,
                                                  material.blendMode.writeMask, RtxOptions::enableEmissiveBlendModeTranslation());
    facts.emissionOverride = RtxOptions::enableEmissiveBlendEmissiveOverride();

    D3D9CommonTexture* pTexture = d3d9State().textures[m_colorTextureStage] != nullptr
      ? GetCommonTexture(d3d9State().textures[m_colorTextureStage]) : nullptr;
    facts.plainTexture = material.getColorTexture().isValid() && pTexture != nullptr && pTexture->GetType() == D3DRTYPE_TEXTURE;
    facts.renderTarget = m_activeDrawCallState.isDrawingToRaytracedRenderTarget || m_activeDrawCallState.isUsingRaytracedRenderTarget ||
                         (pTexture != nullptr && (pTexture->IsRenderTarget() || pTexture->IsDepthStencil()));
    facts.emissiveTexture = material.emissiveTexture.isValid() || material.hasShaderEmission;

    if (!m_parent->UseProgrammablePS()) {
      std::array<tagged_particles::Stage, caps::TextureStageCount> stages;
      for (uint32_t i = 0; i < caps::TextureStageCount; ++i) {
        const auto& state = d3d9State().textureStages[i];
        stages[i].colorOp = state[DXVK_TSS_COLOROP];
        stages[i].colorArg1 = state[DXVK_TSS_COLORARG1];
        stages[i].colorArg2 = state[DXVK_TSS_COLORARG2];
        stages[i].alphaOp = state[DXVK_TSS_ALPHAOP];
        stages[i].alphaArg1 = state[DXVK_TSS_ALPHAARG1];
        stages[i].alphaArg2 = state[DXVK_TSS_ALPHAARG2];
        stages[i].resultArg = state[DXVK_TSS_RESULTARG];
        stages[i].texcoordIndex = state[DXVK_TSS_TEXCOORDINDEX];
        stages[i].transformFlags = state[DXVK_TSS_TEXTURETRANSFORMFLAGS];
      }
      facts.stagesReproducible = m_colorTextureStage == 0 &&
        tagged_particles::stagesReproducible(stages.data(), stages.size(), material.isTextureFactorBlend);
      // A vertex shader writes the texture coordinates itself.
      facts.texcoordsReproducible = m_parent->UseProgrammableVS() || tagged_particles::texcoordsReproducible(stages[0]);
    }
    facts.texcoordsReproducible &= m_activeDrawCallState.getTransformData().texgenMode == TexGenMode::None;

    facts.instanced = m_parent->GetInstanceCount() > 1;
    // A material or geometry treatment the pass has no part of.
    facts.otherCategory = categories.any(InstanceCategories::WorldUI, InstanceCategories::WorldMatte, InstanceCategories::IgnoreAlphaChannel,
                                         InstanceCategories::Hidden, DECAL_CATEGORY_FLAGS, InstanceCategories::AlphaBlendToCutout,
                                         InstanceCategories::Terrain, InstanceCategories::AnimatedWater, InstanceCategories::HairCards);
    facts.playerModel = categories.any(InstanceCategories::ThirdPersonPlayerModel, InstanceCategories::ThirdPersonPlayerBody);
    facts.sky = categories.test(InstanceCategories::Sky);
    size_t portal = 0;
    facts.rayPortal = RtxOptions::getRayPortalTextureIndex(texture, portal);
    facts.particleEmitter = categories.test(InstanceCategories::ParticleEmitter);
    facts.lightSource = RtxOptions::shouldConvertToLight(material.getHash());
    return tagged_particles::decide(mode, facts);
  }

  void D3D9Rtx::applyAutoCategories() {
    const XXH64_hash_t texture = m_activeDrawCallState.getMaterialData().getColorTexture().getImageHash();
    const auto& rs = d3d9State().renderStates;
    const bool blend = rs[D3DRS_ALPHABLENDENABLE] != 0;
    const bool depthWrite = rs[D3DRS_ZWRITEENABLE] != FALSE;

    // A sky dome or box moves with the camera, so its object matrix holds the camera position.
    if (m_worldSpaceDraw.active && m_worldSpaceHasMainCamera && !WorldSpaceCapture::objectToWorldConstant().empty() &&
        d3d9State().vertexShader != nullptr) {
      const std::vector<DxsoCtab::Constant>& ctab = d3d9State().vertexShader->GetCommonShader()->GetCtabConstants();
      Matrix4 objectToWorld;
      bool hasObjectTransform = false;
      if (const DxsoCtab::Constant* pWorld = findCtabConstant(ctab, WorldSpaceCapture::objectToWorldConstant());
          pWorld != nullptr && pWorld->registerCount >= 3 && pWorld->registerCount <= 4 &&
          pWorld->registerIndex + pWorld->registerCount <= caps::MaxFloatConstantsVS) {
        objectToWorld = loadConstantMatrix(d3d9State().vsConsts, *pWorld);
        hasObjectTransform = true;
      }
      const auto& camera = m_worldSpaceFrameCamera.resolved ? m_worldSpaceFrameCamera.camera : m_worldSpaceMainCamera;
      if (hasObjectTransform && shaderObjectFollowsCamera(objectToWorld, camera.worldToView)) {
        m_activeDrawCallState.setCategory(InstanceCategories::Sky, true);
        autoTagTexture(texture, RtxOptions::skyBoxTexturesObject(), "sky");
        return;
      }
    }

    // Additive blending without depth writes is a glowing effect.
    if (blend && rs[D3DRS_DESTBLEND] == D3DBLEND_ONE && !depthWrite) {
      m_activeDrawCallState.setCategory(InstanceCategories::Particle, true);
      autoTagTexture(texture, RtxOptions::particleTexturesObject(), "particle");
      return;
    }

    // An alpha-blended draw pushed toward the camera by a depth bias is painted onto a surface behind it.
    const bool depthBias = rs[D3DRS_DEPTHBIAS] != 0 || rs[D3DRS_SLOPESCALEDEPTHBIAS] != 0;
    if (blend && !depthWrite && depthBias) {
      m_activeDrawCallState.setCategory(InstanceCategories::DecalStatic, true);
      autoTagTexture(texture, RtxOptions::decalTexturesObject(), "decal");
      return;
    }

    // A particle system builds its quads on the CPU every frame, so an alpha-blended draw without depth writes whose
    // vertices the game keeps rewriting is a particle. A blended surface such as water or glass keeps its vertices.
    if (blend && !depthWrite) {
      for (uint32_t i = 0; i < caps::MaxStreams; ++i) {
        const D3D9CommonBuffer* pBuffer = GetCommonBuffer(d3d9State().vertexBuffers[i].vertexBuffer);
        if (pBuffer != nullptr && ((pBuffer->Desc()->Usage & D3DUSAGE_DYNAMIC) != 0 || pBuffer->remixDiscards > 1 ||
                                   pBuffer->remixRewriteFrames > 2)) {
          m_activeDrawCallState.setCategory(InstanceCategories::Particle, true);
          autoTagTexture(texture, RtxOptions::particleTexturesObject(), "particle");
          return;
        }
      }
    }
  }

  void D3D9Rtx::recordDrawCensus(PrepareDrawFlags flags) {
    if (!WorldSpaceCapture::logChangingConstants() || m_drawCensus.size() >= 512) {
      return;
    }
    const auto& rs = d3d9State().renderStates;
    const XXH64_hash_t vertexShader = m_parent->UseProgrammableVS() && d3d9State().vertexShader != nullptr
      ? d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash() : 0;
    const XXH64_hash_t pixelShader = d3d9State().pixelShader != nullptr ? d3d9State().pixelShader->GetCommonShader()->GetBytecodeHash() : 0;

    // The projection of the vertex shader's 4x4 matrix constants: perspective when one has a w column, ortho when all
    // are affine.
    const ShaderProjection shaderProjection = vertexShaderProjection();
    const char* projection = shaderProjection == ShaderProjection::Perspective ? "persp"
                           : shaderProjection == ShaderProjection::Orthographic ? "ortho" : "none";
    const char* outcome = m_censusUi ? "ui"
                        : (flags & PrepareDrawFlag::CommitToRayTracing) ? "rt"
                        : (flags & PrepareDrawFlag::OriginalDrawCall) ? "raster" : "skip";
    uint32_t rtWidth = 0;
    if (d3d9State().renderTargets[kRenderTargetIndex] != nullptr) {
      rtWidth = d3d9State().renderTargets[kRenderTargetIndex]->GetSurfaceExtent().width;
    }
    const uint32_t blend = rs[D3DRS_ALPHABLENDENABLE] ? (rs[D3DRS_SRCBLEND] << 8) | rs[D3DRS_DESTBLEND] : 0;
    const auto& viewport = d3d9State().viewport;
    const uint64_t parts[9] = { vertexShader, pixelShader, rs[D3DRS_ZENABLE], blend, uint64_t(projection[0]), uint64_t(outcome[0]) | (uint64_t(outcome[1]) << 8), rtWidth,
                                (uint64_t(viewport.Width) << 32) | viewport.Height, m_activeDrawCallState.getCategoryFlags().raw() };
    DrawCensusEntry& entry = m_drawCensus[XXH3_64bits(parts, sizeof(parts))];
    if (entry.draws++ == 0) {
      entry.description = str::format("vs=", std::hex, vertexShader, " ps=", pixelShader, std::dec, " ztest=", rs[D3DRS_ZENABLE],
                                      " zwrite=", rs[D3DRS_ZWRITEENABLE], " blend=", rs[D3DRS_ALPHABLENDENABLE] ? str::format(rs[D3DRS_SRCBLEND], "/", rs[D3DRS_DESTBLEND]) : std::string("off"),
                                      " proj=", projection, " rtw=", rtWidth,
                                      " vp=", d3d9State().viewport.X, ",", d3d9State().viewport.Y, " ", d3d9State().viewport.Width, "x", d3d9State().viewport.Height,
                                      " -> ", outcome, " cat=0x", std::hex, m_activeDrawCallState.getCategoryFlags().raw(), std::dec);
      if (d3d9State().textures[0] != nullptr) {
        entry.texture = GetCommonTexture(d3d9State().textures[0])->GetImage()->getHash();
      }
    }
  }

  void D3D9Rtx::logDrawCensus() {
    std::vector<const DrawCensusEntry*> entries;
    for (const auto& [key, entry] : m_drawCensus) {
      entries.push_back(&entry);
    }
    std::sort(entries.begin(), entries.end(), [](const auto* a, const auto* b) { return a->draws > b->draws; });
    Logger::info(str::format("[DrawCensus] ", entries.size(), " groups over the log interval"));
    for (size_t i = 0; i < entries.size() && i < 60; ++i) {
      Logger::info(str::format("[DrawCensus] draws=", entries[i]->draws, " ", entries[i]->description, " tex0=0x", std::hex, entries[i]->texture));
    }
    m_drawCensus.clear();
  }

  void D3D9Rtx::logUiTextureBindings(uint32_t albedoStage) {
    if (!WorldSpaceCapture::logChangingConstants() || d3d9State().pixelShader == nullptr || m_loggedUiBindings.size() >= 256) {
      return;
    }
    for (uint32_t stage = 0; stage < 8; ++stage) {
      if (d3d9State().textures[stage] == nullptr) {
        continue;
      }
      D3D9CommonTexture* pTexture = GetCommonTexture(d3d9State().textures[stage]);
      const XXH64_hash_t hash = pTexture->GetImage()->getHash();
      const bool ui = lookupHash(RtxOptions::uiTextures(), hash);
      const bool worldUi = lookupHash(RtxOptions::worldSpaceUiTextures(), hash);
      if (!ui && !worldUi) {
        continue;
      }
      const XXH64_hash_t pixelShader = d3d9State().pixelShader->GetCommonShader()->GetBytecodeHash();
      const XXH64_hash_t vertexShader = d3d9State().vertexShader != nullptr ? d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash() : 0;
      const XXH64_hash_t parts[4] = { pixelShader, vertexShader, hash, stage };
      if (!m_loggedUiBindings.insert(XXH3_64bits(parts, sizeof(parts))).second) {
        continue;
      }
      const auto& rs = d3d9State().renderStates;
      Logger::info(str::format("[WorldSpaceCapture] ", ui ? "UI" : "world UI", " texture 0x", std::hex, hash, " at s", std::dec, stage,
                               " | pixel shader ", std::hex, pixelShader, " vertex shader ", vertexShader, std::dec,
                               " | albedo ", albedoStage != kNoAlbedoStage ? str::format("s", albedoStage) : std::string("none"),
                               " | blend=", rs[D3DRS_ALPHABLENDENABLE] ? str::format(rs[D3DRS_SRCBLEND], "/", rs[D3DRS_DESTBLEND]) : std::string("off"),
                               " zwrite=", rs[D3DRS_ZWRITEENABLE]));
    }
  }

  template<bool FixedFunction>
  bool D3D9Rtx::processTextures() {
    // We don't support full legacy materials in fixed function mode yet..
    // This implementation finds the most relevant textures bound from the
    // following criteria:
    //   - Texture actually bound (and used) by stage
    //   - First N textures bound to a specific texcoord index
    //   - Prefer lowest texcoord index
    // In non-fixed function (shaders), take the first N textures.

    // Used args for a given operation.
    auto ArgsMask = [](DWORD Op) {
      switch (Op) {
      case D3DTOP_DISABLE:
        return 0b000u; // No Args
      case D3DTOP_SELECTARG1:
      case D3DTOP_PREMODULATE:
        return 0b010u; // Arg 1
      case D3DTOP_SELECTARG2:
        return 0b100u; // Arg 2
      case D3DTOP_MULTIPLYADD:
      case D3DTOP_LERP:
        return 0b111u; // Arg 0, 1, 2
      default:
        return 0b110u; // Arg 1, 2
      }
    };

    // Currently we only support 2 textures
    constexpr uint32_t NumTexcoordBins = FixedFunction ? (D3DDP_MAXTEXCOORD * LegacyMaterialData::kMaxSupportedTextures) : LegacyMaterialData::kMaxSupportedTextures;

    bool useStageTextureFactorBlending = true;
    bool useMultipleStageTextureFactorBlending = false;

    // Build a mapping of texcoord indices to stage
    const uint8_t kInvalidStage = 0xFF;
    uint8_t texcoordIndexToStage[NumTexcoordBins];
    if constexpr (FixedFunction) {
      memset(&texcoordIndexToStage[0], kInvalidStage, sizeof(texcoordIndexToStage));
      for (uint32_t stage = 0; stage < caps::TextureStageCount; stage++) {
        auto isTextureFactorBlendingEnabled = [&](const auto& tss) -> bool {
          const auto colorOp = tss[DXVK_TSS_COLOROP];
          const auto alphaOp = tss[DXVK_TSS_ALPHAOP];

          if (colorOp == D3DTOP_DISABLE && alphaOp == D3DTOP_DISABLE)
            return false;

          const auto a1c = tss[DXVK_TSS_COLORARG1] & D3DTA_SELECTMASK;
          const auto a2c = tss[DXVK_TSS_COLORARG2] & D3DTA_SELECTMASK;
          const auto a1a = tss[DXVK_TSS_ALPHAARG1] & D3DTA_SELECTMASK;
          const auto a2a = tss[DXVK_TSS_ALPHAARG2] & D3DTA_SELECTMASK;

          // If previous stage wrote to TEMP the prior result source this stage
          // should read is D3DTA_TEMP otherwise its D3DTA_CURRENT.
          DWORD prevResultSel = D3DTA_CURRENT;
          if (stage != 0) {
            const auto& prev = d3d9State().textureStages[stage - 1];
            const auto resultArg = prev[DXVK_TSS_RESULTARG] & D3DTA_SELECTMASK;
            prevResultSel = (resultArg == D3DTA_TEMP) ? D3DTA_TEMP : D3DTA_CURRENT;
          }

          auto isModulate = [](DWORD op) {
            return op == D3DTOP_MODULATE || op == D3DTOP_MODULATE2X || op == D3DTOP_MODULATE4X;
          };

          const bool colorMul =
            isModulate(colorOp) &&
            ((a1c == D3DTA_TFACTOR && a2c == prevResultSel) ||
             (a2c == D3DTA_TFACTOR && a1c == prevResultSel));

          const bool alphaMul =
            isModulate(alphaOp) &&
            ((a1a == D3DTA_TFACTOR && a2a == prevResultSel) ||
             (a2a == D3DTA_TFACTOR && a1a == prevResultSel));

          return colorMul || alphaMul;
        };

        // Support texture factor blending besides the first stage. Currently, we only support 1 additional stage tFactor blending.
        // Note: If the tFactor is disabled for current texture (useStageTextureFactorBlending) then we should ignore the multiple stage tFactor blendings.
        bool isCurrentStageTextureFactorBlendingEnabled = false;
        if (useStageTextureFactorBlending &&
            RtxOptions::enableMultiStageTextureFactorBlending() &&
            stage != 0 &&
            isTextureFactorBlendingEnabled(d3d9State().textureStages[stage])) {
          isCurrentStageTextureFactorBlendingEnabled = true;
          useMultipleStageTextureFactorBlending = true;
        }

        if (d3d9State().textures[stage] == nullptr)
          continue;

        const auto& data = d3d9State().textureStages[stage];

        // Subsequent stages do not occur if this is true.
        if (data[DXVK_TSS_COLOROP] == D3DTOP_DISABLE)
          break;

        const std::uint32_t argsMask = ArgsMask(data[DXVK_TSS_COLOROP]) | ArgsMask(data[DXVK_TSS_ALPHAOP]);
        const auto firstTexMask  = ((data[DXVK_TSS_COLORARG0] & D3DTA_SELECTMASK) == D3DTA_TEXTURE) || ((data[DXVK_TSS_ALPHAARG0] & D3DTA_SELECTMASK) == D3DTA_TEXTURE);
        const auto secondTexMask = ((data[DXVK_TSS_COLORARG1] & D3DTA_SELECTMASK) == D3DTA_TEXTURE) || ((data[DXVK_TSS_ALPHAARG1] & D3DTA_SELECTMASK) == D3DTA_TEXTURE);
        const auto thirdTexMask  = ((data[DXVK_TSS_COLORARG2] & D3DTA_SELECTMASK) == D3DTA_TEXTURE) || ((data[DXVK_TSS_ALPHAARG2] & D3DTA_SELECTMASK) == D3DTA_TEXTURE);
        const std::uint32_t texMask =
          (firstTexMask  ? 0b001 : 0) |
          (secondTexMask ? 0b010 : 0) |
          (thirdTexMask  ? 0b100 : 0);

        // Is texture used?
        if ((argsMask & texMask) == 0)
          continue;

        D3D9CommonTexture* texture = GetCommonTexture(d3d9State().textures[stage]);

        // Remix can only handle 2D textures - no volumes.
        if (texture->GetType() != D3DRTYPE_TEXTURE && (!allowCubemaps() || texture->GetType() != D3DRTYPE_CUBETEXTURE)) {
          continue;
        }

        const XXH64_hash_t texHash = texture->GetSampleView(true)->image()->getHash();
        const TextureListInfo* pTexLists = getTextureListInfo(texHash);

        // Currently we only support regular textures, skip lightmaps.
        if (pTexLists->lightmap) {
          continue;
        }

        // Allow for two stage candidates per texcoord index
        const uint32_t texcoordIndex = data[DXVK_TSS_TEXCOORDINDEX] & 0b111;
        const uint32_t candidateIndex = texcoordIndex * LegacyMaterialData::kMaxSupportedTextures;
        const uint32_t subIndex = (texcoordIndexToStage[candidateIndex] == kInvalidStage) ? 0 : 1;

        // Don't override if candidate exists
        if (texcoordIndexToStage[candidateIndex + subIndex] == kInvalidStage)
          texcoordIndexToStage[candidateIndex + subIndex] = stage;

        // Check if texture factor blending is enabled for the first stage
        if (useStageTextureFactorBlending && stage == 0) {
          isCurrentStageTextureFactorBlendingEnabled = isTextureFactorBlendingEnabled(d3d9State().textureStages[stage]);
        }

        // Check if texture factor blending is enabled
        if (isCurrentStageTextureFactorBlendingEnabled &&
            pTexLists->ignoreBakedLighting) {
          useStageTextureFactorBlending = false;
          useMultipleStageTextureFactorBlending = false;
        }
      }
    }

    // A shader draw whose pixel shader names its albedo sampler takes that texture alone as its color texture.
    const uint32_t albedoStage = FixedFunction ? kNoAlbedoStage : findAlbedoStage();

    const bool autoMaterialWithoutColor = !FixedFunction && m_worldSpaceDraw.active && WorldSpaceCapture::autoDetect() &&
      WorldSpaceCapture::albedoSamplers().empty() && albedoStage == kNoAlbedoStage;

    // Find the ideal textures for raytracing, initialize the data to invalid (out of range) to unbind unused textures
    uint32_t firstStage = albedoStage != kNoAlbedoStage ? albedoStage : 0;
    for (uint32_t idx = 0, textureID = 0; !autoMaterialWithoutColor && idx < NumTexcoordBins && textureID < LegacyMaterialData::kMaxSupportedTextures; idx++) {
      const uint8_t stage = FixedFunction ? texcoordIndexToStage[idx]
                          : albedoStage == kNoAlbedoStage ? uint8_t(textureID)
                          : textureID == 0 ? uint8_t(albedoStage) : kInvalidStage;
      if (stage == kInvalidStage || d3d9State().textures[stage] == nullptr)
        continue;

      D3D9CommonTexture* pTexInfo = GetCommonTexture(d3d9State().textures[stage]);
      assert(pTexInfo != nullptr);

      // Send the texture stage state for first texture slot (or 0th stage if no texture)
      if (textureID == 0) {
        // ColorTexture2 is optional and currently only used as RayPortal material, the material type will be checked in the submitDrawState.
        // So we don't use it to check valid drawcall or not here.
        if (pTexInfo->GetImage()->getHash() == kEmptyHash) {
          ONCE(Logger::info("[RTX-Compatibility-Info] Texture 0 without valid hash detected, skipping drawcall."));
          return false;
        }

        if (FixedFunction) {
          firstStage = stage;
        }
      }

      D3D9SamplerKey key = m_parent->CreateSamplerKey(stage);
      XXH64_hash_t samplerHash = D3D9SamplerKeyHash{}(key);

      Rc<DxvkSampler> sampler;
      auto samplerIt = m_samplerCache.find(samplerHash);
      if (samplerIt != m_samplerCache.end()) {
        sampler = samplerIt->second;
      } else {
        const auto samplerInfo = m_parent->DecodeSamplerKey(key);
        sampler = m_parent->GetDXVKDevice()->createSampler(samplerInfo);
        m_samplerCache.insert(std::make_pair(samplerHash, sampler));
      }

      // Cache the slot we want to bind
      const bool srgb = d3d9State().samplerStates[stage][D3DSAMP_SRGBTEXTURE] & 0x1;
      auto shaderSampler = RemapStateSamplerShader(stage);
      static_assert(kInvalidResourceSlot == 0, "LegacyMaterialData marks a texture without a slot with 0.");
      m_activeDrawCallState.materialData.setColorTexture(textureID, TextureRef(pTexInfo->GetSampleView(srgb)), sampler,
        computeResourceSlotId(shaderSampler.first, DxsoBindingType::Image, uint32_t(shaderSampler.second)));

      if (textureID == 0 && WorldSpaceCapture::logChangingConstants() && m_loggedTextureQuality.size() < 40 &&
          m_loggedTextureQuality.insert(pTexInfo->GetImage()->getHash()).second) {
        const Rc<DxvkImageView>& view = pTexInfo->GetSampleView(srgb);
        const DxvkSamplerCreateInfo& samplerInfo = sampler->info();
        Logger::info(str::format("[TextureQuality] 0x", std::hex, pTexInfo->GetImage()->getHash(), std::dec,
                                 " d3d9 ", pTexInfo->Desc()->Width, "x", pTexInfo->Desc()->Height, " mips ", pTexInfo->Desc()->MipLevels,
                                 " format ", pTexInfo->Desc()->Format,
                                 " | image ", view->image()->info().extent.width, "x", view->image()->info().extent.height,
                                 " mips ", view->image()->info().mipLevels,
                                 " | view mips ", view->info().minLevel, "+", view->info().numLevels,
                                 " | sampler min ", uint32_t(samplerInfo.minFilter), " mip mode ", uint32_t(samplerInfo.mipmapMode),
                                 " lod ", samplerInfo.mipmapLodMin, "..", samplerInfo.mipmapLodMax, " bias ", samplerInfo.mipmapLodBias,
                                 " aniso ", samplerInfo.useAnisotropy ? samplerInfo.maxAnisotropy : 0.f,
                                 " | maxMipLevel ", d3d9State().samplerStates[stage][D3DSAMP_MAXMIPLEVEL]));
      }

      ++textureID;
    }

    const bool shaderMaterial = !FixedFunction && m_worldSpaceDraw.active;
    if (shaderMaterial) {
      // Programmable shaders do not consume fixed-function combiners, UV transforms or texgen state.
      auto& material = m_activeDrawCallState.materialData;
      auto& transforms = m_activeDrawCallState.transformData;
      transforms.textureTransform = Matrix4();
      transforms.texgenMode = TexGenMode::None;
      material.tFactor = 0xffffffff;
      material.isTextureFactorBlend = false;
      const auto* pPixelShader = d3d9State().pixelShader != nullptr ? d3d9State().pixelShader->GetCommonShader() : nullptr;
      const DxsoBaseColor base = pPixelShader != nullptr ? pPixelShader->GetBaseColor(WorldSpaceCapture::recoverLitMaterials()) : DxsoBaseColor {};
      const uint32_t scale = base.valid ? uint32_t(base.gain)
        : pPixelShader != nullptr ? pPixelShader->GetTextureModulationScale() : 0;
      const auto& outputs = d3d9State().vertexShader->GetCommonShader()->GetOsgn();
      bool vertexColor = false;
      if (WorldSpaceCapture::captureVertexColor() || (WorldSpaceCapture::recoverLitMaterials() && base.valid && base.vertexColor)) {
        for (uint32_t i = 0; i < outputs.elemCount; ++i) {
          vertexColor |= outputs.elems[i].semantic.usage == DxsoUsage::Color && outputs.elems[i].semantic.usageIndex == 0;
        }
      }
      if (base.valid) { vertexColor &= base.vertexColor; }
      if (WorldSpaceCapture::recoverLitMaterials() && base.valid && vertexColor) { material.isVertexColorBakedLighting = false; }
      material.textureColorArg1Source = RtTextureArgSource::Texture;
      material.textureColorArg2Source = vertexColor ? RtTextureArgSource::VertexColor0 : RtTextureArgSource::None;
      material.textureColorOperation = scale == 4 ? DxvkRtTextureOperation::Modulate4x
        : scale == 2 ? DxvkRtTextureOperation::Modulate2x : DxvkRtTextureOperation::Modulate;
      // A recovered RGB product does not establish opacity. Some COLOR0 outputs have no alpha component.
      const bool vertexAlpha = !base.valid && scale && vertexColor;
      material.textureAlphaArg1Source = RtTextureArgSource::Texture;
      material.textureAlphaArg2Source = vertexAlpha ? RtTextureArgSource::VertexColor0 : RtTextureArgSource::None;
      material.textureAlphaOperation = vertexAlpha ? DxvkRtTextureOperation::Modulate : DxvkRtTextureOperation::SelectArg1;
      if (!applyShaderAlphaTest(autoMaterialWithoutColor ? kNoAlbedoStage : firstStage)) {
        m_worldSpaceDraw = WorldSpaceCaptureDraw();
        return false;
      }
    } else {
      setTextureStageState(d3d9State(), firstStage, useStageTextureFactorBlending, useMultipleStageTextureFactorBlending,
                           m_activeDrawCallState.materialData, m_activeDrawCallState.transformData);
    }
    if (!FixedFunction) {
      applyMaterialColor();
      applyPbrTextures();
      applyShaderEmission();
    }

    m_colorTextureStage = firstStage;

    if (d3d9State().textures[firstStage]) {
      // Track the texture hash before checking if it should be ignored
      // This ensures we track all textures sent by the game, not just the ones that are actually rendered.
      const XXH64_hash_t textureHash = m_activeDrawCallState.materialData.getColorTexture().getImageHash();

      // A shader material without a color texture takes its texture categories from the draw's first texture, so
      // texture tags such as ignore and hide still apply to it.
      const XXH64_hash_t categoryHash = autoMaterialWithoutColor
        ? GetCommonTexture(d3d9State().textures[firstStage])->GetImage()->getHash()
        : textureHash;

      // The cached categories include the SmoothNormals bit.
      const CategoryFlags& textureCategories = getTextureListInfo(categoryHash)->categories;
      m_activeDrawCallState.setupCategoriesForTexture(&textureCategories);

      if (textureHash != kEmptyHash && lookupHash(RtxOptions::glowTextures(), textureHash)) {
        applyGlow();
      }

      if (!FixedFunction && WorldSpaceCapture::autoCategories() && textureCategories.isClear() &&
          !getTextureListInfo(categoryHash)->rasterParticle) {
        applyAutoCategories();
      }
      // rtx.trackHashUsageOnlyWhenNeeded: no per-draw command while no hash checker component reads it.
      if (textureHash != kEmptyHash && frontend::assetUseWanted()) {
        m_parent->EmitCs([textureHash](DxvkContext* ctx) {
          frontend::SceneInterface { *static_cast<RtxContext*>(ctx) }.reportAssetUse(frontend::AssetUse::Material, textureHash);
        });
      }
      
      // Check if an ignore texture is bound
      if (m_activeDrawCallState.getCategoryFlags().test(InstanceCategories::Ignore)) {
        return false;
      }

      if (m_activeDrawCallState.testCategoryFlags(InstanceCategories::Terrain)) {
        if (RtxOptions::terrainAsDecalsEnabledIfNoBaker() && !TerrainBaker::enableBaking()) {

          m_activeDrawCallState.removeCategory(InstanceCategories::Terrain);
          m_activeDrawCallState.setCategory(InstanceCategories::DecalStatic, true);

          // modulate to compensate the multilayer blending
          DxvkRtTextureOperation& texop = m_activeDrawCallState.materialData.textureColorOperation;
          if (RtxOptions::terrainAsDecalsAllowOverModulate()) {
            if (texop == DxvkRtTextureOperation::Modulate2x || texop == DxvkRtTextureOperation::Modulate4x) {
              texop = DxvkRtTextureOperation::Force_Modulate2x;
            }
          }
        }
      }

      if (!m_forceGeometryCopy && RtxOptions::alwaysCopyDecalGeometries()) {
        // Only poke decal hashes when option is enabled.
        m_forceGeometryCopy |= m_activeDrawCallState.testCategoryFlags(CATEGORIES_REQUIRE_GEOMETRY_COPY);
      }
    }

    m_texcoordIndex = shaderMaterial ? 0 : d3d9State().textureStages[firstStage][DXVK_TSS_TEXCOORDINDEX];

    return true;
  }

  PrepareDrawFlags D3D9Rtx::PrepareDrawGeometryForRT(const bool indexed, const DrawContext& context) {
    if (!RtxOptions::enableRaytracing() || !m_enableDrawCallConversion) {
      return PrepareDrawFlag::PreserveDrawCallAndItsState;
    }

#if REMIX_D3D9_FRONTEND
    const perf::ApiScope perfPrepareScope { perf::Api::D3D9PrepareRT }; // [PerfApi] rtx.profile.detailedLogging
    m_parent->PrepareTextures();

    IndexContext indices;
    if (indexed) {
      D3D9CommonBuffer* ibo = GetCommonBuffer(d3d9State().indices);
      assert(ibo != nullptr);

      indices.ibo = ibo;
      indices.indexBuffer = ibo->GetMappedSlice();
      indices.indexType = DecodeIndexType(ibo->Desc()->Format);
    }

    // Copy over the vertex buffers that are actually required
    VertexContext vertices[caps::MaxStreams];
    for (uint32_t i = 0; i < caps::MaxStreams; i++) {
      const auto& dx9Vbo = d3d9State().vertexBuffers[i];
      auto* vbo = GetCommonBuffer(dx9Vbo.vertexBuffer);
      if (vbo != nullptr) {
        vertices[i].stride = dx9Vbo.stride;
        vertices[i].offset = dx9Vbo.offset;
        vertices[i].buffer = vbo->GetBufferSlice<D3D9_COMMON_BUFFER_TYPE_MAPPING>();
        vertices[i].mappedSlice = vbo->GetMappedSlice();
        vertices[i].pVBO = vbo;

        // If staging upload has been enabled on a buffer then previous buffer lock:
        //   a) triggered a pipeline stall (overlapped mapped ranges, improper flags etc)
        //   b) does not have D3DLOCK_DONOTWAIT, or was in use at Map()
        // 
        // Buffers with staged uploads may have contents valid ONLY until next Map().
        // We must NOT use such buffer directly and have to always copy the contents.
        vertices[i].canUseBuffer = vbo->DoesStagingBufferUploads() == false;
      }
    }

    // internalPrepareDraw, with the D3D9 frontend's early change test between its head and its body.
    PrepareDrawFlags flags = 0;
    m_censusUi = false;
    collectShaderLight();
    if (!prepareDrawHead(context, flags)) {
      recordDrawCensus(flags);
      return countPrepareOutcome(flags);
    }
    const bool perDraw = perDrawMarked();
    const auto* vertexShader = d3d9State().vertexShader != nullptr ? d3d9State().vertexShader->GetCommonShader() : nullptr;
    const auto* pixelShader = d3d9State().pixelShader != nullptr ? d3d9State().pixelShader->GetCommonShader() : nullptr;
    // A draw whose shaders carry lights is prepared every frame, so its lights are submitted every frame.
    const bool vertexLights = (ShaderLights::vertexShaderLights() && vertexShader && vertexShader->GetMath() &&
                               !vertexShader->GetMath()->pointLights.empty()) ||
                              (ShaderLights::pixelShaderLights() && pixelShader && pixelShader->GetMath() &&
                               !pixelShader->GetMath()->pointLights.empty());
    if (!perDraw && !vertexLights && tryEarlySkip(indices, vertices, context, flags)) {
      recordDrawCensus(flags);
      return countPrepareOutcome(flags);
    }
    flags = prepareDrawBody(indices, vertices, context);
    if ((flags & PrepareDrawFlag::CommitToRayTracing) && perDraw) {
      m_frontendDecision = m_frontendApp.perDraw(frontendFog());
    } else if (flags & PrepareDrawFlag::CommitToRayTracing) {
      observeFrontendInputs(indices, vertices, context, false, flags);
    }
    recordDrawCensus(flags);
    return countPrepareOutcome(flags);
#else
    return PrepareDrawFlag::PreserveDrawCallAndItsState;
#endif
  }

#if REMIX_D3D9_FRONTEND
  namespace {
    // Rings and CPU-refilled buffers. Their draws move through the buffer, so they are identified by the coarse key,
    // or for an index ring by the content of the drawn range.
    // Buffers refilled in place without a discard count as dynamic only while the world-space capture runs, since its
    // unchanged-capture test needs them.
    bool dynamicBuffer(const D3D9CommonBuffer& buffer, bool worldSpaceCapture) {
      return (buffer.Desc()->Usage & D3DUSAGE_DYNAMIC) != 0 || buffer.remixDiscards > 1 ||
             (buffer.remixRewriteFrames > 2 && worldSpaceCapture);
    }
  }

  XXH64_hash_t D3D9Rtx::captureInputsKey(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                         const DrawContext& drawContext) {
    XXH64_hash_t key = kEmptyHash;
    const auto mix = [&key](const auto& value) {
      key = XXH3_64bits_withSeed(&value, sizeof(value), key);
    };
    for (uint32_t i = 0; i < caps::MaxStreams; i++) {
      const VertexContext& stream = vertexContext[i];
      if (stream.pVBO == nullptr) {
        continue;
      }
      if (dynamicBuffer(*stream.pVBO, worldSpaceCaptureEnabled())) {
        return kEmptyHash;
      }
      const uint64_t parts[5] = { i, stream.pVBO->remixResourceId, stream.pVBO->remixContentVersion, stream.offset, stream.stride };
      mix(parts);
    }
    if (indexContext.ibo != nullptr) {
      if (dynamicBuffer(*indexContext.ibo, worldSpaceCaptureEnabled())) {
        return kEmptyHash;
      }
      const uint64_t parts[2] = { indexContext.ibo->remixResourceId, indexContext.ibo->remixContentVersion };
      mix(parts);
    }
    const int64_t range[6] = { drawContext.BaseVertexIndex, drawContext.StartIndex, drawContext.PrimitiveCount,
                               drawContext.MinVertexIndex, drawContext.NumVertices, int64_t(drawContext.PrimitiveType) };
    mix(range);
    mix(reinterpret_cast<uintptr_t>(d3d9State().vertexDecl.ptr()));

    mix(d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash());
    DxsoConstantMask kept;
    key = hashVertexShaderConstants(key, keptConstants(kept));

    mix(m_activeDrawCallState.materialData.getHash());
    mix(m_activeDrawCallState.getCategoryFlags().raw());
    return key == kEmptyHash ? 1 : key;
  }

  void D3D9Rtx::fillFrontendIdentity(translator::DrawInputs& in, const IndexContext& indexContext,
                                     const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext,
                                     bool userPointer) {
    using translator::DrawInputs;
    for (uint32_t i = 0; i < caps::MaxStreams && i < DrawInputs::kMaxStreams; i++) {
      const VertexContext& stream = vertexContext[i];
      if (stream.pVBO != nullptr) {
        in.streams[i].buffer = { stream.pVBO->remixResourceId, stream.pVBO->remixContentVersion };
        if (dynamicBuffer(*stream.pVBO, worldSpaceCaptureEnabled())) {
          in.flags |= DrawInputs::kDynamicSource;
        }
      } else if (!(userPointer && i == 0)) {
        continue;
      }
      in.streams[i].offset = stream.offset;
      in.streams[i].stride = stream.stride;
      in.streamMask |= 1u << i;
    }
    if (indexContext.ibo != nullptr) {
      in.indices = { indexContext.ibo->remixResourceId, indexContext.ibo->remixContentVersion };
      if (dynamicBuffer(*indexContext.ibo, worldSpaceCaptureEnabled())) {
        // A ring's version changes at every refill, so the drawn range is compared by content.
        // A range that cannot be read from the host keeps the dynamic-source identity.
        const XXH64_hash_t content = hashIndexRange(indexContext, drawContext);
        if (content != 0) {
          in.indices.version = content;
          in.flags |= DrawInputs::kIndexContent;
        } else {
          in.flags |= DrawInputs::kDynamicSource;
        }
      }
    }
    in.indexBits = indexContext.indexType == VK_INDEX_TYPE_UINT16 ? 16
                 : indexContext.indexType == VK_INDEX_TYPE_UINT32 ? 32 : 0;
    in.baseVertex = drawContext.BaseVertexIndex;
    in.startIndex = drawContext.StartIndex;
    in.primitiveCount = drawContext.PrimitiveCount;
    in.minVertexIndex = drawContext.MinVertexIndex;
    in.numVertices = drawContext.NumVertices;
    in.primitiveType = uint32_t(drawContext.PrimitiveType);

    const bool programmableVS = m_parent->UseProgrammableVS();
    if (programmableVS && d3d9State().vertexShader != nullptr) {
      in.vsBytecode = d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash();
      const uint64_t constantsVersion = m_parent->GetRemixVsConstantsVersion();
      // The kept registers depend on the pixel shader's selectors as well, so they are part of the cache key.
      DxsoConstantMask kept;
      const DxsoConstantMask* pKept = keptConstants(kept);
      XXH64_hash_t mask = pKept != nullptr ? XXH3_64bits(pKept, sizeof(*pKept)) : 0;
      // The world values of a camera-relative draw also depend on the camera position.
      for (const auto& [reg, value] : m_worldSpaceDraw.stableRegisters) {
        mask = XXH3_64bits_withSeed(&value, sizeof(value), mask + reg);
      }
      if (constantsVersion != m_frontendVsConstantsVersion || in.vsBytecode != m_frontendVsConstantsShader ||
          mask != m_frontendVsConstantsMask) {
        // The registers this shader can read, as the VertexShader geometry hash component takes them.
        m_frontendVsConstantsVersion = constantsVersion;
        m_frontendVsConstantsShader = in.vsBytecode;
        m_frontendVsConstantsMask = mask;
        m_frontendVsConstantsHash = hashVertexShaderConstants(0, pKept);
      }
      in.vsConstants = m_frontendVsConstantsHash;
      if (m_parent->m_vsShaderMasks.samplerMask & m_parent->m_activeTextures) {
        in.flags |= DrawInputs::kVertexTextures;
      }
      if (useVertexCapture()) {
        // The capture output is object space through the inverses of these (prepareVertexCapture), so a change of
        // any of them changes the captured positions even with the same constants. The world matrix is included so a
        // captured draw is never treated as a move.
        const Matrix4* t = d3d9State().transforms.data();
        XXH64_hash_t m = XXH3_64bits_withSeed(&t[GetTransformIndex(D3DTS_WORLD)], sizeof(Matrix4), in.vsConstants);
        m = XXH3_64bits_withSeed(&t[GetTransformIndex(D3DTS_VIEW)], sizeof(Matrix4), m);
        in.vsConstants = XXH3_64bits_withSeed(&t[GetTransformIndex(D3DTS_PROJECTION)], sizeof(Matrix4), m);
      }
    }
    if (d3d9State().pixelShader != nullptr) {
      in.psBytecode = d3d9State().pixelShader->GetCommonShader()->GetBytecodeHash();
    }
    if (d3d9State().vertexDecl != nullptr) {
      in.declaration = d3d9State().vertexDecl->GetRemixElementsHash();
    }
    in.extra = hashDrawExtras();
    // Fixed-function skinning, the bone matrices the draw's vertices use (a new pose is a change). When the blend
    // indices cannot be read, every bone set so far is hashed.
    if (!programmableVS && d3d9State().renderStates[D3DRS_VERTEXBLEND] != D3DVBF_DISABLE) {
      uint32_t firstBone = 0;
      uint32_t boneCount = 0;
      const bool rangeKnown = usedBoneRange(vertexContext, drawContext, firstBone, boneCount);
      if (!rangeKnown) {
        firstBone = 0;
        boneCount = (m_maxBone > 0 ? m_maxBone : 255) + 1;
      }
      const Matrix4* bones = d3d9State().transforms.data() + GetTransformIndex(D3DTS_WORLDMATRIX(firstBone));
      in.boneHash = XXH3_64bits(bones, boneCount * sizeof(Matrix4)) | 1;
      // The place of the used bones tells apart characters whose first bone sits at the same place (a root bone at the
      // origin). Without a known range the palette holds other models' bones too, so only the first one is used.
      if (!translator::skinPlacement(bones, rangeKnown ? boneCount : 1, in.skinPosition, in.skinRadius)) {
        in.skinPosition = Vector3(0.f);
        in.skinRadius = 0.f;
      }
      in.skinNonFinite = rangeKnown && !translator::bonesFinite(bones, boneCount);
      in.skinFirstBone = firstBone;
      in.skinBoneCount = rangeKnown ? boneCount : 0;
    }
    in.flags |= (userPointer ? DrawInputs::kUserPointer | DrawInputs::kDynamicSource : 0)
             | (programmableVS ? DrawInputs::kProgrammableVS : 0)
             | (!programmableVS && d3d9State().renderStates[D3DRS_VERTEXBLEND] != D3DVBF_DISABLE ? DrawInputs::kSkinned : 0);
  }

  bool D3D9Rtx::usedBoneRange(const VertexContext vertexContext[caps::MaxStreams], const DrawContext& drawContext,
                              uint32_t& firstBone, uint32_t& boneCount) {
    uint32_t numBonesPerVertex = 0;
    switch (d3d9State().renderStates[D3DRS_VERTEXBLEND]) {
    case D3DVBF_0WEIGHTS: numBonesPerVertex = 1; break;
    case D3DVBF_1WEIGHTS: numBonesPerVertex = 2; break;
    case D3DVBF_2WEIGHTS: numBonesPerVertex = 3; break;
    case D3DVBF_3WEIGHTS: numBonesPerVertex = 4; break;
    default: return false;
    }
    const D3D9VertexDecl* decl = d3d9State().vertexDecl.ptr();
    const bool indexed = decl != nullptr && decl->TestFlag(D3D9VertexDeclFlag::HasBlendIndices) &&
                         d3d9State().renderStates[D3DRS_INDEXEDVERTEXBLENDENABLE];
    if (!indexed) {
      // Without blend indices, vertex blending uses the first numBonesPerVertex world matrices.
      firstBone = 0;
      boneCount = numBonesPerVertex;
      return true;
    }

    const D3DVERTEXELEMENT9* element = nullptr;
    for (const auto& e : decl->GetElements()) {
      if (e.Usage == D3DDECLUSAGE_BLENDINDICES && e.UsageIndex == 0) {
        element = &e;
        break;
      }
    }
    if (element == nullptr || element->Stream >= caps::MaxStreams) {
      return false;
    }
    const VertexContext& stream = vertexContext[element->Stream];
    const int64_t firstVertex = int64_t(drawContext.BaseVertexIndex) + drawContext.MinVertexIndex;
    if (stream.mappedSlice.handle == VK_NULL_HANDLE || stream.mappedSlice.mapPtr == nullptr || stream.stride == 0 ||
        firstVertex < 0 || drawContext.NumVertices == 0) {
      return false;
    }
    // The vertex range the draw declares, which contains the vertices processSkinning scans.
    const VkDeviceSize start = VkDeviceSize(stream.offset) + VkDeviceSize(stream.stride) * VkDeviceSize(firstVertex) + element->Offset;
    const VkDeviceSize end = start + VkDeviceSize(stream.stride) * (drawContext.NumVertices - 1) + numBonesPerVertex;
    if (end > stream.mappedSlice.length) {
      return false;
    }

    // Skinned meshes sit in static buffers, so the range is scanned once per buffer version.
    XXH64_hash_t memoKey = 0;
    if (stream.pVBO != nullptr) {
      const uint64_t parts[5] = { stream.pVBO->remixResourceId, stream.pVBO->remixContentVersion, start,
                                  (uint64_t(stream.stride) << 32) | drawContext.NumVertices, numBonesPerVertex };
      memoKey = XXH3_64bits(parts, sizeof(parts));
      const auto found = m_boneRangeCache.find(memoKey);
      if (found != m_boneRangeCache.end()) {
        firstBone = found->second.first;
        boneCount = found->second.second;
        return true;
      }
    }
    int minBoneIndex = 0;
    int maxBoneIndex = 0;
    const uint8_t* pBlendIndices = static_cast<const uint8_t*>(stream.mappedSlice.mapPtr) + start;
    if (!getMinMaxBoneIndices(pBlendIndices, stream.stride, drawContext.NumVertices, numBonesPerVertex, minBoneIndex, maxBoneIndex)) {
      minBoneIndex = 0;
      maxBoneIndex = 0;
    }
    firstBone = uint32_t(minBoneIndex);
    boneCount = uint32_t(maxBoneIndex - minBoneIndex + 1);
    if (memoKey != 0) {
      if (m_boneRangeCache.size() >= kMaxBoneRangeCacheEntries) {
        m_boneRangeCache.clear();
      }
      m_boneRangeCache.emplace(memoKey, std::make_pair(firstBone, boneCount));
    }
    return true;
  }

  XXH64_hash_t D3D9Rtx::hashIndexRange(const IndexContext& indexContext, const DrawContext& drawContext) {
    const uint32_t indexSize = indexContext.indexType == VK_INDEX_TYPE_UINT16 ? 2
                             : indexContext.indexType == VK_INDEX_TYPE_UINT32 ? 4 : 0;
    if (indexSize == 0 || indexContext.indexBuffer.mapPtr == nullptr) {
      return 0;
    }
    const VkDeviceSize offset = VkDeviceSize(drawContext.StartIndex) * indexSize;
    const VkDeviceSize size = VkDeviceSize(GetVertexCount(drawContext.PrimitiveType, drawContext.PrimitiveCount)) * indexSize;
    if (size == 0 || offset + size > indexContext.indexBuffer.length) {
      return 0;
    }
    // tryEarlySkip and observeFrontendInputs both describe the same draw, so the last range is kept.
    IndexRangeHash key;
    key.resourceId = indexContext.ibo->remixResourceId;
    key.version = indexContext.ibo->remixContentVersion;
    key.offset = offset;
    key.size = size;
    key.primitiveCount = drawContext.PrimitiveCount;
    if (m_lastIndexRange.hash != 0 && m_lastIndexRange.resourceId == key.resourceId && m_lastIndexRange.version == key.version &&
        m_lastIndexRange.offset == key.offset && m_lastIndexRange.size == key.size &&
        m_lastIndexRange.primitiveCount == key.primitiveCount) {
      return m_lastIndexRange.hash;
    }
    const uint8_t* pIndices = static_cast<const uint8_t*>(indexContext.indexBuffer.mapPtr) + offset;
    key.hash = XXH3_64bits_withSeed(pIndices, size_t(size), drawContext.PrimitiveCount) | 1;
    m_lastIndexRange = key;
    return key.hash;
  }

  void D3D9Rtx::describeContent(translator::DrawInputs& in, const IndexContext& indexContext,
                                const VertexContext vertexContext[caps::MaxStreams]) const {
    using translator::DrawInputs;
    // The range processVertices copied. The geometry hashes are computed on the geometry workers and are not ready on
    // this thread, so a dynamic stream's range is hashed here.
    const uint64_t vertexCount = m_activeDrawCallState.getGeometryData().vertexCount;
    if (vertexCount == 0) {
      return;
    }
    uint64_t versions[DrawInputs::kMaxStreams] = {};
    for (uint32_t i = 0; i < caps::MaxStreams && i < DrawInputs::kMaxStreams; i++) {
      const VertexContext& stream = vertexContext[i];
      if (!(in.streamMask & (1u << i)) || stream.pVBO == nullptr) {
        continue;
      }
      const int64_t start = int64_t(stream.offset) + int64_t(stream.stride) * int64_t(m_preparedVertexOffset);
      const uint64_t size = uint64_t(stream.stride) * vertexCount;
      if (dynamicBuffer(*stream.pVBO, worldSpaceCaptureEnabled())) {
        const VkDeviceSize length = stream.mappedSlice.length;
        if (stream.mappedSlice.mapPtr == nullptr || stream.stride == 0 || start < 0 || uint64_t(start) >= length) {
          return;
        }
        // As in processVertices, the last vertex's stride may reach past the buffer.
        const size_t available = size_t(std::min<uint64_t>(size, length - uint64_t(start)));
        const uint8_t* pData = static_cast<const uint8_t*>(stream.mappedSlice.mapPtr) + start;
        versions[i] = XXH3_64bits_withSeed(pData, available, size) | 1;
      } else {
        // A buffer the application does not rewrite: its version and the range read from it.
        const uint64_t parts[3] = { in.streams[i].buffer.version, uint64_t(start), size };
        versions[i] = XXH3_64bits(parts, sizeof(parts)) | 1;
      }
    }
    uint64_t indexVersion = in.indices.version;
    if (indexContext.ibo != nullptr && !(in.flags & DrawInputs::kIndexContent)) {
      if (dynamicBuffer(*indexContext.ibo, worldSpaceCaptureEnabled())) {
        return;
      }
      const uint64_t parts[3] = { in.indices.version, in.startIndex, in.primitiveCount };
      indexVersion = XXH3_64bits(parts, sizeof(parts)) | 1;
    }

    for (uint32_t i = 0; i < DrawInputs::kMaxStreams; i++) {
      if (versions[i] != 0) {
        in.streams[i].buffer.version = versions[i];
      }
    }
    in.indices.version = indexVersion;
    in.flags |= DrawInputs::kContent;
  }

  XXH64_hash_t D3D9Rtx::hashDrawExtras() const {
    const struct {
      DWORD clipPlaneEnable;
      D3DVIEWPORT9 viewport;
    } head { d3d9State().renderStates[D3DRS_CLIPPLANEENABLE], d3d9State().viewport };
    static_assert(sizeof(head) == 7 * 4, "no implicit padding");
    XXH64_hash_t h = XXH3_64bits(&head, sizeof(head));
    h = XXH3_64bits_withSeed(d3d9State().clipPlanes.data(), sizeof(d3d9State().clipPlanes), h);
    // The texcoord index of each stage picks the texcoord element that preparation reads (processTextures).
    std::array<DWORD, caps::TextureStageCount> texcoordIndices;
    for (uint32_t stage = 0; stage < caps::TextureStageCount; ++stage) {
      texcoordIndices[stage] = d3d9State().textureStages[stage][DXVK_TSS_TEXCOORDINDEX];
    }
    h = XXH3_64bits_withSeed(texcoordIndices.data(), sizeof(texcoordIndices), h);
    return XXH3_64bits_withSeed(d3d9State().streamFreq.data(), sizeof(d3d9State().streamFreq), h);
  }

  translator::EarlyKey D3D9Rtx::buildEarlyKey(const translator::DrawInputs& in, const Matrix4& objectToWorld) const {
    // A superset of what prepareDrawBody reads. A false "changed" costs one
    // preparation; a false "same" would freeze a change, which rtx.d3d9v2.earlyChangeTestSelfCheckFrames looks for.
    using translator::DrawInputs;
    const Direct3DState9& s = d3d9State();
    XXH64_hash_t h = in.objectKey();
    for (uint32_t i = 0; i < DrawInputs::kMaxStreams; ++i) {
      if (in.streamMask & (1u << i)) {
        h = XXH3_64bits_withSeed(&in.streams[i].buffer.version, sizeof(uint64_t), h);
      }
    }
    const struct {
      uint64_t indexVersion;
      XXH64_hash_t psBytecode;
      XXH64_hash_t extra;
      uint64_t optionGeneration;
      uint32_t flags;
      uint32_t alphaSwizzle;
      uint32_t skyByDrawCallId;
      uint32_t raytracedRenderTarget;
    } misc {
      in.indices.version, in.psBytecode, in.extra, g_rtxOptionResolveGeneration.load(std::memory_order_acquire),
      uint32_t(in.flags), (m_parent->m_alphaSwizzleRTs & (1 << kRenderTargetIndex)) ? 1u : 0u,
      m_activeDrawCallState.drawCallID < RtxOptions::skyDrawcallIdThreshold() ? 1u : 0u,
      (m_activeDrawCallState.isUsingRaytracedRenderTarget ? 1u : 0u) | (m_activeDrawCallState.isDrawingToRaytracedRenderTarget ? 2u : 0u)
    };
    static_assert(sizeof(misc) == 48, "no implicit padding");
    h = XXH3_64bits_withSeed(&misc, sizeof(misc), h);
    h = XXH3_64bits_withSeed(s.renderStates.data(), sizeof(s.renderStates), h);
    h = XXH3_64bits_withSeed(s.textureStages.data(), sizeof(s.textureStages), h);
    h = XXH3_64bits_withSeed(&s.material, sizeof(s.material), h);
    // Vertex capture: the VS constants in use and the matrices the capture constants invert (fillFrontendIdentity).
    h = XXH3_64bits_withSeed(&in.vsConstants, sizeof(in.vsConstants), h);
    for (uint32_t i = 0; i < 8; ++i) {
      const Matrix4& t = s.transforms[GetTransformIndex(D3DTRANSFORMSTATETYPE(D3DTS_TEXTURE0 + i))];
      h = XXH3_64bits_withSeed(&t, sizeof(t), h);
    }
    // EarlyKey::signature, from the material, the counts and the texture hashes below.
    const uint64_t counts = (uint64_t(in.primitiveCount) << 32) | in.numVertices;
    XXH64_hash_t signature = XXH3_64bits_withSeed(&s.material, sizeof(s.material), counts);

    // Bound textures: which image, its hash (what material identity uses) and its sampler state.
    for (uint32_t idx : bit::BitMask(m_parent->m_activeTextures)) {
      if (idx >= s.textures.size() || s.textures[idx] == nullptr) {
        continue;
      }
      D3D9CommonTexture* texture = GetCommonTexture(s.textures[idx]);
      const DxvkImage* image = texture != nullptr ? texture->GetImage().ptr() : nullptr;
      const struct {
        uint64_t image;
        XXH64_hash_t hash;
        uint64_t sampler;
      } bound { reinterpret_cast<uint64_t>(image), image != nullptr ? image->getHash() : 0, idx };
      h = XXH3_64bits_withSeed(&bound, sizeof(bound), h);
      h = XXH3_64bits_withSeed(s.samplerStates[idx].data(), sizeof(s.samplerStates[idx]), h);
      signature = XXH3_64bits_withSeed(&bound.hash, sizeof(bound.hash), signature);
    }
    translator::EarlyKey key;
    key.signature = signature;
    key.preKeyNoWorld = h;
    key.preKey = XXH3_64bits_withSeed(&objectToWorld, sizeof(objectToWorld), h);
    key.objectToWorld = objectToWorld;
    return key;
  }

  bool D3D9Rtx::perDrawMarked() const {
    const uint32_t state = m_frontendApp.perDrawRenderState();
    if (state == 0 || state >= d3d9State().renderStates.size()) {
      return false;
    }
    const uint32_t value = d3d9State().renderStates[state];
    const uint32_t unmarked = m_frontendApp.perDrawUnmarkedValue();
    return (unmarked == 0 || value != unmarked) && (value & m_frontendApp.perDrawMask()) != 0;
  }

  translator::FogRecord D3D9Rtx::frontendFog() const {
    const FogState& fog = m_activeDrawCallState.getFogState();
    translator::FogRecord record;
    record.mode = static_cast<uint32_t>(fog.mode);
    record.color = fog.color;
    record.scale = fog.scale;
    record.end = fog.end;
    record.density = fog.density;
    return record;
  }

  void D3D9Rtx::sendFrontendCamera(const frontends::d3d9::Decision& decision, const Matrix4& worldToView, const Matrix4& viewToProjection,
                                   const frontends::d3d9::CameraSource& source) {
    m_activeDrawCallState.hasSkinningView = decision.hasSkinningView;
    m_activeDrawCallState.skinningViewThisFrame = decision.skinningViewThisFrame;
    m_activeDrawCallState.skinningWorldToView = decision.skinningWorldToView;
    if (decision.cameraType == frontends::d3d9::Decision::kNoCamera) {
      return;
    }
    m_activeDrawCallState.cameraType = translator::CameraClass(decision.cameraType);
    if (decision.feedCamera) {
      m_parent->EmitCs([type = translator::CameraClass(decision.cameraType), worldToView, viewToProjection, source](DxvkContext* ctx) {
        frontends::d3d9::applyDrawCamera(*static_cast<RtxContext*>(ctx), translator::toView(type), worldToView, viewToProjection, source);
      });
    }
  }

  bool D3D9Rtx::tryEarlySkip(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                             const DrawContext& drawContext, PrepareDrawFlags& flags) {
    using namespace frontends::d3d9;
    using translator::DrawInputs;
    // Fixed-function draws, and vertex-captured shader draws. Skinned and UP draws change by definition and are
    // always prepared.
    const bool programmableVS = m_parent->UseProgrammableVS();
    if (programmableVS && !useVertexCapture()) {
      return false;
    }
    // The pre-key holds the fixed-function transforms, which a world-space captured draw does not use.
    if (programmableVS && worldSpaceCaptureEnabled()) {
      return false;
    }
    const perf::ApiScope perfPreKeyScope { perf::Api::D3D9PreKey }; // [PerfApi] rtx.profile.detailedLogging
    const bool timed = m_frontendApp.statsActive();
    const auto start = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();

    DrawInputs identity;
    fillFrontendIdentity(identity, indexContext, vertexContext, drawContext, false);
    // Changing data (dynamic / user-pointer streams), fixed-function bones (not in the pre-key) and vertex shaders
    // that sample textures (whose content the pre-key cannot see) are always prepared.
    if (!identity.versioned() ||
        (identity.flags & (DrawInputs::kDynamicSource | DrawInputs::kSkinned | DrawInputs::kVertexTextures))) {
      return false;
    }
    // The transforms as processRenderState derives them (shader draws use the world matrix only with
    // rtx.useWorldMatricesForShaders).
    DrawCallTransforms transforms;
    transforms.objectToWorld = !programmableVS || useWorldMatricesForShaders()
      ? d3d9State().transforms[GetTransformIndex(D3DTS_WORLD)] : Matrix4();
    transforms.worldToView = d3d9State().transforms[GetTransformIndex(D3DTS_VIEW)];
    transforms.viewToProjection = d3d9State().transforms[GetTransformIndex(D3DTS_PROJECTION)];
    transforms.objectToView = transforms.worldToView * transforms.objectToWorld;
    transforms.sanitize();
    translator::CameraInputs camera = frontendCameraInputs(transforms);
    camera.mainFovHint = m_activeDrawCallState.shaderMainFov;
    // A world matrix the CS thread rebuilds from the reference camera depends on more than the pre-key holds, so such a
    // draw is always prepared (decide compares the reference camera).
    if (camera.preCombined) {
      return false;
    }

    translator::EarlyKey key = buildEarlyKey(identity, camera.objectToWorld);
    if (timed) {
      key.preKeyNs = std::max<uint64_t>(1, uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - start).count()));
    }

    camera.maxZ = std::clamp(d3d9State().viewport.MaxZ, 0.0f, 1.0f);
    camera.drawingToRaytracedRenderTarget = m_activeDrawCallState.isDrawingToRaytracedRenderTarget;

    SkyDetectInputs sky;
    sky.worldToView = transforms.worldToView;
    sky.seenCameraPositions = &m_seenCameraPositions;
    sky.prevFrameSeenCameras = uint32_t(m_seenCameraPositionsPrev.size());
    sky.zEnable = d3d9State().renderStates[D3DRS_ZENABLE] == D3DZB_TRUE;

    Decision decision;
    PreparedState stored;
    if (!m_frontendApp.earlyCheck(identity, key, camera, sky, decision, stored)) {
      perf::countD3D9(perf::D3D9Ctr::PreKeyMisses);
      return false;
    }
    perf::countD3D9(perf::D3D9Ctr::PreKeyHits);

    // What the skipped preparation did that later draws or frames depend on.
    updateClipPlanes();
    emitDirtyLights();
    DrawCallState::trackSkyCameraPosition(transforms.worldToView, stored.zWriteEnable, stored.blending, stored.skinned,
                                          m_activeDrawCallState.isDrawingToRaytracedRenderTarget, m_seenCameraPositions);
    if (stored.colorTextureHash != kEmptyHash && frontend::assetUseWanted()) {
      m_parent->EmitCs([textureHash = XXH64_hash_t(stored.colorTextureHash)](DxvkContext* ctx) {
        frontend::SceneInterface { *static_cast<RtxContext*>(ctx) }.reportAssetUse(frontend::AssetUse::Material, textureHash);
      });
    }
    m_activeDrawCallState.vertexBlend = false;  // a skinned draw is never skipped early
    sendFrontendCamera(decision, camera.worldToView, camera.viewToProjection, frontendCameraSource(identity, stored, true));
    m_frontendDecision = decision;
    noteSceneMesh(vertexContext, drawContext, true);
    flags = PrepareDrawFlag::CommitToRayTracing | (stored.applyDrawState ? PrepareDrawFlag::ApplyDrawState : 0);
    return true;
  }

  namespace {
    translator::MaterialIdentityParts materialIdentityParts(const LegacyMaterialData& material) {
      translator::MaterialIdentityParts parts;
      const XXH64_hash_t textures[2] = { material.getColorTexture().getImageHash(), material.getColorTexture2().getImageHash() };
      parts.textures = XXH3_64bits(textures, sizeof(textures));
      const XXH64_hash_t samplers[2] = {
        material.getSampler().ptr() != nullptr ? material.getSampler()->info().calculateHash() : kEmptyHash,
        material.getSampler2().ptr() != nullptr ? material.getSampler2()->info().calculateHash() : kEmptyHash
      };
      parts.samplers = XXH3_64bits(samplers, sizeof(samplers));
      const DxvkBlendMode& b = material.blendMode;
      const uint32_t blend[8] = { uint32_t(b.enableBlending), uint32_t(b.colorSrcFactor), uint32_t(b.colorDstFactor), uint32_t(b.colorBlendOp),
                                  uint32_t(b.alphaSrcFactor), uint32_t(b.alphaDstFactor), uint32_t(b.alphaBlendOp), uint32_t(b.writeMask) };
      parts.blend = XXH3_64bits(blend, sizeof(blend));
      parts.tFactor = material.tFactor;
      parts.alphaTest = (uint32_t(material.alphaTestCompareOp) << 8) | material.alphaTestReferenceValue;
      parts.textureOps = uint32_t(material.textureColorArg1Source) | (uint32_t(material.textureColorArg2Source) << 5) |
                         (uint32_t(material.textureColorOperation) << 10) | (uint32_t(material.textureAlphaArg1Source) << 15) |
                         (uint32_t(material.textureAlphaArg2Source) << 20) | (uint32_t(material.textureAlphaOperation) << 25);
      parts.lighting = (material.isTextureFactorBlend ? 1u : 0u) | (material.isVertexColorBakedLighting ? 2u : 0u);
      return parts;
    }
  }

  void D3D9Rtx::observeFrontendInputs(const IndexContext& indexContext, const VertexContext vertexContext[caps::MaxStreams],
                                      const DrawContext& drawContext, bool userPointer, PrepareDrawFlags flags) {
    using translator::DrawInputs;
    DrawInputs in;
    fillFrontendIdentity(in, indexContext, vertexContext, drawContext, userPointer);
    if (m_worldSpaceDraw.deferSubmission) {
      in.extra = XXH3_64bits_withSeed(&m_worldSpaceDraw.deferredSerial, sizeof(m_worldSpaceDraw.deferredSerial), in.extra);
    }
    if ((in.flags & DrawInputs::kDynamicSource) && !userPointer) {
      describeContent(in, indexContext, vertexContext);
    }

    // Skip, hand over, update or drop.
    const DrawCallTransforms& transforms = m_activeDrawCallState.getTransformData();
    translator::CameraInputs camera = frontendCameraInputs(transforms);
    camera.mainFovHint = m_activeDrawCallState.shaderMainFov;
    camera.allowCameraUpdate = !m_worldSpaceDraw.deferSubmission;

    in.material = m_activeDrawCallState.getMaterialData().computeIdentityHash();
    if (m_worldSpaceDraw.active && WorldSpaceCapture::logChangingConstants() && d3d9State().vertexShader != nullptr) {
      WorldSpaceShaderDraws& shaderDraws = m_worldSpaceShaderDraws[d3d9State().vertexShader->GetCommonShader()->GetBytecodeHash()];
      const XXH64_hash_t key = in.identityKey();
      shaderDraws.newKeys += m_worldSpacePreviousFrameKeys.count(key) == 0 ? 1 : 0;
      shaderDraws.dynamic += in.usesCoarseKey() ? 1 : 0;
      m_worldSpaceFrameKeys.insert(key);
    }
    in.objectToWorld = camera.objectToWorld;
    in.anchor = camera.objectToWorld[3].xyz();
    // A world-space captured draw's world matrix is the identity, so its place comes from the matrix the replay writes or,
    // for a batch, whose mesh holds no place, from the world places among its constants.
    translator::PlaceList places;
    bool placeKnown = false;
    if (m_worldSpaceDraw.active) {
      // The captured positions are written on the GPU after this, so the buffer still holds another draw's.
      in.anchor = m_worldSpaceDraw.placement[3].xyz();
      placeKnown = !isIdentityExact(m_worldSpaceDraw.placement);
      const Vector3 eye = translator::viewEye(camera.worldToView);
      if (!placeKnown && !m_worldSpaceDraw.stableRegisters.empty()) {
        places.pPlaces = m_worldSpaceDraw.stableRegisters.data();
        places.count = m_worldSpaceDraw.stableRegisters.size();
        places.eye = eye;
        for (size_t i = 0; i < places.count && !placeKnown; ++i) {
          const Vector3 place = places.pPlaces[i].second.xyz();
          placeKnown = lengthSqr(place) > 0.f;
          in.anchor = placeKnown ? place : in.anchor;
        }
      }
      // A coarse key is shared by look-alike objects and says nothing about the place, and a draw that waits for its
      // camera has a key of its own.
      if (placeKnown && !in.usesCoarseKey() && !m_worldSpaceDraw.deferSubmission) {
        in.reach = translator::startReach(in.anchor, eye);
      }
    } else if (in.usesCoarseKey()) {
      // The prepared geometry starts at the draw's lowest vertex (prepareDrawBody), which is the same vertex of the
      // mesh wherever the draw sits in its buffer.
      const RasterBuffer& positions = m_activeDrawCallState.getGeometryData().positionBuffer;
      const VkFormat format = positions.defined() ? positions.vertexFormat() : VK_FORMAT_UNDEFINED;
      const float* first = (format == VK_FORMAT_R32G32B32_SFLOAT || format == VK_FORMAT_R32G32B32A32_SFLOAT)
        ? static_cast<const float*>(positions.mapPtr(size_t(positions.offsetFromSlice())))
        : nullptr;
      if (first != nullptr && std::isfinite(first[0]) && std::isfinite(first[1]) && std::isfinite(first[2])) {
        in.anchor = (camera.objectToWorld * Vector4(first[0], first[1], first[2], 1.f)).xyz();
      }
      if (first != nullptr && (in.flags & DrawInputs::kContent)) {
        in.extent = drawnExtent(positions, first, m_activeDrawCallState.getGeometryData().vertexCount, camera.objectToWorld);
      }
    }
    in.textureTransform = transforms.textureTransform;
    in.texgenMode = uint32_t(transforms.texgenMode);

    in.flags |= m_activeDrawCallState.vertexCaptured ? DrawInputs::kVertexCapture : 0;

    camera.maxZ = m_activeDrawCallState.maxZ;
    camera.sky = m_activeDrawCallState.categories.test(InstanceCategories::Sky);
    camera.drawingToRaytracedRenderTarget = m_activeDrawCallState.isDrawingToRaytracedRenderTarget;
    camera.skinned = (in.flags & DrawInputs::kSkinned) != 0;
    // What this preparation derived, kept for later skips of the object.
    frontends::d3d9::PreparedState prepared;
    prepared.categories = m_activeDrawCallState.getCategoryFlags().raw();
    prepared.colorTextureHash = m_activeDrawCallState.getMaterialData().getColorTexture().getImageHash();
    prepared.applyDrawState = (flags & PrepareDrawFlag::ApplyDrawState) != 0;
    prepared.zWriteEnable = m_activeDrawCallState.zWriteEnable;
    prepared.blending = m_activeDrawCallState.getMaterialData().blendMode.enableBlending;
    prepared.skinned = m_activeDrawCallState.futureSkinningData.valid();
    prepared.legacyMaterialHash = m_activeDrawCallState.getMaterialData().getHash();
    prepared.convertsToLight = RtxOptions::shouldConvertToLight(m_activeDrawCallState.getMaterialData().getHash());
    prepared.raytracedRenderTarget = m_activeDrawCallState.isDrawingToRaytracedRenderTarget ||
                                     m_activeDrawCallState.isUsingRaytracedRenderTarget;
    prepared.skyAutoDetected = m_activeDrawCallState.skyAutoDetected;
    prepared.rasterParticle = m_rasterParticleDraw;
    prepared.fog = frontendFog();
    if (m_frontendApp.statsActive()) {
      prepared.materialParts = materialIdentityParts(m_activeDrawCallState.getMaterialData());
    }
    m_frontendDecision = m_frontendApp.decide(in, camera, &prepared, places);
    const bool placed = m_worldSpaceDraw.active && !m_frontendDecision.skip;
    m_activeDrawCallState.vertexPlacement = placed ? m_worldSpaceDraw.placement : Matrix4();
    m_activeDrawCallState.placedMesh = placed && placeKnown ? meshRangeKey(vertexContext, drawContext) : 0;
    m_activeDrawCallState.placedList = placed ? places.key() : 0;
    m_activeDrawCallState.otherPlaces = placed && m_frontendDecision.otherPlaces;
    noteSceneMesh(vertexContext, drawContext, m_activeDrawCallState.worldSpaceCaptureSkipped);
    // The first draw of a camera type in this frame sends the camera, ahead of the
    // draw's own commit. The queued state carries the frontend's camera type for the CS thread's parity check
    // (the D3D9 frontend's CS-thread preparation overwrites it with its own classification).
    sendFrontendCamera(m_frontendDecision, camera.worldToView, camera.viewToProjection, frontendCameraSource(in, prepared, false));
  }

  frontends::d3d9::CameraSource D3D9Rtx::frontendCameraSource(const translator::DrawInputs& in,
                                                              const frontends::d3d9::PreparedState& prepared, bool early) const {
    frontends::d3d9::CameraSource source;
    source.drawCallId = m_activeDrawCallState.drawCallID;
    source.vertexCount = in.numVertices;
    source.primitiveCount = in.primitiveCount;
    source.categories = prepared.categories;
    source.textureHash = prepared.colorTextureHash;
    source.skinned = (in.flags & translator::DrawInputs::kSkinned) != 0;
    source.programmableVS = (in.flags & translator::DrawInputs::kProgrammableVS) != 0;
    source.vertexCapture = (in.flags & translator::DrawInputs::kVertexCapture) != 0 || (source.programmableVS && useVertexCapture());
    source.early = early;
    return source;
  }
#endif

  PrepareDrawFlags D3D9Rtx::countPrepareOutcome(const PrepareDrawFlags flags) {
    // [PerfD3D9] raytraced / rasterized / ignored (rtx.profile.detailedLogging only).
    if (perf::g_perfDetailed.load(std::memory_order_relaxed)) {
      perf::countD3D9((flags & PrepareDrawFlag::CommitToRayTracing) ? perf::D3D9Ctr::DrawsRaytraced
                    : (flags == PrepareDrawFlag::Ignore)            ? perf::D3D9Ctr::DrawsIgnored
                                                                    : perf::D3D9Ctr::DrawsRasterized);
    }
    return flags;
  }

  PrepareDrawFlags D3D9Rtx::PrepareDrawUPGeometryForRT(const bool indexed,
                                                       const D3D9BufferSlice& buffer,
                                                       const D3DFORMAT indexFormat,
                                                       const uint32_t indexSize,
                                                       const uint32_t indexOffset,
                                                       const uint32_t vertexSize,
                                                       const uint32_t vertexStride,
                                                       const DrawContext& drawContext) {
    if (!RtxOptions::enableRaytracing() || !m_enableDrawCallConversion) {
      return PrepareDrawFlag::PreserveDrawCallAndItsState;
    }

#if REMIX_D3D9_FRONTEND
    m_parent->PrepareTextures();

    // 'buffer' - contains vertex + index data (packed in that order)

    IndexContext indices;
    if (indexed) {
      indices.indexBuffer = buffer.slice.getSliceHandle(indexOffset, indexSize);
      indices.indexType = DecodeIndexType(static_cast<D3D9Format>(indexFormat));
    }

    VertexContext vertices[caps::MaxStreams];
    vertices[0].stride = vertexStride;
    vertices[0].offset = 0;
    vertices[0].buffer = buffer.slice.subSlice(0, vertexSize);
    vertices[0].mappedSlice = buffer.slice.getSliceHandle(0, vertexSize);
    vertices[0].canUseBuffer = true;

    const perf::ApiScope perfPrepareScope { perf::Api::D3D9PrepareRT }; // [PerfApi] rtx.profile.detailedLogging
    const PrepareDrawFlags flags = internalPrepareDraw(indices, vertices, drawContext);
    if ((flags & PrepareDrawFlag::CommitToRayTracing) && perDrawMarked()) {
      m_frontendDecision = m_frontendApp.perDraw(frontendFog());
    } else if (flags & PrepareDrawFlag::CommitToRayTracing) {
      observeFrontendInputs(indices, vertices, drawContext, true, flags);
    }
    return countPrepareOutcome(flags);
#else
    return PrepareDrawFlag::PreserveDrawCallAndItsState;
#endif
  }

  void D3D9Rtx::ResetSwapChain(const D3DPRESENT_PARAMETERS& presentationParameters) {
    // Early out if the cached present parameters are not out of date

    if (m_activePresentParams.has_value()) {
      if (
        m_activePresentParams->BackBufferWidth == presentationParameters.BackBufferWidth &&
        m_activePresentParams->BackBufferHeight == presentationParameters.BackBufferHeight &&
        m_activePresentParams->BackBufferFormat == presentationParameters.BackBufferFormat &&
        m_activePresentParams->BackBufferCount == presentationParameters.BackBufferCount &&
        m_activePresentParams->MultiSampleType == presentationParameters.MultiSampleType &&
        m_activePresentParams->MultiSampleQuality == presentationParameters.MultiSampleQuality &&
        m_activePresentParams->SwapEffect == presentationParameters.SwapEffect &&
        m_activePresentParams->hDeviceWindow == presentationParameters.hDeviceWindow &&
        m_activePresentParams->Windowed == presentationParameters.Windowed &&
        m_activePresentParams->EnableAutoDepthStencil == presentationParameters.EnableAutoDepthStencil &&
        m_activePresentParams->AutoDepthStencilFormat == presentationParameters.AutoDepthStencilFormat &&
        m_activePresentParams->Flags == presentationParameters.Flags &&
        m_activePresentParams->FullScreen_RefreshRateInHz == presentationParameters.FullScreen_RefreshRateInHz &&
        m_activePresentParams->PresentationInterval == presentationParameters.PresentationInterval
      ) {
        return;
      }
    }

    // Cache the present parameters
    m_activePresentParams = presentationParameters;

    // Inform the backend about potential presenter update
    m_parent->EmitCs([cWidth = m_activePresentParams->BackBufferWidth,
                      cHeight = m_activePresentParams->BackBufferHeight](DxvkContext* ctx) {
      static_cast<RtxContext*>(ctx)->resetScreenResolution({ cWidth, cHeight , 1 });
    });
  }

  void D3D9Rtx::EndFrame(const Rc<DxvkImage>& targetImage, bool callInjectRtx) {
    const auto currentReflexFrameId = GetReflexFrameId();
#if REMIX_D3D9_FRONTEND
    const bool feedDeferredCamera = !m_worldSpaceFrameCamera.committed;
#endif
    endWorldSpaceCameraFrame();
    logSceneMotion();
    logChangingConstants();
    m_worldSpaceSentMeshes.clear();
    m_shaderLightingSurfaces.clear();

    // Only a presented frame injects, so it sets the scene count that onBeginScene uses as the frame length.
    if (callInjectRtx) {
      m_scenesLastPresentedFrame = m_scenesSincePresent / (m_framesEndedSincePresent + 1);
      m_scenesSincePresent = 0;
      m_framesEndedSincePresent = 0;
      // A present shows that the game still presents, also while its window is inactive (windowed and borderless games do).
      m_endingFramesWithoutPresent = false;
    }
    m_scenesThisFrame = 0;

    // Flush any pending game and RTX work
    m_parent->Flush();

    // Inform backend of end-frame
#if REMIX_D3D9_FRONTEND
    m_parent->EmitCs([currentReflexFrameId, targetImage, callInjectRtx, this, batch = m_frontendApp.takeFrameBatch(),
                      camera = m_worldSpaceMainCamera, feedDeferredCamera](DxvkContext* ctx) {
      flushWorldSpaceCaptures(*static_cast<RtxContext*>(ctx), camera, feedDeferredCamera);
      m_frontend.flush(static_cast<RtxContext*>(ctx), batch);
      static_cast<RtxContext*>(ctx)->endFrame(currentReflexFrameId, targetImage, callInjectRtx);
    });
#else
    m_parent->EmitCs([currentReflexFrameId, targetImage, callInjectRtx](DxvkContext* ctx) {
      static_cast<RtxContext*>(ctx)->endFrame(currentReflexFrameId, targetImage, callInjectRtx);
    });
#endif

    // Reset for the next frame
    if (WorldSpaceCapture::logChangingConstants() &&
        (m_rtxInjectTriggered || m_injectedSceneTarget != nullptr || m_offscreenSceneTarget != nullptr) &&
        (m_sceneInjectLogs < 40 || m_d3d9FrameIndex % 300 == 0)) {
      ++m_sceneInjectLogs;
      Logger::info(str::format("[OffscreenInject] ", m_rtxInjectTriggered
                                 ? str::format("injected into ", m_injectedSceneTarget != nullptr ? "the scene target" : "the active output", " on ", m_sceneInjectTrigger)
                                 : std::string("scene target never read by a draw, injected at the frame end instead"),
                               " | draws into it before ", m_sceneDrawsBeforeInject, ", after (raster) ", m_sceneDrawsAfterInject));
    }
    m_rtxInjectTriggered = false;
    m_offscreenSceneTarget = nullptr;
    m_injectedSceneTarget = nullptr;
    m_sceneDrawsBeforeInject = 0;
    m_sceneDrawsAfterInject = 0;
    m_sceneInjectTrigger.clear();
    m_drawCallID = 0;
    m_seenCameraPositionsPrev = std::move(m_seenCameraPositions);

    m_stagedBones.clear();
    if (m_pGeometryWorkers != nullptr && m_pGeometryWorkers->tasksRunByCaller() != 0) {
      ONCE(Logger::info("[RTX] All geometry worker task slots were in use, so the D3D9 thread ran some geometry tasks itself."));
    }
    ++m_d3d9FrameIndex;
#if REMIX_D3D9_FRONTEND
    m_frontendApp.endFrame();
#endif

    sampleThreadCpuForPerfLog();
  }

  void D3D9Rtx::onBeginScene() {
    ++m_scenesThisFrame;
    ++m_scenesSincePresent;
    // An inactive window counts as drawing without presenting only once far more scenes passed than a presented frame had.
    if (!m_endingFramesWithoutPresent && m_windowInactive.load(std::memory_order_acquire)) {
      const uint32_t presented = m_scenesLastPresentedFrame > 0 ? m_scenesLastPresentedFrame : 1;
      if (m_scenesSincePresent > presented * 4 + 8) {
        m_endingFramesWithoutPresent = true;
      }
    }
    if (!m_endingFramesWithoutPresent || m_drawCallID == 0) {
      return;
    }

    // A scene past the last presented frame's scene count starts the next frame. Ending the frame any earlier
    // would split one game frame in two, and never ending it would pile every unpresented frame into the next present.
    const uint32_t scenesPerFrame = m_scenesLastPresentedFrame > 0 ? m_scenesLastPresentedFrame : 1;
    if (m_scenesThisFrame <= scenesPerFrame) {
      return;
    }
    if (endFrameWithoutPresent()) {
      m_scenesThisFrame = 1;
    }
  }

  void D3D9Rtx::onReset() {
#if REMIX_D3D9_FRONTEND
    m_frontendApp.onDeviceReset();
#endif
    if (m_windowInactive.load(std::memory_order_acquire)) {
      m_endingFramesWithoutPresent = true;
    }
    if (m_endingFramesWithoutPresent && m_drawCallID > 0) {
      endFrameWithoutPresent();
    }
  }

  bool D3D9Rtx::endFrameWithoutPresent() {
    D3D9Surface* backBuffer = m_parent->m_implicitSwapchain != nullptr ? m_parent->m_implicitSwapchain->GetBackBuffer(0) : nullptr;
    if (backBuffer == nullptr) {
      return false;
    }
    // No injection without a present.
    EndFrame(backBuffer->GetCommonTexture()->GetImage(), false);
    ++m_framesEndedSincePresent;

    // The present count rejects repeated injectRtx calls, so without this the next frame's injection would be rejected.
    m_parent->EmitCs([](DxvkContext* ctx) {
      ctx->getDevice()->incrementPresentCount();
    });
    return true;
  }

  void D3D9Rtx::sampleThreadCpuForPerfLog() {
    // [PerfD3D9] d3d9ThreadCpuMsPerFrame: CPU time of the thread issuing the D3D9 calls (the bridge
    // server thread under the bridge), sampled once per D3D9 frame. Rebaselined when logging was
    // off or the calling thread changed.
    if (!perf::g_perfDetailed.load(std::memory_order_relaxed)) {
      m_perfThreadCpuValid = false;
      return;
    }
    FILETIME creationTime, exitTime, kernelTime, userTime;
    if (!GetThreadTimes(GetCurrentThread(), &creationTime, &exitTime, &kernelTime, &userTime)) {
      m_perfThreadCpuValid = false;
      return;
    }
    const auto toU64 = [](const FILETIME& t) { return (uint64_t(t.dwHighDateTime) << 32) | uint64_t(t.dwLowDateTime); };
    const uint64_t cpu100ns = toU64(kernelTime) + toU64(userTime);
    const DWORD threadId = GetCurrentThreadId();
    if (m_perfThreadCpuValid && threadId == m_perfThreadId && cpu100ns >= m_perfThreadCpu100ns) {
      perf::g_d3d9ThreadCpuNs.fetch_add((cpu100ns - m_perfThreadCpu100ns) * 100ull, std::memory_order_relaxed);
      perf::g_d3d9ThreadFrames.fetch_add(1, std::memory_order_relaxed);
    }
    m_perfThreadCpuValid = true;
    m_perfThreadId = threadId;
    m_perfThreadCpu100ns = cpu100ns;
  }

  void D3D9Rtx::OnPresent(const Rc<DxvkImage>& targetImage) {
    // Inform backend of present
    m_parent->EmitCs([targetImage](DxvkContext* ctx) { static_cast<RtxContext*>(ctx)->onPresent(targetImage); });
  }
}
