#pragma once

// Reuse of a world-space capture whose hashed constants changed only in registers that do not move its kept outputs
// (rtx.worldSpaceCapture.reuseUnmovedCaptures), and the per-shader account of what made draws capture again
// (rtx.worldSpaceCapture.logRecaptureRegisters). See documentation/WorldSpaceShaderCapture.md,
// "Captures whose changed constants move nothing".
// Pure logic without runtime types, so it can be unit tested (tests/rtx/unit/test_capture_reuse.cpp).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "../util/util_fast_cache.h"

namespace dxvk::capture_reuse {

  using Register = std::array<float, 4>;

  // The inputs besides the float registers, each hashed on its own, so the log can say which of them changed.
  enum class Part : uint8_t {
    Streams,    // the vertex streams: a refilled one by content, the others by buffer and version
    Indices,    // the index buffer, or the indices of a refilled one
    Draw,       // the draw range, the vertex declaration, the stream frequencies and the shader
    Selectors,  // the captured texture coordinate, instancing and cutout selectors
    Placement,  // the rounded object-to-world transform of a camera-relative fit
    Folded,     // the values of constant expressions
    Integers,   // the integer and bool constants
    Count
  };

  inline const char* partName(Part part) {
    switch (part) {
    case Part::Streams:   return "vertex streams";
    case Part::Indices:   return "indices";
    case Part::Draw:      return "range, declaration or shader";
    case Part::Selectors: return "selectors";
    case Part::Placement: return "placement";
    case Part::Folded:    return "folded constants";
    case Part::Integers:  return "integer or bool constants";
    default:              return "unknown";
    }
  }

  constexpr uint32_t kParts = uint32_t(Part::Count);

  // Decides when a kept capture whose vertices move, such as a tree in the wind, is tested or captured again
  // (rtx.worldSpaceCapture.reuseMovementPixels). The constants are always compared with the captured ones, so small
  // movements cannot add up. Between two tests the movement is taken to grow with the largest difference of a changed
  // constant, with a margin of two.
  struct MovementPace {
    // The largest difference of a constant from the captured one that needs no test.
    float safe = 0.f;
    // The camera at the last test, and the distance of the nearest tested vertex.
    std::array<float, 3> eye = {};
    float focal = 0.f;
    float nearest = 0.f;
    // Tests in a row that found too much movement, and the frames left without a test because of them: what moves in
    // every frame, such as a walking person, is captured without paying for a test each time.
    uint32_t failures = 0;
    uint32_t pause = 0;

    enum class Step : uint8_t { Keep, Test, Capture };

    // A test ran before, so the draw is known to move.
    bool tested() const {
      return focal > 0.f;
    }

    // focal is the picture's height in pixels per unit of height at distance 1.
    Step next(float difference, const std::array<float, 3>& eyeNow, float focalNow) {
      if (pause != 0) {
        --pause;
        return Step::Capture;
      }
      float moved = 0.f;
      for (uint32_t i = 0; i < 3; ++i) {
        moved += (eyeNow[i] - eye[i]) * (eyeNow[i] - eye[i]);
      }
      // A camera that comes closer or zooms in makes the same movement larger in the picture.
      const bool sameView = std::sqrt(moved) <= 0.1f * nearest && focalNow <= 1.1f * focal;
      return difference <= safe && sameView ? Step::Keep : Step::Test;
    }

    // Takes the result of a test: the largest movement in pixels.
    // Returns whether the draw keeps its vertices.
    bool take(float difference, float pixels, float limit, const std::array<float, 3>& eyeNow, float focalNow, float nearestNow) {
      // A movement that is not a number counts as too large. The tested vertices are a sample, so the draw is captured
      // again a little before the limit.
      const bool keep = pixels <= 0.8f * limit;
      const float grow = pixels > 0.f ? 0.5f * limit / pixels : 4.f;
      // Close to the limit the next test still waits for a quarter more, or it would run in every frame.
      safe = std::isfinite(pixels) ? difference * std::clamp(grow, keep ? 1.25f : 0.f, 4.f) : 0.f;
      eye = eyeNow;
      focal = focalNow;
      nearest = nearestNow;
      failures = keep ? 0 : failures + 1;
      // The first failure is the ordinary end of a kept capture, so only the ones that follow it at once pause the tests.
      pause = failures > 1 ? 1u << std::min(failures - 1, 6u) : 0u;
      return keep;
    }
  };

  // The vertices a mesh's movement is tested on. Each vertex takes the registers of its group through its index, and a
  // register moves only the vertices that take it, so every group is tested. Candidates are spread over each group's
  // vertices and only run once, to find the ones that move most.
  // A person has more combinations of bones than groups fit. Its vertices are then grouped by single registers.
  // A batch of hundreds of plants has too many of those too, and gets no candidates: a plant next to the camera would
  // move by many pixels while the tested ones stand far away.
  struct MovementSamples {
    static constexpr uint32_t kMaxGroups = 64;
    static constexpr uint32_t kMaxCandidates = 128;
    static constexpr uint32_t kMinSamples = 8;

    std::vector<uint32_t> candidates;
    // The part of the mesh each candidate stands for. One vertex of each part is tested.
    std::vector<uint32_t> parts;
    uint32_t partCount = 0;
    // The vertices tested, empty until choose has run.
    std::vector<uint32_t> samples;

    // vertices are the mesh's vertices and taken the registers each takes through its index.
    // Leaves no candidates when the mesh has too many groups to test them all.
    void spread(const std::vector<uint32_t>& vertices, const std::vector<std::array<uint64_t, 4>>& taken) {
      *this = MovementSamples();
      const size_t count = std::min(vertices.size(), taken.size());
      if (count == 0) {
        return;
      }
      std::vector<std::vector<uint32_t>> members;
      const auto group = [&](const auto& keysOf) {
        std::map<std::array<uint64_t, 4>, std::vector<uint32_t>> found;
        for (size_t i = 0; i < count; ++i) {
          keysOf(taken[i], [&](const std::array<uint64_t, 4>& key) { found[key].push_back(vertices[i]); });
          if (found.size() > 4 * kMaxGroups) {
            return false;
          }
        }
        members.clear();
        for (auto& [key, list] : found) {
          // The registers of one matrix are taken by the same vertices.
          if (std::find(members.begin(), members.end(), list) == members.end()) {
            members.push_back(std::move(list));
          }
        }
        return members.size() <= kMaxGroups;
      };
      const auto byCombination = [](const auto& registers, const auto& add) { add(registers); };
      const auto byRegister = [](const auto& registers, const auto& add) {
        bool any = false;
        for (uint32_t reg = 0; reg < 256; ++reg) {
          if ((registers[reg / 64] >> (reg % 64)) & 1u) {
            add({ reg, 0, 0, 0 });
            any = true;
          }
        }
        if (!any) {
          add({ 256, 0, 0, 0 });
        }
      };
      if (!group(byCombination) && !group(byRegister)) {
        return;
      }
      const uint32_t split = std::max(1u, (kMinSamples + uint32_t(members.size()) - 1) / uint32_t(members.size()));
      const uint32_t share = std::max(1u, kMaxCandidates / uint32_t(members.size()));
      for (const std::vector<uint32_t>& list : members) {
        const uint32_t count = std::min(share, uint32_t(list.size()));
        const uint32_t splits = std::min(split, count);
        for (uint32_t i = 0; i < count; ++i) {
          candidates.push_back(list[count > 1 ? size_t((uint64_t(list.size() - 1) * i) / (count - 1)) : 0]);
          parts.push_back(partCount + uint32_t((uint64_t(i) * splits) / count));
        }
        partCount += splits;
      }
    }

    // Picks the candidate that moved most of each part. movements has one value per candidate.
    void choose(const std::vector<float>& movements) {
      samples.assign(partCount, 0);
      std::vector<float> most(partCount, -1.f);
      for (size_t i = 0; i < candidates.size() && i < movements.size(); ++i) {
        if (movements[i] > most[parts[i]]) {
          most[parts[i]] = movements[i];
          samples[parts[i]] = candidates[i];
        }
      }
    }
  };

  // One capture's inputs as the change test hashed them: every input but the float registers in rest, and the float
  // registers with the values the hash took (patched and ignored registers zeroed, unkept components zeroed).
  struct Snapshot {
    uint64_t rest = 0;
    std::vector<Register> registers;
    // rest's inputs one by one, and the rounded placement the Placement part hashes, row by row.
    std::array<uint64_t, kParts> parts = {};
    std::array<float, 16> placement = {};
    // The pace of the kept capture's movement tests. Not an input, and never compared.
    MovementPace pace;
  };

  // The parts of rest that differ between two snapshots, one bit per Part.
  inline uint32_t differingParts(const Snapshot& a, const Snapshot& b) {
    uint32_t mask = 0;
    for (uint32_t i = 0; i < kParts; ++i) {
      mask |= a.parts[i] != b.parts[i] ? 1u << i : 0u;
    }
    return mask;
  }

  // The value rounded to a multiple of 1/steps. What rounds to zero gives +0, also from below: a hash tells -0 from +0,
  // and the zeros of a placement recomputed in each frame come out a hair above zero in one and below it in the next.
  inline float roundedTo(float value, float steps) {
    const float rounded = std::round(value * steps) / steps;
    return rounded == 0.f ? 0.f : rounded;
  }

  // How far apart the translations of a still object's placements in two frames can lie: a rounding step of 1/256 and two
  // float steps at the camera's distance from the origin, since each placement adds the camera's position of its frame.
  inline float placementTranslationStep(float cameraDistance) {
    return 1.f / 256.f + 2.f * std::numeric_limits<float>::epsilon() * cameraDistance;
  }

  // Whether two rounded placements lie at most one rounding step apart in every element: 1/4096 in the rotation and
  // scale rows, translationStep in the translation row. Such placements differ by the rounding of a transform recomputed
  // from the camera in each frame.
  inline bool placementsAdjacent(const std::array<float, 16>& a, const std::array<float, 16>& b, float translationStep = 1.f / 256.f) {
    for (uint32_t i = 0; i < 16; ++i) {
      const float step = i < 12 ? 1.f / 4096.f : translationStep;
      if (!(std::abs(a[i] - b[i]) <= step * 1.01f)) {
        return false;
      }
    }
    return true;
  }

  // The places where the meshes of a frame were drawn so far. Two passes of one object can round its place differently.
  class FramePlacements {
  public:
    using Placement = std::array<float, 16>;

    bool contains(XXH64_hash_t mesh, const Placement& placement, float translationStep) const {
      const uint32_t* pHead = m_heads.find(mesh);
      for (uint32_t i = pHead != nullptr ? *pHead : kEnd; i != kEnd; i = m_entries[i].next) {
        if (placementsAdjacent(m_entries[i].placement, placement, translationStep)) {
          return true;
        }
      }
      return false;
    }

    void insert(XXH64_hash_t mesh, const Placement& placement) {
      uint32_t& head = m_heads.emplace(mesh, kEnd);
      m_entries.push_back({ placement, head });
      head = uint32_t(m_entries.size() - 1);
    }

    void clear() {
      m_heads.clear();
      m_entries.clear();
    }

  private:
    static constexpr uint32_t kEnd = UINT32_MAX;
    struct Entry {
      Placement placement;
      // The entry added before this one for the same mesh, or kEnd.
      uint32_t next;
    };
    std::vector<Entry> m_entries;
    fast_frame_table<uint32_t> m_heads;
  };

  // The places objects stand at, from frame to frame. A place divided out of the camera comes back up to a rounding step
  // apart while the object stays still, so its own hash would name one surface anew in each frame.
  class StandingPlacements {
  public:
    using Placement = std::array<float, 16>;

    // A place used over fewer frames belongs to something that moves and is dropped after as many.
    static constexpr uint32_t kSettledFrames = 8;
    // How many frames a settled place is kept while nothing is drawn there, such as a hill behind the camera.
    static constexpr uint32_t kKeptFrames = 1 << 14;

    // Returns the hash of the first place seen within a rounding step of this one. cameraDistance() gives the camera's
    // distance from the origin and is only asked for a place not seen before.
    template<typename CameraDistance>
    XXH64_hash_t key(const Placement& placement, CameraDistance&& cameraDistance, uint32_t frame) {
      const XXH64_hash_t hash = XXH3_64bits(placement.data(), sizeof(placement));
      if (const auto known = m_known.find(hash); known != m_known.end()) {
        known->second->lastFrame = frame;
        return known->second->hashes[0];
      }
      // Either position can be the larger one, and the larger one sets the size of a float step.
      const float distance = (std::max)({ float(cameraDistance()), std::abs(placement[12]), std::abs(placement[13]), std::abs(placement[14]) });
      Place* pPlace = find(placement, placementTranslationStep(distance));
      if (pPlace == nullptr) {
        pPlace = m_places.emplace_back(std::make_unique<Place>()).get();
        pPlace->placement = placement;
        pPlace->index = m_places.size() - 1;
        pPlace->cell = cellKey(cellOf(placement[12]), cellOf(placement[13]), cellOf(placement[14]));
        pPlace->firstFrame = frame;
        m_cells[pPlace->cell].push_back(pPlace);
        m_unsettled.push_back(pPlace);
      }
      pPlace->lastFrame = frame;
      pPlace->hashes.push_back(hash);
      m_known.emplace(hash, pPlace);
      return pPlace->hashes[0];
    }

    // The latest answer for a draw that asks for the same placement in every frame.
    struct KeptKey {
      XXH64_hash_t key = 0;
      uint32_t frame = 0;
    };

    // As above for a caller that keeps one KeptKey per placement. A place is never dropped before it was unused for
    // kSettledFrames frames, so the kept answer holds for a part of them without a look at the place.
    template<typename CameraDistance>
    XXH64_hash_t key(const Placement& placement, KeptKey& kept, CameraDistance&& cameraDistance, uint32_t frame) {
      if (kept.key == 0 || frame - kept.frame >= kSettledFrames / 2) {
        kept.key = key(placement, std::forward<CameraDistance>(cameraDistance), frame);
        kept.frame = frame;
      }
      return kept.key;
    }

    // Drops the places nothing was drawn at for long. Moving objects leave one behind in every frame, so those are looked
    // at each time and the settled ones rarely.
    void forget(uint32_t frame) {
      size_t kept = 0;
      for (Place* pPlace : m_unsettled) {
        if (pPlace->lastFrame - pPlace->firstFrame >= kSettledFrames) {
          continue;
        }
        if (frame - pPlace->lastFrame > kSettledFrames) {
          erase(pPlace);
          continue;
        }
        m_unsettled[kept++] = pPlace;
      }
      m_unsettled.resize(kept);
      if (frame - m_sweepFrame < kKeptFrames / 4) {
        return;
      }
      m_sweepFrame = frame;
      for (size_t i = m_places.size(); i-- > 0;) {
        if (frame - m_places[i]->lastFrame > kKeptFrames) {
          erase(m_places[i].get());
        }
      }
    }

    size_t size() const {
      return m_places.size();
    }

  private:
    struct Place {
      Placement placement;
      // Every hash the place came with so far. The first one is its key.
      std::vector<XXH64_hash_t> hashes;
      XXH64_hash_t cell = 0;
      size_t index = 0;
      uint32_t firstFrame = 0;
      uint32_t lastFrame = 0;
    };

    static int64_t cellOf(float position) {
      return int64_t(std::floor(std::clamp(position, -1e15f, 1e15f)));
    }

    static XXH64_hash_t cellKey(int64_t x, int64_t y, int64_t z) {
      const int64_t cell[3] = { x, y, z };
      return XXH3_64bits(cell, sizeof(cell));
    }

    // The rounding steps are far smaller than a cell, so the place lies in this cell or next to it.
    Place* find(const Placement& placement, float step) const {
      std::array<int64_t, 3> low;
      std::array<int64_t, 3> high;
      for (uint32_t axis = 0; axis < 3; ++axis) {
        low[axis] = cellOf(placement[12 + axis] - step);
        high[axis] = cellOf(placement[12 + axis] + step);
      }
      for (uint32_t corner = 0; corner < 8; ++corner) {
        std::array<int64_t, 3> at = low;
        bool repeat = false;
        for (uint32_t axis = 0; axis < 3; ++axis) {
          if ((corner >> axis) & 1u) {
            at[axis] = high[axis];
            repeat = repeat || low[axis] == high[axis];
          }
        }
        const auto cell = repeat ? m_cells.end() : m_cells.find(cellKey(at[0], at[1], at[2]));
        if (cell == m_cells.end()) {
          continue;
        }
        for (Place* pPlace : cell->second) {
          if (placementsAdjacent(pPlace->placement, placement, step)) {
            return pPlace;
          }
        }
      }
      return nullptr;
    }

    void erase(Place* pPlace) {
      for (const XXH64_hash_t hash : pPlace->hashes) {
        m_known.erase(hash);
      }
      const auto cell = m_cells.find(pPlace->cell);
      std::vector<Place*>& places = cell->second;
      places.erase(std::find(places.begin(), places.end(), pPlace));
      if (places.empty()) {
        m_cells.erase(cell);
      }
      const size_t index = pPlace->index;
      std::swap(m_places[index], m_places.back());
      m_places[index]->index = index;
      m_places.pop_back();
    }

    std::vector<std::unique_ptr<Place>> m_places;
    std::vector<Place*> m_unsettled;
    // The places by the whole units they lie in.
    fast_unordered_map<std::vector<Place*>> m_cells;
    // The places by every hash they came with.
    fast_unordered_map<Place*> m_known;
    uint32_t m_sweepFrame = 0;
  };

  // The registers whose hashed values differ, bit for bit, between two snapshots. Registers past the shorter snapshot
  // count as zero there. expected is how many are likely to differ, if the caller knows it.
  inline std::vector<uint32_t> differingRegisters(const Snapshot& a, const Snapshot& b, size_t expected = 0) {
    std::vector<uint32_t> out;
    out.reserve(expected);
    const size_t count = std::max(a.registers.size(), b.registers.size());
    static const Register kZero = {};
    for (size_t reg = 0; reg < count; ++reg) {
      const Register& x = reg < a.registers.size() ? a.registers[reg] : kZero;
      const Register& y = reg < b.registers.size() ? b.registers[reg] : kZero;
      if (std::memcmp(x.data(), y.data(), sizeof(Register)) != 0) {
        out.push_back(uint32_t(reg));
      }
    }
    return out;
  }

  // The last frame's snapshot of a slot that the current one is nearest to: the same other inputs and the fewest
  // differing registers, so the copies of a mesh in other places are not taken for each other.
  // Returns -1 when no snapshot has the same other inputs. diff receives the differing registers of the one returned.
  inline int nearestSnapshot(const std::vector<Snapshot>& previous, const Snapshot& current, std::vector<uint32_t>& diff) {
    int best = -1;
    size_t bestCount = SIZE_MAX;
    static const Register kZero = {};
    for (size_t i = 0; i < previous.size() && bestCount != 0; ++i) {
      if (previous[i].rest != current.rest) {
        continue;
      }
      const Snapshot& a = previous[i];
      // Most draws that keep their vertices have an equal snapshot, which one comparison finds.
      if (a.registers.size() == current.registers.size() &&
          std::memcmp(a.registers.data(), current.registers.data(), a.registers.size() * sizeof(Register)) == 0) {
        best = int(i);
        bestCount = 0;
        break;
      }
      // Counting stops once the copy has as many differing registers as the best so far.
      const size_t count = std::max(a.registers.size(), current.registers.size());
      size_t differing = 0;
      for (size_t reg = 0; reg < count && differing < bestCount; ++reg) {
        const Register& x = reg < a.registers.size() ? a.registers[reg] : kZero;
        const Register& y = reg < current.registers.size() ? current.registers[reg] : kZero;
        differing += std::memcmp(x.data(), y.data(), sizeof(Register)) != 0 ? 1 : 0;
      }
      if (differing < bestCount) {
        best = int(i);
        bestCount = differing;
      }
    }
    if (bestCount == 0) {
      diff.clear();
    } else if (best >= 0) {
      diff = differingRegisters(previous[size_t(best)], current, bestCount);
    }
    return best;
  }

  // The last frame's snapshot whose rest differs from the current one in the fewest parts, and those parts.
  // Returns -1 when the slot holds none.
  inline int nearestParts(const std::vector<Snapshot>& previous, const Snapshot& current, uint32_t& parts) {
    int best = -1;
    uint32_t bestCount = UINT32_MAX;
    for (size_t i = 0; i < previous.size(); ++i) {
      const uint32_t mask = differingParts(previous[i], current);
      uint32_t count = 0;
      for (uint32_t bit = 0; bit < kParts; ++bit) {
        count += (mask >> bit) & 1u;
      }
      if (count < bestCount) {
        best = int(i);
        bestCount = count;
        parts = mask;
      }
    }
    return best;
  }

  // The last frame's snapshot that differs from the current one only in a placement one step away (placementsAdjacent).
  // Copies of a mesh share a slot, so every snapshot is looked at, and the one with the fewest differing registers is
  // taken, then the nearest one. Returns -1 when there is none.
  inline int adjacentPlacement(const std::vector<Snapshot>& previous, const Snapshot& current, float translationStep) {
    int best = -1;
    size_t bestRegisters = SIZE_MAX;
    float bestDistance = 0.f;
    for (size_t i = 0; i < previous.size(); ++i) {
      if (differingParts(previous[i], current) != 1u << uint32_t(Part::Placement) ||
          !placementsAdjacent(previous[i].placement, current.placement, translationStep)) {
        continue;
      }
      const size_t registers = differingRegisters(previous[i], current).size();
      float distance = 0.f;
      for (uint32_t axis = 12; axis < 15; ++axis) {
        distance = std::max(distance, std::abs(previous[i].placement[axis] - current.placement[axis]));
      }
      if (registers < bestRegisters || (registers == bestRegisters && distance < bestDistance)) {
        best = int(i);
        bestRegisters = registers;
        bestDistance = distance;
      }
    }
    return best;
  }

  // The words holding a shader's first count bool constants, with the bits past count cleared, so that bools the shader
  // does not declare do not change the hash. available is the number of words in bits.
  // Returns the number of words written to out.
  template<size_t N>
  inline uint32_t boolConstantWords(const uint32_t* bits, uint32_t available, uint32_t count, std::array<uint32_t, N>& out) {
    const uint32_t words = std::min({ (count + 31) / 32, available, uint32_t(N) });
    for (uint32_t i = 0; i < words; ++i) {
      out[i] = bits[i];
    }
    if (words != 0 && words * 32 > count) {
      out[words - 1] &= (1u << (count % 32)) - 1;
    }
    return words;
  }

  // Why a capture was or was not taken over from the last frame.
  enum class Reason : uint8_t {
    Reused,          // the changed registers move none of the kept outputs
    NoPrevious,      // the slot had no capture in the last frame
    OtherInputs,     // something besides the float registers changed: vertices, indices, placement, material
    TooManyRegisters,// more registers changed than the test runs for
    WorldValues,     // a changed register is hashed as a world value of a camera-relative fit
    NoProgram,       // the shader cannot run on the processor, or its vertices cannot be read there
    Indexed,         // a changed register is in reach of a relative read, whose index can differ per vertex
    FailedCheck,     // a self-check of the shader, the test run on more vertices, found a moved output
    OutputsMoved,    // a kept output of a tested vertex differs
    Untested,        // the mesh is not yet tested on all its vertices for these registers, and this frame's budget is spent
    SelfCheck,       // taken over, but captured again to compare
    Deferred,        // captured again in the next frame, to spread the captures over frames
    MovedLittle,     // the changed registers move the vertices by less than rtx.worldSpaceCapture.reuseMovementPixels
    Count
  };

  inline const char* reasonName(Reason reason) {
    switch (reason) {
    case Reason::Reused:           return "reused";
    case Reason::NoPrevious:       return "no capture of the slot in the last frame";
    case Reason::OtherInputs:      return "other inputs changed";
    case Reason::TooManyRegisters: return "too many registers changed";
    case Reason::WorldValues:      return "a world-value register changed";
    case Reason::NoProgram:        return "the shader or its vertices cannot be read on the processor";
    case Reason::Indexed:          return "a changed register is read through a per-vertex index";
    case Reason::FailedCheck:      return "an earlier check of the shader found a difference";
    case Reason::OutputsMoved:     return "the changed registers move a kept output";
    case Reason::Untested:         return "the test of all the mesh's vertices waits for a later frame";
    case Reason::SelfCheck:        return "captured again to check";
    case Reason::Deferred:         return "kept for a frame to spread the captures";
    case Reason::MovedLittle:      return "kept because it moved too little to see";
    default:                       return "unknown";
    }
  }

  // The most changed registers a draw is tested for. More are a new object, not a moved camera.
  constexpr uint32_t kMaxChangedRegisters = 64;

  // What the caller knows about a draw captured again.
  struct Facts {
    // A snapshot of the slot with the same other inputs was found.
    bool previous = false;
    // The snapshot found differs from the draw's inputs only in a placement one rounding step away
    // (rtx.worldSpaceCapture.reuseRoundedPlacements).
    bool roundedPlacement = false;
    // The slot had a capture in the last frame, whatever its inputs.
    bool slotKnown = false;
    uint32_t changedRegisters = 0;
    bool changesWorldValue = false;
    // A self-check of the shader found a difference earlier.
    bool shaderFailedCheck = false;
    // A changed register may be read through a relative read of the shader. The test runs a few vertices only, and the
    // vertices it skips may take that register through their own index.
    bool changesIndexedRegister = false;
    // The movement test found that the changed registers move the vertices by less than the limit since the capture.
    bool movedLittle = false;
    // The shader's straight-line program and the draw's vertices can be read on the processor.
    bool programRuns = false;
    // Every kept output of every tested vertex is the same with the last capture's registers and the current ones.
    bool outputsEqual = false;
    // The mesh has not been tested on all its vertices for these changed registers, and this frame cannot test it.
    bool untested = false;
    // This reuse is one the self-check captures again.
    bool selfCheckDue = false;
  };

  inline Reason decide(const Facts& facts) {
    if (!facts.slotKnown) {
      return Reason::NoPrevious;
    }
    if (!facts.previous || (facts.changedRegisters == 0 && !facts.roundedPlacement)) {
      return Reason::OtherInputs;
    }
    if (facts.changedRegisters == 0) {
      return Reason::Reused;
    }
    if (facts.changedRegisters > kMaxChangedRegisters) {
      return Reason::TooManyRegisters;
    }
    if (facts.changesWorldValue) {
      return Reason::WorldValues;
    }
    if (facts.shaderFailedCheck) {
      return Reason::FailedCheck;
    }
    if (facts.movedLittle) {
      return Reason::MovedLittle;
    }
    if (facts.changesIndexedRegister) {
      return Reason::Indexed;
    }
    if (!facts.programRuns) {
      return Reason::NoProgram;
    }
    if (!facts.outputsEqual) {
      return Reason::OutputsMoved;
    }
    if (facts.untested) {
      return Reason::Untested;
    }
    return facts.selfCheckDue ? Reason::SelfCheck : Reason::Reused;
  }

  // The most each changed register's components differ between two snapshots, in the order of the registers.
  inline std::vector<float> registerChanges(const std::vector<Register>& last, const std::vector<Register>& current,
                                            const std::vector<uint32_t>& changed) {
    std::vector<float> out;
    out.reserve(changed.size());
    for (const uint32_t reg : changed) {
      float most = std::numeric_limits<float>::infinity();
      if (reg < last.size() && reg < current.size()) {
        most = 0.f;
        for (uint32_t c = 0; c < 4; ++c) {
          const float difference = std::abs(current[reg][c] - last[reg][c]);
          most = std::isfinite(difference) ? std::max(most, difference) : std::numeric_limits<float>::infinity();
        }
      }
      out.push_back(most);
    }
    return out;
  }

  // What the tests of a mesh on all its vertices found for one set of changed registers (D3D9Rtx::unmovedMesh).
  // A small change can move the outputs by less than the tolerance where a larger one moves them,
  // so a result holds only for changes about as large as the tested ones.
  struct FullTest {
    // How much larger than the tested changes a change may be without a new test. The outputs can then differ by this
    // many times the tolerance.
    static constexpr float kGrowth = 4.f;

    enum class Answer {
      Unmoved,
      Moved,
      Untested,
    };

    // Per changed register, the largest change that a test found to move nothing. Empty before the first one.
    std::vector<float> unmoved;
    // Whether a test found a moved output.
    bool moved = false;

    Answer answer(const std::vector<float>& changes) const {
      bool within = unmoved.size() == changes.size();
      for (size_t i = 0; within && i < changes.size(); ++i) {
        within = std::isfinite(changes[i]) && changes[i] <= unmoved[i] * (moved ? 1.f : kGrowth);
      }
      return within ? Answer::Unmoved : moved ? Answer::Moved : Answer::Untested;
    }

    void add(const std::vector<float>& changes, bool equal) {
      if (!equal) {
        moved = true;
        return;
      }
      unmoved.resize(changes.size());
      for (size_t i = 0; i < changes.size(); ++i) {
        unmoved[i] = std::max(unmoved[i], changes[i]);
      }
    }

    // How many of the mesh's vertices the parts of the running test have covered.
    uint64_t tested = 0;
    // Per changed register, the smallest change those parts ran with.
    std::vector<float> partChanges;

    // Adds the test of the next count vertices of a mesh with this many vertices. The parts of one test run in different
    // frames, whose changes differ, so the whole test counts for the smallest of them.
    // Returns whether the test is over, because every vertex is covered or one moved.
    bool addPart(const std::vector<float>& changes, uint64_t count, uint64_t vertices, bool equal) {
      if (partChanges.size() != changes.size()) {
        partChanges = changes;
      }
      for (size_t i = 0; i < changes.size(); ++i) {
        partChanges[i] = std::min(partChanges[i], changes[i]);
      }
      tested += count;
      if (equal && tested < vertices) {
        return false;
      }
      add(equal ? partChanges : changes, equal);
      tested = 0;
      partChanges.clear();
      return true;
    }
  };

  // Paces the tests of a mesh on all its vertices (D3D9Rtx::unmovedMesh). Each mesh runs one per set of changed registers,
  // and another when the registers changed clearly more than in the tests before (FullTest). The processor needs one to
  // three microseconds per vertex, so a frame tests up to kVerticesPerFrame vertices, and a test goes on in later frames.
  // A mesh with more than kMaxVertices is never tested, so it is captured again whenever its registers change.
  struct FullTestBudget {
    static constexpr uint64_t kVerticesPerFrame = 1024;
    static constexpr uint64_t kMaxVertices = 32768;
    // The share of a frame for the first movement tests of new meshes (MovementSamples::candidates), which has its own
    // budget: many trees can come into view at once, and they are captured as before until their turn.
    static constexpr uint64_t kCandidatesPerFrame = 1024;
    uint64_t thisFrame = 0;

    // Returns how many of a mesh's vertices the frame has room to test, and counts them. left is what its test has to cover.
    uint64_t takePart(uint64_t vertices, uint64_t left) {
      if (vertices > kMaxVertices || thisFrame >= kVerticesPerFrame) {
        return 0;
      }
      const uint64_t part = std::min(left, kVerticesPerFrame - thisFrame);
      thisFrame += part;
      return part;
    }

    // Returns whether a test of this many vertices runs whole in this frame, and counts it if so.
    bool take(uint64_t vertices, uint64_t perFrame) {
      if (vertices == 0 || vertices > kMaxVertices || (thisFrame != 0 && thisFrame + vertices > perFrame)) {
        return false;
      }
      thisFrame += vertices;
      return true;
    }

    void endFrame() {
      thisFrame = 0;
    }
  };

  // The fresh captures whose vertices were never written, because the scene kept the object as it was. Such a draw has no
  // vertices to keep in the next frame either, so it would be captured and dropped in every frame. The scene takes it once
  // more instead, a limited number of draws per frame.
  class DroppedCaptures {
  public:
    static constexpr uint32_t kTakenPerFrame = 64;

    // Notes that the scene dropped the capture of this entry in this frame.
    void note(uint64_t entry) {
      const auto last = m_previous.find(entry);
      m_current[entry] = last != m_previous.end() && last->second;
    }

    // Returns whether the scene has to take the draw although nothing changed. A draw that was dropped even then, such as
    // a second pass of an object the scene has, is not asked for again while it is dropped in every frame.
    bool takeAgain(uint64_t entry) {
      const auto last = m_previous.find(entry);
      if (last == m_previous.end() || last->second || m_taken >= kTakenPerFrame) {
        return false;
      }
      ++m_taken;
      last->second = true;
      return true;
    }

    bool droppedLastFrame(uint64_t entry) const {
      return m_previous.count(entry) != 0;
    }

    void endFrame() {
      m_previous.swap(m_current);
      m_current.clear();
      m_taken = 0;
    }

  private:
    // The dropped entries, and whether the scene was asked to take them.
    fast_frame_map<bool> m_current;
    fast_frame_map<bool> m_previous;
    uint32_t m_taken = 0;
  };

  // Picks the kept captures that the self-check (rtx.worldSpaceCapture.reuseUnmovedCheckInterval) captures again, and
  // spreads them over frames (rtx.worldSpaceCapture.reuseUnmovedChecksPerFrame). A check that is due in a frame that
  // already ran its share waits for the next kept capture with room, in a later frame. At most kMaxOwed checks wait.
  struct CheckPacer {
    static constexpr uint32_t kMaxOwed = 64;
    uint32_t counter = 0;
    uint32_t owed = 0;
    uint32_t thisFrame = 0;
    // How many checks ran so far.
    uint64_t ran = 0;

    // Counts one kept capture.
    // Returns whether it is checked. interval 0 checks none, and perFrame 0 runs every check in the frame it falls due.
    bool due(int32_t interval, int32_t perFrame) {
      if (interval <= 0) {
        owed = 0;
        return false;
      }
      if (++counter % uint32_t(interval) == 0) {
        owed = std::min(owed + 1, kMaxOwed);
      }
      if (owed == 0 || (perFrame > 0 && thisFrame >= uint32_t(perFrame))) {
        return false;
      }
      --owed;
      ++thisFrame;
      ++ran;
      return true;
    }

    void endFrame() {
      thisFrame = 0;
    }
  };

  // Whether a draw captured again for a reason that only its float registers gave can keep its vertices for one more
  // frame (rtx.worldSpaceCapture.recapturesPerFrame). Such draws are captured past the frame's share in the next frame,
  // whatever that frame's share, so a draw is never more than one frame late.
  inline bool deferrable(Reason reason) {
    return reason == Reason::OutputsMoved || reason == Reason::Indexed || reason == Reason::WorldValues ||
           reason == Reason::NoProgram || reason == Reason::TooManyRegisters || reason == Reason::FailedCheck;
  }

  struct RecaptureSpread {
    uint32_t thisFrame = 0;
    // Kept captures deferred in this frame and in the last one, by the slot and the snapshot they were captured with.
    std::unordered_set<uint64_t> deferred;
    std::unordered_set<uint64_t> deferredLast;

    // Counts one draw that is to be captured again.
    // Returns whether it keeps its vertices for this frame instead. perFrame 0 defers none.
    bool defer(uint64_t key, int32_t perFrame) {
      if (perFrame <= 0) {
        return false;
      }
      if (deferredLast.count(key) != 0 || thisFrame < uint32_t(perFrame)) {
        ++thisFrame;
        return false;
      }
      deferred.insert(key);
      return true;
    }

    void endFrame() {
      deferredLast.swap(deferred);
      deferred.clear();
      thisFrame = 0;
    }
  };

  // Whether a draw with this reason shows the vertices of an earlier frame.
  inline bool keepsVertices(Reason reason) {
    return reason == Reason::Reused || reason == Reason::Deferred || reason == Reason::MovedLittle;
  }

  // The register values the last capture ran with, as far as they reach the kept outputs: a component the outputs take
  // comes from the snapshot, every other one from the current constants, since it moves no kept output.
  // kept(reg, component) tells whether the outputs take that component.
  template<typename Kept>
  inline Register lastValue(const Register& current, const Register& hashed, uint32_t reg, const Kept& kept) {
    Register value = current;
    for (uint32_t c = 0; c < 4; ++c) {
      if (kept(reg, c)) {
        value[c] = hashed[c];
      }
    }
    return value;
  }

  // Whether two runs of the vertex program give the same kept outputs. Both hold the same number of values, such as the
  // components of one output of one vertex. Values agree when they are equal or within relative rounding of the
  // larger, since the two runs add the same terms in the same order except for the registers that changed.
  template<typename Values = std::vector<float>>
  bool outputsMatch(const Values& a, const Values& b, float relative = 1e-6f) {
    if (a.size() != b.size() || a.empty()) {
      return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
      if (!std::isfinite(a[i]) || !std::isfinite(b[i])) {
        return false;
      }
      const float scale = std::max({ std::abs(a[i]), std::abs(b[i]), 1.f });
      if (std::abs(a[i] - b[i]) > relative * scale) {
        return false;
      }
    }
    return true;
  }

  // The vertices tested on the processor: up to count vertex indices spread over first .. first + vertices - 1, with the
  // first and the last always among them.
  inline std::vector<uint32_t> sampleVertices(uint32_t first, uint32_t vertices, uint32_t count) {
    std::vector<uint32_t> out;
    if (vertices == 0 || count == 0) {
      return out;
    }
    out.reserve(std::min(vertices, count));
    if (vertices <= count) {
      for (uint32_t i = 0; i < vertices; ++i) {
        out.push_back(first + i);
      }
      return out;
    }
    for (uint32_t i = 0; i < count; ++i) {
      out.push_back(first + uint32_t((uint64_t(vertices - 1) * i) / (count - 1)));
    }
    return out;
  }

  // count of a mesh's vertices one after another, from first on and from the start again past the last one.
  inline std::vector<uint32_t> consecutiveVertices(uint64_t first, uint64_t vertices, uint64_t count) {
    std::vector<uint32_t> out;
    count = std::min(count, vertices);
    out.reserve(size_t(count));
    for (uint64_t i = 0; i < count; ++i) {
      out.push_back(uint32_t((first + i) % vertices));
    }
    return out;
  }

  // The vertices the indices of a draw name, relative to minVertex, in order and each once. A game can pass the vertex
  // range of a whole batch and draw a part of it. False when an index lies outside the range the draw was given.
  template<typename T>
  bool drawnVertices(const T* pIndices, uint64_t indexCount, uint32_t minVertex, uint32_t vertexCount, std::vector<uint32_t>& out) {
    out.clear();
    std::vector<uint64_t> drawn((size_t(vertexCount) + 63) / 64);
    for (uint64_t i = 0; i < indexCount; ++i) {
      const uint32_t index = pIndices[i];
      if (index < minVertex || index - minVertex >= vertexCount) {
        return false;
      }
      drawn[(index - minVertex) / 64] |= 1ull << ((index - minVertex) % 64);
    }
    for (uint32_t vertex = 0; vertex < vertexCount; ++vertex) {
      if ((drawn[vertex / 64] >> (vertex % 64)) & 1u) {
        out.push_back(vertex);
      }
    }
    return true;
  }

  // Whether a changed register may be read through a relative read of the shader, without knowing the mesh's reach.
  // relativeFirst is the lowest register a relative read c[a0 + n] names, and UINT32_MAX when the shader has none.
  // The address register can be negative, so a relative read can reach any register, also below relativeFirst.
  inline bool reachesIndexed(const std::vector<uint32_t>& changed, uint32_t relativeFirst) {
    return relativeFirst != UINT32_MAX && !changed.empty();
  }

  // Draws captured again, and why, for one vertex shader since the last log line.
  // Why a draw whose registers were kept found no vertices for its inputs as a whole, so it was captured again.
  enum class KeptMiss : uint8_t {
    Material,   // the last frame's copy with the same registers had another material
    Categories, // the last frame's copy with the same registers had other categories
    Dropped,    // the last frame's capture was dropped because the scene skipped the draw, so nothing wrote it
    NoVertices, // the last frame's entry for these inputs holds no vertices
    TooSmall,   // the kept vertices are fewer than the draw needs
    Unknown,    // none of the above was found
    Count
  };

  inline const char* keptMissName(KeptMiss miss) {
    switch (miss) {
    case KeptMiss::Material:   return "material";
    case KeptMiss::Categories: return "categories";
    case KeptMiss::Dropped:    return "dropped by the scene in the last frame";
    case KeptMiss::NoVertices: return "no kept vertices";
    case KeptMiss::TooSmall:   return "kept vertices too few";
    default:                   return "kept vertices missed for an unknown reason";
    }
  }

  struct ShaderAccount {
    uint32_t recaptures = 0;
    // Draws that kept their vertices although registers changed.
    uint32_t reused = 0;
    uint32_t reasons[uint32_t(Reason::Count)] = {};
    // Draws whose float registers alone changed, by register: how often each differed.
    std::map<uint32_t, uint32_t> registers;
    // Self-check captures compared with the vertices that would have been taken over, and those that differed.
    uint32_t checked = 0;
    uint32_t mismatches = 0;
    // Draws captured again for other inputs, by the part that differed from the nearest snapshot of the slot, and
    // draws whose registers were kept but that found no vertices for their inputs as a whole, by KeptMiss.
    uint32_t otherParts[kParts] = {};
    uint32_t keptMisses[uint32_t(KeptMiss::Count)] = {};
    // Draws that kept their vertices for a frame to spread the captures.
    uint32_t deferred = 0;
    // Draws that kept their vertices because they moved too little to see, and the movement tests run for the shader.
    uint32_t movedLittle = 0;
    uint32_t movementTests = 0;

    void addKeptMiss(KeptMiss miss) {
      ++keptMisses[uint32_t(miss)];
    }

    void addParts(uint32_t parts) {
      for (uint32_t i = 0; i < kParts; ++i) {
        otherParts[i] += (parts >> i) & 1u;
      }
    }

    void add(Reason reason, const std::vector<uint32_t>& changed) {
      ++recaptures;
      ++reasons[uint32_t(reason)];
      if (reason != Reason::NoPrevious && reason != Reason::OtherInputs) {
        for (const uint32_t reg : changed) {
          ++registers[reg];
        }
      }
    }
  };

  // The registers that changed in at least minShare of the draws, as ranges with their counts, such as
  // "c0-3 120, c12 118". Up to maxRanges ranges, most frequent first.
  inline std::string formatRegisters(const std::map<uint32_t, uint32_t>& registers, uint32_t draws, float minShare = 0.1f,
                                     size_t maxRanges = 12) {
    struct Range { uint32_t first; uint32_t last; uint32_t count; };
    std::vector<Range> ranges;
    for (const auto& [reg, count] : registers) {
      if (float(count) < minShare * float(draws)) {
        continue;
      }
      if (!ranges.empty() && ranges.back().last + 1 == reg && ranges.back().count == count) {
        ranges.back().last = reg;
      } else {
        ranges.push_back({ reg, reg, count });
      }
    }
    std::stable_sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.count > b.count; });
    std::string out;
    for (size_t i = 0; i < ranges.size() && i < maxRanges; ++i) {
      const Range& r = ranges[i];
      out += (out.empty() ? "c" : ", c") + std::to_string(r.first) + (r.last != r.first ? "-" + std::to_string(r.last) : std::string()) +
             " " + std::to_string(r.count);
    }
    return out.empty() ? std::string("none") : out;
  }

  // A list of registers as ranges, such as "c0-3, c12".
  inline std::string formatRegisterList(std::vector<uint32_t> registers) {
    std::sort(registers.begin(), registers.end());
    registers.erase(std::unique(registers.begin(), registers.end()), registers.end());
    std::string out;
    for (size_t i = 0; i < registers.size();) {
      size_t last = i;
      while (last + 1 < registers.size() && registers[last + 1] == registers[last] + 1) {
        ++last;
      }
      out += (out.empty() ? "c" : ", c") + std::to_string(registers[i]) +
             (last != i ? "-" + std::to_string(registers[last]) : std::string());
      i = last + 1;
    }
    return out.empty() ? std::string("none") : out;
  }

  // The parts that differed for draws captured again for other inputs, such as " | other inputs: placement 120,
  // material or categories 2". Empty when there were none.
  inline std::string formatOtherInputs(const ShaderAccount& account) {
    std::string out;
    for (uint32_t i = 0; i < kParts; ++i) {
      if (account.otherParts[i] != 0) {
        out += (out.empty() ? "" : ", ") + std::string(partName(Part(i))) + " " + std::to_string(account.otherParts[i]);
      }
    }
    for (uint32_t i = 0; i < uint32_t(KeptMiss::Count); ++i) {
      if (account.keptMisses[i] != 0) {
        out += (out.empty() ? "" : ", ") + std::string(keptMissName(KeptMiss(i))) + " " + std::to_string(account.keptMisses[i]);
      }
    }
    return out.empty() ? out : " | other inputs: " + out;
  }

}
