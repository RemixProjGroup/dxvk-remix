#include "test_remix_api_common.h"

#include <cstddef>
#include <cstring>
#include <fstream>
#include <iostream>
#include <type_traits>
#include <assert.h>

using namespace remixapi::util::serialize;

// remixapi_InstanceUpdate has no sType or pNext.
template<typename T, typename = void>
struct HasPNext : std::false_type {};
template<typename T>
struct HasPNext<T, std::void_t<decltype(std::declval<T&>().pNext)>> : std::true_type {};

template <typename SerializableT, typename BaseT = SerializableT::BaseT>
bool read_deserialize_compare(char*& pDeserialize,
                              SerializableT& serializable,
                              const expected::Expected<BaseT>& expected,
                              const char* const typeName) {
  serializable.deserialize();
  if constexpr (HasPNext<BaseT>::value) {
    serializable.pNext = nullptr;
  }
  pDeserialize += serializable.size();
  if(expected != serializable) {
    std::cout << typeName << " failed deserialization!" << std::endl;
    return false;
  }
  return true;
}

// Rebuilds a flat struct from its body, as the bridge server does, and compares it with this side's expected values.
template <typename T>
bool readFlatCompare(char*& pDeserialize, const char* pEnd, const expected::Expected<T>& expected, const char* typeName) {
  uint32_t bodySize = 0;
  if (pEnd - pDeserialize < ptrdiff_t(sizeof(bodySize))) {
    std::cout << typeName << " is missing" << std::endl;
    return false;
  }
  memcpy(&bodySize, pDeserialize, sizeof(bodySize));
  pDeserialize += sizeof(bodySize);
  T flat = {};
  constexpr size_t kBodyOffset = offsetof(T, bodySize);
  if (bodySize != sizeof(T) - kBodyOffset || pEnd - pDeserialize < ptrdiff_t(bodySize)) {
    std::cout << typeName << " has a body of " << bodySize << " bytes, not " << (sizeof(T) - kBodyOffset) << std::endl;
    return false;
  }
  memcpy(reinterpret_cast<char*>(&flat) + kBodyOffset, pDeserialize, bodySize);
  pDeserialize += bodySize;
  flat.sType = expected.sType;
  if (expected != flat) {
    std::cout << typeName << " failed deserialization!" << std::endl;
    return false;
  }
  return true;
}

#define READ_DESERIALIZE_COMPARE(pDeserialize, SerializableT, Name) \
  SerializableT Name(pDeserialize); \
  const bool b##Name = read_deserialize_compare(pDeserialize, Name, expected::Name, #SerializableT); \
  if (!b##Name) { \
    delete pDataBegin; \
    return 1; \
  }


int main(int argc, char * argv[]) {
  assert(argc == 2);
  std::string filePath(argv[1]);
  std::ifstream file(filePath, std::ios::binary | std::ios::ate);
  if(!file) {
    std::cout << filePath << " not found!" << std::endl;
    return 1;
  }
  const std::streamsize fileSize = file.tellg();
  file.seekg(0, std::ios::beg);
  char* const pDataBegin = new char[fileSize];
  file.read(pDataBegin, fileSize);
  file.close();

  char* pDeserialize = pDataBegin;

  READ_DESERIALIZE_COMPARE(pDeserialize, MaterialInfo, mat);
  READ_DESERIALIZE_COMPARE(pDeserialize, MaterialInfoOpaque, matOpaque);
  READ_DESERIALIZE_COMPARE(pDeserialize, MaterialInfoOpaqueSubsurface, matOpaqueSubSurf);
  READ_DESERIALIZE_COMPARE(pDeserialize, MaterialInfoTranslucent, matTrans);
  READ_DESERIALIZE_COMPARE(pDeserialize, MaterialInfoPortal, matPortal);
  READ_DESERIALIZE_COMPARE(pDeserialize, MeshInfo, mesh);
  READ_DESERIALIZE_COMPARE(pDeserialize, InstanceInfo, inst);
  READ_DESERIALIZE_COMPARE(pDeserialize, InstanceInfoObjectPicking, instObjPick);
  READ_DESERIALIZE_COMPARE(pDeserialize, InstanceInfoBlend, instBlend);
  READ_DESERIALIZE_COMPARE(pDeserialize, InstanceInfoTransforms, instBoneXform);
  READ_DESERIALIZE_COMPARE(pDeserialize, InstanceInfoGpuInstancing, instGpuInstancing);
  READ_DESERIALIZE_COMPARE(pDeserialize, LightInfo, light);
  READ_DESERIALIZE_COMPARE(pDeserialize, LightInfoSphere, lightSphere);
  READ_DESERIALIZE_COMPARE(pDeserialize, LightInfoRect, lightRect);
  READ_DESERIALIZE_COMPARE(pDeserialize, LightInfoDisk, lightDisk);
  READ_DESERIALIZE_COMPARE(pDeserialize, LightInfoCylinder, lightCyl);
  READ_DESERIALIZE_COMPARE(pDeserialize, LightInfoDistant, lightDist);
  READ_DESERIALIZE_COMPARE(pDeserialize, LightInfoDome, lightDome);
  READ_DESERIALIZE_COMPARE(pDeserialize, LightInfoUSD, lightUSD);
  READ_DESERIALIZE_COMPARE(pDeserialize, InstanceInfoParticleSystem, instParticle);
  READ_DESERIALIZE_COMPARE(pDeserialize, MeshDescInfo, meshDesc);
  READ_DESERIALIZE_COMPARE(pDeserialize, MeshUpdateInfo, meshUpdate);
  READ_DESERIALIZE_COMPARE(pDeserialize, SceneConventionsInfo, conventions);
  READ_DESERIALIZE_COMPARE(pDeserialize, InstanceDescInfo, instDesc);
  READ_DESERIALIZE_COMPARE(pDeserialize, InstanceUpdate, instUpdate);
  if (!readFlatCompare(pDeserialize, pDataBegin + fileSize, expected::matMapping, "remixapi_MaterialInfoMappingEXT") ||
      !readFlatCompare(pDeserialize, pDataBegin + fileSize, expected::instTint, "remixapi_InstanceTintEXT")) {
    delete pDataBegin;
    return 1;
  }

  delete pDataBegin;

  return 0;
}