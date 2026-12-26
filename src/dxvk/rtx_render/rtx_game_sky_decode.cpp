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
#include "rtx_game_sky_decode.h"

#include "../dxvk_scoped_annotation.h"
#include "rtx_context.h"
#include "rtx_shader_manager.h"

#include "rtx/pass/sky/decode_game_sky.h"

#include <rtx_shaders/decode_game_sky.h>

namespace dxvk {
  namespace {
    class DecodeGameSkyShader : public ManagedShader {
      SHADER_SOURCE(DecodeGameSkyShader, VK_SHADER_STAGE_COMPUTE_BIT, decode_game_sky)

      BEGIN_PARAMETER()
        RW_TEXTURE2D(DECODE_GAME_SKY_PICTURE_INPUT_OUTPUT)
      END_PARAMETER()
    };
  }

  void decodeGameSky(RtxContext& ctx, const Rc<DxvkImageView>& picture) {
    ScopedGpuProfileZone(&ctx, "Decode Game Sky");

    const VkExtent3D workgroups = util::computeBlockCount(picture->mipLevelExtent(0), VkExtent3D { 16, 16, 1 });
    ctx.bindResourceView(DECODE_GAME_SKY_PICTURE_INPUT_OUTPUT, picture, nullptr);
    ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, DecodeGameSkyShader::getShader());
    ctx.dispatch(workgroups.width, workgroups.height, workgroups.depth);
  }

}
