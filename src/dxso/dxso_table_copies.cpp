#include "dxso_table_copies.h"

#include <algorithm>
#include <cmath>

#include "../util/xxHash/xxhash.h"

namespace dxvk {

  namespace {

    using Lane4 = std::array<float, 4>;

    constexpr uint32_t kRegisters = 256;

    uint32_t registerKey(const DxsoRegisterId& id) {
      return (uint32_t(id.type) << 16) | id.num;
    }

    // The input components each register component is worked out from.
    using Origins = std::unordered_map<uint32_t, std::array<uint64_t, 4>>;

    std::array<uint64_t, 4> originOf(const Origins& origins, const DxsoRegister& reg) {
      if (reg.id.type == DxsoRegisterType::Input) {
        std::array<uint64_t, 4> own = {};
        for (uint32_t c = 0; c < 4 && reg.id.num < DxsoVertexProgram::kInputs; ++c) {
          own[c] = uint64_t(1) << (reg.id.num * 4 + c);
        }
        return own;
      }
      const auto found = origins.find(registerKey(reg.id));
      return found != origins.end() ? found->second : std::array<uint64_t, 4>();
    }

    bool runPosition(const DxsoVertexProgram& program, const Lane4* constants, const DxsoVertexInputs& inputs, Lane4& position) {
      std::array<Lane4, DxsoVertexProgram::kOutputs> outputs;
      if (!runVertexProgram(program, constants, inputs, outputs, true)) {
        return false;
      }
      position = outputs[program.positionSlot];
      return std::isfinite(position[0]) && std::isfinite(position[1]) && std::isfinite(position[2]) && std::isfinite(position[3]);
    }

    // The own-space points the program is run with: the origin, and one on each axis. The step is a few times the size
    // of a scene's objects, so rounding in the place hardly turns the axes.
    constexpr float kStep = 16.f;
    using Points = std::array<Lane4, 4>;

    bool runPoints(const DxsoVertexProgram& program, const Lane4* constants, DxsoVertexInputs& inputs, uint32_t input, Points& points) {
      for (uint32_t i = 0; i < points.size(); ++i) {
        inputs[input] = { i == 1 ? kStep : 0.f, i == 2 ? kStep : 0.f, i == 3 ? kStep : 0.f, 1.f };
        if (!runPosition(program, constants, inputs, points[i])) {
          return false;
        }
      }
      return true;
    }

    float magnitude(const Points& points) {
      float largest = 1.f;
      for (const Lane4& point : points) {
        for (const float value : point) {
          largest = std::max(largest, std::abs(value));
        }
      }
      return largest;
    }

    // Whether the points keep the three axes apart, so the input spans a space and not a card or a line.
    bool spansSpace(const Points& points) {
      std::array<std::array<float, 3>, 3> axes;
      float lengths = 1.f;
      for (uint32_t axis = 0; axis < 3; ++axis) {
        for (uint32_t c = 0; c < 3; ++c) {
          axes[axis][c] = points[axis + 1][c] - points[0][c];
        }
        lengths *= std::sqrt(axes[axis][0] * axes[axis][0] + axes[axis][1] * axes[axis][1] + axes[axis][2] * axes[axis][2]);
      }
      const auto& [x, y, z] = axes;
      const float volume = x[0] * (y[1] * z[2] - y[2] * z[1]) - x[1] * (y[0] * z[2] - y[2] * z[0]) + x[2] * (y[0] * z[1] - y[1] * z[0]);
      return lengths > 1e-6f && std::abs(volume) > 1e-3f * lengths;
    }

    bool holds(const DxsoConstantMask& mask, uint32_t reg) {
      return ((mask[reg / 64] >> (reg % 64)) & 1u) != 0;
    }

    // The registers the given reads take for one vertex. scratch is the program, whose reads are replaced.
    bool readRows(DxsoVertexProgram& scratch, const DxsoVertexProgram& program, const std::vector<uint32_t>& reads,
                  const DxsoVertexInputs& inputs, DxsoConstantMask& rows) {
      scratch.relativeReads.clear();
      for (const uint32_t read : reads) {
        scratch.relativeReads.push_back(program.relativeReads[read]);
      }
      DxsoOutputReach reached = {};
      if (!vertexProgramReach(scratch, inputs, reached)) {
        return false;
      }
      rows = reached[program.positionSlot];
      return true;
    }

    // The rows of a table that does not place the copy, at rest: three or four in a row are a turn, which becomes the
    // identity, and any other row becomes 0, so nothing is added.
    void restRows(const DxsoConstantMask& rows, const DxsoConstantMask& placing, std::vector<DxsoConstantValue>& rest) {
      for (uint32_t reg = 0; reg < kRegisters;) {
        uint32_t count = 0;
        while (reg + count < kRegisters && holds(rows, reg + count)) {
          ++count;
        }
        for (uint32_t row = 0; row < count; ++row) {
          Lane4 value = {};
          if (count == 3 || count == 4) {
            value[row] = 1.f;
          }
          const bool set = std::any_of(rest.begin(), rest.end(), [&](const DxsoConstantValue& given) { return given.first == reg + row; });
          if (!set && !holds(placing, reg + row)) {
            rest.emplace_back(reg + row, value);
          }
        }
        reg += count + 1;
      }
    }

    using Sequence = DxsoMadeUpValues;
    using Constants = std::array<Lane4, kRegisters>;

    Constants madeUpConstants(Sequence& sequence, const std::vector<DxsoConstantValue>& rest) {
      Constants constants;
      for (Lane4& value : constants) {
        value = sequence.nextLane();
      }
      for (const auto& [reg, value] : rest) {
        constants[reg] = value;
      }
      return constants;
    }

    enum class Use : uint8_t {
      None,
      // Added to the place.
      Offset,
      Other,
    };

    // What changing one register does to the points, over every run of made-up constants.
    bool findUse(const DxsoVertexProgram& program, const DxsoCopyPlacement& placement, const std::vector<uint32_t>& registers,
                 std::vector<Use>& use) {
      use.assign(registers.size(), Use::None);
      Sequence sequence;
      DxsoVertexInputs inputs = placement.inputs;
      constexpr uint32_t kRuns = 2;
      for (uint32_t run = 0; run < kRuns; ++run) {
        Constants constants = madeUpConstants(sequence, placement.rest);
        Points base;
        if (!runPoints(program, constants.data(), inputs, placement.input, base)) {
          return false;
        }
        for (size_t r = 0; r < registers.size(); ++r) {
          Lane4& value = constants[registers[r]];
          const Lane4 kept = value;
          const Lane4 change = { sequence.next(), -sequence.next(), sequence.next(), -sequence.next() };
          for (uint32_t c = 0; c < 4; ++c) {
            value[c] += change[c];
          }
          Points changed;
          if (!runPoints(program, constants.data(), inputs, placement.input, changed)) {
            return false;
          }
          value = kept;
          const float tolerance = 1e-4f * std::max(magnitude(base), magnitude(changed));
          bool same = true;
          bool added = true;
          for (uint32_t i = 0; i < base.size(); ++i) {
            for (uint32_t c = 0; c < 4; ++c) {
              const float difference = changed[i][c] - base[i][c];
              same = same && std::abs(difference) <= tolerance;
              added = added && std::abs(difference - (c < 3 ? change[c] : 0.f)) <= tolerance;
            }
          }
          use[r] = std::max(use[r], same ? Use::None : added ? Use::Offset : Use::Other);
        }
      }
      return true;
    }

    // Fills in the registers a placement depends on.
    bool findPlacingRegisters(const DxsoVertexProgram& program, DxsoCopyPlacement& placement) {
      placement.offsets.clear();
      placement.others.clear();
      DxsoOutputReach reached = {};
      if (!vertexProgramReach(program, placement.inputs, reached)) {
        return false;
      }
      std::vector<uint32_t> registers;
      for (uint32_t reg = 0; reg < kRegisters; ++reg) {
        const bool named = ((program.namedReads[program.positionSlot][reg / 16] >> ((reg % 16) * 4)) & 0xFu) != 0;
        const bool atRest = std::any_of(placement.rest.begin(), placement.rest.end(), [reg](const DxsoConstantValue& value) { return value.first == reg; });
        if (!atRest && (named || holds(reached[program.positionSlot], reg))) {
          registers.push_back(reg);
        }
      }
      std::vector<Use> use;
      if (!findUse(program, placement, registers, use)) {
        return false;
      }
      for (size_t r = 0; r < registers.size(); ++r) {
        if (use[r] == Use::Offset) {
          placement.offsets.push_back(registers[r]);
        } else if (use[r] == Use::Other) {
          placement.others.push_back(registers[r]);
        }
      }
      return true;
    }

  }

  std::vector<DxsoCopyTable> dxsoCopyTables(const DxsoVertexProgram& program) {
    std::vector<DxsoCopyTable> tables;
    if (!program.valid() || program.addressFromConstants || program.relativeReads.empty()) {
      return tables;
    }
    uint64_t bones = 0;
    for (const auto& [reg, semantic] : program.inputs) {
      if (semantic.usage == DxsoUsage::BlendIndices && reg < DxsoVertexProgram::kInputs) {
        bones |= uint64_t(0xF) << (reg * 4);
      }
    }
    Origins origins;
    size_t next = 0;
    for (uint32_t index = 0; index < program.code.size(); ++index) {
      const DxsoInstructionContext& ctx = program.code[index];
      const DxsoOpcode op = ctx.instruction.opcode;
      for (; next < program.relativeReads.size() && program.relativeReads[next].instruction == index; ++next) {
        const DxsoVertexProgram::RelativeRead& read = program.relativeReads[next];
        if (((read.slots >> program.positionSlot) & 1u) == 0) {
          continue;
        }
        const DxsoBaseRegister& relative = ctx.src[read.source].relative;
        const auto address = origins.find(registerKey(relative.id));
        const uint64_t components = address != origins.end() ? address->second[relative.swizzle[0]] : 0;
        if (components == 0) {
          continue;
        }
        DxsoCopyTable joined;
        joined.components = components;
        size_t place = tables.size();
        for (size_t t = tables.size(); t-- > 0;) {
          if ((tables[t].components & components) != 0) {
            joined.components |= tables[t].components;
            joined.reads.insert(joined.reads.begin(), tables[t].reads.begin(), tables[t].reads.end());
            tables.erase(tables.begin() + ptrdiff_t(t));
            place = t;
          }
        }
        joined.reads.push_back(uint32_t(next));
        tables.insert(tables.begin() + ptrdiff_t(std::min(place, tables.size())), std::move(joined));
      }

      const bool byComponent = op == DxsoOpcode::Mov || op == DxsoOpcode::Mova || op == DxsoOpcode::Add || op == DxsoOpcode::Sub ||
                               op == DxsoOpcode::Mul || op == DxsoOpcode::Mad || op == DxsoOpcode::Min || op == DxsoOpcode::Max ||
                               op == DxsoOpcode::Slt || op == DxsoOpcode::Sge || op == DxsoOpcode::Lrp || op == DxsoOpcode::Frc ||
                               op == DxsoOpcode::Abs || op == DxsoOpcode::Sgn;
      std::array<uint64_t, 4> result = {};
      for (uint32_t s = 0; s < ctx.srcCount && s < ctx.src.size(); ++s) {
        const DxsoRegister& source = ctx.src[s];
        std::array<uint64_t, 4> read = {};
        if (source.id.type != DxsoRegisterType::Const) {
          read = originOf(origins, source);
        }
        if (source.hasRelative) {
          // A value read from a table depends on what chose its row.
          const auto address = origins.find(registerKey(source.relative.id));
          for (uint64_t& component : read) {
            component |= address != origins.end() ? address->second[source.relative.swizzle[0]] : 0;
          }
        }
        for (uint32_t c = 0; c < 4; ++c) {
          for (uint32_t from = 0; from < 4; ++from) {
            if (!byComponent || from == c) {
              result[c] |= read[source.swizzle[from]];
            }
          }
        }
      }
      std::array<uint64_t, 4>& target = origins[registerKey(ctx.dst.id)];
      for (uint32_t c = 0; c < 4; ++c) {
        if (ctx.dst.mask[c]) {
          target[c] = result[c];
        }
      }
    }
    const bool followsBones = std::any_of(tables.begin(), tables.end(), [bones](const DxsoCopyTable& table) {
      return (table.components & bones) != 0;
    });
    return followsBones ? std::vector<DxsoCopyTable>() : tables;
  }

  bool dxsoFindCopyPlacement(const DxsoVertexProgram& program, const std::vector<DxsoCopyTable>& tables, const DxsoVertexInputs& vertex,
                             const std::vector<DxsoConstantValue>& clip, DxsoCopyPlacement& placement) {
    // The position is the usual input. A mesh of loose pieces can hold their places in another.
    std::vector<uint32_t> order;
    for (const auto& [reg, semantic] : program.inputs) {
      if (reg < DxsoVertexProgram::kInputs) {
        order.insert(semantic.usage == DxsoUsage::Position && semantic.usageIndex == 0 ? order.begin() : order.end(), reg);
      }
    }
    DxsoVertexProgram scratch = program;
    std::vector<DxsoCopyPlacement> added;
    std::vector<DxsoCopyPlacement> turned;
    for (uint32_t t = 0; t < tables.size(); ++t) {
      DxsoCopyPlacement found;
      found.table = t;
      found.inputs.fill({ 0.f, 0.f, 0.f, 1.f });
      for (uint32_t bit = 0; bit < DxsoVertexProgram::kInputs * 4; ++bit) {
        if ((tables[t].components >> bit) & 1u) {
          found.inputs[bit / 4][bit % 4] = vertex[bit / 4][bit % 4];
        }
      }
      DxsoConstantMask own;
      if (!readRows(scratch, program, tables[t].reads, found.inputs, own)) {
        return false;
      }
      found.rest = clip;
      for (uint32_t other = 0; other < tables.size(); ++other) {
        DxsoConstantMask rows;
        if (other == t) {
          continue;
        }
        if (!readRows(scratch, program, tables[other].reads, found.inputs, rows)) {
          return false;
        }
        restRows(rows, own, found.rest);
      }
      std::vector<uint32_t> ownRegisters;
      for (uint32_t reg = 0; reg < kRegisters; ++reg) {
        if (holds(own, reg)) {
          ownRegisters.push_back(reg);
        }
      }

      for (const uint32_t input : order) {
        if ((tables[t].components >> (input * 4)) & 0xFu) {
          continue;
        }
        found.input = input;
        Sequence sequence;
        const Constants constants = madeUpConstants(sequence, found.rest);
        DxsoVertexInputs inputs = found.inputs;
        Points points;
        std::vector<Use> use;
        if (!runPoints(program, constants.data(), inputs, input, points) || !spansSpace(points) ||
            !findUse(program, found, ownRegisters, use)) {
          continue;
        }
        if (std::find(use.begin(), use.end(), Use::Offset) != use.end()) {
          added.push_back(found);
          break;
        }
        if (std::find(use.begin(), use.end(), Use::Other) != use.end()) {
          turned.push_back(found);
          break;
        }
      }
    }
    // A table that holds places adds them. One of whole matrices is taken only where no table adds a place.
    const std::vector<DxsoCopyPlacement>& chosen = added.empty() ? turned : added;
    if (chosen.size() != 1) {
      return false;
    }
    placement = chosen.front();
    if (!findPlacingRegisters(program, placement)) {
      return false;
    }

    // A game can store how far the wind bends each vertex in a w. With 0 there, as at a plant's root, the copy stands
    // still, and its place no longer depends on constants that change in every frame.
    DxsoCopyPlacement still = placement;
    for (const auto& [reg, semantic] : program.inputs) {
      if (reg < DxsoVertexProgram::kInputs && reg != still.input && ((tables[still.table].components >> (reg * 4 + 3)) & 1u) == 0) {
        still.inputs[reg][3] = 0.f;
      }
    }
    Sequence sequence;
    const Constants constants = madeUpConstants(sequence, still.rest);
    DxsoVertexInputs inputs = still.inputs;
    Points points;
    const auto within = [](const std::vector<uint32_t>& registers, const std::vector<uint32_t>& all) {
      return std::includes(all.begin(), all.end(), registers.begin(), registers.end());
    };
    if (runPoints(program, constants.data(), inputs, still.input, points) && spansSpace(points) && findPlacingRegisters(program, still) &&
        still.offsets.empty() == placement.offsets.empty() && within(still.offsets, placement.offsets) &&
        within(still.others, placement.others) &&
        still.offsets.size() + still.others.size() < placement.offsets.size() + placement.others.size()) {
      placement = std::move(still);
    }
    return true;
  }

  bool dxsoSolveCopy(const DxsoVertexProgram& program, const DxsoCopyPlacement& placement, const std::array<float, 4>* constants,
                     DxsoCopyTransform& transform) {
    Constants own;
    std::copy(constants, constants + kRegisters, own.begin());
    for (const auto& [reg, value] : placement.rest) {
      own[reg] = value;
    }
    DxsoVertexInputs vertex = placement.inputs;
    Points points;
    if (!runPoints(program, own.data(), vertex, placement.input, points)) {
      return false;
    }
    // One more point, which a transform takes to the sum of the others.
    constexpr Lane4 kCheck = { -0.5f * kStep, 1.5f * kStep, 0.75f * kStep, 1.f };
    vertex[placement.input] = kCheck;
    Lane4 check;
    if (!runPosition(program, own.data(), vertex, check)) {
      return false;
    }
    // The clip matrix is replaced by the identity, so a w other than 1 is a projection.
    for (const Lane4& point : points) {
      if (std::abs(point[3] - 1.f) > 1e-3f) {
        return false;
      }
    }
    const float tolerance = 1e-4f * std::max(magnitude(points), kStep);
    for (uint32_t c = 0; c < 3; ++c) {
      float expected = points[0][c];
      for (uint32_t axis = 0; axis < 3; ++axis) {
        transform.axes[axis][c] = (points[axis + 1][c] - points[0][c]) / kStep;
        expected += transform.axes[axis][c] * kCheck[axis];
      }
      transform.origin[c] = points[0][c];
      if (std::abs(expected - check[c]) > tolerance) {
        return false;
      }
    }
    return true;
  }

  DxsoCopyPlacer::DxsoCopyPlacer(const DxsoVertexProgram& program, std::vector<DxsoConstantValue> clip)
    : m_program(program)
    , m_clip(std::move(clip))
    , m_tables(dxsoCopyTables(program)) {
  }

  uint64_t DxsoCopyPlacer::rowKey(const DxsoVertexInputs& vertex) const {
    uint64_t key = 1;
    for (const auto& [input, c] : m_rowComponents) {
      key = XXH3_64bits_withSeed(&vertex[input][c], sizeof(float), key);
    }
    return key;
  }

  uint32_t DxsoCopyPlacer::rowInputs() const {
    uint32_t inputs = 0;
    for (const DxsoCopyTable& table : m_tables) {
      for (uint32_t input = 0; input < DxsoVertexProgram::kInputs; ++input) {
        inputs |= ((table.components >> (input * 4)) & 0xFu) != 0 ? 1u << input : 0u;
      }
    }
    return inputs;
  }

  const DxsoCopyPlacement* DxsoCopyPlacer::find(const DxsoVertexInputs& vertex) {
    if (m_tables.empty()) {
      return nullptr;
    }
    if (m_table >= 0) {
      const auto known = m_placements.find(rowKey(vertex));
      if (known != m_placements.end()) {
        return known->second.get();
      }
    }
    auto placement = std::make_unique<DxsoCopyPlacement>();
    const bool found = dxsoFindCopyPlacement(m_program, m_tables, vertex, m_clip, *placement);
    if (m_table < 0) {
      if (!found) {
        // The first copy decides, so a program that cannot be placed is not searched again.
        m_tables.clear();
        return nullptr;
      }
      m_table = int32_t(placement->table);
      for (uint32_t component = 0; component < DxsoVertexProgram::kInputs * 4; ++component) {
        if ((m_tables[placement->table].components >> component) & 1u) {
          m_rowComponents.emplace_back(component / 4, component % 4);
        }
      }
    }
    if (!found || placement->table != uint32_t(m_table)) {
      placement = nullptr;
    }
    // A table has a few rows, so this many keys come from vertex data that is no row number.
    constexpr size_t kMaxRows = 1024;
    if (m_placements.size() >= kMaxRows) {
      return nullptr;
    }
    return m_placements.emplace(rowKey(vertex), std::move(placement)).first->second.get();
  }

  bool DxsoCopyPlacer::solve(const DxsoCopyPlacement& placement, const std::array<float, 4>* constants, DxsoCopyTransform& transform) {
    // The rows of two copies hold the same kinds of values, so equal values give one turn and scale whichever row they
    // are in.
    uint64_t key = placement.input;
    for (const uint32_t reg : placement.others) {
      key = XXH3_64bits_withSeed(&constants[reg], sizeof(constants[reg]), key);
    }
    std::array<float, 3> added = {};
    for (const uint32_t reg : placement.offsets) {
      for (uint32_t c = 0; c < 3; ++c) {
        added[c] += constants[reg][c];
      }
    }
    auto known = m_transforms.find(key);
    if (known == m_transforms.end()) {
      // The place is left out, so its rounding does not reach the turn.
      std::array<Lane4, kRegisters> still;
      std::copy(constants, constants + kRegisters, still.begin());
      for (const uint32_t reg : placement.offsets) {
        still[reg] = { 0.f, 0.f, 0.f, still[reg][3] };
      }
      DxsoCopyTransform solved;
      ++m_runs;
      if (!dxsoSolveCopy(m_program, placement, still.data(), solved)) {
        return false;
      }
      constexpr size_t kMaxTransforms = 1u << 14;
      if (m_transforms.size() >= kMaxTransforms) {
        m_transforms.clear();
      }
      known = m_transforms.emplace(key, solved).first;
    }
    transform = known->second;
    for (uint32_t c = 0; c < 3; ++c) {
      transform.origin[c] += added[c];
    }
    return std::isfinite(transform.origin[0]) && std::isfinite(transform.origin[1]) && std::isfinite(transform.origin[2]);
  }

}
