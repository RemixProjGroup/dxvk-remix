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

#include <iostream>

#include "../../test_utils.h"
#include "rtx_render/rtx_texture.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_texture_srgb_formats.log");
}

using namespace dxvk;

namespace {
  // A texture file that was opened, of which nothing is loaded.
  class OpenedFile : public AssetData {
  public:
    explicit OpenedFile(VkFormat format) {
      m_info.type = AssetType::Image2D;
      m_info.format = format;
      m_info.extent = { 2048, 2048, 1 };
      m_info.mipLevels = 12;
      m_info.mininumLevelsToUpload = 1;
      m_info.numLayers = 1;
    }
    const void* data(int, int) override { return nullptr; }
    void placement(int, int, int, uint64_t& offset, size_t& size) const override { offset = 0; size = 0; }
    void evictCache(int, int) override { }
    void releaseSource() override { }
  };

  // A material asks for its textures' formats when it is built, which can be before their images arrive, and a retained
  // object keeps the answer. It has to be the format of the image to come: with a wrong one the renderer decodes the colour
  // a second time.
  bool formatIsKnownBeforeTheImage() {
    for (const ColorSpace colorSpace : { ColorSpace::AUTO, ColorSpace::FORCE_BC_SRGB }) {
      for (uint32_t i = VK_FORMAT_UNDEFINED; i <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK; ++i) {
        Rc<ManagedTexture> texture = new ManagedTexture();
        texture->m_assetData = new OpenedFile(VkFormat(i));
        texture->m_colorSpace = colorSpace;
        texture->m_uniqueKey = 1;
        const TextureRef ref(texture);
        if (!ref.isImageEmpty() || ref.getFormat() != texture->imageCreateInfo().format) {
          std::cerr << "format " << i << " is not known before its image" << std::endl;
          return false;
        }
      }
    }
    const auto decodes = [](VkFormat file, ColorSpace colorSpace) {
      Rc<ManagedTexture> texture = new ManagedTexture();
      texture->m_assetData = new OpenedFile(file);
      texture->m_colorSpace = colorSpace;
      texture->m_uniqueKey = 1;
      return TextureUtils::isSRGB(TextureRef(texture).getFormat());
    };
    // A remade colour texture (BC7 sRGB), one whose file cannot say sRGB, and a normal map.
    if (!decodes(VK_FORMAT_BC7_SRGB_BLOCK, ColorSpace::AUTO) || !decodes(VK_FORMAT_BC7_UNORM_BLOCK, ColorSpace::FORCE_BC_SRGB) ||
        decodes(VK_FORMAT_BC5_UNORM_BLOCK, ColorSpace::AUTO)) {
      std::cerr << "a texture that is not loaded gives the wrong colour space" << std::endl;
      return false;
    }
    // No texture at all has no format, and is not decoded.
    return TextureRef().getFormat() == VK_FORMAT_UNDEFINED && !TextureUtils::isSRGB(VK_FORMAT_UNDEFINED);
  }
}

int main() {
  if (!formatIsKnownBeforeTheImage()) {
    return -1;
  }
  std::cout << "A texture's format is known before its image is loaded" << std::endl;

  // The terrain baker reads an sRGB texture through a view of toUNORM()'s format. The pair has to be compatible: both ways
  // lead to the same format, and no format without the decode changes.
  uint32_t srgbFormats = 0;
  for (uint32_t i = VK_FORMAT_UNDEFINED; i <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK; ++i) {
    const VkFormat format = VkFormat(i);
    const VkFormat encoded = TextureUtils::toUNORM(format);
    if (TextureUtils::isSRGB(encoded)) {
      std::cerr << "format " << i << " still decodes" << std::endl;
      return -1;
    }
    if (TextureUtils::isSRGB(format)) {
      ++srgbFormats;
      if (encoded == format || TextureUtils::toSRGB(encoded) != format) {
        std::cerr << "format " << i << " does not come back" << std::endl;
        return -1;
      }
    } else if (encoded != format) {
      std::cerr << "format " << i << " changed" << std::endl;
      return -1;
    }
  }
  // Seven uncompressed formats and BC1 (with and without alpha), BC2, BC3 and BC7.
  if (srgbFormats != 12) {
    std::cerr << srgbFormats << " sRGB formats instead of 12" << std::endl;
    return -1;
  }
  std::cout << "All sRGB formats have a view without the decode" << std::endl;
  return 0;
}
