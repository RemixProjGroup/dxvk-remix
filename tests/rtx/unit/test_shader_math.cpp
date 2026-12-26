#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <vector>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <regex>
#include <stdexcept>
#include <string>

#include "../../../src/dxso/dxso_analysis.h"
#include "../../../src/dxso/dxso_shader_math.h"
#include "../../../src/util/util_vector.h"
#include "rtx/pass/smooth_normals_binding_indices.h"
#include "rtx/pass/smooth_normals.h"

namespace dxvk { Logger Logger::s_instance("test_shader_math.log"); }

namespace {
  using namespace dxvk;
  using Microsoft::WRL::ComPtr;

  void require(bool condition, const char* message) {
    if (!condition) { throw std::runtime_error(message); }
  }

  std::vector<uint32_t> compile(const std::string& source, const char* target, const D3D_SHADER_MACRO* macros = nullptr) {
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto function = compiler ? reinterpret_cast<pD3DCompile>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
    require(function != nullptr, "D3DCompiler unavailable");
    ComPtr<ID3DBlob> code, errors;
    HRESULT status = function(source.data(),source.size(),"test_shader_math",macros,nullptr,"main",target,
      D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY | D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
    if (FAILED(status) && errors) { std::cerr << static_cast<const char*>(errors->GetBufferPointer()); }
    require(SUCCEEDED(status), "Test shader compilation failed");
    auto begin = static_cast<const uint32_t*>(code->GetBufferPointer());
    return { begin,begin + code->GetBufferSize() / sizeof(uint32_t) };
  }

  std::string read(const char* path) {
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "Could not read lab shader fixture");
    return { std::istreambuf_iterator<char>(input),{} };
  }

  std::vector<uint32_t> assemble(std::string source) {
    source.resize(source.find('\0') == std::string::npos ? source.size() : source.find('\0'));
    source = std::regex_replace(source,std::regex("(^|\n)[ \\t]*[0-9]+:[ \\t]*"),"$1");
    using Assemble = HRESULT (WINAPI*)(const void*,SIZE_T,const char*,const D3D_SHADER_MACRO*,ID3DInclude*,UINT,ID3DBlob**,ID3DBlob**);
    auto function = reinterpret_cast<Assemble>(GetProcAddress(GetModuleHandleW(L"d3dcompiler_47.dll"),"D3DAssemble"));
    require(function != nullptr,"D3DAssemble unavailable");
    ComPtr<ID3DBlob> code, errors;
    HRESULT status = function(source.data(),source.size(),"packed-light-test",nullptr,nullptr,0,&code,&errors);
    if (FAILED(status) && errors) { std::cerr << static_cast<const char*>(errors->GetBufferPointer()); }
    require(SUCCEEDED(status),"Light shader assembly failed");
    const auto* first = static_cast<const uint32_t*>(code->GetBufferPointer());
    return { first,first + code->GetBufferSize() / 4 };
  }
}

namespace {
  // Two shader model 2 shadow map vertex shaders: a world placement (c4 to c6) and the light's projection (c0 to c3) written
  // to oPos. The first scales a packed position by 1/256, the second divides it by its w.
  void testShadowClipPosition() {
    const auto shadowShader = [](const char* unpack) {
      return compile(std::string("float4 light[4] : register(c0); float4 world[3] : register(c4);\n"
                                 "float4 main(float4 position : POSITION) : POSITION {\n"
                                 "  float4 p = float4(") + unpack + ", 1);\n"
                                 "  float4 placed = float4(dot(p, world[0]), dot(p, world[1]), dot(p, world[2]), 1);\n"
                                 "  return float4(dot(placed, light[0]), dot(placed, light[1]), dot(placed, light[2]), dot(placed, light[3]));\n"
                                 "}\n", "vs_2_0");
    };
    const std::vector<uint32_t> packed = shadowShader("position.xyz / 256");
    const std::vector<uint32_t> divided = shadowShader("position.xyz / position.w");
    const std::array<std::array<float, 4>, 7> registers = { {
      { 2.f, 0.f, 0.f, 0.f }, { 0.f, 3.f, 0.f, 0.f }, { 0.f, 0.f, 0.5f, 0.25f }, { 0.f, 0.f, 0.f, 1.f },
      { 1.f, 0.f, 0.f, 10.f }, { 0.f, 1.f, 0.f, 0.f }, { 0.f, 0.f, 1.f, 0.f } } };
    const auto constants = [&](uint32_t reg) { return reg < registers.size() ? registers[reg] : std::array<float, 4> {}; };
    const DxsoProgramInfo vs { DxsoProgramType::VertexShader, 0, 2 };
    const struct { const std::vector<uint32_t>* code; std::array<float, 4> position; } cases[] = {
      { &packed, { 256.f, 512.f, -256.f, 1.f } }, { &divided, { 2.f, 4.f, -2.f, 2.f } } };
    for (const auto& c : cases) {
      const DxsoShaderMath math = analyzeShaderMath(vs, DxsoCodeIter(c.code->data() + 1));
      require(math.positionInput == 0, "Shadow shader: the position input is not found");
      const auto inputs = [&](uint32_t reg, std::array<float, 4>& value) {
        if (reg != uint32_t(math.positionInput)) { return false; }
        value = c.position;
        return true;
      };
      float clip[4] = {};
      require(math.evaluateMany(math.clipPosition.data(), 4, constants, clip, inputs), "Shadow shader: oPos of shader model 2 is not followed");
      // The world position is (11, 2, -1, 1), projected by c0 to c3.
      const float expected[4] = { 22.f, 6.f, -0.25f, 1.f };
      for (int i = 0; i < 4; ++i) {
        require(std::fabs(clip[i] - expected[i]) < 1e-4f, "Shadow shader: wrong clip-space position");
      }
    }
  }
}

namespace {
  // The smooth normal generator's shared code (shaders/rtx/pass/smooth_normals.h), run on the CPU as the GPU runs it.
  std::vector<Vector3> generateNormals(const std::vector<Vector3>& positions, const std::vector<uint32_t>& indices,
                                       float creaseDegrees, bool angleWeighted = true, uint32_t uprightAxis = 0) {
    std::vector<float> packed;
    for (const Vector3& p : positions) {
      packed.insert(packed.end(), { p.x, p.y, p.z });
    }
    SmoothNormalsArgs cb {};
    cb.positionStride = 12;
    cb.numTriangles = uint32_t(indices.size() / 3);
    cb.numVertices = uint32_t(positions.size());
    cb.hashTableSize = 256;
    cb.ownOffset = cb.hashTableSize * SMOOTH_NORMALS_ENTRY_INTS;
    cb.creaseCos = smoothNormalsCreaseCos(creaseDegrees);
    cb.angleWeighted = angleWeighted ? 1u : 0u;
    cb.uprightAxis = uprightAxis;
    cb.uprightOffset = cb.ownOffset + 3 * cb.numVertices;
    std::vector<int32_t> scratch(cb.uprightOffset + 3 * positions.size(), 0);
    for (uint32_t tri = 0; tri < cb.numTriangles; ++tri) {
      smoothNormalsAccumulate(tri, packed.data(), indices.data(), scratch.data(), cb);
    }
    std::vector<Vector3> normals;
    for (uint32_t v = 0; v < cb.numVertices; ++v) {
      normals.push_back(smoothNormalsResolve(v, packed.data(), scratch.data(), cb));
    }
    return normals;
  }

  float degreesApart(const Vector3& a, const Vector3& b) {
    return std::acos(std::clamp(dot(normalize(a), normalize(b)), -1.f, 1.f)) * 180.f / 3.14159265f;
  }

  void testGeneratedNormals() {
    // Angle weighting: the corner at the origin has one face on the floor (+z) with a right angle there, and a right
    // angle of wall (+x) split into two triangles of 45 degrees. Weighted by angle, floor and wall count the same, so
    // the normal lies halfway, however the wall is split.
    const std::vector<Vector3> corner = { Vector3(0.f, 0.f, 0.f), Vector3(1.f, 0.f, 0.f), Vector3(0.f, 1.f, 0.f),
                                          Vector3(0.f, 1.f, 1.f), Vector3(0.f, 0.f, 1.f) };
    const std::vector<Vector3> cornerNormals = generateNormals(corner, { 0, 1, 2, 0, 2, 3, 0, 3, 4 }, 60.f);
    require(degreesApart(cornerNormals[0], Vector3(1.f, 0.f, 1.f)) < 0.5f, "Generated normals: not weighted by the corner angle");
    // The settings outside world-space capture (no angle weighting, a crease of 180) keep the plain sum of unit face
    // normals: the wall's two triangles count twice.
    const std::vector<Vector3> plain = generateNormals(corner, { 0, 1, 2, 0, 2, 3, 0, 3, 4 }, 180.f, false);
    require(degreesApart(plain[0], Vector3(2.f, 0.f, 1.f)) < 0.05f, "Generated normals: the default settings are not the plain sum");

    // Crease: a floor (+z) and a wall (+x) meeting at a right angle, each with its own vertices along the shared edge.
    const std::vector<Vector3> edge = { Vector3(0.f, 0.f, 0.f), Vector3(1.f, 0.f, 0.f), Vector3(1.f, 1.f, 0.f), Vector3(0.f, 1.f, 0.f),
                                        Vector3(0.f, 0.f, 0.f), Vector3(0.f, 1.f, 0.f), Vector3(0.f, 1.f, 1.f), Vector3(0.f, 0.f, 1.f) };
    const std::vector<uint32_t> edgeIndices = { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 };
    const std::vector<Vector3> hard = generateNormals(edge, edgeIndices, 60.f);
    require(degreesApart(hard[0], Vector3(0.f, 0.f, 1.f)) < 0.05f && degreesApart(hard[3], Vector3(0.f, 0.f, 1.f)) < 0.05f,
            "Generated normals: the floor is smoothed across a right-angled edge");
    require(degreesApart(hard[4], Vector3(1.f, 0.f, 0.f)) < 0.05f && degreesApart(hard[5], Vector3(1.f, 0.f, 0.f)) < 0.05f,
            "Generated normals: the wall is smoothed across a right-angled edge");
    const std::vector<Vector3> soft = generateNormals(edge, edgeIndices, 180.f);
    require(degreesApart(soft[0], soft[4]) < 0.05f && degreesApart(soft[0], Vector3(0.f, 0.f, 1.f)) > 10.f,
            "Generated normals: a crease of 180 degrees does not smooth the edge");

    // Weld: a ridge of two slopes of about 10 degrees, each with its own ridge vertices. They weld when their positions
    // are bit-identical, and stay apart when the right side's are moved by 2e-6 of the mesh's size.
    const auto ridge = [](float scale, float nudge) {
      const float top = 0.432175f, rise = 0.08f;
      return std::vector<Vector3> {
        Vector3(0.f, 0.f, 0.f) * scale, Vector3(0.f, 1.f, 0.f) * scale, Vector3(top, 0.f, rise) * scale, Vector3(top, 1.f, rise) * scale,
        Vector3(top + nudge, 0.f, rise) * scale, Vector3(top + nudge, 1.f, rise) * scale, Vector3(1.f, 0.f, 0.f) * scale, Vector3(1.f, 1.f, 0.f) * scale };
    };
    const std::vector<uint32_t> ridgeIndices = { 0, 2, 3, 0, 3, 1, 4, 6, 7, 4, 7, 5 };
    for (float scale : { 1.f, 1000.f }) {
      const std::vector<Vector3> welded = generateNormals(ridge(scale, 0.f), ridgeIndices, 60.f);
      require(degreesApart(welded[2], welded[4]) < 0.05f && degreesApart(welded[3], welded[5]) < 0.05f,
              "Generated normals: the ridge's vertices at one position are not welded");
      const Vector3 left = cross(Vector3(0.432175f, 0.f, 0.08f), Vector3(0.f, 1.f, 0.f));
      require(degreesApart(welded[2], left) > 3.f, "Generated normals: the welded ridge keeps one side's normal");
      const std::vector<Vector3> apart = generateNormals(ridge(scale, 2e-6f), ridgeIndices, 60.f);
      require(degreesApart(apart[2], left) < 0.05f && degreesApart(apart[2], apart[4]) > 10.f,
              "Generated normals: positions that are not bit-identical weld");
    }
  }

  // A rolling ground tile of 4 by 4 squares (y up) with strips hanging 2.4 units from its edge vertices, as world-space
  // capture gives it.
  void testGeneratedNormalsOfTiles() {
    static constexpr int kSide = 5;
    constexpr float kStep = 8.f;
    const auto heightAt = [](float x, float z) { return 0.25f * x + 2.f * std::sin(z * 0.2f); };
    std::vector<Vector3> positions;
    std::vector<uint32_t> ground;
    const auto at = [](int x, int z) { return uint32_t(z * kSide + x); };
    for (int z = 0; z < kSide; ++z) {
      for (int x = 0; x < kSide; ++x) {
        positions.push_back(Vector3(x * kStep, heightAt(x * kStep, z * kStep), z * kStep));
      }
    }
    for (int z = 0; z + 1 < kSide; ++z) {
      for (int x = 0; x + 1 < kSide; ++x) {
        ground.insert(ground.end(), { at(x, z), at(x, z + 1), at(x + 1, z), at(x + 1, z), at(x, z + 1), at(x + 1, z + 1) });
      }
    }
    std::vector<uint32_t> withStrips = ground;
    const auto addStrip = [&](uint32_t a, uint32_t b) {
      const uint32_t below = uint32_t(positions.size());
      positions.push_back(positions[a] - Vector3(0.f, 2.4f, 0.f));
      positions.push_back(positions[b] - Vector3(0.f, 2.4f, 0.f));
      withStrips.insert(withStrips.end(), { a, b, below, b, below + 1, below });
    };
    for (int i = 0; i + 1 < kSide; ++i) {
      addStrip(at(i, 0), at(i + 1, 0));
      addStrip(at(i + 1, kSide - 1), at(i, kSide - 1));
      addStrip(at(0, i + 1), at(0, i));
      addStrip(at(kSide - 1, i), at(kSide - 1, i + 1));
    }
    const std::vector<Vector3> bare = generateNormals(positions, ground, 60.f);
    const std::vector<Vector3> mean = generateNormals(positions, withStrips, 60.f);
    const std::vector<Vector3> yielding = generateNormals(positions, withStrips, 60.f, true, 2);
    float worstMean = 0.f, worstYielding = 0.f, spread = 0.f;
    for (uint32_t v = 0; v < kSide * kSide; ++v) {
      worstMean = (std::max)(worstMean, degreesApart(bare[v], mean[v]));
      worstYielding = (std::max)(worstYielding, degreesApart(bare[v], yielding[v]));
      spread = (std::max)(spread, degreesApart(bare[v], bare[at(2, 2)]));
    }
    require(spread > 5.f, "Generated normals: the rolling tile is flat");
    require(worstMean > 25.f, "Generated normals: the strips do not tilt the tile's edge as they did");
    require(worstYielding < 0.05f, "Generated normals: the strips tilt the tile's edge although they should yield");
    // The slope stays smooth: each normal lies between those of the faces around it, not on one of them.
    const Vector3 before = cross(positions[at(2, 1)] - positions[at(2, 0)], positions[at(3, 1)] - positions[at(2, 1)]);
    const Vector3 after = cross(positions[at(2, 2)] - positions[at(2, 1)], positions[at(3, 1)] - positions[at(2, 1)]);
    const float step = degreesApart(before, after);
    require(step > 20.f && degreesApart(yielding[at(2, 1)], before) < 0.7f * step && degreesApart(yielding[at(2, 1)], after) < 0.7f * step, "Generated normals: a rolling slope shows its facets");
    // The strips' lower vertices have no other faces and keep the strip's own normal.
    require(std::abs(yielding[kSide * kSide].y) < 0.01f, "Generated normals: an upright face alone lost its normal");
    // The up axis counts: along x, the strips at the sides are not upright but level, and nothing yields to them.
    const std::vector<Vector3> sideways = generateNormals(positions, withStrips, 60.f, true, 1);
    require(degreesApart(sideways[at(0, 2)], mean[at(0, 2)]) < 0.05f, "Generated normals: the up axis is not taken into account");

    // A soft edge keeps all its faces: an upright side that turns into a 50 degree slope over shared vertices.
    const std::vector<Vector3> bend = { Vector3(0.f, 0.f, 0.f), Vector3(0.f, 0.f, 1.f), Vector3(0.f, 1.f, 0.f), Vector3(0.f, 1.f, 1.f),
                                        Vector3(-1.f, 2.2f, 0.f), Vector3(-1.f, 2.2f, 1.f) };
    const std::vector<uint32_t> bendIndices = { 0, 2, 1, 1, 2, 3, 2, 4, 3, 3, 4, 5 };
    const std::vector<Vector3> soft = generateNormals(bend, bendIndices, 60.f), softYielding = generateNormals(bend, bendIndices, 60.f, true, 2);
    for (size_t v = 0; v < bend.size(); ++v) {
      require(degreesApart(soft[v], softYielding[v]) < 0.05f, "Generated normals: upright faces yield across a soft edge");
    }
    // A box with its own vertices per side keeps its corners either way.
    const std::vector<Vector3> corner = { Vector3(0.f, 1.f, 0.f), Vector3(1.f, 1.f, 0.f), Vector3(0.f, 1.f, 1.f),
                                          Vector3(0.f, 1.f, 0.f), Vector3(0.f, 1.f, 1.f), Vector3(0.f, 0.f, 0.f) };
    const std::vector<Vector3> box = generateNormals(corner, { 0, 2, 1, 3, 5, 4 }, 60.f, true, 2);
    require(std::abs(box[0].y) > 0.999f && std::abs(box[3].x) > 0.999f, "Generated normals: a box corner is smoothed");
  }
}

namespace {
  // A pair of shaders with a bump map, as tokens: the vertex shader passes its position on as the clip position with a
  // normal, a tangent and a binormal, and the pixel shader lights the map's normal turned by them.
  struct BumpKind {
    const char* name;
    // The sign each axis of the map is taken with.
    float x, y;
    // The binormal follows the tangent's w, as a mirrored part needs.
    bool handed = true;
    // The map is read at twice the colour's coordinates.
    bool ownCoordinates = false;
    // The pixel shader never lights with the map.
    bool unlit = false;
  };

  enum : uint32_t { kTemp = 0, kInput = 1, kConst = 2, kOutput = 6, kColourOut = 8, kSampler = 10 };

  uint32_t registerToken(uint32_t type, uint32_t reg) {
    return 0x80000000u | ((type & 7u) << 28) | ((type & 0x18u) << 8) | reg;
  }
  uint32_t to(uint32_t type, uint32_t reg, uint32_t mask = 15) { return registerToken(type, reg) | (mask << 16); }
  uint32_t from(uint32_t type, uint32_t reg, uint32_t swizzle = 0xe4) { return registerToken(type, reg) | (swizzle << 16); }

  struct Tokens {
    std::vector<uint32_t> code;
    void add(uint32_t opcode, std::initializer_list<uint32_t> parameters) {
      code.push_back(opcode | (uint32_t(parameters.size()) << 24));
      code.insert(code.end(), parameters);
    }
    void declare(uint32_t usage, uint32_t index, uint32_t target) { add(0x1f, { 0x80000000u | usage | (index << 16), target }); }
    void constant(uint32_t reg, const std::array<float, 4>& value) {
      uint32_t bits[4];
      std::memcpy(bits, value.data(), sizeof(bits));
      add(0x51, { to(kConst, reg), bits[0], bits[1], bits[2], bits[3] });
    }
  };

  enum : uint32_t { kMov = 1, kMad = 4, kMul = 5, kDp3 = 8, kCrs = 33, kTexld = 66, kEnd = 0xffff };
  enum : uint32_t { kPosition = 0, kNormal = 3, kTexcoord = 5, kTangent = 6 };

  std::vector<uint32_t> bumpVertexShader(const BumpKind& kind) {
    Tokens t;
    t.code.push_back(0xfffe0300);
    t.declare(kPosition, 0, to(kInput, 0));
    t.declare(kNormal, 0, to(kInput, 1));
    t.declare(kTexcoord, 0, to(kInput, 2));
    t.declare(kTangent, 0, to(kInput, 3));
    t.declare(kPosition, 0, to(kOutput, 0));
    for (uint32_t i = 0; i < 4; ++i) {
      t.declare(kTexcoord, i, to(kOutput, 1 + i));
    }
    t.add(kMov, { to(kOutput, 0), from(kInput, 0) });
    t.add(kMov, { to(kOutput, 1), from(kInput, 2) });
    t.add(kMov, { to(kOutput, 2), from(kInput, 1) });
    t.add(kMov, { to(kOutput, 3), from(kInput, 3) });
    t.add(kCrs, { to(kTemp, 0, 7), from(kInput, 1), from(kInput, 3) });
    if (kind.handed) {
      t.add(kMul, { to(kTemp, 0, 7), from(kTemp, 0), from(kInput, 3, 0xff) });
    }
    t.add(kMov, { to(kOutput, 4), from(kTemp, 0) });
    t.code.push_back(kEnd);
    return t.code;
  }

  std::vector<uint32_t> bumpPixelShader(const BumpKind& kind) {
    Tokens t;
    t.code.push_back(0xffff0300);
    t.constant(0, { 2.f * kind.x, -kind.x, 2.f * kind.y, -kind.y });
    t.constant(1, { 2.f, 2.f, 0.f, 0.f });
    t.constant(2, { 0.48f, 0.6f, 0.64f, 0.f });
    for (uint32_t i = 0; i < 4; ++i) {
      t.declare(kTexcoord, i, to(kInput, i));
    }
    t.add(0x1f, { 0x90000000u, to(kSampler, 0) });
    t.add(0x1f, { 0x90000000u, to(kSampler, 1) });
    t.add(kTexld, { to(kTemp, 0), from(kInput, 0), from(kSampler, 0) });
    if (kind.ownCoordinates) {
      t.add(kMul, { to(kTemp, 4), from(kInput, 0), from(kConst, 1) });
      t.add(kTexld, { to(kTemp, 1), from(kTemp, 4), from(kSampler, 1) });
    } else {
      t.add(kTexld, { to(kTemp, 1), from(kInput, 0), from(kSampler, 1) });
    }
    // X from alpha and Y from green, the normal, and its light.
    t.add(kMad, { to(kTemp, 2, 1), from(kTemp, 1, 0xff), from(kConst, 0, 0x00), from(kConst, 0, 0x55) });
    t.add(kMad, { to(kTemp, 2, 2), from(kTemp, 1, 0x55), from(kConst, 0, 0xaa), from(kConst, 0, 0xff) });
    t.add(kMad, { to(kTemp, 3, 7), from(kTemp, 2, 0x00), from(kInput, 2), from(kInput, 1) });
    t.add(kMad, { to(kTemp, 3, 7), from(kTemp, 2, 0x55), from(kInput, 3), from(kTemp, 3) });
    t.add(kDp3, { to(kTemp, 3), from(kind.unlit ? uint32_t(kInput) : uint32_t(kTemp), kind.unlit ? 1 : 3), from(kConst, 2) });
    t.add(kMul, { to(kColourOut, 0), from(kTemp, 0), from(kTemp, 3) });
    t.code.push_back(kEnd);
    return t.code;
  }

  // Two triangles in the plane across `normal`, whose picture runs along `alongU` and `alongV`. The tangent follows U,
  // and its w tells the side the binormal goes to, as a mesh tool writes them.
  void addBumpSquare(std::vector<DxsoBumpVertex>& vertices, const Vector3& normal, const Vector3& alongU, const Vector3& alongV, float shift = 0.f) {
    const float side = dot(cross(normal, alongU), alongV) < 0.f ? -1.f : 1.f;
    const float corners[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
    for (const auto& corner : corners) {
      const Vector3 position = alongU * (corner[0] + shift) + alongV * corner[1] + normal * 3.f;
      DxsoBumpVertex vertex;
      vertex.inputs[0] = { position.x, position.y, position.z, 1.f };
      vertex.inputs[1] = { normal.x, normal.y, normal.z, 0.f };
      vertex.inputs[2] = { corner[0], corner[1], 0.f, 0.f };
      vertex.inputs[3] = { alongU.x, alongU.y, alongU.z, side };
      vertex.known = 15;
      vertices.push_back(vertex);
    }
  }

  DxsoBumpFrame measureBump(const BumpKind& kind, std::vector<DxsoBumpVertex> vertices) {
    const std::vector<uint32_t> vertexCode = bumpVertexShader(kind), pixelCode = bumpPixelShader(kind);
    const DxsoShaderMath vertexMath = analyzeShaderMath({ DxsoProgramType::VertexShader, 0, 3 }, DxsoCodeIter(vertexCode.data() + 1), true);
    const DxsoShaderMath pixelMath = analyzeShaderMath({ DxsoProgramType::PixelShader, 0, 3 }, DxsoCodeIter(pixelCode.data() + 1), true);
    DxsoBumpDraw draw;
    draw.pVertexMath = &vertexMath;
    draw.pPixelMath = &pixelMath;
    draw.vertexConstants = [](uint32_t) { return std::array<float, 4> {}; };
    draw.pixelConstants = draw.vertexConstants;
    draw.sampler = 1;
    draw.colourSampler = 0;
    draw.alphaGreen = true;
    for (uint32_t i = 0; i < 4; ++i) {
      draw.clipToWorld[i][i] = 1.f;
    }
    draw.vertices = std::move(vertices);
    return measureBumpFrame(draw);
  }

  // The bump map directions of the four kinds of surface a test scene draws, each of which its shaders take another way.
  void testBumpDirections() {
    const auto expect = [](const BumpKind& kind, const DxsoBumpFrame& frame, const char* part) {
      const bool right = frame.direction == BumpDirection::Proven && frame.flipX == (kind.x < 0.f) && frame.flipY == (kind.y < 0.f);
      if (!right) {
        std::cerr << kind.name << ", " << part << ": " << bumpDirectionText(frame.direction) << ", X " << (frame.flipX ? "-" : "+")
                  << " Y " << (frame.flipY ? "-" : "+") << '\n';
      }
      require(right, "Bump directions: a kind of surface got the wrong direction");
    };
    const Vector3 up(0.f, 1.f, 0.f), east(1.f, 0.f, 0.f), south(0.f, 0.f, 1.f);
    for (const BumpKind& kind : { BumpKind { "road", 1.f, 1.f }, BumpKind { "wall outside", -1.f, 1.f },
                                  BumpKind { "wall inside", -1.f, -1.f }, BumpKind { "deck and fence", 1.f, -1.f } }) {
      std::vector<DxsoBumpVertex> floor, wall, mirrored, both;
      addBumpSquare(floor, up, east, south * -1.f);
      addBumpSquare(wall, south, east, up * -1.f);
      addBumpSquare(mirrored, south, east * -1.f, up * -1.f);
      expect(kind, measureBump(kind, floor), "floor");
      expect(kind, measureBump(kind, wall), "wall");
      expect(kind, measureBump(kind, mirrored), "mirrored");
      // Turned by a quarter and stretched, the axes still follow the picture.
      std::vector<DxsoBumpVertex> turned;
      addBumpSquare(turned, up, south * 4.f, east);
      expect(kind, measureBump(kind, turned), "turned");
      addBumpSquare(both, south, east, up * -1.f);
      addBumpSquare(both, south, east * -1.f, up * -1.f, 2.f);
      expect(kind, measureBump(kind, both), "partly mirrored");
      // Without the side in the binormal, the mirrored half goes the other way, and one direction would be wrong there.
      BumpKind plain = kind;
      plain.handed = false;
      require(measureBump(plain, both).direction == BumpDirection::Mixed, "Bump directions: a draw with two directions is given one");
      // The ray tracer reads the map at the colour's coordinates.
      BumpKind other = kind;
      other.ownCoordinates = true;
      require(measureBump(other, floor).direction == BumpDirection::OtherCoordinates, "Bump directions: a map with its own coordinates is taken");
      BumpKind unlit = kind;
      unlit.unlit = true;
      require(measureBump(unlit, floor).direction == BumpDirection::NoNormal, "Bump directions: a map that lights nothing is taken");
      // Axes at 45 degrees to the picture have no direction of the two, and no triangles no direction at all.
      std::vector<DxsoBumpVertex> skewed = floor;
      for (DxsoBumpVertex& vertex : skewed) {
        vertex.inputs[3] = { 0.7071f, 0.f, 0.7071f, 1.f };
      }
      require(measureBump(kind, skewed).direction == BumpDirection::NotAlongCoordinates, "Bump directions: skewed axes are taken as straight");
      require(measureBump(kind, {}).direction == BumpDirection::NoTriangles, "Bump directions: a direction without triangles");
      // On an uneven shape the picture is stretched in places, here by 50 degrees on one or on two of four squares.
      const auto uneven = [&](uint32_t stretched) {
        std::vector<DxsoBumpVertex> vertices;
        for (uint32_t i = 0; i < 4; ++i) {
          const size_t first = vertices.size();
          addBumpSquare(vertices, up, east, south * -1.f, float(i));
          for (size_t v = first; v < vertices.size() && i < stretched; ++v) {
            vertices[v].inputs[3] = { 0.6428f, 0.f, 0.7660f, vertices[v].inputs[3][3] };
          }
        }
        return vertices;
      };
      expect(kind, measureBump(kind, uneven(1)), "uneven");
      require(measureBump(kind, uneven(2)).direction == BumpDirection::NotAlongCoordinates, "Bump directions: a badly stretched draw is taken");
      // A vertex input that cannot be read.
      std::vector<DxsoBumpVertex> unread = floor;
      for (DxsoBumpVertex& vertex : unread) {
        vertex.known = 7;
      }
      require(measureBump(kind, unread).direction == BumpDirection::NotFollowed, "Bump directions: an unread tangent is taken");
    }
  }
}

namespace {
  // Shaders that keep the bump map's normal along the map's axes and turn the light to them.
  void testTurnedLight() {
    constexpr const char* kVertex = R"(
      float4x4 clip : register(c0); float4 sun : register(c4); float4 lamp : register(c5); float3x3 turn : register(c6); float4 bones[16] : register(c20);
      struct Out { float4 position : POSITION; float2 uv : TEXCOORD0; float3 light : TEXCOORD1; float3 t : TEXCOORD2; float3 b : TEXCOORD3; float3 n : TEXCOORD4; };
      Out main(float4 position : POSITION, float3 normal : NORMAL, float2 uv : TEXCOORD0, float3 tangent : TANGENT, float3 binormal : BINORMAL,
               float4 bone : BLENDINDICES) {
        Out o;
        float4 placed = float4(position.xyz, 1);
        float3x3 axes = float3x3(tangent, binormal, normal);
        #if KIND == SKINNED
          int first = bone.x * 3;
          placed.xyz = float3(dot(bones[first], placed), dot(bones[first + 1], placed), dot(bones[first + 2], placed));
          float3x3 rows = float3x3(bones[first].xyz, bones[first + 1].xyz, bones[first + 2].xyz);
          axes = float3x3(mul(rows, tangent), mul(rows, binormal), mul(rows, normal));
        #endif
        #if KIND == MATRIX
          axes = float3x3(mul(turn, tangent), mul(turn, binormal), mul(turn, normal));
        #endif
        #if KIND == LAMP
          o.light = normalize(mul(axes, lamp.xyz - position.xyz));
        #elif KIND == UNTURNED
          o.light = sun.xyz;
        #else
          o.light = normalize(mul(axes, sun.xyz));
        #endif
        o.position = mul(clip, placed); o.uv = uv; o.t = tangent; o.b = binormal; o.n = normal;
        return o;
      })";
    constexpr const char* kPixel = R"(
      sampler2D paint : register(s0); sampler2D bumps : register(s1); float4 side : register(c1); float4 sun : register(c2);
      float4 main(float2 uv : TEXCOORD0, float3 light : TEXCOORD1, float3 t : TEXCOORD2, float3 b : TEXCOORD3, float3 n : TEXCOORD4) : COLOR0 {
        float3 bump = normalize((tex2D(bumps, uv).xyz * 2 - 1) * side.xyz);
        #if KIND == PIXEL
          light = float3(dot(normalize(t), sun.xyz), dot(normalize(b), sun.xyz), dot(normalize(n), sun.xyz));
        #endif
        return tex2D(paint, uv) * saturate(dot(bump, light));
      })";
    enum Kind { SUN, LAMP, PIXEL, SKINNED, UNTURNED, MATRIX };
    const char* const kNames[] = { "sun", "lamp", "light turned per pixel", "skinned", "light that is not turned", "axes turned by a matrix" };

    // Three corners of a box and a slanted wall, whose pictures run different ways.
    const Vector3 x(1.f, 0.f, 0.f), y(0.f, 1.f, 0.f), z(0.f, 0.f, 1.f), slant(0.f, 0.6f, 0.8f), up(0.f, 0.8f, -0.6f);
    const std::array<Vector3, 3> faces[] = { { z, x, y }, { x, y, z }, { y, z * -1.f, x }, { slant, x, up } };
    for (const bool model3 : { false, true }) {
      for (const Kind kind : { SUN, LAMP, PIXEL, SKINNED, UNTURNED, MATRIX }) {
        const std::string number = std::to_string(uint32_t(kind));
        const D3D_SHADER_MACRO macros[] = { { "SUN", "0" }, { "LAMP", "1" }, { "PIXEL", "2" }, { "SKINNED", "3" }, { "UNTURNED", "4" }, { "MATRIX", "5" },
                                            { "KIND", number.c_str() }, { nullptr, nullptr } };
        const std::vector<uint32_t> vertexCode = compile(kVertex, model3 ? "vs_3_0" : "vs_2_0", macros);
        const std::vector<uint32_t> pixelCode = compile(kPixel, model3 ? "ps_3_0" : "ps_2_a", macros);
        const uint32_t major = model3 ? 3 : 2;
        const DxsoShaderMath vs = analyzeShaderMath({ DxsoProgramType::VertexShader, 0, major }, DxsoCodeIter(vertexCode.data() + 1), true);
        const DxsoShaderMath ps = analyzeShaderMath({ DxsoProgramType::PixelShader, 0, major }, DxsoCodeIter(pixelCode.data() + 1), true);
        const auto set = [&](DxsoBumpVertex& vertex, DxsoUsage usage, const Vector3& value, float w) {
          for (uint32_t reg = 0; reg < vs.inputSemantics.size(); ++reg) {
            if (vs.inputSemantics[reg] == int16_t(uint32_t(usage) << 4)) {
              vertex.inputs[reg] = { value.x, value.y, value.z, w };
              vertex.known |= 1u << reg;
            }
          }
        };
        DxsoBumpDraw draw;
        draw.pVertexMath = &vs;
        draw.pPixelMath = &ps;
        draw.sampler = 1;
        for (uint32_t i = 0; i < 4; ++i) {
          draw.clipToWorld[i][i] = 1.f;
        }
        for (const auto& [normal, alongU, alongV] : faces) {
          const float corners[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
          for (const auto& corner : corners) {
            DxsoBumpVertex vertex;
            set(vertex, DxsoUsage::Position, alongU * (corner[0] * 50.f) + alongV * (corner[1] * 50.f) + normal * 900.f, 1.f);
            set(vertex, DxsoUsage::Normal, normal, 0.f);
            set(vertex, DxsoUsage::Texcoord, Vector3(corner[0], corner[1], 0.f), 0.f);
            set(vertex, DxsoUsage::Tangent, alongU, 0.f);
            set(vertex, DxsoUsage::Binormal, alongV, 0.f);
            set(vertex, DxsoUsage::BlendIndices, Vector3(1.f, 0.f, 0.f), 0.f);
            draw.vertices.push_back(vertex);
          }
        }
        for (const auto& side : { std::pair(1.f, 1.f), std::pair(-1.f, 1.f), std::pair(1.f, -1.f), std::pair(-1.f, -1.f) }) {
          // The object stands as modelled, turned halfway round, and lying on its side.
          for (const std::array<Vector3, 3>& rows : { std::array<Vector3, 3> { x, y, z }, { x * -1.f, y * -1.f, z }, { x, z * -1.f, y } }) {
            draw.vertexConstants = [&](uint32_t reg) -> std::array<float, 4> {
              const uint32_t row = (reg - 20) % 3;
              if (reg < 3) { return { rows[0][reg], rows[1][reg], rows[2][reg], 0.f }; }
              if (reg == 3) { return { 7000.f, -300.f, 40.f, 1.f }; }
              if (reg == 4) { return { 0.48f, 0.6f, 0.64f, 0.f }; }
              if (reg == 5) { return { 200.f, 300.f, 4000.f, 0.f }; }
              if (reg < 9) { return { rows[0][reg - 6], rows[1][reg - 6], rows[2][reg - 6], 0.f }; }
              // The second bone turns the mesh the other way round.
              return reg >= 23 && reg < 26 ? std::array<float, 4> { rows[2][row], rows[0][row], rows[1][row], 5.f } : std::array<float, 4> {};
            };
            draw.pixelConstants = [&](uint32_t reg) -> std::array<float, 4> {
              return reg == 1 ? std::array<float, 4> { side.first, side.second, 1.f, 1.f } : std::array<float, 4> { 0.f, 0.6f, 0.8f, 0.f };
            };
            const DxsoBumpFrame frame = measureBumpFrame(draw);
            const bool taken = frame.direction == BumpDirection::Proven;
            const bool right = kind == UNTURNED || kind == MATRIX ? !taken : taken && frame.flipX == (side.first < 0.f) && frame.flipY == (side.second < 0.f);
            if (!right) {
              std::cerr << kNames[kind] << (model3 ? ", model 3: " : ", model 2: ") << bumpDirectionText(frame.direction) << ", X " << (frame.flipX ? "-" : "+")
                        << " Y " << (frame.flipY ? "-" : "+") << ", expected X " << side.first << " Y " << side.second << '\n';
            }
            require(right, "Turned light: a kind of surface got the wrong direction");
          }
        }
        const auto start = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < 20; ++i) {
          measureBumpFrame(draw);
        }
        std::cout << kNames[kind] << (model3 ? ", model 3: " : ", model 2: ")
                  << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20. << " ms for 8 triangles\n";
      }
    }
  }
}

namespace {
  // Which input register a pixel shader multiplies the surface or its alpha by, and uses that must not be taken for one.
  void testVertexColorUse() {
    constexpr int16_t kColor0 = int16_t(uint32_t(DxsoUsage::Color) << 4);
    constexpr int16_t kCoordinate1 = int16_t((uint32_t(DxsoUsage::Texcoord) << 4) | 1);
    constexpr int16_t kNone = -1;
    const std::string head = R"(
      sampler2D paint : register(s0); sampler2D second : register(s1); sampler2D bumps : register(s2);
      float4 tint : register(c0); float4 toggles : register(c1); float4 fog : register(c2); float4 sun : register(c3);
      float4 main(float4 uv : TEXCOORD0, float4 color : COLOR0, float3 other : TEXCOORD1) : COLOR0 {
        float4 texel = tex2D(paint, uv.xy);
        float3 light = saturate(dot(normalize(tex2D(bumps, uv.xy).xyz - 0.5), sun.xyz)) * tint.rgb + 0.2;
    )";
    const struct { const char* name; const char* body; int16_t color; int16_t alpha; } cases[] = {
      { "smoke behind fog", "float4 lit = texel * color * tint; float3 fogged = lerp(lit.rgb, fog.rgb, uv.w);"
        "return float4(lerp(fogged, lit.rgb * (1 - uv.w), toggles.x), lit.a * uv.z); }", kColor0, kColor0 },
      { "colour only", "return float4(texel.rgb * color.rgb * tint.rgb, texel.a * tint.a); }", kColor0, kNone },
      { "ground: weights in the colour, its tint in a coordinate",
        "float3 paints = texel.rgb * color.r + tex2D(second, uv.xy).rgb * color.g;"
        "return float4(lerp(paints * light * other, fog.rgb, uv.w), 1); }", kCoordinate1, kNone },
      { "layer weight in the alpha", "return float4(lerp(texel.rgb, tex2D(second, uv.xy).rgb, color.a) * color.rgb * light, 1); }", kColor0, kNone },
      { "switched by a constant", "return float4(toggles.x > 0 ? texel.rgb * color.rgb : texel.rgb, texel.a * color.a); }", kNone, kColor0 },
      { "grey tone", "return float4(dot(texel.rgb, tint.rgb) * color.rgb, texel.a); }", kColor0, kNone },
      { "tone of the vertex colour", "return float4(texel.rgb * dot(color.rgb, tint.rgb), texel.a); }", kNone, kNone },
      // The tint belongs to the paint alone when the rest stays without it.
      { "glow the tint does not reach", "return float4(texel.rgb * color.rgb + tex2D(second, uv.xy).rgb, texel.a); }", kColor0, kNone },
      { "highlight whose strength another texture holds",
        "float gloss = pow(saturate(dot(normalize(tex2D(bumps, uv.xy).xyz - 0.5), sun.xyz)), 8) * tex2D(bumps, uv.xy).a;"
        "return float4(texel.rgb * color.rgb * light + gloss * sun.rgb, texel.a); }", kColor0, kNone },
      { "tint of the glow alone", "return float4(texel.rgb + tex2D(second, uv.xy).rgb * color.rgb, texel.a); }", kNone, kNone },
      { "tint of a part of the paint", "return float4(texel.rgb * color.rgb + texel.rgb * light, texel.a); }", kNone, kNone },
      { "added alpha", "return float4(texel.rgb * color.rgb, texel.a * color.a + 0.25 * tint.w); }", kColor0, kNone },
      { "unread", "return texel * tint; }", kNone, kNone } };
    const auto semantic = [](const DxsoShaderMath& math, uint16_t inputs) {
      require((inputs & (inputs - 1)) == 0, "Vertex colour use: more than one input");
      for (uint32_t reg = 0; reg < math.inputSemantics.size(); ++reg) {
        if ((inputs >> reg) & 1u) { return math.inputSemantics[reg]; }
      }
      return int16_t(-1);
    };
    for (const auto& [target, major] : { std::pair("ps_2_a", 2u), std::pair("ps_3_0", 3u) }) {
      const DxsoProgramInfo ps { DxsoProgramType::PixelShader, 0, major };
      for (const auto& c : cases) {
        const std::vector<uint32_t> code = compile(head + c.body, target);
        const DxsoShaderMath math = analyzeShaderMath(ps, DxsoCodeIter(code.data() + 1), true);
        const DxsoVertexColorUse use = findVertexColorUse(math, 0);
        const int16_t color = semantic(math, use.color), alpha = semantic(math, use.alpha);
        std::cout << target << ' ' << c.name << ": colour " << color << ", alpha " << alpha << '\n';
        require(color == c.color && alpha == c.alpha, "Vertex colour use: wrong answer");
        // Only the smoke has a fade beside the vertex alpha, in the third component of TEXCOORD0.
        uint64_t fades = 0;
        for (uint32_t reg = 0; reg < math.inputSemantics.size(); ++reg) {
          const bool coordinate = math.inputSemantics[reg] == int16_t(uint32_t(DxsoUsage::Texcoord) << 4);
          fades |= uint64_t(coordinate && std::string(c.name) == "smoke behind fog" ? 1u : 0u) << (reg * 4 + 2);
        }
        require(use.fades == fades, "Vertex colour use: wrong fades");
      }

      // A constant colour the vertex colour's green mixes in, and constants that are something else.
      const struct { const char* name; const char* body; float gain; float offset; } mixed[] = {
        { "hair", "return float4(lerp(texel.rgb * 2 * (color.g * (tint.rgb - 0.5) + 0.5) * shade, fog.rgb, uv.w), texel.a); }", 2.f, 0.f },
        { "hair with a band laid over it", "float4 band = tex2D(second, uv.xy);"
          "return float4(lerp(texel.rgb, band.rgb, band.a) * lerp(1, 0.5 * tint.rgb + 0.25, color.g) * shade, texel.a); }", 0.5f, 0.25f },
        { "tint without a weight", "return float4(texel.rgb * tint.rgb * color.g * shade, texel.a); }", 0.f, 0.f },
        { "light", "return float4(texel.rgb * (color.g * shade * tint.rgb + 0.2), texel.a); }", 0.f, 0.f },
        { "paint in place of the texture", "return float4(lerp(texel.rgb, tint.rgb, color.g) * shade, texel.a); }", 0.f, 0.f },
        { "grey tone", "return float4(texel.rgb * lerp(1, dot(tint.rgb, 0.33), color.g) * shade, texel.a); }", 0.f, 0.f },
        { "strength from another constant", "return float4(texel.rgb * lerp(1, tint.rgb * fog.w, color.g) * shade, texel.a); }", 0.f, 0.f } };
      for (const auto& c : mixed) {
        const std::vector<uint32_t> code = compile(head + "float3 shade = saturate(dot(normalize(tex2D(bumps, uv.xy).xyz - 0.5), sun.xyz)) + 0.2;" + c.body, target);
        const DxsoShaderMath math = analyzeShaderMath(ps, DxsoCodeIter(code.data() + 1), true);
        uint64_t weights = 0;
        for (uint32_t reg = 0; reg < math.inputSemantics.size(); ++reg) {
          weights |= uint64_t(math.inputSemantics[reg] == kColor0 ? 15u : 0u) << (reg * 4);
        }
        const DxsoWeightedTint tint = findWeightedTint(math, 0, weights);
        std::cout << target << " mixed colour, " << c.name << ": c" << tint.constant << " times " << tint.gain << " plus " << tint.offset << '\n';
        require((tint.constant == 0) == (c.gain != 0.f) && tint.constant <= 0, "Mixed colour: wrong constant");
        require(tint.constant < 0 || (math.inputSemantics[tint.input] == kColor0 && tint.component == 1), "Mixed colour: wrong weight");
        require(std::abs(tint.gain - c.gain) < 1e-2f && std::abs(tint.offset - c.offset) < 1e-2f, "Mixed colour: wrong strength");
        require(findWeightedTint(math, 0, 0).constant == -1, "Mixed colour: found without a weight");
      }

      // A constant that switches the vertex colour on and off is taken out as the draw sets it.
      const std::vector<uint32_t> code = compile(head + "float3 paint = toggles.x > 0 ? texel.rgb * color.rgb : texel.rgb;"
        "return float4(toggles.y > 0 ? lerp(paint * light, fog.rgb, uv.w) : paint * light, 1); }", target);
      const DxsoShaderMath math = analyzeShaderMath(ps, DxsoCodeIter(code.data() + 1), true);
      const std::vector<uint32_t> choices = constantChoices(math);
      require(choices.size() >= 2, "Constant choices: a switch is missing");
      // Only toggles.x and toggles.y, the first two components of c1, decide them.
      require(choiceConstants(math, choices) == std::vector<uint32_t> { 4, 5 }, "Constant choices: wrong constants");
      const auto useAt = [&](float tinted, float foggy) {
        const auto constants = [&](uint32_t reg) { return reg == 1 ? std::array<float, 4> { tinted, foggy, 0.f, 0.f } : std::array<float, 4> {}; };
        const std::optional<uint64_t> taken = takenChoices(math, choices, constants, [](uint32_t) { return false; });
        require(taken.has_value(), "Constant choices: not evaluated");
        return semantic(math, findVertexColorUse(withChoices(math, choices, *taken), 0).color);
      };
      require(useAt(1.f, 0.f) == kColor0 && useAt(1.f, 1.f) == kColor0, "Constant choices: a tint that is on was missed");
      require(useAt(0.f, 0.f) == kNone && useAt(0.f, 1.f) == kNone, "Constant choices: a tint that is off was taken");
    }

    // A beam of light that grows faint where it is seen edge on. The fade reads the object-to-view matrix, not the clip matrix.
    const std::vector<uint32_t> beamCode = compile(R"(
      float4x4 clip : register(c0); float3x4 objectToView : register(c36); float4 range : register(c40);
      struct Out { float4 position : POSITION; float4 uv : TEXCOORD0; };
      Out main(float4 position : POSITION, float3 normal : NORMAL, float4 uv : TEXCOORD0) {
        Out o; o.position = mul(clip, position); o.uv = float4(uv.xy, 1, o.position.z);
        o.uv.z = saturate((abs(dot(normalize(mul(objectToView, position)), normalize(mul((float3x3) objectToView, normal)))) - range.x) * range.y);
        return o;
      })", "vs_2_0");
    const DxsoShaderMath beam = analyzeShaderMath(DxsoProgramInfo { DxsoProgramType::VertexShader, 0, 2 }, DxsoCodeIter(beamCode.data() + 1), true);
    const std::optional<std::vector<uint32_t>> fadeConstants = outputConstants(beam, int16_t(uint32_t(DxsoUsage::Texcoord) << 4), 2);
    require(fadeConstants.has_value() && !fadeConstants->empty() && fadeConstants->front() / 4 == 36u && fadeConstants->back() / 4 == 40u,
            "Fade constants: wrong registers");
    const std::optional<std::vector<uint32_t>> depthConstants = outputConstants(beam, int16_t(uint32_t(DxsoUsage::Texcoord) << 4), 3);
    require(depthConstants.has_value() && !depthConstants->empty() && depthConstants->back() / 4 < 4u, "Fade constants: the depth reads the clip matrix");

    // A plain surface: its color and opacity come from its vertices alone, behind the fog and the switches of a constant.
    const struct { const char* name; const char* body; int16_t color; int16_t alpha; float opacity; } plain[] = {
      { "halo behind fog", "float4 lit = color * tint; float3 fogged = lerp(lit.rgb, fog.rgb, uv.w);"
        "return float4(lerp(fogged, lit.rgb * (1 - uv.w), toggles.x), lit.a * uv.z); }", kColor0, kColor0, 0.5f },
      { "colour alone", "return float4(color.rgb, tint.a); }", kColor0, kNone, 0.5f },
      { "tint of one light", "return float4(color.rgb * light * tint.rgb, 1); }", kColor0, kNone, 1.f },
      { "constants alone", "return float4(tint.rgb * light, tint.a); }", kNone, kNone, 0.5f } };
    for (const auto& [target, major] : { std::pair("ps_2_a", 2u), std::pair("ps_3_0", 3u) }) {
      for (const auto& c : plain) {
        const std::vector<uint32_t> code = compile(head + c.body, target);
        const DxsoShaderMath math = analyzeShaderMath(DxsoProgramInfo { DxsoProgramType::PixelShader, 0, major }, DxsoCodeIter(code.data() + 1), true);
        const DxsoVertexColorUse use = findVertexColorUse(math, kNoColourSampler);
        const int16_t color = semantic(math, use.color), alpha = semantic(math, use.alpha);
        std::cout << target << " without a texture, " << c.name << ": colour " << color << ", alpha " << alpha << '\n';
        require(color == c.color && alpha == c.alpha, "Vertex colour of a plain surface: wrong answer");
        DxsoKnownInputs known;
        for (auto& lanes : known) {
          lanes.fill(std::numeric_limits<float>::quiet_NaN());
        }
        int vertexAlpha = -1;
        for (uint32_t reg = 0; reg < math.inputSemantics.size(); ++reg) {
          vertexAlpha = (use.alpha >> reg) & 1 ? int(reg) : vertexAlpha;
        }
        const auto constants = [](uint32_t) { return std::array<float, 4> { 0.5f, 0.5f, 0.5f, 0.5f }; };
        const float opacity = constantOpacity(math, kNoColourSampler, vertexAlpha, known, constants, [](uint32_t) { return false; }).value_or(-1.f);
        require(std::abs(opacity - c.opacity) < 1e-4f, "Vertex colour of a plain surface: wrong opacity");
      }
    }

    // The vertex shader's side: a colour handed on unchanged, one made into light, and one that also moves the vertex.
    const auto vertex = [](const char* body, const char* target, uint32_t major) {
      const std::vector<uint32_t> code = compile(std::string(R"(
        float4x4 clip : register(c0); float4 sun : register(c4);
        struct Out { float4 position : POSITION; float4 color : COLOR0; float3 other : TEXCOORD1; };
        Out main(float4 position : POSITION, float3 normal : NORMAL, float4 color : COLOR0, float4 weights : TEXCOORD2) {
          Out o;
      )") + body, target);
      return analyzeShaderMath(DxsoProgramInfo { DxsoProgramType::VertexShader, 0, major }, DxsoCodeIter(code.data() + 1), true);
    };
    for (const auto& [target, major] : { std::pair("vs_2_0", 2u), std::pair("vs_3_0", 3u) }) {
      const auto input = [](const DxsoShaderMath& math, int16_t wanted) {
        return int(std::find(math.inputSemantics.begin(), math.inputSemantics.end(), wanted) - math.inputSemantics.begin());
      };
      const DxsoShaderMath ground = vertex("o.position = mul(clip, position); o.color = weights; o.other = color.rgb; return o; }", target, major);
      const int color = input(ground, kColor0);
      require(copiedInput(ground, kCoordinate1, 0, 3) == color, "Vertex colour copy: the ground's tint was missed");
      require(copiedInput(ground, kColor0, 0, 3) != color, "Vertex colour copy: the ground's weights were taken");
      require((positionInputs(ground) & (1u << color)) == 0, "Vertex colour copy: the position does not read it");

      const DxsoShaderMath lit = vertex("o.position = mul(clip, position); o.color = color * saturate(dot(normal, sun.xyz)); o.other = 0; return o; }",
                                        target, major);
      require(copiedInput(lit, kColor0, 0, 3) == -1, "Vertex colour copy: vertex light was taken");
      require(outputInputs(lit, kColor0, 0, 3) == ((1u << input(lit, kColor0)) | (1u << input(lit, int16_t(uint32_t(DxsoUsage::Normal) << 4)))),
              "Vertex colour copy: wrong inputs of the vertex light");

      require(outputInputs(ground, kCoordinate1, 0, 3) == 1u << color, "Vertex colour source: the ground's tint has another source");
      require((outputInputs(ground, kColor0, 0, 3) & ~(1u << color)) != 0, "Vertex colour source: the ground's weights were taken for colour");

      const DxsoShaderMath grass = vertex("o.position = mul(clip, position + color.a * sun); o.color = color; o.other = 0; return o; }", target, major);
      require(copiedInput(grass, kColor0, 0, 4) == input(grass, kColor0), "Vertex colour copy: the grass colour was missed");
      require((positionInputs(grass) & (1u << input(grass, kColor0))) != 0, "Vertex colour copy: the grass sway was missed");
    }
  }
}

namespace {
  // A model 1 vertex shader is followed like the later ones, with the address register written by mov.
  void testShaderModel1() {
    const DxsoProgramInfo info { DxsoProgramType::VertexShader, 1, 1 };
    const auto constants = [](uint32_t reg) {
      std::array<float, 4> value = {};
      if (reg < 4) { value[reg] = 1.f; }
      if (reg == 9) { value = { 10.f, 20.f, 30.f, 0.f }; }
      if (reg == 10) { value = { -1.f, -1.f, -1.f, 0.f }; }
      return value;
    };
    const std::array<float, 4> points[2] = { { 1.f, 2.f, 3.f, 1.f }, { -4.f, 5.f, 6.f, 1.f } };
    for (const char* position : { "dp4 oPos.x, c0, r0\ndp4 oPos.y, c1, r0\ndp4 oPos.z, c2, r0\ndp4 oPos.w, c3, r0\n", "m4x4 oPos, r0, c0\n" }) {
      // The index 1.9 reads c9, since mov rounds down.
      const std::vector<uint32_t> code = assemble(std::string("vs_1_1\ndef c5, 1.9, 0, 0, 0\ndcl_position v0\nmov a0.x, c5.x\n"
                                                              "add r0, v0, c[a0.x + 8]\n") + position);
      const DxsoShaderMath math = analyzeShaderMath(info, DxsoCodeIter(code.data() + 1), true);
      float placed[2][4];
      require(evaluateClipPositions(math, constants, points, 2, placed), "vs_1_1: the position was not followed");
      require(placed[0][0] == 11.f && placed[0][1] == 22.f && placed[0][2] == 33.f && placed[0][3] == 1.f && placed[1][0] == 6.f,
              "vs_1_1: wrong position");
    }
    const std::vector<uint32_t> pixel = assemble("ps_1_1\ntex t0\nmov r0, t0\n");
    require(!analyzeShaderMath({ DxsoProgramType::PixelShader, 1, 1 }, DxsoCodeIter(pixel.data() + 1), true).supported,
            "ps_1_1: texture stages were followed");
  }
}

namespace {
  // Pixel shaders with branches, loops and every kind of texture read, evaluated against the same thing worked out here.
  void testBranchesAndLoops() {
    using Values = std::array<float, 4>;
    const Values input { 0.2f, 0.4f, 0.6f, 0.5f };
    struct Shader {
      DxsoShaderMath math;
      std::array<Values, 8> c = {};
      explicit Shader(const std::string& source) {
        const std::vector<uint32_t> code = assemble(source);
        math = analyzeShaderMath({ DxsoProgramType::PixelShader, code[0] & 0xff, (code[0] >> 8) & 0xff }, DxsoCodeIter(code.data() + 1), true);
      }
      bool run(const uint32_t* roots, size_t count, float* values, const Values& input) const {
        return math.supported && math.evaluateMany(roots, count, [&](uint32_t reg) { return reg < c.size() ? c[reg] : Values {}; }, values,
                                                   [&](uint32_t, Values& value) { value = input; return true; },
                                                   [](uint32_t reg, Values& value) { value.fill(0.1f * float(reg + 1)); return true; },
                                                   [](uint32_t) { return false; });
      }
      float red(const Values& input) const {
        float value = 0.f;
        require(run(math.outputs[0].data(), 1, &value, input), "Branches and loops: a shader was not evaluated");
        return value;
      }
    };
    const auto close = [](float a, float b) { return std::abs(a - b) < 1e-5f; };

    // Every comparison, below, at and above, with and without a second side.
    const struct { const char* name; bool (*holds)(float, float); } comparisons[] = {
      { "gt", [](float a, float b) { return a > b; } }, { "ge", [](float a, float b) { return a >= b; } },
      { "eq", [](float a, float b) { return a == b; } }, { "ne", [](float a, float b) { return a != b; } },
      { "lt", [](float a, float b) { return a < b; } }, { "le", [](float a, float b) { return a <= b; } } };
    for (const char* target : { "ps_2_x", "ps_3_0" }) {
      const std::string head = std::string(target) + "\n" + (target[3] == '3' ? "dcl_texcoord v0\n" : "dcl t0\n");
      for (const auto& comparison : comparisons) {
        Shader both(head + "mov r0, c2\nif_" + comparison.name + " c1.x, c1.y\nmov r0, c3\nelse\nmov r0, c4\nendif\nmov oC0, r0\n");
        Shader one(head + "mov r0, c2\nif_" + comparison.name + " c1.x, c1.y\nmov r0, c3\nendif\nmov oC0, r0\n");
        for (const float a : { 1.f, 2.f, 3.f }) {
          both.c = one.c = { Values {}, Values { a, 2.f }, Values { 0.2f }, Values { 0.3f }, Values { 0.4f } };
          const bool holds = comparison.holds(a, 2.f);
          require(both.red(input) == (holds ? 0.3f : 0.4f), "Branches: the wrong side of a branch was taken");
          require(one.red(input) == (holds ? 0.3f : 0.2f), "Branches: a branch without a second side is wrong");
        }
      }
    }

    // A loop over a list whose length the game sets, up to the four entries the shader has room for.
    const std::string head = "ps_3_0\ndef c0, 0, 1, 0.5, 0\ndcl_texcoord v0\n";
    const auto loop = [&](const char* rounds, const char* leave) {
      return head + "defi i0, " + rounds + ", 0, 0, 0\nmov r0, c0.x\nmov r1, c0.x\nrep i0\n" + leave +
             "add r1.x, r1.x, c0.y\nmad r0, v0, c0.z, r0\nendrep\nmov oC0, r0\n";
    };
    Shader lights(loop("4", "break_ge r1.x, c5.x\n"));
    require(constantChoices(lights.math).size() >= 4, "Loops: the rounds the game decides are no choices");
    for (uint32_t count = 0; count < 6; ++count) {
      lights.c[5][0] = float(count);
      require(close(lights.red(input), 0.1f * float((std::min)(count, 4u))), "Loops: the wrong number of rounds");
    }
    Shader fixed(loop("4", "break_ge r1.x, c0.y\n"));
    require(close(fixed.red(input), 0.1f) && constantChoices(fixed.math).empty(), "Loops: a counter of the shader's own is a choice");
    Shader nested(head + "defi i0, 2, 0, 0, 0\ndefi i1, 3, 0, 0, 0\nmov r0, c0.x\nrep i0\nmov r1, c0.x\nrep i1\nbreak_ge r1.x, c5.x\n"
                  "add r1.x, r1.x, c0.y\nadd r0, r0, c0.y\nendrep\nadd r0, r0, c0.z\nendrep\nmov oC0, r0\n");
    nested.c[5][0] = 2.f;
    require(close(nested.red(input), 5.f), "Loops: a break left more than its own loop");
    require(!Shader(loop("255", "break_ge r1.x, c5.x\n")).math.supported, "Loops: a loop of 255 rounds was written out");
    require(!Shader(loop("4", "if_ne r1.x, c5.x\nbreak_ge r1.x, c5.x\nendif\n")).math.supported, "Loops: a break inside a branch was followed");

    // Only the side that is taken has to be a number.
    Shader guarded(head + "rcp r1, c1.x\ncmp r0, -c1.x, v0, r1\nmov oC0, r0\n");
    require(guarded.red(input) == input[0], "Select: one over zero on the other side spoiled the result");
    guarded.c[1][0] = 4.f;
    require(guarded.red(input) == 0.25f, "Select: wrong side");

    // Where each kind of texture read looks.
    const struct { const char* read; float scale; } reads[] = {
      { "texld r0, v0, s0\n", 1.f }, { "texldp r0, v0, s0\n", 2.f }, { "texldb r0, v0, s0\n", 1.f }, { "texldl r0, v0, s0\n", 1.f },
      { "texldd r0, v0, s0, c1, c1\n", 1.f } };
    for (const auto& read : reads) {
      Shader shader(head + "dcl_2d s0\n" + read.read + "mov oC0, r0\n");
      float at[2] = {};
      require(shader.math.supported && shader.math.nodes[shader.math.outputs[0][0]].op == DxsoMathOp::Texture &&
              shader.run(shader.math.nodes[shader.math.outputs[0][0]].args.data(), 2, at, input), "Texture reads: one was not followed");
      require(close(at[0], input[0] * read.scale) && close(at[1], input[1] * read.scale), "Texture reads: a wrong coordinate");
    }
  }

  // Normal maps in shaders that only the evaluated values can follow.
  void testRolesInLoops() {
    const auto roles = [](const std::string& body) {
      const std::vector<uint32_t> code = assemble("ps_3_0\ndef c0, -0.5, 0, 1, 0.5\ndefi i0, 2, 0, 0, 0\ndcl_texcoord v0\ndcl_texcoord1 v1.xyz\n"
                                                  "dcl_2d s0\ndcl_2d s1\n" + body + "mov oC0, r0\n");
      return analyzeSamplerRoles({ DxsoProgramType::PixelShader, 0, 3 }, DxsoCodeIter(code.data() + 1));
    };
    // The paint in s0, and s1 turned towards two lights in a loop, or read as a colour and as a height.
    const std::string lit = "mov r3, c0.y\nmov r4.x, c0.y\nrep i0\nbreak_ge r4.x, c5.x\nadd r4.x, r4.x, c0.z\n"
                            "dp3_sat r2.w, r1, v1\nmad r3.xyz, r2.w, c6, r3\nendrep\n";
    const std::string unpack = "add r1.xyz, r1, c0.x\nadd r1.xyz, r1, r1\n";
    const DxsoSamplerRoles bumps = roles("texld r1, v0, s1\n" + unpack + "nrm r2.xyz, r1\nmov r1.xyz, r2\n" + lit + "texld r0, v0, s0\nmul r0.xyz, r0, r3\n");
    require(bumps.analyzed && bumps.normalMask == 0x2u && bumps.colorMask == 0x1u, "Roles: a normal map lit in a loop was missed");
    const DxsoSamplerRoles projected = roles("texldp r1, v0, s1\n" + unpack + "if_lt c5.x, c5.y\ndp3_sat r3, r1, v1\nelse\nmov r3, c0.z\nendif\n"
                                             "texld r0, v0, s0\nmul r0.xyz, r0, r3\n");
    require(projected.analyzed && projected.normalMask == 0x2u && projected.colorMask == 0x1u, "Roles: a normal map lit in a branch was missed");
    const DxsoSamplerRoles paints = roles("texld r1, v0, s1\nif_lt c5.x, c5.y\nmov r1, c0.z\nendif\ntexld r0, v0, s0\nmul r0.xyz, r0, r1\n");
    require(paints.analyzed && paints.normalMask == 0u && paints.colorMask == 0x3u, "Roles: a second paint was taken for a normal map");
    const DxsoSamplerRoles grey = roles("texld r1, v0, s1\nif_lt c5.x, c5.y\nmov r1, c0.z\nendif\ndp3 r2, r1, c6\ntexld r0, v0, s0\nmul r0.xyz, r0, r2\n");
    require(grey.analyzed && grey.normalMask == 0u, "Roles: the grey tone of a texture that is not centred was taken for a normal map");
  }
}

namespace {
  // The opacity a draw's constants give a whole surface.
  void testConstantOpacity() {
    const std::string head = R"(
      sampler2D paint : register(s0); sampler2D second : register(s1); float4 tint : register(c0); float4 fade : register(c1);
      float4 main(float4 uv : TEXCOORD0, float4 color : COLOR0, float3 other : TEXCOORD1) : COLOR0 {
        float4 texel = tex2D(paint, uv.xy);
    )";
    constexpr float kNone = -1.f;
    const struct { const char* name; const char* body; bool vertexAlpha; float opacity; } cases[] = {
      { "dust: texture, vertex and constant", "return float4(texel.rgb, texel.a * color.a * tint.a * other.z); }", true, 0.05f },
      { "fading object", "return float4(texel.rgb * color.rgb, texel.a * tint.a); }", false, 0.05f },
      { "two constants", "return float4(texel.rgb, texel.a * tint.a * fade.x); }", false, 0.025f },
      { "fade by distance", "return float4(texel.rgb, texel.a * tint.a * (1 - other.x)); }", false, 0.05f },
      { "second texture's alpha", "return float4(texel.rgb, texel.a * tint.a * tex2D(second, uv.xy).a); }", false, 0.05f },
      { "no constant", "return texel; }", false, 1.f },
      { "vertex alpha that is added", "return float4(texel.rgb, texel.a * tint.a + color.a); }", false, kNone },
      { "constant alone", "return float4(texel.rgb, tint.a); }", false, kNone } };
    const auto constants = [](uint32_t reg) {
      return reg == 0 ? std::array<float, 4> { 1.f, 0.9f, 0.8f, 0.05f } : reg == 1 ? std::array<float, 4> { 0.5f, 0.f, 0.f, 0.f } : std::array<float, 4> {};
    };
    const auto bools = [](uint32_t) { return false; };
    const std::vector<uint32_t> vertexCode = compile(R"(
      float4x4 clip : register(c0);
      struct Out { float4 position : POSITION; float4 color : COLOR0; float4 uv : TEXCOORD0; float3 other : TEXCOORD1; };
      Out main(float4 position : POSITION, float4 color : COLOR0, float4 uv : TEXCOORD0) {
        Out o; o.position = mul(clip, position); o.color = color; o.uv = uv; o.other = float3(uv.x, 0.25, 1); return o;
      })", "vs_2_0");
    const DxsoShaderMath vertexMath = analyzeShaderMath(DxsoProgramInfo { DxsoProgramType::VertexShader, 0, 2 }, DxsoCodeIter(vertexCode.data() + 1), true);
    // The same shader with its constant outputs written as an input times zero plus the constant, as Microsoft's compiler does.
    const std::vector<uint32_t> productCode = assemble(R"(vs_2_0
      def c4, 1, 0, 0.25, 0
      dcl_position v0
      dcl_color v1
      dcl_texcoord v2
      dp4 oPos.x, v0, c0
      dp4 oPos.y, v0, c1
      dp4 oPos.z, v0, c2
      dp4 oPos.w, v0, c3
      mov oD0, v1
      mov oT0, v2
      mad oT1.xyz, v2.x, c4.xyyw, c4.yzxw)");
    const DxsoShaderMath productMath = analyzeShaderMath(DxsoProgramInfo { DxsoProgramType::VertexShader, 0, 2 }, DxsoCodeIter(productCode.data() + 1), true);
    for (const auto& [target, major] : { std::pair("ps_2_a", 2u), std::pair("ps_3_0", 3u) }) {
      for (const auto& c : cases) {
        const std::vector<uint32_t> code = compile(head + c.body, target);
        const DxsoShaderMath math = analyzeShaderMath(DxsoProgramInfo { DxsoProgramType::PixelShader, 0, major }, DxsoCodeIter(code.data() + 1), true);
        const auto input = [&](DxsoUsage usage, uint32_t index) {
          const auto found = std::find(math.inputSemantics.begin(), math.inputSemantics.end(), int16_t((uint32_t(usage) << 4) | index));
          return found == math.inputSemantics.end() ? -1 : int(found - math.inputSemantics.begin());
        };
        const DxsoVertexColorUse use = findVertexColorUse(math, 0);
        require(use.evaluated && (use.alpha != 0) == c.vertexAlpha, "Constant opacity: wrong vertex alpha");
        const int vertexAlpha = c.vertexAlpha ? input(DxsoUsage::Color, 0) : -1;
        const DxsoKnownInputs known = literalInputs(math, vertexMath);
        if (const int other = input(DxsoUsage::Texcoord, 1); other >= 0) {
          require(known[other][2] == 1.f && std::isnan(known[other][0]), "Constant opacity: wrong literal inputs");
          const std::array<float, 4> product = literalInputs(math, productMath)[other];
          require(product[1] == 0.25f && product[2] == 1.f && std::isnan(product[0]), "Constant opacity: a product with zero hides a literal");
        }
        const std::optional<std::vector<uint32_t>> read = alphaConstants(math);
        require(read.has_value() && std::is_sorted(read->begin(), read->end()), "Constant opacity: the constants were not found");
        const bool readsTint = std::string(c.body).find("tint.a") != std::string::npos;
        // The tint is c0, and only its alpha counts.
        require((std::find(read->begin(), read->end(), 3u) != read->end()) == readsTint, "Constant opacity: wrong constants");
        require(std::none_of(read->begin(), read->end(), [](uint32_t constant) { return constant < 3; }), "Constant opacity: the tint's colour counts");
        const float opacity = constantOpacity(math, 0, vertexAlpha, known, constants, bools).value_or(kNone);
        std::cout << target << ' ' << c.name << ": opacity " << opacity << '\n';
        require(std::abs(opacity - c.opacity) < 1e-4f, "Constant opacity: wrong answer");
      }
    }
  }
}

namespace {
  // An opacity the shader multiplies into its colour, because the blend that adds the sprite ignores the output alpha.
  void testColourOpacity() {
    const std::string head = R"(
      sampler2D paint : register(s0); sampler2D second : register(s1); float4 tint : register(c0);
      float4 main(float4 uv : TEXCOORD0, float4 color : COLOR0) : COLOR0 {
        float4 texel = tex2D(paint, uv.xy);
        float4 whole = texel * color * tint;
    )";
    const struct { const char* name; const char* body; bool found; bool vertexAlpha; } cases[] = {
      { "fire: faded by its own alpha", "return float4(whole.rgb * (1 - uv.w) * (whole.a * uv.z), 1); }", true, true },
      { "the alpha before the fog", "return float4(whole.rgb * (texel.a * tint.a) * (1 - uv.w), 1); }", true, false },
      { "the alpha goes out too", "return float4(whole.rgb * whole.a, whole.a); }", false, false },
      { "colour alone", "return float4(whole.rgb, 1); }", false, false },
      { "another texture's alpha", "return float4(whole.rgb * tex2D(second, uv.xy).a, 1); }", false, false },
      { "something is added", "return float4(whole.rgb * texel.a + tint.rgb, 1); }", false, false } };
    const auto constants = [](uint32_t reg) { return reg == 0 ? std::array<float, 4> { 1.f, 0.9f, 0.8f, 0.05f } : std::array<float, 4> {}; };
    const auto bools = [](uint32_t) { return false; };
    DxsoKnownInputs known;
    for (auto& lanes : known) {
      lanes.fill(std::numeric_limits<float>::quiet_NaN());
    }
    for (const auto& [target, major] : { std::pair("ps_2_a", 2u), std::pair("ps_3_0", 3u) }) {
      for (const auto& c : cases) {
        const std::vector<uint32_t> code = compile(head + c.body, target);
        for (const bool keepsAlpha : { false, true }) {
          DxsoShaderMath math = analyzeShaderMath(DxsoProgramInfo { DxsoProgramType::PixelShader, 0, major }, DxsoCodeIter(code.data() + 1), true);
          const uint32_t before = math.outputs[0][3];
          const bool found = takeColourOpacity(math, 0, keepsAlpha);
          std::cout << target << " opacity in the colour, " << c.name << ": " << found << '\n';
          require(found == c.found && (found || math.outputs[0][3] == before), "Colour opacity: wrong answer");
          if (!found) {
            continue;
          }
          const DxsoVertexColorUse use = findVertexColorUse(math, 0);
          require(use.evaluated && use.color != 0 && (use.alpha != 0) == c.vertexAlpha, "Colour opacity: wrong vertex colour");
          int vertexAlpha = -1;
          for (uint32_t reg = 0; reg < math.inputSemantics.size(); ++reg) {
            vertexAlpha = (use.alpha >> reg) & 1 ? int(reg) : vertexAlpha;
          }
          const float opacity = constantOpacity(math, 0, vertexAlpha, known, constants, bools).value_or(-1.f);
          require(std::abs(opacity - 0.05f) < 1e-4f, "Colour opacity: the constants' opacity is missed");
        }
      }
    }
  }
}

namespace {
  // Every way of centring a normal map's texel counts, and one that ends up as a colour does not.
  void testUnpackedNormals() {
    const char* head = "ps_2_0\ndef c0, -0.5, 2, -1, 0.5\ndcl t0.xy\ndcl t1.xyz\ndcl v0\ndcl_2d s0\ndcl_2d s1\ndcl_2d s2\n"
                       "texld r0, t0, s0\ntexld r1, t0, s1\n";
    const char* light = "nrm r2.xyz, r1\ndp3_sat r2.x, r2, t1\nmul r0.xyz, r0, r2.x\nmov oC0, r0\n";
    const struct { const char* name; const char* body; uint32_t normals; } cases[] = {
      { "2x - 1", "mad r1.xyz, r1, c0.y, c0.z\n", 2 },
      { "x - 0.5, doubled", "add r1.xyz, r1, c0.x\nadd r1.xyz, r1, r1\n", 2 },
      { "x - 0.5", "add r1.xyz, r1, c0.x\n", 2 },
      { "2x, then - 1", "add r1.xyz, r1, r1\nadd r1.xyz, r1, c0.z\n", 2 },
      { "x - (1 - x)", "mad r1.xyz, r1, c0.y, -c0.w\nadd r1.xyz, r1, c0.x\n", 2 },
      { "two maps mixed by weights", "texld r3, t0, s2\nadd r3.xyz, r3, c0.x\nmul r3.xyz, r3, v0.y\nadd r3.xyz, r3, r3\n"
                                     "add r1.xyz, r1, c0.x\nmul r1.xyz, r1, v0.x\nmad r1.xyz, r1, c0.y, r3\n", 6 },
      { "two levels of detail of one map", "texld r3, t0, s2\nlrp r1.xyz, c1.x, r1, r3\nadd r1.xyz, r1, c0.x\nadd r1.xyz, r1, r1\n", 6 },
      { "read as it is", "", 0 },
      { "darkened", "add r1.xyz, r1, c0.z\n", 0 },
      { "clamped", "add_sat r1.xyz, r1, c0.x\nmul r1.xyz, r1, c0.y\n", 0 } };
    const DxsoProgramInfo ps { DxsoProgramType::PixelShader, 0, 2 };
    for (const auto& c : cases) {
      const auto code = assemble((std::string(head) + c.body + light).c_str());
      const DxsoSamplerRoles roles = analyzeSamplerRoles(ps, DxsoCodeIter(code.data() + 1));
      std::cout << "unpacked normals, " << c.name << ": " << roles.normalMask << ", colours " << roles.colorMask << '\n';
      require(roles.analyzed && roles.normalMask == c.normals && roles.colorMask == 1, "Unpacked normals: wrong roles");
    }
    const auto contrast = assemble((std::string(head) + "add r0.xyz, r0, c0.x\nmul r0.xyz, r0, c1.x\nadd r0.xyz, r0, c0.w\nmov r0.w, c0.w\nmov oC0, r0\n").c_str());
    const DxsoSamplerRoles roles = analyzeSamplerRoles(ps, DxsoCodeIter(contrast.data() + 1));
    require(roles.normalMask == 0 && roles.colorMask == 1, "Unpacked normals: a colour's contrast was taken for a normal map");
  }
}

int main(int argc, char** argv) {
  try {
    testShadowClipPosition();
    testGeneratedNormals();
    testGeneratedNormalsOfTiles();
    testBumpDirections();
    testTurnedLight();
    testVertexColorUse();
    testConstantOpacity();
    testColourOpacity();
    testShaderModel1();
    testBranchesAndLoops();
    testRolesInLoops();
    testUnpackedNormals();
    require(argc >= 2, "Pass the lab pixel shader source");
    const std::string source = read(argv[1]);
    const DxsoProgramInfo ps { DxsoProgramType::PixelShader,0,3 };
    for (int effect : { 8,9,10 }) {
      const std::string number = std::to_string(effect);
      D3D_SHADER_MACRO macros[] { { "EFFECT_CASE",number.c_str() },{ nullptr,nullptr } };
      auto code = compile(source,"ps_3_0",macros);
      const auto base = analyzeBaseColor(ps,DxsoCodeIter(code.data() + 1),true);
      std::cout << "effect " << effect << " valid=" << base.valid << " sampler=" << base.sampler
                << " tint=" << base.constant << " vertexColor=" << base.vertexColor << " gain=" << base.gain << '\n';
      if (!base.valid) {
        auto disassemble = reinterpret_cast<pD3DDisassemble>(GetProcAddress(GetModuleHandleW(L"d3dcompiler_47.dll"),"D3DDisassemble"));
        ComPtr<ID3DBlob> assembly;
        if (disassemble && SUCCEEDED(disassemble(code.data(),code.size() * 4,0,nullptr,&assembly))) {
          std::cerr << static_cast<const char*>(assembly->GetBufferPointer());
        }
      }
      require(base.valid && base.sampler == 0 && base.constant == 0 && base.vertexColor && base.gain == 1,
        "Lit material lost its texture, tint or vertex color");
      require(!analyzeBaseColor(ps,DxsoCodeIter(code.data() + 1)).valid, "Opt-out material behavior changed");
    }
    {
      // A G-buffer pass writes its textured diffuse to the primary target and a uniform light direction to the
      // secondary target. The textured primary output is the material.
      const auto gbuffer = assemble(
        "ps_2_0\n"
        "def c2, 0, 0, 0, 0\n"
        "dcl v0\n"
        "dcl_pp t0.xy\n"
        "dcl_pp t1.x\n"
        "dcl_2d s0\n"
        "dcl_2d s1\n"
        "texld_pp r0, t0, s1\n"
        "mad_pp r0, r0.w, v0.w, -c0.w\n"
        "texkill r0\n"
        "texld_pp r0, t0, s0\n"
        "mul_pp r0.xyz, r0, v0\n"
        "mov_pp r0.w, c2.x\n"
        "mov_pp oC0, r0\n"
        "mov_pp r0.xyz, c1\n"
        "mov_pp r0.w, t1.x\n"
        "mov_pp oC1, r0\n");
      const DxsoProgramInfo ps2 { DxsoProgramType::PixelShader,0,2 };
      const auto base = analyzeBaseColor(ps2,DxsoCodeIter(gbuffer.data() + 1));
      require(base.valid && base.sampler == 0 && base.constant < 0 && base.vertexColor,
        "G-buffer secondary target replaced the textured primary material");

      // Without a texture in the primary output, a constant secondary target still supplies the unlit tint.
      const auto tint = assemble(
        "ps_2_0\n"
        "dcl t0.xy\n"
        "dcl_2d s0\n"
        "texld r0, t0, s0\n"
        "dp3 r1, r0, c2\n"
        "mov oC0, r1\n"
        "mov oC1, c1\n");
      const auto tintBase = analyzeBaseColor(ps2,DxsoCodeIter(tint.data() + 1));
      require(tintBase.valid && tintBase.sampler < 0 && tintBase.constant == 1,
        "Secondary-target tint recovery changed");

      // An additive reflection layer: cube map times a mask's alpha. The mask is not a surface color.
      const auto reflection = assemble(
        "ps_2_0\n"
        "def c1, 2, -1, 1, 0\n"
        "dcl v0\n"
        "dcl_pp t0.xy\n"
        "dcl_pp t1.xyz\n"
        "dcl_pp t2.xyz\n"
        "dcl_pp t3.xyz\n"
        "dcl_pp t4.xyz\n"
        "dcl_cube s0\n"
        "dcl_2d s1\n"
        "dcl_2d s2\n"
        "texld_pp r0, t0, s1\n"
        "mad_pp r0.yz, r0, c1.x, c1.y\n"
        "mad_pp r0.x, r0.w, c1.x, c1.y\n"
        "dp3_pp r1.x, r0, t1\n"
        "dp3_pp r1.y, r0, t2\n"
        "dp3_pp r1.z, r0, t3\n"
        "dp3_pp r1.w, t4, r1\n"
        "add_pp r1.w, r1.w, r1.w\n"
        "mad_pp r0.xyz, r1, -r1.w, t4\n"
        "nrm_pp r2.xyz, r1\n"
        "texld_pp r0, r0, s0\n"
        "texld_pp r1, t0, s2\n"
        "mul_pp r0, r0, r1.w\n"
        "nrm_pp r1.xyz, t4\n"
        "dp3_sat_pp r1.x, -r1, r2\n"
        "add_pp r1.x, -r1.x, c1.z\n"
        "pow_pp r2.x, r1.x, c0.z\n"
        "mad_sat_pp r1.x, c0.x, r2.x, c0.y\n"
        "mul_sat_pp r0, r0, r1.x\n"
        "mul_pp r0, r0, v0\n"
        "mov_pp oC0, r0\n");
      const auto reflectionRoles = analyzeSamplerRoles(ps2,DxsoCodeIter(reflection.data() + 1));
      require(reflectionRoles.analyzed && reflectionRoles.colorMask == 1u,
        "A mask's replicated alpha or a normal map was taken as a surface color");

      // A per-light pass: light color times N.L from a normal map, a shadow mask's red channel and the normal map's
      // gloss alpha. None of its textures is a surface color.
      const auto lightPass = assemble(
        "ps_2_0\n"
        "def c0, -0.5, 0.2, 0.5, 0\n"
        "dcl t0.xy\n"
        "dcl t1.xyz\n"
        "dcl t6\n"
        "dcl_2d s0\n"
        "dcl_2d s5\n"
        "texld r0, t0, s0\n"
        "add r0.xyz, r0, c0.x\n"
        "add r2.xyz, r0, r0\n"
        "nrm r0.xyz, r2\n"
        "nrm r1.xyz, t1\n"
        "dp3_sat r1.w, r0, r1\n"
        "mul r1.w, r1.w, r0.w\n"
        "texld r3, t6, s5\n"
        "mul r1.w, r1.w, r3.x\n"
        "mul r2.xyz, r1.w, c2\n"
        "mov r2.w, c0.w\n"
        "mov oC0, r2\n");
      const auto lightRoles = analyzeSamplerRoles(ps2,DxsoCodeIter(lightPass.data() + 1));
      require(lightRoles.analyzed && lightRoles.colorMask == 0,
        "A light pass's normal map or shadow mask was taken as a surface color");

      // A plain textured surface keeps its color sampler.
      const auto surface = assemble(
        "ps_2_0\n"
        "dcl v0\n"
        "dcl t0.xy\n"
        "dcl_2d s0\n"
        "texld r0, t0, s0\n"
        "mul r0, r0, v0\n"
        "mov oC0, r0\n");
      const auto surfaceRoles = analyzeSamplerRoles(ps2,DxsoCodeIter(surface.data() + 1));
      require(surfaceRoles.analyzed && surfaceRoles.colorMask == 1u, "A textured surface lost its color sampler");
    }
    D3D_SHADER_MACRO macros[] { { "EFFECT_CASE","11" },{ nullptr,nullptr } };
    auto code = compile(source,"ps_3_0",macros);
    auto math = analyzeShaderMath(ps,DxsoCodeIter(code.data() + 1));
    std::array<float,3> color;
    int sampler = -1;
    std::string reason;
    const auto constants = [](uint32_t reg) {
      return reg == 0 ? std::array<float,4> { 1,.65f,.26f,.2f }
        : reg == 1 ? std::array<float,4> { .75f,0,0,0 } : std::array<float,4> {};
    };
    require(math.emission(constants,color,sampler,reason), reason.c_str());
    float expected = 1.8f;
    require(sampler == 0 && std::abs(color[0] - expected) < 1e-4f && std::abs(color[1] - expected * .65f) < 1e-4f,
      "Emission failed to reproduce animated shader arithmetic");
    for (float time : { 0.f,2.f,5.f }) {
      const auto animatedConstants = [&](uint32_t reg) {
        if (reg == 1) { return std::array<float,4> { time,0,0,0 }; }
        if (reg == 2) { return std::array<float,4> { 1,0,0,0 }; }
        return constants(reg);
      };
      require(math.emission(animatedConstants,color,sampler,reason), reason.c_str());
      const float dimming = .5f + .5f * std::sin(time * .9f + .2f * 23);
      const float brightness = (1 - .07f * dimming) * 1.8f;
      const float warmth = 1 - .06f * dimming;
      const float tint[] { 1,.65f,.26f };
      for (int lane = 0; lane < 3; ++lane) {
        const float expectedColor = tint[lane] * brightness * std::pow(warmth,float(lane));
        require(std::abs(color[lane] - expectedColor) < 2e-4f, "Emissive filament twinkle changed shader math or base hue");
      }
    }
    std::string uniform = "float4 a:register(c7); float4 main():COLOR0 { return a * 2; }";
    code = compile(uniform,"ps_3_0");
    math = analyzeShaderMath(ps,DxsoCodeIter(code.data() + 1));
    require(math.emission([](uint32_t) { return std::array<float,4> { 2,1,.5f,1 }; },color,sampler,reason)
      && sampler == -1 && color[0] == 4, "Untextured HDR emission was lost");
    std::string varying = "float4 main(float4 c:COLOR0):COLOR0 { return c; }";
    code = compile(varying,"ps_3_0");
    math = analyzeShaderMath(ps,DxsoCodeIter(code.data() + 1));
    require(!math.emission(constants,color,sampler,reason), "Varying output was silently baked as uniform emission");
    for (const char* unsupported : {
      "sampler2D s:register(s0); float4 main(float2 u:TEXCOORD0):COLOR0 { return tex2D(s,u*2); }",
      "sampler2D s:register(s0); float4 main(float4 u:TEXCOORD0):COLOR0 { return tex2Dproj(s,u); }",
      "sampler2D s:register(s0); float4 main(float2 u:TEXCOORD0):COLOR0 { return tex2D(s,u).bgra; }",
      "sampler2D s:register(s0); sampler2D t:register(s1); float4 main(float2 u:TEXCOORD0):COLOR0 { return tex2D(s,u)+tex2D(t,u); }",
      "sampler2D s:register(s0); float4 main(float2 u:TEXCOORD0):COLOR0 { float4 c=tex2D(s,u); clip(c.a-.5); return c; }" }) {
      code = compile(unsupported,"ps_3_0");
      math = analyzeShaderMath(ps,DxsoCodeIter(code.data() + 1));
      require(!math.emission(constants,color,sampler,reason), "Unsupported texture/discard math was silently approximated");
    }
    code = compile(uniform,"ps_3_0");
    math = analyzeShaderMath(ps,DxsoCodeIter(code.data() + 1));
    require(!math.emission([](uint32_t) { return std::array<float,4> { INFINITY,1,1,1 }; },color,sampler,reason),
      "Nonfinite emission was accepted");
    require(argc >= 3, "Pass the lab vertex shader source");
    auto vertexSource = read(argv[2]);
    D3D_SHADER_MACRO vertexMacros[] { { "VERTEX_LIGHTS","1" },{ nullptr,nullptr } };
    code = compile(vertexSource,"vs_3_0",vertexMacros);
    const DxsoProgramInfo vs { DxsoProgramType::VertexShader,0,3 };
    math = analyzeShaderMath(vs,DxsoCodeIter(code.data() + 1));
    std::cout << "vertex point lights=" << math.pointLights.size() << " inputColor=" << math.unlitColorInput << '\n';
    if (math.pointLights.size() != 4) {
      auto disassemble = reinterpret_cast<pD3DDisassemble>(GetProcAddress(GetModuleHandleW(L"d3dcompiler_47.dll"),"D3DDisassemble"));
      ComPtr<ID3DBlob> assembly;
      if (disassemble && SUCCEEDED(disassemble(code.data(),code.size() * 4,0,nullptr,&assembly))) {
        std::cerr << static_cast<const char*>(assembly->GetBufferPointer());
      }
    }
    require(math.pointLights.size() == 4 && math.unlitColorInput >= 0, "Vertex Lambert lights were not recovered from instructions");
    const auto vertexConstants = [](uint32_t reg) {
      if (reg >= 112 && reg < 116) { return std::array<float,4> { float(reg - 112),2,3,.25f }; }
      if (reg >= 116 && reg < 120) { return std::array<float,4> { .8f,.4f,.1f,1 }; }
      std::array<float,4> value = {};
      if (reg < 16) { value[reg % 4] = 1; }
      return value;
    };
    for (const auto& light : math.pointLights) {
      float values[7];
      uint32_t roots[] { light.position[0],light.position[1],light.position[2],light.color[0],light.color[1],light.color[2],light.inverseRangeSquared };
      require(math.evaluateMany(roots,7,vertexConstants,values), "Vertex light parameters were not uniform expressions");
      require(values[1] == 2 && values[2] == 3 && values[3] == .8f && values[4] == .4f && values[6] == .25f,
        "Vertex point-light position, tint or squared range changed");
      for (float time : { 0.f,2.f,5.f }) {
        const auto animatedVertexConstants = [&](uint32_t reg) {
          if (reg == 96) { return std::array<float,4> { time,0,0,0 }; }
          if (reg == 120) { return std::array<float,4> { 1,0,0,0 }; }
          return vertexConstants(reg);
        };
        require(math.evaluateMany(roots,7,animatedVertexConstants,values), "Animated vertex light RGB could not be evaluated");
        const float dimming = .5f + .5f * std::sin(time * .9f + 23);
        const float brightness = 1 - .07f * dimming;
        const float warmth = 1 - .06f * dimming;
        const float tint[] { .8f,.4f,.1f };
        for (int lane = 0; lane < 3; ++lane) {
          const float expectedColor = tint[lane] * brightness * std::pow(warmth,float(lane));
          require(std::abs(values[3 + lane] - expectedColor) < 2e-4f, "Analytic filament twinkle changed shader math or base hue");
        }
      }
    }
    D3D_SHADER_MACRO unlitVertexMacros[] { { "VERTEX_LIGHTS","0" },{ nullptr,nullptr } };
    code = compile(vertexSource,"vs_3_0",unlitVertexMacros);
    math = analyzeShaderMath(vs,DxsoCodeIter(code.data() + 1));
    require(math.pointLights.empty() && math.unlitColorInput < 0, "Unlit vertex color invented a point light");
    std::string unsupportedFalloff = vertexSource;
    const std::string attenuationTerm = "attenuation * diffuse";
    const size_t attenuationOffset = unsupportedFalloff.find(attenuationTerm);
    require(attenuationOffset != std::string::npos, "Vertex falloff fixture changed");
    unsupportedFalloff.replace(attenuationOffset,attenuationTerm.size(),"attenuation * attenuation * diffuse");
    code = compile(unsupportedFalloff,"vs_3_0",vertexMacros);
    math = analyzeShaderMath(vs,DxsoCodeIter(code.data() + 1));
    require(math.pointLights.empty(), "Different vertex falloff was silently imported as the supported model");
    const std::string packed = R"(
vs_3_0
def c31, 1, 0, 0, 0
dcl_position v0
dcl_normal v1
dcl_position o0
dcl_color1 o1
add r0, -v0.x, c5
add r1, -v0.y, c7
add r2, -v0.z, c9
mul r3, r0, r0
mad r3, r1, r1, r3
mad r3, r2, r2, r3
rsq r4.x, r3.x
rsq r4.y, r3.y
rsq r4.z, r3.z
rsq r4.w, r3.w
mul r5, r3, r4
mul r6, r0, v1.x
mad r6, r1, v1.y, r6
mad r6, r2, v1.z, r6
mul r6, r6, r4
mov r7, c11
mad_sat r6, r6, r7, c12
mov r7, c14
mad_sat r5, r5, r7, c15
mul r5, r5, r5
mul r6, r6, r5
dp4 o1.x, r6, c17
dp4 o1.y, r6, c19
dp4 o1.z, r6, c21
mov o1.w, c31.y
mov o0, v0
)";
    for (int relocation : { 0,64 }) {
      std::string fixture = packed;
      if (relocation) {
        for (int reg = 175; reg >= 0; --reg) {
          fixture = std::regex_replace(fixture,std::regex("\\bc" + std::to_string(reg) + "\\b"),"c" + std::to_string(reg + relocation));
        }
      }
      code = assemble(fixture);
      math = analyzeShaderMath(vs,DxsoCodeIter(code.data() + 1));
      require(math.pointLights.size() == 4 && math.lightColorSemantic == 1 && math.unlitColorInput < 0,
        "Packed COLOR1 lights depended on register layout or replaced material COLOR0");
      const auto packedConstants = [&](uint32_t reg) {
        int sourceReg = int(reg) - relocation;
        std::array<float,4> values {};
        for (int i = 0; i < 4; ++i) {
          values[i] = sourceReg == 5 ? 10.f + i : sourceReg == 7 ? 20.f + i : sourceReg == 9 ? 30.f + i
            : sourceReg == 11 || sourceReg == 12 ? .5f : sourceReg == 14 ? -.125f : sourceReg == 15 ? 1.f
            : sourceReg == 17 ? .1f * (i + 1) : sourceReg == 19 ? .1f * (i + 2) : sourceReg == 21 ? .1f * (i + 3) : 0.f;
        }
        return values;
      };
      for (const auto& light : math.pointLights) {
        uint32_t roots[] { light.position[0],light.position[1],light.position[2],light.color[0],light.color[1],light.color[2],
          light.falloffOffset,light.falloffSlope,light.wrapScale,light.wrapBias };
        float values[10];
        require(math.evaluateMany(roots,10,packedConstants,values),"Packed light fields were not uniform expressions");
        std::sort(values,values + 3);
        int lane = int(values[0]) - 10;
        require(lane >= 0 && lane < 4 && values[1] == 20 + lane && values[2] == 30 + lane
          && std::abs(values[3] - .1f * (lane + 1)) < 1e-5f && std::abs(values[4] - .1f * (lane + 2)) < 1e-5f
          && std::abs(values[5] - .1f * (lane + 3)) < 1e-5f
          && -values[6] / values[7] == 8 && values[8] == .5f && values[9] == .5f,
          "Packed positions, colors, distance range or wrap coefficients crossed light lanes");
      }
    }
    std::string invalidPacked = packed;
    invalidPacked.replace(invalidPacked.find("mul r5, r5, r5"),14,"mul r5, r5, c15");
    code = assemble(invalidPacked);
    math = analyzeShaderMath(vs,DxsoCodeIter(code.data() + 1));
    require(math.pointLights.empty(),"Unsupported packed attenuation was silently accepted");

    // Four lights per pixel: the world position and normal arrive in texcoords, and each color channel is a dot
    // product of the light weights with one constant row.
    const std::string pixelLights = R"(
ps_3_0
def c67, 0.5, 1, 0, 0
dcl_texcoord v0.xy
dcl_texcoord5 v1.xyz
dcl_texcoord6 v2.xyz
dcl_2d s1
add r0, c3, -v2.y
mul r1, r0, v1.y
mul r0, r0, r0
add r2, c2, -v2.x
mad r1, r2, v1.x, r1
mad r0, r2, r2, r0
add r2, c4, -v2.z
mad r1, r2, v1.z, r1
mad r0, r2, r2, r0
rsq r2.x, r0.x
rsq r2.y, r0.y
rsq r2.z, r0.z
rsq r2.w, r0.w
mul r0, r0, r2
mul r1, r1, r2
mov r2, c16
mad_sat r1, r1, r2, c17
mov r2, c1
mad_sat r0, r2, r0, c0
mul r0, r0, r0
mul r0, r0, r1
dp4 r1.x, r0, c25
dp4 r1.y, r0, c26
dp4 r1.z, r0, c27
add r0.xyz, r1, c5
texld r1, v0, s1
mul r1.xyz, r1, c56
mul r0.xyz, r0, r1
max oC0.xyz, r0, c67.z
mov oC0.w, c67.y
)";
    code = assemble(pixelLights);
    math = analyzeShaderMath(ps,DxsoCodeIter(code.data() + 1));
    std::cout << "pixel point lights=" << math.pointLights.size() << '\n';
    require(math.pointLights.size() == 4, "Per-pixel lights were not recovered");
    require(math.inputSemantics[2] == ((int(DxsoUsage::Texcoord) << 4) | 6), "Pixel shader input semantics were not recorded");
    const auto pixelConstants = [](uint32_t reg) {
      std::array<float,4> values {};
      for (int i = 0; i < 4; ++i) {
        values[i] = reg == 2 ? 10.f + i : reg == 3 ? 20.f + i : reg == 4 ? 30.f + i : reg == 0 ? 1.f : reg == 1 ? -.125f
          : reg == 16 || reg == 17 ? .5f : reg == 25 ? .1f * (i + 1) : reg == 26 ? .1f * (i + 2) : reg == 27 ? .1f * (i + 3) : 0.f;
      }
      return values;
    };
    for (const auto& light : math.pointLights) {
      for (int lane = 0; lane < 3; ++lane) {
        const auto& constant = math.nodes[light.position[lane]];
        const auto& surface = math.nodes[light.surfacePosition[lane]];
        require(constant.op == DxsoMathOp::Constant && surface.op == DxsoMathOp::Input && surface.reg == 2 &&
                surface.component == constant.reg - 2, "Pixel light position and surface position axes disagree");
      }
      uint32_t roots[] { light.position[0],light.position[1],light.position[2],light.color[0],light.color[1],light.color[2],
        light.falloffOffset,light.falloffSlope,light.wrapScale,light.wrapBias };
      float values[10];
      require(math.evaluateMany(roots,10,pixelConstants,values),"Pixel light fields were not uniform expressions");
      std::sort(values,values + 3);
      int lane = int(values[0]) - 10;
      require(lane >= 0 && lane < 4 && values[1] == 20 + lane && values[2] == 30 + lane
        && std::abs(values[3] - .1f * (lane + 1)) < 1e-5f && std::abs(values[4] - .1f * (lane + 2)) < 1e-5f
        && std::abs(values[5] - .1f * (lane + 3)) < 1e-5f
        && -values[6] / values[7] == 8 && values[8] == .5f && values[9] == .5f,
        "Pixel light positions, colors, distance range or wrap coefficients crossed light lanes");
    }
    std::string unlitPixel = pixelLights;
    unlitPixel.replace(unlitPixel.find("mul r0, r0, r0"),14,"mul r0, r0, c15");
    code = assemble(unlitPixel);
    math = analyzeShaderMath(ps,DxsoCodeIter(code.data() + 1));
    require(math.pointLights.empty(),"Unsupported per-pixel attenuation was silently accepted");

    if (argc > 3) {
      code = assemble(read(argv[3]));
      math = analyzeShaderMath(vs,DxsoCodeIter(code.data() + 1));
      std::cout << "Local shader fixture: " << math.pointLights.size() << " COLOR" << math.lightColorSemantic << " lights\n";
      require(math.pointLights.size() == 4 && math.lightColorSemantic == 1,"Local packed shader was not recognized");
    }
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  std::cout << "Shader surface/emission math regressions passed.\n";
  return 0;
}
