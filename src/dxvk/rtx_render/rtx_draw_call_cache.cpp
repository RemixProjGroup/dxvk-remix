/*
* Copyright (c) 2022-2023, NVIDIA CORPORATION. All rights reserved.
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
#include "rtx_draw_call_cache.h"

namespace dxvk 
{

namespace {
  // Material part of the BlasEntry identity. API instances with a per-instance material override
  // (SceneDraw::materialIndependentGeometry) are matched on their geometry share key instead. That key
  // is equal for every opaque material and carries the material hash for alpha-tested or blended ones,
  // so one mesh drawn with several opaque materials keeps one BLAS. Mixed pairs compare material hashes.
  bool materialIdentityMatches(const SceneDraw& drawCall, const SceneDraw& blasInput) {
    if (drawCall.materialIndependentGeometry && blasInput.materialIndependentGeometry) {
      return drawCall.geometryShareKey == blasInput.geometryShareKey;
    }
    return drawCall.getMaterialData().getHash() == blasInput.getMaterialData().getHash();
  }

  uint64_t s_crossMaterialShares = 0;
  uint64_t s_nextCrossMaterialLog = 1;

  void countCrossMaterialShare(const SceneDraw& drawCall, const BlasEntry& blas) {
    if (!drawCall.materialIndependentGeometry ||
        drawCall.getMaterialData().getHash() == blas.input.getMaterialData().getHash()) {
      return;
    }
    if (++s_crossMaterialShares >= s_nextCrossMaterialLog) {
      Logger::info(str::format("[MatOverride] ", s_crossMaterialShares,
                               " draws matched a BlasEntry built with another material (geometry/BLAS shared)"));
      s_nextCrossMaterialLog *= 4;
    }
  }

  bool exactMatch(const SceneDraw& drawCall, BlasEntry& blas) {
    auto isSky = [](CameraType::Enum t) {
      return t == CameraType::Sky;
    };

    if (isSky(drawCall.cameraType) != isSky(blas.input.cameraType)) {
      return false;
    }

    return materialIdentityMatches(drawCall, blas.input)
        && drawCall.getGeometryData().getHashForRule<rules::FullGeometryHash>() == blas.input.getGeometryData().getHashForRule<rules::FullGeometryHash>()
        && drawCall.getSkinningState().boneHash == blas.input.getSkinningState().boneHash;
  }
}

DrawCallCache::DrawCallCache(DxvkDevice* device) : CommonDeviceObject(device) {
  m_entries.reserve(1024);
}
DrawCallCache::~DrawCallCache() {}

DrawCallCache::CacheState DrawCallCache::get(const SceneDraw& drawCall, BlasEntry** out) {
  // A draw that matched an entry exactly before finds it without the bucket walk.
  // The key hashes everything exactMatch compares; a hit is still checked with exactMatch,
  // since an entry's input can change after it was indexed.
  const XXH64_hash_t fields[] = {
    drawCall.cameraType == CameraType::Sky ? 1ull : 0ull,
    drawCall.materialIndependentGeometry ? drawCall.geometryShareKey : drawCall.getMaterialData().getHash(),
    drawCall.materialIndependentGeometry ? 1ull : 0ull,
    drawCall.getGeometryData().getHashForRule<rules::FullGeometryHash>(),
    drawCall.getSkinningState().boneHash
  };
  const XXH64_hash_t exactKey = XXH3_64bits(fields, sizeof(fields));
  const auto indexed = m_exactMatchIndex.find(exactKey);
  if (indexed != m_exactMatchIndex.end() && exactMatch(drawCall, *indexed->second)) {
    BlasEntry& entry = *indexed->second;
    if (entry.frameLastTouched == m_device->getCurrentFrameId()) {
      countCrossMaterialShare(drawCall, entry);
    }
    *out = &entry;
    return CacheState::kExisted;
  }
  const CacheState state = findInBucket(drawCall, out);
  // New entries and exact matches go to the index, similar matches do not
  if (exactMatch(drawCall, **out)) {
    unindex(*out);
    m_exactMatchIndex[exactKey] = *out;
    m_exactMatchKeys[*out] = exactKey;
  }
  return state;
}

DrawCallCache::MultimapType::iterator DrawCallCache::erase(MultimapType::iterator iter) {
  unindex(&iter->second);
  return m_entries.erase(iter);
}

void DrawCallCache::unindex(const BlasEntry* entry) {
  const auto key = m_exactMatchKeys.find(entry);
  if (key == m_exactMatchKeys.end()) {
    return;
  }
  // The slot may hold a later entry with the same key, which keeps it
  const auto slot = m_exactMatchIndex.find(key->second);
  if (slot != m_exactMatchIndex.end() && slot->second == entry) {
    m_exactMatchIndex.erase(slot);
  }
  m_exactMatchKeys.erase(key);
}

DrawCallCache::CacheState DrawCallCache::findInBucket(const SceneDraw& drawCall, BlasEntry** out) {
  // First, find the right bucket:
  const XXH64_hash_t hash = drawCall.getGeometryData().getHashForRule<rules::TopologicalHash>();
  // Not equal_range: it walks the whole bucket before returning.
  // Entries with equal keys are adjacent, so the walks below start at find() and stop at the bucket end.
  const auto first = m_entries.find(hash);
  if (first == m_entries.end()) {
    // New bucket
    *out = allocateEntry(hash, drawCall);
    return CacheState::kNew;
  }
  auto isInBucket = [this, hash](const MultimapType::iterator& iter) {
    return iter != m_entries.end() && iter->first == hash;
  };
  // Handle buckets with 1 entry:
  if (!isInBucket(std::next(first))) {
    // Only 1 element
    BlasEntry& entry = first->second;

    const bool updatedThisFrame = entry.frameLastTouched == m_device->getCurrentFrameId();
    const bool vertexDataMatches = entry.input.getGeometryData().getHashForRule<rules::VertexDataHash>() == drawCall.getGeometryData().getHashForRule<rules::VertexDataHash>();
    const bool boneHashesMatch = entry.input.getSkinningState().boneHash == drawCall.getSkinningState().boneHash;
    const bool materialHashesMatch = materialIdentityMatches(drawCall, entry.input);

    if (exactMatch(drawCall, entry) || !updatedThisFrame && (vertexDataMatches && boneHashesMatch || materialHashesMatch)) {
      // Exact vertex match that is reusable for the current draw call,
      // or something that hasn't been updated this frame and is similar enough.
      // Matching the logic in the multi-element loop below.
      if (updatedThisFrame) {
        countCrossMaterialShare(drawCall, entry);
      }
      *out = &entry;
      return CacheState::kExisted;
    } else {
      // First frame of having two mismatching instances, and the first instance has already 
      // been paired with the existing BlasEntry.
      *out = allocateEntry(hash, drawCall);
      return CacheState::kNew;
    }
  }

  // Bucket has multiple BlasEntries

  float bestScore = std::numeric_limits<float>::min();
  Matrix4 newTransform = drawCall.getTransformData().objectToWorld;
  const Vector3 newWorldPosition = drawCall.getGeometryData().boundingBox.getTransformedCentroid(newTransform);

  for (auto bucketIter = first; isInBucket(bucketIter); bucketIter++) {
    BlasEntry& blas  = bucketIter->second;
    if (exactMatch(drawCall, blas)) {
      if (blas.frameLastTouched == m_device->getCurrentFrameId()) {
        countCrossMaterialShare(drawCall, blas);
      }
      *out = &blas;
      return CacheState::kExisted;
    }
    if (blas.frameLastTouched == m_device->getCurrentFrameId()) {
      continue;
    }
    // TODO these heuristics could use more refinement.
    float score = 0;
    if (blas.modifiedGeometryData.hashes[HashComponents::VertexPosition] == drawCall.getGeometryData().hashes[HashComponents::VertexPosition] &&
        blas.input.getSkinningState().boneHash == drawCall.getSkinningState().boneHash) {
      score += 1000.f;
    }
    if (blas.modifiedGeometryData.hashes[HashComponents::VertexTexcoord] == drawCall.getGeometryData().hashes[HashComponents::VertexTexcoord]) {
      score += 1000.f;
    }
    if (materialIdentityMatches(drawCall, blas.input)) {
      score += 1000.f;
    }
    // TODO this is only checking the distance to the first instance that created the BlasEntry, not to
    // each instance.  It also doesn't include the portal logic from InstanceManager.
    Matrix4 oldTransform = blas.input.getTransformData().objectToWorld;
    const Vector3 worldPosition = blas.input.getGeometryData().boundingBox.getTransformedCentroid(oldTransform);
    score -= lengthSqr(newWorldPosition - worldPosition);
    if (score > bestScore) {
      bestScore = score;
      *out = &blas;
    }
  }
  if (*out == nullptr) {
    // Failed to find similar blas, so allocate a new one
    *out = allocateEntry(hash, drawCall);
    return CacheState::kNew;
  }
  return CacheState::kExisted;

}

BlasEntry* DrawCallCache::allocateEntry(XXH64_hash_t hash, const SceneDraw& drawCall) {
  auto iter = m_entries.emplace(hash, drawCall);
  BlasEntry* result = &iter->second;
  result->frameCreated = m_device->getCurrentFrameId();
  return result;
}

}  // namespace nvvk
