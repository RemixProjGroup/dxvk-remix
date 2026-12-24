/*
* Copyright (c) 2021-2026, NVIDIA CORPORATION. All rights reserved.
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

#include "../utility/packing_helpers.h"

// This function can be executed on the CPU or GPU!!
#ifdef __cplusplus
#define asfloat(x) *reinterpret_cast<const float*>(&x)
#define asuint(x) *reinterpret_cast<const uint32_t*>(&x)
#define WriteBuffer(T) T*
#define ReadBuffer(T) const T*

// CPU-side half-float to float conversion (GPU uses the f16tof32 intrinsic built-in)
#include "../utility/f16_conversion.h"

#else
#define WriteBuffer(T) RWStructuredBuffer<T>
#define ReadBuffer(T) StructuredBuffer<T>
#endif

namespace interleaver {

  enum SupportedVkFormats : uint32_t {
    VK_FORMAT_R8G8B8A8_UNORM = 37,
    VK_FORMAT_A2B10G10R10_SNORM_PACK32 = 65,

    // Passthrough format mapping
    VK_FORMAT_B8G8R8A8_UNORM = 44,
    VK_FORMAT_R16G16_SFLOAT = 83,
    VK_FORMAT_R32G32_SFLOAT = 103,
    VK_FORMAT_R32G32B32_SFLOAT = 106,
    VK_FORMAT_R32G32B32A32_SFLOAT = 109,

    // Read only by the exact decode (INTERLEAVE_DECODE_EXACT)
    VK_FORMAT_R8G8B8A8_SNORM = 38,
    VK_FORMAT_A2B10G10R10_UNORM_PACK32 = 64,
    VK_FORMAT_R16G16_UNORM = 77,
    VK_FORMAT_R16G16_SNORM = 78,
    VK_FORMAT_R16G16B16_SFLOAT = 90,
    VK_FORMAT_R16G16B16A16_UNORM = 91,
    VK_FORMAT_R16G16B16A16_SNORM = 92,
    VK_FORMAT_R16G16B16A16_SFLOAT = 97,
    VK_FORMAT_R32_SFLOAT = 100,

    // Blend indices, read only by the skin decode (INTERLEAVE_DECODE_SKIN)
    VK_FORMAT_R8_UINT = 13,
    VK_FORMAT_R8G8_UINT = 20,
    VK_FORMAT_R8G8B8A8_USCALED = 39,
    VK_FORMAT_R8G8B8A8_UINT = 41,
    VK_FORMAT_R16_UINT = 74,
    VK_FORMAT_R16G16_UINT = 81,
    VK_FORMAT_R16G16B16A16_UINT = 95,
    VK_FORMAT_R32_UINT = 98,
  };

  // Returns the 32-bit words the exact decode reads for one element of the format.
  // Returns 0 for a format the exact decode does not read.
  // R16G16B16_SFLOAT occupies 6 bytes but is read as two words, so 8 bytes must be readable.
  uint32_t exactFormatWords(uint32_t format) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UNORM:
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_SNORM:
    case SupportedVkFormats::VK_FORMAT_B8G8R8A8_UNORM:
    case SupportedVkFormats::VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case SupportedVkFormats::VK_FORMAT_A2B10G10R10_SNORM_PACK32:
    case SupportedVkFormats::VK_FORMAT_R16G16_UNORM:
    case SupportedVkFormats::VK_FORMAT_R16G16_SNORM:
    case SupportedVkFormats::VK_FORMAT_R16G16_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32_SFLOAT:
      return 1;
    case SupportedVkFormats::VK_FORMAT_R16G16B16_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_UNORM:
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_SNORM:
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32_SFLOAT:
      return 2;
    case SupportedVkFormats::VK_FORMAT_R32G32B32_SFLOAT:
      return 3;
    case SupportedVkFormats::VK_FORMAT_R32G32B32A32_SFLOAT:
      return 4;
    default:
      return 0;
    }
  }

  // Returns the components that one element of the format holds, or 0 for a format the exact decode does not read.
  uint32_t exactFormatComponents(uint32_t format) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_R32_SFLOAT:
      return 1;
    case SupportedVkFormats::VK_FORMAT_R16G16_UNORM:
    case SupportedVkFormats::VK_FORMAT_R16G16_SNORM:
    case SupportedVkFormats::VK_FORMAT_R16G16_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32_SFLOAT:
      return 2;
    case SupportedVkFormats::VK_FORMAT_R16G16B16_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32B32_SFLOAT:
      return 3;
    default:
      return exactFormatWords(format) != 0 ? 4 : 0;
    }
  }

  // Returns the 32-bit words the skin decode reads for one element of a blend index format.
  // Returns 0 for a format it does not read.
  uint32_t skinIndexWords(uint32_t format) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_R8_UINT:
    case SupportedVkFormats::VK_FORMAT_R8G8_UINT:
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_USCALED:
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UINT:
    case SupportedVkFormats::VK_FORMAT_R16_UINT:
    case SupportedVkFormats::VK_FORMAT_R16G16_UINT:
    case SupportedVkFormats::VK_FORMAT_R32_UINT:
      return 1;
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_UINT:
      return 2;
    default:
      return 0;
    }
  }

  // Returns the blend indices one element of the format holds, or 0 for a format the skin decode does not read.
  uint32_t skinIndexComponents(uint32_t format) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_R8_UINT:
    case SupportedVkFormats::VK_FORMAT_R16_UINT:
    case SupportedVkFormats::VK_FORMAT_R32_UINT:
      return 1;
    case SupportedVkFormats::VK_FORMAT_R8G8_UINT:
    case SupportedVkFormats::VK_FORMAT_R16G16_UINT:
      return 2;
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_USCALED:
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UINT:
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_UINT:
      return 4;
    default:
      return 0;
    }
  }

  bool formatConversionFloatSupported(uint32_t format) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_R16G16_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32B32_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32B32A32_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UNORM:
    case SupportedVkFormats::VK_FORMAT_A2B10G10R10_SNORM_PACK32:
      return true;
    default:
      return false;
    }
  }

  bool formatConversionColorSupported(uint32_t format) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_B8G8R8A8_UNORM:
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UNORM:
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32B32_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32B32A32_SFLOAT:
      return true;
    default:
      return false;
    }
  }

  float3 convert(uint32_t format, ReadBuffer(float) input, uint32_t index) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_R16G16_SFLOAT:
    {
      // Two half-floats packed into one 32-bit word: [G(31:16) | R(15:0)] in memory
      uint data = asuint(input[index]);
      float r = f16tof32(data & 0xFFFFu);
      float g = f16tof32((data >> 16u) & 0xFFFFu);
      return float3(r, g, 0);
    }
    case SupportedVkFormats::VK_FORMAT_R32G32_SFLOAT:
      return float3(input[index + 0], input[index + 1], 0);
    case SupportedVkFormats::VK_FORMAT_R32G32B32_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32B32A32_SFLOAT:
      return float3(input[index + 0], input[index + 1], input[index + 2]);
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UNORM:
    {
      uint data = asuint(input[index]);
      float b = unorm8ToF32(uint8_t((data >> 16) & 0xFF));
      float g = unorm8ToF32(uint8_t((data >> 8) & 0xFF));
      float r = unorm8ToF32(uint8_t((data >> 0) & 0xFF));
      return float3(r, g, b) * 2.f - 1.f;
    }
    case SupportedVkFormats::VK_FORMAT_A2B10G10R10_SNORM_PACK32:
    {
      uint data = asuint(input[index]);
      float b = unorm10ToF32(data >> 20);
      float g = unorm10ToF32(data >> 10);
      float r = unorm10ToF32(data >> 0);
      return float3(r, g, b);
    }
    }
    return float3(1, 1, 1);
  }

  uint32_t packColorChannel(float value) {
    // A NaN fails the first comparison and becomes 0.
    const float clamped = value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f;
    return uint32_t(clamped * 255.0f + 0.5f);
  }

  // Packs a color into the B8G8R8A8_UNORM layout of the interleaved vertex.
  uint32_t packColor(float r, float g, float b, float a) {
    return packColorChannel(b) | (packColorChannel(g) << 8u) | (packColorChannel(r) << 16u) | (packColorChannel(a) << 24u);
  }

  // Returns the vertex color in the B8G8R8A8_UNORM layout of the interleaved vertex.
  // Returns opaque white for a format that formatConversionColorSupported does not name.
  uint32_t convertColor(uint32_t format, ReadBuffer(uint32_t) input, uint32_t index) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_B8G8R8A8_UNORM:
      return input[index];
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UNORM:
    {
      const uint32_t data = input[index];
      return (data & 0xFF00FF00u) | ((data >> 16u) & 0xFFu) | ((data & 0xFFu) << 16u);
    }
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_SFLOAT:
    {
      const uint32_t rg = input[index];
      const uint32_t ba = input[index + 1u];
      return packColor(f16tof32(rg & 0xFFFFu), f16tof32(rg >> 16u), f16tof32(ba & 0xFFFFu), f16tof32(ba >> 16u));
    }
    case SupportedVkFormats::VK_FORMAT_R32G32B32_SFLOAT:
    case SupportedVkFormats::VK_FORMAT_R32G32B32A32_SFLOAT:
    {
      const uint32_t r = input[index];
      const uint32_t g = input[index + 1u];
      const uint32_t b = input[index + 2u];
      float alpha = 1.0f;
      if (format == SupportedVkFormats::VK_FORMAT_R32G32B32A32_SFLOAT) {
        const uint32_t a = input[index + 3u];
        alpha = asfloat(a);
      }
      return packColor(asfloat(r), asfloat(g), asfloat(b), alpha);
    }
    }
    return 0xFFFFFFFFu;
  }

#ifndef __cplusplus
  float exactUnorm(uint32_t bits, uint32_t width) {
    const uint32_t mask = (1u << width) - 1u;
    return float(bits & mask) / float(mask);
  }

  // Sign-extends the low width bits and maps them to -1..1, as Vulkan's SNORM does.
  float exactSnorm(uint32_t bits, uint32_t width) {
    const int value = int(bits << (32u - width)) >> int(32u - width);
    const float maxValue = float((1u << (width - 1u)) - 1u);
    return max(float(value) / maxValue, -1.0f);
  }

  float4 decodeExactWords(uint32_t format, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3) {
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_R32_SFLOAT:
      return float4(asfloat(w0), 0.0f, 0.0f, 1.0f);
    case SupportedVkFormats::VK_FORMAT_R32G32_SFLOAT:
      return float4(asfloat(w0), asfloat(w1), 0.0f, 1.0f);
    case SupportedVkFormats::VK_FORMAT_R32G32B32_SFLOAT:
      return float4(asfloat(w0), asfloat(w1), asfloat(w2), 1.0f);
    case SupportedVkFormats::VK_FORMAT_R32G32B32A32_SFLOAT:
      return float4(asfloat(w0), asfloat(w1), asfloat(w2), asfloat(w3));
    case SupportedVkFormats::VK_FORMAT_R16G16_SFLOAT:
      return float4(f16tof32(w0 & 0xFFFFu), f16tof32(w0 >> 16u), 0.0f, 1.0f);
    case SupportedVkFormats::VK_FORMAT_R16G16B16_SFLOAT:
      return float4(f16tof32(w0 & 0xFFFFu), f16tof32(w0 >> 16u), f16tof32(w1 & 0xFFFFu), 1.0f);
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_SFLOAT:
      return float4(f16tof32(w0 & 0xFFFFu), f16tof32(w0 >> 16u), f16tof32(w1 & 0xFFFFu), f16tof32(w1 >> 16u));
    case SupportedVkFormats::VK_FORMAT_R16G16_UNORM:
      return float4(exactUnorm(w0, 16u), exactUnorm(w0 >> 16u, 16u), 0.0f, 1.0f);
    case SupportedVkFormats::VK_FORMAT_R16G16_SNORM:
      return float4(exactSnorm(w0, 16u), exactSnorm(w0 >> 16u, 16u), 0.0f, 1.0f);
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_UNORM:
      return float4(exactUnorm(w0, 16u), exactUnorm(w0 >> 16u, 16u), exactUnorm(w1, 16u), exactUnorm(w1 >> 16u, 16u));
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_SNORM:
      return float4(exactSnorm(w0, 16u), exactSnorm(w0 >> 16u, 16u), exactSnorm(w1, 16u), exactSnorm(w1 >> 16u, 16u));
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UNORM:
      return float4(exactUnorm(w0, 8u), exactUnorm(w0 >> 8u, 8u), exactUnorm(w0 >> 16u, 8u), exactUnorm(w0 >> 24u, 8u));
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_SNORM:
      return float4(exactSnorm(w0, 8u), exactSnorm(w0 >> 8u, 8u), exactSnorm(w0 >> 16u, 8u), exactSnorm(w0 >> 24u, 8u));
    case SupportedVkFormats::VK_FORMAT_B8G8R8A8_UNORM:
      return float4(exactUnorm(w0 >> 16u, 8u), exactUnorm(w0 >> 8u, 8u), exactUnorm(w0, 8u), exactUnorm(w0 >> 24u, 8u));
    case SupportedVkFormats::VK_FORMAT_A2B10G10R10_UNORM_PACK32:
      return float4(exactUnorm(w0, 10u), exactUnorm(w0 >> 10u, 10u), exactUnorm(w0 >> 20u, 10u), exactUnorm(w0 >> 30u, 2u));
    case SupportedVkFormats::VK_FORMAT_A2B10G10R10_SNORM_PACK32:
      return float4(exactSnorm(w0, 10u), exactSnorm(w0 >> 10u, 10u), exactSnorm(w0 >> 20u, 10u), exactSnorm(w0 >> 30u, 2u));
    }
    return float4(0.0f, 0.0f, 0.0f, 1.0f);
  }

  // Reads only the words the format occupies, so an element at the end of its buffer stays in bounds.
  float4 loadExact(uint32_t format, ReadBuffer(float) input, uint32_t index) {
    const uint32_t words = exactFormatWords(format);
    const uint32_t w0 = asuint(input[index]);
    uint32_t w1 = 0u;
    uint32_t w2 = 0u;
    uint32_t w3 = 0u;
    if (words > 1u) {
      w1 = asuint(input[index + 1u]);
    }
    if (words > 2u) {
      w2 = asuint(input[index + 2u]);
    }
    if (words > 3u) {
      w3 = asuint(input[index + 3u]);
    }
    return decodeExactWords(format, w0, w1, w2, w3);
  }

  float4 loadExactColor(uint32_t format, ReadBuffer(uint32_t) input, uint32_t index) {
    const uint32_t words = exactFormatWords(format);
    const uint32_t w0 = input[index];
    uint32_t w1 = 0u;
    uint32_t w2 = 0u;
    uint32_t w3 = 0u;
    if (words > 1u) {
      w1 = input[index + 1u];
    }
    if (words > 2u) {
      w2 = input[index + 2u];
    }
    if (words > 3u) {
      w3 = input[index + 3u];
    }
    return decodeExactWords(format, w0, w1, w2, w3);
  }

  float4 swizzleExact(float4 value, uint32_t decodeFlags, uint32_t swizzleBit) {
    if ((decodeFlags & swizzleBit) != 0) {
      return value.zyxw;
    }
    return value;
  }

  // Returns the blend indices of one vertex packed into bytes, the first in the lowest byte, as gpu_skinning reads them.
  // An index past 255 becomes 0.
  uint32_t loadSkinIndices(uint32_t format, ReadBuffer(uint32_t) input, uint32_t index, bool swizzle) {
    const uint32_t w0 = input[index];
    uint4 indices = uint4(0u, 0u, 0u, 0u);
    switch (format) {
    case SupportedVkFormats::VK_FORMAT_R8_UINT:
      indices.x = w0 & 0xFFu;
      break;
    case SupportedVkFormats::VK_FORMAT_R8G8_UINT:
      indices = uint4(w0 & 0xFFu, (w0 >> 8u) & 0xFFu, 0u, 0u);
      break;
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_USCALED:
    case SupportedVkFormats::VK_FORMAT_R8G8B8A8_UINT:
      indices = uint4(w0 & 0xFFu, (w0 >> 8u) & 0xFFu, (w0 >> 16u) & 0xFFu, w0 >> 24u);
      break;
    case SupportedVkFormats::VK_FORMAT_R16_UINT:
      indices.x = w0 & 0xFFFFu;
      break;
    case SupportedVkFormats::VK_FORMAT_R16G16_UINT:
      indices = uint4(w0 & 0xFFFFu, w0 >> 16u, 0u, 0u);
      break;
    case SupportedVkFormats::VK_FORMAT_R16G16B16A16_UINT:
    {
      const uint32_t w1 = input[index + 1u];
      indices = uint4(w0 & 0xFFFFu, w0 >> 16u, w1 & 0xFFFFu, w1 >> 16u);
      break;
    }
    case SupportedVkFormats::VK_FORMAT_R32_UINT:
      indices.x = w0;
      break;
    }
    if (swizzle) {
      indices = indices.zyxw;
    }
    const uint32_t x = indices.x < 256u ? indices.x : 0u;
    const uint32_t y = indices.y < 256u ? indices.y : 0u;
    const uint32_t z = indices.z < 256u ? indices.z : 0u;
    const uint32_t w = indices.w < 256u ? indices.w : 0u;
    return x | (y << 8u) | (z << 16u) | (w << 24u);
  }

  // The decode of INTERLEAVE_DECODE_SKIN. The weights are read through the position fields of cb and the indices
  // through the color0 fields. Per vertex it writes the first three weights as floats and the packed indices.
  void interleaveSkin(const uint32_t idx, WriteBuffer(float) dst, ReadBuffer(float) srcWeights, ReadBuffer(uint32_t) srcIndices, const InterleaveGeometryArgs cb) {
    const uint32_t srcVertexIndex = idx + cb.minVertexIndex;
    const uint32_t base = idx * cb.outputStride;

    float4 weights = loadExact(cb.positionFormat, srcWeights, srcVertexIndex * cb.positionStride + cb.positionOffset);
    weights = swizzleExact(weights, cb.decodeFlags, INTERLEAVE_DECODE_SWIZZLE_POSITION);
    dst[base + 0u] = weights.x;
    dst[base + 1u] = weights.y;
    dst[base + 2u] = weights.z;

    uint32_t packed = 0u;
    if (cb.hasColor0) {
      const bool swizzle = (cb.decodeFlags & INTERLEAVE_DECODE_SWIZZLE_COLOR0) != 0;
      packed = loadSkinIndices(cb.color0Format, srcIndices, srcVertexIndex * cb.color0Stride + cb.color0Offset, swizzle);
    }
    dst[base + 3u] = asfloat(packed);
  }

  // The interleave of INTERLEAVE_DECODE_EXACT. It writes the same output layout as interleave.
  void interleaveExact(const uint32_t idx, WriteBuffer(float) dst, ReadBuffer(float) srcPosition, ReadBuffer(float) srcNormal, ReadBuffer(float) srcTexcoord, ReadBuffer(uint32_t) srcColor0, const InterleaveGeometryArgs cb) {
    const uint32_t srcVertexIndex = idx + cb.minVertexIndex;
    const uint32_t base = idx * cb.outputStride;
    uint32_t writeOffset = 0;

    float4 position = loadExact(cb.positionFormat, srcPosition, srcVertexIndex * cb.positionStride + cb.positionOffset);
    position = swizzleExact(position, cb.decodeFlags, INTERLEAVE_DECODE_SWIZZLE_POSITION);
    dst[base + writeOffset++] = position.x * cb.positionScaleX + cb.positionBiasX;
    dst[base + writeOffset++] = position.y * cb.positionScaleY + cb.positionBiasY;
    dst[base + writeOffset++] = position.z * cb.positionScaleZ + cb.positionBiasZ;

    if (cb.hasNormals) {
      float4 normal = loadExact(cb.normalFormat, srcNormal, srcVertexIndex * cb.normalStride + cb.normalOffset);
      normal = swizzleExact(normal, cb.decodeFlags, INTERLEAVE_DECODE_SWIZZLE_NORMAL);
      dst[base + writeOffset++] = normal.x * cb.normalScaleX + cb.normalBiasX;
      dst[base + writeOffset++] = normal.y * cb.normalScaleY + cb.normalBiasY;
      dst[base + writeOffset++] = normal.z * cb.normalScaleZ + cb.normalBiasZ;
    } else if (cb.forceNormals) {
      dst[base + writeOffset++] = 0.0f;
      dst[base + writeOffset++] = 0.0f;
      dst[base + writeOffset++] = 0.0f;
    }

    if (cb.hasTexcoord) {
      float4 texcoord = loadExact(cb.texcoordFormat, srcTexcoord, srcVertexIndex * cb.texcoordStride + cb.texcoordOffset);
      texcoord = swizzleExact(texcoord, cb.decodeFlags, INTERLEAVE_DECODE_SWIZZLE_TEXCOORD);
      dst[base + writeOffset++] = texcoord.x * cb.texcoordScaleX + cb.texcoordBiasX;
      dst[base + writeOffset++] = texcoord.y * cb.texcoordScaleY + cb.texcoordBiasY;
    }

    if (cb.hasColor0) {
      float4 color0 = loadExactColor(cb.color0Format, srcColor0, srcVertexIndex * cb.color0Stride + cb.color0Offset);
      color0 = swizzleExact(color0, cb.decodeFlags, INTERLEAVE_DECODE_SWIZZLE_COLOR0);
      dst[base + writeOffset++] = asfloat(packColor(color0.x, color0.y, color0.z, color0.w));
    }
  }
#endif

  void interleave(const uint32_t idx, WriteBuffer(float) dst, ReadBuffer(float) srcPosition, ReadBuffer(float) srcNormal, ReadBuffer(float) srcTexcoord, ReadBuffer(uint32_t) srcColor0, const InterleaveGeometryArgs cb) {
#ifndef __cplusplus
    if ((cb.decodeFlags & INTERLEAVE_DECODE_SKIN) != 0) {
      interleaveSkin(idx, dst, srcPosition, srcColor0, cb);
      return;
    }
    if ((cb.decodeFlags & INTERLEAVE_DECODE_EXACT) != 0) {
      interleaveExact(idx, dst, srcPosition, srcNormal, srcTexcoord, srcColor0, cb);
      return;
    }
#endif

    const uint32_t srcVertexIndex = idx + cb.minVertexIndex;

    uint32_t writeOffset = 0;

    float3 position = convert(cb.positionFormat, srcPosition, srcVertexIndex * cb.positionStride + cb.positionOffset);
    dst[idx * cb.outputStride + writeOffset++] = position.x;
    dst[idx * cb.outputStride + writeOffset++] = position.y;
    dst[idx * cb.outputStride + writeOffset++] = position.z;

    if (cb.hasNormals) {
      float3 normals = convert(cb.normalFormat, srcNormal, srcVertexIndex * cb.normalStride + cb.normalOffset);
      dst[idx * cb.outputStride + writeOffset++] = normals.x;
      dst[idx * cb.outputStride + writeOffset++] = normals.y;
      dst[idx * cb.outputStride + writeOffset++] = normals.z;
    } else if (cb.forceNormals) {
      // Reserve normal space with zeros; will be filled by smooth normals pass
      dst[idx * cb.outputStride + writeOffset++] = 0.0f;
      dst[idx * cb.outputStride + writeOffset++] = 0.0f;
      dst[idx * cb.outputStride + writeOffset++] = 0.0f;
    }

    if (cb.hasTexcoord) {
      float3 texcoords = convert(cb.texcoordFormat, srcTexcoord, srcVertexIndex * cb.texcoordStride + cb.texcoordOffset);
      dst[idx * cb.outputStride + writeOffset++] = texcoords.x;
      dst[idx * cb.outputStride + writeOffset++] = texcoords.y;
    }

    if (cb.hasColor0) {
      const uint32_t color0 = convertColor(cb.color0Format, srcColor0, srcVertexIndex * cb.color0Stride + cb.color0Offset);
      dst[idx * cb.outputStride + writeOffset++] = asfloat(color0);
    }
  }
}

#ifdef __cplusplus
#undef WriteBuffer
#undef ReadBuffer

#undef asfloat
#undef asuint
#endif