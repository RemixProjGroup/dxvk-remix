#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "../dxso/dxso_mesh_place.h"
#include "../dxvk/rtx_render/rtx_placed_meshes.h"
#include "../frontends/translator/placed_copies.h"
#include "../util/util_matrix.h"
#include "../util/util_vector.h"

namespace dxvk {

  // Where a captured draw's mesh stands in the world, for the models that replace it.
  // See documentation/WorldSpaceShaderCapture.md, "Models for ordinary objects".

  // The transform as a matrix, moved by eye.
  inline Matrix4 copyMatrix(const DxsoCopyTransform& transform, const Vector3& eye = Vector3(0.f)) {
    Matrix4 result;
    for (uint32_t axis = 0; axis < 3; ++axis) {
      result[axis] = Vector4(transform.axes[axis][0], transform.axes[axis][1], transform.axes[axis][2], 0.f);
    }
    result[3] = Vector4(eye + Vector3(transform.origin[0], transform.origin[1], transform.origin[2]), 1.f);
    return result;
  }

  // False for a matrix that leaves nothing of a mesh. A game hides a copy by scaling it to nothing.
  inline bool hasVolume(const Matrix4& objectToWorld) {
    constexpr float kNoVolume = 1e-12f;
    return std::abs(dot(cross(objectToWorld[0].xyz(), objectToWorld[1].xyz()), objectToWorld[2].xyz())) >= kNoVolume;
  }

  // The camera that corrects a place that waited for it, and a place a camera was divided out of, are measured, so their
  // results vary by more than the numbers they are made from.
  constexpr float kMeasuredRounding = 1e-2f;

  // One draw, as its places are worked out.
  struct MeshPlaceDraw {
    DxsoMeshConstants constants;
    // The stored positions have a w that need not be 1.
    bool storesW = false;
    // A camera was divided out of the matrix.
    bool measured = false;

    void setMatrix(uint32_t first, const Matrix4& matrix) {
      constants.matrix = int32_t(first);
      for (uint32_t column = 0; column < 4; ++column) {
        constants.value[column] = { matrix[column].x, matrix[column].y, matrix[column].z, matrix[column].w };
      }
    }
  };

  struct FoundMeshPlace {
    Matrix4 objectToWorld;
    // How far two results for a mesh that stands still can lie apart. 0: the game's own numbers, which do not vary.
    float rounding = 0.f;
  };

  // Finds where the draw puts its mesh, or one instance of it. instance holds the inputs in perInstance.
  // Returns false when the vertex shader does not put the whole mesh in one place.
  inline bool findMeshPlace(DxsoMeshPlacer& placer, const MeshPlaceDraw& draw, const DxsoVertexInputs& instance, uint32_t perInstance,
                            FoundMeshPlace& place) {
    DxsoCopyTransform transform;
    if (!placer.solve(draw.constants, instance, perInstance, draw.storesW, transform)) {
      return false;
    }
    place.objectToWorld = copyMatrix(transform);
    place.rounding = draw.measured ? kMeasuredRounding : 0.f;
    if (draw.measured || (draw.constants.eye.has_value() && !placer.leavesEyeOut())) {
      const std::array<float, 3> eye = draw.constants.eye.value_or(std::array<float, 3> {});
      place.rounding += translator::placeRounding(place.objectToWorld[3].xyz(), Vector3(eye[0], eye[1], eye[2]));
    }
    return true;
  }

  // The meshes a captured draw holds, for scene captures: the one mesh, or with inputs one per instance, each of
  // verticesPerInstance vertices. They stand for the draw's own mesh, so they have no hash yet.
  // measured receives whether the places are measured. Returns null when the place of one cannot be found.
  inline std::shared_ptr<PlacedMeshes> placedDrawMeshes(DxsoMeshPlacer& placer, const MeshPlaceDraw& draw,
                                                        const std::vector<DxsoVertexInputs>& inputs, uint32_t perInstance,
                                                        uint32_t verticesPerInstance, bool& measured) {
    auto placed = std::make_shared<PlacedMeshes>();
    placed->verticesPerMesh = inputs.empty() ? 0 : verticesPerInstance;
    measured = false;
    for (size_t i = 0; i < std::max(inputs.size(), size_t(1)); ++i) {
      FoundMeshPlace place;
      if (!findMeshPlace(placer, draw, inputs.empty() ? DxsoVertexInputs() : inputs[i], perInstance, place)) {
        return nullptr;
      }
      PlacedMeshes::Mesh& mesh = placed->meshes.emplace_back();
      mesh.objectToWorld = place.objectToWorld;
      mesh.shown = hasVolume(place.objectToWorld);
      measured = measured || place.rounding != 0.f;
    }
    return placed;
  }

  // Finds the place of every instance of a draw. inputs holds each instance's own inputs. Instances of no size are left out.
  // Returns false when the place of one cannot be found.
  inline bool findInstancePlaces(DxsoMeshPlacer& placer, const MeshPlaceDraw& draw, const std::vector<DxsoVertexInputs>& inputs,
                                 uint32_t perInstance, std::vector<FoundMeshPlace>& places) {
    places.clear();
    for (const DxsoVertexInputs& instance : inputs) {
      FoundMeshPlace place;
      if (!findMeshPlace(placer, draw, instance, perInstance, place)) {
        return false;
      }
      if (hasVolume(place.objectToWorld)) {
        places.push_back(place);
      }
    }
    return true;
  }

}
