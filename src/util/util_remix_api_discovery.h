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
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <array>
#include <mutex>

// The C header refuses to compile for 32-bit targets, but the bridge client only needs its types.
#if _WIN64 != 1
#define REMIX_ALLOW_X86
#endif
#include <remix/remix_c.h>
#if _WIN64 != 1
#undef REMIX_ALLOW_X86
#endif

// Struct and format discovery of the Remix API (remixapi_QueryStructSupport, remixapi_TakeIgnoredStructs,
// remixapi_QueryFormatSupport), shared by the runtime, the bridge client and the unit tests.
// See docs/api-vnext-design.md, section 3.4.
namespace remixapi_discovery {

constexpr bool isKnownFunction(uint32_t function) {
  return function >= REMIXAPI_FUNCTION_CREATE_MATERIAL && function <= REMIXAPI_FUNCTION_DESCRIBE_INSTANCES;
}

// The sType range of flat extension structs (docs/api-vnext-design.md, section 3.5).
constexpr uint32_t kFlatStructFirst = 0x4E561000u;
constexpr uint32_t kFlatStructLast = 0x4E561FFFu;

constexpr bool isFlatStruct(remixapi_StructType sType) {
  return uint32_t(sType) >= kFlatStructFirst && uint32_t(sType) <= kFlatStructLast;
}

// The start of every flat extension struct. The body is the bodySize bytes from bodySize on, and it is the same on x86
// and x64.
struct FlatHeader {
  remixapi_StructType sType;
  void*               pNext;
  uint32_t            bodySize;
  uint32_t            revision;
};

// The largest flat body the bridge forwards.
constexpr uint32_t kMaxFlatBodySize = 4096;

// Returns true when CreateMeshFromBuffers decodes the VkFormat value for the vertex semantic.
// The runtime's decode (rtx_remix_api.cpp, bufferMeshFormatSupported) checks itself against this table, and the bridge
// client answers QueryFormatSupport from it.
constexpr bool vertexFormatSupported(uint32_t semantic, uint32_t format) {
  // Formats the exact decode reads with three or four components: R8G8B8A8_UNORM, R8G8B8A8_SNORM, B8G8R8A8_UNORM,
  // A2B10G10R10_UNORM_PACK32, A2B10G10R10_SNORM_PACK32, R16G16B16_SFLOAT, R16G16B16A16_UNORM, R16G16B16A16_SNORM,
  // R16G16B16A16_SFLOAT, R32G32B32_SFLOAT and R32G32B32A32_SFLOAT.
  const bool threeOrMore = format == 37 || format == 38 || format == 44 || format == 64 || format == 65 || format == 90 ||
                           format == 91 || format == 92 || format == 97 || format == 106 || format == 109;
  // Two-component formats: R16G16_UNORM, R16G16_SNORM, R16G16_SFLOAT and R32G32_SFLOAT.
  const bool two = format == 77 || format == 78 || format == 83 || format == 103;
  switch (semantic) {
  case REMIXAPI_VERTEX_SEMANTIC_POSITION:
  case REMIXAPI_VERTEX_SEMANTIC_NORMAL:
  case REMIXAPI_VERTEX_SEMANTIC_COLOR0:
    return threeOrMore;
  case REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0:
    return threeOrMore || two;
  case REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS:
    // Unsigned weights: R32_SFLOAT through R32G32B32A32_SFLOAT, R16G16(B16(A16))_SFLOAT, R8G8B8A8_UNORM,
    // B8G8R8A8_UNORM, R16G16_UNORM and R16G16B16A16_UNORM.
    return format == 100 || format == 103 || format == 106 || format == 109 || format == 83 || format == 90 ||
           format == 97 || format == 37 || format == 44 || format == 77 || format == 91;
  case REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES:
    // R8_UINT, R8G8_UINT, R8G8B8A8_USCALED, R8G8B8A8_UINT, R16_UINT, R16G16_UINT, R16G16B16A16_UINT and R32_UINT.
    return format == 13 || format == 20 || format == 39 || format == 41 || format == 74 || format == 81 ||
           format == 95 || format == 98;
  default:
    return false;
  }
}

// Returns true when CreateTexture takes the VkFormat value in remixapi_TextureInfoHostImportEXT::vkFormat and a material
// mapping reads it as it is. DXVK requires BC compression of every device, so the table does not depend on the device.
// The runtime (rtx_remix_api_material.cpp) also asks the device, and logs a format that the table and the device
// disagree on.
constexpr bool textureFormatSupported(uint32_t format) {
  // R8_UNORM, R8G8_UNORM, R8G8B8A8_UNORM, R8G8B8A8_SRGB, B8G8R8A8_UNORM, B8G8R8A8_SRGB, A2B10G10R10_UNORM_PACK32,
  // R16G16B16A16_SFLOAT, and BC1_RGB_UNORM_BLOCK (131) through BC7_SRGB_BLOCK (146): BC1 with and without alpha, BC2,
  // BC3, BC4 and BC5 (UNORM and SNORM), BC6H (UFLOAT and SFLOAT) and BC7.
  return format == 9 || format == 16 || format == 37 || format == 43 || format == 44 || format == 50 || format == 64 ||
         format == 97 || (format >= 131 && format <= 146);
}

// Returns true when use is a use that QueryFormatSupport knows.
// textureUse: REMIXAPI_FORMAT_USE_TEXTURE, which came with 1.6, is known.
constexpr bool isKnownFormatUse(uint32_t use, bool textureUse = true) {
  return use == REMIXAPI_FORMAT_USE_INDEX || (textureUse && use == REMIXAPI_FORMAT_USE_TEXTURE) ||
         (use >= REMIXAPI_FORMAT_USE_VERTEX_BASE && use <= REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_LAYER_WEIGHTS);
}

// Returns the answer of QueryFormatSupport for a known use.
constexpr bool formatSupported(uint32_t use, uint32_t format) {
  if (use == REMIXAPI_FORMAT_USE_INDEX) {
    // VK_INDEX_TYPE_UINT16 and VK_INDEX_TYPE_UINT32.
    return format == 0 || format == 1;
  }
  if (use == REMIXAPI_FORMAT_USE_TEXTURE) {
    return textureFormatSupported(format);
  }
  return vertexFormatSupported(use - REMIXAPI_FORMAT_USE_VERTEX_BASE, format);
}

// Returns the revision of sType that the runtime reads when it is chained on the function.
// Returns 0 when the runtime skips it.
// A struct added here must also be read by the function, and a struct the function stops reading must go.
constexpr uint32_t runtimeStructRevision(uint32_t function, remixapi_StructType sType) {
  switch (function) {
  case REMIXAPI_FUNCTION_CREATE_MATERIAL:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SUBSURFACE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SPEC_GLOSS_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT:
    case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPRITE_SHEET_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYERS_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_CLEAR_COAT_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_DETAIL_LAYER_WEIGHTS_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPEN_PBR_EXT:
      return 1;
    // Revision 2 takes occlusionTexture (per-pixel specular occlusion map).
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_SPECULAR_OCCLUSION_EXT:
      return 2;
    // Revision 2 takes REMIXAPI_DIELECTRIC_SPECULAR_FLAG_DIRECT_ONLY.
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_DIELECTRIC_SPECULAR_EXT:
      return 2;
    // Revision 2 takes REMIXAPI_ALPHA_SOURCE_ALBEDO_MAX_RGB.
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT:
    // Revision 2 takes the palette bands.
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT:
      return 2;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_CREATE_MESH:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_MESH_INFO:
    case REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT:
    case REMIXAPI_STRUCT_TYPE_MESH_INFO_SECONDARY_TEXCOORD_EXT:
    case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_SETUP_CAMERA:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_CAMERA_INFO:
    case REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT:
    case REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_DRAW_INSTANCE:
  case REMIXAPI_FUNCTION_RETAINED_INSTANCE:
    switch (sType) {
    // Per frame, so only on DrawInstance (REMIXAPI_INSTANCE_RAY_VISIBILITY_FLAG_SECONDARY_ONLY).
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_RAY_VISIBILITY_EXT:
      return function == REMIXAPI_FUNCTION_DRAW_INSTANCE ? 1 : 0;
    // Per frame, so only on DrawInstance. Revision 2 reads the grass fields (REMIXAPI_WIND_MODEL_FO4_GRASS).
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT:
      return function == REMIXAPI_FUNCTION_DRAW_INSTANCE ? 2 : 0;
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_OBJECT_PICKING_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT:
    case REMIXAPI_STRUCT_TYPE_DEPRECATED_LEGACY_PARTICLE_SYSTEM:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_DECAL_ORDER_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_CREATE_LIGHT:
  case REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_USD_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_GOBO_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_INDIRECT_EXT:
    case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_CREATE_TEXTURE:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_TEXTURE_INFO:
    case REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO:
    case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
      return 1;
    default:
      return 0;
    }
  case REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS:
    return sType == REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO ? 1 : 0;
  case REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS:
    return sType == REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO ? 1 : 0;
  case REMIXAPI_FUNCTION_DESCRIBE_INSTANCES:
    // The instance's own extensions, and every remixapi_InstanceInfo extension that DrawInstance reads.
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO:
    case REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT:
      return 1;
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO:
    // Per frame, so only on DrawInstance.
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_WIND_EXT:
      return 0;
    default:
      return runtimeStructRevision(REMIXAPI_FUNCTION_DRAW_INSTANCE, sType);
    }
  default:
    return 0;
  }
}

// The client versions from which the bridge carries the v-next calls (1.5) and the material descriptions (1.6).
constexpr uint64_t kBridgeVNextVersion = REMIXAPI_VERSION_MAKE(1, 5, 0);
constexpr uint64_t kBridgeMaterialVersion = REMIXAPI_VERSION_MAKE(1, 6, 0);

// Returns true when the 32-bit bridge client forwards sType on the function to the server, for a client of the given
// version. It must match the pNext switches in bridge/src/client/remix_api.cpp.
// The bridge carries CreateMeshFromBuffers, UpdateMeshFromBuffers, SetSceneConventions and DescribeInstances only for
// clients of version 1.5 or later, and forwards every flat struct on them as its bytes. For clients of 1.6 or later it
// also forwards every flat struct on CreateMaterial and DrawInstance, and remixapi_TextureInfoHostImportEXT on
// CreateTexture.
// UpdateLightDefinition forwards the same light structs as CreateLight.
constexpr bool bridgeForwardsStructForVersion(uint32_t function, remixapi_StructType sType, uint64_t clientVersion) {
  const bool vnextClient = clientVersion >= kBridgeVNextVersion;
  const bool materialClient = clientVersion >= kBridgeMaterialVersion;
  switch (function) {
  case REMIXAPI_FUNCTION_CREATE_MATERIAL:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SUBSURFACE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT:
    case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT:
      return true;
    default:
      return materialClient && isFlatStruct(sType);
    }
  case REMIXAPI_FUNCTION_CREATE_MESH:
    return sType == REMIXAPI_STRUCT_TYPE_MESH_INFO || sType == REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT ||
           sType == REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT;
  case REMIXAPI_FUNCTION_DRAW_INSTANCE:
  case REMIXAPI_FUNCTION_RETAINED_INSTANCE:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_OBJECT_PICKING_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT:
      return true;
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT:
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT:
      return vnextClient;
    default:
      return materialClient && isFlatStruct(sType);
    }
  case REMIXAPI_FUNCTION_CREATE_LIGHT:
  case REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION:
    switch (sType) {
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT:
    case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_USD_EXT:
      return true;
    default:
      return false;
    }
  case REMIXAPI_FUNCTION_SETUP_CAMERA:
    return sType == REMIXAPI_STRUCT_TYPE_CAMERA_INFO || sType == REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT ||
           sType == REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT;
  case REMIXAPI_FUNCTION_CREATE_TEXTURE:
    return sType == REMIXAPI_STRUCT_TYPE_TEXTURE_INFO ||
           (materialClient && sType == REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT);
  case REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS:
    return vnextClient && (sType == REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO || sType == REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT ||
                           isFlatStruct(sType));
  case REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS:
    return vnextClient && (sType == REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO || isFlatStruct(sType));
  case REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS:
    return vnextClient && (sType == REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO || isFlatStruct(sType));
  case REMIXAPI_FUNCTION_DESCRIBE_INSTANCES:
    // The description, every flat struct, and the instance extensions that DrawInstance forwards.
    if (!vnextClient) {
      return false;
    }
    if (sType == REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO || isFlatStruct(sType)) {
      return true;
    }
    return sType != REMIXAPI_STRUCT_TYPE_INSTANCE_INFO &&
           bridgeForwardsStructForVersion(REMIXAPI_FUNCTION_DRAW_INSTANCE, sType, clientVersion);
  default:
    return false;
  }
}

// bridgeForwardsStructForVersion for a client of this header's version when vnextClient is true, and of 1.4 otherwise.
constexpr bool bridgeForwardsStruct(uint32_t function, remixapi_StructType sType, bool vnextClient = true) {
  return bridgeForwardsStructForVersion(function, sType,
                                        vnextClient ? REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, 0)
                                                    : REMIXAPI_VERSION_MAKE(1, 4, 0));
}

// Returns the revision that a client of the given version behind the bridge gets for sType on the function.
// The server runs the runtime of the same build, so a forwarded struct has the runtime's revision.
constexpr uint32_t bridgeStructRevisionForVersion(uint32_t function, remixapi_StructType sType, uint64_t clientVersion) {
  return bridgeForwardsStructForVersion(function, sType, clientVersion) ? runtimeStructRevision(function, sType) : 0;
}

// bridgeStructRevisionForVersion for a client of this header's version when vnextClient is true, and of 1.4 otherwise.
constexpr uint32_t bridgeStructRevision(uint32_t function, remixapi_StructType sType, bool vnextClient = true) {
  return bridgeForwardsStruct(function, sType, vnextClient) ? runtimeStructRevision(function, sType) : 0;
}

// The longest pNext chain that is walked. A longer chain is cut there, which also stops a cyclic chain.
constexpr uint32_t kMaxChainLength = 64;

// Calls onStruct(sType) for each struct chained from pNext, in order.
// Stops at a null pointer, at REMIXAPI_STRUCT_TYPE_NONE, or after kMaxChainLength structs.
template<typename Fn>
void forEachChained(const void* pNext, Fn&& onStruct) {
  struct Header {
    remixapi_StructType sType;
    void*               pNext;
  };
  const Header* pHeader = static_cast<const Header*>(pNext);
  for (uint32_t i = 0; pHeader != nullptr && i < kMaxChainLength; ++i) {
    if (pHeader->sType == REMIXAPI_STRUCT_TYPE_NONE) {
      break;
    }
    onStruct(pHeader->sType);
    pHeader = static_cast<const Header*>(pHeader->pNext);
  }
}

// The log behind remixapi_TakeIgnoredStructs. The lock is taken only when a struct is skipped.
class IgnoredStructLog {
public:
  static constexpr uint32_t kCapacity = 64;

  // Counts one skip of sType on the function. A new pair past kCapacity pairs is not kept.
  void note(uint32_t function, remixapi_StructType sType, bool droppedByBridge) {
    const uint32_t bridgeFlag = droppedByBridge ? 1u : 0u;
    std::lock_guard<std::mutex> lock { m_mutex };
    for (uint32_t i = 0; i < m_count; ++i) {
      remixapi_IgnoredStruct& entry = m_entries[i];
      if (entry.function == function && entry.sType == sType && entry.droppedByBridge == bridgeFlag) {
        if (entry.count != UINT32_MAX) {
          ++entry.count;
        }
        return;
      }
    }
    if (m_count < kCapacity) {
      m_entries[m_count++] = remixapi_IgnoredStruct { function, sType, 1u, bridgeFlag };
    }
  }

  // Counts every struct chained from pNext that the runtime skips on the function.
  void noteRuntimeChain(uint32_t function, const void* pNext) {
    forEachChained(pNext, [&](remixapi_StructType sType) {
      if (runtimeStructRevision(function, sType) == 0) {
        note(function, sType, false);
      }
    });
  }

  // Moves up to capacity entries to pOut and returns how many it moved.
  // With pOut null, returns the number of entries waiting and moves nothing.
  uint32_t take(remixapi_IgnoredStruct* pOut, uint32_t capacity) {
    std::lock_guard<std::mutex> lock { m_mutex };
    if (pOut == nullptr) {
      return m_count;
    }
    const uint32_t taken = capacity < m_count ? capacity : m_count;
    for (uint32_t i = 0; i < taken; ++i) {
      pOut[i] = m_entries[i];
    }
    for (uint32_t i = taken; i < m_count; ++i) {
      m_entries[i - taken] = m_entries[i];
    }
    m_count -= taken;
    return taken;
  }

private:
  std::mutex m_mutex;
  std::array<remixapi_IgnoredStruct, kCapacity> m_entries {};
  uint32_t m_count = 0;
};

}
