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
#include "rtx_api_texture_table.h"

#include <mutex>
#include <unordered_map>

#include "../../util/thread.h"

namespace dxvk::api_texture_table {

  namespace {
    std::unordered_map<uint64_t, ApiTexture> s_textures;
    // The innermost lock of the API.
    dxvk::mutex s_mutex;
  }

  std::optional<ApiTexture> find(uint64_t hash) {
    std::lock_guard lock { s_mutex };
    const auto found = s_textures.find(hash);
    return found != s_textures.end() ? std::make_optional(found->second) : std::nullopt;
  }

  bool contains(uint64_t hash) {
    std::lock_guard lock { s_mutex };
    return s_textures.count(hash) != 0;
  }

  std::optional<ApiTexture> add(uint64_t hash, const ApiTexture& texture, bool replaces) {
    std::lock_guard lock { s_mutex };
    const auto [entry, isNew] = s_textures.try_emplace(hash, texture);
    if (isNew) {
      return std::nullopt;
    }
    const ApiTexture previous = entry->second;
    if (replaces) {
      entry->second = texture;
    }
    return previous;
  }

  void restore(uint64_t hash, const std::optional<ApiTexture>& previous) {
    std::lock_guard lock { s_mutex };
    if (previous) {
      s_textures[hash] = *previous;
    } else {
      s_textures.erase(hash);
    }
  }

  void erase(uint64_t hash) {
    std::lock_guard lock { s_mutex };
    s_textures.erase(hash);
  }

  void clear() {
    std::lock_guard lock { s_mutex };
    s_textures.clear();
  }

} // namespace dxvk::api_texture_table
