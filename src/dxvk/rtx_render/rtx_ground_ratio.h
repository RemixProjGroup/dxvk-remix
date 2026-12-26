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

// The ground ratio bake's pure parts: which cascade texels a ground draw covers, the scratch tiles that cover them, and
// the resolve of one texel from the plain, white and black passes through the draw's own blend state. The shader
// ground_ratio_resolve.comp.slang computes the same resolve on the GPU. How it works: documentation/ShaderMaterialProbe.md,
// "Ground composites".

#include <array>
#include <cstdint>
#include <vector>

#include "../../util/util_matrix.h"

namespace dxvk {
  namespace ground_ratio {

    // Side of the square scratch tiles, in cascade texels.
    constexpr uint32_t kTileSize = 1024;
    // The value the plain scratch image is cleared to in every channel. A texel is covered when any channel differs.
    constexpr float kSentinel = -65504.f;
    // A white minus black response below this writes zero: the forced textures do not reach that texel's colour.
    constexpr float kMinResponse = 1.f / 1024.f;
    // A plain colour whose channels all stay below this is dark: without a response it says nothing about the paint.
    constexpr float kDarkPlain = 1.f / 128.f;

    // A half-open rectangle of texels.
    struct Rect {
      int32_t x0 = 0;
      int32_t y0 = 0;
      int32_t x1 = 0;
      int32_t y1 = 0;
      bool empty() const {
        return x1 <= x0 || y1 <= y0;
      }
    };

    // The texels of one cascade, resolution texels square, that world bounds cover under the cascade's orthographic
    // world-to-clip matrix, padded by one texel. The cascade's viewport flips y, so clip y = 1 is texel row 0.
    Rect footprint(const Matrix4& worldToClip, const Vector3& minPos, const Vector3& maxPos, uint32_t resolution);
    // Whether world bounds lie between the near and far planes of a cascade's world-to-clip matrix. A draw past them is cut.
    bool insideDepthRange(const Matrix4& worldToClip, const Vector3& minPos, const Vector3& maxPos);

    // One scratch tile: its origin on the tile grid, and the part of the footprint it covers.
    struct Tile {
      int32_t originX = 0;
      int32_t originY = 0;
      Rect covered;
    };
    std::vector<Tile> tiles(const Rect& footprint);

    // Blend factors as D3D9 and Vulkan share them. Unsupported ones make the draw bake without the ratio.
    enum class Factor : uint32_t {
      Zero = 0,
      One,
      SrcColor,
      InvSrcColor,
      SrcAlpha,
      InvSrcAlpha,
      DstColor,
      InvDstColor,
      DstAlpha,
      InvDstAlpha,
      Unsupported,
    };

    // The draw's blend state for colour target 0. Only additive blend operations are resolved.
    struct Blend {
      bool enabled = false;
      Factor srcColor = Factor::One;
      Factor dstColor = Factor::Zero;
      Factor srcAlpha = Factor::One;
      Factor dstAlpha = Factor::Zero;
      uint32_t writeMask = 0xF;  // R, G, B, A bits
      // The draw samples its colour textures with sRGB decode, so its passes, and the ratio, are linear. The cascade
      // holds gamma-encoded colour (the renderer decodes it with pow 2.2), so the texel is decoded before blending and
      // the result encoded again.
      bool srgb = false;
      // The draw's shader shows that its forced textures paint the surface under its light, so a texel without a response
      // got no light, whatever its plain colour is. Fog the shader adds itself can colour it.
      bool paintsShown = false;
      bool supported() const;
    };

    // The gamma the renderer applies to the cascades' colour.
    constexpr float kCascadeGamma = 2.2f;

    // One cascade texel after the draw: the ratio (plain - black) / (white - black) per channel, zero where white - black
    // is below kMinResponse, clamped to 0..1, with the plain pass's alpha. A blended draw with no channel above
    // kMinResponse leaves dst as it is. With Blend::srgb, dst and the result are gamma-encoded colour and the blend runs
    // on the decoded values; alpha is never encoded. A source colour factor of ONE takes the ratio
    // times that alpha, as a premultiplied pass writes, any other factor the ratio. Without blending the texel becomes
    // the ratio with alpha 1, since an opaque draw's output alpha is not opacity. An opaque draw with no channel above
    // kMinResponse writes its plain colour, clamped to 0..1, with alpha 1, except where that colour is below kDarkPlain or
    // Blend::paintsShown holds, and dst holds paint (alpha above 0): the draw got no light, so the last good paint stays.
    // dst is the cascade texel before.
    std::array<float, 4> resolveTexel(const std::array<float, 4>& plain, const std::array<float, 3>& white,
                                      const std::array<float, 3>& black, const Blend& blend, const std::array<float, 4>& dst);

    // One cascade level's place: the world position of its center along the scene's right and forward axes, and half its
    // width.
    struct LevelPlace {
      double right = 0.0;
      double forward = 0.0;
      double halfWidth = 0.0;
    };

    // Where the texels of a level land once it moved: a texel at (x, y) of the old place is at (x + shift.x, y + shift.y)
    // of the new one. False when the paint cannot be carried over: the level changed its size, moved by a fraction of a
    // texel, or nothing of it overlaps.
    struct LevelShift {
      int32_t x = 0;
      int32_t y = 0;
    };
    bool levelShift(const LevelPlace& from, const LevelPlace& to, uint32_t width, uint32_t height, LevelShift& shift);

    // The overlap of two rectangles, empty when they do not meet.
    Rect intersect(const Rect& a, const Rect& b);

    // The texels of a level of width x height texels that still hold its paint after it moved by shift.
    Rect keptTexels(const LevelShift& shift, uint32_t width, uint32_t height);
    // The copy that carries a level's paint along after it moved by shift: the texels at from, in the old place, land at
    // to, in the new one. Both have the size of keptTexels, and to is keptTexels.
    struct PaintMove {
      Rect from;
      Rect to;
    };
    PaintMove paintMove(const LevelShift& shift, uint32_t width, uint32_t height);
    // The scaled copy that carries a level's paint over to a place of another size. Both rectangles are rounded to texels.
    // Returns false when the places have nothing in common, or from never held a bake.
    bool paintResize(const LevelPlace& from, const LevelPlace& to, uint32_t width, uint32_t height, PaintMove& move);
    // The texels the move uncovered, as up to two disjoint rectangles: a full-height column, then the rest of a row.
    // Returns how many of out it filled.
    uint32_t uncoveredTexels(const LevelShift& shift, uint32_t width, uint32_t height, std::array<Rect, 2>& out);

    // A level split into blocks for a bake spread over frames: squares of whole scratch tiles on the tile grid, at most
    // four along each side, so a block costs a draw at most one scratch tile.
    constexpr uint32_t kMaxLevelBlocks = 16;
    struct BlockGrid {
      uint32_t size = kTileSize;
      uint32_t countX = 1;
      uint32_t countY = 1;
      uint32_t count() const {
        return countX * countY;
      }
      uint32_t allBlocks() const {
        return count() >= 32 ? ~0u : (1u << count()) - 1u;
      }
      Rect block(uint32_t index, uint32_t width, uint32_t height) const;
      // The block a scratch tile's origin lies in.
      uint32_t blockOf(int32_t originX, int32_t originY) const;
    };
    BlockGrid blockGrid(uint32_t width, uint32_t height);

    // The cascades' height map holds one height key per texel: 0 at the baking camera, growing downwards, so a smaller
    // key is higher. A cleared texel, which no depth-writing pass reached, holds kEmptyHeight; a written key is at most
    // kMaxHeight, the largest R16 step below it.
    constexpr float kEmptyHeight = 1.f;
    constexpr float kMaxHeight = 65534.f / 65535.f;
    // Keys within this many R16 steps count as equal, so passes over one mesh whose positions differ by rounding still
    // pass an equal or less-equal test against each other.
    constexpr float kHeightTolerance = 16.f / 65535.f;

    // The draw's depth state, applied top down: the D3D9 comparison with a nearer fragment being a smaller key, as for
    // the game's camera without reversed depth.
    struct Depth {
      bool test = false;
      bool write = false;
      uint32_t op = 7;  // VkCompareOp: never, less, equal, less-equal, greater, not-equal, greater-equal, always
      float tolerance = kHeightTolerance;
    };

    // Whether a fragment with the given height key passes the draw's depth test against the texel's stored key, and
    // the key the texel holds after it. A blended fragment over an empty texel is dropped, so blended passes never add
    // up where no opaque pass wrote.
    struct DepthResult {
      bool passes = false;
      float stored = kEmptyHeight;
    };
    DepthResult resolveDepth(const Depth& depth, bool blended, float fragment, float stored);

    // A bright colour per surface key for the "which surface wrote last" debug output, the same in the census.
    Vector3 surfaceColour(uint64_t surface);

  } // namespace ground_ratio
} // namespace dxvk
