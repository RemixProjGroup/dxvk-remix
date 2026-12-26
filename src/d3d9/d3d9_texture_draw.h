#pragma once

#include <cstdint>

namespace dxvk {

  // Where a draw goes, as far as it decides whether a draw that is no scene geometry may be left out.
  struct TextureDrawTarget {
    // The bound colour target has an image. A depth-only pass has none.
    bool hasImage = false;
    // The target is the back buffer or has its shape.
    bool primary = false;
    // The target takes the place of the back buffer (rtx.worldSpaceCapture.offscreenScene).
    bool scene = false;
    // The target is ray traced itself (rtx.raytracedRenderTargetTextures).
    bool rayTraced = false;
    // The channels the draw writes, as D3DCOLORWRITEENABLE bits.
    uint32_t colourWriteMask = 0;
    // The draw has primitives.
    bool drawsSomething = false;
  };

  // True when a draw writes colour or alpha into a texture the game made for itself, such as an outfit composed from
  // layers, one channel at a time. The game reads that texture later, so no rule about scene geometry may drop the draw.
  inline bool drawsIntoGameTexture(const TextureDrawTarget& target) {
    constexpr uint32_t kAllChannels = 0xf;
    return target.drawsSomething && target.hasImage && !target.primary && !target.scene && !target.rayTraced &&
           (target.colourWriteMask & kAllChannels) != 0;
  }

  // An offscreen target large and wide enough to hold the game's main view.
  inline bool isSceneSizedTarget(uint32_t width, uint32_t height, uint32_t backBufferWidth, uint32_t backBufferHeight) {
    return width * 4 >= backBufferWidth * 3 && height * 4 >= backBufferHeight && width != height;
  }

}
