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
#include "instance_matcher.h"

#include <algorithm>
#include <iterator>
#include <limits>

namespace dxvk {
  namespace translator {

    XXH64_hash_t InstanceMatcher::match(XXH64_hash_t groupKey, const Vector3& position, XXH64_hash_t signature,
                                        Query& query, uint32_t frame) {
      const uint32_t index = m_occurrence[groupKey]++;
      std::vector<PositionSlot>& known = m_slots[groupKey];
      const uint32_t count = uint32_t(known.size());
      const auto claimable = [&](uint32_t slot) { return known[slot].valid && known[slot].lastFrame != frame; };
      const auto sameMaterialAs = [&](uint32_t slot) {
        return query.material == 0 || known[slot].material == 0 || known[slot].material == query.material;
      };

      uint32_t chosen = ~0u;
      query.tier = Query::Tier::Occurrence;
      const uint64_t group[3] = { groupKey, query.content, signature };
      const XXH64_hash_t shapeGroup = XXH3_64bits(group, sizeof(group)) | 1;
      const XXH64_hash_t contentGroup = query.content != 0 ? shapeGroup : 0;
      XXH64_hash_t exactKey = 0;
      if (!query.positionUnknown) {
        const float place[3] = { position.x, position.y, position.z };
        exactKey = XXH3_64bits_withSeed(place, sizeof(place), shapeGroup) | 1;
        // A predicted slot in motion has left its last position, so another draw there does not continue it.
        const auto atPosition = [&](uint32_t slot) {
          return claimable(slot) && sameMaterialAs(slot) && !(query.predict && lengthSqr(known[slot].velocity) > 0.f);
        };

        // The same shape at the same position. Coincident copies keep their order among themselves.
        const uint32_t occurrence = m_exactOccurrence[exactKey]++;
        const auto exact = m_exactSlots.find(exactKey);
        if (exact != m_exactSlots.end()) {
          const std::vector<uint32_t>& slots = exact->second;
          if (occurrence < slots.size() && atPosition(slots[occurrence])) {
            chosen = slots[occurrence];
          } else {
            for (const uint32_t slot : slots) {
              if (atPosition(slot)) {
                chosen = slot;
                break;
              }
            }
          }
        }
        if (chosen != ~0u) {
          query.tier = query.content != 0 ? Query::Tier::ContentExact : Query::Tier::Place;
        } else if (query.content != 0) {
          // The same bytes elsewhere: the nearest slot within the limits of the search below, lowest slot on a tie. A slot
          // drawn in the previous frame ranks above a stale one, which a look-alike can have left in the draw's path.
          bool bestRecent = false;
          const auto sameContent = m_contentSlots.find(contentGroup);
          if (sameContent != m_contentSlots.end() && sameContent->second.size() <= kContentNearLimit) {
            const float maxDistanceSqr = std::min(query.uniqueDistanceSqr, query.maxDistanceSqr);
            float best = std::numeric_limits<float>::infinity();
            for (const uint32_t slot : sameContent->second) {
              if (!claimable(slot) || !sameMaterialAs(slot)) {
                continue;
              }
              const float distance = lengthSqr(known[slot].position - position);
              const bool recent = known[slot].lastFrame + 1 == frame;
              if (!(distance <= maxDistanceSqr) || (!recent && distance > query.staleDistanceSqr)) {
                continue;
              }
              if (chosen == ~0u || (recent != bestRecent ? recent : distance < best || (distance == best && slot < chosen))) {
                best = distance;
                bestRecent = recent;
                chosen = slot;
              }
            }
          }
          if (chosen != ~0u) {
            query.tier = Query::Tier::ContentNear;
          }
        }
      }

      if (chosen != ~0u) {
        // Found by position or content.
      } else if (query.positionUnknown) {
        uint32_t bestOffset = ~0u;
        const uint32_t first = index > kWindow ? index - kWindow : 0u;
        const uint32_t last = std::min(count, index + kWindow + 1);
        for (uint32_t slot = first; slot < last; ++slot) {
          const uint32_t offset = slot > index ? slot - index : index - slot;
          if (claimable(slot) && known[slot].lastFrame + 1 == frame && sameMaterialAs(slot) && offset < bestOffset) {
            bestOffset = offset;
            chosen = slot;
          }
        }
      } else if (count != 0) {
        const float maxDistanceSqr = std::min(query.uniqueDistanceSqr, query.maxDistanceSqr);
        float best = std::numeric_limits<float>::infinity();
        bool bestSameMaterial = false;
        bool bestSameSignature = false;
        uint32_t bestOffset = ~0u;
        const auto search = [&](uint32_t first, uint32_t last) {
          for (uint32_t slot = first; slot < last; ++slot) {
            if (!claimable(slot)) {
              continue;
            }
            const bool recent = known[slot].lastFrame + 1 == frame;
            const Vector3 expected = query.predict && recent ? known[slot].position + known[slot].velocity : known[slot].position;
            const float distance = lengthSqr(expected - position);
            // A non-finite position has a NaN distance, which never matches.
            if (!(distance <= maxDistanceSqr) || (!recent && distance > query.staleDistanceSqr)) {
              continue;
            }
            const bool sameMaterial = sameMaterialAs(slot);
            if (!sameMaterial && (!recent || distance > query.otherMaterialDistanceSqr)) {
              query.materialRejects++;
              continue;
            }
            const bool sameSignature = known[slot].signature == signature;
            if (query.shapeFirst && !sameSignature && !recent) {
              query.shapeRejects++;
              continue;
            }
            if (known[slot].still && distance > query.reach * query.reach) {
              continue;
            }
            const uint32_t offset = slot > index ? slot - index : index - slot;
            const bool better = chosen == ~0u ||
              (sameMaterial != bestSameMaterial ? sameMaterial
               : query.shapeFirst && sameSignature != bestSameSignature ? sameSignature
               : distance != best ? distance < best
               : sameSignature != bestSameSignature ? sameSignature : offset < bestOffset);
            if (better) {
              best = distance;
              bestSameMaterial = sameMaterial;
              bestSameSignature = sameSignature;
              bestOffset = offset;
              chosen = slot;
            }
          }
        };
        const uint32_t first = index > kWindow ? index - kWindow : 0u;
        const uint32_t last = std::min(count, index + kWindow + 1);
        search(first, last);
        // Copies out of view keep their slots, so the slots of the draws in view can lie far from their occurrence index.
        if (chosen == ~0u && count <= kSearchLimit) {
          search(0, first);
          search(last, count);
        }
      }
      query.reused = false;
      if (chosen == ~0u) {
        for (uint32_t slot = 0; query.explain && slot < count; ++slot) {
          if (!known[slot].valid) {
            continue;
          }
          ++query.knownSlots;
          const float distance = length(known[slot].position - position);
          if (distance < query.nearestDistance) {
            query.nearestDistance = distance;
            query.nearestAge = frame - known[slot].lastFrame;
            query.nearestStill = known[slot].still;
          }
        }
        uint32_t& cursor = m_slotCursors[groupKey];
        while (cursor < count && known[cursor].valid) {
          ++cursor;
        }
        chosen = cursor;
      } else {
        query.reused = true;
        query.previousPosition = known[chosen].position;
        query.previousMaterial = known[chosen].material;
      }
      if (chosen >= known.size()) {
        known.resize(chosen + 1);
      }
      PositionSlot& taken = known[chosen];
      if (!query.positionUnknown || !query.reused) {
        if (query.reused && taken.lastFrame + 1 == frame) {
          taken.velocity = position - taken.position;
          taken.still = lengthSqr(taken.velocity) == 0.f;
        } else {
          taken.velocity = Vector3(0.f);
          taken.still = taken.still && query.reused;
        }
        taken.position = position;
      }
      taken.signature = signature;
      if (query.material != 0 || !query.reused) {
        taken.material = query.material;
      }
      taken.lastFrame = frame;
      taken.valid = true;
      if (taken.contentGroup != contentGroup) {
        unlist(m_contentSlots, taken.contentGroup, chosen);
        if (contentGroup != 0) {
          m_contentSlots[contentGroup].push_back(chosen);
        }
        taken.contentGroup = contentGroup;
      }
      if (taken.exactKey != exactKey) {
        unlist(m_exactSlots, taken.exactKey, chosen);
        if (exactKey != 0) {
          m_exactSlots[exactKey].push_back(chosen);
        }
        taken.exactKey = exactKey;
      }
      return slotKey(groupKey, chosen);
    }

    void InstanceMatcher::unlist(fast_unordered_map<std::vector<uint32_t>>& lists, XXH64_hash_t key,
                                 uint32_t slot) {
      if (key == 0) {
        return;
      }
      const auto it = lists.find(key);
      if (it == lists.end()) {
        return;
      }
      std::vector<uint32_t>& slots = it->second;
      const auto found = std::find(slots.begin(), slots.end(), slot);
      if (found != slots.end()) {
        slots.erase(found);
      }
      if (slots.empty()) {
        lists.erase(it);
      }
    }

    XXH64_hash_t InstanceMatcher::slotKey(XXH64_hash_t groupKey, uint32_t slot) {
      return XXH3_64bits_withSeed(&slot, sizeof(slot), groupKey);
    }

    void InstanceMatcher::endFrame() {
      m_occurrence.clear();
      m_slotCursors.clear();
      m_exactOccurrence.clear();
    }

    void InstanceMatcher::freeSlots(uint32_t frame, const std::function<bool(XXH64_hash_t)>& known) {
      for (auto it = m_slots.begin(); it != m_slots.end();) {
        bool anyValid = false;
        for (uint32_t i = 0; i < uint32_t(it->second.size()); ++i) {
          PositionSlot& slot = it->second[i];
          if (slot.valid && slot.lastFrame + 120 < frame && !known(slotKey(it->first, i))) {
            slot.valid = false;
            unlist(m_contentSlots, slot.contentGroup, i);
            unlist(m_exactSlots, slot.exactKey, i);
            slot.contentGroup = 0;
            slot.exactKey = 0;
          }
          anyValid |= slot.valid;
        }
        it = anyValid ? std::next(it) : m_slots.erase(it);
      }
    }

  } // namespace translator
} // namespace dxvk
