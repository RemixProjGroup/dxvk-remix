#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "../../../src/dxso/dxso_analysis.h"

namespace dxvk {
  Logger Logger::s_instance("test_shader_modulation.log");
}

namespace {
  using namespace dxvk;

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  uint32_t analyze(const std::vector<uint32_t>& code, uint32_t minor = 1) {
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, minor, 1 };
    return analyzeTextureModulation(info, DxsoCodeIter(code.data()));
  }
}

namespace {
  void testBaseColor() {
    const DxsoProgramInfo ps3 { DxsoProgramType::PixelShader, 0, 3 };
    const std::vector<uint32_t> solid = {
      0x0200001f, 0x80000005, 0x900f0000,
      0x0200001f, 0x8000000a, 0x900f0003,
      0x03000005, 0x80070002, 0xa0e40004, 0x90e40003,
      0x03000002, 0x80070002, 0x80e40002, 0x80e40002,
      0x02000007, 0x80010000, 0x90ff0000,
      0x02000006, 0x80010000, 0x80000000,
      0x03000005, 0x80070802, 0x80000000, 0x80e40002,
      0x02000001, 0x80070800, 0xa0e40002, 0xffff
    };
    auto material = analyzeBaseColor(ps3, DxsoCodeIter(solid.data()));
    require(material.valid && material.sampler == -1 && material.constant == 4 && material.vertexColor && material.gain == 2.f,
            "An untextured deferred diffuse material was lost or replaced by the primary lit output.");
    auto ambient = solid;
    ambient[21] = 0x80070800;
    material = analyzeBaseColor(ps3, DxsoCodeIter(ambient.data()));
    require(!material.valid, "A primary-only constant/vertex ambient term became an untextured base material.");
    const std::vector<uint32_t> atlas = {
      0x0200001f, 0x80050005, 0x900f0000,
      0x0200001f, 0x8000000a, 0x900f0003,
      0x03000042, 0x800f0001, 0x90ee0000, 0xa0e40805,
      0x03000005, 0x80070001, 0x80e40001, 0xa0e40004,
      0x03000005, 0x80070802, 0x80e40001, 0x90e40003,
      0xffff
    };
    material = analyzeBaseColor(ps3, DxsoCodeIter(atlas.data()));
    require(material.valid && material.sampler == 5 && material.constant == 4 && material.texcoord == 5 && material.texcoordSwizzle == 14,
            "The diffuse sampler lost its linked UV semantic or ZW channel selection.");
    auto lit = atlas;
    lit[10] = 0x03000008;
    material = analyzeBaseColor(ps3, DxsoCodeIter(lit.data()));
    require(!material.valid, "A dot-product lighting term became an unlit material color.");

    // ps_2_0 reads its color texture with t2 and its light texture with t0, then multiplies them.
    const DxsoProgramInfo ps2 { DxsoProgramType::PixelShader, 0, 2 };
    const std::vector<uint32_t> lightmapped = {
      0x0200001f, 0x80000000, 0xb0030000,
      0x0200001f, 0x80000000, 0xb0030002,
      0x0200001f, 0x90000000, 0xa00f0800,
      0x0200001f, 0x90000000, 0xa00f0801,
      0x03000042, 0x800f0000, 0xb0e40002, 0xa0e40801,
      0x03000042, 0x800f0001, 0xb0e40000, 0xa0e40800,
      0x03000005, 0x800f0000, 0x80e40000, 0x80e40001,
      0x02000001, 0x800f0800, 0x80e40000,
      0xffff
    };
    DxsoSamplerTexcoords coords;
    analyzeBaseColor(ps2, DxsoCodeIter(lightmapped.data()), false, &coords);
    require(coords[1].texcoord == 2 && coords[1].swizzle == 4, "A ps_2_0 color sampler lost the t register it reads.");
    require(coords[0].texcoord == 0 && coords[0].swizzle == 4, "A ps_2_0 light sampler lost the t register it reads.");
    require(coords[2].texcoord == -1, "A sampler the shader never reads got a texture coordinate.");

    // ps_2_0: s0 read at t1 and at t2. A lrp of the two reads by t2.z takes t1. Without it the coordinate is not known.
    const std::vector<uint32_t> blendedViews = {
      0x03000042, 0x800f0001, 0xb0e40001, 0xa0e40800,
      0x03000042, 0x800f0002, 0xb0e40002, 0xa0e40800,
      0x04000012, 0x800f0000, 0xb0aa0002, 0x80e40001, 0x80e40002,
      0x02000001, 0x800f0800, 0x80e40000,
      0xffff
    };
    coords = {};
    analyzeBaseColor(ps2, DxsoCodeIter(blendedViews.data()), false, &coords);
    require(coords[0].texcoord == 1 && coords[0].swizzle == 4, "A blend of two reads of a sampler lost the first read's coordinate.");
    auto summedViews = blendedViews;
    summedViews[8] = 0x03000002;
    summedViews.erase(summedViews.begin() + 10);
    coords = {};
    analyzeBaseColor(ps2, DxsoCodeIter(summedViews.data()), false, &coords);
    require(coords[0].texcoord == -1, "A sampler summed from two coordinates got one of them.");
  }

  void testSamplerRoles() {
    const DxsoProgramInfo ps1 { DxsoProgramType::PixelShader, 1, 1 };
    const std::vector<uint32_t> bumpLighting = {
      0x42, 0xb00f0000, 0x42, 0xb00f0001,
      0x8, 0x800f0000, 0xb4e40000, 0xb4e40001,
      0x5, 0x800f0000, 0x80e40000, 0x90ff0000,
      0x4, 0x80070000, 0x80e40000, 0xa0e40000, 0x90e40000,
      0x1, 0x80080000, 0xa0e40000, 0xffff
    };
    auto roles = analyzeSamplerRoles(ps1, DxsoCodeIter(bumpLighting.data()));
    require(roles.normalMask == 3 && roles.colorMask == 0,
            "Signed normal-map lighting was mistaken for a color texture.");
    auto deadLighting = bumpLighting;
    deadLighting.pop_back();
    deadLighting.insert(deadLighting.end(), { 0x1, 0x800f0000, 0xb0e40000, 0xffff });
    roles = analyzeSamplerRoles(ps1, DxsoCodeIter(deadLighting.data()));
    require(roles.normalMask == 0 && roles.colorMask == 1,
            "Dead normal calculations changed the visible texture role.");
    const std::vector<uint32_t> luminance = {
      0x42, 0xb00f0000, 0x8, 0x800f0000, 0xb0e40000, 0xa0e40000, 0xffff
    };
    roles = analyzeSamplerRoles(ps1, DxsoCodeIter(luminance.data()));
    require(roles.normalMask == 0, "Unsigned color luminance was classified as a signed normal map.");
    const std::vector<uint32_t> normalAndColor = {
      0x05000051, 0xa00f0000, 0x40000000, 0xbf800000, 0, 0,
      0x03000042, 0x800f0000, 0xb0e40000, 0xa0e40800,
      0x03000042, 0x800f0001, 0xb0e40001, 0xa0e40801,
      0x04000004, 0x80070000, 0x80e40000, 0xa0000000, 0xa0550000,
      0x02000024, 0x80070002, 0x80e40000,
      0x03000008, 0x80010002, 0x80e40002, 0x90e40001,
      0x03000005, 0x80070000, 0x80000002, 0x80e40001,
      0x02000001, 0x800f0800, 0x80e40000, 0xffff
    };
    const DxsoProgramInfo ps2 { DxsoProgramType::PixelShader, 0, 2 };
    roles = analyzeSamplerRoles(ps2, DxsoCodeIter(normalAndColor.data()));
    require(roles.normalMask == 1 && roles.colorMask == 2,
            "Normal sampler zero hid the independently sampled color texture at sampler one.");
    // Deferred material color can be written to a secondary render target.
    auto mrt = normalAndColor;
    mrt[mrt.size() - 2] = 0x80e40001;
    mrt[mrt.size() - 3] = 0x80070802;
    mrt.pop_back();
    mrt.insert(mrt.end(), {
      0x02000013, 0x80070003, 0x80e40002,
      0x04000058, 0x80070801, 0x80e40003, 0x80e40002, 0x80e40002,
      0xffff
    });
    roles = analyzeSamplerRoles(ps2, DxsoCodeIter(mrt.data()));
    require(roles.normalMask == 1 && roles.colorMask == 2,
            "Secondary diffuse/encoded-normal render targets lost their sampler roles.");
    auto conditional = normalAndColor;
    conditional[6] = 0x14000042;
    conditional.insert(conditional.begin() + 8, 0xb0e41000);
    roles = analyzeSamplerRoles(ps2, DxsoCodeIter(conditional.data()));
    require(roles.normalMask == 0, "Predicated texture flow produced an unconditional normal classification.");
  }
}

int main(int argc, char** argv) {
  try {
    testSamplerRoles();
    testBaseColor();
    // tex t0; mul r0, v0, t0.
    const std::vector<uint32_t> modulation = {
      0x42, 0xb00f0000, 0x5, 0x800f0000, 0x90e40000, 0xb0e40000, 0xffff
    };
    require(analyze(modulation) == 1, "Texture times vertex color was not recognized.");

    // RGB is doubled, while the co-issued alpha multiply keeps its original scale.
    auto doubled = std::vector<uint32_t> {
      0x42, 0xb00f0000, 0x5, 0x81070000, 0x90e40000, 0xb0e40000,
      0x40000005, 0x80080000, 0x90e40000, 0xb0e40000, 0xffff
    };
    require(analyze(doubled) == 2, "Co-issued alpha lost the separate RGB multiplier.");
    doubled[3] = 0x82070000;
    require(analyze(doubled) == 4, "The four-times RGB multiplier was lost.");
    doubled[7] = 0x81080000;
    require(analyze(doubled) == 0, "Scaled alpha was mistaken for ordinary alpha modulation.");

    auto unsupported = modulation;
    unsupported[5] = 0xb0e40001;
    require(analyze(unsupported) == 0, "An unbound second texture was accepted as the albedo.");
    unsupported = modulation;
    unsupported[4] = 0x91e40000;
    require(analyze(unsupported) == 0, "A negated color was treated as positive modulation.");
    unsupported = modulation;
    unsupported[4] = 0x90000000;
    require(analyze(unsupported) == 0, "A color swizzle was treated as ordinary modulation.");
    unsupported = modulation;
    unsupported[2] = 0x2;
    require(analyze(unsupported) == 0, "Addition was incorrectly translated to multiplication.");
    require(analyze(modulation, 4) == 0, "The different shader-model 1.4 texture syntax was accepted.");
    const DxsoProgramInfo vertex { DxsoProgramType::VertexShader, 1, 1 };
    require(analyzeTextureModulation(vertex, DxsoCodeIter(modulation.data())) == 0,
            "A vertex program was classified as a pixel material.");
    for (int arg = 1; arg < argc; ++arg) {
      std::ifstream file(argv[arg], std::ios::binary | std::ios::ate);
      require(bool(file), "Could not open diagnostic shader bytecode.");
      const size_t bytes = size_t(file.tellg());
      require(bytes >= 8 && bytes % 4 == 0, "Invalid diagnostic shader length.");
      std::vector<uint32_t> words(bytes / 4);
      file.seekg(0);
      file.read(reinterpret_cast<char*>(words.data()), bytes);
      const DxsoProgramInfo info { DxsoProgramType::PixelShader, words[0] & 0xff, (words[0] >> 8) & 0xff };
      const auto roles = analyzeSamplerRoles(info, DxsoCodeIter(words.data() + 1));
      const auto material = analyzeBaseColor(info, DxsoCodeIter(words.data() + 1));
      std::cout << "base valid=" << material.valid << " sampler=" << material.sampler << " constant=" << material.constant
                << " vertexColor=" << material.vertexColor << " gain=" << material.gain << " uv=" << material.texcoord
                << " swizzle=" << material.texcoordSwizzle << std::endl;
      std::cout << argv[arg] << " normalMask=0x" << std::hex << roles.normalMask << " colorMask=0x" << roles.colorMask
                << std::dec << std::endl;
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
  std::cout << "Shader texture/color/alpha modulation regressions passed." << std::endl;
  return 0;
}
