#include "dxso_mesh_place.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "../util/xxHash/xxhash.h"

namespace dxvk {

  namespace {

    using Lane4 = std::array<float, 4>;
    using Registers = std::array<Lane4, 256>;

    // A point off every axis, to compare two ways to the same place.
    constexpr Lane4 kProbe = { 7.f, -11.f, 13.f, 1.f };

    bool runPosition(const DxsoVertexProgram& program, const Lane4* pRegisters, const DxsoVertexInputs& inputs, Lane4& position) {
      std::array<Lane4, DxsoVertexProgram::kOutputs> outputs;
      if (!runVertexProgram(program, pRegisters, inputs, outputs, true)) {
        return false;
      }
      position = outputs[program.positionSlot];
      return std::all_of(position.begin(), position.end(), [](float value) { return std::isfinite(value); });
    }

    bool isClose(const Lane4& a, const Lane4& b) {
      float largest = 16.f;
      float difference = 0.f;
      for (uint32_t c = 0; c < 4; ++c) {
        largest = std::max({ largest, std::abs(a[c]), std::abs(b[c]) });
        difference = std::max(difference, std::abs(a[c] - b[c]));
      }
      return difference <= 1e-5f * largest;
    }

    Lane4 placePoint(const DxsoCopyTransform& transform, const Lane4& point) {
      Lane4 result = { transform.origin[0], transform.origin[1], transform.origin[2], 1.f };
      for (uint32_t axis = 0; axis < 3; ++axis) {
        for (uint32_t c = 0; c < 3; ++c) {
          result[c] += transform.axes[axis][c] * point[axis];
        }
      }
      return result;
    }

    // outer * inner, for an outer matrix without a projection.
    DxsoCopyTransform combine(const std::array<Lane4, 4>& outer, const DxsoCopyTransform& inner) {
      DxsoCopyTransform result;
      for (uint32_t c = 0; c < 3; ++c) {
        result.origin[c] = outer[3][c];
        for (uint32_t k = 0; k < 3; ++k) {
          result.origin[c] += outer[k][c] * inner.origin[k];
          for (uint32_t axis = 0; axis < 3; ++axis) {
            result.axes[axis][c] += outer[k][c] * inner.axes[axis][k];
          }
        }
      }
      return result;
    }

    bool movesMesh(const std::array<Lane4, 4>& matrix) {
      float difference = 0.f;
      for (uint32_t column = 0; column < 4; ++column) {
        for (uint32_t row = 0; row < 3; ++row) {
          difference = std::max(difference, std::abs(matrix[column][row] - (column == row ? 1.f : 0.f)));
        }
      }
      return difference > 0.1f;
    }

  }

  DxsoMeshPlacer::DxsoMeshPlacer(const DxsoVertexProgram& program)
    : m_program(program) {
    if (!program.valid()) {
      return;
    }
    const uint32_t slot = program.positionSlot;
    const bool lookedUp = std::any_of(program.relativeReads.begin(), program.relativeReads.end(),
                                      [slot](const DxsoVertexProgram::RelativeRead& read) { return ((read.slots >> slot) & 1u) != 0; });
    for (const auto& [reg, semantic] : program.inputs) {
      if (reg >= DxsoVertexProgram::kInputs) {
        continue;
      }
      if (semantic.usage == DxsoUsage::Position && semantic.usageIndex == 0) {
        m_input = int32_t(reg);
      }
      if (lookedUp && semantic.usage == DxsoUsage::BlendIndices) {
        m_weights |= 1u << reg;
      }
    }
    for (uint32_t reg = 0; reg < std::tuple_size_v<Registers>; ++reg) {
      if (((program.namedReads[slot][reg / 16] >> ((reg % 16) * 4)) & 0xFu) != 0) {
        m_reads.push_back(reg);
      }
    }
    // A place looked up in a table by the vertex differs between the vertices.
    if (lookedUp && !standsAtRest()) {
      m_input = -1;
    }
  }

  DxsoVertexInputs DxsoMeshPlacer::restInputs() const {
    DxsoVertexInputs vertex;
    for (uint32_t input = 0; input < DxsoVertexProgram::kInputs; ++input) {
      vertex[input] = { 0.f, 0.f, 0.f, ((m_weights >> input) & 1u) != 0 ? 0.f : 1.f };
    }
    return vertex;
  }

  bool DxsoMeshPlacer::standsAtRest() {
    if (m_weights == 0 || !placesWhole(0)) {
      return false;
    }
    DxsoVertexInputs vertex = restInputs();
    vertex[m_input] = kProbe;
    DxsoMadeUpValues values;
    std::vector<uint32_t> reaching;
    constexpr uint32_t kRuns = 2;
    for (uint32_t run = 0; run < kRuns; ++run) {
      Registers registers;
      std::generate(registers.begin(), registers.end(), [&values]() { return values.nextLane(); });
      Lane4 position;
      Lane4 changed;
      if (!runPosition(m_program, registers.data(), vertex, position)) {
        return false;
      }
      // The rows of a table are read without being named.
      Registers others = registers;
      for (uint32_t reg = 0; reg < others.size(); ++reg) {
        if (!std::binary_search(m_reads.begin(), m_reads.end(), reg)) {
          others[reg] = values.nextLane();
        }
      }
      if (!runPosition(m_program, others.data(), vertex, changed) || !isClose(position, changed)) {
        return false;
      }
      for (const uint32_t reg : m_reads) {
        const Lane4 kept = std::exchange(registers[reg], values.nextLane());
        if (!runPosition(m_program, registers.data(), vertex, changed)) {
          return false;
        }
        registers[reg] = kept;
        if (!isClose(position, changed)) {
          reaching.push_back(reg);
        }
      }
    }
    std::sort(reaching.begin(), reaching.end());
    reaching.erase(std::unique(reaching.begin(), reaching.end()), reaching.end());
    m_reads = std::move(reaching);
    return true;
  }

  bool DxsoMeshPlacer::placesWhole(uint32_t perCopy) const {
    if (m_input < 0 || ((perCopy >> m_input) & 1u) != 0) {
      return false;
    }
    const uint64_t reads = m_program.inputReads[m_program.positionSlot];
    for (uint32_t input = 0; input < DxsoVertexProgram::kInputs; ++input) {
      const bool allowed = int32_t(input) == m_input || (((perCopy | m_weights) >> input) & 1u) != 0;
      if (((reads >> (input * 4)) & 0xFu) != 0 && !allowed) {
        return false;
      }
    }
    return ((reads >> (uint32_t(m_input) * 4)) & 0x7u) == 0x7u;
  }

  DxsoMeshPlacer::Local DxsoMeshPlacer::solveLocal(const Lane4* pRegisters, const DxsoVertexInputs& copy, bool storesW) const {
    Local local;
    DxsoCopyPlacement placement;
    placement.input = uint32_t(m_input);
    placement.inputs = copy;
    if (!dxsoSolveCopy(m_program, placement, pRegisters, local.transform)) {
      return local;
    }
    const bool readsW = ((m_program.inputReads[m_program.positionSlot] >> (uint32_t(m_input) * 4 + 3)) & 1u) != 0;
    if (!storesW || !readsW) {
      local.placed = true;
      return local;
    }
    // The same point stored with another w: the program divides by w, or the stored w moves the vertices apart.
    DxsoVertexInputs vertex = copy;
    Lane4 plain;
    Lane4 scaled;
    vertex[m_input] = kProbe;
    bool same = runPosition(m_program, pRegisters, vertex, plain);
    vertex[m_input] = { kProbe[0] * 4.f, kProbe[1] * 4.f, kProbe[2] * 4.f, 4.f };
    same = same && runPosition(m_program, pRegisters, vertex, scaled) && isClose(plain, scaled);
    local.placed = same;
    local.dividesByW = same;
    return local;
  }

  bool DxsoMeshPlacer::solve(const DxsoMeshConstants& constants, const DxsoVertexInputs& copy, uint32_t perCopy, bool storesW,
                             DxsoCopyTransform& place) {
    if (!placesWhole(perCopy)) {
      return false;
    }
    DxsoVertexInputs vertex = restInputs();
    uint64_t copyKey = storesW ? 1u : 0u;
    for (uint32_t input = 0; input < DxsoVertexProgram::kInputs; ++input) {
      if (((perCopy >> input) & 1u) != 0) {
        vertex[input] = copy[input];
        copyKey = XXH3_64bits_withSeed(&copy[input], sizeof(copy[input]), copyKey + input);
      }
    }
    // The first way leaves the last matrix and the camera position out. The values the game gives then reach the place
    // without rounding, and one result holds for every draw whose shader does nothing else.
    for (const bool split : { true, false }) {
      if (split && constants.matrix < 0) {
        continue;
      }
      const auto ownValue = [&](uint32_t reg, bool& isEye) {
        Lane4 value = constants.pRegisters[reg];
        const uint32_t row = reg - uint32_t(constants.matrix);
        isEye = false;
        if (split && row < 4) {
          value = {};
          value[row] = 1.f;
        } else if (split && constants.eye.has_value() && std::equal(constants.eye->begin(), constants.eye->end(), value.begin())) {
          isEye = true;
          value = { 0.f, 0.f, 0.f, value[3] };
        }
        return value;
      };
      bool relative = false;
      uint64_t key = copyKey * 2u + (split ? 1u : 0u);
      for (const uint32_t reg : m_reads) {
        bool isEye;
        const Lane4 value = ownValue(reg, isEye);
        relative |= isEye;
        key = XXH3_64bits_withSeed(&value, sizeof(value), key + reg + (isEye ? 256u : 0u));
      }
      auto known = m_local.find(key);
      if (known == m_local.end()) {
        Registers own;
        std::copy(constants.pRegisters, constants.pRegisters + own.size(), own.begin());
        for (const uint32_t reg : m_reads) {
          bool isEye;
          own[reg] = ownValue(reg, isEye);
        }
        constexpr size_t kMaxLocals = 1u << 14;
        if (m_local.size() >= kMaxLocals) {
          m_local.clear();
        }
        ++m_runs;
        known = m_local.emplace(key, solveLocal(own.data(), vertex, storesW)).first;
      }
      Local& local = known->second;
      if (!local.placed) {
        continue;
      }
      m_dividesByW = local.dividesByW;
      m_leavesEyeOut = relative;
      // The camera position the matrix adds is the one the program takes away.
      place = split && !relative ? combine(constants.value, local.transform) : local.transform;
      if (!split || local.compared) {
        return true;
      }
      // What the program adds after the matrix would be turned by it here, so one point is compared.
      Lane4 position;
      vertex[m_input] = kProbe;
      const bool same = runPosition(m_program, constants.pRegisters, vertex, position) && isClose(position, placePoint(place, kProbe));
      vertex[m_input] = { 0.f, 0.f, 0.f, 1.f };
      if (same) {
        local.compared = movesMesh(constants.value);
        return true;
      }
    }
    return false;
  }

}
