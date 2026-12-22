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

// The detail layers and the second texture coordinate set read from a USD mod
// (documentation/SecondaryTexcoordLayers.md, "From USD"): the material inputs
// fill the same OpaqueMaterialLayers as remixapi_MaterialInfoOpaqueDetailLayersEXT,
// and the mesh importer reads primvars:st1 as the second set.

#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_materials.h"
#include "../../../src/dxvk/rtx_render/rtx_mod_usd.h"
#include "../../../src/lssusd/usd_mesh_importer.h"

#include "../../../src/lssusd/usd_include_begin.h"
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/tokens.h>
#include "../../../src/lssusd/usd_include_end.h"

namespace dxvk {
  Logger Logger::s_instance("test_usd_detail_layers.log");

  namespace {
    void require(bool condition, const std::string& message) {
      if (!condition) {
        throw DxvkError(std::string(message));
      }
    }

    void requireNear(float actual, float expected, const std::string& message) {
      if (!std::isfinite(actual) || std::abs(actual - expected) > 1e-5f) {
        throw DxvkError(str::format(message, ": expected ", expected, ", got ", actual));
      }
    }

    // Stands in for the mod's texture loader: an authored asset path gives a texture with a key, an empty one none.
    TextureRef loadTexture(const pxr::UsdPrim& shader, const pxr::TfToken& name) {
      pxr::SdfAssetPath path;
      if (shader.GetAttribute(name).Get(&path) && !path.GetAssetPath().empty()) {
        return TextureRef::keyProbe(std::hash<std::string>{}(path.GetAssetPath()));
      }
      return TextureRef {};
    }

    pxr::UsdPrim defineShader(const pxr::UsdStageRefPtr& stage, const char* path) {
      return stage->DefinePrim(pxr::SdfPath(path), pxr::TfToken("Shader"));
    }

    void testMaterialInputs() {
      const auto stage = pxr::UsdStage::CreateInMemory();

      // A shader without the inputs has no layers and keeps its hash.
      const auto plain = defineShader(stage, "/Plain");
      const OpaqueMaterialData plainData = OpaqueMaterialData::deserialize(loadTexture, plain);
      require(!plainData.getLayers().isSet(), "A shader without layer inputs has no layers");
      require(plainData.getHash() == OpaqueMaterialData::deserialize(loadTexture, defineShader(stage, "/Plain2")).getHash(),
              "Hashes of shaders without layer inputs match");

      // Every input, with the toolkit's USD types.
      const auto shader = defineShader(stage, "/Layered");
      const auto set = [&](const char* name, const pxr::SdfValueTypeName& type, const pxr::VtValue& value) {
        shader.CreateAttribute(pxr::TfToken(name), type).Set(value);
      };
      set("inputs:detail_normal_texture", pxr::SdfValueTypeNames->Asset, pxr::VtValue(pxr::SdfAssetPath("./detail_normal.dds")));
      set("inputs:detail_normal_strength", pxr::SdfValueTypeNames->Float, pxr::VtValue(0.7f));
      set("inputs:detail_normal_texcoord_scale", pxr::SdfValueTypeNames->Float2, pxr::VtValue(pxr::GfVec2f(4.f, 8.f)));
      set("inputs:layer_mask_texture", pxr::SdfValueTypeNames->Asset, pxr::VtValue(pxr::SdfAssetPath("./wear_mask.dds")));
      set("inputs:layer_mask_channel", pxr::SdfValueTypeNames->Int, pxr::VtValue(3));
      set("inputs:layer_mask_strength", pxr::SdfValueTypeNames->Float, pxr::VtValue(1.f));
      set("inputs:layer_albedo", pxr::SdfValueTypeNames->Color3f, pxr::VtValue(pxr::GfVec3f(0.62f, 0.62f, 0.64f)));
      set("inputs:layer_roughness", pxr::SdfValueTypeNames->Float, pxr::VtValue(0.35f));
      set("inputs:layer_metallic", pxr::SdfValueTypeNames->Float, pxr::VtValue(1.f));
      set("inputs:layer_texcoord_scale", pxr::SdfValueTypeNames->Float2, pxr::VtValue(pxr::GfVec2f(2.f, 3.f)));
      set("inputs:detail_normal_vertex_weight", pxr::SdfValueTypeNames->Bool, pxr::VtValue(true));
      set("inputs:detail_normal_vertex_weight_channel", pxr::SdfValueTypeNames->Int, pxr::VtValue(1));
      set("inputs:layer_mask_vertex_threshold", pxr::SdfValueTypeNames->Bool, pxr::VtValue(true));
      set("inputs:layer_mask_vertex_threshold_channel", pxr::SdfValueTypeNames->Int, pxr::VtValue(2));
      set("inputs:layer_mask_edge_width", pxr::SdfValueTypeNames->Float, pxr::VtValue(0.1f));

      const OpaqueMaterialData data = OpaqueMaterialData::deserialize(loadTexture, shader);
      const OpaqueMaterialLayers& layers = data.getLayers();
      require(layers.isSet() && layers.hasDetailNormal() && layers.hasMaskedLayer(), "Both layers are read");
      require(layers.detailNormalTexture.isValid() && layers.layerMaskTexture.isValid(), "Both textures go through the loader");
      requireNear(layers.detailNormalStrength, 0.7f, "detail_normal_strength");
      requireNear(layers.detailNormalTexcoordScale.x, 4.f, "detail_normal_texcoord_scale U");
      requireNear(layers.detailNormalTexcoordScale.y, 8.f, "detail_normal_texcoord_scale V");
      require(layers.layerMaskChannel == 3, "layer_mask_channel");
      requireNear(layers.layerMaskStrength, 1.f, "layer_mask_strength");
      requireNear(layers.layerAlbedo.z, 0.64f, "layer_albedo");
      requireNear(layers.layerRoughness, 0.35f, "layer_roughness");
      requireNear(layers.layerMetallic, 1.f, "layer_metallic");
      requireNear(layers.layerTexcoordScale.y, 3.f, "layer_texcoord_scale");
      require(layers.hasDetailNormalVertexWeight() && layers.hasLayerMaskVertexThreshold(), "Both vertex colour flags are read");
      require(layers.detailNormalWeightChannel == 1 && layers.layerMaskWeightChannel == 2, "The vertex colour channels are read");
      requireNear(layers.layerMaskEdgeWidth, 0.1f, "layer_mask_edge_width");
      require(data.getHash() != plainData.getHash(), "The layers enter the material hash");

      // The same values as the Remix API struct give the same layers hash.
      OpaqueMaterialLayers api;
      api.detailNormalTexture = layers.detailNormalTexture;
      api.detailNormalStrength = 0.7f;
      api.detailNormalTexcoordScale = Vector2(4.f, 8.f);
      api.layerMaskTexture = layers.layerMaskTexture;
      api.layerMaskChannel = 3;
      api.layerMaskStrength = 1.f;
      api.layerAlbedo = Vector3(0.62f, 0.62f, 0.64f);
      api.layerRoughness = 0.35f;
      api.layerMetallic = 1.f;
      api.layerTexcoordScale = Vector2(2.f, 3.f);
      api.vertexWeightFlags = OpaqueMaterialLayers::kVertexWeightDetailNormal | OpaqueMaterialLayers::kVertexWeightLayerMaskThreshold;
      api.detailNormalWeightChannel = 1;
      api.layerMaskWeightChannel = 2;
      api.layerMaskEdgeWidth = 0.1f;
      api.sanitize();
      require(api.hash(0) == layers.hash(0), "USD inputs and the API struct give the same layers");

      // As with the API struct: the detail normal needs its texture, (0, 0) scales read as (1, 1), ranges clamp, and
      // other numeric types cast.
      const auto partial = defineShader(stage, "/Partial");
      partial.CreateAttribute(pxr::TfToken("inputs:detail_normal_strength"), pxr::SdfValueTypeNames->Float).Set(1.f);
      partial.CreateAttribute(pxr::TfToken("inputs:layer_mask_strength"), pxr::SdfValueTypeNames->Double).Set(2.0);
      partial.CreateAttribute(pxr::TfToken("inputs:layer_mask_channel"), pxr::SdfValueTypeNames->Int).Set(7);
      partial.CreateAttribute(pxr::TfToken("inputs:layer_texcoord_scale"), pxr::SdfValueTypeNames->Float2).Set(pxr::GfVec2f(0.f, 0.f));
      partial.CreateAttribute(pxr::TfToken("inputs:layer_mask_vertex_threshold_channel"), pxr::SdfValueTypeNames->Int).Set(-1);
      const OpaqueMaterialLayers partialLayers = OpaqueMaterialData::deserialize(loadTexture, partial).getLayers();
      require(!partialLayers.hasDetailNormal(), "A detail normal strength without a texture has no detail normal");
      require(partialLayers.hasMaskedLayer() && !partialLayers.layerMaskTexture.isValid(), "A masked layer needs no mask texture");
      requireNear(partialLayers.layerMaskStrength, 1.f, "A double strength casts and clamps");
      require(partialLayers.layerMaskChannel == 3, "The mask channel clamps to alpha");
      require(partialLayers.layerMaskWeightChannel == 0, "A negative channel reads as red");
      requireNear(partialLayers.layerTexcoordScale.x, 1.f, "A (0, 0) scale reads as (1, 1)");
      require(partialLayers.vertexWeightFlags == 0, "No vertex colour flags without their switches");

      // The layers come from opaque materials only.
      require(TranslucentMaterialData::deserialize(loadTexture, shader).getHash() ==
              TranslucentMaterialData::deserialize(loadTexture, defineShader(stage, "/Translucent")).getHash(),
              "Translucent materials ignore the layer inputs");
    }

    struct MeshUvs {
      bool hasFirst = false;
      bool hasSecond = false;
      size_t firstOffset = 0;
      size_t secondOffset = 0;
    };

    MeshUvs layoutOf(const lss::UsdMeshImporter& mesh) {
      MeshUvs uvs;
      for (const auto& decl : mesh.GetVertexDecl()) {
        if (decl.attribute == lss::UsdMeshImporter::Texcoords) {
          uvs.hasFirst = true;
          uvs.firstOffset = decl.offset;
        } else if (decl.attribute == lss::UsdMeshImporter::Texcoords1) {
          uvs.hasSecond = true;
          uvs.secondOffset = decl.offset;
        }
      }
      return uvs;
    }

    // A quad whose sets are primvars named first (vertex) and second (face-varying, four times the first).
    pxr::UsdPrim defineQuad(const pxr::UsdStageRefPtr& stage, const char* path, const char* first, const char* second) {
      auto mesh = pxr::UsdGeomMesh::Define(stage, pxr::SdfPath(path));
      mesh.CreatePointsAttr().Set(pxr::VtVec3fArray { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 } });
      mesh.CreateFaceVertexCountsAttr().Set(pxr::VtIntArray { 4 });
      mesh.CreateFaceVertexIndicesAttr().Set(pxr::VtIntArray { 0, 1, 2, 3 });
      const pxr::UsdGeomPrimvarsAPI primvars(mesh);
      if (first) {
        primvars.CreatePrimvar(pxr::TfToken(first), pxr::SdfValueTypeNames->TexCoord2fArray, pxr::UsdGeomTokens->vertex)
          .Set(pxr::VtVec2fArray { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } });
      }
      if (second) {
        primvars.CreatePrimvar(pxr::TfToken(second), pxr::SdfValueTypeNames->TexCoord2fArray, pxr::UsdGeomTokens->faceVarying)
          .Set(pxr::VtVec2fArray { { 0, 0 }, { 4, 0 }, { 4, 4 }, { 0, 4 } });
      }
      return mesh.GetPrim();
    }

    void testMeshSecondSet() {
      const auto stage = pxr::UsdStage::CreateInMemory();

      // st and st1: st1 is the second set, right after the first, flipped in V like it.
      {
        const lss::UsdMeshImporter mesh(defineQuad(stage, "/StSt1", "st", "st1"), 4);
        const MeshUvs uvs = layoutOf(mesh);
        require(uvs.hasFirst && uvs.hasSecond, "st and st1 give two sets");
        require(uvs.secondOffset == uvs.firstOffset + 2 * sizeof(float), "The second set follows the first");
        require(mesh.GetVertexStride() % sizeof(float) == 0, "The stride is in floats");
        const size_t strideFloats = mesh.GetVertexStride() / sizeof(float);
        require(mesh.GetNumVertices() == 4, "One vertex per corner");
        for (uint32_t v = 0; v < mesh.GetNumVertices(); ++v) {
          const float* vertex = &mesh.GetVertexData()[v * strideFloats];
          const float* uv0 = vertex + uvs.firstOffset / sizeof(float);
          const float* uv1 = vertex + uvs.secondOffset / sizeof(float);
          requireNear(uv1[0], 4.f * uv0[0], "Second set U");
          requireNear(1.f - uv1[1], 4.f * (1.f - uv0[1]), "Second set V is flipped as the first set is");
        }
      }

      // uv and st1: st1 is still the second set.
      {
        const MeshUvs uvs = layoutOf(lss::UsdMeshImporter(defineQuad(stage, "/UvSt1", "uv", "st1"), 4));
        require(uvs.hasFirst && uvs.hasSecond, "uv and st1 give two sets");
      }

      // st1 alone, and Blender's UVMap with st1: st1 comes first in the lookup order, so it is the first set and there
      // is no second set (the importer warns about the ignored UVMap).
      {
        const MeshUvs only = layoutOf(lss::UsdMeshImporter(defineQuad(stage, "/St1", nullptr, "st1"), 4));
        require(only.hasFirst && !only.hasSecond, "st1 alone is the first set");
        const MeshUvs uvMap = layoutOf(lss::UsdMeshImporter(defineQuad(stage, "/UvMapSt1", "UVMap", "st1"), 4));
        require(uvMap.hasFirst && !uvMap.hasSecond, "UVMap with st1: st1 is the first set");
      }

      // st alone, and st with st2: one set.
      {
        require(!layoutOf(lss::UsdMeshImporter(defineQuad(stage, "/St", "st", nullptr), 4)).hasSecond, "st alone has no second set");
        require(!layoutOf(lss::UsdMeshImporter(defineQuad(stage, "/StSt2", "st", "st2"), 4)).hasSecond, "st2 is not a second set");
      }
    }
  }
}

int main() {
  try {
    dxvk::UsdMod::loadUsdPlugins();
    dxvk::testMaterialInputs();
    dxvk::testMeshSecondSet();
  } catch (const dxvk::DxvkError& error) {
    std::cerr << "TEST FAILED: " << error.message() << std::endl;
    return -1;
  } catch (const std::exception& error) {
    std::cerr << "TEST FAILED with exception: " << error.what() << std::endl;
    return -1;
  }

  std::cout << "All USD detail layer tests passed." << std::endl;
  return 0;
}
