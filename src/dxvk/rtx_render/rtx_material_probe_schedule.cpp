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
#include "rtx_material_probe_schedule.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace dxvk {
  namespace material_probe {

    namespace {
      bool noColour(const Answer& answer) {
        return answer.rung == Rung::LightPass || answer.rung == Rung::Untextured;
      }

      uint32_t baseWait(Failure failure) {
        return failure == Failure::TooDark ? 30 : 10;
      }

      bool samePaint(const Answer& a, const Answer& b) {
        return a.colour() && b.colour() ? a.albedoSlot == b.albedoSlot : a.rung == b.rung;
      }

      // Measurements in a row that have to contradict an accepted answer before it changes.
      constexpr uint32_t kDoubtsToSwitch = 2;
    }

    bool disagrees(const Answer& accepted, const Answer& measured) {
      if (samePaint(accepted, measured)) {
        return false;
      }
      if (!accepted.colour() || !measured.colour() || accepted.albedoSlot >= Votes::kSlots || measured.albedoSlot >= Votes::kSlots) {
        return true;
      }
      const uint32_t both = (1u << accepted.albedoSlot) | (1u << measured.albedoSlot);
      return (measured.sharedSlots & both) != both ||
             measured.colourShares[measured.albedoSlot] >= Votes::kSwitch * measured.colourShares[accepted.albedoSlot];
    }

    void SteadyAnswer::add(const Answer& measured) {
      if (measured.ambiguous || measured.rung == Rung::Unknown) {
        return;
      }
      m_coloured += measured.colour() ? 1 : 0;
      m_flat += noColour(measured) ? 1 : 0;
      if (m_answer.colour() && noColour(measured) && m_flat < 4 * m_coloured) {
        return;
      }
      const bool none = m_answer.rung == Rung::Unknown;
      const bool contradicts = none ? measured.rung == Rung::Untextured : disagrees(m_answer, measured);
      const bool coloured = noColour(m_answer) && measured.colour();
      if (contradicts && !coloured && ++m_doubts < kDoubtsToSwitch) {
        return;
      }
      if (contradicts || none || samePaint(m_answer, measured)) {
        m_answer = measured;
      }
      m_doubts = 0;
    }

    void Votes::add(uint64_t surface, const Answer& measured) {
      if (!measured.colour() && !noColour(measured)) {
        return;
      }
      // A colour texture found where every surface had none replaces those surfaces at once.
      if (measured.colour() && colourSurfaces() == 0 && m_count != 0) {
        m_count = 0;
        m_next = 0;
      }
      for (uint32_t i = 0; i < m_count; ++i) {
        if (m_entries[i].surface == surface) {
          m_entries[i].answer = measured;
          return;
        }
      }
      Entry entry;
      entry.surface = surface;
      entry.answer = measured;
      if (m_count < kSurfaces) {
        m_entries[m_count++] = entry;
      } else {
        m_entries[m_next] = entry;
        m_next = (m_next + 1) % kSurfaces;
      }
    }

    void Votes::addShares(const Answer& measured) {
      for (uint32_t slot = 0; slot < kSlots; ++slot) {
        if (((measured.sharedSlots >> slot) & 1) == 0) {
          continue;
        }
        const float value = measured.colourShares[slot];
        const bool seen = ((m_sharedSlots >> slot) & 1) != 0;
        m_shareMin[slot] = seen ? (std::min)(m_shareMin[slot], value) : value;
        m_shareMax[slot] = seen ? (std::max)(m_shareMax[slot], value) : value;
        m_sharedSlots |= 1u << slot;
      }
    }

    uint32_t Votes::colourSurfaces() const {
      uint32_t colour = 0;
      for (uint32_t i = 0; i < m_count; ++i) {
        colour += m_entries[i].answer.colour() ? 1 : 0;
      }
      return colour;
    }

    uint32_t Votes::strongSurfaces() const {
      uint32_t strong = 0;
      for (uint32_t i = 0; i < m_count; ++i) {
        strong += m_entries[i].answer.colour() && m_entries[i].answer.strong ? 1 : 0;
      }
      return strong;
    }

    Votes::Share Votes::share(uint32_t slot) const {
      Share out;
      if (slot >= kSlots) {
        return out;
      }
      for (uint32_t i = 0; i < m_count; ++i) {
        const Answer& a = m_entries[i].answer;
        if (a.colour()) {
          out.wins += a.albedoSlot == slot ? 1 : 0;
          out.strongWins += a.albedoSlot == slot && a.strong ? 1 : 0;
          out.strength += a.albedoSlot == slot ? a.strength : 0.f;
          out.strongStrength += a.albedoSlot == slot && a.strong ? a.strength : 0.f;
          out.members += (a.memberSlots >> slot) & 1;
        }
        out.silent += ((a.respondingSlots >> slot) & 1) == 0 ? 1 : 0;
      }
      return out;
    }

    bool Votes::agreed(uint32_t slot, uint32_t unclearSurfaces, uint32_t measuredSurfaces) const {
      const Share sh = share(slot);
      return unclearSurfaces == 0 || sh.wins >= 2 || (sh.strongWins != 0 && measuredSurfaces < 3);
    }

    bool Votes::beats(const Share& a, const Share& b, bool strongOnly) {
      const uint32_t winsA = strongOnly ? a.strongWins : a.wins;
      const uint32_t winsB = strongOnly ? b.strongWins : b.wins;
      if (winsA != winsB) {
        return winsA > winsB;
      }
      const float strengthA = strongOnly ? a.strongStrength : a.strength;
      const float strengthB = strongOnly ? b.strongStrength : b.strength;
      return strengthA - strengthB > kStrengthTie * std::max(strengthA, strengthB);
    }

    Votes::Split Votes::split() const {
      Split out;
      const bool anyStrong = strongSurfaces() != 0;
      uint32_t best = 0;
      uint32_t second = 0;
      for (uint32_t slot = 0; slot < kSlots; ++slot) {
        const Share sh = share(slot);
        const uint32_t wins = anyStrong ? sh.strongWins : sh.wins;
        out.winningSlots |= sh.wins != 0 ? 1u << slot : 0u;
        if (wins > best) {
          second = best;
          best = wins;
        } else if (wins > second) {
          second = wins;
        }
      }
      out.withinBand = second != 0 && float(second) * kSwitch >= float(best);
      return out;
    }

    uint32_t Votes::colourSlots() const {
      uint32_t slots = 0;
      for (uint32_t i = 0; i < m_count; ++i) {
        slots |= m_entries[i].answer.colour() ? m_entries[i].answer.colourSlots : 0u;
      }
      return slots;
    }

    uint32_t Votes::realSlots() const {
      uint32_t slots = 0;
      uint32_t shape = 0;
      for (uint32_t i = 0; i < m_count; ++i) {
        slots |= m_entries[i].answer.realSlots;
        shape |= m_entries[i].answer.shapeSlots;
      }
      return (slots & ~colourSlots()) | shape;
    }

    uint32_t Votes::respondedSlots() const {
      uint32_t slots = 0;
      for (uint32_t i = 0; i < m_count; ++i) {
        slots |= m_entries[i].answer.colour() ? m_entries[i].answer.respondingSlots : 0u;
      }
      return slots;
    }

    bool Votes::layered() const {
      for (uint32_t slot = 0; slot < kSlots; ++slot) {
        if (((m_sharedSlots >> slot) & 1) != 0 && m_shareMax[slot] - m_shareMin[slot] > kShareSpread) {
          return true;
        }
      }
      const uint32_t slots = colourSlots();
      for (uint32_t slot = 0; slot < kSlots; ++slot) {
        if (((slots >> slot) & 1) == 0) {
          continue;
        }
        uint32_t responds = 0;
        uint32_t silent = 0;
        for (uint32_t i = 0; i < m_count; ++i) {
          const Answer& a = m_entries[i].answer;
          if (a.colour()) {
            const bool responded = ((a.respondingSlots >> slot) & 1) != 0;
            responds += responded ? 1 : 0;
            silent += responded ? 0 : 1;
          }
        }
        if (responds != 0 && silent != 0) {
          return true;
        }
      }
      return false;
    }

    Answer Votes::answer(const Answer& current) const {
      Answer out;
      const uint32_t colour = colourSurfaces();
      const uint32_t none = m_count - colour;
      // No colour needs four in five of the surfaces once a colour texture was found.
      if (colour == 0 || none * 5 >= m_count * 4) {
        for (uint32_t i = m_count; i-- > 0;) {
          const uint32_t e = (m_next + i) % m_count;
          if (noColour(m_entries[e].answer)) {
            out.rung = m_entries[e].answer.rung;
            break;
          }
        }
        return out;
      }
      // Strong votes decide the albedo when there are any.
      const bool anyStrong = strongSurfaces() != 0;
      const auto wins = [&](const Share& sh) { return anyStrong ? sh.strongWins : sh.wins; };
      std::array<Share, kSlots> shares;
      uint32_t majority = 0;
      for (uint32_t slot = 0; slot < kSlots; ++slot) {
        shares[slot] = share(slot);
        if (beats(shares[slot], shares[majority], anyStrong)) {
          majority = slot;
        }
      }
      // The band keeps the current slot against one that wins on a few more surfaces. An exact tie is decided by the
      // order above, never by which slot came first.
      uint32_t albedo = majority;
      if (current.colour() && current.albedoSlot < kSlots && wins(shares[current.albedoSlot]) != 0 &&
          wins(shares[current.albedoSlot]) < wins(shares[majority]) &&
          float(wins(shares[current.albedoSlot])) * kSwitch >= float(wins(shares[majority]))) {
        albedo = current.albedoSlot;
      }
      // The share rules decide whether the key is a composite. Its members are every slot that won or was a measured
      // member on any surface, so a layer with little weight is not lost.
      bool composite = false;
      for (uint32_t slot = 0; slot < kSlots; ++slot) {
        const Share& sh = shares[slot];
        const bool wasMember = current.colour() && ((current.memberSlots >> slot) & 1) != 0;
        // The measurements' own members, on most colour surfaces (half while it already is a member).
        const bool measured = wasMember ? sh.members * 2 >= colour : sh.members * 2 > colour;
        // A layer whose weight comes and goes: it wins on a fifth of the surfaces and is silent on at least one.
        const bool layer = sh.wins != 0 && float(sh.wins) >= kMemberShare * float(colour) && sh.silent != 0;
        composite |= slot != albedo && (measured || layer);
      }
      uint32_t members = 1u << albedo;
      if (composite) {
        for (uint32_t i = 0; i < m_count; ++i) {
          const Answer& a = m_entries[i].answer;
          if (a.colour()) {
            members |= a.memberSlots | (a.albedoSlot < kSlots ? 1u << a.albedoSlot : 0u);
          }
        }
      }
      out.albedoSlot = albedo;
      out.memberSlots = members;
      out.rung = (members & (members - 1)) != 0 ? Rung::Composite : Rung::Single;
      return out;
    }

    bool Scheduler::voted(const Key& key, uint64_t surface) {
      const uint32_t count = key.surfaceCount < kSurfaces ? key.surfaceCount : kSurfaces;
      for (uint32_t i = 0; i < count; ++i) {
        if (key.surfaces[i] == surface) {
          return true;
        }
      }
      return false;
    }

    bool Scheduler::avoided(const Key& key, uint64_t surface) {
      for (uint32_t i = 0; i < key.avoidCount; ++i) {
        if (key.avoid[i] == surface) {
          return true;
        }
      }
      return false;
    }

    void Scheduler::avoidSurface(Key& key, uint64_t surface) {
      if (avoided(key, surface)) {
        return;
      }
      if (key.avoidCount < kAvoidSurfaces) {
        key.avoid[key.avoidCount++] = surface;
      } else {
        key.avoid[key.avoidNext] = surface;
        key.avoidNext = (key.avoidNext + 1) % kAvoidSurfaces;
      }
    }

    Scheduler::Grant Scheduler::request(const Request& request, const Settings& settings) {
      m_seenThisFrame.insert(request.key);
      if (m_grantFrame != request.frame) {
        m_grantFrame = request.frame;
        m_grantsThisFrame = 0;
      }
      Key& key = m_keys[request.key];
      if (!key.seen) {
        key.seen = true;
        key.firstSeen = request.frame;
      }
      ++key.stats.draws;
      if (key.phase != Phase::Idle && request.frame > key.phaseFrame + kFlightTimeout) {
        // A stage whose replay never ran, or a bound stage whose draw did not come back. Both start over.
        key.stats.timeouts += key.phase == Phase::Stage1 || key.phase == Phase::Stage2 ? 1 : 0;
        key.phase = Phase::Idle;
      }
      if (request.view != key.lastView) {
        key.lastView = request.view;
        key.roundDone = false;
      }
      // Stages that covered nothing may cover something in a new view: the key tries again at the normal wait. It goes on
      // with the surfaces that did not have a turn yet, since starting over with the first drawn one would never reach a
      // surface drawn after several off screen. In the same view it goes on only with such surfaces, a few per view.
      if (key.emptyStreak != 0 && request.frame < key.retryFrame && request.frame >= key.emptyFrame + baseWait(Failure::Empty)) {
        const bool newView = request.view != key.emptyView;
        if (newView) {
          key.emptyStreak = 0;
          key.failStreak = 0;
          key.viewEmpties = 0;
        }
        if (newView || (key.viewEmpties < kEmptyPerView && !key.roundDone && !avoided(key, request.surface))) {
          key.retryFrame = 0;
        }
      }
      // The set's weight this frame and in the last one.
      if (key.sets.size() < kMaxSets || key.sets.count(request.set) != 0) {
        SetState& set = key.sets[request.set];
        if (set.frame == UINT32_MAX) {
          set.firstFrame = request.frame;
        }
        if (set.frame != request.frame) {
          set.lastWeight = set.frame != UINT32_MAX && set.frame + 1 == request.frame ? set.weight : 0;
          set.weight = 0;
          set.frame = request.frame;
        }
        set.weight += request.weight;
      }
      // A surface that read without any colour texture would read the same again at once.
      const bool avoid = avoided(key, request.surface) ||
                         (key.flat && request.surface == key.flatSurface && request.frame < key.flatFrame + kConfirmAnyFrames);
      if (!avoid) {
        key.freeFrame = request.frame;
      }
      if (request.frame < key.retryFrame) {
        ++key.stats.waitRetry;
        return {};
      }

      uint32_t stage = 0;
      bool bound = false;
      switch (key.phase) {
      case Phase::Idle:
        if (avoid) {
          ++key.stats.waitAvoided;
          return {};
        }
        if (!key.hasAnswer) {
          stage = 1;
        } else if (request.frame >= key.cooldownUntil && waitingSet(key, request.frame)) {
          // An answer is never carried to a texture set it was not measured on, so each set is measured in turn, the
          // heaviest first, before any confirmation or revalidation.
          stage = nextSet(key, request.set, request.frame) ? 1 : 0;
        } else if (request.frame >= key.cooldownUntil &&
                   (key.revalidate || (key.provisional && (!voted(key, request.surface) ||
                                                           request.frame >= key.answerFrame + kConfirmAnyFrames)) ||
                    (key.doubts != 0 && (!voted(key, request.surface) || request.frame >= key.doubtFrame + kConfirmAnyFrames)))) {
          // A provisional or contradicted answer is measured on another surface, or on any once none came.
          stage = 1;
        }
        break;
      case Phase::ZoomPending:
        // A zoomed retry runs on the draw that covered too little.
        if (request.surface == key.boundSurface) {
          stage = 1;
          bound = true;
        }
        break;
      case Phase::Stage2Pending:
        // Stage 2 runs on the draw stage 1 measured.
        if (request.surface == key.boundSurface && request.variant == key.boundVariant &&
            request.candidates == key.boundCandidates && request.slots == key.boundSlots) {
          stage = 2;
          bound = true;
        }
        break;
      default:
        break;
      }
      if (stage == 0) {
        key.stats.waitBusy += key.phase != Phase::Idle ? 1 : 0;
        return {};
      }
      if (!bound) {
        if (request.frame - key.windowStart >= kWindowFrames) {
          key.windowStart = request.frame;
          key.windowAnswers = 0;
          key.windowEmpties = 0;
        }
        if (key.windowAnswers >= kMeasurementsPerWindow) {
          ++key.stats.waitWindow;
          return {};
        }
      }
      const bool reprobe = key.hasAnswer;
      Eligible eligible;
      eligible.stage = stage;
      eligible.reprobe = reprobe;
      eligible.bound = bound;
      eligible.waited = request.frame - key.lastGrantFrame;
      m_eligible.emplace(request.key, eligible);
      if (m_chosen.count(request.key) == 0 || m_grantsThisFrame >= settings.perFrame) {
        return {};
      }

      m_chosen.erase(request.key);
      m_eligible.erase(request.key);
      ++m_grantsThisFrame;
      ++key.stats.grants;
      key.phase = stage == 1 ? Phase::Stage1 : Phase::Stage2;
      key.phaseFrame = request.frame;
      key.lastGrantFrame = request.frame;
      key.grantView = request.view;
      key.quickRetry = request.quickRetry;
      if (!bound) {
        key.revalidate = false;
        if (m_revalidationPending && m_revalidationKey == request.key) {
          m_revalidationPending = false;
        }
      }
      Grant grant;
      grant.stage = stage;
      grant.reprobe = reprobe;
      return grant;
    }

    void Scheduler::endFrame(uint32_t frame, const Settings& settings) {
      // One answered key drawn this frame is measured again per interval, in turn by key value. A turn that did not
      // start by the next one is given up.
      const uint32_t interval = settings.revalidationInterval;
      if (interval > 0 && frame % interval == 0) {
        if (m_revalidationPending) {
          const auto pending = m_keys.find(m_revalidationKey);
          if (pending != m_keys.end()) {
            pending->second.revalidate = false;
          }
          m_revalidationPending = false;
        }
        uint64_t next = 0;
        uint64_t lowest = 0;
        bool found = false;
        bool any = false;
        for (const uint64_t candidate : m_seenThisFrame) {
          const auto state = m_keys.find(candidate);
          if (state == m_keys.end() || !state->second.hasAnswer) {
            continue;
          }
          if (!any || candidate < lowest) {
            lowest = candidate;
            any = true;
          }
          if (candidate > m_revalidationCursor && (!found || candidate < next)) {
            next = candidate;
            found = true;
          }
        }
        if (any) {
          next = found ? next : lowest;
          m_revalidationCursor = next;
          m_revalidationKey = next;
          m_revalidationPending = true;
          m_keys[next].revalidate = true;
        }
      }

      // A key drawn this frame only on surfaces it avoids starts over with all of them.
      for (const uint64_t seen : m_seenThisFrame) {
        Key& key = m_keys[seen];
        if (key.avoidCount != 0 && key.freeFrame != frame) {
          key.avoidCount = 0;
          key.avoidNext = 0;
          // A round that began in an earlier view leaves surfaces not tried in this one.
          key.roundDone = key.roundView == key.lastView;
          key.roundView = key.lastView;
        }
      }

      // The keys of the next frame: bound stages first, then keys without an answer, then the longest wait. Keys with an
      // answer wait while a key without one could start.
      std::vector<std::pair<uint64_t, Eligible>> ranked;
      bool unanswered = false;
      for (const auto& entry : m_eligible) {
        unanswered |= !entry.second.reprobe && !entry.second.bound;
      }
      for (const auto& entry : m_eligible) {
        if (unanswered && entry.second.reprobe && !entry.second.bound) {
          continue;
        }
        ranked.push_back(entry);
      }
      std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
        if (a.second.bound != b.second.bound) {
          return a.second.bound;
        }
        if (a.second.reprobe != b.second.reprobe) {
          return !a.second.reprobe;
        }
        if (a.second.waited != b.second.waited) {
          return a.second.waited > b.second.waited;
        }
        return a.first < b.first;
      });
      m_chosen.clear();
      for (size_t i = 0; i < ranked.size(); ++i) {
        if (i < settings.perFrame) {
          m_chosen.insert(ranked[i].first);
        } else if (!ranked[i].second.reprobe) {
          ++m_keys[ranked[i].first].stats.notChosen;
        }
      }
      m_eligible.clear();
      m_seenThisFrame.clear();
    }

    void Scheduler::stage1Done(uint64_t key, uint32_t frame, uint64_t surface, uint64_t variant, uint32_t candidates,
                               const std::array<uint32_t, kMaxCandidates>& slots) {
      Key& state = m_keys[key];
      state.phase = Phase::Stage2Pending;
      state.phaseFrame = frame;
      state.retryFrame = 0;
      state.failStreak = 0;
      state.emptyStreak = 0;
      state.boundSurface = surface;
      state.boundVariant = variant;
      state.boundCandidates = candidates;
      state.boundSlots = slots;
    }

    void Scheduler::zoom(uint64_t key, uint32_t frame, uint64_t surface) {
      Key& state = m_keys[key];
      ++state.stats.zooms;
      state.phaseFrame = frame;
      state.retryFrame = 0;
      state.phase = Phase::ZoomPending;
      state.boundSurface = surface;
    }

    void Scheduler::failed(uint64_t key, uint32_t frame, uint64_t surface, uint64_t set, Failure failure) {
      Key& state = m_keys[key];
      if (const auto found = state.sets.find(set); found != state.sets.end() && ++found->second.failures >= kSetFailures) {
        found->second.measured = true;
      }
      ++state.stats.failures[size_t(failure)];
      state.phase = Phase::Idle;
      avoidSurface(state, surface);
      ++state.failStreak;
      state.emptyStreak = failure == Failure::Empty ? state.emptyStreak + 1 : 0;
      if (failure == Failure::Empty) {
        state.viewEmpties = state.emptyView == state.grantView ? state.viewEmpties + 1 : 1;
        state.emptyView = state.grantView;
        state.emptyFrame = frame;
        if (frame - state.windowStart >= kWindowFrames) {
          state.windowStart = frame;
          state.windowAnswers = 0;
          state.windowEmpties = 0;
        }
        ++state.windowEmpties;
      }
      uint32_t wait = baseWait(failure);
      if (state.failStreak > kBackoffAfter) {
        const uint32_t doublings = std::min(state.failStreak - kBackoffAfter, 8u);
        wait = std::min(wait << doublings, kMaxBackoff);
      }
      // A key that never answered and keeps covering nothing is hidden, and costs almost nothing.
      // Past the window's empty stages, a key covering nothing waits for the view to change, so a layer with no weight
      // costs one stage per camera move.
      if ((!state.hasAnswer && state.emptyStreak >= kHiddenAfter) ||
          (failure == Failure::Empty && state.windowEmpties >= kEmptyPerWindow)) {
        wait = state.quickRetry ? kQuickHiddenWait : kHiddenWait;
      }
      // While a key has no answer its surfaces show a guess, so one that is in view is measured again soon.
      state.visible = state.visible || failure != Failure::Empty;
      if (state.quickRetry && state.visible && !state.hasAnswer) {
        wait = std::min(wait, kVisibleWait);
      }
      state.retryFrame = frame + wait;
    }

    void Scheduler::dropped(uint64_t key, uint32_t stage) {
      Key& state = m_keys[key];
      ++state.stats.dropped;
      state.phase = stage == 2 ? Phase::Stage2Pending : Phase::Idle;
    }

    bool Scheduler::nextSet(const Key& key, uint64_t set, uint32_t frame) {
      const auto found = key.sets.find(set);
      // A set first drawn in this frame waits a frame, so that every set's weight of a whole frame is known.
      if (found == key.sets.end() || found->second.measured || found->second.firstFrame >= frame) {
        return false;
      }
      const auto weightOf = [](const SetState& s) {
        return std::max(s.lastWeight, s.weight);
      };
      for (const auto& [id, other] : key.sets) {
        if (!other.measured && id != set && weightOf(other) > weightOf(found->second)) {
          return false;
        }
      }
      return true;
    }

    bool Scheduler::waitingSet(const Key& key, uint32_t frame) {
      for (const auto& [id, set] : key.sets) {
        if (!set.measured && set.firstFrame < frame) {
          return true;
        }
      }
      return false;
    }

    uint32_t Scheduler::unmeasuredSets(uint64_t key) const {
      const auto found = m_keys.find(key);
      uint32_t count = 0;
      if (found != m_keys.end()) {
        for (const auto& [id, set] : found->second.sets) {
          count += set.measured ? 0 : 1;
        }
      }
      return count;
    }

    bool Scheduler::settled(uint64_t key, uint64_t set, uint32_t frame) const {
      const auto found = m_keys.find(key);
      if (found == m_keys.end()) {
        return false;
      }
      const Key& state = found->second;
      const auto own = state.sets.find(set);
      return state.phase == Phase::Idle && state.hasAnswer && !state.provisional && !state.revalidate && state.doubts == 0 &&
             (own == state.sets.end() || own->second.measured) && !waitingSet(state, frame);
    }

    Scheduler::Outcome Scheduler::finished(uint64_t key, uint32_t frame, uint64_t surface, uint64_t set, const Answer& measured) {
      Key& state = m_keys[key];
      if (state.sets.size() < kMaxSets || state.sets.count(set) != 0) {
        state.sets[set].measured = true;
      }
      state.phase = Phase::Idle;
      state.retryFrame = 0;
      state.failStreak = 0;
      state.emptyStreak = 0;
      state.cooldownUntil = frame + kCooldownFrames;
      ++state.stats.answers;
      if (frame - state.windowStart >= kWindowFrames) {
        state.windowStart = frame;
        state.windowAnswers = 0;
        state.windowEmpties = 0;
      }
      ++state.windowAnswers;
      if (!voted(state, surface)) {
        state.surfaces[state.surfaceCount % kSurfaces] = surface;
        ++state.surfaceCount;
      }
      const bool had = state.hasAnswer;
      const Answer before = state.answer;
      const bool wasProvisional = state.provisional;
      bool held = false;
      bool doubted = false;
      state.votes.addShares(measured);
      if (measured.ambiguous) {
        // No vote: the key keeps its answer, or stays without one.
        ++state.stats.ambiguous;
        ++state.ambiguous;
        // The same surface would read the same again, so a key without an answer looks at its other surfaces next.
        if (!had) {
          avoidSurface(state, surface);
          if (state.unclear.size() < kSurfaces && std::find(state.unclear.begin(), state.unclear.end(), surface) == state.unclear.end()) {
            state.unclear.push_back(surface);
          }
        }
      } else if (measured.rung == Rung::Unknown) {
        // A failed measurement is the answer only while there is no other.
        if (!had) {
          state.answer = measured;
          state.hasAnswer = true;
          state.provisional = true;
          state.answerFrame = frame;
        }
      } else {
        state.votes.add(surface, measured);
        const Answer next = state.votes.answer(had ? before : Answer());
        const uint32_t measuredSurfaces = std::min(state.surfaceCount, kSurfaces);
        held = !had && next.colour() && !state.votes.agreed(next.albedoSlot, uint32_t(state.unclear.size()), measuredSurfaces);
        const bool accepted = had && before.rung != Rung::Unknown;
        // A surface lost in fog or distance reads as one flat colour too, so one such reading is no answer yet.
        if (!accepted && next.rung == Rung::Untextured) {
          held = !state.flat || (surface == state.flatSurface && frame < state.flatFrame + kConfirmAnyFrames);
          if (!state.flat) {
            state.flat = true;
            state.flatSurface = surface;
            state.flatFrame = frame;
          }
        }
        doubted = accepted && disagrees(before, measured);
        state.doubts = doubted ? state.doubts + 1 : 0;
        state.doubtFrame = frame;
        const bool coloured = noColour(before) && next.colour();
        if (accepted && !samePaint(before, next) && !coloured && state.doubts < kDoubtsToSwitch) {
          // The answer stays. The vote counts, and the key is measured again soon.
        } else if (held) {
          // The vote counts, and the key waits for another surface that agrees. The set is measured again for its own
          // answer once the key has one.
          avoidSurface(state, surface);
          if (const auto found = state.sets.find(set); found != state.sets.end()) {
            found->second.measured = false;
          }
        } else if (!had || next != before) {
          state.answer = next;
          state.hasAnswer = true;
          state.provisional = true;
          state.answerFrame = frame;
          state.doubts = 0;
          state.flat = false;
          doubted = false;
        } else {
          // The same answer again confirms it.
          state.provisional = false;
        }
      }
      Outcome outcome;
      outcome.answer = state.answer;
      outcome.provisional = state.provisional;
      outcome.held = held;
      outcome.doubted = doubted;
      outcome.change = measured.ambiguous || held ? Change::None
                     : !had || state.answer != before ? Change::Answer
                     : wasProvisional != state.provisional ? Change::Provisional
                     : Change::None;
      return outcome;
    }

    bool Scheduler::hasAnswer(uint64_t key) const {
      const auto found = m_keys.find(key);
      return found != m_keys.end() && found->second.hasAnswer;
    }

    const Votes* Scheduler::votes(uint64_t key) const {
      const auto found = m_keys.find(key);
      return found != m_keys.end() ? &found->second.votes : nullptr;
    }

    uint32_t Scheduler::backingOff() const {
      uint32_t count = 0;
      for (const auto& [id, key] : m_keys) {
        count += key.failStreak > kBackoffAfter ? 1 : 0;
      }
      return count;
    }

    uint32_t Scheduler::hidden() const {
      uint32_t count = 0;
      for (const auto& [id, key] : m_keys) {
        count += !key.hasAnswer && key.emptyStreak >= kHiddenAfter ? 1 : 0;
      }
      return count;
    }

    std::vector<uint64_t> Scheduler::ambiguousKeys() const {
      std::vector<uint64_t> out;
      for (const auto& [id, key] : m_keys) {
        if (!key.hasAnswer && key.ambiguous != 0) {
          out.push_back(id);
        }
      }
      std::sort(out.begin(), out.end());
      return out;
    }

    std::vector<Scheduler::Report> Scheduler::takeUnanswered(uint32_t frame) {
      std::vector<Report> out;
      for (auto& [id, key] : m_keys) {
        if (key.hasAnswer || key.reported || !key.seen || frame - key.firstSeen < kReportFrames) {
          continue;
        }
        key.reported = true;
        Report report;
        report.key = id;
        report.frames = frame - key.firstSeen;
        report.failStreak = key.failStreak;
        report.hidden = key.emptyStreak >= kHiddenAfter;
        report.stats = key.stats;
        out.push_back(report);
      }
      return out;
    }

    void ZoomBoxes::store(uint64_t key, uint64_t surface, const Box& box, uint32_t frame) {
      Entry& entry = m_boxes[key];
      entry.surface = surface;
      entry.box = box;
      entry.untilFrame = frame + Scheduler::kFlightTimeout;
    }

    bool ZoomBoxes::use(uint64_t key, uint64_t surface, uint32_t frame, Box& box) {
      const auto found = m_boxes.find(key);
      if (found == m_boxes.end()) {
        return false;
      }
      if (frame > found->second.untilFrame) {
        m_boxes.erase(found);
        return false;
      }
      if (found->second.surface != surface) {
        return false;
      }
      box = found->second.box;
      found->second.untilFrame = frame + Scheduler::kFlightTimeout;
      return true;
    }

    bool ZoomBoxes::holds(uint64_t key, uint32_t frame) const {
      const auto found = m_boxes.find(key);
      return found != m_boxes.end() && frame <= found->second.untilFrame;
    }

    void ZoomBoxes::erase(uint64_t key) {
      m_boxes.erase(key);
    }

    OpacitySchedule::Start OpacitySchedule::request(uint64_t key, uint64_t surface, uint32_t frame) {
      State& state = m_states[key];
      if (state.pending || m_jobFrame == frame) {
        return {};
      }
      Start out;
      // A zoomed retry is due whatever the key's timers say.
      out.zoomed = m_zoom.use(key, surface, frame, out.box);
      if (!out.zoomed) {
        out.box = { 0.f, 0.f, 1.f, 1.f };
        // The key's other surfaces wait while a zoomed retry is due, until its box lapses.
        if (m_zoom.holds(key, frame) ||
            (state.value >= 0.f && frame - state.frame < kRemeasureFrames) ||
            (state.thin && state.thinSurface == surface && frame - state.thinFrame < kThinSurfaceFrames)) {
          return {};
        }
      }
      state.pending = true;
      m_jobFrame = frame;
      out.start = true;
      return out;
    }

    void OpacitySchedule::measured(uint64_t key, float value, uint32_t frame) {
      State& state = m_states[key];
      state.value = value;
      state.frame = frame;
      state.thin = false;
      m_zoom.erase(key);
    }

    bool OpacitySchedule::lowCoverage(uint64_t key, uint64_t surface, bool coveredAny, bool zoomed,
                                      const ZoomBoxes::Box& box, uint32_t frame, bool& firstThin) {
      State& state = m_states[key];
      state.pending = false;
      firstThin = false;
      if (coveredAny && !zoomed) {
        m_zoom.store(key, surface, box, frame);
        return true;
      }
      m_zoom.erase(key);
      firstThin = !state.thin;
      state.thin = true;
      state.thinSurface = surface;
      state.thinFrame = frame;
      return false;
    }

    void OpacitySchedule::release(uint64_t key) {
      m_states[key].pending = false;
    }

    float OpacitySchedule::value(uint64_t key) const {
      const auto found = m_states.find(key);
      return found != m_states.end() ? found->second.value : -1.f;
    }

    EmissionRetries::Turn EmissionRetries::turn(uint64_t surface, uint32_t frame, ZoomBoxes::Box& box) {
      if (m_zoom.use(surface, surface, frame, box)) {
        return Turn::Zoomed;
      }
      const auto found = m_thin.find(surface);
      if (found == m_thin.end()) {
        return Turn::Normal;
      }
      if (frame - found->second < kThinSurfaceFrames) {
        return Turn::Wait;
      }
      m_thin.erase(found);
      return Turn::Normal;
    }

    void EmissionRetries::measured(uint64_t surface) {
      m_zoom.erase(surface);
      m_thin.erase(surface);
    }

    bool EmissionRetries::lowCoverage(uint64_t surface, bool coveredAny, bool zoomed, const ZoomBoxes::Box& box, uint32_t frame) {
      if (coveredAny && !zoomed) {
        m_zoom.store(surface, surface, box, frame);
        return true;
      }
      m_zoom.erase(surface);
      m_thin[surface] = frame;
      return false;
    }

  } // namespace material_probe
} // namespace dxvk
