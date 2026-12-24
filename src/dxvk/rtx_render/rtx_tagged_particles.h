/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#pragma once

// Particles a game draws itself, drawn by the raster particle pass instead of the path tracer
// (documentation/RasterParticles.md, "Particles a game draws"): which draws take it, why the others stay path traced, and
// the order they are drawn in. Self-contained, so test_tagged_particles runs it without the runtime. Vulkan and D3D9
// values are named here as plain numbers, and rtx_raster_particles.cpp and d3d9_rtx.cpp check them.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dxvk {
  namespace tagged_particles {

    // rtx.rasterParticles.taggedParticles
    enum class Mode : uint32_t {
      PathTraced = 0,
      Automatic = 1,  // particles that only cover what is behind them are drawn, those that add light stay path traced
      All = 2,
    };

    inline Mode modeFromOption(int value) {
      return value == 1 ? Mode::Automatic : value == 2 ? Mode::All : Mode::PathTraced;
    }

    // Why a draw is path traced. None: it is drawn by the raster particle pass.
    enum class Reason : uint8_t {
      None,
      NotSelected,        // no particle tag, or the mode is off
      KeepPathTraced,     // the texture is in the always-path-traced list
      AddsLight,          // additive in automatic mode
      Blend,
      EmissionOff,        // additive, and rtx.enableEmissiveBlendEmissiveOverride gives such blends no light
      TextureStages,
      TextureCoordinates,
      Texture,
      EmissiveTexture,
      RenderTarget,
      Skinned,
      Instanced,
      OtherCategory,
      PlayerModel,
      Sky,
      RayPortal,
      ParticleEmitter,
      LightSource,
      Geometry,
      Camera,
      Replaced,
      Limit,
      Count
    };

    // The end of the sentence "path traced because ...".
    inline const char* reasonText(Reason reason) {
      switch (reason) {
      case Reason::NotSelected: return "it is not selected";
      case Reason::KeepPathTraced: return "it is tagged to stay path traced";
      case Reason::AddsLight: return "it adds light (fire, sparks), which lights the scene only when path traced";
      case Reason::Blend: return "of its blend mode";
      case Reason::EmissionOff: return "it adds light and Emissive Blend Override is off";
      case Reason::TextureStages: return "of how it combines its textures and colors";
      case Reason::TextureCoordinates: return "of how it makes its texture coordinates";
      case Reason::Texture: return "it has no plain 2D color texture";
      case Reason::EmissiveTexture: return "it has an emissive texture or glow";
      case Reason::RenderTarget: return "it draws to or reads a render target";
      case Reason::Skinned: return "it is skinned";
      case Reason::Instanced: return "it draws several instances at once";
      case Reason::OtherCategory: return "its texture also has a tag the raster pass cannot follow (decal, world UI, hidden, ...)";
      case Reason::PlayerModel: return "it is part of the player model";
      case Reason::Sky: return "it is part of the sky";
      case Reason::RayPortal: return "it is a ray portal";
      case Reason::ParticleEmitter: return "it is a particle emitter";
      case Reason::LightSource: return "it has a light attached";
      case Reason::Geometry: return "of its vertex format or primitive type";
      case Reason::Camera: return "it is not drawn with the main camera (a first-person weapon, for example)";
      case Reason::Replaced: return "a mod replaces its material or mesh";
      case Reason::Limit: return "too many particles were drawn this frame";
      default: return "of an unknown reason";
      }
    }

    // VkBlendFactor and VkBlendOp values.
    constexpr uint32_t kBlendZero = 0;
    constexpr uint32_t kBlendOne = 1;
    constexpr uint32_t kBlendSrcAlpha = 6;
    constexpr uint32_t kBlendOneMinusSrcAlpha = 7;
    constexpr uint32_t kBlendOpAdd = 0;
    constexpr uint32_t kWriteRgb = 7;

    struct Blend {
      bool supported = false;
      // Adds its light and hides nothing behind it.
      bool additive = false;
      // The coverage is one minus the draw's alpha.
      bool invertAlpha = false;
      // The coverage is 1 whatever the draw's alpha.
      bool ignoreAlpha = false;
    };

    // How the pass draws a blend state. The mapping is the path tracer's (deriveAlphaState): with emissiveTranslation off
    // (rtx.enableEmissiveBlendModeTranslation) it treats an additive blend by alpha as a plain alpha blend.
    // Premultiplied, color, multiplicative and non-add blends are not supported.
    inline Blend classifyBlend(bool enabled, uint32_t src, uint32_t dst, uint32_t op, uint32_t writeMask, bool emissiveTranslation) {
      Blend blend;
      if (!enabled || op != kBlendOpAdd || (writeMask & kWriteRgb) != kWriteRgb) {
        return blend;
      }
      if ((src == kBlendSrcAlpha && dst == kBlendOneMinusSrcAlpha) || (src == kBlendOneMinusSrcAlpha && dst == kBlendSrcAlpha)) {
        blend.supported = true;
        blend.invertAlpha = src == kBlendOneMinusSrcAlpha;
      } else if ((src == kBlendSrcAlpha || src == kBlendOneMinusSrcAlpha) && dst == kBlendOne) {
        blend.supported = true;
        blend.invertAlpha = src == kBlendOneMinusSrcAlpha;
        blend.additive = emissiveTranslation;
      } else if (src == kBlendOne && dst == kBlendOne && emissiveTranslation) {
        blend.supported = true;
        blend.additive = true;
        blend.ignoreAlpha = true;
      }
      return blend;
    }

    // A fixed-function texture stage, as D3D9 numbers its state.
    struct Stage {
      uint32_t colorOp = 1;
      uint32_t colorArg1 = 2;
      uint32_t colorArg2 = 1;
      uint32_t alphaOp = 1;
      uint32_t alphaArg1 = 2;
      uint32_t alphaArg2 = 1;
      uint32_t resultArg = 1;
      uint32_t texcoordIndex = 0;
      uint32_t transformFlags = 0;
    };

    constexpr uint32_t kOpDisable = 1;
    constexpr uint32_t kOpSelectArg1 = 2;
    constexpr uint32_t kOpSelectArg2 = 3;
    constexpr uint32_t kOpModulate = 4;
    constexpr uint32_t kOpAdd = 7;
    constexpr uint32_t kArgDiffuse = 0;
    constexpr uint32_t kArgCurrent = 1;
    constexpr uint32_t kArgTexture = 2;
    constexpr uint32_t kArgTFactor = 3;

    // True when the runtime's one-stage material holds the op and its arguments: select, modulate or add of the diffuse
    // color, the texture or the texture factor, without complement or alpha replicate.
    inline bool operationReproducible(uint32_t op, uint32_t arg1, uint32_t arg2) {
      if (op < kOpSelectArg1 || op > kOpAdd) {
        return false;
      }
      return (op == kOpSelectArg2 || arg1 <= kArgTFactor) && (op == kOpSelectArg1 || arg2 <= kArgTFactor);
    }

    // True when an op of a later stage hands on the result of the stage before it.
    inline bool operationPassesOn(uint32_t op, uint32_t arg1, uint32_t arg2) {
      return (op == kOpSelectArg1 && arg1 == kArgCurrent) || (op == kOpSelectArg2 && arg2 == kArgCurrent);
    }

    // True when the runtime's material, which holds stage 0 and at most one later multiplication of the color by the
    // texture factor (textureFactorBlend), gives what the game's stages give.
    inline bool stagesReproducible(const Stage* stages, size_t count, bool textureFactorBlend) {
      if (count == 0 || !operationReproducible(stages[0].colorOp, stages[0].colorArg1, stages[0].colorArg2) ||
          !operationReproducible(stages[0].alphaOp, stages[0].alphaArg1, stages[0].alphaArg2) || stages[0].resultArg != kArgCurrent) {
        return false;
      }
      uint32_t factorStages = 0;
      for (size_t i = 1; i < count && stages[i].colorOp != kOpDisable; ++i) {
        const Stage& s = stages[i];
        const bool factor = s.colorOp == kOpModulate && ((s.colorArg1 == kArgCurrent && s.colorArg2 == kArgTFactor) ||
                                                         (s.colorArg1 == kArgTFactor && s.colorArg2 == kArgCurrent));
        factorStages += factor ? 1 : 0;
        if (s.resultArg != kArgCurrent || (!factor && !operationPassesOn(s.colorOp, s.colorArg1, s.colorArg2)) ||
            (s.alphaOp != kOpDisable && !operationPassesOn(s.alphaOp, s.alphaArg1, s.alphaArg2))) {
          return false;
        }
      }
      return factorStages == (textureFactorBlend ? 1u : 0u);
    }

    // True when the stage's texture coordinates are a vertex's own, through a transform of at most two components.
    inline bool texcoordsReproducible(const Stage& stage) {
      return stage.texcoordIndex < 8 && stage.transformFlags <= 2;
    }

    // VkFormat, VkPrimitiveTopology values.
    constexpr uint32_t kFormatBgra8 = 44;
    constexpr uint32_t kFormatHalf2 = 83;
    constexpr uint32_t kFormatFloat2 = 103;
    constexpr uint32_t kFormatFloat3 = 106;
    constexpr uint32_t kFormatFloat4 = 109;
    constexpr uint32_t kTopologyList = 3;
    constexpr uint32_t kTopologyStrip = 4;
    constexpr uint32_t kTopologyFan = 5;

    // A vertex attribute as the gather pass reads it. format 0: the draw has none.
    struct Attribute {
      uint32_t format = 0;
      uint64_t offset = 0;
      uint32_t stride = 0;

      bool aligned() const { return offset % 4 == 0 && stride % 4 == 0; }
    };

    // True when raster_particles_tagged_gather can read the geometry.
    inline bool geometryReadable(uint32_t topology, const Attribute& position, const Attribute& texcoord, const Attribute& color) {
      return (topology == kTopologyList || topology == kTopologyStrip || topology == kTopologyFan) &&
             (position.format == kFormatFloat3 || position.format == kFormatFloat4) && position.aligned() &&
             (texcoord.format == kFormatFloat2 || texcoord.format == kFormatFloat3 || texcoord.format == kFormatFloat4 ||
              texcoord.format == kFormatHalf2) && texcoord.aligned() &&
             (color.format == 0 || (color.format == kFormatBgra8 && color.aligned()));
    }

    // The triangles of a draw of count indices, or vertices when it has none.
    inline uint32_t triangleCount(uint32_t topology, uint32_t count) {
      return topology == kTopologyList ? count / 3 : count >= 3 ? count - 2 : 0;
    }

    // What the D3D9 side knows about a draw. The defaults are an ordinary alpha-blended particle without a tag.
    struct Facts {
      bool particle = false;       // it has the particle category
      bool alwaysRaster = false;   // its texture is in rtx.rasterParticleTextures
      bool alwaysPathTraced = false;  // its texture is in rtx.pathTracedParticleTextures
      Blend blend;
      bool emissionOverride = true;  // rtx.enableEmissiveBlendEmissiveOverride
      bool plainTexture = true;    // its color texture is a loaded 2D texture
      bool renderTarget = false;   // it draws to or reads a render target
      bool emissiveTexture = false;
      bool stagesReproducible = true;
      bool texcoordsReproducible = true;
      bool skinned = false;
      bool instanced = false;
      bool otherCategory = false;
      bool playerModel = false;
      bool sky = false;
      bool rayPortal = false;
      bool particleEmitter = false;
      bool lightSource = false;
      bool geometryReadable = true;
    };

    // True while any draw can be selected. Without it no draw is looked at.
    inline bool active(Mode mode, bool alwaysRasterListEmpty) {
      return mode != Mode::PathTraced || !alwaysRasterListEmpty;
    }

    // The always-path-traced list wins over the always-raster list, and both win over the mode. The always-raster list
    // selects a draw. It does not make one fit that the pass cannot draw.
    inline Reason decide(Mode mode, const Facts& f) {
      if (f.alwaysPathTraced) return Reason::KeepPathTraced;
      if (!f.alwaysRaster && (!f.particle || mode == Mode::PathTraced)) return Reason::NotSelected;
      if (f.sky) return Reason::Sky;
      if (f.playerModel) return Reason::PlayerModel;
      if (f.rayPortal) return Reason::RayPortal;
      if (f.particleEmitter) return Reason::ParticleEmitter;
      if (f.lightSource) return Reason::LightSource;
      if (f.otherCategory) return Reason::OtherCategory;
      if (f.renderTarget) return Reason::RenderTarget;
      if (!f.plainTexture) return Reason::Texture;
      if (f.emissiveTexture) return Reason::EmissiveTexture;
      if (!f.blend.supported) return Reason::Blend;
      if (f.blend.additive && !f.alwaysRaster && mode == Mode::Automatic) return Reason::AddsLight;
      if (f.blend.additive && !f.emissionOverride) return Reason::EmissionOff;
      if (f.skinned) return Reason::Skinned;
      if (f.instanced) return Reason::Instanced;
      if (!f.stagesReproducible) return Reason::TextureStages;
      if (!f.texcoordsReproducible) return Reason::TextureCoordinates;
      if (!f.geometryReadable) return Reason::Geometry;
      return Reason::None;
    }

    // One draw of the pass: a game draw or a host batch, by its index in its own list.
    struct Draw {
      bool tagged = false;
      uint32_t index = 0;
    };

    // The distance of a game draw's centre along the view direction, when it is known. Positions a vertex shader computes
    // stay on the GPU, so those draws have none.
    struct Depth {
      bool known = false;
      float value = 0.0f;
    };

    // The drawing order of the frame's game draws and host batches. Game draws keep the game's order, which already lays
    // blended draws over each other as the game means them. Host batches come farthest first, each before the first game
    // draw known to be nearer.
    // hostDepths: the host batches' mean depths, farthest first.
    inline std::vector<Draw> mergeDraws(const std::vector<Depth>& tagged, const std::vector<float>& hostDepths) {
      std::vector<Draw> draws;
      draws.reserve(tagged.size() + hostDepths.size());
      uint32_t host = 0;
      for (uint32_t i = 0; i < tagged.size(); ++i) {
        while (tagged[i].known && host < hostDepths.size() && hostDepths[host] >= tagged[i].value) {
          draws.push_back({ false, host++ });
        }
        draws.push_back({ true, i });
      }
      while (host < hostDepths.size()) {
        draws.push_back({ false, host++ });
      }
      return draws;
    }

  }
}
