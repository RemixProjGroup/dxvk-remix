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

// The asset name rule of buffer meshes (remixapi_AssetKeyEXT::assetName), which mods depend on.

#include <cstdint>
#include <cstdio>
#include <string>

#include "../../../src/util/util_remix_api_asset_name.h"

namespace {

  int g_failures = 0;

  void check(bool ok, const char* what) {
    if (!ok) {
      std::printf("FAILED: %s\n", what);
      ++g_failures;
    }
  }

  void testNormalize() {
    using remixapi_asset_name::normalize;
    check(normalize("Meshes\\Rocks\\Rock01.NIF") == "meshes/rocks/rock01.nif", "backslashes become slashes and letters lowercase");
    check(normalize("./meshes//rocks///rock01.nif") == "meshes/rocks/rock01.nif", "leading ./ goes and slash runs become one");
    check(normalize("/meshes/rock01.nif/") == "meshes/rock01.nif", "leading and trailing slashes go");
    check(normalize("././/meshes/rock01.nif") == "meshes/rock01.nif", "repeated leading ./ segments go");
    check(normalize("meshes/./rock01.nif") == "meshes/./rock01.nif", "an inner ./ stays");
    check(normalize("../meshes/rock01.nif") == "../meshes/rock01.nif", "a leading ../ stays");
    check(normalize("Caf\xC3\xA9/Mesh") == "caf\xC3\xA9/mesh", "bytes past ASCII stay as they are");
    check(normalize("").empty() && normalize("/").empty() && normalize("./").empty(), "names of only separators are empty");
  }

  void testKey() {
    using remixapi_asset_name::key;
    using remixapi_asset_name::normalize;
    const std::string normalized = normalize("Meshes\\Rocks\\Rock01.NIF");
    check(key("Meshes\\Rocks\\Rock01.NIF") == XXH3_64bits(normalized.data(), normalized.size()),
          "the key is XXH3-64 of the normalized name");
    check(key("Meshes\\Rocks\\Rock01.NIF") == key("./meshes//rocks/rock01.nif"), "spellings of one path share a key");
    check(key("meshes/rock01.nif") != key("meshes/rock02.nif"), "different paths have different keys");
    check(key("") == 0 && key("//") == 0, "an empty name has no key");
  }

}

int main() {
  testNormalize();
  testKey();

  if (g_failures != 0) {
    std::printf("%d check(s) failed.\n", g_failures);
    return 1;
  }
  std::printf("All Remix API asset name tests passed.\n");
  return 0;
}
