#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "dxso_output_constants.h"

namespace dxvk {

  // Vertex shaders that draw several copies of a mesh in one draw: a number in each vertex picks the rows of a constant
  // table that hold its copy's place. See documentation/WorldSpaceShaderCapture.md, "Models for copies placed from a table".

  using DxsoVertexInputs = std::array<std::array<float, 4>, DxsoVertexProgram::kInputs>;
  using DxsoConstantValue = std::pair<uint32_t, std::array<float, 4>>;

  // A fixed sequence of values, so no two terms cancel by chance and no product vanishes.
  struct DxsoMadeUpValues {
    uint32_t state = 7u;

    float next() {
      state = state * 1664525u + 1013904223u;
      return 0.5f + float(state >> 9) / float(1u << 23);
    }

    std::array<float, 4> nextLane() {
      return { next(), next(), next(), next() };
    }
  };

  // One table the position is looked up in.
  struct DxsoCopyTable {
    // The input components that choose its row, one bit per component: input register * 4 + component. Two reads that
    // share a component are one table.
    uint64_t components = 0;
    // Its reads, as indices of DxsoVertexProgram::relativeReads.
    std::vector<uint32_t> reads;
  };

  // The tables the program's position is looked up in.
  // Empty for a program that cannot run, whose row can come from a constant, or whose position follows bones.
  std::vector<DxsoCopyTable> dxsoCopyTables(const DxsoVertexProgram& program);

  // How the program places one copy.
  struct DxsoCopyPlacement {
    // The table that holds the copy's place, as an index of dxsoCopyTables.
    uint32_t table = 0;
    // The input that holds the vertices in the copy's own space.
    uint32_t input = 0;
    // The other inputs: 0, 0, 0, 1, and the vertex's own components that choose the row. Their w is 0 where that takes
    // constants such as the wind's out of the placement.
    DxsoVertexInputs inputs = {};
    // Constants with a value of their own instead of the draw's: the clip matrix, and the rows of the other tables, such
    // as the wind's, at rest.
    std::vector<DxsoConstantValue> rest;
    // The registers whose x, y and z are added to the place, and the registers the rest of the placement depends on. In
    // ascending order.
    std::vector<uint32_t> offsets;
    std::vector<uint32_t> others;
  };

  // Finds the one table of tables that places the copy vertex belongs to, and the input it places. The program runs with
  // made-up constants, so the answer holds for every draw. clip holds the clip matrix registers with the values to use.
  // Returns false when no table, or more than one, places the copy.
  bool dxsoFindCopyPlacement(const DxsoVertexProgram& program, const std::vector<DxsoCopyTable>& tables, const DxsoVertexInputs& vertex,
                             const std::vector<DxsoConstantValue>& clip, DxsoCopyPlacement& placement);

  // A copy's placement in one draw: where its own axes and its origin go.
  struct DxsoCopyTransform {
    std::array<std::array<float, 3>, 3> axes = {};
    std::array<float, 3> origin = {};
  };

  // Runs the program with one draw's 256 float constants.
  // Returns false when the result is not finite or does not keep straight lines straight.
  bool dxsoSolveCopy(const DxsoVertexProgram& program, const DxsoCopyPlacement& placement, const std::array<float, 4>* constants,
                     DxsoCopyTransform& transform);

  // The copies one program places, with what was found kept: how each row is placed, and the turns and scales that were
  // worked out. A copy whose turn and scale are known costs one look-up.
  class DxsoCopyPlacer {
  public:
    // clip holds the clip matrix registers with the values to use. The program has to outlive the placer.
    DxsoCopyPlacer(const DxsoVertexProgram& program, std::vector<DxsoConstantValue> clip);

    // False for a program that looks no place up in a table.
    bool hasTables() const { return !m_tables.empty(); }

    // How the copy vertex belongs to is placed. The first call also settles which table places copies.
    // Returns null when it cannot be told.
    const DxsoCopyPlacement* find(const DxsoVertexInputs& vertex);

    // The row vertex chooses in the table that places copies, as a key that the vertices of one copy share. After find.
    uint64_t rowKey(const DxsoVertexInputs& vertex) const;
    // The inputs that choose rows of any table, one bit per input register. After find.
    uint32_t rowInputs() const;

    // The copy's transform in one draw. constants holds 256 registers.
    bool solve(const DxsoCopyPlacement& placement, const std::array<float, 4>* constants, DxsoCopyTransform& transform);

    // How often solve ran the program.
    uint64_t runs() const { return m_runs; }

  private:
    const DxsoVertexProgram& m_program;
    std::vector<DxsoConstantValue> m_clip;
    std::vector<DxsoCopyTable> m_tables;
    // The table that places copies, or -1 before find settled it.
    int32_t m_table = -1;
    // The inputs and components that choose the row in it, once it is settled.
    std::vector<std::pair<uint32_t, uint32_t>> m_rowComponents;
    // By rowKey. Null: the row is not placed.
    std::unordered_map<uint64_t, std::unique_ptr<DxsoCopyPlacement>> m_placements;
    // By the values of DxsoCopyPlacement::others, with the origin before the offsets are added.
    std::unordered_map<uint64_t, DxsoCopyTransform> m_transforms;
    uint64_t m_runs = 0;
  };

}
