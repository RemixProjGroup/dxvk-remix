#pragma once

#include <d3d9.h>
#include <DirectXMath.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <string>
#include <vector>

namespace shader_lab {
  constexpr float kPi = 3.14159265358979323846f;
  constexpr double kTick = 1.0 / 60.0;
  constexpr int kMaterialCount = 8;
  constexpr int kShaderCount = 12;
  constexpr int kVariantCount = 16;
  constexpr int kVertexShaderCount = 32;

  struct State {
    int cameraMode = 0;
    int material = 7;
    bool detailed = true;
    bool needleCards = false;
    bool night = true;
    bool vertexLighting = true;
    bool shaderEmission = true;
    bool twinkle = true;
    int emissionShader = 11;
    float emissionScale = 25.f;
    bool relocated = false;
    bool transposed = false;
    bool paused = false;
    bool cameraPath = false;
    bool deformation = true;
    bool snow = true;
    bool largeOrigin = false;
    bool raytracing = true;
    bool capture = true;
    double time = 0;
    double cameraTime = 0;
    float yaw = 0.35f;
    float pitch = 0.20f;
    float distance = 9.f;
    float targetX = 0;
    float targetY = 2.3f;
    float targetZ = 0;

    int variant() const { return cameraMode + (relocated ? 4 : 0) + (transposed ? 8 : 0) + (vertexLighting ? 16 : 0); }

    void step() { time += kTick; }

    void save(const std::filesystem::path& path) const {
      std::ofstream out(path);
      out << std::setprecision(17) << "shader_lab_state 4\n"
          << cameraMode << ' ' << material << ' ' << relocated << ' ' << transposed << ' '
          << paused << ' ' << cameraPath << ' ' << deformation << ' ' << snow << ' '
          << largeOrigin << ' ' << raytracing << ' ' << capture << '\n'
          << time << ' ' << cameraTime << ' ' << yaw << ' ' << pitch << ' ' << distance << ' '
          << targetX << ' ' << targetY << ' ' << targetZ << '\n'
          << detailed << ' ' << needleCards << '\n'
          << night << ' ' << vertexLighting << ' ' << shaderEmission << ' ' << emissionShader << ' ' << emissionScale << '\n'
          << twinkle << '\n';
      if (!out) { throw std::runtime_error("Could not save lab state"); }
    }

    static State load(const std::filesystem::path& path) {
      std::ifstream in(path);
      State s;
      std::string magic;
      int version = 0;
      in >> magic >> version >> s.cameraMode >> s.material >> s.relocated >> s.transposed
         >> s.paused >> s.cameraPath >> s.deformation >> s.snow >> s.largeOrigin
         >> s.raytracing >> s.capture >> s.time >> s.cameraTime >> s.yaw >> s.pitch
         >> s.distance >> s.targetX >> s.targetY >> s.targetZ;
      if (version == 1) { s.detailed = false; s.needleCards = false; }
      else if (version >= 2 && version <= 4) { in >> s.detailed >> s.needleCards; }
      if (version < 3) { s.night = s.vertexLighting = s.shaderEmission = false; }
      else { in >> s.night >> s.vertexLighting >> s.shaderEmission >> s.emissionShader >> s.emissionScale; }
      if (version >= 4) { in >> s.twinkle; }
      else { s.twinkle = false; }
      if (!in || magic != "shader_lab_state" || (version < 1 || version > 4) || s.cameraMode < 0 || s.cameraMode > 3
          || s.material < 0 || s.material >= kMaterialCount || !std::isfinite(s.time) || s.time < 0
          || !std::isfinite(s.cameraTime) || s.cameraTime < 0 || !std::isfinite(s.yaw)
          || !std::isfinite(s.pitch) || std::abs(s.pitch) > 1.4f || !std::isfinite(s.distance)
          || s.distance < 2 || s.distance > 80 || !std::isfinite(s.targetX)
          || !std::isfinite(s.targetY) || !std::isfinite(s.targetZ) || s.emissionShader < 0 || s.emissionShader >= kShaderCount
          || !std::isfinite(s.emissionScale) || s.emissionScale < 0 || s.emissionScale > 10000) {
        throw std::runtime_error("Invalid or unsupported lab state");
      }
      return s;
    }
  };

  inline uint64_t hashBytes(const void* data, size_t size) {
    uint64_t h = 14695981039346656037ull;
    auto bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) { h = (h ^ bytes[i]) * 1099511628211ull; }
    return h;
  }

  // SM2/3 instruction lengths exclude the instruction token; comment lengths are payload DWORDs.
  inline std::vector<DWORD> stripComments(const std::vector<DWORD>& input) {
    if (input.size() < 2 || (input[0] & 0xffff) != 0x0300
        || ((input[0] >> 16) != 0xfffe && (input[0] >> 16) != 0xffff)) {
      throw std::runtime_error("Expected a Shader Model 3 token stream");
    }
    std::vector<DWORD> output { input[0] };
    size_t cursor = 1;
    while (cursor < input.size()) {
      DWORD instruction = input[cursor];
      DWORD opcode = instruction & D3DSI_OPCODE_MASK;
      if (opcode == D3DSIO_END) {
        if (cursor + 1 != input.size()) { throw std::runtime_error("Trailing shader tokens"); }
        output.push_back(instruction);
        return output;
      }
      size_t length = opcode == D3DSIO_COMMENT
        ? 1 + ((instruction & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT)
        : 1 + ((instruction & D3DSI_INSTLENGTH_MASK) >> D3DSI_INSTLENGTH_SHIFT);
      if (length > input.size() - cursor) { throw std::runtime_error("Truncated shader instruction"); }
      if (opcode != D3DSIO_COMMENT) {
        output.insert(output.end(), input.begin() + cursor, input.begin() + cursor + length);
      }
      cursor += length;
    }
    throw std::runtime_error("Shader has no END instruction");
  }

  inline DirectX::XMMATRIX projection(float aspect) {
    return DirectX::XMMatrixPerspectiveFovLH(kPi / 3, aspect, 0.1f, 500.f);
  }

  inline DirectX::XMMATRIX view(const State& s) {
    using namespace DirectX;
    float yaw = s.cameraPath ? float(s.cameraTime * 0.35) + 0.35f : s.yaw;
    float pitch = s.cameraPath ? 0.20f + 0.13f * std::sin(float(s.cameraTime * 0.6)) : s.pitch;
    float origin = s.largeOrigin ? 100000.f : 0.f;
    XMVECTOR target = XMVectorSet(s.targetX + origin, s.targetY, s.targetZ, 1);
    XMVECTOR offset = XMVectorSet(std::sin(yaw) * std::cos(pitch) * s.distance,
      std::sin(pitch) * s.distance, -std::cos(yaw) * std::cos(pitch) * s.distance, 0);
    return XMMatrixLookAtLH(XMVectorAdd(target, offset), target, XMVectorSet(0, 1, 0, 0));
  }

  inline std::vector<DirectX::XMMATRIX> positionMatrices(int mode, DirectX::FXMMATRIX world,
      DirectX::CXMMATRIX camera, DirectX::CXMMATRIX proj) {
    using namespace DirectX;
    if (mode == 0) { return { world, camera, proj }; }
    if (mode == 1) { return { world, camera * proj }; }
    if (mode == 2) { return { world * camera, proj }; }
    return { world * camera * proj };
  }
}
