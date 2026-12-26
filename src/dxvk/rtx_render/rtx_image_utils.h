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

    /**
     * \brief Copies a tangent-space normal map (X in red, Y in green) with X, Y or both turned over
     *
     * \param [in] source The normal map, with all its mip levels
     * \param [in] flipped A view of one mip level each, as many as the copy has
     */
    void flipNormalMap(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& source,
                       const std::vector<Rc<DxvkImageView>>& flipped, bool flipX, bool flipY) const;

    /**
     * \brief Writes an emission map times a colour texture, both as the shader of a game multiplies them
     *
     * \param [in] map The emission map, or nullptr for the colour texture and the tint alone
     * \param [in] colour The colour texture, whose size may differ
     * \param [in] tint A colour that the product is multiplied by
     * \param [in] product A view of one mip level each. It is gamma encoded
     */
    void multiplyEmission(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& map, const Rc<DxvkImageView>& colour,
                          const Vector3& tint, const std::vector<Rc<DxvkImageView>>& product) const;

    /**
     * \brief Writes a tangent-space normal map in the octahedral encoding a translucent material reads
     *
     * \param [in] source The normal map, whose channels hold -1 to 1 as 0 to 1. Only its first mip level is read
     * \param [in] ripples A view of one mip level each, the first as large as the source
     * \param [in] strength Multiplies the slopes of the normals
     */
    void encodeWaterRipples(const Rc<DxvkContext>& ctx, const Rc<DxvkImageView>& source,
                            const std::vector<Rc<DxvkImageView>>& ripples, float strength) const;
  };
}
