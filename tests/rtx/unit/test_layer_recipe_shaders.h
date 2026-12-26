#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// Pixel shaders for test_layer_recipe.cpp, written for these tests after the ways games mix ground, with a small assembler
// for the shader model 3 text form.
namespace layer_shaders {

  using Constants = std::map<uint32_t, std::array<float, 4>>;

  // Turns the text form of a ps_3_0 shader into its tokens: one instruction per line, "op[_sat] dst, src, ...".
  class Assembler {
  public:
    static std::vector<uint32_t> assemble(const char* pSource) {
      std::vector<uint32_t> code = { 0xFFFF0300u };
      std::istringstream lines(pSource);
      for (std::string line; std::getline(lines, line);) {
        for (char& c : line) {
          c = c == ',' ? ' ' : c;
        }
        std::istringstream words(line);
        std::string op;
        if (words >> op) {
          addInstruction(code, op, words);
        }
      }
      code.push_back(0x0000FFFFu);
      return code;
    }

  private:
    static uint32_t registerToken(const std::string& name, size_t& end) {
      static const std::map<std::string, uint32_t> types = { { "r", 0 }, { "v", 1 }, { "c", 2 }, { "oC", 8 }, { "s", 10 } };
      size_t digits = 0;
      while (digits < name.size() && (name[digits] < '0' || name[digits] > '9')) {
        ++digits;
      }
      const auto type = types.find(name.substr(0, digits));
      if (type == types.end()) {
        throw std::runtime_error("Unknown register " + name);
      }
      const uint32_t index = uint32_t(std::stoul(name.substr(digits), &end));
      end += digits;
      return 0x80000000u | ((type->second & 7u) << 28) | ((type->second & 0x18u) << 8) | index;
    }

    static uint32_t destination(const std::string& name, bool saturate) {
      size_t end = 0;
      const uint32_t token = registerToken(name, end);
      uint32_t mask = end < name.size() ? 0u : 15u;
      for (size_t i = end + 1; i < name.size(); ++i) {
        mask |= 1u << std::string("xyzw").find(name[i]);
      }
      return token | (mask << 16) | (saturate ? 1u << 20 : 0u);
    }

    static uint32_t source(std::string name) {
      const bool negative = name[0] == '-';
      name = name.substr(negative ? 1 : 0);
      size_t end = 0;
      const uint32_t token = registerToken(name, end);
      uint32_t swizzle = 0;
      for (size_t i = 0; i < 4; ++i) {
        // A shorter swizzle repeats its last component.
        const uint32_t lane = end < name.size() ? uint32_t(std::string("xyzw").find(name[(std::min)(end + 1 + i, name.size() - 1)])) : uint32_t(i);
        swizzle |= lane << (2 * i);
      }
      return token | (swizzle << 16) | (negative ? 1u << 24 : 0u);
    }

    static void addInstruction(std::vector<uint32_t>& code, std::string op, std::istringstream& words) {
      static const std::map<std::string, uint32_t> opcodes = {
        { "mov", 1 }, { "add", 2 }, { "mad", 4 }, { "mul", 5 }, { "rcp", 6 }, { "rsq", 7 }, { "dp3", 8 }, { "dp4", 9 }, { "max", 11 },
        { "lrp", 18 }, { "pow", 32 }, { "nrm", 36 }, { "texkill", 65 }, { "texld", 66 },
      };
      const size_t underscore = op.find('_');
      const std::string suffix = underscore == std::string::npos ? "" : op.substr(underscore + 1);
      op = op.substr(0, underscore);
      std::vector<uint32_t> operands;
      std::string word;
      if (op == "def") {
        words >> word;
        operands.push_back(destination(word, false));
        for (float value; words >> value;) {
          uint32_t bits;
          std::memcpy(&bits, &value, sizeof(bits));
          operands.push_back(bits);
        }
        code.push_back((uint32_t(operands.size()) << 24) | 81u);
      } else if (op == "dcl") {
        words >> word;
        const uint32_t usage = suffix.rfind("texcoord", 0) == 0 ? 5u | (suffix.size() > 8 ? uint32_t(suffix[8] - '0') << 16 : 0u)
                             : suffix == "cube" ? 3u << 27 : 2u << 27;
        operands = { 0x80000000u | usage, destination(word, false) };
        code.push_back((2u << 24) | 31u);
      } else {
        const auto opcode = opcodes.find(op);
        if (opcode == opcodes.end()) {
          throw std::runtime_error("Unknown instruction " + op);
        }
        while (words >> word) {
          operands.push_back(operands.empty() ? destination(word, suffix == "sat") : source(word));
        }
        code.push_back((uint32_t(operands.size()) << 24) | opcode->second);
      }
      code.insert(code.end(), operands.begin(), operands.end());
    }
  };

  // Lit terrain with 4 paints, laid over s2 by the mask s7. The light is a sun through the normal map s1 and the shadow s8,
  // a cube map s0 and a light map s5. The fog reads the camera c6.
  inline const std::vector<uint32_t> kLitTerrain4 = Assembler::assemble(R"(
    def c11, 4, 2, -1, 1
    def c12, 0.5, 0, 0, 0
    dcl_texcoord v0
    dcl_texcoord1 v1.xy
    dcl_texcoord2 v2.xyz
    dcl_texcoord3 v3.xyz
    dcl_cube s0
    dcl_2d s1
    dcl_2d s2
    dcl_2d s3
    dcl_2d s4
    dcl_2d s5
    dcl_2d s6
    dcl_2d s7
    dcl_2d s8
    dcl_2d s9
    texld r0, v0, s2
    texld r1, v0, s3
    texld r2, v0, s4
    texld r3, v0, s6
    texld r4, v1, s7
    mov r5.x, r1.w
    mov r5.y, r2.w
    mov r5.z, r3.w
    add r5.xyz, r5, r4.yzw
    mul_sat r5.xyz, r5, c11.x
    lrp r0.xyz, r5.x, r1, r0
    lrp r0.xyz, r5.y, r2, r0
    lrp r0.xyz, r5.z, r3, r0
    texld r4, v0.zw, s9
    mul r4.x, r4.x, c11.y
    mul r0.xyz, r0, r4.x
    texld r1, v0, s1
    mad r1.xyz, r1, c11.y, c11.z
    nrm r2.xyz, r1
    dp3 r1.w, r2, c1
    mad_sat r1.w, r1.w, c12.x, c12.x
    texld r3, v1, s8
    mul r1.w, r1.w, r3.x
    mul r1.xyz, r1.w, c0
    texld r3, v3, s0
    mad r1.xyz, r3, c8.x, r1
    texld r3, v1, s5
    mad r1.xyz, r3, c7.x, r1
    mul r0.xyz, r0, r1
    add r2.xyz, v2, -c6
    dp3 r2.w, r2, r2
    mul_sat r2.w, r2.w, c4.x
    lrp r0.xyz, r2.w, c2, r0
    mov r0.w, c11.w
    mov oC0, r0
  )");
  inline Constants litTerrain4Constants() {
    return { { 0u, { 0.9f, 0.85f, 0.7f, 1.f } }, { 1u, { 0.36f, 0.8f, 0.48f, 0.f } }, { 2u, { 0.5f, 0.6f, 0.7f, 1.f } },
             { 4u, { 0.0001f, 0.f, 0.f, 0.f } }, { 6u, { 40.f, 5.f, 60.f, 1.f } }, { 7u, { 0.4f, 0.f, 0.f, 0.f } }, { 8u, { 0.3f, 0.f, 0.f, 0.f } } };
  }

  // Unlit terrain with 2 paints and the coverage in alpha. c0 and c1 choose the channel of the mask s2 for each paint.
  inline const std::vector<uint32_t> kUnlitTerrain2 = Assembler::assemble(R"(
    def c2, 4, 2, 1, 0
    dcl_texcoord v0
    dcl_texcoord1 v1.xy
    dcl_2d s0
    dcl_2d s1
    dcl_2d s2
    dcl_2d s3
    texld r0, v0, s0
    texld r1, v0, s1
    texld r2, v1, s2
    dp4 r3.x, r2, c0
    dp4 r3.y, r2, c1
    add r3.x, r3.x, r0.w
    add r3.y, r3.y, r1.w
    mul_sat r3.xy, r3, c2.x
    mul r0.xyz, r0, r3.x
    mov r0.w, r3.x
    mov r1.w, c2.z
    lrp r0, r3.y, r1, r0
    texld r4, v0.zw, s3
    mul r4.x, r4.x, c2.y
    mul r0.xyz, r0, r4.x
    mov oC0, r0
  )");

  // Four paints summed by the channels of the weight map s0, with the sum of the weights in alpha.
  inline const std::vector<uint32_t> kLotPaint = Assembler::assemble(R"(
    def c0, 1, 0, 0, 0
    dcl_texcoord v0.xy
    dcl_texcoord1 v1.xy
    dcl_2d s0
    dcl_2d s1
    dcl_2d s2
    dcl_2d s3
    dcl_2d s4
    texld r0, v0, s0
    texld r1, v1, s3
    texld r2, v1, s2
    texld r3, v1, s1
    texld r4, v1, s4
    mul r1.xyz, r1, r0.x
    mad r1.xyz, r2, r0.y, r1
    mad r1.xyz, r3, r0.z, r1
    mad r1.xyz, r4, r0.w, r1
    dp4 r1.w, r0, c0.x
    mov oC0, r1
  )");

  // Three paints laid over each other by the mask s3, whose channels c0 to c2 choose. An interpolant clips the ground.
  inline const std::vector<uint32_t> kLotBase = Assembler::assemble(R"(
    def c3, 4, 2, 1, 0
    dcl_texcoord v0
    dcl_texcoord1 v1
    dcl_2d s0
    dcl_2d s1
    dcl_2d s2
    dcl_2d s3
    dcl_2d s4
    texkill v1
    texld r0, v0, s0
    texld r1, v0, s1
    texld r2, v0, s2
    texld r3, v1, s3
    dp4 r4.x, r3, c0
    dp4 r4.y, r3, c1
    dp4 r4.z, r3, c2
    add r4.x, r4.x, r0.w
    add r4.y, r4.y, r1.w
    add r4.z, r4.z, r2.w
    mul_sat r4.xyz, r4, c3.x
    mul r0.xyz, r0, r4.x
    mov r0.w, r4.x
    mov r1.w, c3.z
    mov r2.w, c3.z
    lrp r0, r4.y, r1, r0
    lrp r0, r4.z, r2, r0
    texld r5, v0.zw, s4
    mul r5.x, r5.x, c3.y
    mul r0.xyz, r0, r5.x
    mov oC0, r0
  )");

  // A road (s3) with a strip of markings (s4) laid over it by the strip's alpha, lit by a sun with a shadow (s0) and the sky.
  inline const std::vector<uint32_t> kRoad = Assembler::assemble(R"(
    def c11, 0.5, 1, 0, 0
    dcl_texcoord v0
    dcl_texcoord1 v1.xy
    dcl_texcoord2 v2.xyz
    dcl_2d s0
    dcl_2d s3
    dcl_2d s4
    texld r0, v0, s3
    texld r1, v0.zw, s4
    lrp r0.xyz, r1.w, r1, r0
    nrm r2.xyz, v2
    dp3_sat r2.w, r2, c1
    texld r3, v1, s0
    mul r2.w, r2.w, r3.x
    mul r2.xyz, r2.w, c0
    add r2.xyz, r2, c2
    mul r0.xyz, r0, r2
    mov r0.w, c11.y
    mov oC0, r0
  )");
  inline Constants roadConstants() {
    return { { 0u, { 0.8f, 0.75f, 0.6f, 1.f } }, { 1u, { 0.48f, 0.8f, 0.36f, 0.f } }, { 2u, { 0.2f, 0.25f, 0.35f, 0.f } } };
  }

  // The same with a normal map (s1) and light from a map (s2). The road is s4 and the strip s6.
  inline const std::vector<uint32_t> kRoadNormal = Assembler::assemble(R"(
    def c11, 2, -1, 1, 0
    dcl_texcoord v0
    dcl_texcoord1 v1.xy
    dcl_2d s1
    dcl_2d s2
    dcl_2d s4
    dcl_2d s6
    texld r0, v0, s4
    texld r1, v0.zw, s6
    lrp r0.xyz, r1.w, r1, r0
    texld r2, v0, s1
    mad r2.xyz, r2, c11.x, c11.y
    nrm r3.xyz, r2
    dp3_sat r2.w, r3, c1
    mul r2.xyz, r2.w, c0
    texld r3, v1, s2
    mad r2.xyz, r3, c3.x, r2
    add r2.xyz, r2, c2
    mul r0.xyz, r0, r2
    mov r0.w, c11.z
    mov oC0, r0
  )");
  inline Constants roadNormalConstants() {
    Constants constants = roadConstants();
    constants[3] = { 0.5f, 0.f, 0.f, 0.f };
    return constants;
  }

  // An atlas (s2) that also cuts, times 1 + v1.y x (detail s4 - 0.5), where v1 is the world's normal. The occlusion (s3) and
  // the shadow (s5) are light.
  inline const std::vector<uint32_t> kImposter = Assembler::assemble(R"(
    def c11, -0.5, 1, 0, 0
    dcl_texcoord v0
    dcl_texcoord1 v1.xyz
    dcl_texcoord2 v2.xy
    dcl_2d s2
    dcl_2d s3
    dcl_2d s4
    dcl_2d s5
    texld r0, v0, s2
    add r1, r0.w, c11.x
    texkill r1
    texld r2, v0.zw, s4
    add r2.x, r2.x, c11.x
    mad r2.x, v1.y, r2.x, c11.y
    mul r0.xyz, r0, r2.x
    nrm r3.xyz, v1
    dp3_sat r3.w, r3, c1
    texld r4, v2, s5
    mul r3.w, r3.w, r4.x
    mul r3.xyz, r3.w, c0
    texld r4, v0, s3
    mad r3.xyz, r4.x, c2, r3
    mul r0.xyz, r0, r3
    mov r0.w, c11.y
    mov oC0, r0
  )");
  inline Constants imposterConstants() {
    return roadConstants();
  }

  // A wall (s0) with a light map (s1), and a highlight map (s2) added under the same light.
  inline const std::vector<uint32_t> kWallHighlight = Assembler::assemble(R"(
    def c11, 1, 0, 0, 0
    dcl_texcoord v0.xy
    dcl_texcoord1 v1.xy
    dcl_texcoord2 v2.xyz
    dcl_2d s0
    dcl_2d s1
    dcl_2d s2
    texld r0, v0, s0
    texld r1, v1, s1
    mul r1.xyz, r1, c0
    texld r2, v0, s2
    nrm r3.xyz, v2
    dp3_sat r3.w, r3, c1
    mul r2.xyz, r2, r3.w
    mad r0.xyz, r0, r1, r2
    mov r0.w, c11.x
    mov oC0, r0
  )");
  inline Constants wallHighlightConstants() {
    return roadConstants();
  }

  // An object (s0) with a light map (s1) and the light of a cube map (s2).
  inline const std::vector<uint32_t> kLightmapped = Assembler::assemble(R"(
    dcl_texcoord v0.xy
    dcl_texcoord1 v1.xy
    dcl_texcoord2 v2.xyz
    dcl_2d s0
    dcl_2d s1
    dcl_cube s2
    texld r0, v0, s0
    texld r1, v1, s1
    texld r2, v2, s2
    mul r1.xyz, r1, c0
    mad r1.xyz, r2, c2, r1
    mul r0.xyz, r0, r1
    mov oC0, r0
  )");
  inline Constants lightmappedConstants() {
    return roadConstants();
  }

  // Water: a copy of the scene (s1) bent by a normal map (s0) and mixed with a reflection (s2).
  inline const std::vector<uint32_t> kWater = Assembler::assemble(R"(
    def c11, 2, -1, 1, 0
    dcl_texcoord v0.xy
    dcl_texcoord1 v1.xy
    dcl_texcoord2 v2.x
    dcl_2d s0
    dcl_2d s1
    dcl_2d s2
    texld r0, v0, s0
    mad r0.xy, r0, c11.x, c11.y
    mad r0.xy, r0, c3.x, v1
    texld r1, r0, s1
    texld r2, r0, s2
    lrp r0.xyz, v2.x, r2, r1
    mov r0.w, c11.z
    mov oC0, r0
  )");
  inline Constants waterConstants() {
    return { { 3u, { 0.02f, 0.f, 0.f, 0.f } } };
  }

  // Ground with one paint (s3) and a specular map (s4) added under the sun alone. The light is the sun with a shadow (s5) and
  // a cube map (s0).
  inline const std::vector<uint32_t> kOnePaintSpecular = Assembler::assemble(R"(
    def c11, 1, 8, 0, 0
    dcl_texcoord v0.xy
    dcl_texcoord1 v1.xyz
    dcl_texcoord2 v2.xyz
    dcl_texcoord3 v3.xy
    dcl_cube s0
    dcl_2d s3
    dcl_2d s4
    dcl_2d s5
    texld r0, v0, s3
    nrm r1.xyz, v1
    dp3_sat r1.w, r1, c1
    texld r2, v3, s5
    mul r1.w, r1.w, r2.x
    texld r2, r1, s0
    mad r2.xyz, r1.w, c0, r2
    mul r0.xyz, r0, r2
    nrm r3.xyz, v2
    dp3_sat r3.w, r1, r3
    pow r3.w, r3.w, c11.y
    mul r3.w, r3.w, r1.w
    texld r4, v0, s4
    mul r4.xyz, r4, r3.w
    mad r0.xyz, r4, c0, r0
    mov r0.w, c11.x
    mov oC0, r0
  )");
  inline Constants onePaintSpecularConstants() {
    return roadConstants();
  }

  // Two paints (s1, s2) mixed by the mask s3 and a third (s4) laid over by a vertex value, all under one light: a sun with a
  // shadow (s5) and a cube map (s0).
  inline const std::vector<uint32_t> kVertexBlendLayer = Assembler::assemble(R"(
    dcl_texcoord v0.xy
    dcl_texcoord1 v1.xy
    dcl_texcoord2 v2
    dcl_cube s0
    dcl_2d s1
    dcl_2d s2
    dcl_2d s3
    dcl_2d s4
    dcl_2d s5
    texld r0, v0, s1
    texld r1, v0, s2
    texld r2, v1, s3
    lrp r0.xyz, r2.x, r1, r0
    texld r1, v0, s4
    lrp r0.xyz, v2.w, r1, r0
    dp3_sat r3.w, v2, c1
    texld r2, v1, s5
    mul r3.w, r3.w, r2.x
    texld r2, v2, s0
    mad r3.xyz, r3.w, c0, r2
    mul r0.xyz, r0, r3
    mov oC0, r0
  )");

  // Textures weighed by constants: a channel selector.
  inline const std::vector<uint32_t> kChannelSelector = Assembler::assemble(R"(
    dcl_texcoord v0.xy
    dcl_2d s0
    dcl_2d s1
    dcl_2d s2
    texld r0, v0, s0
    texld r1, v0, s1
    texld r2, v0, s2
    mul r0, r0, c0.x
    mad r0, r1, c0.y, r0
    mad r0, r2, c0.z, r0
    mov oC0, r0
  )");

  // Two paints (s1, s3) mixed by the mask s2 under a light, with a cube reflection (s0) and a specular map (s4) times its own
  // light added.
  inline const std::vector<uint32_t> kGlossy = Assembler::assemble(R"(
    def c11, 1, 0, 0, 0
    dcl_texcoord v0.xy
    dcl_texcoord1 v1.xy
    dcl_texcoord2 v2.xyz
    dcl_texcoord3 v3.xyz
    dcl_cube s0
    dcl_2d s1
    dcl_2d s2
    dcl_2d s3
    dcl_2d s4
    texld r0, v0, s1
    texld r1, v0, s3
    texld r2, v1, s2
    lrp r0.xyz, r2.x, r1, r0
    dp3_sat r3.w, v2, c1
    mad r3.xyz, r3.w, c0, c2
    mul r0.xyz, r0, r3
    texld r4, v3, s0
    texld r5, v0, s4
    dp3_sat r5.w, v3, c1
    mad r4.xyz, r4, c3.x, r5.w
    mad r0.xyz, r5, r4, r0
    mov r0.w, c11.x
    mov oC0, r0
  )");

  // Two paints, with two declared samplers that do not reach the colour.
  inline const std::vector<uint32_t> kUnusedSamplers = Assembler::assemble(R"(
    dcl_texcoord v0.xy
    dcl_texcoord1 v1.xy
    dcl_texcoord2 v2.xyz
    dcl_2d s0
    dcl_2d s1
    dcl_2d s2
    dcl_2d s5
    dcl_2d s6
    texld r0, v0, s0
    texld r1, v0, s1
    texld r2, v1, s2
    lrp r0.xyz, r2.x, r1, r0
    texld r4, v1, s5
    texkill r4
    dp3_sat r3.w, v2, c1
    mad r3.xyz, r3.w, c0, c2
    mul r0.xyz, r0, r3
    mov oC0, r0
  )");

  // A paint times a texture read at the vertex coordinate plus a constant offset, as a scrolling multiplier is.
  inline const std::vector<uint32_t> kScrolling = Assembler::assemble(R"(
    dcl_texcoord v0
    dcl_texcoord1 v1
    dcl_2d s0
    dcl_2d s1
    texld r0, v0, s0
    add r1.xy, v1, c0
    texld r1, r1, s1
    mul oC0, r0, r1.x
  )");
  inline Constants scrollingConstants() {
    return { { 0u, { 0.25f, 0.5f, 0.f, 0.f } } };
  }
}
