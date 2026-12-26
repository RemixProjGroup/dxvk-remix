#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "../../util/util_matrix.h"
#include "../../util/util_vector.h"

namespace dxvk {

  // The meshes a captured draw holds, for scene captures that write each mesh in its own space
  // (rtx.capture.meshesInOwnSpace). The draw's vertices are in world space.
  // See documentation/WorldSpaceShaderCapture.md, "Scene captures for the toolkit".
  struct PlacedMeshes {
    struct Mesh {
      // The hash a mesh replacement is found under.
      uint64_t hash = 0;
      Matrix4 objectToWorld;
      // False when the draw ends within the mesh and lacks some of its triangles.
      bool whole = true;
      // False when the draw does not reach the mesh, or the game scales it to nothing.
      bool shown = true;
    };
    std::vector<Mesh> meshes;

    // Which mesh a vertex of the draw belongs to. A draw of several meshes has one of the two: every mesh has the same
    // number of vertices, or the list names each vertex's mesh, with the draw's first vertex at firstVertex.
    uint32_t verticesPerMesh = 0;
    std::shared_ptr<const std::vector<uint32_t>> pMeshOfVertex;
    uint32_t firstVertex = 0;

    // Returns the index of the vertex's mesh in meshes.
    uint32_t meshOf(uint32_t vertex) const {
      if (pMeshOfVertex != nullptr) {
        const size_t listed = size_t(firstVertex) + vertex;
        return listed < pMeshOfVertex->size() ? (*pMeshOfVertex)[listed] : UINT32_MAX;
      }
      return verticesPerMesh != 0 ? vertex / verticesPerMesh : 0;
    }

    // Keeps the triangles of one mesh, without those that have no area. indices holds three vertices per triangle.
    template<typename Indices>
    void keepTriangles(uint32_t mesh, Indices& indices) const {
      size_t kept = 0;
      for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const auto a = indices[i];
        const auto b = indices[i + 1];
        const auto c = indices[i + 2];
        if (a == b || b == c || a == c || meshOf(uint32_t(a)) != mesh) {
          continue;
        }
        indices[kept++] = a;
        indices[kept++] = b;
        indices[kept++] = c;
      }
      indices.resize(kept);
    }
  };

  // Takes the world-space vertices of a mesh back to the mesh's own space.
  class OwnSpace {
  public:
    explicit OwnSpace(const Matrix4& objectToWorld)
      : m_objectToWorld(objectToWorld)
      , m_worldToObject(inverseAffine(m_objectToWorld))
      , m_mirrored(isMirrorTransform(m_objectToWorld)) {
    }

    // The place turns the mesh inside out, so the front of a triangle has the other winding in the mesh's own space.
    bool isMirrored() const { return m_mirrored; }

    Vector3 position(const Vector3& world) const {
      const Vector4d own = m_worldToObject * Vector4d(world.x, world.y, world.z, 1.0);
      return Vector3(float(own.x), float(own.y), float(own.z));
    }

    // The normal that the inverse transpose of the place, which tools shade with, turns into the world's.
    Vector3 normal(const Vector3& world) const {
      const Vector3d drawn(world.x, world.y, world.z);
      const Vector3d own(dot(m_objectToWorld[0].xyz(), drawn), dot(m_objectToWorld[1].xyz(), drawn), dot(m_objectToWorld[2].xyz(), drawn));
      const double size = length(own);
      return size > 0.0 ? Vector3(float(own.x / size), float(own.y / size), float(own.z / size)) : world;
    }

  private:
    Matrix4d m_objectToWorld;
    Matrix4d m_worldToObject;
    bool m_mirrored;
  };

}
