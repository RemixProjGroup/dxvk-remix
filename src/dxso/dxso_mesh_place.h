#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "dxso_table_copies.h"

namespace dxvk {

  // The place a vertex shader gives the mesh it draws. See documentation/WorldSpaceShaderCapture.md, "Models for ordinary
  // objects".

  // One draw's constants for DxsoMeshPlacer.
  struct DxsoMeshConstants {
    // The 256 float registers, with those the capture replaces already replaced.
    const std::array<float, 4>* pRegisters = nullptr;
    // The first of the four registers of the matrix that takes positions to the output last, or -1.
    int32_t matrix = -1;
    // That matrix. Its columns are the axes and the origin.
    std::array<std::array<float, 4>, 4> value = {};
    // What the matrix adds, when it does nothing else. This is the camera position for a program that makes positions
    // relative to the camera, and the place of an object that is moved but not turned.
    std::optional<std::array<float, 3>> eye;
  };

  // Finds where a program puts the mesh of a draw, as one transform of the mesh's own space.
  // The mesh's own space holds its positions as they are stored, divided by w when the program divides by it.
  class DxsoMeshPlacer {
  public:
    // The program has to outlive the placer.
    explicit DxsoMeshPlacer(const DxsoVertexProgram& program);

    // Whether every vertex can have the same place: the position is made from the vertex position, from constants, and
    // from the inputs in perCopy alone, which hold one value for all vertices of a copy. perCopy has one bit per input
    // register. A mesh with bones, blend shapes or a table of places is not placed as a whole.
    // A plant whose vertices hold the row and the weight of a wind table is placed as it stands without the wind.
    bool placesWhole(uint32_t perCopy) const;

    // The register of the vertex position, or -1.
    int32_t positionInput() const { return m_input; }

    // The place in one draw. copy holds the values of the inputs in perCopy, and storesW says that the stored positions
    // have a w that need not be 1.
    // Returns false when the program does not place the mesh with one transform in this draw.
    bool solve(const DxsoMeshConstants& constants, const DxsoVertexInputs& copy, uint32_t perCopy, bool storesW, DxsoCopyTransform& place);

    // Whether the program divided the stored position by its w in the last call of solve that returned true.
    bool dividesByW() const { return m_dividesByW; }

    // Whether the last such call left the camera position out, so its result does not vary with the camera.
    bool leavesEyeOut() const { return m_leavesEyeOut; }

    // How often solve ran the program for a new place.
    uint64_t runs() const { return m_runs; }

  private:
    // What the program does before the last matrix. It holds for every draw with the same values for all it reads there.
    struct Local {
      bool placed = false;
      bool dividesByW = false;
      // The place it gives was compared with the program's own position for a matrix that moves the mesh.
      bool compared = false;
      DxsoCopyTransform transform;
    };

    Local solveLocal(const std::array<float, 4>* pRegisters, const DxsoVertexInputs& copy, bool storesW) const;
    // The inputs of a vertex at the origin of the mesh's space, without any weight in m_weights.
    DxsoVertexInputs restInputs() const;
    // Whether no row of a table reaches the position while the inputs in m_weights are 0. The wind of a plant does not,
    // and the bones of a character do. Leaves the registers that do not reach it either out of m_reads.
    bool standsAtRest();

    const DxsoVertexProgram& m_program;
    int32_t m_input = -1;
    // The inputs that hold the rows and the weights of a table the position is looked up in, one bit per register.
    uint32_t m_weights = 0;
    // The float constant registers the position reads, in ascending order.
    std::vector<uint32_t> m_reads;
    std::unordered_map<uint64_t, Local> m_local;
    bool m_dividesByW = false;
    bool m_leavesEyeOut = false;
    uint64_t m_runs = 0;
  };

}
