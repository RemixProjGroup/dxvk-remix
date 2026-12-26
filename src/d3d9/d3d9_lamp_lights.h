#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <vector>

#include "../util/util_vector.h"

namespace dxvk {

  // The vertex element types the lamp reads decode, with D3DDECLTYPE's values.
  enum class LampElementType : uint32_t {
    Float1 = 0,
    Float2 = 1,
    Float3 = 2,
    Float4 = 3,
    Color = 4,
    UByte4 = 5,
    Short2 = 6,
    Short4 = 7,
    UByte4N = 8,
    Short2N = 9,
    Short4N = 10,
    UShort2N = 11,
    UShort4N = 12,
    Float16x2 = 15,
    Float16x4 = 16,
  };

  inline float lampHalfToFloat(uint16_t half) {
    const uint32_t sign = uint32_t(half >> 15) << 31;
    const uint32_t exponent = (half >> 10) & 0x1f;
    const uint32_t mantissa = half & 0x3ff;
    if (exponent == 0) {
      const float value = std::ldexp(float(mantissa), -24);
      return sign ? -value : value;
    }
    uint32_t bits = sign;
    if (exponent == 31) {
      bits |= 0x7f800000u | (mantissa << 13);
    } else {
      bits |= ((exponent + 112) << 23) | (mantissa << 13);
    }
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  }

  // The number of bytes of a vertex element of the type.
  // Returns 0 for a type the decoder does not read.
  inline uint32_t lampElementSize(uint32_t type) {
    switch (LampElementType(type)) {
    case LampElementType::Float1: return 4;
    case LampElementType::Float2: return 8;
    case LampElementType::Float3: return 12;
    case LampElementType::Float4: return 16;
    case LampElementType::Short4:
    case LampElementType::Short4N:
    case LampElementType::UShort4N:
    case LampElementType::Float16x4: return 8;
    case LampElementType::Color:
    case LampElementType::UByte4:
    case LampElementType::UByte4N:
    case LampElementType::Short2:
    case LampElementType::Short2N:
    case LampElementType::UShort2N:
    case LampElementType::Float16x2: return 4;
    }
    return 0;
  }

  // Decodes a vertex element as the vertex shader's input register sees it. Components the type does not have are 0, and
  // a missing w is 1.
  // Returns false for a type the decoder does not read.
  inline bool decodeVertexElement(uint32_t type, const uint8_t* pElement, std::array<float, 4>& value) {
    value = { 0.f, 0.f, 0.f, 1.f };
    const auto shorts = [&](uint32_t count, float scale, bool isSigned) {
      for (uint32_t i = 0; i < count; ++i) {
        if (isSigned) {
          int16_t raw;
          std::memcpy(&raw, pElement + 2 * i, sizeof(raw));
          value[i] = scale == 1.f ? float(raw) : (std::max)(float(raw) / scale, -1.f);
        } else {
          uint16_t raw;
          std::memcpy(&raw, pElement + 2 * i, sizeof(raw));
          value[i] = float(raw) / scale;
        }
      }
    };
    switch (LampElementType(type)) {
    case LampElementType::Float1:
    case LampElementType::Float2:
    case LampElementType::Float3:
    case LampElementType::Float4:
      std::memcpy(value.data(), pElement, 4 * (type + 1));
      return true;
    case LampElementType::Color:
      // D3DCOLOR is stored as B, G, R, A bytes and read as R, G, B, A.
      value = { pElement[2] / 255.f, pElement[1] / 255.f, pElement[0] / 255.f, pElement[3] / 255.f };
      return true;
    case LampElementType::UByte4:
      value = { float(pElement[0]), float(pElement[1]), float(pElement[2]), float(pElement[3]) };
      return true;
    case LampElementType::UByte4N:
      value = { pElement[0] / 255.f, pElement[1] / 255.f, pElement[2] / 255.f, pElement[3] / 255.f };
      return true;
    case LampElementType::Short2: shorts(2, 1.f, true); return true;
    case LampElementType::Short4: shorts(4, 1.f, true); return true;
    case LampElementType::Short2N: shorts(2, 32767.f, true); return true;
    case LampElementType::Short4N: shorts(4, 32767.f, true); return true;
    case LampElementType::UShort2N: shorts(2, 65535.f, false); return true;
    case LampElementType::UShort4N: shorts(4, 65535.f, false); return true;
    case LampElementType::Float16x2:
    case LampElementType::Float16x4:
      for (uint32_t i = 0; i < (type == uint32_t(LampElementType::Float16x2) ? 2u : 4u); ++i) {
        uint16_t raw;
        std::memcpy(&raw, pElement + 2 * i, sizeof(raw));
        value[i] = lampHalfToFloat(raw);
      }
      return true;
    }
    return false;
  }

  // Reads a vertex position. A four-component position is homogeneous: x, y and z are divided by a w other than 0 and
  // 1, so a packed position whose w holds its scale (short4 x, y, z over w) reads as the shader places it.
  // Returns false for a type the decoder does not read, or a position that is not finite.
  inline bool readLampPosition(uint32_t type, const uint8_t* pElement, Vector3& position) {
    std::array<float, 4> value;
    if (!decodeVertexElement(type, pElement, value)) {
      return false;
    }
    if (value[3] != 0.f && value[3] != 1.f) {
      for (uint32_t i = 0; i < 3; ++i) {
        value[i] /= value[3];
      }
    }
    position = Vector3(value[0], value[1], value[2]);
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
  }

  // The mask-weighted centre of a mesh's vertices in object space: each vertex counts by its glow, and vertices that do
  // not glow do not count. See documentation/LampLights.md, "Where the light sits".
  struct LampCentre {
    Vector3 centre { 0.f, 0.f, 0.f };
    // The summed glow. Zero when no vertex glows.
    float weight = 0.f;
    uint32_t glowing = 0;
  };

  // A vertex glows when its glow is at least this share of the lamp colour.
  constexpr float kLampGlowFloor = 1e-3f;

  // pPositions points at the first vertex's position element. glow holds each vertex's measured glow.
  inline LampCentre lampMaskCentre(const uint8_t* pPositions, uint32_t positionStride, uint32_t positionType, const float* pGlow,
                                   uint32_t vertexCount) {
    LampCentre result;
    double sum[3] = { 0.0, 0.0, 0.0 };
    double weight = 0.0;
    for (uint32_t i = 0; i < vertexCount; ++i) {
      const float glow = pGlow[i];
      if (!(glow >= kLampGlowFloor) || !std::isfinite(glow)) {
        continue;
      }
      Vector3 position;
      if (!readLampPosition(positionType, pPositions + size_t(i) * positionStride, position)) {
        continue;
      }
      for (uint32_t axis = 0; axis < 3; ++axis) {
        sum[axis] += double(position[axis]) * glow;
      }
      weight += glow;
      ++result.glowing;
    }
    if (weight > 0.0) {
      result.centre = Vector3(float(sum[0] / weight), float(sum[1] / weight), float(sum[2] / weight));
      result.weight = float(weight);
    }
    return result;
  }

  // The share of light from a point that the triangles stop, over directions spread evenly on the sphere. Hits nearer
  // than start do not count, since the light leaves from a sphere of that radius. Both sides of a triangle stop it.
  inline float lampStoppedShare(const std::vector<Vector3>& positions, const std::vector<uint32_t>& triangles, const Vector3& from,
                                float start) {
    constexpr uint32_t kDirections = 192;
    uint32_t stopped = 0;
    for (uint32_t k = 0; k < kDirections; ++k) {
      const float y = 1.f - 2.f * (float(k) + 0.5f) / float(kDirections);
      const float ring = std::sqrt(1.f - y * y);
      const float turn = 10.1664074f * (float(k) + 0.5f);  // pi x (1 + sqrt 5)
      const Vector3 direction(ring * std::cos(turn), y, ring * std::sin(turn));
      for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
        const Vector3& corner = positions[triangles[t]];
        const Vector3 edge1 = positions[triangles[t + 1]] - corner;
        const Vector3 edge2 = positions[triangles[t + 2]] - corner;
        const Vector3 across = cross(direction, edge2);
        const float determinant = dot(edge1, across);
        if (std::abs(determinant) < 1e-14f) {
          continue;
        }
        const Vector3 offset = from - corner;
        const float u = dot(offset, across) / determinant;
        const Vector3 around = cross(offset, edge1);
        const float v = dot(direction, around) / determinant;
        if (u >= 0.f && v >= 0.f && u + v <= 1.f && dot(edge2, around) / determinant > start) {
          ++stopped;
          break;
        }
      }
    }
    return float(stopped) / float(kDirections);
  }

  // The most triangles a lamp mesh may have for its own shadow to be measured.
  constexpr size_t kLampMaxTriangles = 8192;

  // Where the light of a lamp mesh sits, all in one space whose up direction is given with length 1. The glow-weighted
  // centre, unless the lamp hangs and its own mesh traps the light there, such as under the top of a dome: then the
  // light moves straight down to just below the lowest glowing vertex. A lamp hangs when the centre of its glow is
  // in the lower half of the mesh. A standing lamp's foot can glow a little too, and below it is the table or floor.
  // radius is the light's. See documentation/LampLights.md, "Where the light sits".
  inline Vector3 lampLightPoint(const std::vector<Vector3>& positions, const std::vector<uint32_t>& triangles, const float* pGlow,
                                const Vector3& centre, const Vector3& up, float radius) {
    constexpr float kTrapped = 0.5f;
    constexpr float kGain = 0.2f;
    if (positions.empty() || triangles.size() < 3 || triangles.size() / 3 > kLampMaxTriangles || !(radius > 0.f)) {
      return centre;
    }
    float lowest = dot(positions[0], up);
    float highest = lowest;
    float lowestGlow = highest;
    bool glows = false;
    for (size_t i = 0; i < positions.size(); ++i) {
      const float height = dot(positions[i], up);
      lowest = std::min(lowest, height);
      highest = std::max(highest, height);
      if (pGlow[i] >= kLampGlowFloor && std::isfinite(pGlow[i])) {
        lowestGlow = glows ? std::min(lowestGlow, height) : height;
        glows = true;
      }
    }
    const float centreHeight = dot(centre, up);
    if (!glows || !(centreHeight - lowest < highest - centreHeight)) {
      return centre;
    }
    const float trapped = lampStoppedShare(positions, triangles, centre, radius);
    if (trapped <= kTrapped) {
      return centre;
    }
    const Vector3 below = centre + up * (lowestGlow - 1.5f * radius - centreHeight);
    return lampStoppedShare(positions, triangles, below, radius) + kGain <= trapped ? below : centre;
  }

  // A vertex's glow: how much the lamp colour adds to the shader's outputs, as the largest luminance of the difference
  // between its outputs with the lamp colour and with zero, over the lamp colour's luminance. The position output is
  // left out. See documentation/LampLights.md, "The glow".
  template<size_t Outputs>
  float lampGlow(const std::array<std::array<float, 4>, Outputs>& lit, const std::array<std::array<float, 4>, Outputs>& dark,
                 uint32_t positionSlot, float colorLuminance) {
    if (!(colorLuminance > 0.f)) {
      return 0.f;
    }
    float glow = 0.f;
    for (size_t slot = 0; slot < Outputs; ++slot) {
      if (slot == positionSlot) {
        continue;
      }
      const float difference = 0.2126f * std::abs(lit[slot][0] - dark[slot][0]) + 0.7152f * std::abs(lit[slot][1] - dark[slot][1]) +
                               0.0722f * std::abs(lit[slot][2] - dark[slot][2]);
      glow = (std::max)(glow, difference);
    }
    return glow / colorLuminance;
  }

  // The brightness of a lamp colour: its largest channel. A lamp whose colour is about zero is off.
  inline float lampBrightness(const Vector3& color) {
    const float peak = std::max(std::max(color.x, color.y), color.z);
    return std::isfinite(peak) ? peak : 0.f;
  }

  inline float lampLuminance(const Vector3& color) {
    const float luminance = 0.2126f * color.x + 0.7152f * color.y + 0.0722f * color.z;
    return std::isfinite(luminance) ? luminance : 0.f;
  }

  // The quadratic attenuation that gives a converted point light the intensity luminance x intensity. The light
  // conversion ends a light with a pure quadratic falloff where peak / (attenuation2 x d^2) falls to 1/255, and gives it
  // the intensity 0.01 x d^2 there, so the intensity is 2.55 x peak / attenuation2. See documentation/LampLights.md,
  // "Strength".
  // Returns 0 when the lamp gives no light.
  inline float lampAttenuation2(float peak, float luminance, float intensity) {
    const float wanted = luminance * intensity;
    if (!(peak > 0.f) || !(wanted > 0.f) || !std::isfinite(wanted)) {
      return 0.f;
    }
    return 2.55f * peak / wanted;
  }

  // One light of a lamp, in world space.
  struct LampLight {
    Vector3 position { 0.f, 0.f, 0.f };
    Vector3 color { 0.f, 0.f, 0.f };
    float attenuation2 = 0.f;
    float range = 0.f;
  };

  // Collects the lamp lights of a frame and decides which lights go to the scene, one for each lamp. Draws are matched by
  // where their mesh is placed, so all parts of a lamp count together, and a lamp that changes its detail mesh keeps the
  // place of its light. A lamp that is switched off is still drawn, with a lamp colour of zero, which ends its light, while
  // a lamp out of view is not drawn at all and keeps it.
  // The lights have to reach the scene before the frame is ray traced, since the scene takes a light that was last
  // sent one frame earlier for one that moved. See documentation/LampLights.md, "On and off".
  class LampLightFrame {
  public:
    // A light at most this far from the known light of the same placement is that light, from another detail mesh or
    // another part of the lamp. Farther away, another lamp stands in the same place.
    static constexpr float kSameLamp = 0.25f;
    static constexpr size_t kMaxLights = 256;

    struct Lights {
      std::vector<LampLight> lights;
      // The positions of lights that ended.
      std::vector<Vector3> released;
    };

    // A draw of a mesh placed at placement gives a light.
    void lit(const Vector3& placement, const LampLight& light) {
      if (!placed(placement)) {
        m_unplaced.push_back(light);
        return;
      }
      const auto [entry, added] = m_drawnAt.try_emplace(cell(placement), m_drawn.size());
      if (added) {
        m_drawn.push_back({ cell(placement), {}, false });
      }
      Drawn& drawn = m_drawn[entry->second];
      if (drawn.carried) {
        drawn.carried = false;
        drawn.lights.clear();
      }
      drawn.lights.push_back(light);
    }

    // A draw of a mesh placed at placement has a lamp colour of zero.
    void off(const Vector3& placement) {
      if (!placed(placement)) {
        return;
      }
      m_off.insert(cell(placement));
      const auto found = m_drawnAt.find(cell(placement));
      if (found != m_drawnAt.end() && m_drawn[found->second].carried) {
        m_drawn[found->second].lights.clear();
      }
    }

    // Takes the lights to send before the frame is ray traced. Lamps drawn after this go with the next frame's lights.
    // Returns nothing when the frame's lights were taken already.
    Lights submit() {
      Lights result;
      if (m_submitted) {
        return result;
      }
      m_submitted = true;
      if (m_known.size() > 4096) {
        m_known.clear();
      }
      for (const Drawn& drawn : m_drawn) {
        if (drawn.lights.empty()) {
          continue;
        }
        LampLight light = drawn.lights.front();
        const auto [known, added] = m_known.try_emplace(drawn.cell, light.position);
        if (!added) {
          const auto same = std::find_if(drawn.lights.begin(), drawn.lights.end(),
                                         [&](const LampLight& part) { return isNear(part.position, known->second, kSameLamp); });
          if (same != drawn.lights.end()) {
            light = *same;
            light.position = known->second;
          } else {
            result.released.push_back(known->second);
            known->second = light.position;
          }
        }
        add(result.lights, light);
      }
      for (const LampLight& light : m_unplaced) {
        add(result.lights, light);
      }
      for (const Cell& key : m_off) {
        const auto drawn = m_drawnAt.find(key);
        const auto known = m_known.find(key);
        if (known != m_known.end() && (drawn == m_drawnAt.end() || m_drawn[drawn->second].lights.empty())) {
          result.released.push_back(known->second);
          m_known.erase(known);
        }
      }
      result.released.erase(std::remove_if(result.released.begin(), result.released.end(), [&](const Vector3& position) {
        return std::any_of(result.lights.begin(), result.lights.end(),
                           [&](const LampLight& light) { return isNear(light.position, position, kSameLight); });
      }), result.released.end());
      clearDraws();
      return result;
    }

    // Ends the frame. Returns the lights of a frame that was not ray traced yet, and nothing otherwise: lamps drawn since
    // then stay for the next frame.
    Lights endFrame() {
      const Lights result = submit();
      m_submitted = false;
      for (Drawn& drawn : m_drawn) {
        drawn.carried = true;
      }
      return result;
    }

    // Forgets every lamp, also the lights that were sent.
    void reset() {
      m_known.clear();
      m_submitted = false;
      clearDraws();
    }

  private:
    using Cell = std::array<int32_t, 3>;

    struct Drawn {
      Cell cell;
      std::vector<LampLight> lights;
      // Drawn after the last frame's lights were taken.
      bool carried = false;
    };

    // The scene takes two lights this close for one.
    static constexpr float kSameLight = 0.02f;

    static Cell cell(const Vector3& p) {
      return { int32_t(std::lround(p.x * 100.f)), int32_t(std::lround(p.y * 100.f)), int32_t(std::lround(p.z * 100.f)) };
    }
    // Meshes stored in world space share the placement zero, which names no lamp.
    static bool placed(const Vector3& p) {
      return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && cell(p) != Cell {};
    }
    static bool isNear(const Vector3& a, const Vector3& b, float distance) {
      return lengthSqr(a - b) < distance * distance;
    }
    static void add(std::vector<LampLight>& lights, const LampLight& light) {
      const bool known = std::any_of(lights.begin(), lights.end(),
                                     [&](const LampLight& other) { return isNear(other.position, light.position, kSameLight); });
      if (!known && lights.size() < kMaxLights) {
        lights.push_back(light);
      }
    }
    void clearDraws() {
      m_drawn.clear();
      m_drawnAt.clear();
      m_unplaced.clear();
      m_off.clear();
    }

    // The light position of each placement, kept while the lamp is not drawn.
    std::map<Cell, Vector3> m_known;
    // The lit lamps since the last lights were taken, in draw order.
    std::vector<Drawn> m_drawn;
    std::map<Cell, size_t> m_drawnAt;
    std::vector<LampLight> m_unplaced;
    std::set<Cell> m_off;
    bool m_submitted = false;
  };

}
