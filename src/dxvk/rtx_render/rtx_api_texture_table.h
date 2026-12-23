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

#include <cstdint>
#include <optional>

#include <remix/remix_c.h>

// The textures the host made or imported through the Remix API and has not destroyed, by hash. Any thread.
// The table refers to nothing else of the API, so the memory report can ask it without linking the entry points.

namespace dxvk::api_texture_table {

  // What remixapi_UpdateTexture needs of a live texture.
  struct ApiTexture {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipLevels = 1;
    uint32_t elementSize = 0;
    remixapi_ErrorCode updateResult = REMIXAPI_ERROR_CODE_SUCCESS;
  };

  std::optional<ApiTexture> find(uint64_t hash);
  bool contains(uint64_t hash);

  // Returns the entry the hash had. That entry stays unless replaces is set.
  std::optional<ApiTexture> add(uint64_t hash, const ApiTexture& texture, bool replaces);
  // Undoes add with what it returned.
  void restore(uint64_t hash, const std::optional<ApiTexture>& previous);
  void erase(uint64_t hash);
  void clear();

} // namespace dxvk::api_texture_table
