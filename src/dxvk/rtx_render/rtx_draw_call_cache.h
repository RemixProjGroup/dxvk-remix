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
#pragma once

#include <vector>
#include <functional>
#include <limits>
#include <unordered_map>

#include "../util/util_vector.h"
#include "dxvk_scoped_annotation.h"

#include "rtx_types.h"
#include "rtx_common_object.h"
#include "rtx_out_of_view_rules.h"

namespace dxvk 
{
class DxvkDevice;

// A cache of the BlasEntries across frames.  This maintains stable BlasEntry pointers until that BlasEntry
// is erased by sceneManager's garbage collection.
class DrawCallCache : public CommonDeviceObject {
public:
  using MultimapType = std::unordered_multimap<XXH64_hash_t, BlasEntry, XXH64_hash_passthrough>;

  enum class CacheState
  {
    kNew = 0,
    kExisted = 1,
  };

  DrawCallCache(DrawCallCache const&) = delete;
  DrawCallCache& operator=(DrawCallCache const&) = delete;

  explicit DrawCallCache(DxvkDevice* device);
  ~DrawCallCache();

  CacheState get(const SceneDraw& drawCall, BlasEntry** out);

  MultimapType& getEntries() {return m_entries;}
  // Erase entries with erase(), which also drops them from the exact match index
  MultimapType::iterator erase(MultimapType::iterator iter);

  // rtx.memory.keepOutOfView: entries that nothing draws now and that stay for a quick return.
  // They are not in getEntries(). get() brings one back, at the same address, for a draw that matches it exactly.
  // The key hashes what get() compares for that. The group is the API mesh the entry was drawn from.
  using KeptEntries = KeptObjects<XXH64_hash_t, MultimapType::node_type, XXH64_hash_passthrough>;
  // Called for an entry right before it goes.
  using ReleaseFunction = std::function<void(BlasEntry&)>;

  const KeptEntries::Map& getKept() const { return m_kept.objects(); }
  // Returns true when no kept entry matches the same draws.
  bool canKeep(const BlasEntry& entry) const;
  // Moves an entry without buffer slots and instances out of getEntries(). Returns the entry after it.
  MultimapType::iterator keep(MultimapType::iterator iter);
  // Once per frame. Drops the longest unused of the kept entries while memory is short.
  void dropKept(const ReleaseFunction& release);
  // Drops the kept entries that were drawn from this API mesh.
  void dropKeptOfMesh(uint64_t mesh, const ReleaseFunction& release);
  // Drops the kept entries that were drawn from any API mesh.
  void dropKeptOfMeshes(const ReleaseFunction& release);

  void clear() {
    m_entries.clear();
    m_exactMatchIndex.clear();
    m_exactMatchKeys.clear();
    m_kept.clear();
  }
  
private:
  MultimapType m_entries;
  // The entry that last matched a draw exactly, by a hash of the draw's exactMatch fields.
  // An entry's input can change after that, so get() checks a hit with exactMatch.
  std::unordered_map<XXH64_hash_t, BlasEntry*, XXH64_hash_passthrough> m_exactMatchIndex;
  // The index key of each indexed entry, so erase() can drop its slot
  std::unordered_map<const BlasEntry*, XXH64_hash_t> m_exactMatchKeys;

  KeptEntries m_kept;
  ReturnCounter<XXH64_hash_t> m_keptReturns;

  void index(BlasEntry* entry, XXH64_hash_t exactKey);
  void unindex(const BlasEntry* entry);
  CacheState findInBucket(const SceneDraw& drawCall, BlasEntry** out);
  BlasEntry* allocateEntry(XXH64_hash_t hash, const SceneDraw& drawCall);
};

}  // namespace nvvk
