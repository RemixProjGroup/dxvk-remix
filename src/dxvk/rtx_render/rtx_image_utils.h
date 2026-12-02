/*
* Copyright (c) 2022, NVIDIA CORPORATION. All rights reserved.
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

#include "dxvk_include.h"
#include "rtx_context.h"
#include "dxvk_pipemanager.h"

namespace dxvk {

  class DxvkDevice;

  /**
  * \brief Image utility shaders and related objects
  *
  * Creates the shaders, pipeline layouts, and
  * compute pipelines that are going to be used
  * for image operations.
  */
  class RtxImageUtils {
  public:
    RtxImageUtils(DxvkDevice* pDevice);

    enum class LatLongTransform {
      None,
      ZUp2OpenEXR,
    };

    /**
     * \brief Execute a compute shader to unwrap a cubemap image into a lat-long image
     */
    void cubemapToLatLong(Rc<DxvkContext>& ctx, Rc<DxvkImageView>& cube,
                          Rc<DxvkImageView>& latlong, LatLongTransform transform) const;

    // How rtx.glow shapes a glow image from its source texture.
    struct GlowShape {
      float threshold = 0.f;
      float softness = 0.f;
      float exponent = 0.f;
      float warmth = 0.f;
      bool normalize = false;
      bool operator==(const GlowShape& other) const {
        return threshold == other.threshold && softness == other.softness && exponent == other.exponent &&
               warmth == other.warmth && normalize == other.normalize;
      }
    };

    /**
     * \brief Writes the texels of the source whose brightest channel is above the threshold into the glow
     * image, fading the rest to black, so only the lit parts of a light-source texture emit.
     */
    void glowMask(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& source, const Rc<DxvkImageView>& glow,
                  const GlowShape& shape) const;

    /**
     * \brief Writes a specular map's specular level (the brightest channel of its RGB) to red and its gloss (alpha)
     * to green, the layout an opaque material reads as a spec/gloss roughness map.
     */
    void specGlossRepack(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& source,
                         const Rc<DxvkImageView>& repacked) const;
  };
}
