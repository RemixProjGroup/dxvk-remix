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

// The struct discovery tables and the ignored-struct log (self-contained, no runtime link).

#include <cstdint>
#include <cstdio>
#include <type_traits>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_remix_pnext.h"
#include "../../../src/util/util_remix_api_discovery.h"

namespace {

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAIL: %s\n", what);
      ++g_failures;
    }
  }

  struct Header {
    remixapi_StructType sType;
    void*               pNext;
  };

  constexpr uint32_t kFunctions[] = {
    REMIXAPI_FUNCTION_CREATE_MATERIAL,
    REMIXAPI_FUNCTION_CREATE_MESH,
    REMIXAPI_FUNCTION_SETUP_CAMERA,
    REMIXAPI_FUNCTION_DRAW_INSTANCE,
    REMIXAPI_FUNCTION_CREATE_LIGHT,
    REMIXAPI_FUNCTION_CREATE_TEXTURE,
    REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION,
    REMIXAPI_FUNCTION_RETAINED_INSTANCE,
    REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS,
    REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS,
    REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS,
    REMIXAPI_FUNCTION_DESCRIBE_INSTANCES,
  };

  // Returns the function that reads structs chained on Root, or 0 for a root no listed function takes.
  template<typename Root>
  constexpr uint32_t functionOfRoot() {
    if constexpr (std::is_same_v<Root, remixapi_MaterialInfo>) {
      return REMIXAPI_FUNCTION_CREATE_MATERIAL;
    } else if constexpr (std::is_same_v<Root, remixapi_MeshInfo>) {
      return REMIXAPI_FUNCTION_CREATE_MESH;
    } else if constexpr (std::is_same_v<Root, remixapi_CameraInfo>) {
      return REMIXAPI_FUNCTION_SETUP_CAMERA;
    } else if constexpr (std::is_same_v<Root, remixapi_InstanceInfo>) {
      return REMIXAPI_FUNCTION_DRAW_INSTANCE;
    } else if constexpr (std::is_same_v<Root, remixapi_LightInfo>) {
      return REMIXAPI_FUNCTION_CREATE_LIGHT;
    } else if constexpr (std::is_same_v<Root, remixapi_TextureInfo>) {
      return REMIXAPI_FUNCTION_CREATE_TEXTURE;
    } else if constexpr (std::is_same_v<Root, remixapi_MeshDescInfo>) {
      return REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS;
    } else if constexpr (std::is_same_v<Root, remixapi_MeshUpdateInfo>) {
      return REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS;
    } else {
      return 0;
    }
  }

  // Every struct that the runtime's typed pNext lookup knows is reported for the function that takes its root.
  template<typename T>
  constexpr bool reportedByRuntime() {
    using Root = typename pnext::detail::Root<T>::Type;
    constexpr uint32_t function = functionOfRoot<Root>();
    if constexpr (function == 0) {
      return true;
    } else {
      return remixapi_discovery::runtimeStructRevision(function, pnext::detail::ToEnum<T>) >= 1;
    }
  }

  template<typename... Types>
  constexpr bool allReportedByRuntime(pnext::detail::TypeList<Types...>) {
    return (reportedByRuntime<Types>() && ...);
  }

  static_assert(allReportedByRuntime(pnext::detail::AllTypes {}),
                "A struct in rtx_remix_specialization.inl is missing from remixapi_discovery::runtimeStructRevision");

  void testTables() {
    using namespace remixapi_discovery;

    check(!isKnownFunction(0), "function 0 is unknown");
    check(!isKnownFunction(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES + 1), "the function after the last is unknown");
    for (uint32_t function : kFunctions) {
      check(isKnownFunction(function), "every listed function is known");
    }

    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO) == 1,
          "a root struct reports 1");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 1,
          "materials read asset keys");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 1,
          "meshes read asset keys");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 0,
          "instances skip asset keys");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT) == 1 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT) == 1,
          "materials read the 1.0 extensions");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT) == 1 &&
          bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT, false) == 1,
          "materials read the sky-lit particle struct, also through the bridge");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH, REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT) == 1,
          "meshes read the second texture coordinate set");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT) == 1,
          "instances read the decal order");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 1 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 1,
          "lights read asset keys");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_TEXTURE, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT) == 1,
          "textures read host imports");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_RETAINED_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT) == 1,
          "retained instances read what DrawInstance reads");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT) == 0,
          "a struct of another root is skipped");
    check(runtimeStructRevision(0, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO) == 0, "an unknown function reads nothing");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO) == 1,
          "buffer meshes report their root");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 1,
          "buffer meshes read asset keys");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT) == 0,
          "buffer meshes skip the refresh extension");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO) == 1,
          "mesh updates report their root");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 0,
          "mesh updates skip asset keys");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT) == 1,
          "instances read bone palettes");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_RETAINED_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT) == 1,
          "retained instances read bone palettes");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS, REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO) == 1,
          "conventions report their root");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO) == 1,
          "instance descriptions report their root");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT) == 1 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT) == 1,
          "instance descriptions read identities and streams");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO) == 0,
          "instance descriptions skip an instance info");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 0,
          "instance descriptions skip asset keys");
    for (uint32_t s = 1; s <= 64; ++s) {
      const auto sType = static_cast<remixapi_StructType>(s);
      if (sType != REMIXAPI_STRUCT_TYPE_INSTANCE_INFO) {
        check(runtimeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, sType) ==
                runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, sType),
              "instance descriptions read the instance extensions that DrawInstance reads");
      }
    }
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT) == 0,
          "DrawInstance skips identities");

    // The bridge forwards only structs that the runtime of the same build reads, for old and 1.5 clients.
    for (uint32_t function : kFunctions) {
      for (const bool vnextClient : { false, true }) {
        for (uint32_t s = 0; s <= 64; ++s) {
          const auto sType = static_cast<remixapi_StructType>(s);
          if (bridgeForwardsStruct(function, sType, vnextClient)) {
            check(runtimeStructRevision(function, sType) == 1, "a forwarded struct is read by the runtime");
          }
          check(bridgeStructRevision(function, sType, vnextClient) <= runtimeStructRevision(function, sType),
                "the bridge never reports more than the runtime");
          check(!bridgeForwardsStruct(function, sType, false) || bridgeForwardsStruct(function, sType, true),
                "a 1.5 client gets every struct an older client gets");
        }
      }
    }
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SPEC_GLOSS_EXT) == 0,
          "the bridge drops spec-gloss materials");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT) == 1,
          "the bridge forwards sphere lights");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 0,
          "the bridge drops the asset keys of lights");
    for (uint32_t s = 0; s <= 64; ++s) {
      const auto sType = static_cast<remixapi_StructType>(s);
      check(bridgeStructRevision(REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, sType) ==
              bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, sType),
            "the bridge forwards the same light structs on UpdateLightDefinition as on CreateLight");
    }
    for (const bool vnextClient : { false, true }) {
      check(bridgeStructRevision(REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO, vnextClient) == 1 &&
            bridgeStructRevision(REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT, vnextClient) == 1 &&
            bridgeStructRevision(REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT, vnextClient) == 1,
            "the bridge forwards SetupCamera with its parameters and frame events");
    }
    for (const bool vnextClient : { false, true }) {
      for (uint32_t s = 0; s <= 64; ++s) {
        const auto sType = static_cast<remixapi_StructType>(s);
        check(bridgeStructRevision(REMIXAPI_FUNCTION_RETAINED_INSTANCE, sType, vnextClient) ==
                bridgeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, sType, vnextClient),
              "the bridge forwards the same structs on retained instances as on DrawInstance");
      }
    }
    for (const bool vnextClient : { false, true }) {
      check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT, vnextClient) == 1 &&
            bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH, REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT, vnextClient) == 1 &&
            bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT, vnextClient) == 1 &&
            bridgeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT, vnextClient) == 1,
            "the bridge forwards albedo tints, geometry refreshes, mesh asset keys and GPU instancing");
    }
    // Clients before 1.5 keep the forwarding they had.
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO, false) == 0,
          "the bridge does not forward CreateMeshFromBuffers for old clients");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO, false) == 0,
          "the bridge does not forward UpdateMeshFromBuffers for old clients");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT, false) == 0,
          "the bridge drops bone palettes for old clients");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS, REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO, false) == 0 &&
          bridgeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO, false) == 0,
          "the bridge does not forward the conventions or the instances by id for old clients");

    // Clients of 1.5 or later get the v-next calls and their structs.
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO) == 1 &&
          bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) == 1,
          "the bridge forwards buffer meshes and their asset keys");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO) == 1,
          "the bridge forwards mesh updates");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS, REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO) == 1,
          "the bridge forwards the conventions");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO) == 1 &&
          bridgeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT) == 1 &&
          bridgeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT) == 1,
          "the bridge forwards instance descriptions, identities and streams");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT) == 1 &&
          bridgeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT) == 1,
          "the bridge forwards material overrides and bone palettes on instance descriptions");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT) == 1 &&
          bridgeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT) == 1,
          "the bridge forwards bone palettes and material overrides on DrawInstance");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT) == 1,
          "the bridge forwards GPU instancing on instance descriptions");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MESH, REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT) == 0,
          "the bridge drops second texture coordinate sets");
    check(bridgeForwardsStruct(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, static_cast<remixapi_StructType>(0x4E561FFF)) &&
          bridgeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, static_cast<remixapi_StructType>(0x4E561FFF)) == 0,
          "an unknown flat struct is forwarded, and reported as the runtime reports it");
    check(!bridgeForwardsStructForVersion(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT,
                                          REMIXAPI_VERSION_MAKE(1, 5, 0)),
          "DrawInstance does not forward flat structs for 1.5 clients");
    check(isFlatStruct(REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT) && isFlatStruct(REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT) &&
          isFlatStruct(REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT) && isFlatStruct(REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT) &&
          isFlatStruct(REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT) &&
          !isFlatStruct(REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO),
          "the flat range holds the flat structs");

    // Material descriptions and instance tints (1.6).
    constexpr uint64_t k15 = REMIXAPI_VERSION_MAKE(1, 5, 0);
    constexpr uint64_t k16 = REMIXAPI_VERSION_MAKE(1, 6, 0);
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT) == 2,
          "CreateMaterial reads material descriptions, with the largest-channel alpha source");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT) == 1 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_RETAINED_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT) == 1 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT) == 1,
          "instances read tints");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT) == 0,
          "instances skip material descriptions");
    check(bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT, k16) == 2 &&
          bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT, k15) == 0,
          "the bridge forwards material descriptions for 1.6 clients only");
    check(bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT, k16) == 1 &&
          bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT, k15) == 0,
          "the bridge forwards tints on DrawInstance for 1.6 clients only");
    check(bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT, k16) == 1,
          "the bridge forwards tints on instance descriptions");
    check(bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_TEXTURE, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT, k16) == 1 &&
          bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_TEXTURE, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT, k15) == 0,
          "the bridge forwards the texture's VkFormat and encoding for 1.6 clients only");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT) == 2,
          "a client of this header's version gets material descriptions");

    // Palette lookups and the made albedo (1.7). 0x4E561005 is reserved and read by no function.
    constexpr uint64_t k17 = REMIXAPI_VERSION_MAKE(1, 7, 0);
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, static_cast<remixapi_StructType>(0x4E561005)) == 0,
          "the reserved sType is read by no function");
    check(bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT, k17) == 2,
          "a 1.7 client keeps material descriptions");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT) == 2 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT) == 0,
          "CreateMaterial reads the made albedo's description with its palette bands");
    check(bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT, k16) == 2 &&
          bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT, k15) == 0,
          "the bridge forwards the made albedo's description with the mapping");
    // Dielectric specular (1.10), revision 2 with the highlights-only flag.
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT) == 2 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT) == 0,
          "CreateMaterial reads the dielectric specular");
    check(isFlatStruct(REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT) &&
          bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT,
                                         REMIXAPI_VERSION_MAKE(1, 10, 0)) == 2,
          "the bridge forwards the dielectric specular as a flat struct");
    // Specular occlusion (1.11, revision 2 adds occlusionTexture).
    static_assert(offsetof(remixapi_MaterialInfoSpecularOcclusionEXT, occlusionTexture) -
                  offsetof(remixapi_MaterialInfoSpecularOcclusionEXT, bodySize) == 24,
                  "Revision 1 bodySize of remixapi_MaterialInfoSpecularOcclusionEXT must remain 24.");
    static_assert(sizeof(remixapi_MaterialInfoSpecularOcclusionEXT) -
                  offsetof(remixapi_MaterialInfoSpecularOcclusionEXT, bodySize) == 32,
                  "Revision 2 bodySize of remixapi_MaterialInfoSpecularOcclusionEXT must be 32.");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT) == 2 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT) == 0,
          "CreateMaterial reads the specular occlusion (revision 2)");
    check(isFlatStruct(REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT) &&
          bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT,
                                         REMIXAPI_VERSION_MAKE(1, 11, 0)) == 2,
          "the bridge forwards the specular occlusion as a flat struct");
    // OpenPBR inputs (1.12).
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT) == 1 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT) == 0,
          "CreateMaterial reads the OpenPBR inputs");
    check(isFlatStruct(REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT) &&
          bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT,
                                         REMIXAPI_VERSION_MAKE(1, 12, 0)) == 1,
          "the bridge forwards the OpenPBR inputs as a flat struct");
    // Instance wind (1.15): revision 2 on DrawInstance only, a flat struct the bridge forwards from 1.6 on.
    check(REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT == 0x4E56100B && isFlatStruct(REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT),
          "the instance wind is the flat sType 0x4E56100B, as on the Fallout 4 line");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT) == 2 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_RETAINED_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT) == 0 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT) == 0 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT) == 0,
          "only DrawInstance reads the per-frame instance wind, at revision 2");
    check(bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT,
                                         REMIXAPI_VERSION_MAKE(1, 15, 0)) == 2 &&
          bridgeStructRevisionForVersion(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT, k15) == 0,
          "the bridge forwards the instance wind as a flat struct to 1.6 and later callers");
    for (uint32_t function : kFunctions) {
      check(runtimeStructRevision(function, static_cast<remixapi_StructType>(0x4E56100Cu)) == 0,
            "0x4E56100C, reserved for the Fallout 4 line's 1.16, is read by no function");
    }
    // The bounce light factor of lights (1.19).
    check(REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT == 0x4E56100F && isFlatStruct(REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT),
          "the light's bounce light factor is the flat sType 0x4E56100F");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT) == 1 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT) == 1,
          "both light functions read the bounce light factor");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT) == 0,
          "only lights read the bounce light factor");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT) == 0,
          "the bridge does not forward the bounce light factor");
    // Light gobos (1.8).
    check(isFlatStruct(REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT), "the light gobo is a flat struct");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT) == 1 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT) == 1,
          "both light functions read the light gobo");
    check(runtimeStructRevision(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT) == 0 &&
          runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT) == 0,
          "only lights read the light gobo");
    check(bridgeStructRevision(REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT) == 0,
          "the bridge does not forward the light gobo");
    // A newer client gets every struct that an older one gets.
    const uint64_t versions[] = {
      REMIXAPI_VERSION_MAKE(1, 0, 0), REMIXAPI_VERSION_MAKE(1, 1, 0), REMIXAPI_VERSION_MAKE(1, 4, 0), k15, k16,
    };
    const remixapi_StructType laterTypes[] = {
      REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT, REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT,
      REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT,
      REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT,
    };
    for (uint32_t function : kFunctions) {
      for (size_t v = 1; v < sizeof(versions) / sizeof(versions[0]); ++v) {
        for (remixapi_StructType sType : laterTypes) {
          check(!bridgeForwardsStructForVersion(function, sType, versions[v - 1]) ||
                  bridgeForwardsStructForVersion(function, sType, versions[v]),
                "a newer client gets every struct an older client gets");
        }
      }
    }
  }

  // The format table that the bridge client answers from matches what the runtime documents.
  void testFormatTable() {
    using namespace remixapi_discovery;

    constexpr uint32_t kPosition = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_POSITION;
    constexpr uint32_t kTexcoord = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
    constexpr uint32_t kWeights = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS;
    constexpr uint32_t kIndices = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES;
    constexpr uint32_t kTangent = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_TANGENT;
    check(formatSupported(kPosition, 106) && formatSupported(kPosition, 97) && formatSupported(kPosition, 38),
          "positions take float3, half4 and SNORM8");
    check(!formatSupported(kPosition, 103) && formatSupported(kTexcoord, 103) && formatSupported(kTexcoord, 77),
          "two components are enough only for texture coordinates");
    check(formatSupported(kWeights, 100) && !formatSupported(kWeights, 38), "weights are unsigned");
    check(formatSupported(kIndices, 13) && formatSupported(kIndices, 95) && !formatSupported(kIndices, 37),
          "blend indices are integers");
    check(!formatSupported(kTangent, 106), "tangents are not decoded");
    check(formatSupported(REMIXAPI_FORMAT_USE_INDEX, 0) && formatSupported(REMIXAPI_FORMAT_USE_INDEX, 1) &&
          !formatSupported(REMIXAPI_FORMAT_USE_INDEX, 2), "indices are 16 or 32 bits");
    check(isKnownFormatUse(REMIXAPI_FORMAT_USE_INDEX) && isKnownFormatUse(kTangent) &&
          !isKnownFormatUse(REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_LAYER_WEIGHTS + 1),
          "the known uses are the index use and one per semantic");

    // Textures: BC1 to BC7 in every variant and the plain 8-bit formats, kept as they are.
    for (uint32_t format = 131; format <= 146; ++format) {
      check(formatSupported(REMIXAPI_FORMAT_USE_TEXTURE, format), "every BC format is a texture format");
    }
    check(formatSupported(REMIXAPI_FORMAT_USE_TEXTURE, 37) && formatSupported(REMIXAPI_FORMAT_USE_TEXTURE, 43) &&
          formatSupported(REMIXAPI_FORMAT_USE_TEXTURE, 44) && formatSupported(REMIXAPI_FORMAT_USE_TEXTURE, 50),
          "RGBA8 and BGRA8 are texture formats");
    check(!formatSupported(REMIXAPI_FORMAT_USE_TEXTURE, 130) && !formatSupported(REMIXAPI_FORMAT_USE_TEXTURE, 147) &&
          !formatSupported(REMIXAPI_FORMAT_USE_TEXTURE, 0), "formats past the BC range are not texture formats");
    check(isKnownFormatUse(REMIXAPI_FORMAT_USE_TEXTURE) && !isKnownFormatUse(REMIXAPI_FORMAT_USE_TEXTURE, false),
          "the texture use is known from 1.6 on");
  }

  void testChainWalk() {
    using namespace remixapi_discovery;

    Header c { REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT, nullptr };
    Header b { REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT, &c };
    Header a { REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT, &b };

    std::vector<remixapi_StructType> seen;
    forEachChained(&a, [&](remixapi_StructType sType) { seen.push_back(sType); });
    check(seen.size() == 3 && seen[0] == a.sType && seen[1] == b.sType && seen[2] == c.sType, "the walk follows the chain in order");

    seen.clear();
    forEachChained(nullptr, [&](remixapi_StructType sType) { seen.push_back(sType); });
    check(seen.empty(), "a null chain is empty");

    Header none { REMIXAPI_STRUCT_TYPE_NONE, &a };
    Header first { REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT, &none };
    seen.clear();
    forEachChained(&first, [&](remixapi_StructType sType) { seen.push_back(sType); });
    check(seen.size() == 1, "the walk stops at sType NONE");

    Header loop { REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT, nullptr };
    loop.pNext = &loop;
    seen.clear();
    forEachChained(&loop, [&](remixapi_StructType sType) { seen.push_back(sType); });
    check(seen.size() == kMaxChainLength, "a cyclic chain is cut at kMaxChainLength");
  }

  void testIgnoredStructLog() {
    using namespace remixapi_discovery;

    IgnoredStructLog log;
    uint32_t count = 0;
    remixapi_IgnoredStruct entries[4] = {};

    check(log.take(nullptr, 0) == 0, "a new log is empty");

    // A portal and an opaque extension are read by CreateMaterial, a sphere light extension is not.
    Header unknown { static_cast<remixapi_StructType>(0x4E56FFFF), nullptr };
    Header sphere { REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT, &unknown };
    Header opaque { REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT, &sphere };
    log.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_MATERIAL, &opaque);
    log.noteRuntimeChain(REMIXAPI_FUNCTION_CREATE_MATERIAL, &opaque);
    check(log.take(nullptr, 0) == 2, "only the skipped structs are logged, once per pair");

    log.note(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT, true);
    check(log.take(nullptr, 0) == 3, "a bridge drop is its own entry");

    count = log.take(entries, 1);
    check(count == 1, "take moves at most capacity entries");
    check(entries[0].function == REMIXAPI_FUNCTION_CREATE_MATERIAL &&
          entries[0].sType == REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT &&
          entries[0].count == 2 && entries[0].droppedByBridge == 0, "the first entry counts both calls");
    check(log.take(nullptr, 0) == 2, "the rest stay in the log");

    count = log.take(entries, 4);
    check(count == 2, "take moves the remaining entries");
    check(entries[0].sType == unknown.sType && entries[0].count == 2, "the unknown sType is counted");
    check(entries[1].droppedByBridge == 1 && entries[1].count == 1, "the bridge drop keeps its flag");
    check(log.take(nullptr, 0) == 0, "the log is empty after taking everything");

    for (uint32_t i = 0; i < IgnoredStructLog::kCapacity + 8; ++i) {
      log.note(REMIXAPI_FUNCTION_DRAW_INSTANCE, static_cast<remixapi_StructType>(0x4E570000 + i), false);
    }
    check(log.take(nullptr, 0) == IgnoredStructLog::kCapacity, "the log keeps at most kCapacity pairs");
  }

}

int main() {
  testTables();
  testFormatTable();
  testChainWalk();
  testIgnoredStructLog();

  if (g_failures != 0) {
    std::printf("%d check(s) failed.\n", g_failures);
    return 1;
  }
  std::printf("All Remix API discovery tests passed.\n");
  return 0;
}
