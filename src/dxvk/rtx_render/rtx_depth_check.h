#pragma once

#include "dxvk_include.h"
#include "rtx_option.h"
#include "rtx_resources.h"
#include "rtx_depth_check_math.h"

namespace dxvk {

  class DxvkContext;

  // Compares the path tracer's first hits with the game's own depth buffer at a grid of pixels, without waiting on the
  // GPU, and logs how many disagree. See documentation/DepthSelfCheck.md.
  // The state lives in rtx_depth_check.cpp, as the photometer's does, so that rtx_context.h and the precompiled header
  // it is part of stay unchanged.
  class DepthCheck {
  public:
    RTX_OPTION("rtx.depthCheck", bool, enable, false,
               "Diagnostic: every 10 frames, reads the game's depth buffer and the path tracer's first-hit depth back at a "
               "grid of 16 by 9 pixels when the ray traced image is injected, and every 300 frames logs how many pixels "
               "have a surface in only one of them (missing or extra objects, raster drawn over the image) and how many "
               "have depths more than 10% apart (objects off their place, walls at the wrong height). Costs a few small "
               "copies and no GPU wait.");

    // Queues this frame's readback. gameDepth is the depth image bound when the ray traced image is injected.
    static void queue(DxvkContext* ctx, const Resources::RaytracingOutput& rtOutput, const Rc<DxvkImage>& gameDepth,
                      const Matrix4& viewToProjection, float missViewZ);
  };

}
