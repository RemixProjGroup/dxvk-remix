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
  // A texture file that is open, with none of its mips loaded.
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

  Rc<ManagedTexture> makeTexture(VkFormat fileFormat, ColorSpace colorSpace) {
    Rc<ManagedTexture> texture = new ManagedTexture();
    texture->setAssetData(new OpenedFile(fileFormat));
    texture->m_colorSpace = colorSpace;
    texture->m_uniqueKey = 1;
    return texture;
  }

  // A material can be built before its textures have images, and an object that is kept from frame to frame keeps it.
  // The format it reads then has to be the format of the image to come.
  bool testFormatBeforeImage() {
    for (const ColorSpace colorSpace : { ColorSpace::AUTO, ColorSpace::FORCE_BC_SRGB }) {
      for (uint32_t i = VK_FORMAT_UNDEFINED; i <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK; ++i) {
        const Rc<ManagedTexture> texture = makeTexture(VkFormat(i), colorSpace);
        const TextureRef ref(texture);
        if (!ref.isImageEmpty() || ref.getFormat() != texture->imageCreateInfo().format) {
          std::cerr << "format " << i << " is not known before its image" << std::endl;
          return false;
        }
      }
    }

    const auto isSrgb = [](VkFormat fileFormat, ColorSpace colorSpace) {
      return TextureUtils::isSRGB(TextureRef(makeTexture(fileFormat, colorSpace)).getFormat());
    };
    // An sRGB colour texture, a colour texture whose file cannot say sRGB, and a normal map.
    if (!isSrgb(VK_FORMAT_BC7_SRGB_BLOCK, ColorSpace::AUTO) ||
        !isSrgb(VK_FORMAT_BC7_UNORM_BLOCK, ColorSpace::FORCE_BC_SRGB) ||
        isSrgb(VK_FORMAT_BC5_UNORM_BLOCK, ColorSpace::AUTO)) {
      std::cerr << "a texture without an image gives the wrong colour space" << std::endl;
      return false;
    }

    if (TextureRef().getFormat() != VK_FORMAT_UNDEFINED) {
      std::cerr << "an empty texture reference has a format" << std::endl;
      return false;
    }
    return true;
  }

  // The terrain baker reads an sRGB texture through a view of toUNORM()'s format.
  // Both conversions have to lead to each other, and a format without the decode has to stay as it is.
  bool testFormatWithoutDecode() {
    uint32_t srgbFormatCount = 0;
    for (uint32_t i = VK_FORMAT_UNDEFINED; i <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK; ++i) {
      const VkFormat format = VkFormat(i);
      const VkFormat encoded = TextureUtils::toUNORM(format);
      if (TextureUtils::isSRGB(encoded)) {
        std::cerr << "format " << i << " still decodes" << std::endl;
        return false;
      }
      if (TextureUtils::isSRGB(format)) {
        ++srgbFormatCount;
        if (encoded == format || TextureUtils::toSRGB(encoded) != format) {
          std::cerr << "format " << i << " does not come back" << std::endl;
          return false;
        }
      } else if (encoded != format) {
        std::cerr << "format " << i << " changed" << std::endl;
        return false;
      }
    }

    // Seven uncompressed formats, and BC1 (with and without alpha), BC2, BC3 and BC7.
    if (srgbFormatCount != 12) {
      std::cerr << srgbFormatCount << " sRGB formats instead of 12" << std::endl;
      return false;
    }
    return true;
  }
}

int main() {
  if (!testFormatBeforeImage()) {
    return -1;
  }
  std::cout << "A texture's format is known before its image is loaded" << std::endl;

  if (!testFormatWithoutDecode()) {
    return -1;
  }
  std::cout << "All sRGB formats have a view without the decode" << std::endl;
  return 0;
}
