#pragma once

#include "d3d9_caps.h"
#include "d3d9_constant_set.h"
#include "../dxso/dxso_common.h"
#include "../util/util_matrix.h"

#include "d3d9_surface.h"
#include "d3d9_shader.h"
#include "d3d9_vertex_declaration.h"
#include "d3d9_buffer.h"

#include <array>
#include <bitset>
#include <optional>

namespace dxvk {

  static constexpr uint32_t RenderStateCount  = 256;
  static constexpr uint32_t SamplerStateCount = D3DSAMP_DMAPOFFSET + 1;
  static constexpr uint32_t SamplerCount      = caps::MaxTexturesPS + caps::MaxTexturesVS + 1;
  static constexpr uint32_t TextureStageStateCount = DXVK_TSS_COUNT;

  namespace hacks::PointSize {
    static constexpr DWORD AlphaToCoverageDisabled = MAKEFOURCC('A', '2', 'M', '0');
    static constexpr DWORD AlphaToCoverageEnabled  = MAKEFOURCC('A', '2', 'M', '1');
  }
  
  struct D3D9ClipPlane {
    float coeff[4];
  };

  // NV-DXVK start: vertex shader data capture implementation
  // NOTE: Padding exists to ensure we get vectorized loads for these attributes
  // cutoutTerms and cutoutCoordinates are written only by a device with rtx.worldSpaceCapture.opacitySamplers or shaderLayers
  // set, and are padding otherwise. cutoutTerms holds the cutout's bias and gate as two half floats, see
  // documentation/WorldSpaceShaderCapture.md, "Texture cutouts". cutoutCoordinates holds eight weights instead when the
  // draw selects them (D3D9RtxVertexCaptureData::weightSelector).
  struct CapturedVertex {
    Vector3 position;
    uint32_t cutoutTerms;
    Vector2 texcoord0;
    Vector2 cutoutCoordinates;
    Vector3 normal0;
    uint32_t color0;
  };
  static_assert(sizeof(CapturedVertex) == 48, "The captured vertex keeps its size with the cutout fields.");

  enum class CapturedVertexMembers {
    Position = 0,
    Texcoord0,
    Normal0,
    Color0,
    CutoutTerms,
    CutoutCoordinates,

    MemberCount
  };

  struct D3D9RtxVertexCaptureData {
    Matrix4 normalTransform;
    Matrix4 customWorldToProjection;
    Matrix4 invProj;
    Matrix4 viewToWorld;
    Matrix4 worldToObject;
    uint32_t baseVertex = 0;
    float jitterX;
    float jitterY;
    // Set only for the world-space capture replay, see documentation/WorldSpaceShaderCapture.md.
    // The capture then stores oPos as the world position and moves the draw's vertices out of view.
    uint32_t worldSpace = 0;
    uint32_t texcoordSelector = 0;
    uint32_t unlitVertexColor = 0;
    // Read only by a device with rtx.worldSpaceCapture.opacitySamplers or shaderLayers set. The selector picks the texcoord
    // outputs (D3D9Rtx::cutoutSelector), and the terms are bias = (biasScale * value + biasConstant) / fade, and gate
    // without the fade. A layered draw without a cutout selects only coordinates (D3D9Rtx::captureSecondSelector).
    uint32_t cutoutSelector = 0;
    float cutoutBiasScale = 0.f;
    float cutoutBiasConstant = 0.f;
    float cutoutGateScale = 0.f;
    float cutoutGateConstant = -1.f;
    // The two vertex shader outputs whose four components each are written into cutoutCoordinates as 8-bit numbers, as a
    // VertexColorSource in bits 0 to 7 and one in bits 8 to 15, or 0. See documentation/ShaderLayers.md, "Paints mixed by
    // vertex weights".
    uint32_t weightSelector = 0;
    // Read only by a device with rtx.worldSpaceCapture.enable. The vertex count of one instance of an instanced draw,
    // so each instance writes its own captured vertices. Zero when the draw is not captured per instance.
    uint32_t instanceStride = 0;
    // Read only by a device with rtx.worldSpaceCapture.enable, and only in the world-space replay (worldSpace set).
    // The clip w the replay's scaled transform gives every vertex it places, or 0 when the draw is not tagged. A vertex
    // whose w differs came from a value the shader did not compute with the transform, such as a fixed clip position
    // that hides it, and its captured position is written as kHiddenVertexMarker. See
    // documentation/WorldSpaceShaderCapture.md, "Vertices a shader hides".
    float hiddenTagW = 0.f;
    // Read only by a device with rtx.worldSpaceCapture.enable. Which vertex shader outputs the captured vertex color
    // takes its color (bits 0 to 7) and its alpha (bits 8 to 15) from, as a VertexColorSource, and what its alpha is
    // multiplied by. Bits 16 to 23 name an output whose component in bits 24 and 25 multiplies the alpha too, or are 0.
    uint32_t colorSelector = 0;
    float colorAlphaScale = 1.f;
    // Read only by a device with rtx.worldSpaceCapture.enable. A replayed vertex below this height is hidden. The axis is
    // 2 for y, 3 for z and 0 for no limit (d3d9_water_walls.h).
    uint32_t floorAxis = 0;
    float floorHeight = 0.f;
    // Read only by a device with rtx.worldSpaceCapture.enable. A colour the captured vertex colour is mixed toward: half
    // of its red, green and blue in bits 0 to 23. Bit 26 turns it on, and bits 24 and 25 name the component of the vertex
    // colour that weighs it. The captured colour is then mix(0.5, half the tint, weight). See
    // documentation/WorldSpaceShaderCapture.md, "Colours the vertices mix in".
    uint32_t colorTint = 0;
  };

  // The values of the outputs in D3D9RtxVertexCaptureData::colorSelector. FirstTexcoord + n is the output TEXCOORDn and
  // FirstColor + n is COLORn.
  namespace VertexColorSource {
    constexpr uint32_t Color0 = 0;
    constexpr uint32_t FirstTexcoord = 1;
    constexpr uint32_t FirstColor = 17;
    constexpr uint32_t One = 255;
  }

  enum class D3D9RtxVertexCaptureMembers {
    NormalTransform = 0,
    CustomWorldToProjection,
    InvProj,
    ViewToWorld,
    WorldToObject,
    BaseVertex,
    JitterX,
    JitterY,
    WorldSpace,
    TexcoordSelector,
    UnlitVertexColor,
    CutoutSelector,
    CutoutBiasScale,
    CutoutBiasConstant,
    CutoutGateScale,
    CutoutGateConstant,
    WeightSelector,
    InstanceStride,
    HiddenTagW,
    ColorSelector,
    ColorAlphaScale,
    FloorAxis,
    FloorHeight,
    ColorTint,

    MemberCount
  };
  // NV-DXVK end

  struct D3D9RenderStateInfo {
    std::array<float, 3> fogColor = { };
    float fogScale = 0.0f;
    float fogEnd = 1.0f;
    float fogDensity = 1.0f;

    float alphaRef = 0.0f;

    float pointSize = 1.0f;
    float pointSizeMin = 1.0f;
    float pointSizeMax = 64.0f;
    float pointScaleA = 1.0f;
    float pointScaleB = 0.0f;
    float pointScaleC = 0.0f;
  };

  enum class D3D9RenderStateItem {
    FogColor = 0,
    FogScale = 1,
    FogEnd,
    FogDensity,
    AlphaRef,

    PointSize,
    PointSizeMin,
    PointSizeMax,
    PointScaleA,
    PointScaleB,
    PointScaleC,

    Count
  };


  // This is needed in fixed function for POSITION_T support.
  // These are constants we need to * and add to move
  // Window Coords -> Real Coords w/ respect to the viewport.
  struct D3D9ViewportInfo {
    Vector4 inverseOffset;
    Vector4 inverseExtent;
  };

  struct D3D9Light {
    D3D9Light(const D3DLIGHT9& light, Matrix4 viewMtx) {
      Diffuse  = Vector4(light.Diffuse.r,  light.Diffuse.g,  light.Diffuse.b,  light.Diffuse.a);
      Specular = Vector4(light.Specular.r, light.Specular.g, light.Specular.b, light.Specular.a);
      Ambient  = Vector4(light.Ambient.r,  light.Ambient.g,  light.Ambient.b,  light.Ambient.a);

      Position  = viewMtx * Vector4(light.Position.x,  light.Position.y,  light.Position.z,  1.0f);
      Direction = Vector4(light.Direction.x, light.Direction.y, light.Direction.z, 0.0f);
      // NV-DXVK start: Handle zero vector Light Direction cases
      // Note: D3D9 spec disallows the Direction vector for a D3DLIGHT9 to be the zero vector, but various applications will pass this in anyways
      // so it needs to be safely handled.
      Direction = safeNormalize(viewMtx * Direction, Vector4(0.0f, 0.0f, 1.0f, 0.0f));
      // NV-DXVK end

      Type         = light.Type;
      Range        = light.Range;
      Falloff      = light.Falloff;
      Attenuation0 = light.Attenuation0;
      Attenuation1 = light.Attenuation1;
      Attenuation2 = light.Attenuation2;
      Theta        = cosf(light.Theta / 2.0f);
      Phi          = cosf(light.Phi / 2.0f);
    }

    Vector4 Diffuse;
    Vector4 Specular;
    Vector4 Ambient;

    Vector4 Position;
    Vector4 Direction;

    D3DLIGHTTYPE Type;
    float Range;
    float Falloff;
    float Attenuation0;
    float Attenuation1;
    float Attenuation2;
    float Theta;
    float Phi;
  };


  struct D3D9FixedFunctionVS {
    Matrix4 World;
    Matrix4 View;
    Matrix4 WorldView;
    Matrix4 NormalMatrix;
    Matrix4 InverseView;
    Matrix4 Projection;

    std::array<Matrix4, 8> TexcoordMatrices;

    D3D9ViewportInfo ViewportInfo;

    Vector4 GlobalAmbient;
    std::array<D3D9Light, caps::MaxEnabledLights> Lights;
    D3DMATERIAL9 Material;
    float TweenFactor;
  };


  struct D3D9FixedFunctionVertexBlendDataHW {
    Matrix4 WorldView[8];
  };


  struct D3D9FixedFunctionVertexBlendDataSW {
    Matrix4 WorldView[256];
  };


  struct D3D9FixedFunctionPS {
    Vector4 textureFactor;
    // NV-DXVK start: support height map scaling in terrain baking
    float texturePreOffset;
    float textureScale;
    float texturePostOffset;
    // NV-DXVK end
  };

  enum D3D9SharedPSStages {
    D3D9SharedPSStages_Constant,
    D3D9SharedPSStages_BumpEnvMat0,
    D3D9SharedPSStages_BumpEnvMat1,
    D3D9SharedPSStages_BumpEnvLScale,
    D3D9SharedPSStages_BumpEnvLOffset,
    // NV-DXVK start: support height map scaling in terrain baking
    D3D9SharedPSStages_TexturePreOffset,
    D3D9SharedPSStages_TextureScale,
    D3D9SharedPSStages_TexturePostOffset,
    // NV-DXVK end
    D3D9SharedPSStages_Count,
  };

  struct D3D9SharedPS {
    struct Stage {
      float Constant[4];
      float BumpEnvMat[2][2];
      float BumpEnvLScale;
      float BumpEnvLOffset;
    // NV-DXVK start: support height map scaling in terrain baking
      float texturePreOffset;
      float textureScale;
      float texturePostOffset;
      float padding[3];
    // NV-DXVK end
    } Stages[8];
  };
  
  struct D3D9VBO {
    Com<D3D9VertexBuffer, false> vertexBuffer;

    UINT              offset = 0;
    UINT              stride = 0;
  };

  constexpr D3DLIGHT9 DefaultLight = {
    D3DLIGHT_DIRECTIONAL,     // Type
    {1.0f, 1.0f, 1.0f, 0.0f}, // Diffuse
    {0.0f, 0.0f, 0.0f, 0.0f}, // Specular
    {0.0f, 0.0f, 0.0f, 0.0f}, // Ambient
    {0.0f, 0.0f, 0.0f},       // Position
    {0.0f, 0.0f, 1.0f},       // Direction
    0.0f,                     // Range
    0.0f,                     // Falloff
    0.0f, 0.0f, 0.0f,         // Attenuations [constant, linear, quadratic]
    0.0f,                     // Theta
    0.0f                      // Phi
  };

  struct D3D9CapturableState {
    // NV-DXVK start: unbound light indices
    explicit D3D9CapturableState(uint32_t maxEnabledLights);
    // NV-DXVK end

    ~D3D9CapturableState();

    Com<D3D9VertexDecl,  false>                       vertexDecl;
    Com<D3D9IndexBuffer, false>                       indices;

    std::array<DWORD, RenderStateCount>              renderStates = { 0 };

    std::array<
      std::array<DWORD, SamplerStateCount>,
      SamplerCount>                                  samplerStates;

    std::array<D3D9VBO, caps::MaxStreams>            vertexBuffers;

    std::array<
      IDirect3DBaseTexture9*,
      SamplerCount>                                  textures;

    Com<D3D9VertexShader, false>                     vertexShader;
    Com<D3D9PixelShader,  false>                     pixelShader;

    D3DVIEWPORT9                                     viewport;
    RECT                                             scissorRect;

    std::array<
      D3D9ClipPlane,
      caps::MaxClipPlanes>                           clipPlanes;

    std::array<
      std::array<DWORD, TextureStageStateCount>,
      caps::TextureStageCount>                       textureStages;

    D3D9ShaderConstantsVSSoftware                    vsConsts;
    D3D9ShaderConstantsPS                            psConsts;

    std::array<UINT, caps::MaxStreams>               streamFreq;

    std::array<Matrix4, caps::MaxTransforms>         transforms;

    D3DMATERIAL9                                     material = D3DMATERIAL9();

    std::vector<std::optional<D3DLIGHT9>>            lights;
    // NV-DXVK start: unbound light indices
    std::vector<DWORD>                               enabledLightIndices;
    // NV-DXVK end

    bool IsLightEnabled(DWORD Index) const {
      const auto& indices = enabledLightIndices;
      return std::find(indices.begin(), indices.end(), Index) != indices.end();
    }
  };

  template <
    DxsoProgramType  ProgramType,
    D3D9ConstantType ConstantType,
    typename         T>
  HRESULT UpdateStateConstants(
          D3D9CapturableState* pState,
          UINT                 StartRegister,
    const T*                   pConstantData,
          UINT                 Count,
          bool                 FloatEmu) {
    auto UpdateHelper = [&] (auto& set) {
      if constexpr (ConstantType == D3D9ConstantType::Float) {

        if (!FloatEmu) {
          size_t size = Count * sizeof(Vector4);

          std::memcpy(set.fConsts[StartRegister].data, pConstantData, size);
        }
        else {
          for (UINT i = 0; i < Count; i++)
            set.fConsts[StartRegister + i] = replaceNaN(Vector4{ pConstantData + (i * 4) });
        }
      }
      else if constexpr (ConstantType == D3D9ConstantType::Int) {
        size_t size = Count * sizeof(Vector4i);

        std::memcpy(set.iConsts[StartRegister].data, pConstantData, size);
      }
      else {
        for (uint32_t i = 0; i < Count; i++) {
          const uint32_t constantIdx = StartRegister + i;
          const uint32_t arrayIdx    = constantIdx / 32;
          const uint32_t bitIdx      = constantIdx % 32;

          const uint32_t bit = 1u << bitIdx;

          set.bConsts[arrayIdx] &= ~bit;
          if (pConstantData[i])
            set.bConsts[arrayIdx] |= bit;
        }
      }

      return D3D_OK;
    };

    return ProgramType == DxsoProgramTypes::VertexShader
      ? UpdateHelper(pState->vsConsts)
      : UpdateHelper(pState->psConsts);
  }

  struct Direct3DState9 : public D3D9CapturableState {

    std::array<Com<D3D9Surface, false>, caps::MaxSimultaneousRenderTargets> renderTargets;
    Com<D3D9Surface, false> depthStencil;

  };


  struct D3D9InputAssemblyState {
    D3DPRIMITIVETYPE primitiveType = D3DPRIMITIVETYPE(0);
    uint32_t streamsInstanced = 0;
    uint32_t streamsUsed      = 0;
  };

}
