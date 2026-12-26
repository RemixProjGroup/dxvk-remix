#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "../../../src/dxso/dxso_colour_form.h"

namespace dxvk {
  Logger Logger::s_instance("test_colour_form.log");
}

namespace {
  using namespace dxvk;

  void require(bool condition, const char* message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }
  bool closeTo(float a, float b) {
    return std::fabs(a - b) < 1e-4f;
  }

  enum Type : uint32_t { kTemp = 0, kInput = 1, kConst = 2, kTexture = 3, kOutput = 6, kColorOut = 8, kSampler = 10 };
  enum Op : uint32_t { kMov = 1, kAdd = 2, kMad = 4, kMul = 5, kRsq = 7, kDp3 = 8, kDp4 = 9, kMax = 11, kLrp = 18, kDcl = 31, kNrm = 36, kTex = 66, kDef = 81 };

  constexpr uint32_t kXyzw = 0xE4;
  constexpr uint32_t kXxxx = 0x00;
  constexpr uint32_t kWwww = 0xFF;
  constexpr uint32_t kSaturate = 1u << 20;

  uint32_t reg(uint32_t type, uint32_t num) {
    return 0x80000000u | ((type & 7u) << 28) | ((type & 0x18u) << 8) | num;
  }
  uint32_t dst(uint32_t type, uint32_t num, uint32_t mask = 0xF) { return reg(type, num) | (mask << 16); }
  uint32_t src(uint32_t type, uint32_t num, uint32_t swizzle = kXyzw, bool negate = false) {
    return reg(type, num) | (swizzle << 16) | (negate ? (1u << 24) : 0u);
  }
  using Code = std::vector<uint32_t>;
  void emit(Code& code, uint32_t op, std::initializer_list<uint32_t> words) {
    code.push_back(op | (uint32_t(words.size()) << 24));
    code.insert(code.end(), words);
  }
  void def(Code& code, uint32_t num, float x, float y, float z, float w) {
    const float values[4] = { x, y, z, w };
    code.push_back(kDef | (5u << 24));
    code.push_back(dst(kConst, num));
    for (const float value : values) {
      uint32_t bits;
      std::memcpy(&bits, &value, sizeof(bits));
      code.push_back(bits);
    }
  }

  // Shader model 2 pixel shaders.
  DxsoColourForm analyze(Code code) {
    code.push_back(0x0000ffffu);
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, 0, 2 };
    return analyzeColourForm(info, DxsoCodeIter(code.data()));
  }

  // The draw's constants c0 to c15.
  struct Constants {
    float values[16][4] = {};
    Constants& set(uint32_t num, float x, float y, float z, float w) {
      values[num][0] = x;
      values[num][1] = y;
      values[num][2] = z;
      values[num][3] = w;
      return *this;
    }
  };
  DxsoSeeThrough through(const DxsoColourForm& form, uint32_t targets, const Constants& constants, bool blended = false) {
    return dxsoSeeThrough(form, targets, blended, &constants.values[0][0], 16);
  }

  // s1 holds the copy of the scene, read at t1. c10 is the object's colour.
  // A floating marker: scene * c10 * 0.8 + c10 * 0.2 + a reflection from the cube s0.
  Code markerShader() {
    Code code;
    def(code, 1, 0.8f, 0.2f, 0.f, 0.4f);
    emit(code, kTex, { dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    emit(code, kTex, { dst(kTemp, 1), src(kTexture, 2), src(kSampler, 0) });
    emit(code, kMul, { dst(kTemp, 0), src(kTemp, 0), src(kConst, 10) });
    emit(code, kMul, { dst(kTemp, 0), src(kTemp, 0), src(kConst, 1, kXxxx) });
    emit(code, kMad, { dst(kTemp, 0), src(kConst, 10), src(kConst, 1, 0x55), src(kTemp, 0) });
    emit(code, kAdd, { dst(kTemp, 0, 0x7), src(kTemp, 0), src(kTemp, 1) });
    emit(code, kMov, { dst(kTemp, 0, 0x8), src(kConst, 1, kWwww) });
    emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
    return code;
  }

  // A drinking glass: lrp(c10.w, c10, scene) + a reflection. With edges, the weight falls from c10.w at the middle to
  // c10.w * (1 - c15.x) at the edges by how far the surface faces the camera.
  Code glassShader(bool edges, bool normalised = true) {
    Code code;
    emit(code, kTex, { dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    emit(code, kTex, { dst(kTemp, 1), src(kTexture, 2), src(kSampler, 0) });
    emit(code, kMov, { dst(kTemp, 2), src(kConst, 10) });
    if (edges) {
      // The view direction t4 by its own length, the normal t3 by nrm.
      emit(code, kDp3, { dst(kTemp, 3, 0x8), src(kTexture, 4), src(kTexture, 4) });
      emit(code, kRsq, { dst(kTemp, 3, 0x8), src(kTemp, 3, kWwww) });
      emit(code, kMul, { dst(kTemp, 3, 0x7), src(kTemp, 3, kWwww), src(kTexture, 4) });
      if (normalised) {
        emit(code, kNrm, { dst(kTemp, 4, 0x7), src(kTexture, 3) });
      } else {
        emit(code, kMov, { dst(kTemp, 4, 0x7), src(kTexture, 3) });
      }
      emit(code, kDp3, { dst(kTemp, 3, 0x8) | kSaturate, src(kTemp, 4), src(kTemp, 3) });
      emit(code, kMad, { dst(kTemp, 4), src(kTemp, 3, kWwww), src(kConst, 10), src(kConst, 10, kXyzw, true) });
      emit(code, kMad, { dst(kTemp, 2), src(kConst, 15, kXxxx), src(kTemp, 4), src(kTemp, 2) });
    }
    emit(code, kLrp, { dst(kTemp, 0, 0x7), src(kTemp, 2, kWwww), src(kTemp, 2), src(kTemp, 0) });
    emit(code, kAdd, { dst(kTemp, 0, 0x7), src(kTemp, 0), src(kTemp, 1) });
    emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
    return code;
  }

  // A lamp shade: c15.w * (paint s4 * light t5 - scene) + scene. With an outline, the weight is c15.w * the paint's alpha.
  Code shadeShader(bool outline) {
    Code code;
    emit(code, kTex, { dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    emit(code, kTex, { dst(kTemp, 1), src(kTexture, 0), src(kSampler, 4) });
    emit(code, kMul, { dst(kTemp, 2, 0x8), src(kTemp, 1, kWwww), src(kConst, 15, kWwww) });
    emit(code, kMul, { dst(kTemp, 1, 0x7), src(kTemp, 1), src(kTexture, 5) });
    emit(code, kAdd, { dst(kTemp, 1, 0x7), src(kTemp, 1), src(kTemp, 0, kXyzw, true) });
    emit(code, kMad, { dst(kTemp, 0, 0x7), outline ? src(kTemp, 2, kWwww) : src(kConst, 15, kWwww), src(kTemp, 1), src(kTemp, 0) });
    emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
    return code;
  }

  void testGlass() {
    const Constants green = Constants().set(10, 0.f, 0.79f, 0.f, 1.f);
    const DxsoSeeThrough marker = through(analyze(markerShader()), 1u << 1, green);
    require(marker.kind == DxsoSeeThrough::Kind::Glass, "Marker: it is not glass.");
    require(closeTo(marker.tint[0], 0.f) && closeTo(marker.tint[1], 0.79f) && closeTo(marker.tint[2], 0.f), "Marker: wrong tint.");
    require(closeTo(marker.opacity, 1.f - 0.8f * 0.79f), "Marker: wrong share of its own colour.");

    const Constants blue = Constants().set(10, 0.33f, 0.45f, 0.5f, 0.38f).set(15, 0.25f, 0.f, 0.f, 0.f);
    for (const bool edges : { false, true }) {
      const DxsoSeeThrough glass = through(analyze(glassShader(edges)), 1u << 1, blue);
      require(glass.kind == DxsoSeeThrough::Kind::Glass && closeTo(glass.opacity, 0.38f), "Glass: wrong share of its own colour.");
      require(closeTo(glass.tint[0], 0.62f + 0.38f * 0.33f) && closeTo(glass.tint[2], 0.62f + 0.38f * 0.5f), "Glass: wrong tint.");
    }
    require(through(analyze(glassShader(true, false)), 1u << 1, blue).kind == DxsoSeeThrough::Kind::None,
            "Glass: a weight from a vector of unknown length is taken for a constant.");
    // A black colour of weight zero is clear glass.
    const DxsoSeeThrough clear = through(analyze(glassShader(false)), 1u << 1, Constants());
    require(clear.kind == DxsoSeeThrough::Kind::Glass && closeTo(clear.opacity, 0.f) && closeTo(clear.tint[1], 1.f), "Glass: clear glass is not clear.");
  }

  void testPaint() {
    const Constants dome = Constants().set(15, 0.f, 0.f, 0.f, 0.3f);
    const DxsoColourForm plain = analyze(shadeShader(false));
    const DxsoSeeThrough shade = through(plain, 1u << 1, dome);
    require(shade.kind == DxsoSeeThrough::Kind::Paint && closeTo(shade.opacity, 0.3f) && shade.alphaSampler < 0, "Shade: wrong share of its paint.");
    require(closeTo(through(plain, 1u << 1, Constants().set(15, 0.f, 0.f, 0.f, 1.f)).opacity, 1.f), "Shade: a full one is not solid.");

    const DxsoSeeThrough outline = through(analyze(shadeShader(true)), 1u << 1, dome);
    require(outline.kind == DxsoSeeThrough::Kind::Paint && closeTo(outline.opacity, 0.3f) && outline.alphaSampler == 4,
            "Shade: the outline in the paint's alpha is not found.");

    require(through(plain, 1u << 4, dome).kind == DxsoSeeThrough::Kind::None, "Shade: the paint is taken for the scene.");
    require(through(plain, 0, dome).kind == DxsoSeeThrough::Kind::None, "Shade: it is see-through without a copy of the scene.");
  }

  void testNotMixed() {
    const Constants constants = Constants().set(10, 0.5f, 0.5f, 0.5f, 0.5f);
    // The sea weighs the scene by a value of the pixel.
    Code sea;
    emit(sea, kTex, { dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    emit(sea, kLrp, { dst(kTemp, 0), src(kTexture, 2, kXxxx), src(kConst, 10), src(kTemp, 0) });
    emit(sea, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
    require(through(analyze(sea), 1u << 1, constants).kind == DxsoSeeThrough::Kind::None, "Sea: a share that varies is taken for a constant.");
    // A pool adds its reflection to the whole scene.
    Code pool;
    emit(pool, kTex, { dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    emit(pool, kMad, { dst(kTemp, 0), src(kConst, 10), src(kTexture, 2, kXxxx), src(kTemp, 0) });
    emit(pool, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
    require(through(analyze(pool), 1u << 1, constants).kind == DxsoSeeThrough::Kind::None, "Pool: an unweakened scene is taken for glass.");
    // Only red of the scene in every channel, as from a depth or a mask, is no copy of it.
    Code grey;
    emit(grey, kTex, { dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    emit(grey, kMul, { dst(kTemp, 0), src(kTemp, 0, kXxxx), src(kConst, 10) });
    emit(grey, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
    require(through(analyze(grey), 1u << 1, constants).kind == DxsoSeeThrough::Kind::None, "Grey: one channel is taken for a copy of the scene.");
  }

  // A window pane: colour c8 plus a reflection, alpha c8.w, or that faded toward the edges, or the alpha of a texture.
  void testConstantAlpha() {
    const auto pane = [](uint32_t alpha) {
      Code code;
      emit(code, kTex, { dst(kTemp, 0), src(kTexture, 1), src(kSampler, 0) });
      emit(code, kAdd, { dst(kTemp, 0, 0x7), src(kTemp, 0), src(kConst, 8) });
      emit(code, kMov, { dst(kTemp, 0, 0x8), src(kConst, 8, kWwww) });
      if (alpha == 1) {
        emit(code, kNrm, { dst(kTemp, 1, 0x7), src(kTexture, 3) });
        emit(code, kNrm, { dst(kTemp, 2, 0x7), src(kTexture, 4) });
        emit(code, kDp3, { dst(kTemp, 1, 0x8) | kSaturate, src(kTemp, 1), src(kTemp, 2) });
        emit(code, kMul, { dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww), src(kTemp, 1, kWwww) });
      } else if (alpha == 2) {
        emit(code, kTex, { dst(kTemp, 1), src(kTexture, 0), src(kSampler, 4) });
        emit(code, kMul, { dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww), src(kTemp, 1, kWwww) });
      } else if (alpha == 3) {
        emit(code, kMov, { dst(kTemp, 0, 0x8), src(kInput, 0, kWwww) });
      }
      emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
      return analyze(code);
    };
    float alpha = -1.f;
    for (const float opacity : { 0.3f, 0.5f, 0.75f }) {
      const Constants constants = Constants().set(8, 0.1f, 0.1f, 0.1f, opacity);
      require(dxsoConstantAlpha(pane(0), &constants.values[0][0], 16, alpha) && closeTo(alpha, opacity), "Pane: its own opacity is not read.");
      require(dxsoConstantAlpha(pane(1), &constants.values[0][0], 16, alpha) && closeTo(alpha, opacity), "Pane: an opacity by the view is not read.");
      require(!dxsoConstantAlpha(pane(2), &constants.values[0][0], 16, alpha), "Pane: a texture's alpha is taken for one value.");
      // The fade of a tree near the camera comes with the vertices, and solidFadingObjects keeps such a draw.
      require(!dxsoConstantAlpha(pane(3), &constants.values[0][0], 16, alpha), "Pane: a fade of the vertices is taken for one value.");
    }
    require(!dxsoConstantAlpha(DxsoColourForm(), nullptr, 0, alpha), "Pane: guessed for a shader that was not followed.");
  }

  // Eyelashes: colour c9, alpha s0's alpha times c0.w. Variants take the colour or the alpha from somewhere else.
  void testFlatPaint() {
    const auto lash = [](uint32_t variant) {
      Code code;
      emit(code, kTex, { dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
      emit(code, kMul, { dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww), src(kConst, 0, kWwww) });
      if (variant == 1) {
        emit(code, kMul, { dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww), src(kInput, 0, kWwww) });
      } else if (variant == 2) {
        emit(code, kAdd, { dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww), src(kConst, 1, kWwww) });
      } else if (variant == 3) {
        emit(code, kTex, { dst(kTemp, 1), src(kTexture, 0), src(kSampler, 1) });
        emit(code, kMul, { dst(kTemp, 0, 0x8), src(kTemp, 0, kWwww), src(kTemp, 1, kWwww) });
      }
      if (variant == 4) {
        emit(code, kMul, { dst(kTemp, 0, 0x7), src(kConst, 9), src(kInput, 0) });
      } else if (variant != 5) {
        emit(code, kMov, { dst(kTemp, 0, 0x7), src(kConst, 9) });
      }
      emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
      return analyze(code);
    };
    const Constants constants = Constants().set(0, 0.f, 0.f, 0.f, 0.8f).set(1, 0.f, 0.f, 0.f, 0.1f).set(9, 0.f, 0.1f, 0.2f, 0.f);
    const float* pConstants = &constants.values[0][0];
    DxsoFlatPaint paint;
    require(dxsoFlatPaint(lash(0), pConstants, 16, paint) && paint.sampler == 0 && closeTo(paint.opacity, 0.8f) && closeTo(paint.colour[0], 0.f) &&
            closeTo(paint.colour[2], 0.2f), "Lash: its colour and outline are not read.");
    const char* messages[] = { "Lash: an alpha of the vertices is taken for an outline.", "Lash: an alpha with an offset is taken for an outline.",
                               "Lash: two outlines are taken for one.", "Lash: a lit colour is taken for a constant.", "Lash: a texture's colour is taken for a constant." };
    for (uint32_t variant = 1; variant <= 5; ++variant) {
      require(!dxsoFlatPaint(lash(variant), pConstants, 16, paint), messages[variant - 1]);
    }
    require(dxsoMayBeFlatPaint(lash(0)), "Lash: ruled out without its constants.");
    require(!dxsoMayBeFlatPaint(lash(4)) && !dxsoMayBeFlatPaint(lash(5)) && !dxsoMayBeFlatPaint(DxsoColourForm()),
            "Lash: a lit or textured colour is not ruled out without its constants.");
    float alpha = 0.f;
    require(!dxsoConstantAlpha(lash(0), pConstants, 16, alpha) && through(lash(0), 1u, constants).kind == DxsoSeeThrough::Kind::None,
            "Lash: another rule answers for it too.");
  }

  // A mirror: lrp(v1.x, c0, cube s0 read along the reflection of t1 at the normal t0). Variants add a colour of their own,
  // scale the reflection, or read the cube by the view alone, as a sky does.
  void testMirror() {
    const auto mirror = [](uint32_t variant) {
      Code code;
      if (variant == 3) {
        emit(code, kMov, { dst(kTemp, 0), src(kTexture, 1) });
      } else {
        emit(code, kDp3, { dst(kTemp, 1, 0x8), src(kTexture, 0), src(kTexture, 1) });
        emit(code, kMad, { dst(kTemp, 0), src(kTexture, 0), src(kTemp, 1, kWwww), src(kTexture, 1, kXyzw, true) });
      }
      emit(code, kTex, { dst(kTemp, 1), src(kTemp, 0), src(kSampler, 0) });
      if (variant == 2) {
        emit(code, kMul, { dst(kTemp, 1), src(kTemp, 1), src(kConst, 1) });
      }
      emit(code, kLrp, { dst(kTemp, 0, 0x7), src(kInput, 1, kXxxx), src(kConst, 0), src(kTemp, 1) });
      if (variant == 1) {
        emit(code, kAdd, { dst(kTemp, 0, 0x7), src(kTemp, 0), src(kConst, 2) });
      }
      emit(code, kMov, { dst(kTemp, 0, 0x8), src(kConst, 1, kWwww) });
      emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
      return analyze(code);
    };
    DxsoInputReach vs;
    vs.valid = true;
    for (uint32_t index = 0; index < 2; ++index) {
      DxsoInputReach::Reach reach;
      reach.inputs.set(dxsoSemanticKey(index == 0 ? DxsoUsage::Normal : DxsoUsage::Position, 0));
      vs.outputs.emplace_back(dxsoSemanticKey(DxsoUsage::Texcoord, index), reach);
    }
    require(dxsoMirrorSampler(mirror(0), vs) == 0, "Mirror: its reflection is not found.");
    require(dxsoMirrorSampler(mirror(1), vs) < 0, "Mirror: a surface with a colour of its own is taken for one.");
    require(dxsoMirrorSampler(mirror(2), vs) < 0, "Mirror: a weakened reflection is taken for one.");
    require(dxsoMirrorSampler(mirror(3), vs) < 0, "Mirror: a sky is taken for one.");
    vs.valid = false;
    require(dxsoMirrorSampler(mirror(0), vs) < 0, "Mirror: guessed for a vertex shader that was not followed.");
  }

  // A draw the game blends, such as a tree that fades out near the camera, belongs to the rules for blended draws alone
  // (rtx.worldSpaceCapture.solidFadingObjects), whatever its shader reads. The same shader without a blend is this rule's.
  void testBlendedDraws() {
    const Constants fading = Constants().set(10, 0.2f, 0.2f, 0.2f, 0.4f).set(15, 0.f, 0.f, 0.f, 0.4f);
    for (const Code& code : { shadeShader(false), shadeShader(true), glassShader(false), markerShader() }) {
      const DxsoColourForm form = analyze(code);
      require(through(form, 1u << 1, fading).kind != DxsoSeeThrough::Kind::None, "Blended draws: the solid draw has no answer.");
      require(through(form, 1u << 1, fading, true).kind == DxsoSeeThrough::Kind::None, "Blended draws: a blended draw has two answers.");
    }
  }

  // The scene is read where the pixel is: from the vertex position, not from the mesh's own texcoords.
  void testPositionSamplers() {
    const DxsoColourForm form = analyze(shadeShader(false));
    DxsoInputReach vs;
    vs.valid = true;
    const auto output = [&](uint32_t index, std::initializer_list<DxsoUsage> inputs) {
      DxsoInputReach::Reach reach;
      for (const DxsoUsage usage : inputs) {
        reach.inputs.set(dxsoSemanticKey(usage, 0));
      }
      vs.outputs.emplace_back(dxsoSemanticKey(DxsoUsage::Texcoord, index), reach);
    };
    output(0, { DxsoUsage::Texcoord });
    output(1, { DxsoUsage::Position, DxsoUsage::BlendIndices });
    require(dxsoPositionSamplers(form, vs) == 1u << 1, "Coordinates: the copy of the scene is not told from the paint.");
    require(dxsoMeshSamplers(form, vs) == 1u << 4, "Coordinates: the copy of the scene is taken for a picture on the mesh.");
    vs.outputs.clear();
    output(0, { DxsoUsage::Texcoord });
    output(1, { DxsoUsage::Texcoord });
    require(dxsoPositionSamplers(form, vs) == 0, "Coordinates: a screen in the world is taken for a copy of the scene.");
    require(dxsoMeshSamplers(form, vs) == ((1u << 1) | (1u << 4)), "Coordinates: a screen in the world is not found.");
    vs.valid = false;
    require(dxsoMeshSamplers(form, vs) == 0, "Coordinates: a screen is guessed for a vertex shader that was not followed.");
    require(dxsoPositionSamplers(form, vs) == 0, "Coordinates: guessed for a vertex shader that was not followed.");
  }

  // Water: the copy of the scene s1 is read at t1 plus the normal map s0's texel times c0.x (the refraction), then mixed
  // with a reflection s2, read at the same bent place, by a weight of the pixel (t2.x, as a Fresnel term). Variants: 1 reads the copy unbent, 2 mixes
  // its brightness alone into every channel, 3 bends it by its own texel, 4 bends a paint s3 instead of the copy, 5 adds a
  // lit paint of its own, 6 bends it by the normal map's alpha alone, 7 shows it whole with a texture's alpha as its own,
  // as a heat haze does.
  Code waterShader(uint32_t variant) {
    Code code;
    emit(code, kTex, { dst(kTemp, 0), src(kTexture, 0), src(kSampler, 0) });
    if (variant == 3) {
      emit(code, kTex, { dst(kTemp, 0), src(kTexture, 1), src(kSampler, 1) });
    }
    emit(code, kMad, { dst(kTemp, 1, 0x3), variant == 6 ? src(kTemp, 0, kWwww) : src(kTemp, 0), src(kConst, 0, kXxxx), src(kTexture, 1) });
    emit(code, kMov, { dst(kTemp, 1, 0xC), src(kTexture, 1) });
    const uint32_t copy = variant == 4 ? 3 : 1;
    if (variant == 1) {
      emit(code, kTex, { dst(kTemp, 2), src(kTexture, 1), src(kSampler, copy) });
    } else {
      emit(code, kTex, { dst(kTemp, 2), src(kTemp, 1), src(kSampler, copy) });
    }
    if (variant == 4) {
      emit(code, kTex, { dst(kTemp, 4), src(kTexture, 1), src(kSampler, 1) });
      emit(code, kMul, { dst(kTemp, 2), src(kTemp, 2), src(kTemp, 4) });
    }
    if (variant == 2) {
      emit(code, kDp3, { dst(kTemp, 2), src(kTemp, 2), src(kConst, 1) });
    }
    emit(code, kTex, { dst(kTemp, 3), src(kTemp, 1), src(kSampler, 2) });
    emit(code, kLrp, { dst(kTemp, 0, 0x7), src(kTexture, 2, kXxxx), src(kTemp, 3), src(kTemp, 2) });
    if (variant == 5) {
      // A paint s3 at the mesh's coordinates t0, lit by t3.
      emit(code, kTex, { dst(kTemp, 4), src(kTexture, 0), src(kSampler, 3) });
      emit(code, kMul, { dst(kTemp, 4), src(kTemp, 4), src(kTexture, 3) });
      emit(code, kAdd, { dst(kTemp, 0, 0x7), src(kTemp, 0), src(kTemp, 4) });
    }
    if (variant == 7) {
      emit(code, kMov, { dst(kTemp, 0, 0x7), src(kTemp, 2) });
      emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
      return code;
    }
    emit(code, kMov, { dst(kTemp, 0, 0x8), src(kConst, 1, kWwww) });
    emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 0) });
    return code;
  }

  // A vertex shader 1.1, whose instructions carry no length: oT1 is the position, oT0 the mesh's texcoord.
  void testOldVertexShader() {
    const uint32_t code[] = {
      kDcl, 0x80000000u | uint32_t(DxsoUsage::Position), dst(kInput, 0),
      kDcl, 0x80000000u | uint32_t(DxsoUsage::Texcoord), dst(kInput, 1),
      kMov, dst(kOutput, 1), src(kInput, 0),
      kDp4, dst(kTemp, 0, 0x1), src(kConst, 0), src(kInput, 1),
      kMad, dst(kOutput, 0), src(kTemp, 0, kXxxx), src(kConst, 1), src(kInput, 1),
      0x0000ffffu,
    };
    const DxsoInputReach vs = analyzeInputReach({ DxsoProgramType::VertexShader, 1, 1 }, DxsoCodeIter(code));
    require(vs.valid, "Vertex shader 1.1: it is not followed.");
    const DxsoInputReach::Reach* pPosition = vs.output(dxsoSemanticKey(DxsoUsage::Texcoord, 1));
    const DxsoInputReach::Reach* pTexcoord = vs.output(dxsoSemanticKey(DxsoUsage::Texcoord, 0));
    require(pPosition != nullptr && pPosition->inputs.count() == 1 && pPosition->inputs[dxsoSemanticKey(DxsoUsage::Position, 0)],
            "Vertex shader 1.1: the position does not reach its output.");
    require(pTexcoord != nullptr && pTexcoord->inputs.count() == 1 && pTexcoord->inputs[dxsoSemanticKey(DxsoUsage::Texcoord, 0)],
            "Vertex shader 1.1: the texcoord does not reach its output.");
    const DxsoColourForm sea = analyze(waterShader(0));
    require(dxsoPositionSamplers(sea, vs) == ((1u << 1) | (1u << 2)), "Vertex shader 1.1: the copy of the scene is not found.");
    require((dxsoMeshSamplers(sea, vs) & 6u) == 0, "Vertex shader 1.1: a bent copy of the scene is taken for a picture on the mesh.");
    require(!analyzeInputReach({ DxsoProgramType::PixelShader, 1, 1 }, DxsoCodeIter(code)).valid, "Pixel shader 1.1: it is followed.");
  }

  void testWater() {
    const DxsoColourForm sea = analyze(waterShader(0));
    const DxsoWater water = dxsoWater(sea, 1u << 1, false);
    require(water.valid && water.copySampler == 1 && water.bendSamplers == 1u, "Water: the bent copy of the scene is not found.");
    require(water.normalSamplers == 1u, "Water: the normal map that bends the copy by its x and y is not a normal map.");
    {
      const DxsoWater alpha = dxsoWater(analyze(waterShader(6)), 1u << 1, false);
      require(alpha.valid && alpha.bendSamplers == 1u && alpha.normalSamplers == 0u,
              "Water: a texture that bends the copy by its alpha alone is taken for a normal map.");
    }
    require(dxsoWater(sea, (1u << 1) | (1u << 2), false).valid, "Water: a second render target, the reflection, hides it.");
    require(dxsoWater(sea, 1u << 1, true).valid, "Water: water that fades out at the shore is not water.");
    require(!dxsoWater(analyze(waterShader(7)), 1u << 1, true).valid, "Water: a heat haze is taken for water.");
    require(!dxsoWater(sea, 0, false).valid, "Water: it is water without a copy of the scene.");
    require(!dxsoWater(sea, 1u << 0, false).valid, "Water: the normal map is taken for the copy.");
    require(!dxsoWater(sea, (1u << 0) | (1u << 1), false).valid, "Water: a render target bends the copy.");
    require(dxsoSeeThrough(sea, 1u << 1, false, nullptr, 0).kind == DxsoSeeThrough::Kind::None, "Water: the glass rule answers too.");
    require(!dxsoWater(analyze(waterShader(1)), 1u << 1, false).valid, "Water: an unbent copy, as glass reads it, is taken for water.");
    require(!dxsoWater(analyze(waterShader(2)), 1u << 1, false).valid, "Water: the brightness of the copy is taken for the scene.");
    require(!dxsoWater(analyze(waterShader(3)), 1u << 1, false).valid, "Water: a copy bent by its own texel is taken for water.");
    require(!dxsoWater(analyze(waterShader(4)), 1u << 1, false).valid, "Water: a bent paint is taken for the copy of the scene.");
    require(!dxsoWater(analyze(waterShader(5)), 1u << 1, false).valid, "Water: a painted object that refracts is taken for water.");
    // The glass shaders read the copy unbent.
    for (const Code& code : { glassShader(false), glassShader(true), markerShader(), shadeShader(false), shadeShader(true) }) {
      require(!dxsoWater(analyze(code), 1u << 1, false).valid, "Water: glass or a lamp shade is taken for water.");
    }
  }

  // A full-screen pass that shifts where it reads the scene in s0 by the texels of s1. With leftover the texel of s1 is
  // only in the components of the register that a 2D texture does not read.
  Code shimmerPass(bool leftover, bool declared) {
    Code code;
    if (declared) {
      for (uint32_t sampler = 0; sampler < 2; ++sampler) {
        emit(code, kDcl, { 0x80000000u | (uint32_t(DxsoTextureType::Texture2D) << 27), dst(kSampler, sampler) });
      }
    }
    emit(code, kTex, { dst(kTemp, 1), src(kTexture, 1), src(kSampler, 1) });
    if (leftover) {
      emit(code, kMov, { dst(kTemp, 1, 0x3), src(kTexture, 0) });
    } else {
      emit(code, kMad, { dst(kTemp, 1, 0x3), src(kTemp, 1), src(kConst, 0, kXxxx), src(kTexture, 0) });
    }
    emit(code, kTex, { dst(kTemp, 2), src(kTemp, 1), src(kSampler, 0) });
    emit(code, kMov, { dst(kColorOut, 0), src(kTemp, 2) });
    return code;
  }

  void testShimmer() {
    const auto offsets = [](const Code& code) { return analyze(code).coordinateTexels[0]; };
    require(offsets(shimmerPass(false, true)) == 0x30u, "Shimmer: x and y of s1 do not shift where the scene is read.");
    require(offsets(shimmerPass(true, true)) == 0, "Shimmer: components a 2D texture does not read shift where the scene is read.");
    require(offsets(shimmerPass(true, false)) == 0xC0u, "Shimmer: without a declared type not all components count.");
  }
}

// Runs the water rule over a directory of real pixel shaders, one .dxso file each with its version token. Without the
// vertex shader and the bound textures the copy of the scene is unknown, so each sampler is tried alone as that copy, and
// every sampler that makes the shader water is listed with the samplers that bend it.
int waterCensus(const char* pDirectory) {
  uint32_t total = 0;
  uint32_t followed = 0;
  uint32_t water = 0;
  for (const auto& entry : std::filesystem::directory_iterator(pDirectory)) {
    std::ifstream file(entry.path(), std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> code(bytes.size() / 4 + 1, 0x0000ffffu);
    std::memcpy(code.data(), bytes.data(), bytes.size() & ~size_t(3));
    if (bytes.size() < 4 || (code[0] >> 16) != 0xFFFFu) {
      continue;
    }
    ++total;
    const DxsoProgramInfo info { DxsoProgramType::PixelShader, code[0] & 0xFFu, (code[0] >> 8) & 0xFFu };
    const DxsoColourForm form = analyzeColourForm(info, DxsoCodeIter(code.data() + 1));
    followed += form.valid ? 1 : 0;
    std::string found;
    for (uint32_t sampler = 0; sampler < 16; ++sampler) {
      const DxsoWater result = dxsoWater(form, 1u << sampler, false);
      if (result.valid) {
        const auto hex = [](uint32_t v) { char b[16]; std::snprintf(b, sizeof(b), "%x", v); return std::string(b); };
        found += " s" + std::to_string(sampler) + " bent by 0x" + hex(result.bendSamplers) + " (normal maps 0x" + hex(result.normalSamplers) + ")";
      }
    }
    if (!found.empty()) {
      ++water;
      std::cout << entry.path().stem().string() << ": water with copy" << found << std::endl;
    }
  }
  std::cout << "Pixel shaders: " << total << ", followed: " << followed << ", water with some sampler as the copy: " << water << std::endl;
  return 0;
}

int main(int argc, char** argv) {
  if (argc > 2 && std::strcmp(argv[1], "--water") == 0) {
    return waterCensus(argv[2]);
  }
  try {
    testGlass();
    testPaint();
    testNotMixed();
    testConstantAlpha();
    testFlatPaint();
    testMirror();
    testBlendedDraws();
    testPositionSamplers();
    testOldVertexShader();
    testWater();
    testShimmer();
  } catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << std::endl;
    return -1;
  }
  std::cout << "Colour form tests passed." << std::endl;
  return 0;
}
