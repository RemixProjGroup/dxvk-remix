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
#include <string>
#include <string_view>

#include "xxHash/xxhash.h"

// The asset key a buffer mesh gets from remixapi_AssetKeyEXT::assetName (docs/RemixApi.md, "Asset names"). The rule is
// part of the API: mods name meshes by these keys, so it never changes.
namespace remixapi_asset_name {

// Returns the name as it is hashed: ASCII letters in lowercase, backslashes as slashes, runs of slashes as one, and
// without leading "./" segments, leading slashes or a trailing slash.
inline std::string normalize(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  for (char c : name) {
    if (c == '\\') {
      c = '/';
    } else if (c >= 'A' && c <= 'Z') {
      c = char(c - 'A' + 'a');
    }
    if (c == '/' && !out.empty() && out.back() == '/') {
      continue;
    }
    out.push_back(c);
  }
  size_t start = 0;
  while (true) {
    if (out.compare(start, 2, "./") == 0) {
      start += 2;
    } else if (start < out.size() && out[start] == '/') {
      start += 1;
    } else {
      break;
    }
  }
  out.erase(0, start);
  if (!out.empty() && out.back() == '/') {
    out.pop_back();
  }
  return out;
}

// Returns XXH3-64 of the normalized name with seed 0.
// Returns 0 for a name that normalizes to nothing, and 1 for a name whose hash is 0, since 0 is never a key.
inline uint64_t key(std::string_view name) {
  const std::string normalized = normalize(name);
  if (normalized.empty()) {
    return 0;
  }
  const uint64_t hash = XXH3_64bits(normalized.data(), normalized.size());
  return hash != 0 ? hash : 1;
}

} // namespace remixapi_asset_name
