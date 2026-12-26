#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "dxso_decoder.h"

namespace dxvk {

  // A set of float constant registers c0 to c255, one bit each.
  using DxsoConstantMask = std::array<uint64_t, 4>;

  // A set of components of the float constant registers, one bit each at register × 4 + component.
  using DxsoComponentMask = std::array<uint64_t, 16>;

  // Holds no padding, so its bytes can be hashed.
  struct DxsoKeptConstants {
    // The components the outputs take as they are.
    DxsoComponentMask components = {};
    // The folds the outputs take, as bits over DxsoOutputConstants::folds.
    uint64_t folds = 0;
  };

  // The float constants each output of a vertex shader can depend on. See documentation/WorldSpaceShaderCapture.md,
  // "Constants that reach the captured outputs".
  struct DxsoOutputConstants {
    static constexpr uint32_t kMaxFolds = 64;
    using FoldedValues = std::array<float, kMaxFolds>;

    struct Output {
      DxsoSemantic semantic;
      DxsoConstantMask registers = {};
      DxsoKeptConstants kept;
    };

    // One step of an expression over float constants and literals alone. a and b are nodes.
    struct Node {
      enum class Kind : uint32_t { Component, Literal, Negate, Absolute, Add, Multiply };
      Kind kind = Kind::Literal;
      uint32_t a = 0;
      uint32_t b = 0;
      // Component: the constant, as register × 4 + component.
      uint32_t component = 0;
      float literal = 0.f;
      // The number of nodes an evaluation visits.
      uint32_t size = 1;
    };

    // An expression whose value reaches an output without the constants it is made from.
    struct Fold {
      uint32_t node = 0;
      DxsoComponentMask components = {};
    };

    // False when the shader could not be analysed. Every register then counts for every output.
    bool valid = false;
    std::vector<Output> outputs;
    std::vector<Node> nodes;
    std::vector<Fold> folds;

    // Adds the registers that reach the output with this semantic to mask.
    // Returns false when the shader writes no such output.
    bool addOutput(DxsoUsage usage, uint32_t usageIndex, DxsoConstantMask& mask) const;
    bool addOutput(DxsoUsage usage, uint32_t usageIndex, DxsoKeptConstants& kept) const;

    // Zeroes every component of registers that kept does not take as it is, and returns the values of its folds.
    // registers holds count registers of four floats. replaced names the registers that do not hold the draw's own
    // value: a fold that reads one keeps its constants as they are instead, and so does one that is not finite.
    FoldedValues keepConstants(const DxsoKeptConstants& kept, const DxsoConstantMask& replaced, float* registers, uint32_t count) const;

  private:
    float evaluate(uint32_t node, const float* registers, uint32_t count) const;
  };

  // The instructions a vertex shader's position w depends on, for evaluating it with a draw's constants. See
  // documentation/WorldSpaceShaderCapture.md, "Fixed and changing hidden sets".
  struct DxsoPositionW {
    struct Instruction {
      DxsoOpcode op = DxsoOpcode::Nop;
      bool predicated = false;
      DxsoRegister dst;
      uint32_t srcCount = 0;
      std::array<DxsoRegister, 3> src;
    };

    bool written = false;
    // Why the instructions were not kept, such as flow control before the position's last write. Empty when they were.
    std::string blocker;
    // The register written as the position, as the analysis keys registers.
    uint32_t positionKey = 0;
    // True when the code holds if, else and endif on bool constants. It then holds every instruction up to the
    // position's last write, and each draw takes the branches its bool constants select.
    bool staticBranches = false;
    // The instructions in shader order, only those that can reach the position's w unless staticBranches is set.
    std::vector<Instruction> code;
    // The shader's float literals (def), by register.
    std::vector<std::pair<uint32_t, std::array<float, 4>>> literals;
    // The shader's bool literals (defb), by register.
    std::vector<std::pair<uint32_t, bool>> boolLiterals;
  };

  // The position's w for one draw.
  struct DxsoPositionWValue {
    // True when w depends only on vertex inputs, literals, and constants that are exactly 0 or 1.
    bool fixed = false;
    std::string reason;
    // The constant components that decided w, as register × 8 + component × 2 + value, sorted. A product with a
    // factor of 0 drops its other factor, whose constants are left out. Bool constants that chose a branch are
    // included as kDxsoBoolSignature + register × 2 + value.
    std::vector<uint32_t> signature;
  };

  DxsoPositionW extractPositionW(const DxsoProgramInfo& info, DxsoCodeIter iter);

  constexpr uint32_t kDxsoBoolSignature = 0x80000000u;

  // constant returns the draw's value of a float constant register, and boolConstant that of a bool constant.
  DxsoPositionWValue evaluatePositionW(const DxsoPositionW& w, const std::function<std::array<float, 4>(uint32_t)>& constant,
                                       const std::function<bool(uint32_t)>& boolConstant);

  // The values a draw gives the inputs of the position's w: every float constant register a kept instruction reads, as
  // the register and its four components' bits, and every bool constant an if reads, as kDxsoBoolSignature + register
  // and its value, in register order. Two draws of one shader, with the same vertices, whose lists are equal hide the
  // same vertices. Returns false when w reads something the list cannot hold: the code was not kept, a relative or
  // integer constant read, a sampler, the loop counter or a predicated write. See documentation/WorldSpaceShaderCapture.md,
  // "Fixed and changing hidden sets".
  bool positionWInputs(const DxsoPositionW& w, const std::function<std::array<float, 4>(uint32_t)>& constant,
                       const std::function<bool(uint32_t)>& boolConstant, std::vector<uint32_t>& out);

  // The registers positionWInputs takes the values of, in ascending order. listed is false when it returns false.
  struct DxsoPositionWInputList {
    bool listed = false;
    std::vector<uint32_t> floats;
    std::vector<uint32_t> bools;
  };

  // The constants evaluatePositionW can read, in ascending order, without the shader's literals.
  struct DxsoPositionWReads {
    struct Register {
      uint32_t index = 0;
      // One bit per component.
      uint32_t components = 0;
    };
    std::vector<Register> registers;
    // The bool constants that choose branches.
    std::vector<uint32_t> branches;
    DxsoPositionWInputList inputs;
  };

  DxsoPositionWReads listPositionWReads(const DxsoPositionW& w);

  // Appends the values positionWInputs writes. constant returns an array of four floats, and boolConstant a bool.
  template<typename Constant, typename BoolConstant>
  void appendPositionWInputs(const DxsoPositionWInputList& list, Constant&& constant, BoolConstant&& boolConstant, std::vector<uint32_t>& out) {
    for (const uint32_t reg : list.floats) {
      const std::array<float, 4> value = constant(reg);
      out.push_back(reg);
      for (const float component : value) {
        uint32_t bits;
        std::memcpy(&bits, &component, sizeof(bits));
        out.push_back(bits);
      }
    }
    for (const uint32_t reg : list.bools) {
      out.push_back(kDxsoBoolSignature + reg);
      out.push_back(boolConstant(reg) ? 1u : 0u);
    }
  }

  DxsoOutputConstants analyzeOutputConstants(const DxsoProgramInfo& info, DxsoCodeIter iter);

  // A vertex shader's straight-line code, for running it on the CPU with one draw's vertices and constants. See
  // documentation/LampLights.md, "The glow".
  struct DxsoVertexProgram {
    static constexpr uint32_t kInputs = 16;
    // Outputs by slot: 0 to 2 the rasterizer outputs (position, fog, point size), 3 and 4 the colour outputs of shader
    // model 2, and 5 onwards the texture coordinate outputs of shader model 2 or the outputs o0 to o11 of model 3.
    static constexpr uint32_t kOutputs = 17;
    static constexpr uint32_t kPositionSlot = 0;

    // Why the shader cannot run, such as flow control or an instruction the evaluator does not know. Empty when it can.
    std::string blocker;
    std::vector<DxsoInstructionContext> code;
    std::vector<std::pair<uint32_t, std::array<float, 4>>> literals;
    // The declared inputs, by input register.
    std::vector<std::pair<uint32_t, DxsoSemantic>> inputs;
    // Model 3: the output slot the shader declares as its position. Model 2 writes it to oPos, slot 0.
    uint32_t positionSlot = kPositionSlot;
    // The shader model's major version.
    uint32_t majorVersion = 0;
    // Model 3: the declared outputs, by output register.
    std::vector<std::pair<uint32_t, DxsoSemantic>> outputs;
    // The lowest float constant a relative read c[a0 + n] starts from. Such a read can reach every register from there
    // up, and which one it takes can differ per vertex. UINT32_MAX when the code has no relative read.
    uint32_t relativeFirst = UINT32_MAX;
    // The code uses lit or dst. runVertexProgram runs such a program only when its caller asks for them.
    bool lighting = false;
    // An address register can take its value from a float constant, so the registers a relative read reaches depend on
    // the draw's constants, not on its vertices alone.
    bool addressFromConstants = false;
    // Per instruction of code: whether a mova can depend on its result. vertexProgramReach runs only these.
    std::vector<bool> addressSlice;
    // By output slot: the float constant components the slot's value reads by name, without literals and relative reads.
    std::array<DxsoComponentMask, kOutputs> namedReads = {};
    // By output slot: the input components the slot's value reads, one bit each at register * 4 + component. An input that
    // only chooses the row of a relative read is left out.
    std::array<uint64_t, kOutputs> inputReads = {};
    // One relative constant read c[a0 + n] that reaches an output.
    struct RelativeRead {
      uint32_t instruction = 0;
      uint32_t source = 0;
      // The output slots its value reaches, as bits.
      uint32_t slots = 0;
    };
    // In the order of code.
    std::vector<RelativeRead> relativeReads;
    bool valid() const { return blocker.empty(); }

    // The output slot that holds the output with this semantic.
    // Returns -1 when the shader writes no such output.
    int32_t outputSlot(DxsoUsage usage, uint32_t usageIndex) const;
  };

  DxsoVertexProgram extractVertexProgram(const DxsoProgramInfo& info, DxsoCodeIter iter);

  // Runs the program for one vertex. constants holds 256 float registers, inputs the vertex's input registers.
  // Returns false when the code reads past its registers, or uses lit or dst without withLighting.
  bool runVertexProgram(const DxsoVertexProgram& program, const std::array<float, 4>* constants,
                        const std::array<std::array<float, 4>, DxsoVertexProgram::kInputs>& inputs,
                        std::array<std::array<float, 4>, DxsoVertexProgram::kOutputs>& outputs, bool withLighting = false);

  // The instructions of a program that some of its outputs are made from, laid out to run for several vertices at once.
  // Most shaders compute more outputs than a caller compares, and a decoded instruction is large. The results are those of
  // runVertexProgram.
  class DxsoVertexBatch {
  public:
    static constexpr uint32_t kVertices = 8;
    // One register of every vertex, by component and vertex.
    using Lanes = std::array<std::array<float, kVertices>, 4>;
    using Inputs = std::array<Lanes, DxsoVertexProgram::kInputs>;
    using Outputs = std::array<Lanes, DxsoVertexProgram::kOutputs>;

    DxsoVertexBatch() = default;
    // slots holds one bit per output slot the caller reads.
    DxsoVertexBatch(const DxsoVertexProgram& program, uint32_t slots);

    bool valid() const { return m_valid; }
    // The input registers that are read, as bits.
    uint32_t inputs() const { return m_inputs; }

    // Runs the instructions for kVertices vertices. constants holds 256 float registers. Only the registers in inputs()
    // are read, and only the slots given to the constructor are written.
    // Returns false when the code reads past its registers for one of the vertices.
    bool run(const std::array<float, 4>* constants, const Inputs& inputs, Outputs& outputs) const;

  private:
    struct Source {
      DxsoRegisterType type = DxsoRegisterType::Temp;
      DxsoRegModifier modifier = DxsoRegModifier::None;
      std::array<uint8_t, 4> swizzle = {};
      // The address component a relative read adds to the register, or -1.
      int8_t relative = -1;
      // The value comes from the shader itself (def).
      bool literal = false;
      uint32_t num = 0;
      std::array<float, 4> value = {};
    };
    struct Step {
      DxsoOpcode opcode = DxsoOpcode::Nop;
      DxsoRegisterType target = DxsoRegisterType::Temp;
      // The register, or the output slot, that is written.
      uint32_t num = 0;
      // The written components that an output is made from, as bits.
      uint32_t mask = 0;
      bool saturate = false;
      float scale = 1.f;
      // A matrix macro's rows are sources of their own.
      uint32_t firstSource = 0;
      uint32_t sources = 0;
    };

    bool read(const Source& source, uint32_t place, const std::array<float, 4>* constants, const Inputs& inputs,
              const std::array<Lanes, 32>& temps, const std::array<std::array<int32_t, kVertices>, 4>& address,
              std::array<float, kVertices>& value) const;

    bool m_valid = false;
    uint32_t m_slots = 0;
    uint32_t m_inputs = 0;
    uint32_t m_temps = 0;
    std::vector<Step> m_steps;
    std::vector<Source> m_sources;
    // By register, the place of its value in m_literals, or -1.
    std::array<int16_t, 256> m_literalOf = {};
    std::vector<std::array<float, 4>> m_literals;
  };

  // The float constant registers that relative reads take, by the output slot whose value they reach.
  using DxsoOutputReach = std::array<DxsoConstantMask, DxsoVertexProgram::kOutputs>;

  // Adds the float constant registers that the program's relative reads c[a0 + n] take for one vertex to reached. Only
  // the instructions an address register depends on run, so no constant is needed.
  // Returns false when the address can come from a constant, a read falls outside c0 to c255, or the program cannot run.
  bool vertexProgramReach(const DxsoVertexProgram& program, const std::array<std::array<float, 4>, DxsoVertexProgram::kInputs>& inputs,
                          DxsoOutputReach& reached);

  // Adds the constants that output slot of the program takes to kept: the components it reads by name, and the registers
  // its relative reads take, which reached holds for every vertex of the mesh.
  void addOutputReads(const DxsoVertexProgram& program, uint32_t slot, const DxsoOutputReach& reached, DxsoKeptConstants& kept);

  // True when the depth the code writes is the same for every vertex, at the far plane or less than a thousandth in front
  // of it, whatever its constants and inputs hold. It runs the program with made-up values, so a far plane set by a
  // draw's constants is not found. False for a program that cannot run.
  bool vertexProgramAtFarPlane(const DxsoVertexProgram& program);

}
