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
#include "rtx_ground_ratio.h"

#include <algorithm>
#include <cmath>

namespace dxvk {
  namespace ground_ratio {

    Rect footprint(const Matrix4& worldToClip, const Vector3& minPos, const Vector3& maxPos, uint32_t resolution) {
      Rect out;
      float x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
      for (uint32_t corner = 0; corner < 8; ++corner) {
        const Vector4 world((corner & 1) ? maxPos.x : minPos.x, (corner & 2) ? maxPos.y : minPos.y,
                            (corner & 4) ? maxPos.z : minPos.z, 1.f);
        const Vector4 clip = worldToClip * world;
        if (!(std::abs(clip.w) > 0.f)) {
          return out;
        }
        const float x = (clip.x / clip.w * 0.5f + 0.5f) * float(resolution);
        const float y = (0.5f - clip.y / clip.w * 0.5f) * float(resolution);
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
      }
      if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) {
        return out;
      }
      const float limit = float(resolution);
      out.x0 = int32_t(std::clamp(std::floor(x0) - 1.f, 0.f, limit));
      out.y0 = int32_t(std::clamp(std::floor(y0) - 1.f, 0.f, limit));
      out.x1 = int32_t(std::clamp(std::ceil(x1) + 1.f, 0.f, limit));
      out.y1 = int32_t(std::clamp(std::ceil(y1) + 1.f, 0.f, limit));
      return out;
    }

    bool insideDepthRange(const Matrix4& worldToClip, const Vector3& minPos, const Vector3& maxPos) {
      constexpr float kTolerance = 1e-3f;
      for (uint32_t corner = 0; corner < 8; ++corner) {
        const Vector4 world((corner & 1) ? maxPos.x : minPos.x, (corner & 2) ? maxPos.y : minPos.y,
                            (corner & 4) ? maxPos.z : minPos.z, 1.f);
        const Vector4 clip = worldToClip * world;
        const float depth = clip.z / clip.w;
        if (!(depth >= -kTolerance) || !(depth <= 1.f + kTolerance)) {
          return false;
        }
      }
      return true;
    }

    std::vector<Tile> tiles(const Rect& footprint) {
      std::vector<Tile> out;
      if (footprint.empty()) {
        return out;
      }
      const int32_t size = int32_t(kTileSize);
      for (int32_t ty = footprint.y0 / size * size; ty < footprint.y1; ty += size) {
        for (int32_t tx = footprint.x0 / size * size; tx < footprint.x1; tx += size) {
          Tile tile;
          tile.originX = tx;
          tile.originY = ty;
          tile.covered.x0 = std::max(footprint.x0, tx);
          tile.covered.y0 = std::max(footprint.y0, ty);
          tile.covered.x1 = std::min(footprint.x1, tx + size);
          tile.covered.y1 = std::min(footprint.y1, ty + size);
          out.push_back(tile);
        }
      }
      return out;
    }

    bool Blend::supported() const {
      return !enabled || (srcColor != Factor::Unsupported && dstColor != Factor::Unsupported &&
                          srcAlpha != Factor::Unsupported && dstAlpha != Factor::Unsupported);
    }

    namespace {
      float factor(Factor f, float srcC, float srcA, float dstC, float dstA) {
        switch (f) {
        case Factor::Zero: return 0.f;
        case Factor::One: return 1.f;
        case Factor::SrcColor: return srcC;
        case Factor::InvSrcColor: return 1.f - srcC;
        case Factor::SrcAlpha: return srcA;
        case Factor::InvSrcAlpha: return 1.f - srcA;
        case Factor::DstColor: return dstC;
        case Factor::InvDstColor: return 1.f - dstC;
        case Factor::DstAlpha: return dstA;
        case Factor::InvDstAlpha: return 1.f - dstA;
        default: return 0.f;
        }
      }
    }

    std::array<float, 4> resolveTexel(const std::array<float, 4>& plain, const std::array<float, 3>& white,
                                      const std::array<float, 3>& black, const Blend& blend, const std::array<float, 4>& dst) {
      std::array<float, 4> ratio {};
      bool responds = false;
      for (uint32_t c = 0; c < 3; ++c) {
        const float response = white[c] - black[c];
        responds = responds || response >= kMinResponse;
        ratio[c] = response >= kMinResponse ? std::clamp((plain[c] - black[c]) / response, 0.f, 1.f) : 0.f;
      }
      // A blended pass whose forced textures do not reach the texel's colour has no colour to add there, so the cascade
      // keeps what lies below.
      if (blend.enabled && !responds) {
        return dst;
      }
      const auto encode = [&](float linear) {
        return blend.srgb ? std::pow(linear, 1.f / kCascadeGamma) : linear;
      };
      if (!blend.enabled) {
        // Without light the pass is dark whatever its paint is, so the paint an earlier bake left stays.
        const bool dark = blend.paintsShown || (plain[0] < kDarkPlain && plain[1] < kDarkPlain && plain[2] < kDarkPlain);
        if (!responds && dst[3] > 0.f && dark) {
          return dst;
        }
        // An opaque pass whose forced textures do not reach the texel's colour writes its own plain colour there, the
        // closest to the draw's own material, since a ratio of zero would paint the texel black.
        for (uint32_t c = 0; c < 3; ++c) {
          ratio[c] = encode(responds ? ratio[c] : std::clamp(plain[c], 0.f, 1.f));
        }
        ratio[3] = 1.f;
        return ratio;
      }
      std::array<float, 4> below = dst;
      for (uint32_t c = 0; c < 3 && blend.srgb; ++c) {
        below[c] = std::pow(std::clamp(dst[c], 0.f, 1.f), kCascadeGamma);
      }
      const float alpha = std::clamp(plain[3], 0.f, 1.f);
      std::array<float, 4> src {};
      for (uint32_t c = 0; c < 3; ++c) {
        src[c] = blend.srcColor == Factor::One ? ratio[c] * alpha : ratio[c];
      }
      src[3] = alpha;
      std::array<float, 4> out {};
      for (uint32_t c = 0; c < 4; ++c) {
        const bool colour = c < 3;
        const float fs = factor(colour ? blend.srcColor : blend.srcAlpha, src[c], src[3], below[c], below[3]);
        const float fd = factor(colour ? blend.dstColor : blend.dstAlpha, src[c], src[3], below[c], below[3]);
        const float blended = std::clamp(src[c] * fs + below[c] * fd, 0.f, 1.f);
        out[c] = (blend.writeMask >> c) & 1 ? (colour ? encode(blended) : blended) : dst[c];
      }
      return out;
    }

    bool levelShift(const LevelPlace& from, const LevelPlace& to, uint32_t width, uint32_t height, LevelShift& shift) {
      if (!(from.halfWidth > 0.0) || std::abs(from.halfWidth - to.halfWidth) > 1e-6 * from.halfWidth) {
        return false;
      }
      // Texel rows grow against the forward axis.
      const double x = (from.right - to.right) / (2.0 * to.halfWidth) * width;
      const double y = (to.forward - from.forward) / (2.0 * to.halfWidth) * height;
      if (!(std::abs(x) < width) || !(std::abs(y) < height)) {
        return false;
      }
      shift.x = int32_t(std::lround(x));
      shift.y = int32_t(std::lround(y));
      constexpr double kWholeTexel = 0.05;
      return std::abs(x - shift.x) <= kWholeTexel && std::abs(y - shift.y) <= kWholeTexel &&
             uint32_t(std::abs(shift.x)) < width && uint32_t(std::abs(shift.y)) < height;
    }

    bool paintResize(const LevelPlace& from, const LevelPlace& to, uint32_t width, uint32_t height, PaintMove& move) {
      if (!(from.halfWidth > 0.0) || !(to.halfWidth > 0.0)) {
        return false;
      }
      const double right0 = std::max(from.right - from.halfWidth, to.right - to.halfWidth);
      const double right1 = std::min(from.right + from.halfWidth, to.right + to.halfWidth);
      const double forward0 = std::max(from.forward - from.halfWidth, to.forward - to.halfWidth);
      const double forward1 = std::min(from.forward + from.halfWidth, to.forward + to.halfWidth);
      if (!(right0 < right1) || !(forward0 < forward1)) {
        return false;
      }
      // Texel rows grow against the forward axis.
      const auto texels = [&](const LevelPlace& place) {
        const double scaleX = width / (2.0 * place.halfWidth);
        const double scaleY = height / (2.0 * place.halfWidth);
        Rect out;
        out.x0 = int32_t(std::lround((right0 - place.right + place.halfWidth) * scaleX));
        out.x1 = int32_t(std::lround((right1 - place.right + place.halfWidth) * scaleX));
        out.y0 = int32_t(std::lround((place.forward + place.halfWidth - forward1) * scaleY));
        out.y1 = int32_t(std::lround((place.forward + place.halfWidth - forward0) * scaleY));
        return out;
      };
      move.from = texels(from);
      move.to = texels(to);
      return !move.from.empty() && !move.to.empty();
    }

    Rect intersect(const Rect& a, const Rect& b) {
      Rect out;
      out.x0 = std::max(a.x0, b.x0);
      out.y0 = std::max(a.y0, b.y0);
      out.x1 = std::min(a.x1, b.x1);
      out.y1 = std::min(a.y1, b.y1);
      return out.empty() ? Rect() : out;
    }

    Rect keptTexels(const LevelShift& shift, uint32_t width, uint32_t height) {
      Rect out;
      out.x0 = std::max(shift.x, 0);
      out.y0 = std::max(shift.y, 0);
      out.x1 = std::min(int32_t(width), int32_t(width) + shift.x);
      out.y1 = std::min(int32_t(height), int32_t(height) + shift.y);
      return out.empty() ? Rect() : out;
    }

    PaintMove paintMove(const LevelShift& shift, uint32_t width, uint32_t height) {
      PaintMove move;
      move.to = keptTexels(shift, width, height);
      if (!move.to.empty()) {
        move.from = Rect { move.to.x0 - shift.x, move.to.y0 - shift.y, move.to.x1 - shift.x, move.to.y1 - shift.y };
      }
      return move;
    }

    uint32_t uncoveredTexels(const LevelShift& shift, uint32_t width, uint32_t height, std::array<Rect, 2>& out) {
      const Rect kept = keptTexels(shift, width, height);
      const int32_t w = int32_t(width);
      const int32_t h = int32_t(height);
      if (kept.empty()) {
        out[0] = Rect { 0, 0, w, h };
        return 1;
      }
      uint32_t count = 0;
      if (shift.x != 0) {
        out[count++] = shift.x > 0 ? Rect { 0, 0, kept.x0, h } : Rect { kept.x1, 0, w, h };
      }
      if (shift.y != 0) {
        out[count++] = shift.y > 0 ? Rect { kept.x0, 0, kept.x1, kept.y0 } : Rect { kept.x0, kept.y1, kept.x1, h };
      }
      return count;
    }

    Rect BlockGrid::block(uint32_t index, uint32_t width, uint32_t height) const {
      const int32_t bx = int32_t(index % countX);
      const int32_t by = int32_t(index / countX);
      const int32_t s = int32_t(size);
      return Rect { bx * s, by * s, std::min((bx + 1) * s, int32_t(width)), std::min((by + 1) * s, int32_t(height)) };
    }

    uint32_t BlockGrid::blockOf(int32_t originX, int32_t originY) const {
      const uint32_t bx = std::min(uint32_t(std::max(originX, 0)) / size, countX - 1);
      const uint32_t by = std::min(uint32_t(std::max(originY, 0)) / size, countY - 1);
      return by * countX + bx;
    }

    BlockGrid blockGrid(uint32_t width, uint32_t height) {
      BlockGrid grid;
      const uint32_t side = std::max(std::max(width, height), 1u);
      // Whole tiles per block, enough that four blocks span the longer side.
      const uint32_t tilesPerBlock = std::max((side + 4 * kTileSize - 1) / (4 * kTileSize), 1u);
      grid.size = tilesPerBlock * kTileSize;
      grid.countX = std::max((width + grid.size - 1) / grid.size, 1u);
      grid.countY = std::max((height + grid.size - 1) / grid.size, 1u);
      return grid;
    }

    DepthResult resolveDepth(const Depth& depth, bool blended, float fragment, float stored) {
      DepthResult out;
      out.stored = stored;
      const float t = depth.tolerance;
      bool passes = true;
      if (depth.test) {
        switch (depth.op) {
        case 0: passes = false; break;
        case 1: passes = fragment < stored - t; break;
        case 2: passes = std::abs(fragment - stored) <= t; break;
        case 3: passes = fragment <= stored + t; break;
        case 4: passes = fragment > stored + t; break;
        case 5: passes = std::abs(fragment - stored) > t; break;
        case 6: passes = fragment >= stored - t; break;
        default: passes = true; break;
        }
      }
      if (passes && blended && stored > kMaxHeight) {
        passes = false;
      }
      out.passes = passes;
      if (passes && depth.write) {
        out.stored = std::min(fragment, kMaxHeight);
      }
      return out;
    }

    Vector3 surfaceColour(uint64_t surface) {
      // A mix of the key's bits, mapped to 0.25..1 per channel so no surface reads as black.
      uint64_t x = surface ^ (surface >> 33);
      x *= 0xff51afd7ed558ccdull;
      x ^= x >> 33;
      const auto channel = [&](uint32_t shift) {
        return 0.25f + 0.75f * float((x >> shift) & 0xFF) / 255.f;
      };
      return Vector3(channel(0), channel(8), channel(16));
    }

  } // namespace ground_ratio
} // namespace dxvk
