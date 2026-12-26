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
#pragma once

// Translator toolkit: the copies of a mesh that one draw places from a table of constants, such as the plants of a
// batch. Each copy gets a hash of its own mesh, and each place in the world an identity that does not depend on the
// batch, the table row or the draw it came from. No backend or game API types, so it is tested without a device. See
// documentation/WorldSpaceShaderCapture.md, "Models for copies placed from a table".

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

#include "frame_batch.h"
#include "../../util/util_matrix.h"
#include "../../util/util_vector.h"
#include "../../util/xxHash/xxhash.h"

namespace dxvk {
  namespace translator {

    // One vertex element of a batch, as the hash of a copy reads it.
    struct CopyElement {
      const uint8_t* pBase = nullptr;
      uint32_t stride = 0;
      uint32_t size = 0;
      // The element's usage, usage index and type.
      uint32_t semantic = 0;
    };

    // One copy of the mesh in a batch.
    struct MeshCopy {
      // The same for every copy of the mesh, in every batch, table row and session.
      XXH64_hash_t hash = 0;
      // One of its vertices.
      uint32_t vertex = 0;
      uint32_t vertexCount = 0;
      uint32_t triangleCount = 0;
      // Its first and last triangle in the batch. A draw that ends before the first does not show the copy, and one that
      // ends before the last shows a part of it.
      uint32_t firstTriangle = 0;
      uint32_t lastTriangle = 0;
    };

    // Splits a batch into its copies. corners holds three vertices per triangle, rows the table row each vertex chooses,
    // and elements the vertex data without the elements that hold the row. The hash covers the vertices and which of
    // them form triangles. It leaves out the winding, because a batch can hold every second copy the other way around.
    // The first triangles belong to the draw, as many as drawn says. A game can end a draw within a copy, so the triangles
    // after them are read on for as long as they complete the last copy or start another one, and every copy is whole.
    // drawn receives the number of triangles read. Returns false when a triangle of the draw joins two copies.
    inline bool splitCopies(const std::vector<uint32_t>& corners, uint32_t& drawn, const std::vector<uint64_t>& rows,
                            std::vector<CopyElement> elements, std::vector<MeshCopy>& copies) {
      copies.clear();
      std::sort(elements.begin(), elements.end(), [](const CopyElement& a, const CopyElement& b) { return a.semantic < b.semantic; });
      constexpr uint32_t kNone = ~0u;
      struct Builder {
        MeshCopy copy;
        std::vector<uint32_t> triangles;
        std::vector<uint32_t> vertices;
      };
      std::vector<Builder> builders;
      std::unordered_map<uint64_t, uint32_t> byRow;
      // The number of each vertex within its copy, in the order the triangles name them.
      std::vector<uint32_t> numbers(rows.size(), kNone);
      const uint32_t count = uint32_t(corners.size() / 3);
      const uint32_t own = drawn;
      uint32_t last = kNone;
      uint64_t lastRow = 0;
      for (drawn = 0; drawn < count; ++drawn) {
        const uint32_t* pCorners = &corners[size_t(drawn) * 3];
        uint32_t triangle[3] = { pCorners[0], pCorners[1], pCorners[2] };
        if (triangle[0] >= rows.size() || triangle[1] >= rows.size() || triangle[2] >= rows.size()) {
          if (drawn < own) {
            return false;
          }
          break;
        }
        if (triangle[0] == triangle[1] || triangle[1] == triangle[2] || triangle[0] == triangle[2]) {
          continue;
        }
        const uint64_t row = rows[triangle[0]];
        const bool joins = rows[triangle[1]] != row || rows[triangle[2]] != row;
        if (joins && drawn < own) {
          return false;
        }
        if (joins) {
          break;
        }
        // The triangles of a copy mostly follow each other.
        if (last == kNone || row != lastRow) {
          const auto [found, isNew] = byRow.emplace(row, uint32_t(builders.size()));
          // Past the draw, a triangle of a finished copy belongs to another mesh.
          if (!isNew && drawn >= own) {
            break;
          }
          if (isNew) {
            builders.emplace_back();
            builders.back().copy.vertex = triangle[0];
            builders.back().copy.firstTriangle = drawn;
          }
          last = found->second;
          lastRow = row;
        }
        Builder& builder = builders[last];
        std::sort(triangle, triangle + 3);
        for (const uint32_t vertex : triangle) {
          if (numbers[vertex] == kNone) {
            numbers[vertex] = uint32_t(builder.vertices.size());
            builder.vertices.push_back(vertex);
          }
          builder.triangles.push_back(numbers[vertex]);
        }
        builder.copy.lastTriangle = drawn;
        ++builder.copy.triangleCount;
      }
      std::vector<uint8_t> bytes;
      for (Builder& builder : builders) {
        bytes.clear();
        for (const CopyElement& element : elements) {
          const size_t start = bytes.size();
          bytes.resize(start + sizeof(element.semantic) + builder.vertices.size() * element.size);
          std::memcpy(&bytes[start], &element.semantic, sizeof(element.semantic));
          uint8_t* pWrite = bytes.data() + start + sizeof(element.semantic);
          for (const uint32_t vertex : builder.vertices) {
            std::memcpy(pWrite, element.pBase + size_t(vertex) * element.stride, element.size);
            pWrite += element.size;
          }
        }
        const XXH64_hash_t topology = XXH3_64bits(builder.triangles.data(), builder.triangles.size() * sizeof(uint32_t));
        builder.copy.hash = XXH3_64bits_withSeed(bytes.data(), bytes.size(), topology);
        builder.copy.vertexCount = uint32_t(builder.vertices.size());
        copies.push_back(builder.copy);
      }
      return true;
    }

    // The corners of a triangle strip's triangles, three per triangle. Triangles that only join two strips have two equal
    // corners.
    inline void stripCorners(const std::vector<uint32_t>& strip, std::vector<uint32_t>& corners) {
      corners.clear();
      for (size_t i = 0; i + 2 < strip.size(); ++i) {
        const bool odd = (i & 1) != 0;
        corners.push_back(strip[i]);
        corners.push_back(strip[odd ? i + 2 : i + 1]);
        corners.push_back(strip[odd ? i + 1 : i + 2]);
      }
    }

    // A place a game works out from numbers relative to the camera changes a little with every camera move. This is how
    // far apart two such results of one place can be.
    inline float placeRounding(const Vector3& place, const Vector3& eye) {
      return 1e-3f + 4e-6f * (length(place) + length(eye));
    }

    // The same for the place of a mesh, whose own rounding is 0 when it is made from the game's own numbers alone.
    inline float meshRounding(const Matrix4& objectToWorld, float rounding) {
      return (std::max)(rounding, placeRounding(objectToWorld[3].xyz(), Vector3(0.f)));
    }

    // Whether an object that stood at held still stands there, when two results of one place can lie rounding apart.
    // Never for a rounding of 0, whose places are the game's own numbers.
    inline bool holdsPlace(const Matrix4& held, const Matrix4& now, float rounding) {
      constexpr float kTurnRounding = 1e-3f;
      if (rounding <= 0.f || length(held[3].xyz() - now[3].xyz()) > rounding) {
        return false;
      }
      for (uint32_t axis = 0; axis < 3; ++axis) {
        if (length(held[axis].xyz() - now[axis].xyz()) > kTurnRounding * length(now[axis].xyz())) {
          return false;
        }
      }
      return true;
    }

    // Finds places by the cells of a grid, because two results of one place can differ by rounding.
    struct PlaceGrid {
      static constexpr float kCellSize = 4.f;

      // The cell of a place. Places with different seeds never share a cell.
      static uint64_t cellAt(uint64_t seed, const Vector3& place) {
        return cellKey(seed, cellOf(place.x), cellOf(place.y), cellOf(place.z));
      }

      // Calls visit with every cell within rounding of the place, at most a cell's size.
      template<typename Visit>
      static void cellsAround(uint64_t seed, const Vector3& place, float rounding, Visit&& visit) {
        const Vector3 low = place - Vector3(rounding);
        const Vector3 high = place + Vector3(rounding);
        for (int32_t x = cellOf(low.x); x <= cellOf(high.x); ++x) {
          for (int32_t y = cellOf(low.y); y <= cellOf(high.y); ++y) {
            for (int32_t z = cellOf(low.z); z <= cellOf(high.z); ++z) {
              visit(cellKey(seed, x, y, z));
            }
          }
        }
      }

      // The same turn and scale, but for a difference nobody sees. A game can draw one of two detail levels a fraction of
      // a percent larger while both show, so that they do not lie in the same place.
      static bool sameShape(const Matrix4& a, const Matrix4& b) {
        constexpr float kShapeTolerance = 5e-3f;
        for (uint32_t axis = 0; axis < 3; ++axis) {
          const Vector3 now = b[axis].xyz();
          if (length(a[axis].xyz() - now) > kShapeTolerance * length(now)) {
            return false;
          }
        }
        return true;
      }

    private:
      static int32_t cellOf(float value) {
        constexpr float kLimit = 1e9f;
        return int32_t(std::floor(std::clamp(value / kCellSize, -kLimit, kLimit)));
      }

      static uint64_t cellKey(uint64_t seed, int32_t x, int32_t y, int32_t z) {
        const int32_t cell[3] = { x, y, z };
        return XXH3_64bits_withSeed(cell, sizeof(cell), seed);
      }
    };

    // Where the model of a copy stands, and since when.
    class PlacedCopies {
    public:
      struct Entry {
        // The model that replaces the copy, and what it shows of the draw (CopyLook::key).
        uint64_t model = 0;
        uint64_t look = 0;
        Matrix4 objectToWorld;
        uint32_t frameLastSeen = 0;
      };

      struct Found {
        uint64_t handle = 0;
        // The place is new, and the entry was made with the given handle.
        bool created = false;
        // The first copy of this frame at the place. A plant drawn twice, by two batches or in two levels of detail with
        // one model, is one entry.
        bool first = false;
      };

      // The entry of the model at this place. The first place is held, so an entry stands still while the numbers it comes
      // from change by rounding.
      Found find(uint64_t model, const Matrix4& objectToWorld, float rounding, uint32_t frame, uint64_t newHandle, uint64_t look = 0) {
        const uint64_t known = handleAt(model, objectToWorld, rounding, look);
        Found found;
        found.created = known == 0;
        found.handle = found.created ? newHandle : known;
        Entry& entry = m_entries[found.handle];
        if (found.created) {
          entry.model = model;
          entry.look = look;
          entry.objectToWorld = objectToWorld;
          m_cells[cellKeyOf(entry)].push_back(newHandle);
        }
        found.first = found.created || entry.frameLastSeen != frame;
        entry.frameLastSeen = frame;
        return found;
      }

      // The handle of the model's entry at this place, or 0.
      uint64_t handleAt(uint64_t model, const Matrix4& objectToWorld, float rounding, uint64_t look = 0) const {
        const Vector3 place = objectToWorld[3].xyz();
        rounding = (std::min)(rounding, PlaceGrid::kCellSize);
        uint64_t best = 0;
        float bestDistance = 0.f;
        PlaceGrid::cellsAround(model, place, rounding, [&](uint64_t key) {
          const auto cell = m_cells.find(key);
          if (cell == m_cells.end()) {
            return;
          }
          for (const uint64_t handle : cell->second) {
            const Entry& entry = m_entries.at(handle);
            const float distance = length(entry.objectToWorld[3].xyz() - place);
            if (entry.model == model && entry.look == look && distance <= rounding &&
                PlaceGrid::sameShape(entry.objectToWorld, objectToWorld) && (best == 0 || distance < bestDistance)) {
              best = handle;
              bestDistance = distance;
            }
          }
        });
        return best;
      }

      const Entry* get(uint64_t handle) const {
        const auto found = m_entries.find(handle);
        return found != m_entries.end() ? &found->second : nullptr;
      }

      bool erase(uint64_t handle) {
        const auto found = m_entries.find(handle);
        if (found == m_entries.end()) {
          return false;
        }
        const auto cell = m_cells.find(cellKeyOf(found->second));
        std::vector<uint64_t>& handles = cell->second;
        handles.erase(std::find(handles.begin(), handles.end(), handle));
        if (handles.empty()) {
          m_cells.erase(cell);
        }
        m_entries.erase(found);
        return true;
      }

      size_t size() const {
        return m_entries.size();
      }

      // Every entry's handle.
      std::vector<uint64_t> handles() const {
        std::vector<uint64_t> all;
        all.reserve(m_entries.size());
        for (const auto& [handle, entry] : m_entries) {
          all.push_back(handle);
        }
        return all;
      }

    private:
      static uint64_t cellKeyOf(const Entry& entry) {
        return PlaceGrid::cellAt(entry.model, entry.objectToWorld[3].xyz());
      }

      std::unordered_map<uint64_t, Entry> m_entries;
      std::unordered_map<uint64_t, std::vector<uint64_t>> m_cells;
    };

    // Counts for how many frames in a row a mesh was drawn at one place.
    class StandingDraws {
    public:
      // Notes a draw of this frame. mesh is any key of the drawn mesh.
      void note(uint64_t mesh, const Matrix4& objectToWorld, float rounding) {
        const PlacedCopies::Found found = m_places.find(mesh, objectToWorld, rounding, m_frame, m_nextHandle);
        if (found.created) {
          ++m_nextHandle;
          ++m_meshes[mesh];
        }
        m_frames[found.handle] += found.first ? 1 : 0;
      }

      // Whether the mesh was drawn anywhere in this frame or the last one.
      bool holds(uint64_t mesh) const {
        return m_meshes.count(mesh) != 0;
      }

      // In how many frames in a row the mesh was drawn at this place.
      uint32_t frames(uint64_t mesh, const Matrix4& objectToWorld, float rounding) const {
        const auto found = m_frames.find(m_places.handleAt(mesh, objectToWorld, rounding));
        return found != m_frames.end() ? found->second : 0;
      }

      // Forgets the places no draw of this frame stood at.
      void endFrame() {
        if (!m_frames.empty()) {
          for (const uint64_t handle : m_places.handles()) {
            const PlacedCopies::Entry& entry = *m_places.get(handle);
            if (entry.frameLastSeen == m_frame) {
              continue;
            }
            const auto mesh = m_meshes.find(entry.model);
            if (--mesh->second == 0) {
              m_meshes.erase(mesh);
            }
            m_places.erase(handle);
            m_frames.erase(handle);
          }
        }
        ++m_frame;
      }

    private:
      PlacedCopies m_places;
      std::unordered_map<uint64_t, uint32_t> m_frames;
      // How many places each mesh stands at.
      std::unordered_map<uint64_t, uint32_t> m_meshes;
      uint64_t m_nextHandle = 1;
      uint32_t m_frame = 1;
    };

    // Keeps the parts of a copy together. A game draws the trunk and the leaves of a plant as meshes of their own, in
    // different draws at one place, and gives them other textures with the season. They are replaced together or not at all,
    // and so are all copies of a draw. The draws of a frame come one after the other, so a part is judged by the frame before
    // and by the parts that were drawn before it.
    // See documentation/WorldSpaceShaderCapture.md, "The parts of a copy".
    class CopyParts {
    public:
      enum class Answer : uint8_t {
        None,      // the mods have no replacement for the mesh
        Shown,     // they have one, but another copy of its draw has none
        Replaced,  // its draw can be replaced
      };

      // A part of a copy with a replacement was drawn in this frame or in the last one. Without one, no part needs to be noted.
      bool active() const {
        return m_current.replaced || m_previous.replaced;
      }

      // The next parts belong to another draw. A draw shows all of its copies or none.
      void beginDraw() {
        m_draw = Draw();
      }

      // Notes a mesh that the draw places here.
      void add(const CopyMesh& mesh, Answer answer, const Matrix4& objectToWorld, float rounding) {
        const uint32_t index = uint32_t(m_current.parts.size());
        const auto [cell, isNew] = m_current.cells.try_emplace(PlaceGrid::cellAt(0, objectToWorld[3].xyz()), kNone);
        m_current.parts.push_back({ mesh, objectToWorld, answer, cell->second, index, answer == Answer::None ? mesh : CopyMesh() });
        cell->second = index;
        m_current.replaced |= answer == Answer::Replaced;

        m_draw.together &= answer == Answer::Replaced;
        visit(m_previous, objectToWorld, rounding, [&](uint32_t other) {
          const Part& part = m_previous.parts[other];
          const CopyMesh& missing = m_previous.parts[rootOf(m_previous, other)].missing;
          m_draw.knownPlace = true;
          m_draw.together &= part.answer == Answer::Replaced && missing.alone == 0;
          m_draw.missing = missing.alone != 0 ? missing : m_draw.missing;
        });
        visit(m_current, objectToWorld, rounding, [&](uint32_t other) {
          const Part& part = m_current.parts[other];
          m_draw.together &= part.answer == Answer::Replaced;
          m_draw.missing = part.answer == Answer::None ? part.mesh : m_draw.missing;
          join(m_current, index, other);
        });
        if (m_draw.part != kNone) {
          join(m_current, index, m_draw.part);
        }
        m_draw.part = index;
        m_draw.waits |= waits(mesh);
      }

      // Whether the draw is replaced, as far as the other parts of its copies are known.
      // missing receives the mesh without a replacement that keeps it, if there is one.
      bool endDraw(CopyMesh& missing) const {
        missing = m_draw.missing;
        // A draw with a copy that stood there in the last frame does not wait, or its models would give way to the game's own
        // copies whenever another copy or detail level joins the draw.
        return m_draw.together && (m_draw.knownPlace || !m_draw.waits);
      }

      // Whether the game's own look of a part noted in this frame stands at the place.
      bool showsOwnPart(const Matrix4& objectToWorld, float rounding) const {
        bool shows = false;
        visit(m_current, objectToWorld, rounding, [&](uint32_t part) { shows |= m_current.parts[part].answer != Answer::Replaced; });
        return shows;
      }

      // The mods have other replacements than before.
      void forgetWaits() {
        m_waits.clear();
        m_waiting = 0;
      }

      void endFrame() {
        // A mesh that stands in one group with a part without a replacement and in another without such a part has to wait.
        for (const bool wait : { false, true }) {
          for (uint32_t i = 0; i < m_current.parts.size(); ++i) {
            if (m_current.parts[i].answer != Answer::None && (m_current.parts[rootOf(m_current, i)].missing.alone != 0) == wait) {
              bool& waits = m_waits[m_current.parts[i].mesh.hash];
              m_waiting += uint32_t(wait) - uint32_t(waits);
              waits = wait;
            }
          }
        }
        std::swap(m_previous, m_current);
        m_current.parts.clear();
        m_current.cells.clear();
        m_current.replaced = false;
        m_draw = Draw();
      }

    private:
      static constexpr uint32_t kNone = UINT32_MAX;

      struct Part {
        CopyMesh mesh;
        Matrix4 objectToWorld;
        Answer answer = Answer::None;
        // The part added before this one to the same cell, or kNone.
        uint32_t next = kNone;
        // Another part of its group, or itself for the group's root. A group is all that is replaced together: the parts at
        // one place, and the parts of one draw.
        uint32_t parent = 0;
        // At a root, a mesh of the group without a replacement, if there is one.
        CopyMesh missing;
      };

      struct Frame {
        std::vector<Part> parts;
        // The part last added to each cell.
        std::unordered_map<uint64_t, uint32_t> cells;
        bool replaced = false;
      };

      static uint32_t rootOf(Frame& frame, uint32_t part) {
        while (frame.parts[part].parent != part) {
          // Halves the way for the next search.
          frame.parts[part].parent = frame.parts[frame.parts[part].parent].parent;
          part = frame.parts[part].parent;
        }
        return part;
      }

      static void join(Frame& frame, uint32_t a, uint32_t b) {
        a = rootOf(frame, a);
        b = rootOf(frame, b);
        frame.parts[a].parent = b;
        if (frame.parts[b].missing.alone == 0) {
          frame.parts[b].missing = frame.parts[a].missing;
        }
      }

      // Whether the mesh waits a frame at a new place, where the parts that follow in this frame are not known. A mesh that
      // was not seen yet waits as long as nothing is known, or while another mesh waits.
      bool waits(const CopyMesh& mesh) const {
        const auto found = m_waits.find(mesh.hash);
        return found != m_waits.end() ? found->second : m_waits.empty() || m_waiting != 0;
      }

      // Calls visitPart with the index of every part at the place.
      template<typename VisitPart>
      static void visit(const Frame& frame, const Matrix4& objectToWorld, float rounding, VisitPart&& visitPart) {
        const Vector3 place = objectToWorld[3].xyz();
        rounding = (std::min)(rounding, PlaceGrid::kCellSize);
        PlaceGrid::cellsAround(0, place, rounding, [&](uint64_t key) {
          const auto cell = frame.cells.find(key);
          for (uint32_t i = cell != frame.cells.end() ? cell->second : kNone; i != kNone; i = frame.parts[i].next) {
            const Part& part = frame.parts[i];
            if (length(part.objectToWorld[3].xyz() - place) <= rounding && PlaceGrid::sameShape(part.objectToWorld, objectToWorld)) {
              visitPart(i);
            }
          }
        });
      }

      // What is known of the current draw.
      struct Draw {
        // The part added last, or kNone.
        uint32_t part = kNone;
        // All parts of its copies can be replaced.
        bool together = true;
        // A part of one of its copies was drawn there in the last frame.
        bool knownPlace = false;
        // One of its meshes waits at a new place.
        bool waits = false;
        // A mesh without a replacement among the other parts of its copies, if there is one.
        CopyMesh missing;
      };

      Frame m_current;
      Frame m_previous;
      Draw m_draw;
      // For every mesh with a replacement, by CopyMesh::hash: whether it was last seen in a group with a part that has none.
      std::unordered_map<uint64_t, bool> m_waits;
      // The number of such meshes.
      uint32_t m_waiting = 0;
    };

  } // namespace translator
} // namespace dxvk
