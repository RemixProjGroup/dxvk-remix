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

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#define REMIX_WINAPI_NO_INCLUDE
#define REMIX_WINAPI_NO_LIBRARY_LOADER

#include "../../test_utils.h"
#include "../../../src/util/util_remix_api_version.h"

namespace dxvk {

  Logger Logger::s_instance("test_remix_api_slots.log");

  namespace {

    constexpr uint8_t kCanary = 0xCD;
    constexpr size_t kCanaryBytes = 64;

    void require(bool condition, const char* pMessage) {
      if (!condition) {
        throw DxvkError(pMessage);
      }
    }

    remixapi_ErrorCode initialize(uint64_t version, std::vector<uint8_t>& buffer) {
      remixapi_InitializeLibraryInfo info = {};
      info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
      info.version = version;
      return remixapi_InitializeLibrary(&info, reinterpret_cast<remixapi_Interface*>(buffer.data()));
    }

    // A client allocates only the interface it knows, so the bytes behind it must stay untouched.
    // The client's part starts zeroed, so a null first or last pointer means that the runtime did not write it.
    void testClientInterfaceSize(uint64_t version, size_t clientBytes, const char* pMessage) {
      std::vector<uint8_t> buffer(sizeof(remixapi_Interface) + kCanaryBytes, kCanary);
      std::memset(buffer.data(), 0, clientBytes);
      require(initialize(version, buffer) == REMIXAPI_ERROR_CODE_SUCCESS, pMessage);

      for (size_t i = clientBytes; i < buffer.size(); ++i) {
        require(buffer[i] == kCanary, pMessage);
      }

      void* pFirst = nullptr;
      void* pLast = nullptr;
      std::memcpy(&pFirst, buffer.data(), sizeof(void*));
      std::memcpy(&pLast, buffer.data() + clientBytes - sizeof(void*), sizeof(void*));
      require(pFirst != nullptr && pLast != nullptr, pMessage);
    }

    void testRejectedVersion(uint64_t version, const char* pMessage) {
      std::vector<uint8_t> buffer(sizeof(remixapi_Interface) + kCanaryBytes, kCanary);
      require(initialize(version, buffer) == REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION, pMessage);

      for (const uint8_t byte : buffer) {
        require(byte == kCanary, pMessage);
      }
    }

    constexpr size_t kCurrentInterfaceBytes = sizeof(remixapi_Interface);
    constexpr size_t kBaselineInterfaceBytes = 41 * sizeof(void*);
    constexpr size_t kDiscoveryInterfaceBytes = 43 * sizeof(void*);
    constexpr size_t kBufferMeshInterfaceBytes = 48 * sizeof(void*);
    constexpr size_t kDeformingInterfaceBytes = 51 * sizeof(void*);
    constexpr size_t kInstanceInterfaceBytes = 55 * sizeof(void*);
    constexpr size_t kD3D9ImportInterfaceBytes = 57 * sizeof(void*);
    constexpr size_t kDistortionInterfaceBytes = 58 * sizeof(void*);

  }

  void testVersions() {
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(0, 1000, 0), kBaselineInterfaceBytes, "0.1000.0 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(0, 1000, 1), kBaselineInterfaceBytes, "0.1000.1 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 0, 0), kBaselineInterfaceBytes, "1.0.0 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 1, 0), kDiscoveryInterfaceBytes, "1.1.0 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 2, 0), kBufferMeshInterfaceBytes, "1.2.0 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 3, 0), kDeformingInterfaceBytes, "1.3.0 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 4, 0), kInstanceInterfaceBytes, "1.4.0 client keeps its canary");
    // 1.6 to 1.8 append no slot, so they get the 1.5 interface; 1.9 appends SetDistortionVolumes.
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 5, 0), kD3D9ImportInterfaceBytes, "1.5.0 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 8, 0), kD3D9ImportInterfaceBytes, "1.8.0 client keeps its canary");
    // 1.10 to 1.16 append no slot, so they get the 1.9 interface; 1.17 appends DrawParticleBatch.
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 9, 0), kDistortionInterfaceBytes, "1.9.0 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 16, 0), kDistortionInterfaceBytes, "1.16.0 client keeps its canary");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(1, 17, 0), kCurrentInterfaceBytes, "1.17.0 client gets the whole interface");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH),
                            kCurrentInterfaceBytes, "client at the runtime's version");
    testClientInterfaceSize(REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH + 1),
                            kCurrentInterfaceBytes, "newer patch is served the runtime's interface");

    testRejectedVersion(REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR + 1, 0), "next minor is rejected");
    testRejectedVersion(REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR + 1, 0, 0), "next major is rejected");
    testRejectedVersion(REMIXAPI_VERSION_MAKE(0, 6, 6), "upstream 0.x client is rejected");
    testRejectedVersion(REMIXAPI_VERSION_MAKE(0, 1001, 0), "other 0.x line is rejected");
  }

  // A 1.1 client gets the discovery slots, and they answer.
  void testDiscoverySlots() {
    remixapi_InitializeLibraryInfo info = {};
    info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
    info.version = REMIXAPI_VERSION_MAKE(1, 1, 0);
    remixapi_Interface interf = {};
    require(remixapi_InitializeLibrary(&info, &interf) == REMIXAPI_ERROR_CODE_SUCCESS, "1.1 client initializes");
    require(interf.QueryStructSupport != nullptr && interf.TakeIgnoredStructs != nullptr, "1.1 client gets the discovery slots");

    uint32_t revision = 0;
    require(interf.QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT, &revision) ==
            REMIXAPI_ERROR_CODE_SUCCESS && revision == 1, "the runtime reads opaque materials");
    require(interf.QueryStructSupport(0, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO, &revision) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS,
            "an unknown function is rejected");

    uint32_t count = 0;
    require(interf.TakeIgnoredStructs(nullptr, 0, &count) == REMIXAPI_ERROR_CODE_SUCCESS, "the ignored-struct log answers");
    require(interf.TakeIgnoredStructs(nullptr, 0, nullptr) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "a null count is rejected");
    require(interf.QueryFormatSupport == nullptr && interf.CreateMeshFromBuffers == nullptr, "1.1 client gets no 1.2 slots");
  }

  // A 1.2 client gets the buffer mesh slots. Without a registered device only the queries and ReleaseBuffer answer.
  // Formats are VkFormat values: 106 R32G32B32_SFLOAT, 97 R16G16B16A16_SFLOAT, 90 R16G16B16_SFLOAT, 103 R32G32_SFLOAT,
  // 37 R8G8B8A8_UNORM, 38 R8G8B8A8_SNORM, 65 A2B10G10R10_SNORM_PACK32, 83 R16G16_SFLOAT, 77 R16G16_UNORM,
  // 44 B8G8R8A8_UNORM and 131 BC1_RGB_UNORM_BLOCK. Index formats are VkIndexType values.
  void testBufferMeshSlots() {
    remixapi_InitializeLibraryInfo info = {};
    info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
    info.version = REMIXAPI_VERSION_MAKE(1, 2, 0);
    remixapi_Interface interf = {};
    require(remixapi_InitializeLibrary(&info, &interf) == REMIXAPI_ERROR_CODE_SUCCESS, "1.2 client initializes");
    require(interf.QueryFormatSupport != nullptr && interf.CreateBufferFromData != nullptr && interf.ImportD3D11Buffer != nullptr &&
            interf.ReleaseBuffer != nullptr && interf.CreateMeshFromBuffers != nullptr, "1.2 client gets the buffer mesh slots");

    const auto supported = [&](uint32_t use, uint32_t format) {
      remixapi_Bool out = 2;
      require(interf.QueryFormatSupport(use, format, &out) == REMIXAPI_ERROR_CODE_SUCCESS, "a known use answers");
      return out == 1;
    };
    constexpr uint32_t kPosition = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_POSITION;
    constexpr uint32_t kNormal = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_NORMAL;
    constexpr uint32_t kTexcoord = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_TEXCOORD0;
    constexpr uint32_t kColor = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_COLOR0;
    constexpr uint32_t kWeights = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS;
    require(supported(kPosition, 106), "float3 positions");
    require(supported(kPosition, 97), "half4 positions");
    require(supported(kPosition, 90), "half3 positions");
    require(!supported(kPosition, 103), "two-component positions are not decoded");
    require(supported(kNormal, 37), "UNORM normals");
    require(supported(kNormal, 38), "SNORM normals");
    require(supported(kNormal, 65), "packed SNORM normals");
    require(supported(kTexcoord, 83), "half2 texture coordinates");
    require(supported(kTexcoord, 77), "UNORM16 texture coordinates");
    require(supported(kColor, 44), "BGRA8 colors");
    require(!supported(REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_TANGENT, 106), "tangents are not decoded");
    require(supported(kWeights, 37), "UNORM8 blend weights");
    require(!supported(kPosition, 131), "a block format is not a vertex format");
    require(supported(REMIXAPI_FORMAT_USE_INDEX, 0), "16-bit indices");
    require(supported(REMIXAPI_FORMAT_USE_INDEX, 1), "32-bit indices");
    require(!supported(REMIXAPI_FORMAT_USE_INDEX, 2), "8-bit indices are not decoded");
    remixapi_Bool out = 0;
    require(interf.QueryFormatSupport(0, 106, &out) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "an unknown use is rejected");
    require(interf.QueryFormatSupport(kPosition, 106, nullptr) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "a null result is rejected");

    uint32_t revision = 0;
    require(interf.QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO, &revision) ==
            REMIXAPI_ERROR_CODE_SUCCESS && revision == 1, "the runtime reads buffer mesh descriptions");

    require(interf.ReleaseBuffer(0x1234) == REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT, "releasing an unknown buffer is reported");
    const uint32_t bytes[4] = {};
    require(interf.CreateBufferFromData(bytes, sizeof(bytes), 0, 0) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "buffer id 0 is rejected");
    require(interf.CreateBufferFromData(bytes, sizeof(bytes), 1, 0) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED,
            "a buffer needs a device");
    remixapi_MeshDescInfo desc = {};
    desc.sType = REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO;
    desc.hash = 1;
    remixapi_MeshHandle handle = nullptr;
    require(interf.CreateMeshFromBuffers(&desc, &handle) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED, "a mesh needs a device");
    require(interf.CreateHostBuffer == nullptr && interf.UpdateMeshFromBuffers == nullptr, "1.2 client gets no 1.3 slots");
  }

  // A 1.3 client gets the host buffer and mesh update slots, and the skin formats answer.
  // Formats are VkFormat values: 100 R32_SFLOAT, 83 R16G16_SFLOAT, 37 R8G8B8A8_UNORM, 38 R8G8B8A8_SNORM,
  // 41 R8G8B8A8_UINT, 39 R8G8B8A8_USCALED, 13 R8_UINT, 81 R16G16_UINT, 95 R16G16B16A16_UINT and 98 R32_UINT.
  void testDeformingSkinnedSlots() {
    remixapi_InitializeLibraryInfo info = {};
    info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
    info.version = REMIXAPI_VERSION_MAKE(1, 3, 0);
    remixapi_Interface interf = {};
    require(remixapi_InitializeLibrary(&info, &interf) == REMIXAPI_ERROR_CODE_SUCCESS, "1.3 client initializes");
    require(interf.CreateHostBuffer != nullptr && interf.BufferWritten != nullptr && interf.UpdateMeshFromBuffers != nullptr,
            "1.3 client gets the host buffer and mesh update slots");

    const auto supported = [&](uint32_t use, uint32_t format) {
      remixapi_Bool out = 2;
      require(interf.QueryFormatSupport(use, format, &out) == REMIXAPI_ERROR_CODE_SUCCESS, "a known use answers");
      return out == 1;
    };
    constexpr uint32_t kWeights = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_BLEND_WEIGHTS;
    constexpr uint32_t kIndices = REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_BLEND_INDICES;
    require(supported(kWeights, 100), "one float weight");
    require(supported(kWeights, 83), "half2 weights");
    require(supported(kWeights, 37), "UNORM8 weights");
    require(!supported(kWeights, 38), "SNORM weights are not decoded");
    require(!supported(kWeights, 41), "integer weights are not decoded");
    require(supported(kIndices, 41), "UINT8 indices");
    require(supported(kIndices, 39), "USCALED8 indices");
    require(supported(kIndices, 13), "one UINT8 index");
    require(supported(kIndices, 81), "two UINT16 indices");
    require(supported(kIndices, 95), "four UINT16 indices");
    require(supported(kIndices, 98), "one UINT32 index");
    require(!supported(kIndices, 37), "UNORM indices are not decoded");
    require(!supported(REMIXAPI_FORMAT_USE_VERTEX_BASE + REMIXAPI_VERTEX_SEMANTIC_POSITION, 100),
            "one-component positions are not decoded");

    uint32_t revision = 0;
    require(interf.QueryStructSupport(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO, &revision) ==
            REMIXAPI_ERROR_CODE_SUCCESS && revision == 1, "the runtime reads mesh updates");
    require(interf.QueryStructSupport(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT, &revision) ==
            REMIXAPI_ERROR_CODE_SUCCESS && revision == 1, "DrawInstance reads bone palettes");
    require(interf.QueryStructSupport(REMIXAPI_FUNCTION_RETAINED_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT, &revision) ==
            REMIXAPI_ERROR_CODE_SUCCESS && revision == 1, "retained instances read bone palettes");

    void* mapped = reinterpret_cast<void*>(uintptr_t(1));
    require(interf.CreateHostBuffer(64, 1, 0, nullptr) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "a host buffer needs out_mapped");
    require(interf.CreateHostBuffer(64, 1, REMIXAPI_BUFFER_FLAG_IMMUTABLE, &mapped) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS,
            "host buffer flags are reserved");
    require(interf.CreateHostBuffer(64, 1, 0, &mapped) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED && mapped == nullptr,
            "a host buffer needs a device and leaves out_mapped null");
    require(interf.BufferWritten(1, 0, 0) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED, "BufferWritten needs a device");
    remixapi_MeshUpdateInfo update = {};
    update.sType = REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO;
    update.submesh = UINT32_MAX;
    require(interf.UpdateMeshFromBuffers(reinterpret_cast<remixapi_MeshHandle>(uintptr_t(1)), &update) ==
            REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED, "a mesh update needs a device");
    require(interf.SetSceneConventions == nullptr && interf.DescribeInstances == nullptr, "1.3 client gets no 1.4 slots");
  }

  // A 1.4 client gets the conventions and instance slots. Without a registered device they check their arguments and
  // stop.
  void testInstanceSlots() {
    remixapi_InitializeLibraryInfo info = {};
    info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
    info.version = REMIXAPI_VERSION_MAKE(1, 4, 0);
    remixapi_Interface interf = {};
    require(remixapi_InitializeLibrary(&info, &interf) == REMIXAPI_ERROR_CODE_SUCCESS, "1.4 client initializes");
    require(interf.SetSceneConventions != nullptr && interf.DescribeInstances != nullptr && interf.UpdateInstances != nullptr &&
            interf.DestroyInstances != nullptr, "1.4 client gets the conventions and instance slots");

    uint32_t revision = 0;
    const auto reads = [&](uint32_t function, remixapi_StructType sType) {
      revision = 2;
      require(interf.QueryStructSupport(function, sType, &revision) == REMIXAPI_ERROR_CODE_SUCCESS, "a known function answers");
      return revision == 1;
    };
    require(reads(REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS, REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO), "the runtime reads conventions");
    require(reads(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO), "the runtime reads instance descriptions");
    require(reads(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT), "instance descriptions read identities");
    require(reads(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_STREAM_EXT), "instance descriptions read streams");
    require(reads(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT),
            "instance descriptions read what DrawInstance reads");
    require(!reads(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO), "an instance info is not a description");
    require(!reads(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_OBJECT_IDENTITY_EXT), "DrawInstance skips identities");

    remixapi_SceneConventionsInfo conventions = {};
    conventions.sType = REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO;
    require(interf.SetSceneConventions(nullptr) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "conventions need a struct");
    conventions.matrixLayout = 7;
    require(interf.SetSceneConventions(&conventions) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "an unknown matrix layout is rejected");
    conventions.matrixLayout = REMIXAPI_MATRIX_LAYOUT_ROW_VECTOR_4X4;
    conventions.uvOrigin = 2;
    require(interf.SetSceneConventions(&conventions) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "an unknown texture origin is rejected");
    conventions.uvOrigin = REMIXAPI_UV_ORIGIN_BOTTOM_LEFT;
    conventions.flags = 0x100;
    require(interf.SetSceneConventions(&conventions) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "reserved convention flags are rejected");
    conventions.flags = REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD;
    conventions.unitsPerMeter = -1.f;
    require(interf.SetSceneConventions(&conventions) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "negative units are rejected");
    conventions.unitsPerMeter = 100.f;
    require(interf.SetSceneConventions(&conventions) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED,
            "valid conventions need a device");

    remixapi_InstanceUpdate update = {};
    update.id = 1;
    update.flags = 0x10;
    require(interf.UpdateInstances(&update, 1) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "the tint flag is reserved");
    update.flags = REMIXAPI_INSTANCE_UPDATE_VISIBILITY;
    update.id = 0;
    require(interf.UpdateInstances(&update, 1) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "instance id 0 is rejected");
    update.id = 1;
    require(interf.UpdateInstances(nullptr, 1) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "updates need an array");
    require(interf.UpdateInstances(&update, 0) == REMIXAPI_ERROR_CODE_SUCCESS, "no updates is a success");
    require(interf.UpdateInstances(&update, 1) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED, "updates need a device");

    remixapi_InstanceDescInfo desc = {};
    desc.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO;
    desc.id = 1;
    require(interf.DescribeInstances(&desc, 1) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED, "instances need a device");
    const uint64_t id = 1;
    require(interf.DestroyInstances(&id, 1) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED, "a destroy needs a device");
    require(interf.ImportD3D9Buffer == nullptr && interf.ImportD3D9TextureVNext == nullptr, "1.4 client gets no 1.5 slots");
  }

  // A 1.5 client gets the D3D9 import slots. Without a registered device they check their arguments and stop.
  void testD3D9ImportSlots() {
    remixapi_InitializeLibraryInfo info = {};
    info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
    info.version = REMIXAPI_VERSION_MAKE(1, 5, 0);
    remixapi_Interface interf = {};
    require(remixapi_InitializeLibrary(&info, &interf) == REMIXAPI_ERROR_CODE_SUCCESS, "1.5 client initializes");
    require(interf.ImportD3D9Buffer != nullptr && interf.ImportD3D9TextureVNext != nullptr, "1.5 client gets the D3D9 import slots");

    // Any non-null pointer passes the argument checks, which come before the device is looked up.
    uint32_t object = 0;
    require(interf.ImportD3D9Buffer(nullptr, 1, 0) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "a buffer import needs a buffer");
    require(interf.ImportD3D9Buffer(&object, 0, 0) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "buffer id 0 is rejected");
    require(interf.ImportD3D9Buffer(&object, 1, REMIXAPI_BUFFER_FLAG_IMMUTABLE | REMIXAPI_BUFFER_FLAG_HOST_WRITES) ==
            REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "IMMUTABLE and HOST_WRITES together are rejected");
    require(interf.ImportD3D9Buffer(&object, 1, 0x4) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "reserved buffer flags are rejected");
    require(interf.ImportD3D9Buffer(&object, 1, 0) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED,
            "a buffer import needs a device");

    remixapi_TextureHandle handle = nullptr;
    uint64_t hash = 0;
    require(interf.ImportD3D9TextureVNext(nullptr, 1, 0, 0, &hash, &handle) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS,
            "a texture import needs a texture");
    require(interf.ImportD3D9TextureVNext(&object, 1, 0, 0, &hash, nullptr) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS,
            "a texture import needs a handle");
    require(interf.ImportD3D9TextureVNext(&object, 0, 0, 0, &hash, &handle) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS,
            "hash 0 needs the runtime hash flag");
    require(interf.ImportD3D9TextureVNext(&object, 1, 0, REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH, &hash, &handle) ==
            REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "the runtime hash flag needs hash 0");
    require(interf.ImportD3D9TextureVNext(&object, 1, 9, 0, &hash, &handle) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS,
            "an unknown encoding is rejected");
    require(interf.ImportD3D9TextureVNext(&object, 0, 0, REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH, &hash, &handle) ==
            REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED, "a texture import needs a device");
    const uint32_t viewFlags = REMIXAPI_D3D9_TEXTURE_IMPORT_IN_PLACE | REMIXAPI_D3D9_TEXTURE_IMPORT_SRGB |
                               REMIXAPI_D3D9_TEXTURE_IMPORT_OPAQUE_ALPHA;
    require(interf.ImportD3D9TextureVNext(&object, 1, 0, viewFlags, &hash, &handle) ==
            REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED, "the in-place, sRGB and opaque alpha flags are known");
    require(interf.ImportD3D9TextureVNext(&object, 1, 0, 0x10, &hash, &handle) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS,
            "reserved texture import flags are rejected");

    // The tint flag stays reserved for 1.5 callers.
    remixapi_InstanceUpdate update = {};
    update.id = 1;
    update.flags = REMIXAPI_INSTANCE_UPDATE_TINT;
    require(interf.UpdateInstances(&update, 1) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "the tint flag is reserved before 1.6");
  }

  // A 1.6 client reads material descriptions, instance tints and texture formats. Without a registered device the
  // queries answer from the shared table.
  void testMaterialDescriptions() {
    remixapi_InitializeLibraryInfo info = {};
    info.sType = REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO;
    info.version = REMIXAPI_VERSION_MAKE(1, 6, 0);
    remixapi_Interface interf = {};
    require(remixapi_InitializeLibrary(&info, &interf) == REMIXAPI_ERROR_CODE_SUCCESS, "1.6 client initializes");

    uint32_t revision = 0;
    const auto reads = [&](uint32_t function, remixapi_StructType sType) {
      revision = 2;
      require(interf.QueryStructSupport(function, sType, &revision) == REMIXAPI_ERROR_CODE_SUCCESS, "a known function answers");
      return revision == 1;
    };
    revision = 0xFFFFu;
    require(interf.QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_EXT,
                                      &revision) == REMIXAPI_ERROR_CODE_SUCCESS && revision == 2,
            "the runtime reads material descriptions, with the largest-channel alpha source");
    revision = 0xFFFFu;
    require(interf.QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_MAPPING_ALBEDO_EXT,
                                      &revision) == REMIXAPI_ERROR_CODE_SUCCESS && revision == 2,
            "the runtime reads the made albedo's description, with palette bands");
    revision = 2;
    require(interf.QueryStructSupport(REMIXAPI_FUNCTION_CREATE_MATERIAL, static_cast<remixapi_StructType>(0x4E561005),
                                      &revision) == REMIXAPI_ERROR_CODE_SUCCESS && revision == 0,
            "the reserved sType 0x4E561005 is read by no function");
    require(reads(REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT), "DrawInstance reads tints");
    require(reads(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, REMIXAPI_STRUCT_TYPE_INSTANCE_TINT_EXT), "instance descriptions read tints");
    require(reads(REMIXAPI_FUNCTION_CREATE_TEXTURE, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT), "textures read VkFormats");

    const auto textureFormat = [&](uint32_t format) {
      remixapi_Bool out = 2;
      require(interf.QueryFormatSupport(REMIXAPI_FORMAT_USE_TEXTURE, format, &out) == REMIXAPI_ERROR_CODE_SUCCESS,
              "the texture use answers");
      return out == 1;
    };
    require(textureFormat(133), "BC1 with alpha");
    require(textureFormat(135), "BC2");
    require(textureFormat(140), "BC4 SNORM");
    require(textureFormat(142), "BC5 SNORM");
    require(textureFormat(143) && textureFormat(144), "BC6H");
    require(textureFormat(146), "BC7 sRGB");
    require(!textureFormat(147), "an ETC2 format is not a texture format");

    remixapi_InstanceUpdate update = {};
    update.id = 1;
    update.flags = REMIXAPI_INSTANCE_UPDATE_TINT;
    update.tint[0] = std::nanf("");
    require(interf.UpdateInstances(&update, 1) == REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS, "a NaN tint is rejected");
    update.tint[0] = 0.5f;
    update.tint[1] = update.tint[2] = update.tint[3] = 1.f;
    require(interf.UpdateInstances(&update, 1) == REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED,
            "a tint update passes its checks and needs a device");
  }

}

int main() {
  try {
    dxvk::testVersions();
    dxvk::testDiscoverySlots();
    dxvk::testBufferMeshSlots();
    dxvk::testDeformingSkinnedSlots();
    dxvk::testInstanceSlots();
    dxvk::testD3D9ImportSlots();
    dxvk::testMaterialDescriptions();
  } catch (const dxvk::DxvkError& error) {
    std::cerr << "TEST FAILED: " << error.message() << std::endl;
    return -1;
  } catch (const std::exception& error) {
    std::cerr << "TEST FAILED with exception: " << error.what() << std::endl;
    return -1;
  }

  std::cout << "All Remix API version tests passed." << std::endl;
  return 0;
}
