// Runs world-space capture's pixel shader analysis on shaders from files and prints what it answers, without the runtime,
// a game or a graphics card. See README.md.
//
//   shader_answers SHADERS.bin        SHADERS.bin: for each shader its size in bytes (32 bits) and its bytecode
//
// One line of JSON per shader, in order. This process runs them all: a shader that crashes the analysis crashes this too,
// and the last line printed says which one it was.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../../src/dxso/dxso_analysis.h"
#include "../../src/dxso/dxso_input_reach.h"
#include "../../src/dxso/dxso_shader_math.h"
#include "../../src/dxso/dxso_surface_colour.h"

namespace {
  using namespace dxvk;

  std::string baseColour(const DxsoBaseColor& c) {
    if (!c.valid) {
      return "null";
    }
    char text[256];
    std::snprintf(text, sizeof text, "{\"sampler\": %d, \"constant\": %d, \"vertex_color\": %s, \"gain\": %.4g, \"texcoord\": %d, \"swizzle\": %u}",
                  c.sampler, c.constant, c.vertexColor ? "true" : "false", c.gain, c.texcoord, c.texcoordSwizzle);
    return text;
  }

  std::string quoted(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
      if (c == '"' || c == '\\') {
        out += '\\';
      }
      out += uint8_t(c) < 32 ? ' ' : c;
    }
    return out + "\"";
  }
}

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: shader_answers SHADERS.bin\n");
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary);
  const std::vector<char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (data.empty()) {
    std::fprintf(stderr, "shader_answers: cannot read %s\n", argv[1]);
    return 2;
  }
  size_t at = 0;
  for (uint32_t n = 0; at < data.size(); ++n) {
    uint32_t size = 0;
    if (at + 4 <= data.size()) {
      std::memcpy(&size, &data[at], 4);
    }
    if (size < 8 || size % 4 != 0 || size > data.size() - at - 4) {
      std::fprintf(stderr, "shader_answers: the file is damaged at shader %u\n", n);
      return 2;
    }
    std::vector<uint32_t> code(size / 4);
    std::memcpy(code.data(), &data[at + 4], size);
    at += 4 + size;
    const uint32_t version = code[0];
    std::printf("{\"n\": %u, \"version\": \"%s_%u_%u\"", n, version >> 16 == 0xffff ? "ps" : version >> 16 == 0xfffe ? "vs" : "unknown", (version >> 8) & 0xff, version & 0xff);
    std::fflush(stdout);
    if (version >> 16 != 0xffff || code.back() != 0xffff) {
      std::printf(", \"skipped\": %s}\n", version >> 16 != 0xffff ? "\"not a pixel shader\"" : "\"no end token\"");
      continue;
    }
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, version & 0xff, (version >> 8) & 0xff };
    const DxsoCodeIter iter(code.data() + 1);
    const DxsoSamplerRoles roles = analyzeSamplerRoles(info, iter);
    DxsoSamplerTexcoords coordinates;
    const DxsoBaseColor base = analyzeBaseColor(info, iter, false, &coordinates);
    const DxsoBaseColor lit = analyzeBaseColor(info, iter, true);
    const DxsoSurfaceColour surface = analyzeSurfaceColour(info, iter);
    std::printf(", \"roles\": %s", roles.analyzed ? "" : "null");
    if (roles.analyzed) {
      std::printf("{\"normal\": %u, \"color\": %u}", roles.normalMask, roles.colorMask);
    }
    std::printf(", \"scale\": %u, \"base\": %s, \"lit\": %s", analyzeTextureModulation(info, iter), baseColour(base).c_str(), baseColour(lit).c_str());
    std::printf(", \"surface\": %s", surface.valid ? std::to_string(surface.constant).c_str() : quoted(surface.reason).c_str());
    std::printf(", \"tints\": [");
    for (size_t i = 0; i < surface.tints.size(); ++i) {
      const DxsoSurfaceColour::Tint& tint = surface.tints[i];
      std::printf("%s{\"base\": %u, \"tints\": %u, \"scale\": %.4g", i ? ", " : "", tint.base, tint.tints, tint.scale);
      if (tint.correction >= 0) {
        std::printf(", \"correction\": %d, \"shift\": %.4g, \"offset\": %.4g", tint.correction, tint.shift, tint.offset);
      }
      std::printf("}");
    }
    std::printf("], \"coordinates\": {");
    bool first = true;
    for (uint32_t s = 0; s < coordinates.size(); ++s) {
      if (coordinates[s].texcoord >= 0) {
        std::printf("%s\"%u\": [%d, %u]", first ? "" : ", ", s, coordinates[s].texcoord, coordinates[s].swizzle);
        first = false;
      }
    }
    std::printf("}");
    // The textures the shader mixes as the layers of a surface: laid over each other, or by weights from the vertices.
    const DxsoInputReach reach = analyzeInputReach(info, iter);
    std::printf(", \"paints\": %u, \"laid_over\": %u, \"vertex_weighted\": %u, \"corrections\": %u, \"most_lit\": %u", reach.valid ? reach.scaledColours : 0u, dxsoLayerSamplers(reach, ~0u),
                dxsoVertexWeightedPaints(reach, ~0u), dxsoCorrectionSamplers(reach, ~0u), dxsoMostLitSamplers(reach, ~0u));
    if (!reach.valid) {
      std::printf(", \"not_followed\": %s", quoted(reach.reason).c_str());
    }
    // Whether the runtime can also run the shader on the CPU: its colour and alpha for these constants, inputs and texels.
    // Register n of the constants is some(n), an input or texel some(n + 3); shader model 2's texture coordinates are inputs 8 to 15.
    const DxsoShaderMath math = analyzeShaderMath(info, iter, true);
    // No two registers have a channel in common: a shader may divide by the difference of two of them.
    const auto some = [](uint32_t reg) {
      return std::array<float, 4> { 0.3f + 0.01f * float(reg % 32), 0.45f + 0.007f * float(reg * 5 % 32), 0.6f + 0.005f * float(reg * 7 % 32),
                                    0.75f + 0.003f * float(reg * 11 % 32) };
    };
    const auto input = [&](uint32_t reg, std::array<float, 4>& value) { value = some(reg + 3); return true; };
    std::array<float, 4> colour = {};
    const bool runs = math.supported && math.evaluateMany(math.color.data(), 4, some, colour.data(), input, input, [](uint32_t) { return false; });
    // Not supported: it has an instruction the runtime cannot follow. Supported without a result: a value on the way was not a number.
    std::printf(", \"supported\": %s", math.supported ? "true" : "false");
    if (runs) {
      std::printf(", \"runs\": [%.6g, %.6g, %.6g, %.6g]", colour[0], colour[1], colour[2], colour[3]);
    } else {
      std::printf(", \"runs\": null");
    }
    // Which inputs tint the surface and scale sampler 0's alpha, as the capture asks it: with the switches in the constants set, here by the
    // same made-up constants.
    const std::vector<uint32_t> choices = math.supported ? constantChoices(math) : std::vector<uint32_t>();
    const std::optional<uint64_t> taken = takenChoices(math, choices, some, [](uint32_t) { return false; });
    const DxsoShaderMath chosen = taken ? withChoices(math, choices, *taken) : math;
    const DxsoVertexColorUse use = math.supported ? findVertexColorUse(chosen, 0) : DxsoVertexColorUse();
    // Without the vertex shader every component of every COLORn can be the weight.
    uint64_t weights = 0;
    for (uint32_t reg = 0; reg < math.inputSemantics.size(); ++reg) {
      weights |= uint64_t(math.inputSemantics[reg] >= 0 && DxsoUsage(math.inputSemantics[reg] >> 4) == DxsoUsage::Color ? 15u : 0u) << (reg * 4);
    }
    const DxsoWeightedTint tint = math.supported ? findWeightedTint(chosen, 0, weights) : DxsoWeightedTint();
    std::printf(", \"vertex_use\": {\"evaluated\": %s, \"color\": %u, \"alpha\": %u}", use.evaluated ? "true" : "false", use.color, use.alpha);
    std::printf(", \"weighted_tint\": {\"constant\": %d, \"input\": %u, \"component\": %u, \"gain\": %.3f, \"offset\": %.3f}}\n",
                tint.constant, tint.input, tint.component, tint.gain, tint.offset);
  }
  return 0;
}
