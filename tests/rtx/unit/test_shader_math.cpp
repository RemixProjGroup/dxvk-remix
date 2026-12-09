#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <regex>
#include <stdexcept>

#include "../../../src/dxso/dxso_analysis.h"
#include "../../../src/dxso/dxso_shader_math.h"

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

int main(int argc, char** argv) {
  try {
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
