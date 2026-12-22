/*
 * Copyright (c) 2024-2026, NVIDIA CORPORATION. All rights reserved.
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

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <intrin.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "d3d9_indexbuffer.h"
#include "d3d9_texture.h"
#include "d3d9_vertexbuffer.h"
#include "log/log.h"
#include "remix_state.h"
#include "util_bridgecommand.h"
#include "util_devicecommand.h"
#include "util_queryresults.h"
#include "util_remixapi.h"
#include "util_sharedheap.h"
#include "../../../src/util/util_remix_api_discovery.h"
#include "../../../src/util/util_remix_api_version.h"

using namespace remixapi::util;

namespace remixapi {

namespace {

// Every accepted remixapi_InitializeLibrary call of the process (remixapi_version::ClientVersionSet). Several modules
// of one game may initialise the API, and the client cannot tell them apart per call: it forwards structs for the
// newest caller's version and reads changed struct layouts as the oldest caller's. The set and the names are guarded
// by g_versionMutex; the calls read the two versions from the atomics.
std::mutex g_versionMutex;
remixapi_version::ClientVersionSet g_clientVersions;
std::string g_newestCallerModule;
std::atomic<uint64_t> g_forwardingVersion { 0 };
std::atomic<uint64_t> g_layoutVersion { 0 };

// Which structs the client forwards and what QueryStructSupport and QueryFormatSupport answer.
uint64_t forwardingVersion() {
  return g_forwardingVersion.load(std::memory_order_relaxed);
}

// How the client reads a caller's struct whose size changed between versions.
uint64_t layoutVersion() {
  return g_layoutVersion.load(std::memory_order_relaxed);
}

std::string versionText(uint64_t version) {
  return std::to_string(REMIXAPI_VERSION_GET_MAJOR(version)) + "." + std::to_string(REMIXAPI_VERSION_GET_MINOR(version)) +
         "." + std::to_string(REMIXAPI_VERSION_GET_PATCH(version));
}

// The file name of the module that holds the address, for the log.
std::string moduleNameAt(const void* address) {
  HMODULE module = nullptr;
  char path[MAX_PATH] = {};
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCSTR>(address), &module) &&
      module && GetModuleFileNameA(module, path, MAX_PATH) != 0) {
    const char* base = std::strrchr(path, '\\');
    return base ? base + 1 : path;
  }
  return "an unknown module";
}

// Records an accepted remixapi_InitializeLibrary call and logs it with the caller's module and version.
void noteClientVersion(uint64_t version, const std::string& caller) {
  std::lock_guard<std::mutex> lock(g_versionMutex);
  const uint64_t newestBefore = g_clientVersions.highest;
  const std::string newestCallerBefore = g_newestCallerModule;
  const bool older = g_clientVersions.note(version);
  if (version == g_clientVersions.highest) {
    g_newestCallerModule = caller;
  }
  g_forwardingVersion.store(g_clientVersions.forwardingVersion(), std::memory_order_relaxed);
  g_layoutVersion.store(g_clientVersions.layoutVersion(), std::memory_order_relaxed);
  Logger::info("[remixapi_InitializeLibrary] " + caller + " initialised the Remix API with version " +
               versionText(version) + " (call " + std::to_string(g_clientVersions.calls) + ").");
  if (older) {
    Logger::warn("[remixapi_InitializeLibrary] " + caller + " uses an older Remix API (" + versionText(version) +
                 ") than " + newestCallerBefore + " (" + versionText(newestBefore) + "). The bridge keeps forwarding " +
                 "the structs of " + versionText(newestBefore) + " and reads changed struct layouts as " +
                 versionText(g_clientVersions.layoutVersion()) + ". Bridges before this change dropped the newer " +
                 "structs for every caller in this case.");
  }
}

// Chained structs that this client dropped instead of forwarding (remixapi_TakeIgnoredStructs).
remixapi_discovery::IgnoredStructLog g_ignoredStructs;

bool isRemixApiVersionCompatible(uint64_t appVersion) {
  constexpr uint64_t kCompiledVersion = REMIXAPI_VERSION_MAKE(
    REMIXAPI_VERSION_MAJOR,
    REMIXAPI_VERSION_MINOR,
    REMIXAPI_VERSION_PATCH);

  return remixapi_version::isClientVersionCompatible(appVersion, kCompiledVersion);
}

// Logs that a pNext chain was cut at remixapi_discovery::kMaxChainLength, naming the walk in the message.
// Each walk passes its own flag, so it logs only the first chain it cuts.
void warnChainTooLong(std::atomic<bool>& warned, const char* walk) {
  if (!warned.exchange(true, std::memory_order_relaxed)) {
    Logger::warn(std::string("[") + walk + "] A pNext chain is longer than " +
                 std::to_string(remixapi_discovery::kMaxChainLength) +
                 " structs or is cyclic. The structs past that are not sent.");
  }
}

// The v-next calls, and the structs that they and DrawInstance forward from 1.5 on, are carried only for clients of
// version 1.5 or later, so older clients keep their null slots and their wire format.
constexpr uint64_t kVNextBridgeVersion = REMIXAPI_VERSION_MAKE(1, 5, 0);

bool carriesVNext() {
  return forwardingVersion() >= kVNextBridgeVersion;
}

// Material descriptions, instance tints and texture formats are carried only for clients of version 1.6 or later.
bool carriesMaterials() {
  return forwardingVersion() >= remixapi_discovery::kBridgeMaterialVersion;
}

// A buffer id that this client named. Only the client's checks read it: the server keeps the buffer itself.
struct ClientBuffer {
  uint64_t size = 0;
  // The memory CreateHostBuffer hands the host. BufferWritten copies its ranges to the server.
  std::unique_ptr<uint8_t[]> hostMemory;
};

// Guards g_buffers, g_conventionsSent and g_vnextContentSent, and keeps a host buffer's memory alive while
// BufferWritten copies it.
std::mutex g_vnextMutex;
std::unordered_map<uint64_t, ClientBuffer> g_buffers;
// SetSceneConventions was sent, or v-next content that fixes the conventions was. A later SetSceneConventions returns
// ALREADY_EXISTS, as it does in the runtime.
bool g_conventionsSent = false;
bool g_vnextContentSent = false;

// The next retained-instance handle. The client names them, so no create waits for the server.
std::atomic<uint64_t> g_nextRetainedHandle { 1 };

bool isRetainedHandle(uint64_t handle) {
  return handle != 0 && handle < g_nextRetainedHandle.load(std::memory_order_relaxed);
}

// The host-setting handles by key. The client names them, and a key keeps its handle, as in the runtime.
// Handles are not used again after remixapi_ClearHostSettings.
std::mutex g_hostSettingsMutex;
std::unordered_map<std::string, remixapi_HostSettingHandle> g_hostSettingHandles;
remixapi_HostSettingHandle g_nextHostSettingHandle = 1;

}

bool g_bInterfaceInitialized = false;
PFN_remixapi_BridgeCallback g_beginSceneCallback = nullptr;
PFN_remixapi_BridgeCallback g_endSceneCallback = nullptr;
PFN_remixapi_BridgeCallback g_presentCallback = nullptr;

template<typename T>
inline void send(ClientMessage& msg, const T& val) {
  msg.send_data(sizeof(T), &val);
}

template<>
inline void send(ClientMessage& msg, const remixapi_Float3D& vec3) {
  send(msg, vec3.x);
  send(msg, vec3.y);
  send(msg, vec3.z);
}

template<>
inline void send(ClientMessage& msg, const remixapi_Path& path) {
  const auto nonNullPath = (path) ? (path) : L"";
  msg.send_data(wcslen(nonNullPath) * sizeof(wchar_t), nonNullPath);
}

template<>
inline void send(ClientMessage& msg, const char* const& c_str) {
  msg.send_data((uint32_t) strlen(c_str) + 1, c_str);
}

template<typename RemixApiHandleT>
inline void sendHandle(ClientMessage& msg, const Handle<RemixApiHandleT>& handle) {
  msg.send_data(handle.uid);
}

template<>
inline void send(ClientMessage& msg, const Bool& b) {
  uint32_t boolVal = 0x0;
  boolVal |= (uint8_t)b;
  msg.send_data(boolVal);
}

template<typename SerializableT>
auto serializeAndSend(ClientMessage& msg, const SerializableT& serializable) {
  static_assert(is_serializable_v<SerializableT>, "serializeAndSend(...)  may only be called with defined Serializable<T> types");
  msg.send_data(ToRemixApiStructEnum<SerializableT::BaseT>);
  // Serialized in place in the data ring: the same words as send_data(size, data).
  if (uint8_t* const pBlob = msg.begin_data_blob(serializable.size())) {
    serializable.serialize(pBlob);
    msg.end_data_blob();
  }
}

// A 64-bit value crosses as two words, the low one first.
inline void sendU64(ClientMessage& msg, uint64_t value) {
  msg.send_many(static_cast<uint32_t>(value & 0xFFFFFFFFull), static_cast<uint32_t>(value >> 32));
}

namespace {

// Returns true when a chained struct is forwarded on the function: a struct the bridge forwards for this client, and
// for a flat struct one whose body has a size the bridge accepts.
bool chainedStructForwarded(uint32_t function, const void* pStruct) {
  const remixapi_StructType sType = getSType(pStruct);
  if (!remixapi_discovery::bridgeForwardsStructForVersion(function, sType, forwardingVersion())) {
    return false;
  }
  if (remixapi_discovery::isFlatStruct(sType)) {
    const auto* pFlat = static_cast<const remixapi_discovery::FlatHeader*>(pStruct);
    return pFlat->bodySize >= 2 * sizeof(uint32_t) && pFlat->bodySize <= remixapi_discovery::kMaxFlatBodySize;
  }
  return true;
}

// Logs once that the client forwards a struct. Hosts written before QueryStructSupport look for these texts in the
// client's image to learn what it forwards, so the texts stay as they are.
void logForwardedOnce(std::atomic<bool>& logged, const char* text) {
  if (!logged.exchange(true, std::memory_order_relaxed)) {
    Logger::info(text);
  }
}

// Calls onStruct for each struct chained from pNext, in order, as remixapi_discovery::forEachChained walks a chain.
template<typename Fn>
void forEachChainedStruct(const void* pNext, Fn&& onStruct) {
  const void* pStruct = pNext;
  for (uint32_t i = 0; pStruct != nullptr && i < remixapi_discovery::kMaxChainLength; ++i) {
    if (getSType(pStruct) == REMIXAPI_STRUCT_TYPE_NONE) {
      break;
    }
    onStruct(pStruct);
    pStruct = getPNext(pStruct);
  }
}

// Checks the chain of a v-next call before anything is sent.
// Returns false when strict is set and a chained struct is not forwarded. Otherwise counts each struct that is not
// forwarded as dropped by the bridge and returns true.
bool checkVNextChain(uint32_t function, const void* pNext, bool strict) {
  bool allForwarded = true;
  forEachChainedStruct(pNext, [&](const void* pStruct) {
    allForwarded &= chainedStructForwarded(function, pStruct);
  });
  if (allForwarded) {
    return true;
  }
  if (strict) {
    return false;
  }
  forEachChainedStruct(pNext, [&](const void* pStruct) {
    if (!chainedStructForwarded(function, pStruct)) {
      g_ignoredStructs.note(function, getSType(pStruct), true);
    }
  });
  return true;
}

// Sends a flat struct after the Bool that announces it: its sType, then its body.
void sendFlatStruct(ClientMessage& c, const void* pStruct) {
  const auto* pFlat = static_cast<const remixapi_discovery::FlatHeader*>(pStruct);
  send(c, Bool::True);
  c.send_data(static_cast<uint32_t>(pFlat->sType));
  c.send_data(pFlat->bodySize, &pFlat->bodySize);
}

// Sends a remixapi_AssetKeyEXT after the Bool that announces it: the key, the aliases and the asset name.
void sendAssetKey(ClientMessage& c, const remixapi_AssetKeyEXT& key) {
  send(c, Bool::True);
  c.send_data(static_cast<uint32_t>(key.sType));
  sendU64(c, key.key);
  const uint32_t aliasCount = key.aliases_values != nullptr ? key.aliases_count : 0;
  c.send_data(aliasCount);
  c.send_data(aliasCount * static_cast<uint32_t>(sizeof(uint64_t)), aliasCount != 0 ? key.aliases_values : nullptr);
  if (key.assetName != nullptr) {
    c.send_data(static_cast<uint32_t>(strlen(key.assetName)) + 1, key.assetName);
  } else {
    c.send_data(0, nullptr);
  }
}

// The most bytes of bones that one remixapi_InstanceInfoBonePaletteEXT sends. A larger palette crosses without bones.
constexpr uint64_t kMaxBonePaletteBytes = 1ull << 24;

// Sends an instance extension that the bridge forwards on DrawInstance or DescribeInstances, after the Bool that
// announces it.
void sendInstanceExtension(ClientMessage& c, const void* pStruct) {
  switch (getSType(pStruct)) {
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_OBJECT_PICKING_EXT:
      send(c, Bool::True);
      serializeAndSend<serialize::InstanceInfoObjectPicking>(c, *static_cast<const remixapi_InstanceInfoObjectPickingEXT*>(pStruct));
      break;
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT:
      send(c, Bool::True);
      serializeAndSend<serialize::InstanceInfoBlend>(c, *static_cast<const remixapi_InstanceInfoBlendEXT*>(pStruct));
      break;
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_TRANSFORMS_EXT:
      send(c, Bool::True);
      serializeAndSend<serialize::InstanceInfoTransforms>(c, *static_cast<const remixapi_InstanceInfoBoneTransformsEXT*>(pStruct));
      break;
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT:
      send(c, Bool::True);
      serializeAndSend<serialize::InstanceInfoParticleSystem>(c, *static_cast<const remixapi_InstanceInfoParticleSystemEXT*>(pStruct));
      break;
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_GPU_INSTANCING_EXT:
    {
      static std::atomic<bool> s_logged { false };
      logForwardedOnce(s_logged, "[remixapi_InstanceInfo] Forwarding InstanceInfoGpuInstancingEXT");
      send(c, Bool::True);
      serializeAndSend<serialize::InstanceInfoGpuInstancing>(c, *static_cast<const remixapi_InstanceInfoGpuInstancingEXT*>(pStruct));
      break;
    }
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BONE_PALETTE_EXT:
    {
      // The fields as words, then the bones' bytes.
      const auto& palette = *static_cast<const remixapi_InstanceInfoBonePaletteEXT*>(pStruct);
      const uint64_t bytes = uint64_t(palette.boneCount) * palette.stride;
      const bool sendBones = palette.data != nullptr && bytes != 0 && bytes <= kMaxBonePaletteBytes;
      send(c, Bool::True);
      c.send_data(static_cast<uint32_t>(palette.sType));
      c.send_many(palette.boneCount, palette.stride, palette.layout, palette.firstBone);
      c.send_data(sendBones ? static_cast<uint32_t>(bytes) : 0, sendBones ? palette.data : nullptr);
      break;
    }
    case REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT:
    {
      // The bridge's own material handle, which the server maps to the runtime's.
      const auto& materialOverride = *static_cast<const remixapi_InstanceInfoMaterialOverrideEXT*>(pStruct);
      send(c, Bool::True);
      c.send_data(static_cast<uint32_t>(materialOverride.sType));
      c.send_data(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(materialOverride.material)));
      break;
    }
    default:
      if (remixapi_discovery::isFlatStruct(getSType(pStruct))) {
        sendFlatStruct(c, pStruct);
      }
      break;
  }
}

}


// Sends a material's description with the chained structs that the bridge forwards.
static void sendMaterialInfo(ClientMessage& c, const remixapi_MaterialInfo& info, const char* function) {
  serializeAndSend<serialize::MaterialInfo>(c, info);

  // For each valid pNext, we will send a true-valued bool to indicate that
  // server must read another extension. If it reads false, it knows that it
  // is done reading.
  // send(c, Bool::True); -> CONTINUE
  // send(c, Bool::False); -> STOP
  const void* infoItr = &info;
  uint32_t walked = 0;
  while (auto* const pNext = getPNext(infoItr)) {
    if (walked++ == remixapi_discovery::kMaxChainLength) {
      static std::atomic<bool> s_warned { false };
      warnChainTooLong(s_warned, function);
      break;
    }
    infoItr = pNext;
    switch (getSType(pNext)) {
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT:
      {
        auto* pOpaqueMat = static_cast<const remixapi_MaterialInfoOpaqueEXT* const>(infoItr);
        remixapi_MaterialInfoOpaqueEXT opaqueMat = { };
        // Upstream grew the struct at 0.6.5; on the Remix Plus ABI line that is 0.1000.1.
        // 0.1000.0 shares the 0.6.4 layout, so the same 92-byte (x86) prefix copy applies. The client cannot tell
        // callers apart, so a 0.1000.0 caller anywhere in the process gets every caller this copy: no caller's
        // struct is read past its end.
        if (layoutVersion() < REMIXAPI_VERSION_MAKE(0, 1000, 1)) {
          constexpr size_t kOpaqueMaterialInfoSizeAtVersion064 = 92;
          std::memcpy(&opaqueMat, pOpaqueMat, kOpaqueMaterialInfoSizeAtVersion064);
          opaqueMat.enableDlssControlMask = true;
          opaqueMat.dlssControlMaskIntensity = 1.f;
          opaqueMat.dlssControlMaskToneStrength = 1.f;
          opaqueMat.dlssControlMaskStructuralStrength = 1.f;
        } else {
          opaqueMat = *pOpaqueMat;
        }
        send(c, Bool::True); 
        serializeAndSend<serialize::MaterialInfoOpaque>(c, opaqueMat);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SUBSURFACE_EXT:
      {
        auto* pOpaqueSubsurfaceMat = static_cast<const remixapi_MaterialInfoOpaqueSubsurfaceEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::MaterialInfoOpaqueSubsurface>(c, *pOpaqueSubsurfaceMat);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TRANSLUCENT_EXT:
      {
        auto* pTranslucentMat = static_cast<const remixapi_MaterialInfoTranslucentEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::MaterialInfoTranslucent>(c, *pTranslucentMat);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_PORTAL_EXT:
      {
        auto* pPortalMat = static_cast<const remixapi_MaterialInfoPortalEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::MaterialInfoPortal>(c, *pPortalMat);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_SKY_LIT_PARTICLE_EXT:
      {
        auto* pSkyLitParticle = static_cast<const remixapi_MaterialInfoOpaqueSkyLitParticleEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::MaterialInfoOpaqueSkyLitParticle>(c, *pSkyLitParticle);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT:
      {
        static std::atomic<bool> s_logged { false };
        logForwardedOnce(s_logged, "[remixapi_CreateMaterial] Forwarding MaterialInfoOpaqueAlbedoTintEXT");
        auto* pAlbedoTint = static_cast<const remixapi_MaterialInfoOpaqueAlbedoTintEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::MaterialInfoOpaqueAlbedoTint>(c, *pAlbedoTint);
        break;
      }
      default:
      {
        // Flat structs (remixapi_MaterialInfoMappingEXT among them) cross as their bytes for clients of 1.6 or later.
        if (remixapi_discovery::isFlatStruct(getSType(pNext)) &&
            chainedStructForwarded(REMIXAPI_FUNCTION_CREATE_MATERIAL, pNext)) {
          sendFlatStruct(c, pNext);
          break;
        }
        Logger::warn(std::string("[") + function + "] Unknown sType. Skipping.");
        g_ignoredStructs.note(REMIXAPI_FUNCTION_CREATE_MATERIAL, getSType(pNext), true);
        break;
      }
    }
    infoItr = pNext;
  }
  send(c, Bool::False);
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateMaterial(
  const remixapi_MaterialInfo* info,
  remixapi_MaterialHandle*     out_handle) {

  ASSERT_REMIXAPI_PFN_TYPE(remixapi_CreateMaterial);
  assert(info->sType == REMIXAPI_STRUCT_TYPE_MATERIAL_INFO);

  MaterialHandle newHandle;
  {
    ClientMessage c(Commands::RemixApi_CreateMaterial);

    sendMaterialInfo(c, *info, "remixapi_CreateMaterial");
    sendHandle(c, newHandle);
  }

  *out_handle = newHandle;

  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyMaterial(remixapi_MaterialHandle handle) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_DestroyMaterial);
  MaterialHandle materialHandle(handle);
  if(!materialHandle.isValid()) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  {
    ClientMessage c(Commands::RemixApi_DestroyMaterial);
    sendHandle(c, materialHandle);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// What UpdateTexture needs to know about a texture of CreateTexture.
struct TextureLayout {
  uint32_t width = 0;
  uint32_t height = 0;
  // The bytes of a texel. 0 for a compressed format.
  uint32_t elementSize = 0;
};
static std::mutex g_textureLayoutsMutex;
static std::unordered_map<uint32_t, TextureLayout> g_textureLayouts;

// Returns the bytes of a texel.
// Returns 0 for a compressed format, and for a host import whose data size does not tell it.
static uint32_t textureElementSize(const remixapi_TextureInfo& info, const remixapi_TextureInfoHostImportEXT* pHostImport) {
  // The VkFormat values of the BC, ETC2, EAC and ASTC formats.
  constexpr uint32_t kFirstCompressedFormat = 131;
  constexpr uint32_t kLastCompressedFormat = 184;

  if (pHostImport == nullptr || pHostImport->vkFormat == 0) {
    return static_cast<uint32_t>(info.format) >= kFirstCompressedFormat ? 0 : 4;
  }
  if (pHostImport->vkFormat >= kFirstCompressedFormat && pHostImport->vkFormat <= kLastCompressedFormat) {
    return 0;
  }

  // The data holds every mip, tightly packed.
  uint64_t texels = 0;
  for (uint32_t mip = 0; mip < std::min(std::max(info.mipLevels, 1u), 32u); ++mip) {
    texels += uint64_t(std::max(info.width >> mip, 1u)) * std::max(info.height >> mip, 1u);
  }
  return info.dataSize % texels == 0 ? static_cast<uint32_t>(info.dataSize / texels) : 0;
}

// The public API represents uploaded textures as a byte range rather than a
// path.  Keep the large payload in its own bridge data-queue entry: unlike a
// DDS filename this reaches the 64-bit runtime before CreateMaterial tries
// to resolve its 0xHASH pseudo-path.
remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateTexture(
  const remixapi_TextureInfo* info,
  remixapi_TextureHandle*     out_handle) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_CreateTexture);
  if (!info || !out_handle || info->sType != REMIXAPI_STRUCT_TYPE_TEXTURE_INFO ||
      !info->data || info->dataSize == 0 || info->dataSize > 0xFFFFFFFFull) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }

  // The texture command carries remixapi_TextureInfoHostImportEXT as three words, all zero without it, for clients of
  // 1.6 or later. Other extension structs are dropped.
  const remixapi_TextureInfoHostImportEXT* hostImport = nullptr;
  {
    const void* pStruct = info->pNext;
    for (uint32_t i = 0; pStruct != nullptr && i < remixapi_discovery::kMaxChainLength; ++i) {
      const remixapi_StructType sType = getSType(pStruct);
      if (sType == REMIXAPI_STRUCT_TYPE_NONE) {
        break;
      }
      if (hostImport == nullptr && sType == REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT &&
          remixapi_discovery::bridgeForwardsStructForVersion(REMIXAPI_FUNCTION_CREATE_TEXTURE, sType, forwardingVersion())) {
        static std::atomic<bool> s_logged { false };
        logForwardedOnce(s_logged, "[remixapi_CreateTexture] Forwarding remixapi_TextureInfoHostImportEXT");
        hostImport = static_cast<const remixapi_TextureInfoHostImportEXT*>(pStruct);
      } else {
        g_ignoredStructs.note(REMIXAPI_FUNCTION_CREATE_TEXTURE, sType, true);
      }
      pStruct = getPNext(pStruct);
    }
  }

  TextureHandle newHandle;
  {
    std::lock_guard lock(g_textureLayoutsMutex);
    g_textureLayouts[newHandle.uid] = { info->width, info->height, textureElementSize(*info, hostImport) };
  }
  {
    // Plain words, exactly as the server PULLs them (sv/main.cpp RemixApi_CreateTexture). send(c, x) would write each
    // scalar as a sized blob (length word + value) and put the server's reads out of step.
    ClientMessage c(Commands::RemixApi_CreateTexture);
    c.send_data(static_cast<uint32_t>(info->sType));
    c.send_many(static_cast<uint32_t>(info->hash & 0xFFFFFFFFull), static_cast<uint32_t>(info->hash >> 32));
    c.send_many(info->width, info->height, info->depth, info->mipLevels,
                static_cast<uint32_t>(info->format), static_cast<uint32_t>(info->dataSize));
    c.send_many(hostImport != nullptr ? hostImport->encoding : 0u,
                hostImport != nullptr ? hostImport->vkFormat : 0u,
                hostImport != nullptr ? hostImport->flags : 0u);
    c.send_data(static_cast<uint32_t>(info->dataSize), info->data);
    sendHandle(c, newHandle);
  }

  *out_handle = newHandle;
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyTexture(remixapi_TextureHandle handle) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_DestroyTexture);
  TextureHandle textureHandle(handle);
  if (!textureHandle.isValid()) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  {
    std::lock_guard lock(g_textureLayoutsMutex);
    g_textureLayouts.erase(textureHandle.uid);
  }
  {
    ClientMessage c(Commands::RemixApi_DestroyTexture);
    sendHandle(c, textureHandle);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// The runtime's mesh handle is the mesh's hash, so a create of a live hash gets the id that the hash already has.
// Both maps name the live meshes of CreateMesh. g_meshIdMutex is held across the sends, so the server sees creates and
// destroys in the order of the maps' changes.
static std::mutex g_meshIdMutex;
static std::unordered_map<uint64_t, uint32_t> g_meshIdByHash;
static std::unordered_map<uint32_t, uint64_t> g_meshHashById;

// The server reads bonesPerVertex * vertices_count elements of both blend arrays.
static bool validateSkinning(const remixapi_MeshInfo& info) {
  for (uint32_t i = 0; i < info.surfaces_count; ++i) {
    const remixapi_MeshInfoSurfaceTriangles& surface = info.surfaces_values[i];
    if (!surface.skinning_hasvalue) {
      continue;
    }
    const remixapi_MeshInfoSkinning& skinning = surface.skinning_value;
    const uint64_t needed = uint64_t(skinning.bonesPerVertex) * surface.vertices_count;
    if (skinning.blendWeights_count < needed || skinning.blendIndices_count < needed ||
        (needed != 0 && (!skinning.blendWeights_values || !skinning.blendIndices_values))) {
      Logger::err(format_string("[remixapi_CreateMesh] Invalid skinning on surface %u: %u blend weights and %u blend "
                                "indices, where %llu of each are needed.", i, skinning.blendWeights_count,
                                skinning.blendIndices_count, needed));
      return false;
    }
  }
  return true;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateMesh(
  const remixapi_MeshInfo* info,
  remixapi_MeshHandle*     out_handle) {

  ASSERT_REMIXAPI_PFN_TYPE(remixapi_CreateMesh);
  if (!info || !out_handle || info->sType != REMIXAPI_STRUCT_TYPE_MESH_INFO || !validateSkinning(*info)) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }

  const std::lock_guard<std::mutex> lock(g_meshIdMutex);
  uint32_t id = 0;
  if (const auto live = g_meshIdByHash.find(info->hash); live != g_meshIdByHash.end()) {
    id = live->second;
  } else {
    const MeshHandle fresh;
    id = fresh.uid;
    if (info->hash != 0) {
      g_meshIdByHash[info->hash] = id;
      g_meshHashById[id] = info->hash;
    }
  }
  MeshHandle newHandle(reinterpret_cast<remixapi_MeshHandle>(static_cast<uintptr_t>(id)));
  {
    ClientMessage c(Commands::RemixApi_CreateMesh);
    
    serializeAndSend<serialize::MeshInfo>(c, *info);

    const void* infoItr = info;
    uint32_t walked = 0;
    while (auto* const pNext = getPNext(infoItr)) {
      if (walked++ == remixapi_discovery::kMaxChainLength) {
        static std::atomic<bool> s_warned { false };
        warnChainTooLong(s_warned, "remixapi_CreateMesh");
        break;
      }
      switch (getSType(pNext)) {
        case REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT:
        {
          send(c, Bool::True);
          c.send_data(static_cast<uint32_t>(REMIXAPI_STRUCT_TYPE_MESH_INFO_REFRESH_GEOMETRY_EXT));
          break;
        }
        case REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT:
        {
          static std::atomic<bool> s_logged { false };
          logForwardedOnce(s_logged, "[remixapi_CreateMesh] Forwarding AssetKeyEXT");
          sendAssetKey(c, *static_cast<const remixapi_AssetKeyEXT*>(pNext));
          break;
        }
        default:
        {
          Logger::warn("[remixapi_CreateMesh] Unknown sType. Skipping.");
          g_ignoredStructs.note(REMIXAPI_FUNCTION_CREATE_MESH, getSType(pNext), true);
          break;
        }
      }
      infoItr = pNext;
    }
    send(c, Bool::False);
    sendHandle(c, newHandle);
  }
  
  *out_handle = newHandle;

  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// CreateMesh already returns before the server has made the mesh, so a batched create is the same call here.
remixapi_ErrorCode REMIXAPI_CALL bridge_CreateMeshBatched(
  const remixapi_MeshInfo* info,
  remixapi_MeshHandle*     out_handle) {
  static_assert(std::is_same_v<decltype(&bridge_CreateMeshBatched), PFN_remixapi_CreateMeshBatched>);
  return remixapi_CreateMesh(info, out_handle);
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyMesh(remixapi_MeshHandle handle) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_DestroyMesh);
  MeshHandle meshHandle(handle);
  if(!meshHandle.isValid()) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  const std::lock_guard<std::mutex> lock(g_meshIdMutex);
  if (const auto live = g_meshHashById.find(meshHandle.uid); live != g_meshHashById.end()) {
    g_meshIdByHash.erase(live->second);
    g_meshHashById.erase(live);
  }
  {
    ClientMessage c(Commands::RemixApi_DestroyMesh);
    sendHandle(c, meshHandle);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// Sends an instance description as DrawInstance and the retained-instance calls take it: the InstanceInfo, then each
// forwarded extension after a true Bool, then a false Bool. caller names the API function in the log, and function
// (REMIXAPI_FUNCTION_*) is the one a skipped extension is noted for.
// Clients of version 1.5 or later also get their bone palettes and material overrides forwarded, and clients of
// 1.6 or later their flat structs (remixapi_InstanceTintEXT among them).
static void sendInstanceInfo(ClientMessage& c, const remixapi_InstanceInfo& info, const char* caller, uint32_t function) {
  serializeAndSend<serialize::InstanceInfo>(c, info);

  const void* infoItr = &info;
  uint32_t walked = 0;
  while (auto* const pNext = getPNext(infoItr)) {
    if (walked++ == remixapi_discovery::kMaxChainLength) {
      static std::atomic<bool> s_warned { false };
      warnChainTooLong(s_warned, "remixapi_InstanceInfo");
      break;
    }
    infoItr = pNext;
    if (chainedStructForwarded(function, pNext)) {
      sendInstanceExtension(c, pNext);
    } else {
      Logger::warn(std::string("[") + caller + "] Unknown sType. Skipping.");
      g_ignoredStructs.note(function, getSType(pNext), true);
    }
  }
  send(c, Bool::False);
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_DrawInstance(const remixapi_InstanceInfo* info) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_DrawInstance);
  {
    ClientMessage c(Commands::RemixApi_DrawInstance);
    sendInstanceInfo(c, *info, "remixapi_DrawInstance", REMIXAPI_FUNCTION_DRAW_INSTANCE);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// Sends a light description as CreateLight and UpdateLightDefinition take it: the LightInfo, then each forwarded
// extension after a true Bool, then a false Bool. caller names the API function in the log, and function
// (REMIXAPI_FUNCTION_*) is the one an unknown extension is noted for.
static void sendLightInfo(ClientMessage& c, const remixapi_LightInfo& info, const char* caller, uint32_t function) {
  serializeAndSend<serialize::LightInfo>(c, info);
  
  // For each valid pNext, we will send a true-valued bool to indicate that
  // server must read another extension. If it reads false, it knows that it
  // is done reading.
  // send(c, Bool::True); -> CONTINUE
  // send(c, Bool::False); -> STOP
  const void* infoItr = &info;
  uint32_t walked = 0;
  while (auto* const pNext = getPNext(infoItr)) {
    if (walked++ == remixapi_discovery::kMaxChainLength) {
      static std::atomic<bool> s_warned { false };
      warnChainTooLong(s_warned, "remixapi_Light");
      break;
    }
    infoItr = pNext;
    switch (getSType(infoItr)) {
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT:
      {
        auto* pSphere = static_cast<const remixapi_LightInfoSphereEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::LightInfoSphere>(c, *pSphere);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT:
      {
        auto* pRect = static_cast<const remixapi_LightInfoRectEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::LightInfoRect>(c, *pRect);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT:
      {
        auto* pDisk = static_cast<const remixapi_LightInfoDiskEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::LightInfoDisk>(c, *pDisk);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_CYLINDER_EXT:
      {
        auto* pCylinder = static_cast<const remixapi_LightInfoCylinderEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::LightInfoCylinder>(c, *pCylinder);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT:
      {
        auto* pDistant = static_cast<const remixapi_LightInfoDistantEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::LightInfoDistant>(c, *pDistant);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DOME_EXT:
      {
        auto* pDome = static_cast<const remixapi_LightInfoDomeEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::LightInfoDome>(c, *pDome);
        break;
      }
      case REMIXAPI_STRUCT_TYPE_LIGHT_INFO_USD_EXT:
      {
        auto* pUSD = static_cast<const remixapi_LightInfoUSDEXT* const>(infoItr);
        send(c, Bool::True);
        serializeAndSend<serialize::LightInfoUSD>(c, *pUSD);
        break;
      }
      default:
      {
        Logger::warn(std::string("[") + caller + "] Unknown sType. Skipping.");
        g_ignoredStructs.note(function, getSType(infoItr), true);
        break;
      }
    }
  }
  send(c, Bool::False);
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_CreateLight(
  const remixapi_LightInfo* info,
  remixapi_LightHandle*     out_handle) {
    
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_CreateLight);
  assert(info->sType == REMIXAPI_STRUCT_TYPE_LIGHT_INFO);

  LightHandle newHandle;
  {
    ClientMessage c(Commands::RemixApi_CreateLight);

    sendLightInfo(c, *info, "remixapi_CreateLight", REMIXAPI_FUNCTION_CREATE_LIGHT);
    sendHandle(c, newHandle);
  }

  *out_handle = newHandle;

  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_DestroyLight(remixapi_LightHandle handle) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_DestroyLight);
  LightHandle lightHandle(handle);
  if(!lightHandle.isValid()) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  {
    ClientMessage c(Commands::RemixApi_DestroyLight);
    sendHandle(c, lightHandle);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_DrawLightInstance(remixapi_LightHandle handle) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_DrawLightInstance);
  LightHandle lightHandle(handle);
  if(!lightHandle.isValid()) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  {
    ClientMessage c(Commands::RemixApi_DrawLightInstance);
    sendHandle(c, lightHandle);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// One async message with a fixed layout, field by field (the x86 and x64 struct layouts need not agree):
// type, view, projection, then ParameterizedEXT and FrameEventsEXT each as a presence word plus its data,
// sent zeroed when absent. Other extensions are skipped.
remixapi_ErrorCode REMIXAPI_CALL remixapi_SetupCamera(const remixapi_CameraInfo* info) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_SetupCamera);
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_CAMERA_INFO) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  const remixapi_CameraInfoParameterizedEXT* params = nullptr;
  const remixapi_CameraInfoFrameEventsEXT* events = nullptr;
  {
    const void* infoItr = info;
    uint32_t walked = 0;
    while (auto* const pNext = getPNext(infoItr)) {
      if (walked++ == remixapi_discovery::kMaxChainLength) {
        static std::atomic<bool> s_warned { false };
        warnChainTooLong(s_warned, "remixapi_SetupCamera");
        break;
      }
      infoItr = pNext;
      switch (getSType(pNext)) {
        case REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT:
          params = static_cast<const remixapi_CameraInfoParameterizedEXT*>(pNext);
          break;
        case REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT:
          events = static_cast<const remixapi_CameraInfoFrameEventsEXT*>(pNext);
          break;
        default:
        {
          // Cameras come every frame, so the log names the problem once.
          static std::atomic<bool> s_warned { false };
          if (!s_warned.exchange(true)) {
            Logger::warn("[remixapi_SetupCamera] Unsupported pNext sType. Skipping.");
          }
          g_ignoredStructs.note(REMIXAPI_FUNCTION_SETUP_CAMERA, getSType(pNext), true);
          break;
        }
      }
    }
  }
  float paramValues[16] = {};   // position, forward, up, right (xyz each), fovY, aspect, near, far
  if (params) {
    const remixapi_Float3D* const vecs[4] = { &params->position, &params->forward, &params->up, &params->right };
    for (int i = 0; i < 4; ++i) {
      paramValues[i * 3 + 0] = vecs[i]->x;
      paramValues[i * 3 + 1] = vecs[i]->y;
      paramValues[i * 3 + 2] = vecs[i]->z;
    }
    paramValues[12] = params->fovYInDegrees;
    paramValues[13] = params->aspect;
    paramValues[14] = params->nearPlane;
    paramValues[15] = params->farPlane;
  }
  float originShift[3] = {};
  if (events) {
    originShift[0] = events->originShift.x;
    originShift[1] = events->originShift.y;
    originShift[2] = events->originShift.z;
  }
  {
    ClientMessage c(Commands::RemixApi_SetupCamera);
    c.send_data(static_cast<uint32_t>(info->type));
    c.send_data(static_cast<uint32_t>(sizeof(info->view)), &info->view[0][0]);
    c.send_data(static_cast<uint32_t>(sizeof(info->projection)), &info->projection[0][0]);
    c.send_data(params ? 1u : 0u);
    c.send_data(static_cast<uint32_t>(sizeof(paramValues)), paramValues);
    c.send_data(events ? 1u : 0u);
    c.send_data(events ? static_cast<uint32_t>(events->flags) : 0u);
    c.send_data(static_cast<uint32_t>(sizeof(originShift)), originShift);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// Sends the material's handle uid; uid 0 is a null medium, which clears it.
remixapi_ErrorCode REMIXAPI_CALL remixapi_SetCameraMediumMaterial(const remixapi_CameraMediumInfo* info) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_SetCameraMediumMaterial);
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_CAMERA_MEDIUM_INFO) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  uint32_t uid = 0;
  if (info->medium) {
    MaterialHandle materialHandle(info->medium);
    if (!materialHandle.isValid()) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    uid = materialHandle.uid;
  }
  {
    ClientMessage c(Commands::RemixApi_SetCameraMediumMaterial);
    c.send_data(uid);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_SetConfigVariable(const char* var, const char* value) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_SetConfigVariable);
  if (!var || !value) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  {
    ClientMessage c(Commands::RemixApi_SetConfigVariable);
    send(c, var);
    send(c, value);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// The server runs the runtime of the same build, so the client answers from its own tables without a round trip.
// It answers for the newest caller's version (forwardingVersion), whatever order the process's callers initialised in.
remixapi_ErrorCode REMIXAPI_CALL bridge_QueryStructSupport(
  uint32_t            function,
  remixapi_StructType sType,
  uint32_t*           out_revision) {
  static_assert(std::is_same_v<decltype(&bridge_QueryStructSupport), PFN_remixapi_QueryStructSupport>);
  if (!out_revision || !remixapi_discovery::isKnownFunction(function)) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  *out_revision = remixapi_discovery::bridgeStructRevisionForVersion(function, sType, forwardingVersion());
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_TakeIgnoredStructs(
  remixapi_IgnoredStruct* out_entries,
  uint32_t                capacity,
  uint32_t*               out_count) {
  static_assert(std::is_same_v<decltype(&bridge_TakeIgnoredStructs), PFN_remixapi_TakeIgnoredStructs>);
  if (!out_count) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  *out_count = g_ignoredStructs.take(out_entries, capacity);
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// The server runtime's table is compiled in (remixapi_discovery::formatSupported). A client before 1.5 has no
// CreateMeshFromBuffers through the bridge, so no format is supported for it. REMIXAPI_FORMAT_USE_TEXTURE is known to
// clients of 1.6 or later, which get remixapi_TextureInfoHostImportEXT through the bridge. Unknown uses fail as in the
// runtime.
remixapi_ErrorCode REMIXAPI_CALL bridge_QueryFormatSupport(
  uint32_t       use,
  uint32_t       format,
  remixapi_Bool* out_supported) {
  static_assert(std::is_same_v<decltype(&bridge_QueryFormatSupport), PFN_remixapi_QueryFormatSupport>);
  if (!out_supported || !remixapi_discovery::isKnownFormatUse(use, carriesMaterials())) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  *out_supported = carriesVNext() && remixapi_discovery::formatSupported(use, format) ? 1 : 0;
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

// ---- v-next calls (docs/RemixApi.md, "v-next through the bridge") ----
// The client checks what it can and returns without waiting, so a failure that only the runtime finds shows only in
// the server's log. Buffer ids are checked here, since the client knows which ones it named.

remixapi_ErrorCode REMIXAPI_CALL bridge_CreateBufferFromData(
  const void*       data,
  uint64_t          size,
  remixapi_BufferId id,
  uint32_t          flags) {
  static_assert(std::is_same_v<decltype(&bridge_CreateBufferFromData), PFN_remixapi_CreateBufferFromData>);
  if (!data || size == 0 || size > UINT32_MAX || id == 0 || (flags & ~REMIXAPI_BUFFER_FLAG_IMMUTABLE) != 0) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  std::lock_guard<std::mutex> lock { g_vnextMutex };
  ClientBuffer named;
  named.size = size;
  if (!g_buffers.emplace(id, std::move(named)).second) {
    return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
  }
  // The bytes cross through the data channel, streamed when they are larger than one of its items.
  ClientMessage c(Commands::RemixApi_CreateBufferFromData);
  sendU64(c, id);
  c.send_many(flags, static_cast<uint32_t>(size));
  c.send_data(static_cast<uint32_t>(size), data);
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_ImportD3D9Buffer(
  void*             d3d9Buffer,
  remixapi_BufferId id,
  uint32_t          flags) {
  static_assert(std::is_same_v<decltype(&bridge_ImportD3D9Buffer), PFN_remixapi_ImportD3D9Buffer>);
  constexpr uint32_t kBothFlags = REMIXAPI_BUFFER_FLAG_IMMUTABLE | REMIXAPI_BUFFER_FLAG_HOST_WRITES;
  if (!d3d9Buffer || id == 0 || (flags & ~kBothFlags) != 0 || (flags & kBothFlags) == kBothFlags) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  // The object must be a buffer of the bridge's device. Its interface starts with the IDirect3DResource9 one, so
  // GetType tells which kind it is, and only the object's id crosses to the server.
  auto* const pResource = static_cast<IDirect3DResource9*>(d3d9Buffer);
  uintptr_t objectId = 0;
  uint64_t size = 0;
  switch (pResource->GetType()) {
    case D3DRTYPE_VERTEXBUFFER:
    {
      auto* const pBuffer = static_cast<Direct3DVertexBuffer9_LSS*>(static_cast<IDirect3DVertexBuffer9*>(pResource));
      objectId = pBuffer->getId();
      size = pBuffer->getDesc().Size;
      break;
    }
    case D3DRTYPE_INDEXBUFFER:
    {
      auto* const pBuffer = static_cast<Direct3DIndexBuffer9_LSS*>(static_cast<IDirect3DIndexBuffer9*>(pResource));
      objectId = pBuffer->getId();
      size = pBuffer->getDesc().Size;
      break;
    }
    default:
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  std::lock_guard<std::mutex> lock { g_vnextMutex };
  ClientBuffer named;
  named.size = size;
  if (!g_buffers.emplace(id, std::move(named)).second) {
    return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
  }
  ClientMessage c(Commands::RemixApi_ImportD3D9Buffer, objectId);
  sendU64(c, id);
  c.send_data(flags);
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_ReleaseBuffer(remixapi_BufferId id) {
  static_assert(std::is_same_v<decltype(&bridge_ReleaseBuffer), PFN_remixapi_ReleaseBuffer>);
  std::lock_guard<std::mutex> lock { g_vnextMutex };
  if (g_buffers.erase(id) == 0) {
    return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
  }
  ClientMessage c(Commands::RemixApi_ReleaseBuffer);
  sendU64(c, id);
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_CreateHostBuffer(
  uint64_t          size,
  remixapi_BufferId id,
  uint32_t          flags,
  void**            out_mapped) {
  static_assert(std::is_same_v<decltype(&bridge_CreateHostBuffer), PFN_remixapi_CreateHostBuffer>);
  if (!out_mapped || size == 0 || size > UINT32_MAX || id == 0 || flags != 0) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  *out_mapped = nullptr;
  // The host writes memory of its own process, which starts zeroed as the runtime's buffer does. BufferWritten copies
  // the ranges it names.
  ClientBuffer named;
  named.size = size;
  try {
    named.hostMemory = std::make_unique<uint8_t[]>(static_cast<size_t>(size));
  } catch (const std::bad_alloc&) {
    return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
  }
  void* const pMapped = named.hostMemory.get();
  std::lock_guard<std::mutex> lock { g_vnextMutex };
  if (!g_buffers.emplace(id, std::move(named)).second) {
    return REMIXAPI_ERROR_CODE_LIVE_OBJECT;
  }
  ClientMessage c(Commands::RemixApi_CreateHostBuffer);
  sendU64(c, id);
  c.send_many(static_cast<uint32_t>(size), flags);
  *out_mapped = pMapped;
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_BufferWritten(
  remixapi_BufferId id,
  uint64_t          offset,
  uint64_t          size) {
  static_assert(std::is_same_v<decltype(&bridge_BufferWritten), PFN_remixapi_BufferWritten>);
  // The lock keeps the memory alive while it is copied, against a ReleaseBuffer on another thread.
  std::lock_guard<std::mutex> lock { g_vnextMutex };
  const auto found = g_buffers.find(id);
  if (found == g_buffers.end()) {
    return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
  }
  const ClientBuffer& buffer = found->second;
  if (buffer.hostMemory == nullptr || offset > buffer.size) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  const uint64_t bytes = size != 0 ? size : buffer.size - offset;
  if (bytes == 0 || bytes > buffer.size - offset) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  // The range is copied here, so the host may write the memory again on return, as without the bridge: into a block of
  // the shared heap that the server reads, or into the data channel when the heap is off or full.
  const uint8_t* const pRange = buffer.hostMemory.get() + offset;
  SharedHeap::AllocId snapshot = SharedHeap::kInvalidId;
  if (GlobalOptions::getUseSharedHeap()) {
    snapshot = SharedHeap::allocate(static_cast<size_t>(bytes));
    if (snapshot != SharedHeap::kInvalidId) {
      memcpy(SharedHeap::getBuf(snapshot), pRange, static_cast<size_t>(bytes));
    }
  }
  {
    ClientMessage c(Commands::RemixApi_BufferWritten);
    sendU64(c, id);
    c.send_many(static_cast<uint32_t>(offset), static_cast<uint32_t>(bytes));
    if (snapshot != SharedHeap::kInvalidId) {
      c.send_many(1u, snapshot);
    } else {
      c.send_data(0u);
      c.send_data(static_cast<uint32_t>(bytes), pRange);
    }
  }
  if (snapshot != SharedHeap::kInvalidId) {
    // The server frees the block in command order, after it has read it.
    SharedHeap::deallocate(snapshot);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_CreateMeshFromBuffers(
  const remixapi_MeshDescInfo* info,
  remixapi_MeshHandle*         out_handle) {
  static_assert(std::is_same_v<decltype(&bridge_CreateMeshFromBuffers), PFN_remixapi_CreateMeshFromBuffers>);
  if (!out_handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_MESH_DESC_INFO || info->hash == 0 ||
      !info->streams_values || info->streams_count == 0 || !info->attributes_values || info->attributes_count == 0 ||
      !info->submeshes_values || info->submeshes_count == 0) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  if (!checkVNextChain(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, info->pNext,
                       (info->flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0)) {
    return REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT;
  }
  {
    std::lock_guard<std::mutex> lock { g_vnextMutex };
    g_vnextContentSent = true;
  }
  MeshHandle newHandle;
  {
    // The description, then each forwarded extension after a true Bool, then a false Bool and the bridge's handle.
    // Submesh materials cross as the bridge's own handles, which the server maps to the runtime's.
    ClientMessage c(Commands::RemixApi_CreateMeshFromBuffers);
    serializeAndSend<serialize::MeshDescInfo>(c, *info);
    forEachChainedStruct(info->pNext, [&](const void* pStruct) {
      if (!chainedStructForwarded(REMIXAPI_FUNCTION_CREATE_MESH_FROM_BUFFERS, pStruct)) {
        return;
      }
      if (getSType(pStruct) == REMIXAPI_STRUCT_TYPE_ASSET_KEY_EXT) {
        sendAssetKey(c, *static_cast<const remixapi_AssetKeyEXT*>(pStruct));
      } else {
        sendFlatStruct(c, pStruct);
      }
    });
    send(c, Bool::False);
    sendHandle(c, newHandle);
  }
  *out_handle = newHandle;
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_UpdateMeshFromBuffers(
  remixapi_MeshHandle            mesh,
  const remixapi_MeshUpdateInfo* info) {
  static_assert(std::is_same_v<decltype(&bridge_UpdateMeshFromBuffers), PFN_remixapi_UpdateMeshFromBuffers>);
  if (!mesh || !info || info->sType != REMIXAPI_STRUCT_TYPE_MESH_UPDATE_INFO ||
      (info->flags & ~REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  MeshHandle meshHandle(mesh);
  if (!meshHandle.isValid()) {
    return REMIXAPI_ERROR_CODE_UNKNOWN_OBJECT;
  }
  if (!checkVNextChain(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, info->pNext,
                       (info->flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0)) {
    return REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT;
  }
  ClientMessage c(Commands::RemixApi_UpdateMeshFromBuffers);
  sendHandle(c, meshHandle);
  serializeAndSend<serialize::MeshUpdateInfo>(c, *info);
  forEachChainedStruct(info->pNext, [&](const void* pStruct) {
    if (chainedStructForwarded(REMIXAPI_FUNCTION_UPDATE_MESH_FROM_BUFFERS, pStruct)) {
      sendFlatStruct(c, pStruct);
    }
  });
  send(c, Bool::False);
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_SetSceneConventions(const remixapi_SceneConventionsInfo* info) {
  static_assert(std::is_same_v<decltype(&bridge_SetSceneConventions), PFN_remixapi_SetSceneConventions>);
  constexpr uint32_t kKnownFlags = REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD | REMIXAPI_SCENE_CONVENTIONS_FLAG_FRONT_FACE_CCW |
                                   REMIXAPI_VNEXT_FLAG_STRICT_CHAIN;
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_SCENE_CONVENTIONS_INFO || (info->flags & ~kKnownFlags) != 0 ||
      info->matrixLayout > REMIXAPI_MATRIX_LAYOUT_COLUMN_MAJOR_4X4 || info->uvOrigin > REMIXAPI_UV_ORIGIN_BOTTOM_LEFT) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  const bool convertWorld = (info->flags & REMIXAPI_SCENE_CONVENTIONS_FLAG_CONVERT_WORLD) != 0;
  if (convertWorld && (!std::isfinite(info->unitsPerMeter) || info->unitsPerMeter < 0.f)) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  if (!checkVNextChain(REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS, info->pNext,
                       (info->flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0)) {
    return REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT;
  }
  std::lock_guard<std::mutex> lock { g_vnextMutex };
  if (g_conventionsSent || g_vnextContentSent) {
    return REMIXAPI_ERROR_CODE_ALREADY_EXISTS;
  }
  g_conventionsSent = true;
  ClientMessage c(Commands::RemixApi_SetSceneConventions);
  serializeAndSend<serialize::SceneConventionsInfo>(c, *info);
  forEachChainedStruct(info->pNext, [&](const void* pStruct) {
    if (chainedStructForwarded(REMIXAPI_FUNCTION_SET_SCENE_CONVENTIONS, pStruct)) {
      sendFlatStruct(c, pStruct);
    }
  });
  send(c, Bool::False);
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_DescribeInstances(
  const remixapi_InstanceDescInfo* infos,
  uint32_t                         count) {
  static_assert(std::is_same_v<decltype(&bridge_DescribeInstances), PFN_remixapi_DescribeInstances>);
  if (count == 0) {
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }
  if (!infos) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  // Nothing is sent unless every description passes the client's checks, as the runtime describes all or nothing.
  for (uint32_t i = 0; i < count; ++i) {
    if (infos[i].sType != REMIXAPI_STRUCT_TYPE_INSTANCE_DESC_INFO || infos[i].id == 0 || !infos[i].mesh) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
  }
  for (uint32_t i = 0; i < count; ++i) {
    if (!checkVNextChain(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, infos[i].pNext,
                         (infos[i].flags & REMIXAPI_VNEXT_FLAG_STRICT_CHAIN) != 0)) {
      return REMIXAPI_ERROR_CODE_UNSUPPORTED_STRUCT;
    }
  }
  {
    std::lock_guard<std::mutex> lock { g_vnextMutex };
    g_vnextContentSent = true;
  }
  // The count, then each description with its forwarded extensions, each list ended by a false Bool.
  ClientMessage c(Commands::RemixApi_DescribeInstances);
  c.send_data(count);
  for (uint32_t i = 0; i < count; ++i) {
    serializeAndSend<serialize::InstanceDescInfo>(c, infos[i]);
    forEachChainedStruct(infos[i].pNext, [&](const void* pStruct) {
      if (chainedStructForwarded(REMIXAPI_FUNCTION_DESCRIBE_INSTANCES, pStruct)) {
        sendInstanceExtension(c, pStruct);
      }
    });
    send(c, Bool::False);
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_UpdateInstances(
  const remixapi_InstanceUpdate* updates,
  uint32_t                       count) {
  static_assert(std::is_same_v<decltype(&bridge_UpdateInstances), PFN_remixapi_UpdateInstances>);
  if (count == 0) {
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }
  if (!updates) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  constexpr uint32_t kKnownFlags = REMIXAPI_INSTANCE_UPDATE_TRANSFORM | REMIXAPI_INSTANCE_UPDATE_VISIBILITY |
                                   REMIXAPI_INSTANCE_UPDATE_MATERIAL | REMIXAPI_INSTANCE_UPDATE_TEXTURE_TRANSFORM |
                                   REMIXAPI_INSTANCE_UPDATE_CATEGORIES | REMIXAPI_INSTANCE_UPDATE_STREAM;
  // The tint bit was reserved before 1.6, as in the runtime.
  const uint32_t knownFlags = kKnownFlags | (carriesMaterials() ? REMIXAPI_INSTANCE_UPDATE_TINT : 0u);
  for (uint32_t i = 0; i < count; ++i) {
    if (updates[i].id == 0 || (updates[i].flags & ~knownFlags) != 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if ((updates[i].flags & REMIXAPI_INSTANCE_UPDATE_TINT) != 0 &&
        !(std::isfinite(updates[i].tint[0]) && std::isfinite(updates[i].tint[1]) &&
          std::isfinite(updates[i].tint[2]) && std::isfinite(updates[i].tint[3]))) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
  }
  // The count, then one item that holds the serialized updates one after another. Materials cross as the bridge's
  // own handles, which the server maps to the runtime's.
  ClientMessage c(Commands::RemixApi_UpdateInstances);
  c.send_data(count);
  const uint32_t itemSize = serialize::InstanceUpdate::s_kSize;
  if (uint8_t* const pBlob = c.begin_data_blob(size_t(itemSize) * count)) {
    for (uint32_t i = 0; i < count; ++i) {
      const serialize::InstanceUpdate update(updates[i]);
      update.serialize(pBlob + size_t(itemSize) * i);
    }
    c.end_data_blob();
  }
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_DestroyInstances(
  const uint64_t* ids,
  uint32_t        count) {
  static_assert(std::is_same_v<decltype(&bridge_DestroyInstances), PFN_remixapi_DestroyInstances>);
  if (count == 0) {
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }
  if (!ids) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  ClientMessage c(Commands::RemixApi_DestroyInstances);
  c.send_data(count);
  c.send_data(count * static_cast<uint32_t>(sizeof(uint64_t)), ids);
  return REMIXAPI_ERROR_CODE_SUCCESS;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_ImportD3D9TextureVNext(
  void*                   d3d9Texture,
  uint64_t                hash,
  uint32_t                encoding,
  uint32_t                flags,
  uint64_t*               out_hash,
  remixapi_TextureHandle* out_handle) {
  static_assert(std::is_same_v<decltype(&bridge_ImportD3D9TextureVNext), PFN_remixapi_ImportD3D9TextureVNext>);
  constexpr uint32_t kKnownFlags = REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH | REMIXAPI_D3D9_TEXTURE_IMPORT_IN_PLACE |
                                   REMIXAPI_D3D9_TEXTURE_IMPORT_SRGB | REMIXAPI_D3D9_TEXTURE_IMPORT_OPAQUE_ALPHA;
  if (!d3d9Texture || !out_handle || (flags & ~kKnownFlags) != 0 ||
      encoding > REMIXAPI_TEXTURE_ENCODING_SMOOTHNESS_IN_GREEN) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  const bool runtimeHash = (flags & REMIXAPI_D3D9_TEXTURE_IMPORT_RUNTIME_HASH) != 0;
  if (runtimeHash != (hash == 0)) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  *out_handle = nullptr;
  if (out_hash) {
    *out_hash = 0;
  }
  // The object must be a 2D texture of the bridge's device, and only its id crosses to the server.
  auto* const pResource = static_cast<IDirect3DResource9*>(d3d9Texture);
  if (pResource->GetType() != D3DRTYPE_TEXTURE) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  auto* const pTexture = static_cast<Direct3DTexture9_LSS*>(static_cast<IDirect3DTexture9*>(pResource));
  const uintptr_t objectId = pTexture->getId();

  // Only the runtime knows its hash, so a call that asks for it waits for the server's answer.
  const bool waits = runtimeHash && out_hash != nullptr;
  TextureHandle newHandle;
  if (!waits) {
    ClientMessage c(Commands::RemixApi_ImportD3D9TextureVNext, objectId);
    sendU64(c, hash);
    c.send_many(encoding, flags, 0u);
    sendHandle(c, newHandle);
    *out_handle = newHandle;
    if (out_hash) {
      *out_hash = hash;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DeviceBridge::ResponseTransaction responseTransaction;
  UID currentUID = 0;
  {
    ClientMessage c(Commands::RemixApi_ImportD3D9TextureVNext, objectId);
    currentUID = c.get_uid();
    sendU64(c, hash);
    c.send_many(encoding, flags, 1u);
    sendHandle(c, newHandle);
  }
  WAIT_FOR_SERVER_RESPONSE("remixapi_ImportD3D9TextureVNext", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
  const remixapi_ErrorCode result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
  const uint32_t hashLo = DeviceBridge::get_data();
  const uint32_t hashHi = DeviceBridge::get_data();
  DeviceBridge::pop_front();
  if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
    *out_handle = newHandle;
    *out_hash = (uint64_t(hashHi) << 32) | uint64_t(hashLo);
  }
  return result;
}

remixapi_ErrorCode REMIXAPI_CALL bridge_GetVramStats(remixapi_VramStats* out_stats) {
  static_assert(std::is_same_v<decltype(&bridge_GetVramStats), PFN_remixapi_GetVramStats>);
  if (!out_stats) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  *out_stats = {};
  DeviceBridge::ResponseTransaction responseTransaction;
  UID currentUID = 0;
  {
    ClientMessage c(Commands::RemixApi_GetVramStats);
    currentUID = c.get_uid();
  }
  WAIT_FOR_SERVER_RESPONSE("remixapi_GetVramStats", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
  const auto result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
  void* pStats = nullptr;
  const uint32_t statsSize = DeviceBridge::get_data(&pStats);
  const bool valid = pStats != nullptr && statsSize == sizeof(*out_stats);
  if (valid) {
    memcpy(out_stats, pStats, sizeof(*out_stats));
  }
  DeviceBridge::pop_front();
  return valid ? result : REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_dxvk_CreateD3D9(
  remixapi_Bool       editorModeEnabled,
  IDirect3D9Ex**      out_pD3D9) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_dxvk_CreateD3D9);
  Logger::err("[remixapi_dxvk_CreateD3D9] Not yet supported. Device used by Remix API defaults to "
                                         "most recently created by client application.");
  *out_pD3D9 = nullptr;
  return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_dxvk_RegisterD3D9Device(IDirect3DDevice9Ex* d3d9Device) {
  ASSERT_REMIXAPI_PFN_TYPE(remixapi_dxvk_RegisterD3D9Device);
  if (!d3d9Device) {
    return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  }
  Logger::err("[remixapi_dxvk_RegisterD3D9Device] Not yet supported. Device used by Remix API defaults to "
                                                 "most recently created by client application.");
  return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
}

// Asks the server whether the runtime initialized its API.
// Returns success when the server has not started yet, which it does in the game's first Direct3DCreate9.
static remixapi_ErrorCode getServerInitializationStatus() {
  if (BridgeState::getServerState() != BridgeState::ProcessState::Running) {
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }
  DeviceBridge::ResponseTransaction responseTransaction;
  UID currentUID = 0;
  {
    ClientMessage c(Commands::RemixApi_GetInitializationStatus);
    currentUID = c.get_uid();
  }
  WAIT_FOR_SERVER_RESPONSE("remixapi_InitializeLibrary", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
  const auto status = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
  DeviceBridge::pop_front();
  return status;
}

// https://stackoverflow.com/a/27490954
constexpr bool strings_equal(char const * a, char const * b) {
  return *a == *b && (*a == '\0' || strings_equal(a + 1, b + 1));
}

extern "C" {

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_InitializeLibrary(
    const remixapi_InitializeLibraryInfo* info,
    remixapi_Interface*                   out_result) {

    static_assert(strings_equal(__func__, remixapi::exported_func_name::initRemixApi));
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_InitializeLibrary);
    
    if (!GlobalOptions::getExposeRemixApi()) {
      Logger::err("Remix API is not enabled. This is currently an experimental feature and must be explicitly enabled \
                   in the `bridge.conf`. Please set `exposeRemixApi = True` if you are sure you want it enabled.");
      return REMIXAPI_ERROR_CODE_NOT_INITIALIZED;
    }
    if (!info || info->sType != REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (!out_result) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    // The module that called, for the log: several modules of one game may initialise the API.
    const std::string caller = remixapi::moduleNameAt(_ReturnAddress());
    if (!isRemixApiVersionCompatible(info->version)) {
      Logger::err("[remixapi_InitializeLibrary] " + caller + " asked for Remix API version " +
                  remixapi::versionText(info->version) + ", which this bridge does not serve. It runs without the API.");
      return REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION;
    }
    const remixapi_ErrorCode serverStatus = getServerInitializationStatus();
    if (serverStatus != REMIXAPI_ERROR_CODE_SUCCESS) {
      Logger::err("[remixapi_InitializeLibrary] The runtime did not initialize its API (error " +
                  std::to_string(static_cast<uint32_t>(serverStatus)) + "). " + caller + " runs without it.");
      return serverStatus;
    }

    auto interf = remixapi_Interface {};
    const bool vnext = info->version >= kVNextBridgeVersion;
    {
      // interf.Startup = remixapi_Startup;
      // interf.Shutdown = remixapi_Shutdown;
      // interf.Present = remixapi_Present;
      interf.CreateMaterial = remixapi_CreateMaterial;
      interf.DestroyMaterial = remixapi_DestroyMaterial;
      interf.CreateTexture = remixapi_CreateTexture;
      interf.DestroyTexture = remixapi_DestroyTexture;
      interf.CreateMesh = remixapi_CreateMesh;
      interf.CreateMeshBatched = bridge_CreateMeshBatched;
      interf.DestroyMesh = remixapi_DestroyMesh;
      interf.GetVramStats = bridge_GetVramStats;
      interf.SetupCamera = remixapi_SetupCamera;
      interf.SetCameraMediumMaterial = remixapi_SetCameraMediumMaterial;
      interf.DrawInstance = remixapi_DrawInstance;
      interf.CreateLight = remixapi_CreateLight;
      interf.DestroyLight = remixapi_DestroyLight;
      interf.DrawLightInstance = remixapi_DrawLightInstance;
      interf.SetConfigVariable = remixapi_SetConfigVariable;
      interf.dxvk_CreateD3D9 = remixapi_dxvk_CreateD3D9;
      interf.dxvk_RegisterD3D9Device = remixapi_dxvk_RegisterD3D9Device;
      // SetUIState is a stub that returns a safe default, so that the slot is not null.
      // AutoInstancePersistentLights, UpdateLightDefinition, SetGameValue and GetGameValue are forwarded.
      interf.GetUIState                   = remixapi_GetUIState;
      interf.SetUIState                   = remixapi_SetUIState;
      interf.AutoInstancePersistentLights = remixapi_AutoInstancePersistentLights;
      interf.UpdateLightDefinition        = remixapi_UpdateLightDefinition;
      interf.SetGameValue                 = remixapi_SetGameValue;
      interf.GetGameValue                 = remixapi_GetGameValue;
      interf.QueryStructSupport           = bridge_QueryStructSupport;
      interf.TakeIgnoredStructs           = bridge_TakeIgnoredStructs;
      interf.QueryFormatSupport           = bridge_QueryFormatSupport;
      // The v-next slots are filled for clients of version 1.5 or later. Older clients keep them null, and
      // QueryStructSupport and QueryFormatSupport answer them as before. ImportD3D11Buffer stays null: a 32-bit game
      // has no D3D11 device behind the bridge.
      if (vnext) {
        interf.CreateBufferFromData       = bridge_CreateBufferFromData;
        interf.ReleaseBuffer              = bridge_ReleaseBuffer;
        interf.CreateMeshFromBuffers      = bridge_CreateMeshFromBuffers;
        interf.CreateHostBuffer           = bridge_CreateHostBuffer;
        interf.BufferWritten              = bridge_BufferWritten;
        interf.UpdateMeshFromBuffers      = bridge_UpdateMeshFromBuffers;
        interf.SetSceneConventions        = bridge_SetSceneConventions;
        interf.DescribeInstances          = bridge_DescribeInstances;
        interf.UpdateInstances            = bridge_UpdateInstances;
        interf.DestroyInstances           = bridge_DestroyInstances;
        interf.ImportD3D9Buffer           = bridge_ImportD3D9Buffer;
        interf.ImportD3D9TextureVNext     = bridge_ImportD3D9TextureVNext;
      }
      // interf.dxvk_GetExternalSwapchain = remixapi_dxvk_GetExternalSwapchain;
      // interf.dxvk_GetVkImage = remixapi_dxvk_GetVkImage;
      // interf.dxvk_CopyRenderingOutput = remixapi_dxvk_CopyRenderingOutput;
      // interf.dxvk_SetDefaultOutput = remixapi_dxvk_SetDefaultOutput;
      // interf.pick_RequestObjectPicking = remixapi_pick_RequestObjectPicking;
      // interf.pick_HighlightObjects = remixapi_pick_HighlightObjects;
    }

    // Older apps allocate a shorter interface, so only the prefix they know is written.
    std::memcpy(out_result, &interf, remixapi_version::clientInterfaceSize(info->version));
    remixapi::noteClientVersion(info->version, caller);
    remixapi::g_bInterfaceInitialized = true;

    return REMIXAPI_ERROR_CODE_SUCCESS;
  }
  
  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_RegisterCallbacks(
    PFN_remixapi_BridgeCallback beginSceneCallback,
    PFN_remixapi_BridgeCallback endSceneCallback,
    PFN_remixapi_BridgeCallback presentCallback) {

    static_assert(strings_equal(__func__, remixapi::exported_func_name::registerCallbacks));
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_RegisterCallbacks);

    remixapi::g_beginSceneCallback = beginSceneCallback;
    remixapi::g_endSceneCallback = endSceneCallback;
    remixapi::g_presentCallback = presentCallback;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // ---- Remix Plus API entry points ----
  // They fill slots of remixapi_Interface that the runtime also has (rtx_remix_api.cpp).
  // A stub logs once, the first time it is called.

  // The server tells the client only whether a menu is open, so any open menu reports ADVANCED.
  DLLEXPORT remixapi_UIState __stdcall remixapi_GetUIState(void) {
    return RemixState::isUIActive() ? REMIXAPI_UI_STATE_ADVANCED : REMIXAPI_UI_STATE_NONE;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_SetUIState(remixapi_UIState state) {
    (void) state;
    static bool warned = false;
    if (!warned) {
      Logger::warn("[remixapi_SetUIState] Bridge stub: no-op. "
                   "Remix UI state changes are not yet plumbed through the bridge.");
      warned = true;
    }
    return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
  }

  // Returns without waiting for the server, as the other forwarded calls do.
  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_AutoInstancePersistentLights(void) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_AutoInstancePersistentLights);
    ClientMessage c(Commands::RemixApi_AutoInstancePersistentLights);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // Makes the checks the runtime makes before it queues the update, and returns without waiting for the server.
  // The update applies at the game's next Present.
  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_UpdateLightDefinition(
    remixapi_LightHandle      handle,
    const remixapi_LightInfo* info) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_UpdateLightDefinition);
    if (!handle || !info || info->sType != REMIXAPI_STRUCT_TYPE_LIGHT_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    LightHandle lightHandle(handle);
    if (!lightHandle.isValid()) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    {
      ClientMessage c(Commands::RemixApi_UpdateLightDefinition);
      sendLightInfo(c, *info, "remixapi_UpdateLightDefinition", REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION);
      sendHandle(c, lightHandle);
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // Makes the checks the runtime makes, and returns without waiting for the server.
  // Commands arrive in order, so a later GetGameValue reads the new value.
  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_SetGameValue(
    const char* key,
    const char* value) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_SetGameValue);
    if (key == nullptr || key[0] == '\0') {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (value == nullptr) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    ClientMessage c(Commands::RemixApi_SetGameValue);
    send(c, key);
    send(c, value);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_GetGameValue(
    const char* key,
    char*       out_buffer,
    uint32_t    in_buffer_size,
    uint32_t*   out_actual_size) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_GetGameValue);
    if (key == nullptr || key[0] == '\0') {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (out_actual_size == nullptr) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (in_buffer_size > 0 && out_buffer == nullptr) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    DeviceBridge::ResponseTransaction responseTransaction;

    UID currentUID = 0;
    {
      ClientMessage c(Commands::RemixApi_GetGameValue);
      currentUID = c.get_uid();
      send(c, key);
      c.send_data(in_buffer_size);
    }
    WAIT_FOR_SERVER_RESPONSE("remixapi_GetGameValue", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
    const remixapi_ErrorCode result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
    const uint32_t actual = DeviceBridge::get_data();
    *out_actual_size = actual;
    if (result == REMIXAPI_ERROR_CODE_SUCCESS && actual > 0 && in_buffer_size >= actual) {
      // Server sent the value bytes when the call succeeded and the caller's buffer was large enough (the exact
      // condition sv/main.cpp RemixApi_GetGameValue uses; any other condition would leave the response data out of step).
      void* value_ptr = nullptr;
      const uint32_t value_size = DeviceBridge::get_data(&value_ptr);
      (void) value_size;
      memcpy(out_buffer, value_ptr, actual);
    }
    DeviceBridge::pop_front();
    return result;
  }

  // ---- Retained instances (remix_c.h, "Retained instances") ----
  // Every call is one asynchronous message. The client names the handles itself, so a create does not wait for the
  // server, which maps each one to the runtime's handle. A failure that only the runtime finds shows only in the
  // server's log, and later calls with that handle are dropped there.

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_CreateRetainedInstances(
    const remixapi_InstanceInfo* infos,
    uint32_t                     count,
    uint64_t*                    out_handles) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_CreateRetainedInstances);
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!infos || !out_handles) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (infos[i].sType != REMIXAPI_STRUCT_TYPE_INSTANCE_INFO || !infos[i].mesh) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    const uint64_t firstHandle = g_nextRetainedHandle.fetch_add(count, std::memory_order_relaxed);
    ClientMessage c(Commands::RemixApi_CreateRetainedInstances);
    sendU64(c, firstHandle);
    c.send_data(count);
    for (uint32_t i = 0; i < count; ++i) {
      sendInstanceInfo(c, infos[i], "remixapi_CreateRetainedInstances", REMIXAPI_FUNCTION_RETAINED_INSTANCE);
      out_handles[i] = firstHandle + i;
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_CreateRetainedInstance(
    const remixapi_InstanceInfo* info,
    uint64_t*                    out_handle) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_CreateRetainedInstance);
    return remixapi_CreateRetainedInstances(info, 1, out_handle);
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_UpdateRetainedInstance(
    uint64_t                     handle,
    const remixapi_InstanceInfo* info) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_UpdateRetainedInstance);
    if (!isRetainedHandle(handle) || !info || info->sType != REMIXAPI_STRUCT_TYPE_INSTANCE_INFO || !info->mesh) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    ClientMessage c(Commands::RemixApi_UpdateRetainedInstance);
    sendU64(c, handle);
    sendInstanceInfo(c, *info, "remixapi_UpdateRetainedInstance", REMIXAPI_FUNCTION_RETAINED_INSTANCE);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_UpdateRetainedInstances(
    const remixapi_RetainedInstanceUpdate* updates,
    uint32_t                               count) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_UpdateRetainedInstances);
    // The array crosses as its bytes.
    static_assert(sizeof(remixapi_RetainedInstanceUpdate) == 64 && offsetof(remixapi_RetainedInstanceUpdate, visible) == 60,
                  "remixapi_RetainedInstanceUpdate must have the same layout on x86 and x64");
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!updates) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (!isRetainedHandle(updates[i].handle)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    ClientMessage c(Commands::RemixApi_UpdateRetainedInstances);
    c.send_data(count);
    c.send_data(count * static_cast<uint32_t>(sizeof(remixapi_RetainedInstanceUpdate)), updates);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_DestroyRetainedInstances(
    const uint64_t* handles,
    uint32_t        count) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_DestroyRetainedInstances);
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (!handles) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    ClientMessage c(Commands::RemixApi_DestroyRetainedInstances);
    c.send_data(count);
    c.send_data(count * static_cast<uint32_t>(sizeof(uint64_t)), handles);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // The origin crosses as three floats, or as an empty item when the host passes none.
  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_DrawRetainedInstances(const float* sceneOrigin) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_DrawRetainedInstances);
    ClientMessage c(Commands::RemixApi_DrawRetainedInstances);
    c.send_data(sceneOrigin != nullptr ? 3u * static_cast<uint32_t>(sizeof(float)) : 0u, sceneOrigin);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // ---- Host settings (remix_c.h, "Host settings") ----
  // Register, Set and Clear are asynchronous messages. The reads are all answered by PollHostSettings.

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_RegisterHostSetting(
    const remixapi_HostSettingInfo* info,
    remixapi_HostSettingHandle*     out_handle) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_RegisterHostSetting);
    if (out_handle) {
      *out_handle = 0;
    }
    // The checks the runtime makes, so that a setting it refuses gets no handle.
    if (!info || !out_handle || info->structSize < sizeof(remixapi_HostSettingInfo) || !info->key || !info->key[0] ||
        info->type > REMIXAPI_HOST_SETTING_TYPE_ACTION ||
        (info->type == REMIXAPI_HOST_SETTING_TYPE_ENUM && (!info->enumLabels || info->enumCount == 0))) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    std::lock_guard<std::mutex> lock { g_hostSettingsMutex };
    const auto named = g_hostSettingHandles.try_emplace(info->key, g_nextHostSettingHandle);
    if (named.second) {
      ++g_nextHostSettingHandle;
    }
    const remixapi_HostSettingHandle handle = named.first->second;
    const uint32_t enumCount = info->type == REMIXAPI_HOST_SETTING_TYPE_ENUM ? info->enumCount : 0u;
    const double values[5] = { info->minValue, info->maxValue, info->step, info->defaultValue, info->currentValue };
    // An absent string crosses as an empty item.
    const auto sendString = [](ClientMessage& c, const char* str) {
      c.send_data(str != nullptr ? static_cast<uint32_t>(strlen(str)) + 1 : 0u, str);
    };
    {
      ClientMessage c(Commands::RemixApi_RegisterHostSetting);
      c.send_many(handle, static_cast<uint32_t>(info->type), info->flags);
      c.send_data(static_cast<uint32_t>(sizeof(values)), values);
      sendString(c, info->key);
      sendString(c, info->label);
      sendString(c, info->section);
      sendString(c, info->tooltip);
      c.send_data(enumCount);
      for (uint32_t i = 0; i < enumCount; ++i) {
        sendString(c, info->enumLabels[i]);
      }
    }
    *out_handle = handle;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_SetHostSettingValue(
    remixapi_HostSettingHandle handle,
    double                     value) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_SetHostSettingValue);
    std::lock_guard<std::mutex> lock { g_hostSettingsMutex };
    if (handle == 0 || handle >= g_nextHostSettingHandle) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    ClientMessage c(Commands::RemixApi_SetHostSettingValue);
    c.send_data(handle);
    c.send_data(static_cast<uint32_t>(sizeof(value)), &value);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT void __stdcall remixapi_ClearHostSettings(void) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_ClearHostSettings);
    std::lock_guard<std::mutex> lock { g_hostSettingsMutex };
    g_hostSettingHandles.clear();
    ClientMessage c(Commands::RemixApi_ClearHostSettings);
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_PollHostSettings(
    uint64_t                          last_generation,
    uint64_t*                         out_generation,
    double*                           out_values,
    const remixapi_HostSettingHandle* handles,
    uint32_t                          count) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_PollHostSettings);
    if (!out_generation || (count != 0 && (!out_values || !handles))) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    // A round trip waits for the server to work through every command before it, so the generation that the server
    // published at its last Present answers the common case of no change.
    if (const auto* const pBlock = bridge_util::QueryResults::block()) {
      if (last_generation != ~0ull && pBlock->hostSettingsPublished.load(std::memory_order_acquire) &&
          pBlock->hostSettingsGeneration.load(std::memory_order_relaxed) == static_cast<uint32_t>(last_generation)) {
        *out_generation = last_generation;
        return REMIXAPI_ERROR_CODE_SUCCESS;
      }
    }

    DeviceBridge::ResponseTransaction responseTransaction;
    UID currentUID = 0;
    {
      ClientMessage c(Commands::RemixApi_PollHostSettings);
      currentUID = c.get_uid();
      sendU64(c, last_generation);
      c.send_data(count);
      c.send_data(count * static_cast<uint32_t>(sizeof(remixapi_HostSettingHandle)), handles);
    }
    WAIT_FOR_SERVER_RESPONSE("remixapi_PollHostSettings", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
    const auto result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
    const uint32_t generationLo = DeviceBridge::get_data();
    const uint32_t generationHi = DeviceBridge::get_data();
    // The values are an empty item when the generation did not change.
    void* pValues = nullptr;
    const uint32_t valuesSize = DeviceBridge::get_data(&pValues);
    if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
      *out_generation = (uint64_t(generationHi) << 32) | uint64_t(generationLo);
      if (count != 0 && pValues != nullptr && valuesSize == count * sizeof(double)) {
        memcpy(out_values, pValues, valuesSize);
      }
    }
    DeviceBridge::pop_front();
    return result;
  }

  DLLEXPORT uint64_t __stdcall remixapi_GetHostSettingsGeneration(void) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_GetHostSettingsGeneration);
    uint64_t generation = 0;
    remixapi_PollHostSettings(~0ull, &generation, nullptr, nullptr, 0);
    return generation;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_GetHostSettingValue(
    remixapi_HostSettingHandle handle,
    double*                    out_value) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_GetHostSettingValue);
    if (!out_value || handle == 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    uint64_t generation = 0;
    double value = NAN;
    const remixapi_ErrorCode result = remixapi_PollHostSettings(~0ull, &generation, &value, &handle, 1);
    if (result != REMIXAPI_ERROR_CODE_SUCCESS) {
      return result;
    }
    // An unknown handle reads as NaN.
    if (std::isnan(value)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    *out_value = value;
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // ---- Color grading (remix_c.h, "Color grading") ----
  // The grade fields cross the bridge as 16 floats: the matrix, the balance, saturation, contrast, anchor and shoulder.

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_SetColorGradePreset(const char* name, float blendSeconds) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_SetColorGradePreset);
    if (name == nullptr || !(blendSeconds >= 0.0f) || blendSeconds == INFINITY) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    DeviceBridge::ResponseTransaction responseTransaction;
    UID currentUID = 0;
    {
      ClientMessage c(Commands::RemixApi_SetColorGradePreset);
      currentUID = c.get_uid();
      send(c, name);
      send(c, blendSeconds);
    }
    WAIT_FOR_SERVER_RESPONSE("remixapi_SetColorGradePreset", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
    const remixapi_ErrorCode result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
    DeviceBridge::pop_front();
    return result;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_SetColorGrade(const remixapi_ColorGradeEXT* grade, float blendSeconds) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_SetColorGrade);
    if (grade == nullptr || grade->sType != REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (grade->version != REMIXAPI_COLOR_GRADE_VERSION) {
      return REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION;
    }
    if (!(blendSeconds >= 0.0f) || blendSeconds == INFINITY) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    float fields[16];
    memcpy(fields, grade->matrix, sizeof(float) * 9);
    memcpy(fields + 9, grade->balance, sizeof(float) * 3);
    fields[12] = grade->saturation;
    fields[13] = grade->contrast;
    fields[14] = grade->anchor;
    fields[15] = grade->shoulder;
    {
      ClientMessage c(Commands::RemixApi_SetColorGrade);
      c.send_data(sizeof(fields), fields);
      send(c, blendSeconds);
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_MixColorGradePresets(const char* nameA, const char* nameB, float weight) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_MixColorGradePresets);
    if (nameA == nullptr || nameB == nullptr || !(weight >= 0.0f && weight <= 1.0f)) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    DeviceBridge::ResponseTransaction responseTransaction;
    UID currentUID = 0;
    {
      ClientMessage c(Commands::RemixApi_MixColorGradePresets);
      currentUID = c.get_uid();
      send(c, nameA);
      send(c, nameB);
      send(c, weight);
    }
    WAIT_FOR_SERVER_RESPONSE("remixapi_MixColorGradePresets", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
    const remixapi_ErrorCode result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
    DeviceBridge::pop_front();
    return result;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_GetColorGrade(remixapi_ColorGradeEXT* out) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_GetColorGrade);
    if (out == nullptr || out->sType != REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (out->version != REMIXAPI_COLOR_GRADE_VERSION) {
      return REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION;
    }
    DeviceBridge::ResponseTransaction responseTransaction;
    UID currentUID = 0;
    {
      ClientMessage c(Commands::RemixApi_GetColorGrade);
      currentUID = c.get_uid();
    }
    WAIT_FOR_SERVER_RESPONSE("remixapi_GetColorGrade", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
    const remixapi_ErrorCode result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
    if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
      // The server sends the 16 floats only on success.
      void* fields = nullptr;
      const uint32_t size = DeviceBridge::get_data(&fields);
      if (size == sizeof(float) * 16) {
        const float* f = static_cast<const float*>(fields);
        memcpy(out->matrix, f, sizeof(float) * 9);
        memcpy(out->balance, f + 9, sizeof(float) * 3);
        out->saturation = f[12];
        out->contrast = f[13];
        out->anchor = f[14];
        out->shoulder = f[15];
      }
    }
    DeviceBridge::pop_front();
    return result;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_SaveColorGradePreset(const char* name, const remixapi_ColorGradeEXT* grade) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_SaveColorGradePreset);
    if (name == nullptr || grade == nullptr || grade->sType != REMIXAPI_STRUCT_TYPE_COLOR_GRADE_EXT) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    if (grade->version != REMIXAPI_COLOR_GRADE_VERSION) {
      return REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION;
    }
    float fields[16];
    memcpy(fields, grade->matrix, sizeof(float) * 9);
    memcpy(fields + 9, grade->balance, sizeof(float) * 3);
    fields[12] = grade->saturation;
    fields[13] = grade->contrast;
    fields[14] = grade->anchor;
    fields[15] = grade->shoulder;
    DeviceBridge::ResponseTransaction responseTransaction;
    UID currentUID = 0;
    {
      ClientMessage c(Commands::RemixApi_SaveColorGradePreset);
      currentUID = c.get_uid();
      send(c, name);
      c.send_data(sizeof(fields), fields);
    }
    WAIT_FOR_SERVER_RESPONSE("remixapi_SaveColorGradePreset", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
    const remixapi_ErrorCode result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
    DeviceBridge::pop_front();
    return result;
  }

  // ---- Updates of live materials and textures (remix_c.h) ----
  // Both make the checks they can and return without waiting for the server.

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_UpdateMaterial(remixapi_MaterialHandle handle, const remixapi_MaterialInfo* info) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_UpdateMaterial);
    const MaterialHandle materialHandle(handle);
    if (!materialHandle.isValid() || info == nullptr || info->sType != REMIXAPI_STRUCT_TYPE_MATERIAL_INFO) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    ClientMessage c(Commands::RemixApi_UpdateMaterial);
    sendHandle(c, materialHandle);
    sendMaterialInfo(c, *info, "remixapi_UpdateMaterial");
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_UpdateTexture(const remixapi_TextureUpdateInfo* infos, uint32_t count) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_UpdateTexture);
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (infos == nullptr) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }

    // The runtime's checks. An error applies nothing from the batch, so nothing is sent before all of it is checked.
    std::vector<uint32_t> elementSizes(count);
    {
      std::lock_guard lock(g_textureLayoutsMutex);
      for (uint32_t i = 0; i < count; ++i) {
        const remixapi_TextureUpdateInfo& update = infos[i];
        const auto layout = g_textureLayouts.find(TextureHandle(update.texture).uid);
        if (layout == g_textureLayouts.end() || (update.rects_count != 0 && update.rects_values == nullptr)) {
          return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
        }
        const TextureLayout& texture = layout->second;
        if (texture.elementSize == 0) {
          return REMIXAPI_ERROR_CODE_FEATURE_UNAVAILABLE;
        }
        elementSizes[i] = texture.elementSize;
        for (uint32_t r = 0; r < update.rects_count; ++r) {
          const remixapi_TextureUpdateRect& rect = update.rects_values[r];
          const uint64_t rowBytes = uint64_t(rect.width) * texture.elementSize;
          if (rect.pixels == nullptr || rect.width == 0 || rect.height == 0 ||
              rect.width > texture.width || rect.x > texture.width - rect.width ||
              rect.height > texture.height || rect.y > texture.height - rect.height ||
              (rect.rowPitch != 0 && rect.rowPitch < rowBytes) || rowBytes * rect.height > UINT32_MAX) {
            return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
          }
        }
      }
    }

    // Each rectangle crosses as its position and size, its bytes per row and its rows, tightly packed.
    std::vector<uint8_t> packed;
    ClientMessage c(Commands::RemixApi_UpdateTexture);
    c.send_data(count);
    for (uint32_t i = 0; i < count; ++i) {
      const remixapi_TextureUpdateInfo& update = infos[i];
      sendHandle(c, TextureHandle(update.texture));
      c.send_data(update.rects_count);
      for (uint32_t r = 0; r < update.rects_count; ++r) {
        const remixapi_TextureUpdateRect& rect = update.rects_values[r];
        const uint32_t rowBytes = rect.width * elementSizes[i];
        const uint32_t size = rowBytes * rect.height;
        c.send_many(rect.x, rect.y, rect.width, rect.height, rowBytes);
        if (rect.rowPitch == 0 || rect.rowPitch == rowBytes) {
          c.send_data(size, rect.pixels);
          continue;
        }
        packed.resize(size);
        for (uint32_t row = 0; row < rect.height; ++row) {
          memcpy(packed.data() + size_t(row) * rowBytes, static_cast<const uint8_t*>(rect.pixels) + size_t(row) * rect.rowPitch, rowBytes);
        }
        c.send_data(size, packed.data());
      }
    }
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  // ---- Config layers (remix_c.h) ----
  // The handles are the runtime's own.

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_CreateConfigLayer(const remixapi_ConfigLayerInfoEXT* info, uint64_t* out_handle) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_CreateConfigLayer);
    if (out_handle == nullptr || info == nullptr || info->sType != REMIXAPI_STRUCT_TYPE_CONFIG_LAYER_INFO_EXT) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    const bool hasFile = info->confPath != nullptr && info->confPath[0] != L'\0';
    const bool inMemory = info->values_values != nullptr || info->values_count != 0 || info->layerName != nullptr;
    if (hasFile == inMemory || (inMemory && (info->layerName == nullptr || info->values_values == nullptr || info->values_count == 0))) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    for (uint32_t i = 0; i < info->values_count; ++i) {
      if (info->values_values[i].key == nullptr || info->values_values[i].value == nullptr) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }

    // The two processes can have different working folders, so a relative path is resolved here.
    std::wstring path;
    if (hasFile) {
      path.resize(GetFullPathNameW(info->confPath, 0, nullptr, nullptr));
      path.resize(GetFullPathNameW(info->confPath, static_cast<DWORD>(path.size()), path.data(), nullptr));
      if (path.empty()) {
        return REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
      }
    }

    DeviceBridge::ResponseTransaction responseTransaction;
    UID currentUID = 0;
    {
      ClientMessage c(Commands::RemixApi_CreateConfigLayer);
      currentUID = c.get_uid();
      c.send_data(static_cast<uint32_t>(path.size() * sizeof(wchar_t)), path.data());
      c.send_data(info->values_count);
      if (inMemory) {
        send(c, info->layerName);
        for (uint32_t i = 0; i < info->values_count; ++i) {
          send(c, info->values_values[i].key);
          send(c, info->values_values[i].value);
        }
      }
      c.send_data(info->priority);
      send(c, info->initialStrength);
      send(c, info->initialThreshold);
    }
    WAIT_FOR_SERVER_RESPONSE("remixapi_CreateConfigLayer", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
    const remixapi_ErrorCode result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
    const uint32_t handleLo = DeviceBridge::get_data();
    const uint32_t handleHi = DeviceBridge::get_data();
    DeviceBridge::pop_front();
    if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
      *out_handle = (uint64_t(handleHi) << 32) | uint64_t(handleLo);
    }
    return result;
  }

  // Hosts fade layers every frame, so this returns without waiting for the server.
  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_SetConfigLayerBlends(const remixapi_ConfigLayerBlend* blends, uint32_t count) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_SetConfigLayerBlends);
    static_assert(sizeof(remixapi_ConfigLayerBlend) == 16, "The struct crosses to the 64-bit server as its bytes.");
    if (count == 0) {
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    if (blends == nullptr) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (blends[i].handle == 0 || !std::isfinite(blends[i].strength) || !std::isfinite(blends[i].threshold)) {
        return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
      }
    }
    ClientMessage c(Commands::RemixApi_SetConfigLayerBlends);
    c.send_data(count);
    c.send_data(count * static_cast<uint32_t>(sizeof(remixapi_ConfigLayerBlend)), blends);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_DestroyConfigLayer(uint64_t handle) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_DestroyConfigLayer);
    if (handle == 0) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    ClientMessage c(Commands::RemixApi_DestroyConfigLayer);
    sendU64(c, handle);
    return REMIXAPI_ERROR_CODE_SUCCESS;
  }

  DLLEXPORT remixapi_ErrorCode __stdcall remixapi_GetConfigValue(const char* key, char* value, uint32_t* inout_size) {
    ASSERT_REMIXAPI_PFN_TYPE(remixapi_GetConfigValue);
    if (key == nullptr || key[0] == '\0' || inout_size == nullptr) {
      return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
    }
    DeviceBridge::ResponseTransaction responseTransaction;
    UID currentUID = 0;
    {
      ClientMessage c(Commands::RemixApi_GetConfigValue);
      currentUID = c.get_uid();
      send(c, key);
    }
    WAIT_FOR_SERVER_RESPONSE("remixapi_GetConfigValue", REMIXAPI_ERROR_CODE_GENERAL_FAILURE, currentUID);
    remixapi_ErrorCode result = static_cast<remixapi_ErrorCode>(DeviceBridge::get_data());
    // The value with its terminator, or an empty item after an error.
    void* pText = nullptr;
    const uint32_t needed = DeviceBridge::get_data(&pText);
    if (result == REMIXAPI_ERROR_CODE_SUCCESS) {
      if (value != nullptr && *inout_size < needed) {
        result = REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL;
      } else if (value != nullptr) {
        memcpy(value, pText, needed);
      }
      *inout_size = needed;
    }
    DeviceBridge::pop_front();
    return result;
  }

}

}
