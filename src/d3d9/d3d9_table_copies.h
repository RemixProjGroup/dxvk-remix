#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "d3d9_lamp_lights.h"
#include "d3d9_mesh_place.h"
#include "../dxso/dxso_table_copies.h"
#include "../dxvk/rtx_render/rtx_placed_meshes.h"
#include "../frontends/translator/frame_batch.h"
#include "../frontends/translator/placed_copies.h"
#include "../util/util_bounding_box.h"

namespace dxvk {

  // The copies of a mesh that one draw places from a table of constants, and the models that replace them.
  // See documentation/WorldSpaceShaderCapture.md, "Models for copies placed from a table".

  // A vertex element of a draw, from the draw's first vertex on.
  struct TableCopyElement {
    uint32_t usage = 0;
    uint32_t usageIndex = 0;
    uint32_t type = 0;
    uint32_t stride = 0;
    const uint8_t* pBase = nullptr;
  };

  // The copies in the vertices and triangles a draw starts at, which hold for every draw from there.
  struct TableCopyBatch {
    struct Copy {
      translator::MeshCopy mesh;
      // Owned by the placer.
      const DxsoCopyPlacement* pPlacement = nullptr;
      // The mesh in its own space.
      AxisAlignedBoundingBox bounds;
    };
    std::vector<Copy> copies;
    // The triangles read. A draw of more of them needs another reading.
    uint32_t triangles = 0;
    // The copy each vertex belongs to, as an index of copies, or UINT32_MAX. Null when no scene capture needs it.
    std::shared_ptr<const std::vector<uint32_t>> pCopyOfVertex;
    // Why the copies cannot be told apart or placed. Empty when they can.
    std::string problem;
  };

  // corners holds three vertices per triangle, counted from the draw's first vertex. The first ones are the draw's, as
  // many as drawn says, and the others follow them in the index buffer (translator::splitCopies).
  inline TableCopyBatch findTableCopies(const DxsoVertexProgram& program, DxsoCopyPlacer& placer, const std::vector<TableCopyElement>& elements,
                                        uint32_t vertexCount, const std::vector<uint32_t>& corners, uint32_t drawn) {
    TableCopyBatch batch;
    const size_t drawnCorners = size_t(drawn) * 3;
    if (drawn == 0 || drawnCorners > corners.size() || *std::max_element(corners.begin(), corners.begin() + drawnCorners) >= vertexCount) {
      batch.problem = "its triangles cannot be read";
      return batch;
    }
    // The element each input register reads, or null.
    std::array<const TableCopyElement*, DxsoVertexProgram::kInputs> read = {};
    for (const auto& [reg, semantic] : program.inputs) {
      for (const TableCopyElement& element : elements) {
        if (reg < read.size() && uint32_t(semantic.usage) == element.usage && semantic.usageIndex == element.usageIndex) {
          read[reg] = &element;
        }
      }
    }
    const auto readInputs = [&read](uint32_t vertex, uint32_t registers, DxsoVertexInputs& inputs) {
      for (uint32_t reg = 0; registers != 0; ++reg, registers >>= 1) {
        if ((registers & 1u) != 0 && read[reg] != nullptr) {
          decodeVertexElement(read[reg]->type, read[reg]->pBase + size_t(vertex) * read[reg]->stride, inputs[reg]);
        }
      }
    };
    constexpr uint32_t kAllInputs = (1u << DxsoVertexProgram::kInputs) - 1u;
    DxsoVertexInputs vertex;
    vertex.fill({ 0.f, 0.f, 0.f, 1.f });
    readInputs(corners[0], kAllInputs, vertex);
    if (placer.find(vertex) == nullptr) {
      batch.problem = "no single table places its vertices";
      return batch;
    }
    const uint32_t rowInputs = placer.rowInputs();
    std::vector<uint64_t> rows(vertexCount);
    for (uint32_t i = 0; i < vertexCount; ++i) {
      readInputs(i, rowInputs, vertex);
      rows[i] = placer.rowKey(vertex);
    }
    std::vector<translator::CopyElement> hashed;
    for (const TableCopyElement& element : elements) {
      bool choosesRow = false;
      for (uint32_t reg = 0; reg < read.size(); ++reg) {
        choosesRow |= read[reg] == &element && ((rowInputs >> reg) & 1u) != 0;
      }
      if (!choosesRow) {
        hashed.push_back({ element.pBase, element.stride, lampElementSize(element.type),
                           element.usage << 16 | element.usageIndex << 8 | element.type });
      }
    }
    std::vector<translator::MeshCopy> meshes;
    batch.triangles = drawn;
    if (!translator::splitCopies(corners, batch.triangles, rows, hashed, meshes)) {
      batch.problem = "a triangle joins two of its copies";
      return batch;
    }
    std::unordered_map<uint64_t, uint32_t> byRow;
    for (const translator::MeshCopy& mesh : meshes) {
      readInputs(mesh.vertex, kAllInputs, vertex);
      const DxsoCopyPlacement* pPlacement = placer.find(vertex);
      if (pPlacement == nullptr) {
        batch.copies.clear();
        batch.problem = "the place of one of its copies cannot be found";
        return batch;
      }
      byRow.emplace(rows[mesh.vertex], uint32_t(batch.copies.size()));
      batch.copies.push_back({ mesh, pPlacement, {} });
    }
    std::vector<uint32_t> copyOfVertex(vertexCount, UINT32_MAX);
    for (uint32_t i = 0; i < vertexCount; ++i) {
      // The vertices of a copy mostly follow each other.
      if (i != 0 && rows[i] == rows[i - 1]) {
        copyOfVertex[i] = copyOfVertex[i - 1];
      } else if (const auto found = byRow.find(rows[i]); found != byRow.end()) {
        copyOfVertex[i] = found->second;
      }
    }
    std::vector<bool> measured(vertexCount);
    for (size_t i = 0; i < size_t(batch.triangles) * 3; ++i) {
      const uint32_t corner = corners[i];
      if (measured[corner] || copyOfVertex[corner] == UINT32_MAX) {
        continue;
      }
      measured[corner] = true;
      TableCopyBatch::Copy& copy = batch.copies[copyOfVertex[corner]];
      readInputs(corner, 1u << copy.pPlacement->input, vertex);
      const std::array<float, 4>& own = vertex[copy.pPlacement->input];
      for (uint32_t axis = 0; axis < 3 && own[3] != 0.f; ++axis) {
        copy.bounds.minPos[axis] = std::min(copy.bounds.minPos[axis], own[axis] / own[3]);
        copy.bounds.maxPos[axis] = std::max(copy.bounds.maxPos[axis], own[axis] / own[3]);
      }
    }
    batch.pCopyOfVertex = std::make_shared<const std::vector<uint32_t>>(std::move(copyOfVertex));
    return batch;
  }

  // The meshes a draw of the batch's first triangles holds, as many as drawn says, for scene captures. constants and eye
  // are as in placeTableCopies. firstVertex is the captured geometry's first vertex, counted from the draw's.
  // Returns null when the place of a copy cannot be worked out.
  inline std::shared_ptr<PlacedMeshes> placedTableMeshes(const TableCopyBatch& batch, uint32_t drawn, DxsoCopyPlacer& placer,
                                                         const std::array<float, 4>* constants, const Vector3& eye, uint32_t firstVertex) {
    if (batch.copies.empty() || batch.pCopyOfVertex == nullptr) {
      return nullptr;
    }
    auto placed = std::make_shared<PlacedMeshes>();
    placed->pMeshOfVertex = batch.pCopyOfVertex;
    placed->firstVertex = firstVertex;
    for (const TableCopyBatch::Copy& copy : batch.copies) {
      PlacedMeshes::Mesh& mesh = placed->meshes.emplace_back();
      mesh.hash = copy.mesh.hash;
      mesh.whole = copy.mesh.lastTriangle < drawn;
      mesh.shown = copy.mesh.firstTriangle < drawn;
      if (!mesh.shown) {
        continue;
      }
      DxsoCopyTransform transform;
      if (!placer.solve(*copy.pPlacement, constants, transform)) {
        return nullptr;
      }
      mesh.objectToWorld = copyMatrix(transform, eye);
      mesh.shown = hasVolume(mesh.objectToWorld);
    }
    return placed;
  }

  // A model that stands where a draw places a copy.
  struct TableCopyModel {
    // The copy, as an index of TableCopyBatch::copies.
    uint32_t copy = 0;
    uint64_t model = 0;
    // The model shows the draw's material (translator::CopyModel::drawMaterial).
    bool drawMaterial = false;
    Matrix4 objectToWorld;
  };

  enum class TableCopyResult : uint8_t {
    None,      // no copy has a replacement
    Mixed,     // some copies have a replacement and others do not
    Parted,    // another mesh of a copy, drawn at the same place, has no replacement, or it is not known yet whether it has
    Unsolved,  // the place of a copy cannot be worked out
    Replaced,  // the models stand for the whole draw
  };

  // The models that stand for a draw of the batch's first triangles, as many as drawn says. texture is the hash of the
  // draw's colour texture, constants holds its 256 float registers, and eye is the place its positions are relative to.
  // modelOf returns the translator::CopyModel of a translator::CopyMesh. parts keeps the copies whole over the draws of a
  // frame.
  // missing receives a mesh without a replacement that makes a draw Mixed or Parted, if one is known.
  template<typename ModelOf>
  TableCopyResult placeTableCopies(const TableCopyBatch& batch, uint32_t drawn, uint64_t texture, DxsoCopyPlacer& placer,
                                   const std::array<float, 4>* constants, const Vector3& eye, ModelOf&& modelOf, translator::CopyParts& parts,
                                   std::vector<TableCopyModel>& models, translator::CopyMesh& missing) {
    using Kind = translator::CopyModel::Kind;
    using Answer = translator::CopyParts::Answer;
    models.clear();
    missing = translator::CopyMesh();
    std::vector<const translator::CopyModel*> answers;
    bool replaced = false;
    for (const TableCopyBatch::Copy& copy : batch.copies) {
      if (copy.mesh.firstTriangle >= drawn) {
        answers.push_back(nullptr);
        continue;
      }
      answers.push_back(&modelOf(translator::texturedMesh(copy.mesh.hash, texture)));
      replaced |= answers.back()->kind != Kind::None;
    }
    // A draw without a replacement matters to the other parts of its copies only.
    if (!replaced && !parts.active()) {
      return TableCopyResult::None;
    }
    bool mixed = false;
    for (size_t i = 0; i < batch.copies.size(); ++i) {
      if (batch.copies[i].mesh.firstTriangle >= drawn) {
        continue;
      }
      DxsoCopyTransform transform;
      if (!placer.solve(*batch.copies[i].pPlacement, constants, transform)) {
        return replaced ? TableCopyResult::Unsolved : TableCopyResult::None;
      }
      TableCopyModel model;
      model.copy = uint32_t(i);
      model.objectToWorld = copyMatrix(transform, eye);
      if (!hasVolume(model.objectToWorld)) {
        continue;
      }
      models.push_back(model);
      if (answers[i]->kind == Kind::None) {
        mixed = true;
        missing = translator::texturedMesh(batch.copies[i].mesh.hash, texture);
      }
    }
    parts.beginDraw();
    for (const TableCopyModel& model : models) {
      const Answer answer = answers[model.copy]->kind == Kind::None ? Answer::None : mixed ? Answer::Shown : Answer::Replaced;
      parts.add(translator::texturedMesh(batch.copies[model.copy].mesh.hash, texture), answer, model.objectToWorld,
                translator::placeRounding(model.objectToWorld[3].xyz(), eye));
    }
    if (!replaced) {
      return TableCopyResult::None;
    }
    if (mixed) {
      return TableCopyResult::Mixed;
    }
    if (!parts.endDraw(missing)) {
      return TableCopyResult::Parted;
    }
    models.erase(std::remove_if(models.begin(), models.end(),
                                [&answers](const TableCopyModel& model) { return answers[model.copy]->kind == Kind::Hidden; }), models.end());
    for (TableCopyModel& model : models) {
      model.model = answers[model.copy]->model;
      model.drawMaterial = answers[model.copy]->drawMaterial;
    }
    return TableCopyResult::Replaced;
  }

}
