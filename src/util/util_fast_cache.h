/*
* Copyright (c) 2021-2023, NVIDIA CORPORATION. All rights reserved.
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
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#ifndef DXVK_UTIL_FORCE_MINIMAL
#include "xxHash/xxhash.h"
#include "util_vector.h"
#endif


namespace dxvk {
  // A passthrough hash class compatible with std c++ containers.
  struct XXH64_hash_passthrough {
    [[nodiscard]] size_t operator()(const XXH64_hash_t keyval) const noexcept {
      static_assert(sizeof(size_t) == sizeof(XXH64_hash_t), "Hash value size != size_t size.");
      return keyval;
    }
  };

#ifndef DXVK_UTIL_FORCE_MINIMAL
  // A passthrough hash class compatible with std c++ containers.
  struct Vector3i_hash_passthrough {
    [[nodiscard]] size_t operator()(const Vector3i& keyval) const noexcept {
      // Convert the 32-bit integers to 64-bit to prevent overflow in operations
      size_t x = static_cast<size_t>(keyval.x);
      size_t y = static_cast<size_t>(keyval.y);
      size_t z = static_cast<size_t>(keyval.z);

      // Constants for mixing
      size_t prime1 = 0xE01658C4CA6FC337; // Large prime number
      size_t prime2 = 0xF8236D0F7F1F7BF1; // Another large prime

      // Perform the hashing
      size_t hash = x;
      hash ^= y + prime1 + (hash << 6) + (hash >> 2);
      hash *= prime2;
      hash ^= z + prime1 + (hash << 6) + (hash >> 2);
      hash *= prime2;

      return hash;
    }
  };
#endif

  // A hash class compatible with std c++ containers.
  template<typename T>
  struct XXH64_std_hash {
    [[nodiscard]] size_t operator()(const T keyval) const noexcept {
      static_assert(sizeof(size_t) == sizeof(XXH64_hash_t), "Hash value size != size_t size.");
      static_assert((std::is_enum_v<T> || std::is_integral_v<T> || std::is_pointer_v<T>), "Uncompatible key type.");

      return XXH3_64bits(&keyval, sizeof(keyval));
    }
  };

  template<>
  struct XXH64_std_hash<std::string> {
    [[nodiscard]] size_t operator()(const std::string& keyval) const noexcept {
      return XXH3_64bits(keyval.c_str(), keyval.length());
    }
  };

  // A fast caching structure for use ONLY with already hashed keys.
  template<class T>
  struct fast_unordered_cache : public std::unordered_map<XXH64_hash_t, T, XXH64_hash_passthrough> {
    template<typename P>
    void erase_if(P&& p) {
      for (auto it = this->begin(); it != this->end();) {
        if (!p(it)) {
          ++it;
        } else {
          it = this->erase(it);
        }
      }
    }
  };

  // Alias for fast_unordered_cache to provide alternative naming
  template<class T>
  using fast_unordered_map = fast_unordered_cache<T>;

  // A fast multimap for use ONLY with already hashed keys. Allows multiple values per key.
  template<class T>
  struct fast_unordered_multimap : public std::unordered_multimap<XXH64_hash_t, T, XXH64_hash_passthrough> {
  };

  // A fast set for use ONLY with already hashed keys.
  struct fast_unordered_set : public std::unordered_set<XXH64_hash_t, XXH64_hash_passthrough> { };

  // Memory for the nodes of one container. Freed nodes are kept for the next ones, so a container that is filled and
  // cleared every frame does not go to the heap. Not thread safe.
  class NodePool {
  public:
    NodePool() = default;
    NodePool(const NodePool&) = delete;
    NodePool& operator=(const NodePool&) = delete;

    // All nodes of a pool have the size of the first one. Other sizes return nullptr.
    void* take(size_t size) {
      size = std::max(size, sizeof(Free));
      m_size = m_size != 0 ? m_size : size;
      if (size != m_size) {
        return nullptr;
      }
      if (m_pFree == nullptr) {
        constexpr size_t kNodesPerBlock = 256;
        m_blocks.push_back(std::make_unique<Unit[]>((m_size * kNodesPerBlock + sizeof(Unit) - 1) / sizeof(Unit)));
        uint8_t* const pBlock = reinterpret_cast<uint8_t*>(m_blocks.back().get());
        for (size_t i = kNodesPerBlock; i-- > 0;) {
          put(pBlock + i * m_size);
        }
      }
      Free* const pNode = m_pFree;
      m_pFree = pNode->pNext;
      return pNode;
    }

    void put(void* pNode) {
      m_pFree = new (pNode) Free { m_pFree };
    }

    bool holds(size_t size) const {
      return std::max(size, sizeof(Free)) == m_size;
    }

  private:
    struct Free {
      Free* pNext;
    };
    struct alignas(std::max_align_t) Unit {
      uint8_t bytes[alignof(std::max_align_t)];
    };
    size_t m_size = 0;
    Free* m_pFree = nullptr;
    std::vector<std::unique_ptr<Unit[]>> m_blocks;
  };

  template<typename T>
  class NodePoolAllocator {
  public:
    using value_type = T;
    using propagate_on_container_swap = std::true_type;
    using propagate_on_container_move_assignment = std::true_type;
    using is_always_equal = std::false_type;

    NodePoolAllocator()
      : m_pPool(std::make_shared<NodePool>()) { }

    // Copies share the pool. There is no move, since a container that was moved from still allocates.
    NodePoolAllocator(const NodePoolAllocator&) = default;
    NodePoolAllocator& operator=(const NodePoolAllocator&) = default;

    template<typename U>
    NodePoolAllocator(const NodePoolAllocator<U>& other)
      : m_pPool(other.m_pPool) { }

    // A copied container gets a pool of its own.
    NodePoolAllocator select_on_container_copy_construction() const {
      return NodePoolAllocator();
    }

    T* allocate(size_t count) {
      void* const pNode = isNode(count) ? m_pPool->take(sizeof(T)) : nullptr;
      return static_cast<T*>(pNode != nullptr ? pNode : ::operator new(count * sizeof(T)));
    }

    void deallocate(T* pMemory, size_t count) noexcept {
      if (isNode(count) && m_pPool->holds(sizeof(T))) {
        m_pPool->put(pMemory);
      } else {
        ::operator delete(pMemory);
      }
    }

    template<typename U>
    bool operator==(const NodePoolAllocator<U>& other) const { return m_pPool == other.m_pPool; }
    template<typename U>
    bool operator!=(const NodePoolAllocator<U>& other) const { return m_pPool != other.m_pPool; }

  private:
    template<typename U>
    friend class NodePoolAllocator;

    // Hash tables allocate their bucket array with the same allocator. Its elements are iterators, which are smaller
    // than any node, and one bucket alone is never allocated.
    static constexpr bool isNode(size_t count) {
      static_assert(alignof(T) <= alignof(std::max_align_t));
      return count == 1 && sizeof(T) > 2 * sizeof(void*);
    }

    std::shared_ptr<NodePool> m_pPool;
  };

  // A map and a set that are filled and cleared every frame, for use ONLY with already hashed keys.
  template<class T>
  using fast_frame_map = std::unordered_map<XXH64_hash_t, T, XXH64_hash_passthrough, std::equal_to<XXH64_hash_t>,
                                            NodePoolAllocator<std::pair<const XXH64_hash_t, T>>>;
  using fast_frame_set = std::unordered_set<XXH64_hash_t, XXH64_hash_passthrough, std::equal_to<XXH64_hash_t>,
                                            NodePoolAllocator<XXH64_hash_t>>;

  // Small values by key that are filled in and forgotten every frame, for use ONLY with already hashed keys. All entries
  // lie in one array, so a lookup reads one place in memory where a map of nodes reads two or three, and clear() touches
  // none of them. The table grows by moving its entries, so a returned pointer or reference holds until the next new key.
  template<class T>
  class fast_frame_table {
    static_assert(std::is_trivially_copyable_v<T>, "Entries are copied when the table grows and never destroyed.");
  public:
    // Returns nullptr when this frame has no value for the key.
    T* find(XXH64_hash_t key) {
      if (m_count == 0) {
        return nullptr;
      }
      Entry& entry = m_entries[slotOf(key)];
      return entry.frame == m_frame ? &entry.value : nullptr;
    }

    const T* find(XXH64_hash_t key) const {
      return const_cast<fast_frame_table*>(this)->find(key);
    }

    // Adds the value when the key has none yet. Returns the key's value.
    T& emplace(XXH64_hash_t key, const T& value) {
      if ((m_count + 1) * 2 > m_entries.size()) {
        grow();
      }
      Entry& entry = m_entries[slotOf(key)];
      if (entry.frame != m_frame) {
        entry = { key, value, m_frame };
        ++m_count;
      }
      return entry.value;
    }

    T& operator[](XXH64_hash_t key) {
      return emplace(key, T());
    }

    void clear() {
      m_count = 0;
      if (++m_frame == 0) {
        std::fill(m_entries.begin(), m_entries.end(), Entry());
        m_frame = 1;
      }
    }

    size_t size() const {
      return m_count;
    }

  private:
    struct Entry {
      XXH64_hash_t key = 0;
      T value = {};
      // The entry is free unless this is the table's.
      uint32_t frame = 0;
    };

    // The slot that holds the key, or the free one it belongs in. At least half of the slots are free.
    size_t slotOf(XXH64_hash_t key) const {
      const size_t mask = m_entries.size() - 1;
      size_t slot = size_t(key) & mask;
      while (m_entries[slot].frame == m_frame && m_entries[slot].key != key) {
        slot = (slot + 1) & mask;
      }
      return slot;
    }

    void grow() {
      constexpr size_t kFirstSize = 64;
      std::vector<Entry> earlier(std::max(m_entries.size() * 2, kFirstSize));
      earlier.swap(m_entries);
      for (const Entry& entry : earlier) {
        if (entry.frame == m_frame) {
          m_entries[slotOf(entry.key)] = entry;
        }
      }
    }

    std::vector<Entry> m_entries;
    size_t m_count = 0;
    uint32_t m_frame = 1;
  };

#ifndef DXVK_UTIL_FORCE_MINIMAL
  // A fast caching structure for use ONLY with spatial data.
  template<class T>
  struct fast_spatial_cache : public std::unordered_map<Vector3i, T, Vector3i_hash_passthrough> {
    template<typename P>
    void erase_if(P&& p) {
      for (auto it = this->begin(); it != this->end();) {
        if (!p(it)) {
          ++it;
        } else {
          it = this->erase(it);
        }
      }
    }
  };
#endif

  inline bool lookupHash(const fast_unordered_set& hashList, const XXH64_hash_t& h) {
    return hashList.find(h) != hashList.end();
  }
}