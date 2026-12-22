/*
 * Copyright (c) 2022-2024, NVIDIA CORPORATION. All rights reserved.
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
#include <windows.h>

#include "version.h"
#include "module_processing.h"
#include "remix_api.h"

#include "util_bridge_assert.h"
#include "util_circularbuffer.h"
#include "util_commands.h"
#include "util_common.h"
#include "util_devicecommand.h"
#include "util_filesys.h"
#include "util_guid.h"
#include "util_hack_d3d_debug.h"
#include "util_messagechannel.h"
#include "util_modulecommand.h"
#include "util_once.h"
#include "util_process.h"
#include "util_remixapi.h"
#include "util_seh.h"
#include "util_semaphore.h"
#include "util_sharedheap.h"
#include "util_sharedmemory.h"
#include "util_texture_and_volume.h"
#include "util_version.h"

#include "log/log.h"
#include "config/config.h"
#include "config/global_options.h"
#include "server_options.h"
#include "../client/client_options.h"

#include "../tracy/tracy.hpp"
#include "util_perfbridge.h"
#include "../../../src/util/util_remix_api_discovery.h"
#include <algorithm>
#include <iostream>
#include <limits>
#include <d3d9.h>
#include <assert.h>
#include <map>
#include <atomic>
#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace Commands;
using namespace bridge_util;
using namespace remixapi::util;

// NOTE: This extension is really useful for debugging the Bridge child process from the parent process:
// https://marketplace.visualstudio.com/items?itemName=vsdbgplat.MicrosoftChildProcessDebuggingPowerTool

#define SEND_OPTIONAL_SERVER_RESPONSE(hresult, uid) { \
    if (GlobalOptions::getSendAllServerResponses()) { \
      ServerMessage c(Commands::Bridge_Response, uid); \
      c.send_data(hresult); \
    } \
  } 

// With async creates (no response) a failure would be invisible to the game, so it is counted and reported instead
// (util_perfbridge.h, noteAsyncCreateFailure). Used only inside ProcessDeviceCommandQueue (rpcHeader in scope).
#define SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, uid) { \
    if (GlobalOptions::getSendCreateFunctionServerResponses() || GlobalOptions::getSendAllServerResponses()) { \
      ServerMessage c(Commands::Bridge_Response, uid); \
      c.send_data(hresult); \
    } else if (FAILED(hresult)) { \
      bridge_util::perf::noteAsyncCreateFailure((uint16_t) rpcHeader.command, (long) (hresult)); \
    } \
  }

#define PULL(type, name) const auto& name = (type)DeviceBridge::get_data()
#define PULL_I(name) PULL(INT, name)
#define PULL_U(name) PULL(UINT, name)
#define PULL_D(name) PULL(DWORD, name)
#define PULL_H(name) PULL(HRESULT, name)
#define PULL_HND(name) \
            PULL_U(name); \
            assert(name != NULL)
#define PULL_DATA(size, name) \
            uint32_t name##_len = DeviceBridge::get_data((void**)&name); \
            assert(name##_len == 0 || size == name##_len)
#define PULL_OBJ(type, name) \
            type* name = nullptr; \
            PULL_DATA(sizeof(type), name)
#define CHECK_DATA_OFFSET (DeviceBridge::get_data_pos() == rpcHeader.dataOffset)
#define GET_HND(name) \
            const auto& name = rpcHeader.pHandle; \
            assert(name != NULL)
#define GET_HDR_VAL(name) \
            const DWORD& name = rpcHeader.pHandle;
#define GET_RES(name, map) \
            GET_HND(name##Handle); \
            const auto name = findOrNull(map, name##Handle); \
            assert(name != NULL)

// NOTE: MSDN states HWNDs are safe to cross x86-->x64 boundary, and that a truncating cast should be used:
// https://docs.microsoft.com/en-us/windows/win32/winprog64/interprocess-communication?redirectedfrom=MSDN
#define TRUNCATE_HANDLE(type, input) (type)(size_t)(input)

bool bDxvkModuleLoaded = false;
std::chrono::steady_clock::time_point gTimeStart;

// Shared memory and IPC channels
Guid gUniqueIdentifier;
NamedSemaphore* gpPresent = nullptr;
std::unique_ptr<MessageChannelServer> gpClientMessageChannel;
// D3D Library handle
typedef IDirect3D9* (WINAPI* D3DC9)(UINT);
typedef HRESULT(WINAPI* D3DC9Ex)(UINT, IDirect3D9Ex**);
HMODULE ghModule;
LPDIRECT3D9 gpD3D;

static void shutdownSentryIfLoaded() {
  if (ghModule == nullptr) {
    return;
  }
  typedef void (__stdcall * RtxSentryShutdownFn)();
  const auto fn = reinterpret_cast<RtxSentryShutdownFn>(GetProcAddress(ghModule, "RtxSentryShutdown"));
  if (fn != nullptr) {
    fn();
  }
}

// Writes the runtime's "[Session] clean shutdown" line, which tells a bug report that the renderer did not crash.
// The runtime writes the line once, so later calls do nothing.
static void logRuntimeSessionEnd(const char* reason) {
  if (ghModule == nullptr) {
    return;
  }
  typedef void (__stdcall * RtxLogSessionEndFn)(const char*);
  const auto fn = reinterpret_cast<RtxLogSessionEndFn>(GetProcAddress(ghModule, "RtxLogSessionEnd"));
  if (fn != nullptr) {
    fn(reason);
  }
}

struct SentryShutdownOnExit {
  ~SentryShutdownOnExit() {
    shutdownSentryIfLoaded();
  }
};

// Mapping between client and server pointer addresses
std::unordered_map<uint32_t, IDirect3DDevice9*> gpD3DDevices;
std::unordered_map<uint32_t, IDirect3DResource9*> gpD3DResources; // For Textures, Buffers, and Surfaces
std::unordered_map<uint32_t, IDirect3DVolume9*> gpD3DVolumes;
std::unordered_map<uint32_t, IDirect3DVertexDeclaration9*> gpD3DVertexDeclarations;
std::unordered_map<uint32_t, IDirect3DStateBlock9*> gpD3DStateBlocks;
std::unordered_map<uint32_t, IDirect3DVertexShader9*> gpD3DVertexShaders;
std::unordered_map<uint32_t, IDirect3DPixelShader9*> gpD3DPixelShaders;
std::unordered_map<uint32_t, IDirect3DSwapChain9*> gpD3DSwapChains;
std::unordered_map<uint32_t, IDirect3DQuery9*> gpD3DQuery;
std::unordered_map<uint32_t, void*> gMapRemixApi;

namespace {
  // Returns the server object for a client handle, or null when there is none. A miss inserts nothing.
  template<typename Map>
  typename Map::mapped_type findOrNull(const Map& map, const uint32_t handle) {
    const auto it = map.find(handle);
    return it != map.end() ? it->second : nullptr;
  }

  // The device of the last device lookup. Consecutive commands and state records almost always name the same device.
  // Every change to gpD3DDevices calls forgetDeviceLookup().
  struct DeviceLookup {
    bool valid = false;
    uint32_t handle = 0;
    IDirect3DDevice9* pDevice = nullptr;
  } gLastDeviceLookup;

  IDirect3DDevice9* findOrNull(const std::unordered_map<uint32_t, IDirect3DDevice9*>& map, const uint32_t handle) {
    if (&map == &gpD3DDevices && gLastDeviceLookup.valid && gLastDeviceLookup.handle == handle) {
      return gLastDeviceLookup.pDevice;
    }
    const auto it = map.find(handle);
    IDirect3DDevice9* const pDevice = it != map.end() ? it->second : nullptr;
    if (&map == &gpD3DDevices && pDevice != nullptr) {
      gLastDeviceLookup = { true, handle, pDevice };
    }
    return pDevice;
  }

  void forgetDeviceLookup() {
    gLastDeviceLookup = {};
  }
}

// Global state
bool gbBridgeRunning = true;
HANDLE hWait;

namespace {
template<typename SerializableT>
static void deserializeFromQueue(SerializableT& serializableT) {
  static_assert(is_serializable_v<SerializableT>, "deserializeRemixApiT(...)  may only be called with defined Serializable<T> types");
  void* pSlzdData = nullptr;
  const auto size = DeviceBridge::get_data(&pSlzdData);
  SerializableT dslz(pSlzdData);
  assert(size == dslz.size());
  dslz.deserialize();
  serializableT = std::move(dslz);
}

// The extensions of one light call, kept here until the call returns.
struct LightExtensions {
  serialize::LightInfoSphere sphere;
  serialize::LightInfoRect rect;
  serialize::LightInfoDisk disk;
  serialize::LightInfoCylinder cylinder;
  serialize::LightInfoDistant distant;
  serialize::LightInfoDome dome;
  serialize::LightInfoUSD usd;
};

// Reads a light description as the client sends it for CreateLight and UpdateLightDefinition: the LightInfo, then
// each extension after a true Bool, then a false Bool. The extensions are chained into lightInfo from exts.
void pullLightInfo(const char* command, serialize::LightInfo& lightInfo, LightExtensions& exts) {
  const auto lightSType = remixapi::pullSType();
  assert(lightSType == REMIXAPI_STRUCT_TYPE_LIGHT_INFO);
  (void) lightSType;
  deserializeFromQueue(lightInfo);
  lightInfo.pNext = nullptr;

  bool bLightExtExists = remixapi::pullBool();
  auto* pInfoProto = &getInfoProto(lightInfo);
  while(bLightExtExists) {
    const auto extSType = remixapi::pullSType();
    switch (extSType) {
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT:
      {
        assert(!exts.sphere.pNext);
        deserializeFromQueue(exts.sphere);
        pInfoProto->pNext = &(exts.sphere);
        pInfoProto = &getInfoProto(exts.sphere);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT:
      {
        assert(!exts.rect.pNext);
        deserializeFromQueue(exts.rect);
        pInfoProto->pNext = &(exts.rect);
        pInfoProto = &getInfoProto(exts.rect);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT:
      {
        assert(!exts.disk.pNext);
        deserializeFromQueue(exts.disk);
        pInfoProto->pNext = &(exts.disk);
        pInfoProto = &getInfoProto(exts.disk);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT:
      {
        assert(!exts.cylinder.pNext);
        deserializeFromQueue(exts.cylinder);
        pInfoProto->pNext = &(exts.cylinder);
        pInfoProto = &getInfoProto(exts.cylinder);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT:
      {
        assert(!exts.distant.pNext);
        deserializeFromQueue(exts.distant);
        pInfoProto->pNext = &(exts.distant);
        pInfoProto = &getInfoProto(exts.distant);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT:
      {
        assert(!exts.dome.pNext);
        deserializeFromQueue(exts.dome);
        pInfoProto->pNext = &(exts.dome);
        pInfoProto = &getInfoProto(exts.dome);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_USD_EXT:
      {
        assert(!exts.usd.pNext);
        deserializeFromQueue(exts.usd);
        pInfoProto->pNext = &(exts.usd);
        pInfoProto = &getInfoProto(exts.usd);
        break;
      }
      default:
      {
        Logger::warn(std::string("[") + command + "] Unknown sType. Skipping.");
        break;
      }
    }
    bLightExtExists = remixapi::pullBool();
  }
}

// ---- v-next calls (docs/api-vnext-design.md, section 6.6) ----

// A 64-bit value crosses as two words, the low one first.
uint64_t pullU64() {
  const uint64_t lo = DeviceBridge::get_data();
  const uint64_t hi = DeviceBridge::get_data();
  return lo | (hi << 32);
}

// Maps a material handle of the bridge client to the runtime's.
// Returns 0 for 0, and for a handle the server does not know, which is logged.
uint64_t mapMaterial(uint64_t clientHandle, const char* command) {
  const uint32_t uid = static_cast<uint32_t>(clientHandle);
  if (uid == 0) {
    return 0;
  }
  const auto found = MaterialHandle::s_handleMap.find(uid);
  if (found == MaterialHandle::s_handleMap.end()) {
    Logger::err(format_string("[%s] Unknown material handle %u.", command, uid));
    return 0;
  }
  return reinterpret_cast<uint64_t>(found->second);
}

// Maps a mesh handle of the bridge client to the runtime's.
// Returns null for a handle the server does not know, which is logged.
remixapi_MeshHandle mapMesh(remixapi_MeshHandle clientHandle, const char* command) {
  const uint32_t uid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(clientHandle));
  const auto found = MeshHandle::s_handleMap.find(uid);
  if (uid == 0 || found == MeshHandle::s_handleMap.end()) {
    Logger::err(format_string("[%s] Unknown mesh handle %u.", command, uid));
    return nullptr;
  }
  return found->second;
}

// The host buffers of CreateHostBuffer: the memory the runtime handed the server, which BufferWritten fills.
struct ServerHostBuffer {
  uint8_t* mapped = nullptr;
  uint32_t size = 0;
};
std::unordered_map<uint64_t, ServerHostBuffer> gHostBuffers;

// The chained structs of one v-next call, one mesh or one instance, kept here until the call returns.
struct VNextChain {
  serialize::InstanceInfoObjectPicking objectPicking;
  serialize::InstanceInfoBlend blend;
  serialize::InstanceInfoTransforms boneXforms;
  serialize::InstanceInfoParticleSystem particleSystem;
  serialize::InstanceInfoGpuInstancing gpuInstancing;
  remixapi_MeshInfoRefreshGeometryEXT refreshGeometry {};
  remixapi_InstanceInfoBonePaletteEXT palette {};
  remixapi_InstanceInfoMaterialOverrideEXT materialOverride {};
  remixapi_AssetKeyEXT assetKey {};
  std::vector<uint64_t> aliases;
  std::string assetName;
  // Flat structs rebuilt with this process's header, 8-byte aligned.
  std::vector<std::vector<uint64_t>> flats;
  // The structs linked so far. A second struct of a kind the chain holds once is read but not linked.
  std::vector<const void*> linked;
};

// Rebuilds a flat struct from its body (remixapi_discovery::FlatHeader) and returns it.
void* rebuildFlatStruct(remixapi_StructType sType, const void* pBody, uint32_t bodySize, VNextChain& chain) {
  constexpr size_t kBodyOffset = offsetof(remixapi_discovery::FlatHeader, bodySize);
  chain.flats.emplace_back((kBodyOffset + bodySize + sizeof(uint64_t) - 1) / sizeof(uint64_t), 0);
  uint8_t* const pBytes = reinterpret_cast<uint8_t*>(chain.flats.back().data());
  auto* const pHeader = reinterpret_cast<remixapi_discovery::FlatHeader*>(pBytes);
  pHeader->sType = sType;
  pHeader->pNext = nullptr;
  memcpy(pBytes + kBodyOffset, pBody, bodySize);
  return pBytes;
}

// Reads the extensions the client sends after a v-next struct, a mesh or an instance (each after a true Bool, then a false
// Bool) and chains them from pRoot. The structs live in chain.
void pullVNextChain(const char* command, AnyInfoPrototype* pRoot, VNextChain& chain) {
  AnyInfoPrototype* pTail = pRoot;
  bool bExtExists = remixapi::pullBool();
  while (bExtExists) {
    const auto extSType = remixapi::pullSType();
    void* pStruct = nullptr;
    switch (extSType) {
      case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_OBJECT_PICKING_EXT:
        deserializeFromQueue(chain.objectPicking);
        pStruct = &chain.objectPicking;
        break;
      case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT:
        deserializeFromQueue(chain.blend);
        pStruct = &chain.blend;
        break;
      case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT:
        deserializeFromQueue(chain.boneXforms);
        pStruct = &chain.boneXforms;
        break;
      case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT:
        deserializeFromQueue(chain.particleSystem);
        pStruct = &chain.particleSystem;
        break;
      case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT:
        deserializeFromQueue(chain.gpuInstancing);
        pStruct = &chain.gpuInstancing;
        break;
      case REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT:
        chain.refreshGeometry.sType = extSType;
        pStruct = &chain.refreshGeometry;
        break;
      case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT:
      {
        // The fields as words, then the bones' bytes, which stay valid until the command's data is read.
        chain.palette = {};
        chain.palette.sType = extSType;
        chain.palette.boneCount = DeviceBridge::get_data();
        chain.palette.stride = DeviceBridge::get_data();
        chain.palette.layout = DeviceBridge::get_data();
        chain.palette.firstBone = DeviceBridge::get_data();
        void* pBones = nullptr;
        const uint32_t bonesSize = DeviceBridge::get_data(&pBones);
        chain.palette.data = bonesSize != 0 ? pBones : nullptr;
        pStruct = &chain.palette;
        break;
      }
      case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT:
      {
        const uint32_t clientMaterial = DeviceBridge::get_data();
        chain.materialOverride = {};
        chain.materialOverride.sType = extSType;
        chain.materialOverride.material = reinterpret_cast<remixapi_MaterialHandle>(mapMaterial(clientMaterial, command));
        pStruct = &chain.materialOverride;
        break;
      }
      case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
      {
        // The key, the aliases and the asset name. An empty name item means that the key has no name.
        const uint64_t key = pullU64();
        const uint32_t aliasCount = DeviceBridge::get_data();
        void* pAliases = nullptr;
        const uint32_t aliasesSize = DeviceBridge::get_data(&pAliases);
        chain.aliases.clear();
        if (aliasCount != 0 && pAliases != nullptr && aliasesSize == aliasCount * sizeof(uint64_t)) {
          chain.aliases.resize(aliasCount);
          memcpy(chain.aliases.data(), pAliases, aliasesSize);
        }
        void* pName = nullptr;
        const uint32_t nameSize = DeviceBridge::get_data(&pName);
        const bool hasName = nameSize != 0 && pName != nullptr;
        chain.assetName = hasName ? std::string(static_cast<const char*>(pName), strnlen(static_cast<const char*>(pName), nameSize)) : std::string();
        chain.assetKey = {};
        chain.assetKey.sType = extSType;
        chain.assetKey.key = key;
        chain.assetKey.aliases_values = chain.aliases.empty() ? nullptr : chain.aliases.data();
        chain.assetKey.aliases_count = static_cast<uint32_t>(chain.aliases.size());
        chain.assetKey.assetName = hasName ? chain.assetName.c_str() : nullptr;
        pStruct = &chain.assetKey;
        break;
      }
      default:
      {
        if (remixapi_discovery::isFlatStruct(extSType)) {
          void* pBody = nullptr;
          const uint32_t bodySize = DeviceBridge::get_data(&pBody);
          if (pBody != nullptr && bodySize >= 2 * sizeof(uint32_t) && bodySize <= remixapi_discovery::kMaxFlatBodySize) {
            pStruct = rebuildFlatStruct(extSType, pBody, bodySize, chain);
          }
        } else {
          // The client sends only the structs above, so this is a client of another build. The data after it is lost.
          Logger::err(format_string("[%s] Unknown sType 0x%x from the client.", command, static_cast<uint32_t>(extSType)));
        }
        break;
      }
    }
    if (pStruct != nullptr && std::find(chain.linked.begin(), chain.linked.end(), pStruct) == chain.linked.end()) {
      chain.linked.push_back(pStruct);
      pTail->pNext = pStruct;
      pTail = static_cast<AnyInfoPrototype*>(pStruct);
      pTail->pNext = nullptr;
    }
    bExtExists = remixapi::pullBool();
  }
}

// An instance description and its extensions, kept here until the call returns.
struct PulledInstance {
  serialize::InstanceInfo info;
  VNextChain chain;
  bool meshValid = false;
};

// Reads an instance description as the client's sendInstanceInfo sends it, and maps its mesh to the runtime's.
void pullInstanceInfo(const char* command, PulledInstance& instance) {
  const auto instSType = remixapi::pullSType();
  assert(instSType == REMIXAPI_STRUCT_TYPE_INSTANCE_INFO);
  (void) instSType;
  deserializeFromQueue(instance.info);

  MeshHandle meshHandle(instance.info.mesh);
  instance.meshValid = meshHandle.isValid();
  if (instance.meshValid) {
    instance.info.mesh = meshHandle;
  } else {
    Logger::err(std::string("[") + command + "] Invalid mesh handle!");
  }

  instance.info.pNext = nullptr;
  pullVNextChain(command, &getInfoProto(instance.info), instance.chain);
}

// Maps the client's retained-instance handles to the runtime's. A handle whose create failed is not in it.
std::unordered_map<uint64_t, uint64_t> gRetainedHandles;

// Returns the runtime's retained-instance handle, or 0 for a handle the server does not know.
uint64_t mapRetained(uint64_t clientHandle) {
  const auto found = gRetainedHandles.find(clientHandle);
  return found != gRetainedHandles.end() ? found->second : 0;
}

// Maps the client's host-setting handles to the runtime's.
std::unordered_map<uint32_t, remixapi_HostSettingHandle> gHostSettingHandles;

// Set by the first poll. The generation is published from then on.
bool gHostSettingsPolled = false;

// Publishes the runtime's host-settings generation in the block that the client reads without a round trip
// (util_queryresults.h).
void publishHostSettingsGeneration() {
  auto* const pBlock = bridge_util::QueryResults::block();
  if (!gHostSettingsPolled || pBlock == nullptr) {
    return;
  }
  if (const auto fn = remixapi::runtimeExport<PFN_remixapi_GetHostSettingsGeneration>("remixapi_GetHostSettingsGeneration")) {
    pBlock->hostSettingsGeneration.store(static_cast<uint32_t>(fn()), std::memory_order_relaxed);
    pBlock->hostSettingsPublished.store(1, std::memory_order_release);
  }
}

// The chained structs of one material, kept here until the call returns.
struct MaterialExtensions {
  struct Structs {
    serialize::MaterialInfoOpaque opaque;
    serialize::MaterialInfoOpaqueSubsurface opaqueSubsurface;
    serialize::MaterialInfoTranslucent translucent;
    serialize::MaterialInfoPortal portal;
    serialize::MaterialInfoOpaqueSkyLitParticle skyLitParticle;
    serialize::MaterialInfoOpaqueAlbedoTint albedoTint;
  } structs;
  // Flat structs (remixapi_MaterialInfoMappingEXT among them), rebuilt with this process's header.
  VNextChain flats;

  MaterialExtensions() {
    memset(&structs, 0, sizeof(structs));
  }
};

// Reads the material description that the client's sendMaterialInfo() sends. The chained structs live in exts.
void pullMaterialInfo(const char* command, serialize::MaterialInfo& matInfo, MaterialExtensions& exts) {
  const auto matInfoSType = remixapi::pullSType();
  assert(matInfoSType == REMIXAPI_STRUCT_TYPE_MATERIAL_INFO);
  (void) matInfoSType;
  deserializeFromQueue(matInfo);
  
  matInfo.pNext = nullptr;

  bool bMatExtExists = remixapi::pullBool();
  auto* pInfoProto = &getInfoProto(matInfo);
  while(bMatExtExists) {
    const auto extSType = remixapi::pullSType();
    switch (extSType) {
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT:
      {
        assert(!exts.structs.opaque.pNext);
        deserializeFromQueue(exts.structs.opaque);
        pInfoProto->pNext = &(exts.structs.opaque);
        pInfoProto = &getInfoProto(exts.structs.opaque);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SUBSURFACE_EXT:
      {
        assert(!exts.structs.opaqueSubsurface.pNext);
        deserializeFromQueue(exts.structs.opaqueSubsurface);
        pInfoProto->pNext = &(exts.structs.opaqueSubsurface);
        pInfoProto = &getInfoProto(exts.structs.opaqueSubsurface);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT:
      {
        assert(!exts.structs.translucent.pNext);
        deserializeFromQueue(exts.structs.translucent);
        pInfoProto->pNext = &(exts.structs.translucent);
        pInfoProto = &getInfoProto(exts.structs.translucent);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT:
      {
        assert(!exts.structs.portal.pNext);
        deserializeFromQueue(exts.structs.portal);
        pInfoProto->pNext = &(exts.structs.portal);
        pInfoProto = &getInfoProto(exts.structs.portal);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT:
      {
        assert(!exts.structs.skyLitParticle.pNext);
        deserializeFromQueue(exts.structs.skyLitParticle);
        pInfoProto->pNext = &(exts.structs.skyLitParticle);
        pInfoProto = &getInfoProto(exts.structs.skyLitParticle);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT:
      {
        assert(!exts.structs.albedoTint.pNext);
        deserializeFromQueue(exts.structs.albedoTint);
        pInfoProto->pNext = &(exts.structs.albedoTint);
        pInfoProto = &getInfoProto(exts.structs.albedoTint);
        break;
      }
      default:
      {
        if (remixapi_discovery::isFlatStruct(extSType)) {
          void* pBody = nullptr;
          const uint32_t bodySize = DeviceBridge::get_data(&pBody);
          if (pBody != nullptr && bodySize >= 2 * sizeof(uint32_t) && bodySize <= remixapi_discovery::kMaxFlatBodySize) {
            void* const pFlat = rebuildFlatStruct(extSType, pBody, bodySize, exts.flats);
            pInfoProto->pNext = pFlat;
            pInfoProto = static_cast<AnyInfoPrototype*>(pFlat);
            pInfoProto->pNext = nullptr;
          }
          break;
        }
        Logger::warn(std::string("[") + command + "] Unknown sType. Skipping.");
        break;
      }
    }
    bMatExtExists = remixapi::pullBool();
  }
}

// Reads a string that the client sent with its terminator. An empty item reads as an empty string.
std::string pullString() {
  void* pChars = nullptr;
  const uint32_t size = DeviceBridge::get_data(&pChars);
  if (pChars == nullptr || size == 0) {
    return std::string();
  }
  const char* const pStr = static_cast<const char*>(pChars);
  return std::string(pStr, strnlen(pStr, size));
}
}

static inline void safeDestroy(IUnknown* obj, uint32_t x86handle) {
  // Note: in DXVK the refcounts of non-standalone objects may go negative!
  // We need to handle such objects appropriately, even though this is not
  // the case in regular system D3D9.

#if defined(_DEBUG) && defined(VERBOSE)
  if (obj) {
    const LONG cnt = static_cast<LONG>(obj->Release());
    if (cnt > 0) {
      Logger::trace(format_string("Object [%p/%lx] refcount at destroy is %d > 1.",
                                  obj, x86handle, cnt + 1));
    }
  }
#endif

  while (obj && static_cast<LONG>(obj->Release()) > 0);
}

D3DPRESENT_PARAMETERS getPresParamFromRaw(const uint32_t* rawPresentationParameters) {
  D3DPRESENT_PARAMETERS presParam;
  // Set up presentation parameters. We can't just directly cast the structure because the hDeviceWindow
  // handle is 4 bytes in the data coming in but 8 bytes in the x64 version of the struct.
  presParam.BackBufferWidth = *reinterpret_cast<const UINT*>(rawPresentationParameters);
  presParam.BackBufferHeight = *reinterpret_cast<const UINT*>(rawPresentationParameters + 1);
  presParam.BackBufferFormat = *reinterpret_cast<const D3DFORMAT*>(rawPresentationParameters + 2);
  presParam.BackBufferCount = *reinterpret_cast<const UINT*>(rawPresentationParameters + 3);

  presParam.MultiSampleType = *reinterpret_cast<const D3DMULTISAMPLE_TYPE*>(rawPresentationParameters + 4);
  presParam.MultiSampleQuality = *reinterpret_cast<const DWORD*>(rawPresentationParameters + 5);

  presParam.SwapEffect = *reinterpret_cast<const D3DSWAPEFFECT*>(rawPresentationParameters + 6);
  presParam.hDeviceWindow = TRUNCATE_HANDLE(HWND, rawPresentationParameters[7]);
  presParam.Windowed = *reinterpret_cast<const BOOL*>(rawPresentationParameters + 8);
  presParam.EnableAutoDepthStencil = *reinterpret_cast<const BOOL*>(rawPresentationParameters + 9);
  presParam.AutoDepthStencilFormat = *reinterpret_cast<const D3DFORMAT*>(rawPresentationParameters + 10);
  presParam.Flags = *reinterpret_cast<const DWORD*>(rawPresentationParameters + 11);

  presParam.FullScreen_RefreshRateInHz = *reinterpret_cast<const UINT*>(rawPresentationParameters + 12);
  presParam.PresentationInterval = (UINT) * reinterpret_cast<const UINT*>(rawPresentationParameters + 13);

  return presParam;
}

// Reads the rows of an UnlockBox from the data queue and copies them into the locked box when pLockedBox is set.
// The rows of all slices follow in order, in blobs of whole rows.
static void readVolumeRows(const D3DLOCKED_BOX* pLockedBox, const uint32_t uid) {
  PULL_U(rowSize);
  PULL_U(numRows);
  PULL_U(depth);
  const uint64_t totalRows = uint64_t(numRows) * depth;
  uint64_t row = 0;
  while (row < totalRows) {
    void* pChunk = nullptr;
    const size_t chunkSize = DeviceBridge::get_data_view(&pChunk);
    const uint64_t chunkRows = rowSize != 0 ? chunkSize / rowSize : 0;
    if (pChunk == nullptr || chunkRows == 0 || chunkRows > totalRows - row || chunkSize % rowSize != 0) {
      // The data offset check after this command stops the bridge.
      Logger::err(format_string("[Bridge] UnlockBox uid=%u: a blob of %zu bytes does not hold whole rows of %u bytes "
                                "for the %llu of %llu rows still expected.",
                                uid, chunkSize, rowSize, totalRows - row, totalRows));
      return;
    }
    if (pLockedBox != nullptr) {
      for (uint64_t r = 0; r < chunkRows; ++r) {
        const uint64_t rowIndex = row + r;
        uint8_t* const pDst = (uint8_t*) pLockedBox->pBits + (rowIndex / numRows) * pLockedBox->SlicePitch +
                              (rowIndex % numRows) * pLockedBox->RowPitch;
        memcpy(pDst, (const uint8_t*) pChunk + r * rowSize, rowSize);
      }
    }
    row += chunkRows;
  }
}

HRESULT ReturnSurfaceDataToClient(IDirect3DSurface9* pReturnSurfaceData, HRESULT hresult, UINT currentUID) {
  // We send the HRESULT response back to the client even in case of failure
  ServerMessage c(Commands::Bridge_Response, currentUID);

  if (!SUCCEEDED(hresult)) {
    c.send_data(hresult);
    return hresult;
  }
  // Using surface desc to get width, height of the surface
  D3DSURFACE_DESC pDesc;
  hresult = pReturnSurfaceData->GetDesc(OUT & pDesc);
  if (!SUCCEEDED(hresult)) {
    c.send_data(hresult);
    return hresult;
  }

  uint32_t width = pDesc.Width;
  uint32_t height = pDesc.Height;
  D3DFORMAT format = pDesc.Format;

  // Obtaining raw buffer from the surface and we send this data to client
  D3DLOCKED_RECT lockedRect;
  hresult = pReturnSurfaceData->LockRect(OUT & lockedRect, NULL, IN D3DLOCK_READONLY);
  if (!SUCCEEDED(hresult)) {
    c.send_data(hresult);
    return hresult;
  }

  // Sending raw surface buffer details to client
  const uint32_t rowSize = bridge_util::calcRowSize(width, format);
  const uint32_t numRows = bridge_util::calcStride(height, format);
  c.send_data(hresult);
  c.send_data(width);
  c.send_data(height);
  c.send_data(format);
  // The rows follow in blobs of whole rows of at most one item each, so the response streams (util_bridgecommand.h).
  const uint32_t rowsPerBlob = (uint32_t) std::max<size_t>(1, DeviceBridge::maxItemBytes() / rowSize);
  for (uint32_t row = 0; row < numRows;) {
    const uint32_t blobRows = std::min(rowsPerBlob, numRows - row);
    uint8_t* const pBlob = c.begin_data_blob(size_t(blobRows) * rowSize);
    if (pBlob == nullptr) {
      break;
    }
    for (uint32_t r = 0; r < blobRows; ++r) {
      memcpy(pBlob + size_t(r) * rowSize, (const uint8_t*) lockedRect.pBits + size_t(row + r) * lockedRect.Pitch, rowSize);
    }
    c.end_data_blob();
    row += blobRows;
  }

  hresult = pReturnSurfaceData->UnlockRect();
  return hresult;
}

// Lists the first kMaxLeakedObjectsListed objects of each map; the count covers all of them.
static constexpr size_t kMaxLeakedObjectsListed = 16;

template<typename T>
static bool dumpLeakedObjects(const char* name, const T& map) {
  if (!map.empty()) {
    bridge_util::Logger::err(format_string("%zd objects discovered in %s map at "
                              "Direct3D module eviction:", map.size(), name));
    size_t listed = 0;
    for (auto& [handle, obj] : map) {
      if (listed++ == kMaxLeakedObjectsListed) {
        bridge_util::Logger::err(format_string("\t... and %zd more", map.size() - kMaxLeakedObjectsListed));
        break;
      }
      bridge_util::Logger::err(format_string("\t%x -> %p", handle, obj));
    }
    return true;
  }
  return false;
}

static bool dumpLeakedObjects() {
  bool anyLeaked = false;

  anyLeaked |= dumpLeakedObjects("Resource", gpD3DResources);
  anyLeaked |= dumpLeakedObjects("Vertex Declaration", gpD3DVertexDeclarations);
  anyLeaked |= dumpLeakedObjects("State Block", gpD3DStateBlocks);
  anyLeaked |= dumpLeakedObjects("Vertex Shader", gpD3DVertexShaders);
  anyLeaked |= dumpLeakedObjects("Pixel Shader", gpD3DPixelShaders);
  anyLeaked |= dumpLeakedObjects("Swapchain", gpD3DSwapChains);
  anyLeaked |= dumpLeakedObjects("Volume", gpD3DVolumes);

  anyLeaked |= dumpLeakedObjects("Device", gpD3DDevices);

  return anyLeaked;
}

void ProcessDeviceCommandQueue() {
  // Loop until the client sends terminate instruction
  bool done = false;
  while (!done && DeviceBridge::waitForCommand() == Result::Success) {
    ZoneScopedN("Process Command");
#ifdef LOG_SERVER_COMMAND_TIME
    // Take a snapshot of the current tick count for profiling purposes
    const auto start = GetTickCount64();
#endif

    const Header rpcHeader = DeviceBridge::pop_front();
    DeviceBridge::beginReadCommand(rpcHeader, false);
    // [PerfBridge]: processing time (decode + the runtime call) and the data-ring words consumed.
    const int64_t perfStart = bridge_util::perf::enabled() ? bridge_util::perf::now() : 0;
    const size_t perfDataStart = DeviceBridge::get_data_pos();

#ifdef _DEBUG
    // If data batching is enabled and the data offset on the comamnd is different from
    // our current offset we know there must be data to read, so we start a data batch
    // read operation on the data queue buffer.
    if (!CHECK_DATA_OFFSET) {
      const auto result = DeviceBridge::begin_read_data();
      assert(RESULT_SUCCESS(result));
    }
#endif

    {
      ZoneScoped;
      if (ZoneIsActive) {
        const std::string commandStr = toString(rpcHeader.command);
        ZoneName(commandStr.c_str(), commandStr.size());
      }
      PULL_U(currentUID);
#if defined(_DEBUG) || defined(DEBUGOPT)
      if (GlobalOptions::getLogServerCommands()) {
        Logger::info("Device Processing: " + toString(rpcHeader.command) + " UID: " + std::to_string(currentUID));
      }
#endif
      // The per-command handlers, as a lambda so a Bridge_StatePacket can run them once per record (with the
      // record's command and the packet's device handle and UID). The handlers read their arguments from the data
      // ring, where a record carries them exactly as the stand-alone command would.
      const auto dispatch = [&](const Header& rpcHeader, const uint32_t currentUID) {
      // The mother of all switch statements - every call in the D3D9 interface is mapped here...
      switch (rpcHeader.command) {
      case IDirect3D9Ex_CreateDeviceEx:
      {
        GET_HND(pHandle);
        PULL_U(Adapter);
        PULL(D3DDEVTYPE, DeviceType);
        PULL(uint32_t, hFocusWindow);
        PULL_D(BehaviorFlags);
        D3DDISPLAYMODEEX* pFullscreenDisplayMode = nullptr;
        PULL_DATA(sizeof(D3DDISPLAYMODEEX), pFullscreenDisplayMode);

        uint32_t* rawPresentationParameters = nullptr;
        DeviceBridge::get_data((void**) &rawPresentationParameters);
        D3DPRESENT_PARAMETERS PresentationParameters = getPresParamFromRaw(rawPresentationParameters);

        IDirect3DDevice9Ex* pD3DDevice = nullptr;
        const auto hresult = ((IDirect3D9Ex*) gpD3D)->CreateDeviceEx(IN Adapter, IN DeviceType, IN TRUNCATE_HANDLE(HWND, hFocusWindow), IN BehaviorFlags, IN OUT & PresentationParameters, IN pFullscreenDisplayMode, OUT & pD3DDevice);
        if (!SUCCEEDED(hresult)) {
          std::stringstream ss;
          ss << format_string("CreateDeviceEx() call failed with error code 0x%x", hresult) << std::endl;
          Logger::err(ss.str());
        } else {
          Logger::info("Server side D3D9 DeviceEx created successfully!");
          gpD3DDevices[pHandle] = pD3DDevice;
          forgetDeviceLookup();
          if(GlobalOptions::getExposeRemixApi()) {
            remixapi::g_device = pD3DDevice;
            remixapi::g_remix.dxvk_RegisterD3D9Device(remixapi::g_device);
          }
        }

        // Send response back to the client
        Logger::debug("Sending CreateDevice ack response back to client.");
        {
          ServerMessage c(Commands::Bridge_Response, currentUID);
          c.send_data(hresult);
        }
        break;
      }
      case IDirect3D9Ex_CreateDevice:
      {
        GET_HND(pHandle);
        PULL_U(Adapter);
        PULL(D3DDEVTYPE, DeviceType);
        PULL(uint32_t, hFocusWindow);
        PULL_D(BehaviorFlags);

        uint32_t* rawPresentationParameters = nullptr;
        DeviceBridge::get_data((void**) &rawPresentationParameters);
        D3DPRESENT_PARAMETERS PresentationParameters = getPresParamFromRaw(rawPresentationParameters);

        IDirect3DDevice9* pD3DDevice = nullptr;
        const auto hresult = gpD3D->CreateDevice(IN Adapter, IN DeviceType, IN TRUNCATE_HANDLE(HWND, hFocusWindow), IN BehaviorFlags, IN OUT & PresentationParameters, OUT & pD3DDevice);
        if (!SUCCEEDED(hresult)) {
          std::stringstream ss;
          ss << format_string("CreateDevice() call failed with error code 0x%x", hresult) << std::endl;
          Logger::err(ss.str());
        } else {
          Logger::info("Server side D3D9 Device created successfully!");
          gpD3DDevices[pHandle] = (IDirect3DDevice9Ex*) pD3DDevice;
          forgetDeviceLookup();
          if(GlobalOptions::getExposeRemixApi()) {
            remixapi::g_device = (IDirect3DDevice9Ex*) pD3DDevice;
            remixapi::g_remix.dxvk_RegisterD3D9Device(remixapi::g_device);
          }
        }

        // Send response back to the client
        Logger::debug("Sending CreateDevice ack response back to client.");
        {
          ServerMessage c(Commands::Bridge_Response, currentUID);
          c.send_data(hresult);
        }
        break;
      }
      case IDirect3DDevice9Ex_GetDisplayModeEx:
        break;
      case IDirect3DDevice9Ex_CreateRenderTargetEx:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Width);
        PULL_U(Height);
        PULL(D3DFORMAT, Format);
        PULL(D3DMULTISAMPLE_TYPE, MultiSample);
        PULL_D(MultisampleQuality);
        PULL(BOOL, Lockable);
        PULL(DWORD, Usage);
        PULL_HND(pHandle);
        LPDIRECT3DSURFACE9 pSurface;
        const auto hresult = ((IDirect3DDevice9Ex*) pD3DDevice)->CreateRenderTargetEx(IN Width, IN Height, IN Format, IN MultiSample, IN MultisampleQuality, IN Lockable, OUT & pSurface, IN nullptr, IN Usage);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pSurface;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateOffscreenPlainSurfaceEx:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Width);
        PULL_U(Height);
        PULL(D3DFORMAT, Format);
        PULL(D3DPOOL, Pool);
        PULL(DWORD, Usage);
        PULL_HND(pHandle);
        LPDIRECT3DSURFACE9 pSurface;
        const auto hresult = ((IDirect3DDevice9Ex*) pD3DDevice)->CreateOffscreenPlainSurfaceEx(IN Width, IN Height, IN Format, IN Pool, OUT & pSurface, IN nullptr, IN Usage);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pSurface;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateDepthStencilSurfaceEx:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Width);
        PULL_U(Height);
        PULL(D3DFORMAT, Format);
        PULL(D3DMULTISAMPLE_TYPE, MultiSample);
        PULL_D(MultisampleQuality);
        PULL(BOOL, Discard);
        PULL(DWORD, Usage);
        PULL_HND(pHandle);
        LPDIRECT3DSURFACE9 pSurface;
        const auto hresult = ((IDirect3DDevice9Ex*) pD3DDevice)->CreateDepthStencilSurfaceEx(IN Width, IN Height, IN Format, IN MultiSample, IN MultisampleQuality, IN Discard, OUT & pSurface, IN nullptr, IN Usage);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pSurface;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }

      /*
       * IDirect3DDevice9 interface
       */
      case IDirect3DDevice9Ex_LinkSwapchain:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pClientSwapchain);
        IDirect3DSwapChain9* pSwapChain = nullptr;
        const auto hresult = pD3DDevice->GetSwapChain(0, &pSwapChain);
        if (SUCCEEDED(hresult)) {
          gpD3DSwapChains[pClientSwapchain] = pSwapChain;
        }
        break;
      }
      case IDirect3DDevice9Ex_LinkBackBuffer:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(uint32_t, index);
        PULL_HND(pSurfaceHandle);
        IDirect3DSurface9* pBackbuffer = nullptr;
        const auto hresult = pD3DDevice->GetBackBuffer(0, index, D3DBACKBUFFER_TYPE_MONO, &pBackbuffer);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pSurfaceHandle] = pBackbuffer;
        }
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DDevice9Ex_LinkAutoDepthStencil:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pSurfaceHandle);
        IDirect3DSurface9* pDepthStencil = nullptr;
        const auto hresult = pD3DDevice->GetDepthStencilSurface(&pDepthStencil);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pSurfaceHandle] = pDepthStencil;
        }
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DDevice9Ex_QueryInterface:
        break;
      case IDirect3DDevice9Ex_AddRef:
        break;
      case IDirect3DDevice9Ex_Destroy:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        safeDestroy(pD3DDevice, pD3DDeviceHandle);
        gpD3DDevices.erase(pD3DDeviceHandle);
        forgetDeviceLookup();
        // The client waits for this before it lets the game destroy the device's window.
        ServerMessage { Commands::Bridge_Ack, currentUID };
        break;
      }
      case IDirect3DDevice9Ex_TestCooperativeLevel:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        const auto hresult = pD3DDevice->TestCooperativeLevel();
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DDevice9Ex_GetAvailableTextureMem:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        const auto mem = pD3DDevice->GetAvailableTextureMem();
        {
          ServerMessage c(Commands::Bridge_Response, currentUID);
          c.send_data(mem);
        }
        break;
      }
      case IDirect3DDevice9Ex_EvictManagedResources:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        auto const hresult = pD3DDevice->EvictManagedResources();
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetDirect3D:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        IDirect3D9* pD3D = nullptr;
        const auto hresult = pD3DDevice->GetDirect3D(OUT & pD3D);
        assert(SUCCEEDED(hresult));
        assert(gpD3D == pD3D); // The two pointers should be identical
        break;
      }
      case IDirect3DDevice9Ex_GetDeviceCaps:
      {

        GET_RES(pD3DDevice, gpD3DDevices);
        D3DCAPS9 pCaps;
        const auto hresult = pD3DDevice->GetDeviceCaps(OUT & pCaps);
        BRIDGE_ASSERT_LOG(SUCCEEDED(hresult), "Issue retrieving D3D9 device specific information");
        {
          ServerMessage c(Commands::Bridge_Response, currentUID);
          c.send_data(hresult);
          if (SUCCEEDED(hresult)) {
            c.send_data(sizeof(D3DCAPS9), &pCaps);
          }
        }
        break;
      }
      case IDirect3DDevice9Ex_GetDisplayMode:
        break;
      case IDirect3DDevice9Ex_GetCreationParameters:
        break;
      case IDirect3DDevice9Ex_SetCursorProperties:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(UINT, XHotSpot);
        PULL(UINT, YHotSpot);
        PULL_U(pHandle);
        IDirect3DSurface9* pCursorBitmap = nullptr;
        if (pHandle != NULL) {
          pCursorBitmap = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        }
        const auto hresult = pD3DDevice->SetCursorProperties(XHotSpot, YHotSpot, pCursorBitmap);
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_SetCursorPosition:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(int, X);
        PULL(int, Y);
        PULL(DWORD, Flags);
        pD3DDevice->SetCursorPosition(X, Y, Flags);
        break;
      }
      case IDirect3DDevice9Ex_ShowCursor:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(BOOL, bShow);
        // The client tracks the previous visibility itself and waits only with sendAllServerResponses.
        const BOOL prevShow = pD3DDevice->ShowCursor(bShow);
        SEND_OPTIONAL_SERVER_RESPONSE(prevShow, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateAdditionalSwapChain:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pHandle);
        uint32_t* rawPresentationParameters = nullptr;
        DeviceBridge::get_data((void**) &rawPresentationParameters);
        D3DPRESENT_PARAMETERS PresentationParameters = getPresParamFromRaw(rawPresentationParameters);
        IDirect3DSwapChain9* pSwapChain = nullptr;
        const auto hresult = pD3DDevice->CreateAdditionalSwapChain(&PresentationParameters, &pSwapChain);
        if (SUCCEEDED(hresult)) {
          gpD3DSwapChains[pHandle] = pSwapChain;
        } else {
          // The client wrapper's LinkSwapchain mapped this handle to the implicit swapchain.
          // Drop that link so destroying the client wrapper cannot destroy the implicit swapchain.
          IDirect3DSwapChain9* const pLinkedSwapChain = findOrNull(gpD3DSwapChains, pHandle);
          if (pLinkedSwapChain != nullptr) {
            pLinkedSwapChain->Release();
            gpD3DSwapChains.erase(pHandle);
          }
        }
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetSwapChain:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(iSwapChain);
        IDirect3DSwapChain9* pSwapChain = nullptr;
        const auto hresult = pD3DDevice->GetSwapChain(iSwapChain, &pSwapChain);
        assert(SUCCEEDED(hresult));
        assert(pSwapChain != nullptr);
        break;
      }
      case IDirect3DDevice9Ex_GetNumberOfSwapChains:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(orig_cnt);
        const auto cnt = pD3DDevice->GetNumberOfSwapChains();
        assert(orig_cnt == cnt);
        break;
      }
      case IDirect3DDevice9Ex_Reset:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        uint32_t* rawPresentationParameters = nullptr;
        DeviceBridge::get_data((void**) &rawPresentationParameters);
        D3DPRESENT_PARAMETERS PresentationParameters = getPresParamFromRaw(rawPresentationParameters);
        if (!PresentationParameters.Windowed && !bDxvkModuleLoaded) {
          bridge_util::Logger::err("Fullscreen is not yet supported for non-DXVK uses of the bridge. This is not recoverable. Exiting.");
          done = true;
        }

        //Release implicit swapchain
        IDirect3DSwapChain9* pSwapChain = nullptr;
        pD3DDevice->GetSwapChain(0, &pSwapChain);
        pSwapChain->Release();

        const auto hresult = pD3DDevice->Reset(&PresentationParameters);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_ResetEx:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        uint32_t* rawPresentationParameters = nullptr;
        DeviceBridge::get_data((void**) &rawPresentationParameters);

        D3DDISPLAYMODEEX* pFullscreenDisplayMode = nullptr;
        PULL_DATA(sizeof(D3DDISPLAYMODEEX), pFullscreenDisplayMode);

        D3DPRESENT_PARAMETERS PresentationParameters = getPresParamFromRaw(rawPresentationParameters);
        if (!PresentationParameters.Windowed && !bDxvkModuleLoaded) {
          bridge_util::Logger::err("Fullscreen is not yet supported for non-DXVK uses of the bridge. This is not recoverable. Exiting.");
          done = true;
        }

        //Release implicit swapchain
        IDirect3DSwapChain9* pSwapChain = nullptr;
        pD3DDevice->GetSwapChain(0, &pSwapChain);
        pSwapChain->Release();

        const auto hresult = ((IDirect3DDevice9Ex*) pD3DDevice)->ResetEx(&PresentationParameters, pFullscreenDisplayMode);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_Present:
      {
        FrameMark;
#ifdef ENABLE_PRESENT_SEMAPHORE_TRACE
        Logger::trace("Server side Present call received, releasing semaphore...");
#endif

        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_OBJ(RECT, pSourceRect);
        PULL_OBJ(RECT, pDestRect);
        PULL(uint32_t, hDestWindowOverride);
        PULL_OBJ(RGNDATA, pDirtyRegion);

        HWND hwnd = TRUNCATE_HANDLE(HWND, hDestWindowOverride);

        const auto hresult = pD3DDevice->Present(pSourceRect, pDestRect, hwnd, pDirtyRegion);
        if (!SUCCEEDED(hresult)) {
          std::stringstream ss;
          ss << "Present() failed! Check all logs for reported errors.";
          Logger::err(ss.str());
        }

        // If we're syncing with the client on Present() then trigger the semaphore now
        if (GlobalOptions::getPresentSemaphoreEnabled()) {
          gpPresent->release();
#ifdef ENABLE_PRESENT_SEMAPHORE_TRACE
          Logger::trace("Present semaphore released successfully.");
#endif
        }
        publishHostSettingsGeneration();
        DeviceBridge::perfOnFrame();
        break;
      }
      case IDirect3DDevice9Ex_GetBackBuffer:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(uint32_t, iSwapChain);
        PULL(uint32_t, iBackBuffer);
        PULL_HND(pSurfaceHandle);
        IDirect3DSurface9* pBackbuffer = nullptr;
        const auto hresult = pD3DDevice->GetBackBuffer(iSwapChain, iBackBuffer, D3DBACKBUFFER_TYPE_MONO, &pBackbuffer);
        assert(SUCCEEDED(hresult));
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pSurfaceHandle] = pBackbuffer;
        }
        break;
      }
      case IDirect3DDevice9Ex_GetRasterStatus:
        break;
      case IDirect3DDevice9Ex_SetDialogBoxMode:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(BOOL, bEnableDialogs);
        const auto hresult = pD3DDevice->SetDialogBoxMode(bEnableDialogs);
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DDevice9Ex_SetGammaRamp:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(iSwapChain);
        PULL_D(Flags);
        PULL_OBJ(D3DGAMMARAMP, pRamp);
        pD3DDevice->SetGammaRamp(iSwapChain, Flags, pRamp);
        break;
      }
      case IDirect3DDevice9Ex_GetGammaRamp:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(iSwapChain);
        D3DGAMMARAMP pRamp;
        pD3DDevice->GetGammaRamp(iSwapChain, &pRamp);
        break;
      }
      case IDirect3DDevice9Ex_CreateTexture:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Width);
        PULL_U(Height);
        PULL_U(Levels);
        PULL_D(Usage);
        PULL(D3DFORMAT, Format);
        PULL(D3DPOOL, Pool);
        PULL_HND(pHandle);
        LPDIRECT3DTEXTURE9 pTexture;
        const auto hresult = pD3DDevice->CreateTexture(IN Width, IN Height, IN Levels, IN Usage, IN Format, IN Pool, OUT & pTexture, IN nullptr);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pTexture;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateVolumeTexture:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Width);
        PULL_U(Height);
        PULL_U(Depth);
        PULL_U(Levels);
        PULL_D(Usage);
        PULL(D3DFORMAT, Format);
        PULL(D3DPOOL, Pool);
        PULL_HND(pHandle);
        LPDIRECT3DVOLUMETEXTURE9 pVolumeTexture;
        const auto hresult = pD3DDevice->CreateVolumeTexture(IN Width, IN Height, IN Depth, IN Levels, IN Usage, IN Format, IN Pool, OUT & pVolumeTexture, IN nullptr);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pVolumeTexture;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateCubeTexture:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(EdgeLength);
        PULL_U(Levels);
        PULL_D(Usage);
        PULL(D3DFORMAT, Format);
        PULL(D3DPOOL, Pool);
        PULL_HND(pHandle);
        LPDIRECT3DCUBETEXTURE9 pCubeTexture;
        const auto hresult = pD3DDevice->CreateCubeTexture(IN EdgeLength, IN Levels, IN Usage, IN Format, IN Pool, OUT & pCubeTexture, IN nullptr);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pCubeTexture;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateVertexBuffer:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Length);
        PULL_D(Usage);
        PULL_D(FVF);
        PULL(D3DPOOL, Pool);
        PULL_HND(pHandle);
        LPDIRECT3DVERTEXBUFFER9 pVertexBuffer;
        const auto hresult = pD3DDevice->CreateVertexBuffer(IN Length, IN Usage, IN FVF, IN Pool, OUT & pVertexBuffer, IN nullptr);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pVertexBuffer;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateIndexBuffer:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Length);
        PULL_D(Usage);
        PULL(D3DFORMAT, Format);
        PULL(D3DPOOL, Pool);
        PULL_HND(pHandle);
        LPDIRECT3DINDEXBUFFER9 pIndexBuffer;
        const auto hresult = pD3DDevice->CreateIndexBuffer(IN Length, IN Usage, IN Format, IN Pool, OUT & pIndexBuffer, IN nullptr);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pIndexBuffer;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateRenderTarget:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Width);
        PULL_U(Height);
        PULL(D3DFORMAT, Format);
        PULL(D3DMULTISAMPLE_TYPE, MultiSample);
        PULL_D(MultisampleQuality);
        PULL(BOOL, Lockable);
        PULL_HND(pHandle);
        LPDIRECT3DSURFACE9 pSurface;
        const auto hresult = pD3DDevice->CreateRenderTarget(IN Width, IN Height, IN Format, IN MultiSample, IN MultisampleQuality, IN Lockable, OUT & pSurface, IN nullptr);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pSurface;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateDepthStencilSurface:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Width);
        PULL_U(Height);
        PULL(D3DFORMAT, Format);
        PULL(D3DMULTISAMPLE_TYPE, MultiSample);
        PULL_D(MultisampleQuality);
        PULL(BOOL, Discard);
        PULL_HND(pHandle);
        LPDIRECT3DSURFACE9 pSurface;
        const auto hresult = pD3DDevice->CreateDepthStencilSurface(IN Width, IN Height, IN Format, IN MultiSample, IN MultisampleQuality, IN Discard, OUT & pSurface, IN nullptr);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pSurface;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_UpdateSurface:
      {
        HRESULT hresult = D3DERR_INVALIDCALL;
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pSourceHandle);
        PULL_OBJ(RECT, pSourceRect);
        PULL_HND(pDestHandle);
        PULL_OBJ(POINT, pDestPoint);
        const auto& pSourceSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pSourceHandle);
        assert(pSourceSurface != nullptr);
        const auto& pDestinationSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pDestHandle);
        assert(pDestinationSurface != nullptr);
        if (pSourceSurface != nullptr && pDestinationSurface != nullptr) {
          hresult = pD3DDevice->UpdateSurface(IN pSourceSurface, IN pSourceRect, IN pDestinationSurface, IN pDestPoint);
          assert(SUCCEEDED(hresult));
        }
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_UpdateTexture:
      {
        HRESULT hresult = D3DERR_INVALIDCALL;
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pSourceTextureHandle);
        PULL_HND(pDestinationTextureHandle);
        const auto& pSourceTexture = (IDirect3DBaseTexture9*) findOrNull(gpD3DResources, pSourceTextureHandle);
        assert(pSourceTexture != nullptr);
        const auto& pDestinationTexture = (IDirect3DBaseTexture9*) findOrNull(gpD3DResources, pDestinationTextureHandle);
        assert(pDestinationTexture != nullptr);
        if (pSourceTexture != nullptr && pDestinationTexture != nullptr) {
          hresult = pD3DDevice->UpdateTexture(IN pSourceTexture, IN pDestinationTexture);
          assert(SUCCEEDED(hresult));
        }
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetRenderTargetData:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pRenderTargetHandle);
        PULL_HND(pDestSurfaceHandle);
        const auto& pRenderTarget = (IDirect3DSurface9*) findOrNull(gpD3DResources, pRenderTargetHandle);
        const auto& pDestSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pDestSurfaceHandle);
        auto hresult = pD3DDevice->GetRenderTargetData(IN pRenderTarget, IN pDestSurface);
        hresult = ReturnSurfaceDataToClient(pDestSurface, hresult, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DDevice9Ex_GetFrontBufferData:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(uint32_t, iSwapChain);
        PULL_HND(pDestSurfaceHandle);
        const auto& pDestSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pDestSurfaceHandle);
        IDirect3DSurface9* pBackbuffer = nullptr;
        auto hresult = pD3DDevice->GetFrontBufferData(IN iSwapChain, IN pDestSurface);
        hresult = ReturnSurfaceDataToClient(pDestSurface, hresult, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DDevice9Ex_StretchRect:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pSourceHandle);
        PULL_OBJ(RECT, pSourceRect);
        PULL_HND(pDestHandle);
        PULL_OBJ(RECT, pDestRect);
        PULL(D3DTEXTUREFILTERTYPE, Filter);
        const auto& pSourceSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pSourceHandle);
        const auto& pDestSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pDestHandle);
        const auto hresult = pD3DDevice->StretchRect(IN pSourceSurface, IN pSourceRect, IN pDestSurface, IN pDestRect, IN Filter);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_ColorFill:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pHandle);
        PULL_OBJ(RECT, pRect);
        PULL_OBJ(D3DCOLOR, color);
        const auto& pSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        const auto hresult = pD3DDevice->ColorFill(IN pSurface, IN pRect, IN * color);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateOffscreenPlainSurface:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(Width);
        PULL_U(Height);
        PULL(D3DFORMAT, Format);
        PULL(D3DPOOL, Pool);
        PULL_HND(pHandle);
        LPDIRECT3DSURFACE9 pSurface;
        const auto hresult = pD3DDevice->CreateOffscreenPlainSurface(IN Width, IN Height, IN Format, IN Pool, OUT & pSurface, IN nullptr);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pHandle] = pSurface;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_SetRenderTarget:
      {
        HRESULT hresult = D3DERR_INVALIDCALL;
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(RenderTargetIndex);
        PULL_U(pHandle);
        IDirect3DSurface9* pRenderTarget = nullptr;
        if (pHandle != NULL) {
          pRenderTarget = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        }
        assert((pHandle != 0 && pRenderTarget != 0) || pHandle == 0);
        if ((pHandle != 0 && pRenderTarget != 0) || pHandle == 0) {
          hresult = pD3DDevice->SetRenderTarget(IN RenderTargetIndex, IN pRenderTarget);
          assert(SUCCEEDED(hresult));
        }
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetRenderTarget:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(RenderTargetIndex);
        PULL_HND(pSurfaceHandle);
        IDirect3DSurface9* pRenderTarget = nullptr;
        const auto hresult = pD3DDevice->GetRenderTarget(RenderTargetIndex, &pRenderTarget);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pSurfaceHandle] = pRenderTarget;
        }
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DDevice9Ex_SetDepthStencilSurface:
      {
        HRESULT hresult = D3DERR_INVALIDCALL;
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(pHandle);
        IDirect3DSurface9* pDepthStencil = nullptr;
        if (pHandle != NULL) {
          pDepthStencil = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        }
        assert((pHandle != 0 && pDepthStencil != 0) || pHandle == 0);
        if ((pHandle != 0 && pDepthStencil != 0) || pHandle == 0) {
          hresult = pD3DDevice->SetDepthStencilSurface(IN pDepthStencil);
          assert(SUCCEEDED(hresult));
        }
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetDepthStencilSurface:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pSurfaceHandle);
        IDirect3DSurface9* pZStencilSurface = nullptr;
        const auto hresult = pD3DDevice->GetDepthStencilSurface(&pZStencilSurface);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pSurfaceHandle] = pZStencilSurface;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_BeginScene:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        const auto hresult = pD3DDevice->BeginScene();
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_EndScene:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        const auto hresult = pD3DDevice->EndScene();
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_Clear:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(Count);
        PULL_D(Flags);
        PULL_OBJ(float, Z);
        PULL_D(Stencil);
        D3DRECT* pRects = nullptr;
        PULL_DATA(sizeof(D3DRECT) * Count, pRects);
        D3DCOLOR* Color = nullptr;
        PULL_DATA(sizeof(D3DCOLOR), Color);
        const auto hresult = pD3DDevice->Clear(Count, pRects, Flags, *Color, *Z, Stencil);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_SetTransform:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(D3DTRANSFORMSTATETYPE, State);
        D3DMATRIX* pMatrix = nullptr;
        PULL_DATA(sizeof(D3DMATRIX), pMatrix);
        const auto hresult = pD3DDevice->SetTransform(State, pMatrix);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetTransform:
        break;
      case IDirect3DDevice9Ex_MultiplyTransform:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(D3DTRANSFORMSTATETYPE, State);
        D3DMATRIX* pMatrix = nullptr;
        PULL_DATA(sizeof(D3DMATRIX), pMatrix);
        const auto hresult = pD3DDevice->MultiplyTransform(State, pMatrix);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_SetViewport:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_OBJ(D3DVIEWPORT9, pViewport);
        const auto hresult = pD3DDevice->SetViewport(pViewport);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetViewport:
        break;
      case IDirect3DDevice9Ex_SetMaterial:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        D3DMATERIAL9* pMaterial = nullptr;
        PULL_DATA(sizeof(D3DMATERIAL9), pMaterial);
        const auto hresult = pD3DDevice->SetMaterial(IN pMaterial);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetMaterial:
        break;
      case IDirect3DDevice9Ex_SetLight:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(Index);
        D3DLIGHT9* pLight = nullptr;
        PULL_DATA(sizeof(D3DLIGHT9), pLight);
        const auto hresult = pD3DDevice->SetLight(IN Index, IN pLight);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetLight:
        break;
      case IDirect3DDevice9Ex_LightEnable:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(LightIndex);
        PULL_U(bEnable);
        const auto hresult = pD3DDevice->LightEnable(IN LightIndex, IN bEnable);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetLightEnable:
        break;
      case IDirect3DDevice9Ex_SetClipPlane:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(Index);
        float* pPlane = nullptr;
        PULL_DATA(sizeof(float) * 4, pPlane);
        const auto hresult = pD3DDevice->SetClipPlane(IN Index, IN pPlane);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetClipPlane:
        break;
      case IDirect3DDevice9Ex_SetRenderState:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(D3DRENDERSTATETYPE, State);
        PULL_D(Value);
        const auto hresult = pD3DDevice->SetRenderState(IN State, IN Value);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetRenderState:
        break;
      case IDirect3DDevice9Ex_CreateStateBlock:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(Type);
        PULL_HND(pHandle);
        IDirect3DStateBlock9* pSB;
        const auto hresult = pD3DDevice->CreateStateBlock((D3DSTATEBLOCKTYPE) Type, &pSB);
        if (SUCCEEDED(hresult)) {
          gpD3DStateBlocks[pHandle] = pSB;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_BeginStateBlock:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        const auto hresult = pD3DDevice->BeginStateBlock();
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_EndStateBlock:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pHandle);
        IDirect3DStateBlock9* pSB;
        const auto hresult = pD3DDevice->EndStateBlock(&pSB);
        if (SUCCEEDED(hresult)) {
          gpD3DStateBlocks[pHandle] = pSB;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_SetClipStatus:
        break;
      case IDirect3DDevice9Ex_GetClipStatus:
        break;
      case IDirect3DDevice9Ex_GetTexture:
        break;
      case IDirect3DDevice9Ex_SetTexture:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(Stage);
        PULL_U(pHandle);
        IDirect3DBaseTexture9* pTexture = nullptr;
        if (pHandle != NULL) {
          pTexture = (IDirect3DBaseTexture9*) findOrNull(gpD3DResources, pHandle);
          assert(pTexture != nullptr);
        }
        const auto hresult = pD3DDevice->SetTexture(IN Stage, IN pTexture);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetTextureStageState:
        break;
      case IDirect3DDevice9Ex_SetTextureStageState:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(Stage);
        PULL(D3DTEXTURESTAGESTATETYPE, Type);
        PULL_D(Value);
        const auto hresult = pD3DDevice->SetTextureStageState(IN Stage, IN Type, IN Value);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetSamplerState:
        break;
      case IDirect3DDevice9Ex_SetSamplerState:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(Sampler);
        PULL(D3DSAMPLERSTATETYPE, Type);
        PULL_D(Value);
        const auto hresult = pD3DDevice->SetSamplerState(IN Sampler, IN Type, IN Value);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_ValidateDevice:
        break;
      case IDirect3DDevice9Ex_SetPaletteEntries:
        break;
      case IDirect3DDevice9Ex_GetPaletteEntries:
        break;
      case IDirect3DDevice9Ex_SetCurrentTexturePalette:
        break;
      case IDirect3DDevice9Ex_GetCurrentTexturePalette:
        break;
      case IDirect3DDevice9Ex_SetScissorRect:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_OBJ(RECT, pRect);
        const auto hresult = pD3DDevice->SetScissorRect(pRect);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetScissorRect:
        break;
      case IDirect3DDevice9Ex_SetSoftwareVertexProcessing:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(BOOL, bSoftware);
        const auto hresult = pD3DDevice->SetSoftwareVertexProcessing(bSoftware);
        assert(SUCCEEDED(hresult));
        {
          ServerMessage c(Commands::Bridge_Response, currentUID);
          c.send_data(hresult);
        }
        break;
      }
      case IDirect3DDevice9Ex_GetSoftwareVertexProcessing:
        break;
      case IDirect3DDevice9Ex_SetNPatchMode:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_OBJ(float, nSegments);
        const auto hresult = pD3DDevice->SetNPatchMode(*nSegments);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetNPatchMode:
        break;
      case IDirect3DDevice9Ex_DrawPrimitive:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(D3DPRIMITIVETYPE, PrimitiveType);
        PULL_U(StartVertex);
        PULL_U(PrimitiveCount);
        const auto hresult = pD3DDevice->DrawPrimitive(IN PrimitiveType, IN StartVertex, IN PrimitiveCount);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_DrawIndexedPrimitive:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(D3DPRIMITIVETYPE, Type);
        PULL_I(BaseVertexIndex);
        PULL_U(MinVertexIndex);
        PULL_U(NumVertices);
        PULL_U(startIndex);
        PULL_U(primCount);
        const auto hresult = pD3DDevice->DrawIndexedPrimitive(IN Type, IN BaseVertexIndex, IN MinVertexIndex, IN NumVertices, IN startIndex, IN primCount);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_DrawPrimitiveUP:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(D3DPRIMITIVETYPE, PrimitiveType);
        PULL_U(PrimitiveCount);
        void* pVertexStreamZeroData = nullptr;
        DeviceBridge::get_data(&pVertexStreamZeroData);
        PULL_U(VertexStreamZeroStride);
        const auto hresult = pD3DDevice->DrawPrimitiveUP(IN PrimitiveType, IN PrimitiveCount, IN pVertexStreamZeroData, IN VertexStreamZeroStride);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_DrawIndexedPrimitiveUP:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(D3DPRIMITIVETYPE, PrimitiveType);
        PULL_U(MinVertexIndex);
        PULL_U(NumVertices);
        PULL_U(PrimitiveCount);
        PULL(D3DFORMAT, IndexDataFormat);
        PULL_U(VertexStreamZeroStride);

        void* pIndexData = nullptr;
        DeviceBridge::get_data(&pIndexData);
        void* pVertexStreamZeroData = nullptr;
        DeviceBridge::get_data(&pVertexStreamZeroData);

        const auto hresult = pD3DDevice->DrawIndexedPrimitiveUP(IN PrimitiveType, IN MinVertexIndex, IN NumVertices, IN PrimitiveCount, IN pIndexData, IN IndexDataFormat, IN pVertexStreamZeroData, IN VertexStreamZeroStride);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_ProcessVertices:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(SrcStartIndex);
        PULL_U(DestIndex);
        PULL_U(VertexCount);
        PULL_HND(pVertexBufferHandle);
        PULL_HND(pVertexDeclHandle);
        PULL(DWORD, Flags);

        const auto& pVertexDecl = findOrNull(gpD3DVertexDeclarations, pVertexDeclHandle);
        const auto& pDestBuffer = (IDirect3DVertexBuffer9*) findOrNull(gpD3DResources, pVertexBufferHandle);

        const auto hresult = pD3DDevice->ProcessVertices(SrcStartIndex, DestIndex, VertexCount, pDestBuffer, pVertexDecl, Flags);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CreateVertexDeclaration:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(numOfElements);
        D3DVERTEXELEMENT9* pVertexElements = nullptr;
        PULL_DATA(sizeof(D3DVERTEXELEMENT9) * numOfElements, pVertexElements);
        PULL_HND(pHandle);
        LPDIRECT3DVERTEXDECLARATION9 pDecl;
        const auto hresult = pD3DDevice->CreateVertexDeclaration(IN pVertexElements, OUT & pDecl);
        if (SUCCEEDED(hresult)) {
          gpD3DVertexDeclarations[pHandle] = pDecl;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_SetVertexDeclaration:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(pHandle);
        IDirect3DVertexDeclaration9* pVertexDecl = nullptr;
        if (pHandle != NULL) {
          pVertexDecl = (IDirect3DVertexDeclaration9*) findOrNull(gpD3DVertexDeclarations, pHandle);
        }
        const auto hresult = pD3DDevice->SetVertexDeclaration(IN pVertexDecl);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetVertexDeclaration:
        break;
      case IDirect3DDevice9Ex_SetFVF:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_D(FVF);
        const auto hresult = pD3DDevice->SetFVF(IN FVF);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetFVF:
        break;
      case IDirect3DDevice9Ex_CreateVertexShader:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pHandle);
        PULL_U(dataSize);
        DWORD* pFunction = nullptr;
        PULL_DATA(dataSize, pFunction);
        IDirect3DVertexShader9* pShader = nullptr;
        const auto hresult = pD3DDevice->CreateVertexShader(IN pFunction, OUT & pShader);
        if (SUCCEEDED(hresult)) {
          gpD3DVertexShaders[pHandle] = pShader;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_SetVertexShader:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(pHandle);
        IDirect3DVertexShader9* pShader = nullptr;
        if (pHandle != NULL) {
          pShader = findOrNull(gpD3DVertexShaders, pHandle);
        }
        const auto hresult = pD3DDevice->SetVertexShader(IN pShader);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetVertexShader:
        break;
      case IDirect3DDevice9Ex_SetVertexShaderConstantF:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(StartRegister);
        PULL_U(Count);
        float* pConstantData = nullptr;
        PULL_DATA(Count * sizeof(float) * 4, pConstantData);
        const auto hresult = pD3DDevice->SetVertexShaderConstantF(IN StartRegister, IN pConstantData, IN Count);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetVertexShaderConstantF:
        break;
      case IDirect3DDevice9Ex_SetVertexShaderConstantI:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(StartRegister);
        PULL_U(Count);
        int* pConstantData = nullptr;
        PULL_DATA(Count * sizeof(int) * 4, pConstantData);
        const auto hresult = pD3DDevice->SetVertexShaderConstantI(IN StartRegister, IN pConstantData, IN Count);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetVertexShaderConstantI:
        break;
      case IDirect3DDevice9Ex_SetVertexShaderConstantB:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(StartRegister);
        PULL_U(Count);
        BOOL* pConstantData = nullptr;
        PULL_DATA(Count * sizeof(BOOL), pConstantData);
        const auto hresult = pD3DDevice->SetVertexShaderConstantB(IN StartRegister, IN pConstantData, IN Count);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetVertexShaderConstantB:
        break;
      case IDirect3DDevice9Ex_SetStreamSource:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(StreamNumber);
        PULL_U(pHandle);
        PULL_U(OffsetInBytes);
        PULL_U(Stride);
        IDirect3DVertexBuffer9* pStreamData = nullptr;
        if (pHandle != NULL) {
          pStreamData = (IDirect3DVertexBuffer9*) findOrNull(gpD3DResources, pHandle);
        }
        const auto hresult = pD3DDevice->SetStreamSource(IN StreamNumber, IN pStreamData, IN OffsetInBytes, IN Stride);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetStreamSource:
        break;
      case IDirect3DDevice9Ex_SetStreamSourceFreq:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(StreamNumber);
        PULL_U(Divider);
        const auto hresult = pD3DDevice->SetStreamSourceFreq(StreamNumber, Divider);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetStreamSourceFreq:
        break;
      case IDirect3DDevice9Ex_SetIndices:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(pHandle);
        IDirect3DIndexBuffer9* pIndexData = NULL;
        if (pHandle != NULL) {
          pIndexData = (IDirect3DIndexBuffer9*) findOrNull(gpD3DResources, pHandle);
        }
        const auto hresult = pD3DDevice->SetIndices(IN pIndexData);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetIndices:
        break;
      case IDirect3DDevice9Ex_CreatePixelShader:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_HND(pHandle);
        PULL_U(dataSize);
        DWORD* pFunction = nullptr;
        PULL_DATA(dataSize, pFunction);
        IDirect3DPixelShader9* pShader = nullptr;
        const auto hresult = pD3DDevice->CreatePixelShader(IN pFunction, OUT & pShader);
        if (SUCCEEDED(hresult)) {
          gpD3DPixelShaders[pHandle] = pShader;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_CREATE_FUNCTION_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_SetPixelShader:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(pHandle);
        IDirect3DPixelShader9* pShader = nullptr;
        if (pHandle != NULL) {
          pShader = findOrNull(gpD3DPixelShaders, pHandle);
        }
        const auto hresult = pD3DDevice->SetPixelShader(IN pShader);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetPixelShader:
        break;
      case IDirect3DDevice9Ex_SetPixelShaderConstantF:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(StartRegister);
        PULL_U(Count);
        float* pConstantData = nullptr;
        PULL_DATA(Count * sizeof(float) * 4, pConstantData);
        const auto hresult = pD3DDevice->SetPixelShaderConstantF(IN StartRegister, IN pConstantData, IN Count);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetPixelShaderConstantF:
        break;
      case IDirect3DDevice9Ex_SetPixelShaderConstantI:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(StartRegister);
        PULL_U(Count);
        int* pConstantData = nullptr;
        PULL_DATA(Count * sizeof(int) * 4, pConstantData);
        const auto hresult = pD3DDevice->SetPixelShaderConstantI(IN StartRegister, IN pConstantData, IN Count);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetPixelShaderConstantI:
        break;
      case IDirect3DDevice9Ex_SetPixelShaderConstantB:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(StartRegister);
        PULL_U(Count);
        BOOL* pConstantData = nullptr;
        PULL_DATA(Count * sizeof(BOOL), pConstantData);
        const auto hresult = pD3DDevice->SetPixelShaderConstantB(IN StartRegister, IN pConstantData, IN Count);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_GetPixelShaderConstantB:
        break;
      case IDirect3DDevice9Ex_DrawRectPatch:
        break;
      case IDirect3DDevice9Ex_DrawTriPatch:
        break;
      case IDirect3DDevice9Ex_DeletePatch:
        break;
      case IDirect3DDevice9Ex_WaitForVBlank:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(ISwapChain);
        const auto hresult = ((IDirect3DDevice9Ex*) pD3DDevice)->WaitForVBlank(IN ISwapChain);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DDevice9Ex_SetConvolutionMonoKernel:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(WIDTH);
        PULL_U(HEIGHT);
        float* pRows = nullptr;
        PULL_DATA(sizeof(float) * WIDTH, pRows);
        float* pColumns = nullptr;
        PULL_DATA(sizeof(float) * HEIGHT, pColumns);
        const auto hresult = ((IDirect3DDevice9Ex*) pD3DDevice)->SetConvolutionMonoKernel(IN WIDTH, IN HEIGHT, IN pRows, IN pColumns);
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_ComposeRects:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL_U(pSrcSurface);
        PULL_U(pDestSurface);
        PULL_HND(pSrcRect);
        PULL_HND(pDestRect);
        PULL_U(NumRects);
        PULL(D3DCOMPOSERECTSOP, Operation);
        PULL(int, Xoffset);
        PULL(int, Yoffset);
        const auto& srcSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pSrcSurface);
        const auto& destSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pDestSurface);

        const auto& srcVertexBuffer = (IDirect3DVertexBuffer9*) findOrNull(gpD3DResources, pSrcRect);
        const auto& destVertexBuffer = (IDirect3DVertexBuffer9*) findOrNull(gpD3DResources, pDestRect);

        const auto hresult = ((IDirect3DDevice9Ex*) pD3DDevice)->ComposeRects(IN srcSurface, IN destSurface, IN srcVertexBuffer, IN NumRects, IN destVertexBuffer, IN Operation, IN Xoffset, IN Yoffset);
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DDevice9Ex_CheckDeviceState:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(uint32_t, hDestinationWindow);
        HWND hwnd = TRUNCATE_HANDLE(HWND, hDestinationWindow);
        const auto hresult = ((IDirect3DDevice9Ex*) pD3DDevice)->CheckDeviceState(IN hwnd);
        assert(SUCCEEDED(hresult));
        {
          ServerMessage c(Commands::Bridge_Response, currentUID);
          c.send_data(hresult);
        }
        break;
      }
      case IDirect3DDevice9Ex_CreateQuery:
      {
        GET_RES(pD3DDevice, gpD3DDevices);
        PULL(D3DQUERYTYPE, Type);
        PULL_HND(pHandle);
        IDirect3DQuery9* ppQuery;
        const auto hresult = pD3DDevice->CreateQuery(IN Type, OUT & ppQuery);
        if (SUCCEEDED(hresult)) {
          gpD3DQuery[pHandle] = ppQuery;
        }
        break;
      }
      /*
       * IDirect3DStateBlock9 interface
       */
      case IDirect3DStateBlock9_QueryInterface:
        break;
      case IDirect3DStateBlock9_AddRef:
        break;
      case IDirect3DStateBlock9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pSB = findOrNull(gpD3DStateBlocks, pHandle);
        safeDestroy(pSB, pHandle);
        gpD3DStateBlocks.erase(pHandle);
        break;
      }
      case IDirect3DStateBlock9_GetDevice:
        break;
      case IDirect3DStateBlock9_Capture:
      {
        GET_HND(pHandle);
        const auto& pSB = findOrNull(gpD3DStateBlocks, pHandle);
        if (pSB == nullptr) {
          break;
        }
        const auto hresult = pSB->Capture();
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DStateBlock9_Apply:
      {
        GET_HND(pHandle);
        const auto& pSB = findOrNull(gpD3DStateBlocks, pHandle);
        assert(pSB != nullptr);
        if (pSB == nullptr) {
          break;
        }
        const auto hresult = pSB->Apply();
        assert(SUCCEEDED(hresult));
        break;
      }

      /*
       * IDirect3DSwapChain9 interface
       */
      case IDirect3DSwapChain9_QueryInterface:
        break;
      case IDirect3DSwapChain9_AddRef:
        break;
      case IDirect3DSwapChain9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pSwapChain = findOrNull(gpD3DSwapChains, pHandle);
        safeDestroy(pSwapChain, pHandle);
        gpD3DSwapChains.erase(pHandle);
        break;
      }
      case IDirect3DSwapChain9_Present:
      {
        FrameMark;
#ifdef ENABLE_PRESENT_SEMAPHORE_TRACE
        Logger::trace("Server side Present call received, releasing semaphore...");
#endif

        GET_RES(pSwapChain, gpD3DSwapChains);
        PULL_OBJ(RECT, pSourceRect);
        PULL_OBJ(RECT, pDestRect);
        PULL(uint32_t, hDestWindowOverride);
        PULL_OBJ(RGNDATA, pDirtyRegion);
        PULL(uint32_t, dwFlags);

        HWND hwnd = TRUNCATE_HANDLE(HWND, hDestWindowOverride);

        // The present semaphore is released below even when there is no swapchain to present.
        const auto hresult = pSwapChain != nullptr
          ? pSwapChain->Present(pSourceRect, pDestRect, hwnd, pDirtyRegion, dwFlags)
          : D3DERR_INVALIDCALL;

        if (!SUCCEEDED(hresult)) {
          std::stringstream ss;
          ss << "Present() failed! Check all logs for reported errors.";
        }

        // If we're syncing with the client on Present() then trigger the semaphore now
        if (GlobalOptions::getPresentSemaphoreEnabled()) {
          gpPresent->release();
#ifdef ENABLE_PRESENT_SEMAPHORE_TRACE
          Logger::trace("Present semaphore released successfully.");
#endif
        }
        publishHostSettingsGeneration();
        DeviceBridge::perfOnFrame();
        break;
      }
      case IDirect3DSwapChain9_GetFrontBufferData:
      {
        GET_RES(pSwapChain, gpD3DSwapChains);
        PULL_HND(pDestSurfaceHandle);
        const auto& pDestSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pDestSurfaceHandle);
        auto hresult = pSwapChain != nullptr ? pSwapChain->GetFrontBufferData(pDestSurface) : D3DERR_INVALIDCALL;
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pDestSurfaceHandle] = pDestSurface;
        }
        hresult = ReturnSurfaceDataToClient(pDestSurface, hresult, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DSwapChain9_GetBackBuffer:
      {
        GET_RES(pSwapChain, gpD3DSwapChains);
        PULL(uint32_t, iBackBuffer);
        PULL(D3DBACKBUFFER_TYPE, Type);
        PULL_HND(pSurfaceHandle);
        IDirect3DSurface9* pBackbuffer = nullptr;
        const auto hresult = pSwapChain != nullptr ? pSwapChain->GetBackBuffer(iBackBuffer, Type, &pBackbuffer) : D3DERR_INVALIDCALL;
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pSurfaceHandle] = pBackbuffer;
        }
        assert(SUCCEEDED(hresult));
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DSwapChain9_GetRasterStatus:
        break;
      case IDirect3DSwapChain9_GetDisplayMode:
        break;
      case IDirect3DSwapChain9_GetDevice:
        break;
      case IDirect3DSwapChain9_GetPresentParameters:
        break;

      /*
       * IDirect3DResource9 interface
       */
      case IDirect3DResource9_QueryInterface:
        break;
      case IDirect3DResource9_AddRef:
        break;
      case IDirect3DResource9_Destroy:
        break;
      case IDirect3DResource9_GetDevice:
        break;
      // We shouldn't ever need to send private data across the bridge
      case IDirect3DResource9_SetPrivateData:
      case IDirect3DResource9_GetPrivateData:
      case IDirect3DResource9_FreePrivateData:
        break;
      case IDirect3DResource9_SetPriority:
      {
        GET_HND(pHandle);
        PULL(DWORD, PriorityNew);
        const auto& pResource = findOrNull(gpD3DResources, pHandle);
        assert(pResource != nullptr);
        if (pResource != nullptr) {
          pResource->SetPriority(PriorityNew);
        }
        break;
      }
      case IDirect3DResource9_GetPriority:
        break;
      case IDirect3DResource9_PreLoad:
      {
        GET_HND(pHandle);
        const auto& pResource = findOrNull(gpD3DResources, pHandle);
        assert(pResource != nullptr);
        if (pResource != nullptr) {
          pResource->PreLoad();
        }
        break;
      }
      case IDirect3DResource9_GetType:
        break;

      /*
       * IDirect3DVertexDeclaration9 interface
       */
      case IDirect3DVertexDeclaration9_QueryInterface:
        break;
      case IDirect3DVertexDeclaration9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pVertexDeclaration = findOrNull(gpD3DVertexDeclarations, pHandle);
        if (pVertexDeclaration != nullptr) {
          pVertexDeclaration->AddRef();
        }
        break;
      }
      case IDirect3DVertexDeclaration9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pVertexDeclaration = findOrNull(gpD3DVertexDeclarations, pHandle);
        safeDestroy(pVertexDeclaration, pHandle);
        gpD3DVertexDeclarations.erase(pHandle);
        break;
      }
      case IDirect3DVertexDeclaration9_GetDevice:
        break;
      case IDirect3DVertexDeclaration9_GetDeclaration:
        break;

      /*
       * IDirect3DVertexShader9 interface
       */
      case IDirect3DVertexShader9_QueryInterface:
        break;
      case IDirect3DVertexShader9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pVertexShader = findOrNull(gpD3DVertexShaders, pHandle);
        if (pVertexShader != nullptr) {
          pVertexShader->AddRef();
        }
        break;
      }
      case IDirect3DVertexShader9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pVertexShader = findOrNull(gpD3DVertexShaders, pHandle);
        safeDestroy(pVertexShader, pHandle);
        gpD3DVertexShaders.erase(pHandle);
        break;
      }
      case IDirect3DVertexShader9_GetDevice:
        break;
      case IDirect3DVertexShader9_GetFunction:
        break;

      /*
       * IDirect3DPixelShader9 interface
       */
      case IDirect3DPixelShader9_QueryInterface:
        break;
      case IDirect3DPixelShader9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pPixelShader = findOrNull(gpD3DPixelShaders, pHandle);
        if (pPixelShader != nullptr) {
          pPixelShader->AddRef();
        }
        break;
      }
      case IDirect3DPixelShader9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pPixelShader = findOrNull(gpD3DPixelShaders, pHandle);
        safeDestroy(pPixelShader, pHandle);
        gpD3DPixelShaders.erase(pHandle);
        break;
      }
      case IDirect3DPixelShader9_GetDevice:
        break;
      case IDirect3DPixelShader9_GetFunction:
        break;

      /*
       * IDirect3DBaseTexture9 interface
       */
      case IDirect3DBaseTexture9_QueryInterface:
        break;
      case IDirect3DBaseTexture9_AddRef:
        break;
      case IDirect3DBaseTexture9_Destroy:
        break;
      case IDirect3DBaseTexture9_GetDevice:
        break;
      case IDirect3DBaseTexture9_SetPrivateData:
        break;
      case IDirect3DBaseTexture9_GetPrivateData:
        break;
      case IDirect3DBaseTexture9_FreePrivateData:
        break;
      case IDirect3DBaseTexture9_SetPriority:
        break;
      case IDirect3DBaseTexture9_GetPriority:
        break;
      case IDirect3DBaseTexture9_PreLoad:
        break;
      case IDirect3DBaseTexture9_GetType:
        break;
      case IDirect3DBaseTexture9_SetLOD:
      {
        GET_HND(pHandle);
        PULL(DWORD, LODNew);
        const auto& pResource = findOrNull(gpD3DResources, pHandle);
        if (pResource != nullptr) {
          ((IDirect3DBaseTexture9*) pResource)->SetLOD(LODNew);
        }
        assert(pResource != nullptr);
        break;
      }
      case IDirect3DBaseTexture9_GetLOD:
        break;
      case IDirect3DBaseTexture9_GetLevelCount:
        break;
      case IDirect3DBaseTexture9_SetAutoGenFilterType:
      {
        HRESULT hresult = D3DERR_INVALIDCALL;
        GET_HND(pHandle);
        PULL(D3DTEXTUREFILTERTYPE, FilterType);
        const auto& pResource = findOrNull(gpD3DResources, pHandle);
        if (pResource != nullptr) {
          hresult = ((IDirect3DBaseTexture9*) pResource)->SetAutoGenFilterType(FilterType);
        }
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        assert(pResource != nullptr);
        break;
      }
      case IDirect3DBaseTexture9_GetAutoGenFilterType:
        break;
      case IDirect3DBaseTexture9_GenerateMipSubLevels:
      {
        GET_HND(pHandle);
        const auto& pResource = findOrNull(gpD3DResources, pHandle);
        if (pResource != nullptr) {
          ((IDirect3DBaseTexture9*) pResource)->GenerateMipSubLevels();
        }
        assert(pResource != nullptr);
        break;
      }

      /*
       * IDirect3DTexture9 interface
       */
      case IDirect3DTexture9_QueryInterface:
        break;
      case IDirect3DTexture9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pTexture = (IDirect3DTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pTexture != nullptr) {
          pTexture->AddRef();
        }
        break;
      }
      case IDirect3DTexture9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pTexture = (IDirect3DTexture9*) findOrNull(gpD3DResources, pHandle);
        safeDestroy(pTexture, pHandle);
        gpD3DResources.erase(pHandle);
        break;
      }
      case IDirect3DTexture9_GetDevice:
        break;
      case IDirect3DTexture9_SetPrivateData:
        break;
      case IDirect3DTexture9_GetPrivateData:
        break;
      case IDirect3DTexture9_FreePrivateData:
        break;
      case IDirect3DTexture9_SetPriority:
        break;
      case IDirect3DTexture9_GetPriority:
        break;
      case IDirect3DTexture9_PreLoad:
        break;
      case IDirect3DTexture9_GetType:
        break;
      case IDirect3DTexture9_SetLOD:
        break;
      case IDirect3DTexture9_GetLOD:
        break;
      case IDirect3DTexture9_GetLevelCount:
      {
        GET_HND(pHandle);
        PULL_D(orig_cnt);
        const auto& pTexture = (IDirect3DTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pTexture == nullptr) {
          break;
        }
        const auto cnt = pTexture->GetLevelCount();
        assert(orig_cnt == cnt);
        break;
      }
      case IDirect3DTexture9_SetAutoGenFilterType:
        break;
      case IDirect3DTexture9_GetAutoGenFilterType:
        break;
      case IDirect3DTexture9_GenerateMipSubLevels:
        break;
      case IDirect3DTexture9_GetLevelDesc:
      {
        GET_HND(pHandle);
        PULL_OBJ(D3DSURFACE_DESC, orig_desc);
        PULL_U(Level);
        const auto& pTexture = (IDirect3DTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pTexture == nullptr) {
          break;
        }
        D3DSURFACE_DESC pDesc;
        const auto hresult = pTexture->GetLevelDesc(Level, &pDesc);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DTexture9_GetSurfaceLevel:
      {
        GET_HND(pTextureHandle);
        PULL_U(Level);
        PULL_HND(pSurfaceHandle);
        const auto& pTexture = (IDirect3DTexture9*) findOrNull(gpD3DResources, pTextureHandle);
        if (pTexture == nullptr) {
          break;
        }
        LPDIRECT3DSURFACE9 pSurfaceLevel;
        const auto hresult = pTexture->GetSurfaceLevel(IN Level, OUT & pSurfaceLevel);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pSurfaceHandle] = pSurfaceLevel;
        }
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DTexture9_LockRect:
      {
        // This is a no-op right now because we're doing all the logic on Unlock
        break;
      }
      case IDirect3DTexture9_UnlockRect:
      {
        assert(0 && "IDirect3DTexture9::UnlockRect should be handled via IDirect3DSurface9::UnlockRect");
        break;
      }
      case IDirect3DTexture9_AddDirtyRect:
      {
        GET_HND(pHandle);
        PULL_OBJ(RECT, pDirtyRect);
        const auto& pTexture = (IDirect3DTexture9*) findOrNull(gpD3DResources, pHandle);
        const auto hresult = pTexture != nullptr ? pTexture->AddDirtyRect(IN pDirtyRect) : D3DERR_INVALIDCALL;
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }

      /*
       * IDirect3DVolumeTexture9 interface
       */
      case IDirect3DVolumeTexture9_QueryInterface:
        break;
      case IDirect3DVolumeTexture9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pVolumeTexture = (IDirect3DVolumeTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pVolumeTexture != nullptr) {
          pVolumeTexture->AddRef();
        }
        break;
      }
      case IDirect3DVolumeTexture9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pVolumeTexture = (IDirect3DVolumeTexture9*) findOrNull(gpD3DResources, pHandle);
        safeDestroy(pVolumeTexture, pHandle);
        gpD3DResources.erase(pHandle);
        break;
      }
      case IDirect3DVolumeTexture9_GetDevice:
        break;
      case IDirect3DVolumeTexture9_SetPrivateData:
        break;
      case IDirect3DVolumeTexture9_GetPrivateData:
        break;
      case IDirect3DVolumeTexture9_FreePrivateData:
        break;
      case IDirect3DVolumeTexture9_SetPriority:
        break;
      case IDirect3DVolumeTexture9_GetPriority:
        break;
      case IDirect3DVolumeTexture9_PreLoad:
        break;
      case IDirect3DVolumeTexture9_GetType:
        break;
      case IDirect3DVolumeTexture9_SetLOD:
        break;
      case IDirect3DVolumeTexture9_GetLOD:
        break;
      case IDirect3DVolumeTexture9_GetLevelCount:
      {
        GET_HND(pHandle);
        PULL_D(orig_cnt);
        const auto& pVolumeTexture = (IDirect3DVolumeTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pVolumeTexture == nullptr) {
          break;
        }
        const auto cnt = pVolumeTexture->GetLevelCount();
        assert(orig_cnt == cnt);
        break;
      }
      case IDirect3DVolumeTexture9_SetAutoGenFilterType:
        break;
      case IDirect3DVolumeTexture9_GetAutoGenFilterType:
        break;
      case IDirect3DVolumeTexture9_GenerateMipSubLevels:
        break;
      case IDirect3DVolumeTexture9_GetLevelDesc:
      {
        GET_HND(pHandle);
        PULL_OBJ(D3DVOLUME_DESC, orig_desc);
        PULL_U(Level);
        const auto& pVolumeTexture = (IDirect3DVolumeTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pVolumeTexture == nullptr) {
          break;
        }
        D3DVOLUME_DESC pDesc;
        const auto hresult = pVolumeTexture->GetLevelDesc(Level, &pDesc);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DVolumeTexture9_GetVolumeLevel:
      {
        GET_HND(pVolumeTextureHandle);
        PULL_U(Level);
        PULL_HND(pVolumeLevelHandle);
        const auto& pVolumeTexture = (IDirect3DVolumeTexture9*) findOrNull(gpD3DResources, pVolumeTextureHandle);
        if (pVolumeTexture == nullptr) {
          break;
        }
        LPDIRECT3DVOLUME9 pVolumeLevel;
        const auto hresult = pVolumeTexture->GetVolumeLevel(IN Level, OUT & pVolumeLevel);
        if (SUCCEEDED(hresult)) {
          gpD3DVolumes[pVolumeLevelHandle] = pVolumeLevel;
        }
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DVolumeTexture9_LockBox:
      {
        // This is a no-op right now because we're doing all the logic on Unlock
        break;
      }
      case IDirect3DVolumeTexture9_UnlockBox:
      {
        GET_HND(pHandle);
        PULL_U(Level);
        PULL_OBJ(D3DBOX, pBox);
        PULL_D(Flags);
        const auto& pVolumeTexture = (IDirect3DVolumeTexture9*) findOrNull(gpD3DResources, pHandle);
        // Now lock the box so we can copy the data into it
        D3DLOCKED_BOX lockedVolume = {};
        HRESULT hresult = E_FAIL;
        if (pVolumeTexture != nullptr) {
          hresult = pVolumeTexture->LockBox(IN Level, IN & lockedVolume, IN pBox, IN Flags);
          assert(S_OK == hresult);
        }
        readVolumeRows(SUCCEEDED(hresult) ? &lockedVolume : nullptr, currentUID);
        if (SUCCEEDED(hresult)) {
          hresult = pVolumeTexture->UnlockBox(Level);
          assert(SUCCEEDED(hresult));
        }
        break;
      }
      case IDirect3DVolumeTexture9_AddDirtyBox:
      {
        GET_HND(pHandle);
        PULL_U(Level);
        PULL_OBJ(D3DBOX, pBox);
        const auto& pVolumeTexture = (IDirect3DVolumeTexture9*) findOrNull(gpD3DResources, pHandle);
        const auto hresult = pVolumeTexture != nullptr ? pVolumeTexture->AddDirtyBox(IN pBox) : D3DERR_INVALIDCALL;
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }

      /*
       * IDirect3DCubeTexture9 interface
       */
      case IDirect3DCubeTexture9_QueryInterface:
        break;
      case IDirect3DCubeTexture9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pCubeTexture = (IDirect3DCubeTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pCubeTexture != nullptr) {
          pCubeTexture->AddRef();
        }
        break;
      }
      case IDirect3DCubeTexture9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pCubeTexture = (IDirect3DCubeTexture9*) findOrNull(gpD3DResources, pHandle);
        safeDestroy(pCubeTexture, pHandle);
        gpD3DResources.erase(pHandle);
        break;
      }
      case IDirect3DCubeTexture9_GetDevice:
        break;
      case IDirect3DCubeTexture9_SetPrivateData:
        break;
      case IDirect3DCubeTexture9_GetPrivateData:
        break;
      case IDirect3DCubeTexture9_FreePrivateData:
        break;
      case IDirect3DCubeTexture9_SetPriority:
        break;
      case IDirect3DCubeTexture9_GetPriority:
        break;
      case IDirect3DCubeTexture9_PreLoad:
        break;
      case IDirect3DCubeTexture9_GetType:
        break;
      case IDirect3DCubeTexture9_SetLOD:
        break;
      case IDirect3DCubeTexture9_GetLOD:
        break;
      case IDirect3DCubeTexture9_GetLevelCount:
      {
        GET_HND(pHandle);
        PULL_D(orig_cnt);
        const auto& pCubeTexture = (IDirect3DCubeTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pCubeTexture == nullptr) {
          break;
        }
        const auto cnt = pCubeTexture->GetLevelCount();
        assert(orig_cnt == cnt);
        break;
      }
      case IDirect3DCubeTexture9_SetAutoGenFilterType:
        break;
      case IDirect3DCubeTexture9_GetAutoGenFilterType:
        break;
      case IDirect3DCubeTexture9_GenerateMipSubLevels:
        break;
      case IDirect3DCubeTexture9_GetLevelDesc:
      {
        PULL_OBJ(D3DSURFACE_DESC, orig_desc);
        PULL_U(Level);
        GET_HND(pHandle);
        const auto& pCubeTexture = (IDirect3DCubeTexture9*) findOrNull(gpD3DResources, pHandle);
        if (pCubeTexture == nullptr) {
          break;
        }
        D3DSURFACE_DESC pDesc;
        const auto hresult = pCubeTexture->GetLevelDesc(Level, &pDesc);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DCubeTexture9_GetCubeMapSurface:
      {
        PULL(D3DCUBEMAP_FACES, FaceType);
        PULL_U(Level);
        GET_HND(pCubeTextureHandle);
        PULL_HND(pCubeMapSurfaceHandle);
        const auto& pCubeTexture = (IDirect3DCubeTexture9*) findOrNull(gpD3DResources, pCubeTextureHandle);
        if (pCubeTexture == nullptr) {
          break;
        }
        LPDIRECT3DSURFACE9 pCubeMapSurface;
        const auto hresult = pCubeTexture->GetCubeMapSurface(IN FaceType, IN Level, OUT & pCubeMapSurface);
        if (SUCCEEDED(hresult)) {
          gpD3DResources[pCubeMapSurfaceHandle] = pCubeMapSurface;
        }
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DCubeTexture9_LockRect:
      {
        // This is a no-op right now because we're doing all the logic on Unlock
        break;
      }
      case IDirect3DCubeTexture9_UnlockRect:
      {
        assert(0 && "IDirect3DCubeTexture9::UnlockRect should be handled via IDirect3DSurface9::UnlockRect");
        break;
      }
      case IDirect3DCubeTexture9_AddDirtyRect:
      {
        GET_HND(pCubeTextureHandle);
        PULL(D3DCUBEMAP_FACES, FaceType);
        PULL_OBJ(RECT, pDirtyRect);
        const auto& pCubeTexture = (IDirect3DCubeTexture9*) findOrNull(gpD3DResources, pCubeTextureHandle);
        const auto hresult = pCubeTexture != nullptr ? pCubeTexture->AddDirtyRect(IN FaceType, IN pDirtyRect) : D3DERR_INVALIDCALL;
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }

        /*
         * IDirect3DVertexBuffer9 interface
         */
      case IDirect3DVertexBuffer9_QueryInterface:
        break;
      case IDirect3DVertexBuffer9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pVertexBuffer = (IDirect3DVertexBuffer9*) findOrNull(gpD3DResources, pHandle);
        if (pVertexBuffer != nullptr) {
          pVertexBuffer->AddRef();
        }
        break;
      }
      case IDirect3DVertexBuffer9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pVertexBuffer = (IDirect3DVertexBuffer9*) findOrNull(gpD3DResources, pHandle);
        safeDestroy(pVertexBuffer, pHandle);
        gpD3DResources.erase(pHandle);
        break;
      }
      case IDirect3DVertexBuffer9_GetDevice:
        break;
      case IDirect3DVertexBuffer9_SetPrivateData:
        break;
      case IDirect3DVertexBuffer9_GetPrivateData:
        break;
      case IDirect3DVertexBuffer9_FreePrivateData:
        break;
      case IDirect3DVertexBuffer9_SetPriority:
        break;
      case IDirect3DVertexBuffer9_GetPriority:
        break;
      case IDirect3DVertexBuffer9_PreLoad:
        break;
      case IDirect3DVertexBuffer9_GetType:
        break;
      case IDirect3DVertexBuffer9_Lock:
      {
        // This is a no-op right now because we're doing all the logic on Unlock
        GET_HND(pHandle);
        void* data = nullptr;
        DeviceBridge::get_data(&data);
        break;
      }
      case IDirect3DVertexBuffer9_Unlock:
      {
        GET_HND(pHandle);
        PULL_U(OffsetToLock);
        PULL_U(SizeToLock);
        PULL_D(Flags);
        const auto pVertexBuffer = (IDirect3DVertexBuffer9*) findOrNull(gpD3DResources, pHandle);

        // Locate the data first: it must be consumed from the queue even when the upload is skipped
        void* data = nullptr;
        if (Commands::IsDataReserved(rpcHeader.flags)) {
          PULL_D(DataOffset);
          data = DeviceBridge::Bridge::getReaderChannel().get_data_ptr() + DataOffset;
        } else if (Commands::IsDataInSharedHeap(rpcHeader.flags)) {
          // A shared heap snapshot holds only the uploaded range.
          PULL_U(allocId);
          data = SharedHeap::getBuf(allocId);
        } else {
          const auto size = DeviceBridge::get_data(&data);
          assert(SizeToLock == size);
        }

        // A buffer whose (async) create failed has no server object: skip the upload (counted at the create)
        if (pVertexBuffer == nullptr) {
          break;
        }

        // Now lock the buffer and copy the data into it
        void* pbData = nullptr;
        auto hresult = pVertexBuffer->Lock(IN OffsetToLock, IN SizeToLock, IN & pbData, IN Flags);
        assert(S_OK == hresult);
        if (SUCCEEDED(hresult) && pbData != nullptr) {
          memcpy(pbData, data, SizeToLock);
          hresult = pVertexBuffer->Unlock();
          assert(SUCCEEDED(hresult));
          if (bridge_util::perf::enabled()) {
            bridge_util::perf::noteUpload(SizeToLock);
          }
        }

        break;
      }
      case IDirect3DVertexBuffer9_GetDesc:
      {
        GET_HND(pHandle);
        PULL_OBJ(D3DVERTEXBUFFER_DESC, orig_desc);
        const auto& pVertexBuffer = (IDirect3DVertexBuffer9*) findOrNull(gpD3DResources, pHandle);
        if (pVertexBuffer == nullptr) {
          break;
        }
        D3DVERTEXBUFFER_DESC pDesc;
        const auto hresult = pVertexBuffer->GetDesc(OUT & pDesc);
        assert(SUCCEEDED(hresult));
        break;
      }

      /*
       * IDirect3DIndexBuffer9 interface
       */
      case IDirect3DIndexBuffer9_QueryInterface:
        break;
      case IDirect3DIndexBuffer9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pIndexBuffer = (IDirect3DIndexBuffer9*) findOrNull(gpD3DResources, pHandle);
        if (pIndexBuffer != nullptr) {
          pIndexBuffer->AddRef();
        }
        break;
      }
      case IDirect3DIndexBuffer9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pIndexBuffer = (IDirect3DIndexBuffer9*) findOrNull(gpD3DResources, pHandle);
        safeDestroy(pIndexBuffer, pHandle);
        gpD3DResources.erase(pHandle);
        break;
      }
      case IDirect3DIndexBuffer9_GetDevice:
        break;
      case IDirect3DIndexBuffer9_SetPrivateData:
        break;
      case IDirect3DIndexBuffer9_GetPrivateData:
        break;
      case IDirect3DIndexBuffer9_FreePrivateData:
        break;
      case IDirect3DIndexBuffer9_SetPriority:
        break;
      case IDirect3DIndexBuffer9_GetPriority:
        break;
      case IDirect3DIndexBuffer9_PreLoad:
        break;
      case IDirect3DIndexBuffer9_GetType:
        break;
      case IDirect3DIndexBuffer9_Lock:
      {
        // This is a no-op right now because we're doing all the logic on Unlock
        GET_HND(pHandle);
        void* data = nullptr;
        DeviceBridge::get_data(&data);
        break;
      }
      case IDirect3DIndexBuffer9_Unlock:
      {
        GET_HND(pHandle);
        PULL_U(OffsetToLock);
        PULL_U(SizeToLock);
        PULL_D(Flags);
        const auto pIndexBuffer = (IDirect3DIndexBuffer9*) findOrNull(gpD3DResources, pHandle);

        // Locate the data first: it must be consumed from the queue even when the upload is skipped
        void* data = nullptr;
        if (Commands::IsDataReserved(rpcHeader.flags)) {
          PULL_D(DataOffset);
          data = DeviceBridge::Bridge::getReaderChannel().get_data_ptr() + DataOffset;
        } else if (Commands::IsDataInSharedHeap(rpcHeader.flags)) {
          // A shared heap snapshot holds only the uploaded range.
          PULL_U(allocId);
          data = SharedHeap::getBuf(allocId);
        } else {
          const auto size = DeviceBridge::get_data(&data);
          assert(SizeToLock == size);
        }

        // A buffer whose (async) create failed has no server object: skip the upload (counted at the create)
        if (pIndexBuffer == nullptr) {
          break;
        }

        // Now lock the buffer and copy the data into it
        void* pbData = nullptr;
        auto hresult = pIndexBuffer->Lock(IN OffsetToLock, IN SizeToLock, IN & pbData, IN Flags);
        assert(S_OK == hresult);
        if (SUCCEEDED(hresult) && pbData != nullptr) {
          memcpy(pbData, data, SizeToLock);
          hresult = pIndexBuffer->Unlock();
          assert(SUCCEEDED(hresult));
          if (bridge_util::perf::enabled()) {
            bridge_util::perf::noteUpload(SizeToLock);
          }
        }
        break;
      }
      case IDirect3DIndexBuffer9_GetDesc:
      {
        GET_HND(pHandle);
        PULL_OBJ(D3DINDEXBUFFER_DESC, orig_desc);
        const auto& pIndexBuffer = (IDirect3DIndexBuffer9*) findOrNull(gpD3DResources, pHandle);
        if (pIndexBuffer == nullptr) {
          break;
        }
        D3DINDEXBUFFER_DESC pDesc;
        const auto hresult = pIndexBuffer->GetDesc(OUT & pDesc);
        assert(SUCCEEDED(hresult));
        break;
      }

      /*
       * IDirect3DSurface9 interface
       */
      case IDirect3DSurface9_QueryInterface:
        break;
      case IDirect3DSurface9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        if (pSurface != nullptr) {
          pSurface->AddRef();
        }
        break;
      }
      case IDirect3DSurface9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        safeDestroy(pSurface, pHandle);
        gpD3DResources.erase(pHandle);
        break;
      }
      case IDirect3DSurface9_GetDevice:
        break;
      case IDirect3DSurface9_SetPrivateData:
        break;
      case IDirect3DSurface9_GetPrivateData:
        break;
      case IDirect3DSurface9_FreePrivateData:
        break;
      case IDirect3DSurface9_SetPriority:
        break;
      case IDirect3DSurface9_GetPriority:
        break;
      case IDirect3DSurface9_PreLoad:
        break;
      case IDirect3DSurface9_GetType:
        break;
      case IDirect3DSurface9_GetContainer:
        break;
      case IDirect3DSurface9_GetDesc:
      {
        GET_HND(pHandle);
        PULL_OBJ(D3DSURFACE_DESC, orig_desc);
        const auto& pSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        if (pSurface == nullptr) {
          break;
        }
        D3DSURFACE_DESC pDesc;
        const auto hresult = pSurface->GetDesc(OUT & pDesc);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DSurface9_LockRect:
      {
        // Currently we only recieve calls for LockRect in cases where backbuffer data is to be copied for screenshots
        GET_HND(pHandle);
        const auto pSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        HRESULT hresult = ReturnSurfaceDataToClient(pSurface, pSurface != nullptr ? S_OK : D3DERR_INVALIDCALL, currentUID);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DSurface9_UnlockRect:
      {
        GET_HND(pHandle);
        PULL_OBJ(RECT, pRect);
        PULL_D(Flags);
        const auto pSurface = (IDirect3DSurface9*) findOrNull(gpD3DResources, pHandle);
        const uint32_t width = pRect->right - pRect->left;
        const uint32_t height = pRect->bottom - pRect->top;
        PULL_D(dFormat);
        PULL_D(IncomingPitch);
        const D3DFORMAT format = (D3DFORMAT) dFormat;
        const size_t rowSize = bridge_util::calcRowSize(width, format);
        const uint32_t numRows = bridge_util::calcStride(height, format);
        // With the shared heap, pHeapData points to a snapshot of the locked rectangle's rows, IncomingPitch bytes apart.
        // Without it, the rows follow in the data queue as one or more blobs of whole rows, IncomingPitch bytes apart.
        const uint8_t* pHeapData = nullptr;
        const bool useSharedHeap = Commands::IsDataInSharedHeap(rpcHeader.flags);
        if (useSharedHeap) {
          PULL_U(allocId);
          pHeapData = SharedHeap::getBuf(allocId);
        }

        // A surface whose (async) create failed has no server object: its rows are read and dropped (counted at the create).
        D3DLOCKED_RECT lockedRect = {};
        HRESULT hresult = E_FAIL;
        if (pSurface != nullptr) {
          hresult = pSurface->LockRect(OUT & lockedRect, IN pRect, IN Flags);
          assert(S_OK == hresult);
        }
        const bool locked = SUCCEEDED(hresult);

        if (useSharedHeap) {
          if (locked) {
            FOR_EACH_RECT_ROW(lockedRect, height, format,
              memcpy(ptr, pHeapData + y * IncomingPitch, rowSize);
            )
          }
        } else {
          uint32_t row = 0;
          while (row < numRows) {
            void* pChunk = nullptr;
            const size_t chunkSize = DeviceBridge::get_data_view(&pChunk);
            const uint32_t chunkRows = IncomingPitch != 0 ? (uint32_t) (chunkSize / IncomingPitch) : 0;
            if (pChunk == nullptr || chunkRows == 0 || chunkRows > numRows - row || chunkSize % IncomingPitch != 0) {
              // The data offset check after this command stops the bridge.
              Logger::err(format_string("[Bridge] IDirect3DSurface9_UnlockRect uid=%u: a blob of %zu bytes does not hold whole rows "
                                        "of %u bytes for the %u of %u rows still expected.",
                                        (uint32_t) currentUID, chunkSize, (uint32_t) IncomingPitch, numRows - row, numRows));
              break;
            }
            if (locked) {
              for (uint32_t r = 0; r < chunkRows; ++r) {
                memcpy((PBYTE) lockedRect.pBits + size_t(row + r) * lockedRect.Pitch,
                       (const uint8_t*) pChunk + size_t(r) * IncomingPitch, rowSize);
              }
            }
            row += chunkRows;
          }
        }

        if (locked) {
          hresult = pSurface->UnlockRect();
          assert(SUCCEEDED(hresult));
          if (bridge_util::perf::enabled()) {
            bridge_util::perf::noteUpload(uint64_t(rowSize) * numRows);
          }
        }

        break;
      }
      case IDirect3DSurface9_GetDC:
        break;
      case IDirect3DSurface9_ReleaseDC:
        break;

      /*
       * IDirect3DVolume9 interface
       */
      case IDirect3DVolume9_QueryInterface:
        break;
      case IDirect3DVolume9_AddRef:
      {
        GET_HND(pHandle);
        const auto& pVolume = findOrNull(gpD3DVolumes, pHandle);
        if (pVolume != nullptr) {
          pVolume->AddRef();
        }
        break;
      }
      case IDirect3DVolume9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pVolume = findOrNull(gpD3DVolumes, pHandle);
        safeDestroy(pVolume, pHandle);
        gpD3DVolumes.erase(pHandle);
        break;
      }
      case IDirect3DVolume9_GetDevice:
        break;
      case IDirect3DVolume9_SetPrivateData:
        break;
      case IDirect3DVolume9_GetPrivateData:
        break;
      case IDirect3DVolume9_FreePrivateData:
        break;
      case IDirect3DVolume9_GetContainer:
        break;
      case IDirect3DVolume9_GetDesc:
      {
        GET_HND(pHandle);
        PULL_OBJ(D3DVOLUME_DESC, orig_desc);
        const auto& pVolume = findOrNull(gpD3DVolumes, pHandle);
        if (pVolume == nullptr) {
          break;
        }
        D3DVOLUME_DESC pDesc;
        const auto hresult = pVolume->GetDesc(OUT & pDesc);
        assert(SUCCEEDED(hresult));
        break;
      }
      case IDirect3DVolume9_LockBox:
      {
        // This is a no-op right now because we're doing all the logic on Unlock
        break;
      }
      case IDirect3DVolume9_UnlockBox:
      {
        GET_HND(pHandle);
        PULL_OBJ(D3DBOX, pBox);
        PULL_D(Flags);
        const auto& pVolume = findOrNull(gpD3DVolumes, pHandle);
        // Now lock the box so we can copy the data into it
        D3DLOCKED_BOX lockedVolume = {};
        HRESULT hresult = E_FAIL;
        if (pVolume != nullptr) {
          hresult = pVolume->LockBox(IN & lockedVolume, IN pBox, IN Flags);
          assert(S_OK == hresult);
        }
        readVolumeRows(SUCCEEDED(hresult) ? &lockedVolume : nullptr, currentUID);
        if (SUCCEEDED(hresult)) {
          hresult = pVolume->UnlockBox();
          assert(SUCCEEDED(hresult));
        }
        break;
      }

      /*
       * IDirect3DQuery9 interface
       */
      case IDirect3DQuery9_QueryInterface:
        break;
      case IDirect3DQuery9_AddRef:
        break;
      case IDirect3DQuery9_Destroy:
      {
        GET_HND(pHandle);
        const auto& pQuery = (IDirect3DQuery9*) findOrNull(gpD3DQuery, pHandle);
        safeDestroy(pQuery, pHandle);
        gpD3DQuery.erase(pHandle);
        break;
      }
      case IDirect3DQuery9_GetDevice:
        break;
      case IDirect3DQuery9_GetType:
        break;
      case IDirect3DQuery9_GetDataSize:
        break;
      case IDirect3DQuery9_Issue:
      {
        GET_HND(pHandle);
        PULL(DWORD, dwIssueFlags);
        const auto pQuery = findOrNull(gpD3DQuery, pHandle);
        // A query whose (async) create failed has no server object (counted at the create).
        const HRESULT hresult = (pQuery != nullptr) ? pQuery->Issue(dwIssueFlags) : D3DERR_INVALIDCALL;
        SEND_OPTIONAL_SERVER_RESPONSE(hresult, currentUID);
        break;
      }
      case IDirect3DQuery9_GetData:
      {
        GET_HND(pHandle);
        PULL(DWORD, dwSize);
        PULL(DWORD, dwGetDataFlags);
        const auto pQuery = findOrNull(gpD3DQuery, pHandle);
        // Games poll queries every frame, so the zero-filled result buffer keeps its storage between calls.
        static thread_local std::vector<uint8_t> data;
        data.assign(dwSize, 0);
        void* pData = dwSize > 0 ? data.data() : nullptr;
        const HRESULT hresult = (pQuery != nullptr) ? pQuery->GetData(pData, dwSize, dwGetDataFlags) : D3DERR_INVALIDCALL;

        if (Commands::IsAsyncResult(rpcHeader.flags)) {
          // No response. Write the answer to the client's slot, then publish the request's sequence number.
          PULL_U(slotIndex);
          PULL_U(requestSeq);
          auto* pQueryBlock = bridge_util::QueryResults::block();
          if (pQueryBlock != nullptr && slotIndex < bridge_util::QuerySharedBlock::kMaxSlots) {
            bridge_util::QueryResultSlot& slot = pQueryBlock->slots[slotIndex];
            const uint32_t size = std::min<uint32_t>(dwSize, bridge_util::QueryResultSlot::kMaxDataSize);
            slot.hresult = (int32_t) hresult;
            slot.size = size;
            if (hresult == S_OK && size > 0) {
              memcpy(slot.data, pData, size);
            }
            slot.answeredSeq.store(requestSeq, std::memory_order_release);
          }
          break;
        }

        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(hresult);
        if (SUCCEEDED(hresult) && dwSize > 0) {
          if (auto* blobPacketPtr = c.begin_data_blob(dwSize)) {
            memcpy(blobPacketPtr, pData, dwSize);
            c.end_data_blob();
          }
        }
        break;
      }

      /*
       * Other commands
       */
      case Bridge_DebugMessage:
      {
        PULL_U(i);
        const int length = DeviceBridge::getReaderChannel().data->peek();
        void* text = nullptr;
        const int size = DeviceBridge::get_data(&text);
        std::stringstream ss;
        ss << "DebugMessage. i = " << i << ", length = " << length << " = " << size << ", text = '" << (char*) text << "'";
        Logger::info(ss.str().c_str());
        break;
      }
      case Bridge_Terminate:
      {
        done = true;
        break;
      }
      case Bridge_SharedHeap_AddSeg:
      {
        GET_HDR_VAL(_segmentSize);
        const uint32_t segmentSize = (uint32_t) _segmentSize;
        SharedHeap::addNewHeapSegment(segmentSize);
        break;
      }
      case Bridge_SharedHeap_Alloc:
      {
        GET_HDR_VAL(_allocId);
        const auto allocId = (SharedHeap::AllocId) _allocId;
        PULL_U(chunkId);
        SharedHeap::allocate(allocId, chunkId);
        break;
      }
      case Bridge_SharedHeap_Dealloc:
      {
        GET_HDR_VAL(_allocId);
        const auto allocId = (SharedHeap::AllocId) _allocId;
        SharedHeap::deallocate(allocId);
        break;
      }
      case Bridge_UnlinkResource:
      {
        GET_HND(pHandle);
        gpD3DResources.erase(pHandle);
        break;
      }
      case Bridge_UnlinkVolumeResource:
      {
        GET_HND(pHandle);
        gpD3DVolumes.erase(pHandle);
        break;
      }
      /*
       * BridgeApi commands
       */
      case RemixApi_CreateMaterial:
      {
        MaterialExtensions exts;
        serialize::MaterialInfo matInfo;
        pullMaterialInfo("RemixApi_CreateMaterial", matInfo, exts);

        auto bridgeHandle = DeviceBridge::get_data();
        remixapi_MaterialHandle remixApiHandle = nullptr;
        if(remixapi::g_remix.CreateMaterial(&matInfo, &remixApiHandle) == REMIXAPI_ERROR_CODE_SUCCESS) {
          MaterialHandle(bridgeHandle, remixApiHandle);
        } else {
          Logger::err("[RemixApi_CreateMaterial] Remix API call failed!");
        }
        
        break;
      }

      case RemixApi_DestroyMaterial:
      {
        MaterialHandle handle(DeviceBridge::get_data());
        if(handle.isValid()) {
          remixapi::g_remix.DestroyMaterial(handle);
          handle.invalidate();
        } else {
          Logger::err("[RemixApi_DestroyMaterial] Invalid material handle!" );
        }
        break;
      }

      case RemixApi_CreateTexture:
      {
        // Plain words, as the client sends them (cl/remix_api.cpp remixapi_CreateTexture); the 64-bit hash as lo / hi.
        PULL(remixapi_StructType, sType);
        PULL_U(hashLo);
        PULL_U(hashHi);
        const uint64_t hash = (uint64_t(hashHi) << 32) | uint64_t(hashLo);
        PULL(uint32_t, width);
        PULL(uint32_t, height);
        PULL(uint32_t, depth);
        PULL(uint32_t, mipLevels);
        PULL(remixapi_Format, format);
        PULL(uint32_t, dataSize);
        // remixapi_TextureInfoHostImportEXT, all zero when the client chained none.
        PULL(uint32_t, hostEncoding);
        PULL(uint32_t, hostVkFormat);
        PULL(uint32_t, hostFlags);
        void* data = nullptr;
        PULL_DATA(dataSize, data);
        const auto bridgeHandle = DeviceBridge::get_data();

        remixapi_TextureInfo info = {};
        info.sType     = sType;
        info.hash      = hash;
        info.width     = width;
        info.height    = height;
        info.depth     = depth;
        info.mipLevels = mipLevels;
        info.format    = format;
        info.data      = data;
        info.dataSize  = dataSize;
        remixapi_TextureInfoHostImportEXT hostImport = {};
        if (hostEncoding != 0 || hostVkFormat != 0 || hostFlags != 0) {
          hostImport.sType    = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT;
          hostImport.encoding = hostEncoding;
          hostImport.vkFormat = hostVkFormat;
          hostImport.flags    = hostFlags;
          info.pNext          = &hostImport;
        }

        remixapi_TextureHandle remixApiHandle = nullptr;
        if (info.sType == REMIXAPI_STRUCT_TYPE_TEXTURE_INFO &&
            remixapi::g_remix.CreateTexture &&
            remixapi::g_remix.CreateTexture(&info, &remixApiHandle) == REMIXAPI_ERROR_CODE_SUCCESS) {
          TextureHandle(bridgeHandle, remixApiHandle);
        } else {
          Logger::err("[RemixApi_CreateTexture] Remix API call failed!");
        }
        break;
      }

      case RemixApi_DestroyTexture:
      {
        TextureHandle handle(DeviceBridge::get_data());
        if (handle.isValid() && remixapi::g_remix.DestroyTexture) {
          remixapi::g_remix.DestroyTexture(handle);
          handle.invalidate();
        } else {
          Logger::err("[RemixApi_DestroyTexture] Invalid texture handle!");
        }
        break;
      }

      case RemixApi_CreateMesh:
      {
        const auto meshInfoSType = remixapi::pullSType();
        assert(meshInfoSType == REMIXAPI_STRUCT_TYPE_MESH_INFO);
        serialize::MeshInfo meshInfo;
        deserializeFromQueue(meshInfo);
        meshInfo.pNext = nullptr;
        
        for(size_t iSurf = 0; iSurf < meshInfo.surfaces_count; ++iSurf) {
          // If we don't const_cast, we'd have to copy the entire
          // remixapi_MeshInfo::surfaces_values array in order to get around
          // the remixapi_MeshInfo's member const qualifier and reassign
          // remixapi_MeshInfoSurfaceTriangles::material.
          auto& surf = const_cast<remixapi_MeshInfoSurfaceTriangles&>(meshInfo.surfaces_values[iSurf]);
          MaterialHandle matHandle(surf.material);
          surf.material = matHandle;
        }

        VNextChain chain;
        pullVNextChain("RemixApi_CreateMesh", &getInfoProto(meshInfo), chain);

        auto bridgeHandle = DeviceBridge::get_data();
        remixapi_MeshHandle remixApiHandle = nullptr;
        if(remixapi::g_remix.CreateMesh(&meshInfo, &remixApiHandle) == REMIXAPI_ERROR_CODE_SUCCESS) {
          MeshHandle handle(bridgeHandle, remixApiHandle);
        } else {
          Logger::err("[RemixApi_CreateMesh] Remix API call failed!");
        }

        break;
      }

      case RemixApi_DestroyMesh:
      {
        MeshHandle handle(DeviceBridge::get_data());
        if(handle.isValid()) {
          remixapi::g_remix.DestroyMesh(handle);
          handle.invalidate();
        } else {
          Logger::err("[RemixApi_DestroyMesh] Invalid mesh handle!" );
        }
        break;
      }

      case RemixApi_DrawInstance:
      {
        PulledInstance instance;
        pullInstanceInfo("RemixApi_DrawInstance", instance);

        if(remixapi::g_remix.DrawInstance(&instance.info) != REMIXAPI_ERROR_CODE_SUCCESS) {
          Logger::err("[RemixApi_DrawInstance] Remix API call failed!");
        }

        break;
      }

      case RemixApi_CreateRetainedInstances:
      {
        const uint64_t firstHandle = pullU64();
        const uint32_t count = DeviceBridge::get_data();
        // The infos point into the pulled instances, so each one keeps its address.
        std::vector<std::unique_ptr<PulledInstance>> pulled;
        std::vector<remixapi_InstanceInfo> infos;
        std::vector<uint64_t> clientHandles;
        for (uint32_t i = 0; i < count; ++i) {
          pulled.push_back(std::make_unique<PulledInstance>());
          pullInstanceInfo("RemixApi_CreateRetainedInstances", *pulled.back());
          // The runtime creates nothing when one info is invalid, so an instance without a mesh is left out.
          if (pulled.back()->meshValid) {
            infos.push_back(static_cast<const remixapi_InstanceInfo&>(pulled.back()->info));
            clientHandles.push_back(firstHandle + i);
          }
        }
        const auto fn = remixapi::runtimeExport<PFN_remixapi_CreateRetainedInstances>("remixapi_CreateRetainedInstances");
        if (infos.empty() || fn == nullptr) {
          break;
        }
        std::vector<uint64_t> runtimeHandles(infos.size(), 0);
        const remixapi_ErrorCode result = fn(infos.data(), static_cast<uint32_t>(infos.size()), runtimeHandles.data());
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          Logger::err(format_string("[RemixApi_CreateRetainedInstances] Remix API call failed with %d.", result));
          break;
        }
        for (size_t i = 0; i < runtimeHandles.size(); ++i) {
          gRetainedHandles[clientHandles[i]] = runtimeHandles[i];
        }
        break;
      }

      case RemixApi_UpdateRetainedInstance:
      {
        const uint64_t handle = mapRetained(pullU64());
        PulledInstance instance;
        pullInstanceInfo("RemixApi_UpdateRetainedInstance", instance);
        const auto fn = remixapi::runtimeExport<PFN_remixapi_UpdateRetainedInstance>("remixapi_UpdateRetainedInstance");
        if (handle == 0 || !instance.meshValid || fn == nullptr) {
          break;
        }
        const remixapi_ErrorCode result = fn(handle, &instance.info);
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          Logger::err(format_string("[RemixApi_UpdateRetainedInstance] Remix API call failed with %d.", result));
        }
        break;
      }

      case RemixApi_UpdateRetainedInstances:
      {
        const uint32_t count = DeviceBridge::get_data();
        void* pUpdates = nullptr;
        const uint32_t size = DeviceBridge::get_data(&pUpdates);
        if (pUpdates == nullptr || size != count * sizeof(remixapi_RetainedInstanceUpdate)) {
          Logger::err("[RemixApi_UpdateRetainedInstances] The updates do not have the size of their count.");
          break;
        }
        std::vector<remixapi_RetainedInstanceUpdate> updates(count);
        memcpy(updates.data(), pUpdates, size);
        // The runtime applies nothing when one handle is unknown, so the unknown ones are left out.
        for (auto& update : updates) {
          update.handle = mapRetained(update.handle);
        }
        updates.erase(std::remove_if(updates.begin(), updates.end(),
                                     [](const remixapi_RetainedInstanceUpdate& update) { return update.handle == 0; }),
                      updates.end());
        const auto fn = remixapi::runtimeExport<PFN_remixapi_UpdateRetainedInstances>("remixapi_UpdateRetainedInstances");
        if (updates.empty() || fn == nullptr) {
          break;
        }
        const remixapi_ErrorCode result = fn(updates.data(), static_cast<uint32_t>(updates.size()));
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          Logger::err(format_string("[RemixApi_UpdateRetainedInstances] Remix API call failed with %d.", result));
        }
        break;
      }

      case RemixApi_DestroyRetainedInstances:
      {
        const uint32_t count = DeviceBridge::get_data();
        void* pHandles = nullptr;
        const uint32_t size = DeviceBridge::get_data(&pHandles);
        if (pHandles == nullptr || size != count * sizeof(uint64_t)) {
          Logger::err("[RemixApi_DestroyRetainedInstances] The handles do not have the size of their count.");
          break;
        }
        std::vector<uint64_t> clientHandles(count);
        memcpy(clientHandles.data(), pHandles, size);
        std::vector<uint64_t> runtimeHandles;
        for (const uint64_t clientHandle : clientHandles) {
          const auto found = gRetainedHandles.find(clientHandle);
          if (found != gRetainedHandles.end()) {
            runtimeHandles.push_back(found->second);
            gRetainedHandles.erase(found);
          }
        }
        const auto fn = remixapi::runtimeExport<PFN_remixapi_DestroyRetainedInstances>("remixapi_DestroyRetainedInstances");
        if (runtimeHandles.empty() || fn == nullptr) {
          break;
        }
        const remixapi_ErrorCode result = fn(runtimeHandles.data(), static_cast<uint32_t>(runtimeHandles.size()));
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          Logger::err(format_string("[RemixApi_DestroyRetainedInstances] Remix API call failed with %d.", result));
        }
        break;
      }

      case RemixApi_DrawRetainedInstances:
      {
        void* pOrigin = nullptr;
        const uint32_t size = DeviceBridge::get_data(&pOrigin);
        float sceneOrigin[3] = {};
        const bool hasOrigin = pOrigin != nullptr && size == sizeof(sceneOrigin);
        if (hasOrigin) {
          memcpy(sceneOrigin, pOrigin, sizeof(sceneOrigin));
        }
        if (const auto fn = remixapi::runtimeExport<PFN_remixapi_DrawRetainedInstances>("remixapi_DrawRetainedInstances")) {
          const remixapi_ErrorCode result = fn(hasOrigin ? sceneOrigin : nullptr);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_DrawRetainedInstances] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_RegisterHostSetting:
      {
        const uint32_t clientHandle = DeviceBridge::get_data();
        const uint32_t type = DeviceBridge::get_data();
        const uint32_t flags = DeviceBridge::get_data();
        double values[5] = {};
        void* pValues = nullptr;
        if (DeviceBridge::get_data(&pValues) == sizeof(values) && pValues != nullptr) {
          memcpy(values, pValues, sizeof(values));
        }
        const std::string key = pullString();
        const std::string label = pullString();
        const std::string section = pullString();
        const std::string tooltip = pullString();
        const uint32_t enumCount = DeviceBridge::get_data();
        std::vector<std::string> labels;
        for (uint32_t i = 0; i < enumCount; ++i) {
          labels.push_back(pullString());
        }
        std::vector<const char*> labelPointers;
        for (const auto& enumLabel : labels) {
          labelPointers.push_back(enumLabel.c_str());
        }

        remixapi_HostSettingInfo info = {};
        info.structSize = sizeof(info);
        info.key = key.c_str();
        info.label = label.empty() ? nullptr : label.c_str();
        info.section = section.empty() ? nullptr : section.c_str();
        info.tooltip = tooltip.empty() ? nullptr : tooltip.c_str();
        info.type = static_cast<remixapi_HostSettingType>(type);
        info.flags = flags;
        info.minValue = values[0];
        info.maxValue = values[1];
        info.step = values[2];
        info.defaultValue = values[3];
        info.currentValue = values[4];
        info.enumLabels = labelPointers.empty() ? nullptr : labelPointers.data();
        info.enumCount = enumCount;

        if (const auto fn = remixapi::runtimeExport<PFN_remixapi_RegisterHostSetting>("remixapi_RegisterHostSetting")) {
          remixapi_HostSettingHandle runtimeHandle = 0;
          const remixapi_ErrorCode result = fn(&info, &runtimeHandle);
          if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
            gHostSettingHandles[clientHandle] = runtimeHandle;
          } else {
            Logger::err(format_string("[RemixApi_RegisterHostSetting] Remix API call failed with %d for %s.", result, key.c_str()));
          }
        }
        break;
      }

      case RemixApi_SetHostSettingValue:
      {
        const uint32_t clientHandle = DeviceBridge::get_data();
        void* pValue = nullptr;
        const uint32_t size = DeviceBridge::get_data(&pValue);
        const auto found = gHostSettingHandles.find(clientHandle);
        const auto fn = remixapi::runtimeExport<PFN_remixapi_SetHostSettingValue>("remixapi_SetHostSettingValue");
        if (fn != nullptr && found != gHostSettingHandles.end() && pValue != nullptr && size == sizeof(double)) {
          double value = 0.0;
          memcpy(&value, pValue, sizeof(value));
          fn(found->second, value);
        }
        break;
      }

      case RemixApi_ClearHostSettings:
      {
        if (const auto fn = remixapi::runtimeExport<PFN_remixapi_ClearHostSettings>("remixapi_ClearHostSettings")) {
          fn();
        }
        gHostSettingHandles.clear();
        break;
      }

      case RemixApi_PollHostSettings:
      {
        const uint64_t lastGeneration = pullU64();
        const uint32_t count = DeviceBridge::get_data();
        void* pHandles = nullptr;
        const uint32_t handlesSize = DeviceBridge::get_data(&pHandles);
        gHostSettingsPolled = true;

        const auto generationFn = remixapi::runtimeExport<PFN_remixapi_GetHostSettingsGeneration>("remixapi_GetHostSettingsGeneration");
        const auto valueFn = remixapi::runtimeExport<PFN_remixapi_GetHostSettingValue>("remixapi_GetHostSettingValue");
        const bool supported = generationFn != nullptr && valueFn != nullptr;
        const uint64_t generation = supported ? generationFn() : lastGeneration;
        std::vector<double> values;
        if (supported && generation != lastGeneration && count != 0 && pHandles != nullptr &&
            handlesSize == count * sizeof(uint32_t)) {
          // An unknown handle reads as NaN.
          values.assign(count, std::numeric_limits<double>::quiet_NaN());
          std::vector<uint32_t> clientHandles(count);
          memcpy(clientHandles.data(), pHandles, handlesSize);
          for (uint32_t i = 0; i < count; ++i) {
            const auto found = gHostSettingHandles.find(clientHandles[i]);
            double value = 0.0;
            if (found != gHostSettingHandles.end() && valueFn(found->second, &value) == REMIXAPI_ERROR_CODE_SUCCESS) {
              values[i] = value;
            }
          }
        }

        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(supported ? REMIXAPI_ERROR_CODE_SUCCESS : REMIXAPI_ERROR_CODE_GENERAL_FAILURE));
        c.send_data(static_cast<uint32_t>(generation & 0xFFFFFFFFull));
        c.send_data(static_cast<uint32_t>(generation >> 32));
        c.send_data(static_cast<uint32_t>(values.size() * sizeof(double)), values.empty() ? nullptr : values.data());
        break;
      }

      case RemixApi_CreateLight:
      {
        LightExtensions exts;
        memset(&exts, 0, sizeof(LightExtensions));
        serialize::LightInfo lightInfo;
        pullLightInfo("RemixApi_CreateLight", lightInfo, exts);

        auto bridgeHandle = DeviceBridge::get_data();
        remixapi_LightHandle lightHandle = nullptr;
        if(remixapi::g_remix.CreateLight(&lightInfo, &lightHandle) == REMIXAPI_ERROR_CODE_SUCCESS) {
          LightHandle handle(bridgeHandle, lightHandle);
        } else {
          Logger::err("[RemixApi_CreateLight] Remix API call failed!");
        }
        
        break;
      }

      case RemixApi_DestroyLight:
      {
        LightHandle handle(DeviceBridge::get_data());
        if(handle.isValid()) {
          remixapi::g_remix.DestroyLight(handle);
          handle.invalidate();
        } else {
          Logger::err("[RemixApi_DestroyLight] Invalid light handle!" );
        }
        break;
      }

      case RemixApi_DrawLightInstance:
      {
        LightHandle handle(DeviceBridge::get_data());
        if(handle.isValid()) {
          remixapi::g_remix.DrawLightInstance(handle);
        } else {
          Logger::err("[RemixApi_DrawLightInstance] Invalid light handle!" );
        }
        break;
      }

      case RemixApi_SetupCamera:
      {
        // Read exactly what the client's remixapi_SetupCamera wrote, whatever is used of it.
        remixapi_CameraInfo info = {};
        info.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO;
        info.type = static_cast<remixapi_CameraType>(DeviceBridge::get_data());
        float* view = nullptr;
        const uint32_t viewLen = DeviceBridge::get_data((void**) &view);
        float* projection = nullptr;
        const uint32_t projectionLen = DeviceBridge::get_data((void**) &projection);
        const uint32_t hasParams = DeviceBridge::get_data();
        float* paramValues = nullptr;
        const uint32_t paramLen = DeviceBridge::get_data((void**) &paramValues);
        const uint32_t hasEvents = DeviceBridge::get_data();
        const uint32_t eventFlags = DeviceBridge::get_data();
        float* originShift = nullptr;
        const uint32_t originShiftLen = DeviceBridge::get_data((void**) &originShift);

        if (!view || viewLen != sizeof(info.view) || !projection || projectionLen != sizeof(info.projection)) {
          Logger::err("[RemixApi_SetupCamera] Malformed camera matrices; call dropped.");
          break;
        }
        memcpy(&info.view[0][0], view, sizeof(info.view));
        memcpy(&info.projection[0][0], projection, sizeof(info.projection));

        void** tail = &info.pNext;
        remixapi_CameraInfoParameterizedEXT params = {};
        if (hasParams && paramValues && paramLen == 16 * sizeof(float)) {
          params.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT;
          remixapi_Float3D* const vecs[4] = { &params.position, &params.forward, &params.up, &params.right };
          for (int i = 0; i < 4; ++i) {
            *vecs[i] = remixapi_Float3D { paramValues[i * 3 + 0], paramValues[i * 3 + 1], paramValues[i * 3 + 2] };
          }
          params.fovYInDegrees = paramValues[12];
          params.aspect = paramValues[13];
          params.nearPlane = paramValues[14];
          params.farPlane = paramValues[15];
          *tail = &params;
          tail = &params.pNext;
        }
        remixapi_CameraInfoFrameEventsEXT events = {};
        if (hasEvents && originShift && originShiftLen == 3 * sizeof(float)) {
          events.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT;
          events.flags = eventFlags;
          events.originShift = remixapi_Float3D { originShift[0], originShift[1], originShift[2] };
          *tail = &events;
          tail = &events.pNext;
        }

        if (!remixapi::g_remix.SetupCamera) {
          static bool s_warned = false;
          if (!s_warned) {
            s_warned = true;
            Logger::err("[RemixApi_SetupCamera] SetupCamera function pointer is null in g_remix; calls dropped.");
          }
          break;
        }
        const remixapi_ErrorCode result = remixapi::g_remix.SetupCamera(&info);
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          static uint32_t s_failures = 0;
          if (s_failures++ < 8) {
            Logger::err(format_string("[RemixApi_SetupCamera] Remix API call failed (error %d)!", static_cast<int>(result)));
          }
        }
        break;
      }

      case RemixApi_SetCameraMediumMaterial:
      {
        const uint32_t uid = DeviceBridge::get_data();
        remixapi_CameraMediumInfo info = {};
        info.sType = REMIXAPI_STRUCT_TYPE_CAMERA_MEDIUM_INFO;
        if (uid != 0) {
          // An unknown handle (its CreateMaterial failed, or it was destroyed) is dropped
          // rather than sent as null, which would clear the medium.
          const auto it = MaterialHandle::s_handleMap.find(uid);
          if (it == MaterialHandle::s_handleMap.cend()) {
            Logger::err("[RemixApi_SetCameraMediumMaterial] Invalid material handle!");
            break;
          }
          info.medium = it->second;
        }
        if (!remixapi::g_remix.SetCameraMediumMaterial) {
          static bool s_warned = false;
          if (!s_warned) {
            s_warned = true;
            Logger::err("[RemixApi_SetCameraMediumMaterial] SetCameraMediumMaterial function pointer is null in g_remix; calls dropped.");
          }
          break;
        }
        const remixapi_ErrorCode result = remixapi::g_remix.SetCameraMediumMaterial(&info);
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          static uint32_t s_failures = 0;
          if (s_failures++ < 8) {
            Logger::err(format_string("[RemixApi_SetCameraMediumMaterial] Remix API call failed (error %d)!", static_cast<int>(result)));
          }
        }
        break;
      }

      case RemixApi_UpdateLightDefinition:
      {
        LightExtensions exts;
        memset(&exts, 0, sizeof(LightExtensions));
        serialize::LightInfo lightInfo;
        pullLightInfo("RemixApi_UpdateLightDefinition", lightInfo, exts);
        LightHandle handle(DeviceBridge::get_data());
        if (!handle.isValid()) {
          Logger::err("[RemixApi_UpdateLightDefinition] Invalid light handle!");
        } else if (!remixapi::g_remix.UpdateLightDefinition) {
          Logger::err("[RemixApi_UpdateLightDefinition] The runtime has no UpdateLightDefinition.");
        } else {
          const remixapi_ErrorCode result = remixapi::g_remix.UpdateLightDefinition(handle, &lightInfo);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_UpdateLightDefinition] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_AutoInstancePersistentLights:
      {
        if (remixapi::g_remix.AutoInstancePersistentLights) {
          const remixapi_ErrorCode result = remixapi::g_remix.AutoInstancePersistentLights();
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_AutoInstancePersistentLights] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_SetConfigVariable:
      {
        void* var_ptr = nullptr;
        const uint32_t var_size = DeviceBridge::get_data(&var_ptr);
        std::string var_str((const char*) var_ptr, var_size);

        void* value_ptr = nullptr;
        const uint32_t value_size = DeviceBridge::get_data(&value_ptr);
        std::string value_str((const char*) value_ptr, value_size);

        remixapi::g_remix.SetConfigVariable(var_str.c_str(), value_str.c_str());
        break;
      }

      case RemixApi_SetColorGradePreset:
      {
        void* namePtr = nullptr;
        const uint32_t nameSize = DeviceBridge::get_data(&namePtr);
        const std::string name((const char*) namePtr, strnlen((const char*) namePtr, nameSize));
        void* secondsPtr = nullptr;
        DeviceBridge::get_data(&secondsPtr);
        const float seconds = *(const float*) secondsPtr;

        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        if (const auto fn = remixapi::runtimeExport<PFN_remixapi_SetColorGradePreset>("remixapi_SetColorGradePreset")) {
          result = fn(name.c_str(), seconds);
        }
        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(result));
        break;
      }

      case RemixApi_SetColorGrade:
      {
        void* fieldsPtr = nullptr;
        const uint32_t fieldsSize = DeviceBridge::get_data(&fieldsPtr);
        void* secondsPtr = nullptr;
        DeviceBridge::get_data(&secondsPtr);
        const float seconds = *(const float*) secondsPtr;
        if (fieldsSize == sizeof(float) * 16) {
          const remixapi_ColorGradeEXT grade = remixapi::colorGradeFromFields((const float*) fieldsPtr);
          if (const auto fn = remixapi::runtimeExport<PFN_remixapi_SetColorGrade>("remixapi_SetColorGrade")) {
            fn(&grade, seconds);
          }
        }
        break;
      }

      case RemixApi_MixColorGradePresets:
      {
        void* aPtr = nullptr;
        const uint32_t aSize = DeviceBridge::get_data(&aPtr);
        const std::string nameA((const char*) aPtr, strnlen((const char*) aPtr, aSize));
        void* bPtr = nullptr;
        const uint32_t bSize = DeviceBridge::get_data(&bPtr);
        const std::string nameB((const char*) bPtr, strnlen((const char*) bPtr, bSize));
        void* weightPtr = nullptr;
        DeviceBridge::get_data(&weightPtr);
        const float weight = *(const float*) weightPtr;

        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        if (const auto fn = remixapi::runtimeExport<PFN_remixapi_MixColorGradePresets>("remixapi_MixColorGradePresets")) {
          result = fn(nameA.c_str(), nameB.c_str(), weight);
        }
        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(result));
        break;
      }

      case RemixApi_GetColorGrade:
      {
        remixapi_ColorGradeEXT grade = {};
        grade.sType = REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT;
        grade.version = REMIXAPI_COLOR_GRADE_VERSION;
        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        if (const auto fn = remixapi::runtimeExport<PFN_remixapi_GetColorGrade>("remixapi_GetColorGrade")) {
          result = fn(&grade);
        }
        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(result));
        if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
          float fields[16];
          memcpy(fields, grade.matrix, sizeof(float) * 9);
          memcpy(fields + 9, grade.balance, sizeof(float) * 3);
          fields[12] = grade.saturation;
          fields[13] = grade.contrast;
          fields[14] = grade.anchor;
          fields[15] = grade.shoulder;
          c.send_data(sizeof(fields), fields);
        }
        break;
      }

      case RemixApi_SaveColorGradePreset:
      {
        void* namePtr = nullptr;
        const uint32_t nameSize = DeviceBridge::get_data(&namePtr);
        const std::string name((const char*) namePtr, strnlen((const char*) namePtr, nameSize));
        void* fieldsPtr = nullptr;
        const uint32_t fieldsSize = DeviceBridge::get_data(&fieldsPtr);

        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        if (fieldsSize == sizeof(float) * 16) {
          const remixapi_ColorGradeEXT grade = remixapi::colorGradeFromFields((const float*) fieldsPtr);
          result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
          if (const auto fn = remixapi::runtimeExport<PFN_remixapi_SaveColorGradePreset>("remixapi_SaveColorGradePreset")) {
            result = fn(name.c_str(), &grade);
          }
        }
        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(result));
        break;
      }

      case RemixApi_UpdateMaterial:
      {
        MaterialHandle handle(DeviceBridge::get_data());
        MaterialExtensions exts;
        serialize::MaterialInfo matInfo;
        pullMaterialInfo("RemixApi_UpdateMaterial", matInfo, exts);
        // The handle names the material. The client cannot know the runtime's handle, which a hash would have to equal.
        matInfo.hash = 0;

        const auto fn = remixapi::runtimeExport<PFN_remixapi_UpdateMaterial>("remixapi_UpdateMaterial");
        if (!handle.isValid()) {
          Logger::err("[RemixApi_UpdateMaterial] Invalid material handle!");
        } else if (fn == nullptr) {
          ONCE(Logger::err("[RemixApi_UpdateMaterial] The runtime has no UpdateMaterial."));
        } else {
          const remixapi_ErrorCode result = fn(handle, &matInfo);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_UpdateMaterial] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_UpdateTexture:
      {
        PULL_U(count);
        std::vector<remixapi_TextureUpdateInfo> updates(count);
        std::vector<std::vector<remixapi_TextureUpdateRect>> rects(count);
        bool valid = true;
        for (uint32_t i = 0; i < count; ++i) {
          TextureHandle handle(DeviceBridge::get_data());
          const bool known = handle.isValid();
          valid = valid && known;
          rects[i].resize(DeviceBridge::get_data());
          for (remixapi_TextureUpdateRect& rect : rects[i]) {
            rect.x = DeviceBridge::get_data();
            rect.y = DeviceBridge::get_data();
            rect.width = DeviceBridge::get_data();
            rect.height = DeviceBridge::get_data();
            rect.rowPitch = DeviceBridge::get_data();
            void* pPixels = nullptr;
            const uint32_t size = DeviceBridge::get_data(&pPixels);
            rect.pixels = pPixels;
            valid = valid && pPixels != nullptr && size == uint64_t(rect.rowPitch) * rect.height;
          }
          updates[i].texture = known ? static_cast<remixapi_TextureHandle>(handle) : nullptr;
          updates[i].rects_values = rects[i].data();
          updates[i].rects_count = static_cast<uint32_t>(rects[i].size());
        }

        const auto fn = remixapi::runtimeExport<PFN_remixapi_UpdateTexture>("remixapi_UpdateTexture");
        if (!valid) {
          Logger::err("[RemixApi_UpdateTexture] Invalid texture handle or pixels! The whole batch is dropped.");
        } else if (fn == nullptr) {
          ONCE(Logger::err("[RemixApi_UpdateTexture] The runtime has no UpdateTexture."));
        } else {
          const remixapi_ErrorCode result = fn(updates.data(), count);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_UpdateTexture] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_CreateConfigLayer:
      {
        void* pPath = nullptr;
        const uint32_t pathSize = DeviceBridge::get_data(&pPath);
        const std::wstring path = pathSize != 0 && pPath != nullptr
          ? std::wstring(static_cast<const wchar_t*>(pPath), pathSize / sizeof(wchar_t))
          : std::wstring();
        PULL_U(valueCount);
        std::string layerName;
        std::vector<std::string> texts;
        std::vector<remixapi_ConfigLayerValue> values(valueCount);
        if (valueCount != 0) {
          layerName = pullString();
          for (uint32_t i = 0; i < valueCount * 2; ++i) {
            texts.push_back(pullString());
          }
          for (uint32_t i = 0; i < valueCount; ++i) {
            values[i] = { texts[i * 2].c_str(), texts[i * 2 + 1].c_str() };
          }
        }
        remixapi_ConfigLayerInfoEXT info = {};
        info.sType = REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT;
        info.confPath = path.empty() ? nullptr : path.c_str();
        info.values_values = valueCount != 0 ? values.data() : nullptr;
        info.values_count = valueCount;
        info.layerName = valueCount != 0 ? layerName.c_str() : nullptr;
        info.priority = DeviceBridge::get_data();
        void* pStrength = nullptr;
        DeviceBridge::get_data(&pStrength);
        void* pThreshold = nullptr;
        DeviceBridge::get_data(&pThreshold);

        uint64_t handle = 0;
        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        const auto fn = remixapi::runtimeExport<PFN_remixapi_CreateConfigLayer>("remixapi_CreateConfigLayer");
        if (fn != nullptr && pStrength != nullptr && pThreshold != nullptr) {
          memcpy(&info.initialStrength, pStrength, sizeof(float));
          memcpy(&info.initialThreshold, pThreshold, sizeof(float));
          result = fn(&info, &handle);
        }
        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(result));
        c.send_many(static_cast<uint32_t>(handle & 0xFFFFFFFFull), static_cast<uint32_t>(handle >> 32));
        break;
      }

      case RemixApi_SetConfigLayerBlends:
      {
        PULL_U(count);
        void* pBlends = nullptr;
        const uint32_t size = DeviceBridge::get_data(&pBlends);
        const auto fn = remixapi::runtimeExport<PFN_remixapi_SetConfigLayerBlends>("remixapi_SetConfigLayerBlends");
        if (fn != nullptr && pBlends != nullptr && size == count * sizeof(remixapi_ConfigLayerBlend)) {
          std::vector<remixapi_ConfigLayerBlend> blends(count);
          memcpy(blends.data(), pBlends, size);
          const remixapi_ErrorCode result = fn(blends.data(), count);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_SetConfigLayerBlends] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_DestroyConfigLayer:
      {
        const uint64_t handle = pullU64();
        if (const auto fn = remixapi::runtimeExport<PFN_remixapi_DestroyConfigLayer>("remixapi_DestroyConfigLayer")) {
          const remixapi_ErrorCode result = fn(handle);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_DestroyConfigLayer] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_GetConfigValue:
      {
        const std::string key = pullString();
        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        std::vector<char> value;
        if (const auto fn = remixapi::runtimeExport<PFN_remixapi_GetConfigValue>("remixapi_GetConfigValue")) {
          uint32_t size = 0;
          result = fn(key.c_str(), nullptr, &size);
          // The value can grow between the two calls, because the render thread resolves options.
          while (result == REMIXAPI_ERROR_CODE_SUCCESS || result == REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL) {
            value.resize(size);
            result = fn(key.c_str(), value.data(), &size);
            if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
              value.resize(size);
              break;
            }
          }
        }
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          value.clear();
        }
        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(result));
        c.send_data(static_cast<uint32_t>(value.size()), value.data());
        break;
      }

      case RemixApi_CreateBufferFromData:
      {
        const uint64_t id = pullU64();
        PULL_U(flags);
        PULL_U(size);
        void* pData = nullptr;
        const uint32_t dataSize = DeviceBridge::get_data(&pData);
        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        if (remixapi::g_remix.CreateBufferFromData && dataSize == size) {
          result = remixapi::g_remix.CreateBufferFromData(pData, size, id, flags);
        }
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          Logger::err(format_string("[RemixApi_CreateBufferFromData] Remix API call failed with %d.", result));
        }
        break;
      }

      case RemixApi_ImportD3D9Buffer:
      {
        GET_HND(pHandle);
        const uint64_t id = pullU64();
        PULL_U(flags);
        // The game's buffer object of this process, which the runtime resolves to its own buffer.
        IDirect3DResource9* const pResource = findOrNull(gpD3DResources, pHandle);
        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        if (pResource != nullptr && remixapi::g_remix.ImportD3D9Buffer) {
          result = remixapi::g_remix.ImportD3D9Buffer(pResource, id, flags);
        }
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          Logger::err(format_string("[RemixApi_ImportD3D9Buffer] Remix API call failed with %d.", result));
        }
        break;
      }

      case RemixApi_ReleaseBuffer:
      {
        const uint64_t id = pullU64();
        gHostBuffers.erase(id);
        if (remixapi::g_remix.ReleaseBuffer) {
          const remixapi_ErrorCode result = remixapi::g_remix.ReleaseBuffer(id);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_ReleaseBuffer] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_CreateHostBuffer:
      {
        const uint64_t id = pullU64();
        PULL_U(size);
        PULL_U(flags);
        void* pMapped = nullptr;
        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        if (remixapi::g_remix.CreateHostBuffer) {
          result = remixapi::g_remix.CreateHostBuffer(size, id, flags, &pMapped);
        }
        if (result == REMIXAPI_ERROR_CODE_SUCCESS && pMapped != nullptr) {
          gHostBuffers[id] = ServerHostBuffer { static_cast<uint8_t*>(pMapped), static_cast<uint32_t>(size) };
        } else {
          Logger::err(format_string("[RemixApi_CreateHostBuffer] Remix API call failed with %d.", result));
        }
        break;
      }

      case RemixApi_BufferWritten:
      {
        // The range's bytes are a block of the shared heap, which the client frees after this command, or an item of
        // the data channel. They go into the runtime's memory for the buffer, and the runtime copies them on.
        const uint64_t id = pullU64();
        PULL_U(offset);
        PULL_U(size);
        PULL_U(inSharedHeap);
        const uint8_t* pBytes = nullptr;
        if (inSharedHeap) {
          PULL_U(allocId);
          pBytes = SharedHeap::getBuf(allocId);
        } else {
          void* pData = nullptr;
          const uint32_t dataSize = DeviceBridge::get_data(&pData);
          pBytes = dataSize == size ? static_cast<const uint8_t*>(pData) : nullptr;
        }
        const auto found = gHostBuffers.find(id);
        if (found == gHostBuffers.end() || pBytes == nullptr || offset > found->second.size || size > found->second.size - offset ||
            !remixapi::g_remix.BufferWritten) {
          Logger::err("[RemixApi_BufferWritten] The buffer is not a live host buffer, or the range does not fit it.");
          break;
        }
        memcpy(found->second.mapped + offset, pBytes, size);
        const remixapi_ErrorCode result = remixapi::g_remix.BufferWritten(id, offset, size);
        if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
          Logger::err(format_string("[RemixApi_BufferWritten] Remix API call failed with %d.", result));
        }
        break;
      }

      case RemixApi_CreateMeshFromBuffers:
      {
        const auto descSType = remixapi::pullSType();
        assert(descSType == REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO);
        (void) descSType;
        serialize::MeshDescInfo desc;
        deserializeFromQueue(desc);
        desc.pNext = nullptr;
        VNextChain chain;
        pullVNextChain("RemixApi_CreateMeshFromBuffers", &getInfoProto(desc), chain);
        const auto bridgeHandle = DeviceBridge::get_data();

        // The submesh materials are the bridge's own handles.
        for (uint32_t i = 0; i < desc.submeshes_count; ++i) {
          auto& submesh = const_cast<remixapi_SubmeshDesc&>(desc.submeshes_values[i]);
          submesh.material = mapMaterial(submesh.material, "RemixApi_CreateMeshFromBuffers");
        }
        remixapi_MeshHandle remixApiHandle = nullptr;
        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        if (remixapi::g_remix.CreateMeshFromBuffers) {
          result = remixapi::g_remix.CreateMeshFromBuffers(&desc, &remixApiHandle);
        }
        if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
          MeshHandle(bridgeHandle, remixApiHandle);
        } else {
          Logger::err(format_string("[RemixApi_CreateMeshFromBuffers] Remix API call failed with %d.", result));
        }
        break;
      }

      case RemixApi_UpdateMeshFromBuffers:
      {
        const remixapi_MeshHandle clientMesh = reinterpret_cast<remixapi_MeshHandle>(static_cast<uintptr_t>(DeviceBridge::get_data()));
        const auto updateSType = remixapi::pullSType();
        assert(updateSType == REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO);
        (void) updateSType;
        serialize::MeshUpdateInfo update;
        deserializeFromQueue(update);
        update.pNext = nullptr;
        VNextChain chain;
        pullVNextChain("RemixApi_UpdateMeshFromBuffers", &getInfoProto(update), chain);
        const remixapi_MeshHandle mesh = mapMesh(clientMesh, "RemixApi_UpdateMeshFromBuffers");
        if (mesh != nullptr && remixapi::g_remix.UpdateMeshFromBuffers) {
          const remixapi_ErrorCode result = remixapi::g_remix.UpdateMeshFromBuffers(mesh, &update);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_UpdateMeshFromBuffers] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_SetSceneConventions:
      {
        const auto conventionsSType = remixapi::pullSType();
        assert(conventionsSType == REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO);
        (void) conventionsSType;
        serialize::SceneConventionsInfo conventions;
        deserializeFromQueue(conventions);
        conventions.pNext = nullptr;
        VNextChain chain;
        pullVNextChain("RemixApi_SetSceneConventions", &getInfoProto(conventions), chain);
        if (remixapi::g_remix.SetSceneConventions) {
          const remixapi_ErrorCode result = remixapi::g_remix.SetSceneConventions(&conventions);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_SetSceneConventions] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_DescribeInstances:
      {
        // Each description is copied out of its serializable, so the runtime gets them one after another.
        const uint32_t count = DeviceBridge::get_data();
        std::vector<remixapi_InstanceDescInfo> descs(count);
        std::vector<std::unique_ptr<VNextChain>> chains(count);
        for (uint32_t i = 0; i < count; ++i) {
          const auto descSType = remixapi::pullSType();
          assert(descSType == REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO);
          (void) descSType;
          serialize::InstanceDescInfo desc;
          deserializeFromQueue(desc);
          descs[i] = static_cast<const remixapi_InstanceDescInfo&>(desc);
          descs[i].pNext = nullptr;
          descs[i].mesh = mapMesh(descs[i].mesh, "RemixApi_DescribeInstances");
          chains[i] = std::make_unique<VNextChain>();
          pullVNextChain("RemixApi_DescribeInstances", reinterpret_cast<AnyInfoPrototype*>(&descs[i]), *chains[i]);
        }
        if (remixapi::g_remix.DescribeInstances) {
          const remixapi_ErrorCode result = remixapi::g_remix.DescribeInstances(descs.data(), count);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_DescribeInstances] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_UpdateInstances:
      {
        // One item holds the serialized updates one after another.
        const uint32_t count = DeviceBridge::get_data();
        void* pBlob = nullptr;
        const uint32_t blobSize = DeviceBridge::get_data(&pBlob);
        const uint32_t itemSize = serialize::InstanceUpdate::s_kSize;
        if (pBlob == nullptr || blobSize != uint64_t(itemSize) * count) {
          Logger::err("[RemixApi_UpdateInstances] The updates do not have the size of their count.");
          break;
        }
        std::vector<remixapi_InstanceUpdate> updates(count);
        for (uint32_t i = 0; i < count; ++i) {
          serialize::InstanceUpdate update(static_cast<uint8_t*>(pBlob) + size_t(itemSize) * i);
          update.deserialize();
          updates[i] = static_cast<const remixapi_InstanceUpdate&>(update);
          if ((updates[i].flags & REMIXAPI_INSTANCE_UPDATE_MATERIAL) != 0) {
            updates[i].material = mapMaterial(updates[i].material, "RemixApi_UpdateInstances");
          }
        }
        if (remixapi::g_remix.UpdateInstances) {
          const remixapi_ErrorCode result = remixapi::g_remix.UpdateInstances(updates.data(), count);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_UpdateInstances] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_DestroyInstances:
      {
        const uint32_t count = DeviceBridge::get_data();
        void* pIds = nullptr;
        const uint32_t idsSize = DeviceBridge::get_data(&pIds);
        if (pIds == nullptr || idsSize != uint64_t(sizeof(uint64_t)) * count) {
          Logger::err("[RemixApi_DestroyInstances] The ids do not have the size of their count.");
          break;
        }
        std::vector<uint64_t> ids(count);
        memcpy(ids.data(), pIds, idsSize);
        if (remixapi::g_remix.DestroyInstances) {
          const remixapi_ErrorCode result = remixapi::g_remix.DestroyInstances(ids.data(), count);
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_DestroyInstances] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_GetVramStats:
      {
        // The struct has the same layout on x86 and x64.
        static_assert(sizeof(remixapi_VramStats) == 96);
        remixapi_VramStats stats = {};
        const remixapi_ErrorCode result = remixapi::g_remix.GetVramStats
          ? remixapi::g_remix.GetVramStats(&stats)
          : REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(result));
        c.send_data(static_cast<uint32_t>(sizeof(stats)), &stats);
        break;
      }

      case RemixApi_ImportD3D9TextureVNext:
      {
        GET_HND(pHandle);
        const uint64_t hash = pullU64();
        PULL_U(encoding);
        PULL_U(flags);
        PULL_U(respond);
        const auto bridgeHandle = DeviceBridge::get_data();
        // The game's texture object of this process, which the runtime copies or samples in place.
        IDirect3DResource9* const pResource = findOrNull(gpD3DResources, pHandle);
        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        uint64_t textureHash = 0;
        remixapi_TextureHandle remixApiHandle = nullptr;
        if (pResource != nullptr && remixapi::g_remix.ImportD3D9TextureVNext) {
          result = remixapi::g_remix.ImportD3D9TextureVNext(pResource, hash, encoding, flags, &textureHash, &remixApiHandle);
        }
        if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
          TextureHandle(bridgeHandle, remixApiHandle);
        } else {
          Logger::err(format_string("[RemixApi_ImportD3D9TextureVNext] Remix API call failed with %d.", result));
        }
        if (respond) {
          ServerMessage c(Commands::Bridge_Response, currentUID);
          c.send_data(static_cast<uint32_t>(result));
          c.send_many(static_cast<uint32_t>(textureHash & 0xFFFFFFFFull), static_cast<uint32_t>(textureHash >> 32));
        }
        break;
      }

      case RemixApi_GetInitializationStatus:
      {
        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(remixapi::g_initStatus));
        break;
      }

      case RemixApi_CreateD3D9:
      {
        Logger::err("[RemixApi_CreateD3D9] Not yet supported. Device used by Remix API defaults to "
                                          "most recently created by client application.");
        break;
      }

      case RemixApi_RegisterDevice:
      {
        Logger::err("[RemixApi_RegisterDevice] Not yet supported. Device used by Remix API defaults to "
                                              "most recently created by client application.");
        break;
      }

      case RemixApi_SetGameValue:
      {
        void* key_ptr = nullptr;
        const uint32_t key_size = DeviceBridge::get_data(&key_ptr);
        std::string key_str((const char*) key_ptr, key_size);

        void* value_ptr = nullptr;
        const uint32_t value_size = DeviceBridge::get_data(&value_ptr);
        std::string value_str((const char*) value_ptr, value_size);

        if (!remixapi::g_remix.SetGameValue) {
          ONCE(Logger::err("[RemixApi_SetGameValue] The runtime has no SetGameValue."));
        } else {
          const remixapi_ErrorCode result = remixapi::g_remix.SetGameValue(key_str.c_str(), value_str.c_str());
          if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
            Logger::err(format_string("[RemixApi_SetGameValue] Remix API call failed with %d.", result));
          }
        }
        break;
      }

      case RemixApi_GetGameValue:
      {
        void* key_ptr = nullptr;
        const uint32_t key_size = DeviceBridge::get_data(&key_ptr);
        std::string key_str((const char*) key_ptr, key_size);
        const uint32_t in_buf_size = DeviceBridge::get_data();

        // Single GetGameValue call with a generous server-side buffer. The
        // earlier two-call pattern (size probe, then data fetch) had a TOCTOU
        // window: a concurrent SetGameValue between the two calls could have
        // grown the value, leaving the second call's allocation undersized and
        // either leaking uninit memory bytes to the client or desyncing the
        // bridge queue. GameStateStore values are short strings (preset
        // names, float strings) so kMaxValueSize easily covers all realistic
        // values; if a value somehow exceeds it the request is downgraded to
        // GENERAL_FAILURE and the client can re-poll.
        constexpr uint32_t kMaxValueSize = 4096;
        std::vector<char> buf(kMaxValueSize);

        remixapi_ErrorCode result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
        uint32_t actual_size = 0;

        if (remixapi::g_remix.GetGameValue) {
          result = remixapi::g_remix.GetGameValue(key_str.c_str(), buf.data(), kMaxValueSize, &actual_size);
          // Value larger than our internal buffer -- impl honored the contract
          // and left buf untouched. We have no bytes to forward; surface as
          // GENERAL_FAILURE rather than sending uninit memory or desyncing.
          if (result == REMIXAPI_ERROR_CODE_SUCCESS && actual_size > kMaxValueSize) {
            Logger::warn(format_string(
              "[RemixApi_GetGameValue] value size (%u) exceeds bridge buffer (%u); "
              "downgrading to GENERAL_FAILURE.", actual_size, kMaxValueSize));
            result = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
            actual_size = 0;
          }
        } else {
          Logger::err("[RemixApi_GetGameValue] GetGameValue function pointer is null in g_remix.");
        }

        ServerMessage c(Commands::Bridge_Response, currentUID);
        c.send_data(static_cast<uint32_t>(result));
        c.send_data(actual_size);
        if (result == REMIXAPI_ERROR_CODE_SUCCESS && actual_size > 0 && in_buf_size >= actual_size) {
          // Caller's buffer is large enough -- forward the value bytes.
          // buf contains the actual value bytes from the single call above.
          c.send_data(actual_size, buf.data());
        }
        break;
      }

      default:
        break;
      }
      };

      if (rpcHeader.command == Bridge_StatePacket) {
        // Records until the packet's end position: [setter command id][its arguments]
        while (gbBridgeRunning && DeviceBridge::get_data_pos() != rpcHeader.dataOffset) {
          PULL_U(recordCommand);
          const auto command = (Commands::D3D9Command) recordCommand;
          if (!Commands::IsBatchableState(command)) {
            // A record the server cannot decode would leave every later read out of step: stop the bridge.
            Logger::err(format_string("[Bridge] state packet holds a non-state command %u (%s); stopping the bridge.",
                                      (unsigned) recordCommand, Commands::toString(command).c_str()));
            gbBridgeRunning = false;
            break;
          }
          if (bridge_util::perf::enabled()) {
            bridge_util::perf::noteRecord((uint16_t) command);
          }
          dispatch(Header { command, 0, rpcHeader.dataOffset, rpcHeader.pHandle }, (uint32_t) currentUID);
        }
      } else {
        dispatch(rpcHeader, (uint32_t) currentUID);
      }
    }

    // Ensure the data position between client and server is in sync after processing the command
    // A command that read more or fewer data words than the client wrote leaves every later read out of step: the
    // next variable-size read takes a garbage length (typically ending in a misleading "buffer too small" exit) or
    // the runtime is fed garbage. Stop the bridge here, naming the command, instead of carrying on.
    if (!DeviceBridge::endReadCommand()) {
      Logger::err(format_string("[Bridge] data out of step after %s: the server read up to word %u, the client wrote up to "
                                "word %u. Client and server disagree on this command's arguments; stopping the bridge.",
                                toString(rpcHeader.command).c_str(), (unsigned) DeviceBridge::get_data_pos(),
                                (unsigned) DeviceBridge::readDataEnd()));
      gbBridgeRunning = false;
      done = true;
      break;
    }
    DeviceBridge::releaseReadData();

    const auto count = DeviceBridge::end_read_data();

    if (perfStart != 0) {
      const size_t perfDataEnd = DeviceBridge::get_data_pos();
      const size_t perfDataWords = perfDataEnd >= perfDataStart
        ? perfDataEnd - perfDataStart
        : perfDataEnd + DeviceBridge::getReaderChannel().data->get_total_size() - perfDataStart;
      bridge_util::perf::noteCommand((uint16_t) rpcHeader.command, (uint32_t) perfDataWords, bridge_util::perf::now() - perfStart);
    }

#ifdef ENABLE_DATA_BATCHING_TRACE
    Logger::trace(format_string("Finished batch data read with %d data items.", count));
#endif

#ifdef LOG_SERVER_COMMAND_TIME
    // See how long processing this command took
    const auto diff = GetTickCount64() - start;
    if (diff > SERVER_COMMAND_THRESHOLD_MS) {
      std::string command = Commands::toString(rpcHeader.command);
      Logger::trace(format_string("Command %s took %d milliseconds to process!", command.c_str(), diff));
    }
#endif
  }

  // Check if we exited the command processing loop unexpectedly while the bridge is still enabled
  if (!done && gbBridgeRunning) {
    Logger::debug("The device command processing loop was exited unexpectedly, either due to timing out or some other command queue issue.");
  }
}

void CheckD3D9Type(HMODULE d3d9Module) {
  char d3d9Path[MAX_PATH];
  GetModuleFileName(d3d9Module, d3d9Path, sizeof(d3d9Path));
  DWORD rsvd = 0;
  DWORD verSize = GetFileVersionInfoSize(d3d9Path, &rsvd);
  BRIDGE_ASSERT_LOG((verSize > 0), "Issue retrieving D3D9_LS version info");
  BRIDGE_ASSERT_LOG((rsvd == 0), "Issue retrieving D3D9_LS version info");
  Logger::info(format_string("Loaded D3D9 from %s", d3d9Path));
  LPSTR verData = new char[verSize];
  if (GetFileVersionInfo(d3d9Path, rsvd, verSize, verData)) {
    UINT size = 0;
    LPBYTE translationBuffer = nullptr;
    if (VerQueryValue(verData, TEXT("\\VarFileInfo\\Translation"), (LPVOID*) &translationBuffer, &size)) {
      BRIDGE_ASSERT_LOG((size > 0), "Invalid size obtained while retrieving D3D9_ls version data");
      std::stringstream ss;
      ss << std::hex << std::setw(4) << std::setfill('0') << ((uint16_t*) (translationBuffer))[0];
      ss << std::hex << std::setw(4) << std::setfill('0') << ((uint16_t*) (translationBuffer))[1];
      const std::string langCodepageStr = ss.str();
      const std::string verDataProdNameLookupStr = std::string("\\StringFileInfo\\") + ss.str() + std::string("\\ProductName");
      LPBYTE productNameBuffer = nullptr;
      if (VerQueryValue(verData, verDataProdNameLookupStr.c_str(), (LPVOID*) &productNameBuffer, &size)) {
        BRIDGE_ASSERT_LOG((size > 0), "Invalid size obtained while retrieving D3D9_ls version data");
        const std::string productName((char*) productNameBuffer);
        // Assume for now that any d3d9 DLL that doesn't have Microsoft product naming is DXVK.
        bDxvkModuleLoaded = productName.find("Microsoft") == std::string::npos;
        if (!bDxvkModuleLoaded) {
          Logger::warn("Please note that the version of d3d9 loaded is NOT DXVK. Functional restrictions may apply.");
        } else {
          Logger::info("Version of d3d9 loaded is DXVK");
        }
      }
    }
  }
}

bool InitializeD3D() {
  // If vanilla dxvk is enabled attempt to load that first.
  if (ServerOptions::getUseVanillaDxvk()) {
    Logger::info("Loading standard Non-RTX DXVK d3d9 dll.");
    ghModule = LoadLibrary("d3d9vk_x64.dll");
    if (ghModule) {
      Logger::info("Non-RTX standard d3d9vk_x64.dll loaded");
    } else {
      Logger::err("d3d9vk_x64.dll loading failed!");
      return false;
    }
  } else {
    // Since vanilla dxvk is diabled attempt loading regular d3d9.dll which
    // could be either the system d3d9 one or our own Remix dxvk flavor of it.
    ghModule = LoadLibraryExA("d3d9.dll", nullptr,
                              LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
  }
  // Now check if loading the dll actually succeeded or not, and try to
  // create the D3D instance used for the lifetime of this process.
  if (ghModule != nullptr) {
    auto Direct3DCreate9 = (D3DC9) GetProcAddress(ghModule, "Direct3DCreate9");
    if (nullptr == (gpD3D = Direct3DCreate9(D3D_SDK_VERSION))) {
      Logger::err(format_string("D3D9 interface object creation failed: %ld\n", GetLastError()));
      return false;
    } else {
      Logger::info("D3D9 interface object creation succeeded!");
    }
    // Initialize remixApi
    if (GlobalOptions::getExposeRemixApi()) {
      remixapi_ErrorCode status = remixapi_lib_loadRemixDllAndInitialize(L"d3d9.dll", &remixapi::g_remix, &remixapi::g_remix_dll);
      remixapi::g_initStatus = status;
      if (status != REMIXAPI_ERROR_CODE_SUCCESS) {
        remixapi::setUnavailableInterface();
        Logger::err(format_string("[RemixApi] RemixApi initialization failed: %d\n", status));
      } else {
        Logger::info("[RemixApi] Initialized RemixApi.");
      }
    }
  } else {
    Logger::err(format_string("d3d9.dll loading failed: %ld\n", GetLastError()));
    return false;
  }

  if (!ServerOptions::getUseVanillaDxvk()) {
    FixD3DRecordHRESULT("d3d9.dll", ghModule);
  }

  CheckD3D9Type(ghModule);
  if (bDxvkModuleLoaded) {
    auto queryFeatureVersion = (version::QueryFunc)GetProcAddress(ghModule, version::QueryFuncName);
    if(queryFeatureVersion == NULL) {
      Logger::err(format_string("Unable to resolve %s, may be the result of an outdated Remix DXVK *or* loading vanilla DXVK.\n", version::QueryFuncName));
      return true; // Not necessarily fatal
    }
    std::array<uint64_t,version::nFeatures> dxvkVersions;
    for(size_t feat = 0; feat < version::nFeatures; ++feat) {
      dxvkVersions[feat] = queryFeatureVersion((version::Feature)feat);
    }
    bool bMismatchDetected = false;
    if(version::messageChannelV != dxvkVersions[version::MessageChannel]) {
      Logger::err(format_string("MessageChannel version mismatch! Bridge: 0x%X, DXVK: 0x%X\n",
                                version::messageChannelV, dxvkVersions[version::MessageChannel]));
      bMismatchDetected = true;
    }
    if(version::fileSysV != dxvkVersions[version::FileSys]) {
      Logger::err(format_string("FileSys version mismatch! Bridge: 0x%X, DXVK: 0x%X\n",
                                version::fileSysV, dxvkVersions[version::FileSys]));
      bMismatchDetected = true;
    }
    if(bMismatchDetected) {
      Logger::warn("One or more functional version mismatches detected. If you experience problems, consider updating either bridge or dxvk.");
    } else {
      Logger::info("Feature version parity confirmed!");
    }
  }

  return true;
}

void CALLBACK OnClientExited(void* context, BOOLEAN isTimeout) {
  Logger::err("The client process has unexpectedly exited, shutting down server as well!");
  logRuntimeSessionEnd("the game process ended without closing the bridge (a normal quit or a game crash)");
  gbBridgeRunning = false;

  // Log history of recent client side commands sent and received by the server
  Logger::info("Most recent Device Queue commands sent from Client");
  DeviceBridge::Command::print_reader_data_sent();
  Logger::info("Most recent Device Queue commands received by Server");
  DeviceBridge::Command::print_reader_data_received();
  Logger::info("Most recent Module Queue commands sent from Client");
  ModuleBridge::Command::print_reader_data_sent();
  Logger::info("Most recent Module Queue commands received by Server");
  ModuleBridge::Command::print_reader_data_received();

  // Give the server some time to shut down, but then force quit so it doesn't hang forever
  uint32_t numRetries = 0;
  uint32_t maxRetries = ServerOptions::getShutdownRetries();
  uint32_t timeout = ServerOptions::getShutdownTimeout();
  while (ghModule && numRetries++ < maxRetries) {
    Sleep(timeout);
  }
  // We rely on the d3d9 module having been unloaded successfully for this to work
  if (ghModule && numRetries >= maxRetries) {
    // Terminate is stronger than ExitProcess in case some thread doesn't cleanly exit
    TerminateProcess(GetCurrentProcess(), 1);
  }
}

bool RegisterExitCallback(const uint32_t hProcess) {
  BOOL result = RegisterWaitForSingleObject(&hWait, TRUNCATE_HANDLE(HANDLE, hProcess), OnClientExited, NULL, INFINITE, WT_EXECUTEONLYONCE);
  if (!result) {
    DWORD error = GetLastError();
    Logger::err(format_string("RegisterExitCallback() failed with error code %d", error));

    const auto timeClientEnd = std::chrono::high_resolution_clock::now();
    std::stringstream uptimeSS;
    uptimeSS << "[Uptime] Client (estimated): ";
    uptimeSS <<
      std::chrono::duration_cast<std::chrono::seconds>(timeClientEnd - gTimeStart).count();
    uptimeSS << "s";
    Logger::info(uptimeSS.str());
  }

  return result;
}

static bool RegisterMessageChannel() {
  Logger::info("Registering message channel for asynchronous message handling.");

  gpClientMessageChannel = std::make_unique<MessageChannelServer>("MessageChannelServer");

  if (!gpClientMessageChannel->init(nullptr, nullptr)) {
    Logger::err("Unable to register message channel.");
    return false;
  }

  gpClientMessageChannel->registerHandler(WM_KILLFOCUS, [](uint32_t, uint32_t) {
    Logger::info("Client window became inactive, disabling timeouts for bridge server...");
    GlobalOptions::setInfiniteRetries(true);
    return true;
  });

  gpClientMessageChannel->registerHandler(WM_SETFOCUS, [](uint32_t, uint32_t) {
    Logger::info("Client window became active, reenabling timeouts for bridge server!");
    GlobalOptions::setInfiniteRetries(false);
    return true;
  });

  return true;
}

static inline bool initFileSys() {
  auto parentPid = bridge_util::getParentPid();
  DWORD accessRights = PROCESS_QUERY_INFORMATION | PROCESS_VM_READ;
  HANDLE processHandle = OpenProcess(accessRights, FALSE, parentPid);
  {
    auto executable32PathVec = createPathVec();
    if(GetModuleFileNameEx(processHandle, NULL, executable32PathVec.data(), executable32PathVec.size()) == 0) {
      Logger::err("Failed to find executable path!");
      return false;
    }
    const fspath executable32Path(executable32PathVec.data());
    const auto exe32Dir = executable32Path.parent_path();
    dxvk::util::RtxFileSys::init(exe32Dir.string());
  }
  return true;
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE hPrevInstance, _In_ PWSTR pCmdLine, _In_ int nCmdShow) {
  gTimeStart = std::chrono::high_resolution_clock::now();

  int argCount = 0;
  LPWSTR* argList = CommandLineToArgvW(pCmdLine, &argCount);

  if (!initFileSys()) {
    Logger::err("Failed to initialize rtx filesystem!");
    LocalFree(argList);
    return 1;
  }

  Config::init(Config::App::Server);
  GlobalOptions::init();
  Logger::init();

  // Always setup exception handler on server
  ExceptionHandler::get().init();

  // Identify yourself
  Logger::info("==================\nNVIDIA RTX Remix Bridge Server\n==================");
  Logger::info(std::string("Version: ") + std::string(BRIDGE_VERSION));
#ifdef _WIN64
  Logger::info("Running in x64 mode!");
#else
  Logger::warn("Running in x86 mode! Are you sure this is what you want? RTX will not work this way, please run the 64-bit server instead!");
#endif

  BRIDGE_ASSERT_LOG((argCount >= 2), "Command line argument count received to launch server is not as expected");
  if (gUniqueIdentifier.setGuid(&argList[0])) {
    Logger::info("Launched server with GUID " + gUniqueIdentifier.toString());
  } else {
    Logger::err("Server was invoked with invalid GUID! Unable to establish bridge, exiting...");
    LocalFree(argList);
    return 1;
  }
  if (wcscmp(argList[1], BRIDGE_VERSION_W) != 0) {
    Logger::err(format_string("Client (%ls) and server (%s) version numbers do not match. Mixed version runtime execution is currently not supported! Exiting...", argList[1], BRIDGE_VERSION));
    LocalFree(argList);
    return 1;
  }
  LocalFree(argList);

  // Windows gives the highest QoS to the process that owns the foreground window, which is the game, not this server.
  // The server's threads then run at a lower QoS, often on efficiency cores, while the game's frames wait on them.
  // Opting out of execution speed throttling gives this process HighQoS.
  PROCESS_POWER_THROTTLING_STATE powerThrottling = {};
  powerThrottling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  powerThrottling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
  powerThrottling.StateMask = 0;
  if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &powerThrottling, sizeof(powerThrottling))) {
    Logger::warn(format_string("Could not opt out of power throttling, error %u", GetLastError()));
  }

  initModuleBridge();
  initDeviceBridge();

  if (GlobalOptions::getUseSharedHeap()) {
    SharedHeap::init();
  }

  // Same counts as the client (d3d9_lss.cpp). Normally the client created the semaphore first and these are ignored.
  gpPresent = NamedSemaphore::createPresent(GlobalOptions::getPresentSemaphoreMaxFrames());

  // Initialize our shared client command queue as a Reader.
  // (1) Wait for connection for client.
  Logger::info("Server started up, waiting for connection from client...");
  const auto waitForSynResult = DeviceBridge::waitForCommand(Bridge_Syn, GlobalOptions::getStartupTimeout());
  switch (waitForSynResult) {
  case Result::Timeout:
  {
    Logger::err("Timeout. Connection not established to client application/game.");
    Logger::err("Are you sure a client application/game is running and invoked this application?");
    return 1;
  }
  case Result::Failure:
  {
    Logger::err("Failed to connect to client.");
    return 1;
  }
  }
  const auto synResponse = DeviceBridge::pop_front(); // Get process handle from Syn response
  // Pulling default data sent from client to have the data queue in sync
  {
    PULL_U(uid);
  }
  Logger::info("Registering exit callback in case client exits unexpectedly.");
  RegisterExitCallback(synResponse.pHandle);

  RegisterMessageChannel();

  // (2) Load d3d9.dll, which could be original system, dxvk-remix, or something else...
  Logger::info("Initializing D3D9...");
  if (!InitializeD3D()) {
    return 1;
  }
  const SentryShutdownOnExit sentryShutdownOnExit;

  // (3) Send ACK to Client. Connection has been established
  Logger::info("Sync request received, sending ACK response...");
  ServerMessage { Commands::Bridge_Ack, (uintptr_t) gpClientMessageChannel->getWorkerThreadId() };

  // (4) Wait for second expected cmd: CONTINUE (ACK v. 2)
  Logger::info("Done! Now waiting for client to consume the response...");
  const auto WaitForContinueResult = DeviceBridge::waitForCommandAndDiscard(Bridge_Continue, GlobalOptions::getStartupTimeout());
  switch (WaitForContinueResult) {
  case Result::Timeout:
  {
    Logger::err("Timeout. Application failed to give go-ahead (CONTINUE) to operate.");
    return 1;
  }
  case Result::Failure:
  {
    Logger::err("Connection could to client application/game could not be finalized.");
    return 1;
  }
  }
  // Pulling default data sent from client to have the data queue in sync
  {
    PULL_U(uid);
    // The client's response policy (which calls it waits on) wins over this side's config: see
    // GlobalOptions::applyResponsePolicyFlags.
    PULL_U(clientResponsePolicy);
    GlobalOptions::applyResponsePolicyFlags(clientResponsePolicy);
  }
  // (5) Ready to listen for incoming commands
  Logger::info("Handshake completed! Now waiting for incoming commands...");

  std::atomic<bool> bSignalDone(false);
  auto moduleCmdProcessingThread = std::thread([&]() {
    processModuleCommandQueue(&bSignalDone);
  });
  // Process device commands
  ProcessDeviceCommandQueue();
  bSignalDone.store(true);
  moduleCmdProcessingThread.join();

  if (!dumpLeakedObjects()) {
    bridge_util::Logger::debug("No leaked objects dicovered at Direct3D module eviction.");
  }

  // Command processing finished, clean up and exit
  Logger::info("Command processing loop finished, cleaning up and exiting...");
  logRuntimeSessionEnd(gbBridgeRunning ? "the game closed the bridge" : "the bridge stopped, bridge64.log names the cause");
  if (ghModule) {
    // Skip unloading the d3d9.dll for now, since it seems to be doing more harm than good
    // especially with other dependencies loaded by dxvk and threads that may deadlock due
    // to being unable to acquire certain locks during unloading.
    //FreeLibrary(ghModule);
  }

  // Clean up client exit callback handler
  if (hWait) {
    // According to MSDN docs INVALID_HANDLE_VALUE means the function
    // waits for all callback functions to complete before returning.
    UnregisterWaitEx(hWait, INVALID_HANDLE_VALUE);
    hWait = NULL;
  }

  Logger::info("Shutdown cleanup successful, exiting now!");

  const auto timeEnd = std::chrono::high_resolution_clock::now();
  std::stringstream uptimeSS;
  uptimeSS << "[Uptime]: ";
  uptimeSS <<
    std::chrono::duration_cast<std::chrono::seconds>(timeEnd - gTimeStart).count();
  uptimeSS << "s";
  Logger::info(uptimeSS.str());

  {
    ServerMessage { Commands::Bridge_Ack };
  }
  return 0;
}
