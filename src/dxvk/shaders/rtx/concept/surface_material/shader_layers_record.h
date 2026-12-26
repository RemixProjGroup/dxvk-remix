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

// The layer entries of a surface material extension entry with SURFACE_MATERIAL_EXTENSION_FLAG_SHADER_LAYERS: an albedo
// mixed from several textures (rtx.worldSpaceCapture.shaderLayers). Each entry is 32 16-bit words, as every extension
// entry is. They follow the extension entry and its BSDF entry, if it has one. See documentation/ShaderLayers.md,
// "The record".
//
// A record is one group: what one pass of the game mixes. The passes the game blends over a surface follow it as further
// groups, bottom first, each with entries of its own and the way it joins the colour below (SHADER_LAYERS_MODE_*).
//
// Texture slots: 0 to 3 are the paints in mixing order, 4 the mask, 5 the detail.
//
// Entry 0:
//   word 0      flags (SHADER_LAYERS_FLAG_*), the layer count in bits 0-2, the map count - 1 in bits 8-9, the mode in
//               bits 10-12
//   word 1      the map of each texture slot, 2 bits per slot; the gain's map in bits 12-13
//   word 2      the detail channel of each colour lane, 2 bits each; the basis of each map, 2 bits each from bit 6
//   word 3      unused
//   words 4-9   texture index per slot, BINDING_INDEX_INVALID for a paint the game binds no texture for (opaque black)
//   words 10-15 sampler index per slot
//   words 16-19 the detail's scale, offset, scale by gain and offset by gain, f16
//   words 20-31 the shares of layers 0 and 1: mask factors (4), alpha factor, bias, f16
// Entry 1:
//   words 0-11  the shares of layers 2 and 3
//   words 16-31 map 0: two rows of four f32
// Entry 2 (more than one map): maps 1 and 2. Entry 3 (four maps): map 3.
// Last entry with SHADER_LAYERS_FLAG_REPLACED, for paints that have a replacement material:
//   words 0-3   normal texture index per paint, 0xFFFF without one
//   words 4-7   roughness texture index per paint, 0xFFFF without one
//   words 8-11  sampler feedback stamp per paint, SAMPLER_FEEDBACK_INVALID without one
//   words 12-15 roughness per paint without a roughness texture, f16; negative for the surface's own
//   word 16     bits 0-3: the paint's texel is linear where the game's shader reads a display value;
//               bits 4-7: its normal holds tangent-space XY instead of an octahedral direction
//
// A group with SHADER_LAYERS_FLAG_WEIGHTED holds up to seven paints whose shares are weights of the mesh's vertices. It
// always has two entries. All of its paints are read with map 0, and it has no shares, mask or detail.
// Entry 0:
//   word 0      flags as above, the paint count in bits 0-2
//   word 1      the weight each of paints 0 to 4 takes, 3 bits each: 0 to 3 is the first captured vector, 4 to 7 the second
//   word 2      the weights of paints 5 and 6, 3 bits each; the basis of map 0 in bits 6-7
//   word 3      bits 0-6: the paint's texel is linear where the game's shader reads a display value;
//               bit 7: the mix is multiplied by the vertex colour; bits 8-14: the paint's normal holds tangent-space XY
//   words 4-10  colour texture index per paint
//   words 11-17 normal texture index per paint, 0xFFFF without one
//   words 18-24 roughness texture index per paint, 0xFFFF without one
//   words 25-31 sampler feedback stamp per paint, SAMPLER_FEEDBACK_INVALID without one
// Entry 1:
//   words 0-6   sampler index per paint
//   words 7-13  roughness per paint without a roughness texture, f16; negative for the surface's own
//   words 16-31 map 0

#define SHADER_LAYERS_WORDS_PER_ENTRY 32

#define SHADER_LAYERS_FLAG_SUM (1 << 3)
#define SHADER_LAYERS_FLAG_MASK (1 << 4)
#define SHADER_LAYERS_FLAG_DETAIL (1 << 5)
#define SHADER_LAYERS_FLAG_END_TO_LINEAR (1 << 6)
#define SHADER_LAYERS_FLAG_GAIN (1 << 7)
#define SHADER_LAYERS_MAP_COUNT_SHIFT 8
#define SHADER_LAYERS_MODE_SHIFT 10
// Another group follows this one.
#define SHADER_LAYERS_FLAG_FOLLOWED (1 << 13)
// The group ends with an entry for its replaced paints.
#define SHADER_LAYERS_FLAG_REPLACED (1 << 14)
// The paints' shares are vertex weights.
#define SHADER_LAYERS_FLAG_WEIGHTED (1 << 15)

// How a group joins the colour below it, as the blend of its pass does. The mix's coverage is what the pass writes as its
// alpha.
#define SHADER_LAYERS_MODE_BASE 0
#define SHADER_LAYERS_MODE_COVERS 1  // the colour below keeps 1 - coverage of itself
#define SHADER_LAYERS_MODE_ADDS 2    // the mix is added
#define SHADER_LAYERS_MODE_SCALES 4  // the mix is multiplied by its coverage before it is added
#define SHADER_LAYERS_MODE_ERASE SHADER_LAYERS_MODE_COVERS
#define SHADER_LAYERS_MODE_PREMULTIPLIED (SHADER_LAYERS_MODE_COVERS | SHADER_LAYERS_MODE_ADDS)
#define SHADER_LAYERS_MODE_OVER (SHADER_LAYERS_MODE_COVERS | SHADER_LAYERS_MODE_ADDS | SHADER_LAYERS_MODE_SCALES)
#define SHADER_LAYERS_MODE_ADD SHADER_LAYERS_MODE_ADDS
#define SHADER_LAYERS_MODE_ADD_SCALED (SHADER_LAYERS_MODE_ADDS | SHADER_LAYERS_MODE_SCALES)

#define SHADER_LAYERS_MAX_GROUPS 4

#define SHADER_LAYERS_SLOT_MASK 4
#define SHADER_LAYERS_SLOT_DETAIL 5
#define SHADER_LAYERS_SLOTS 6

#define SHADER_LAYERS_BASIS_TEXCOORD 0
#define SHADER_LAYERS_BASIS_POSITION 1
#define SHADER_LAYERS_BASIS_NORMAL 2
#define SHADER_LAYERS_BASIS_TEXCOORD1 3

#define SHADER_LAYERS_WORD_TEXTURES 4
#define SHADER_LAYERS_WORD_SAMPLERS 10
#define SHADER_LAYERS_WORD_DETAIL 16
#define SHADER_LAYERS_WORD_SHARES 20
#define SHADER_LAYERS_WORD_MAP0 (SHADER_LAYERS_WORDS_PER_ENTRY + 16)

#define SHADER_LAYERS_REPLACED_WORD_NORMAL 0
#define SHADER_LAYERS_REPLACED_WORD_ROUGHNESS 4
#define SHADER_LAYERS_REPLACED_WORD_FEEDBACK 8
#define SHADER_LAYERS_REPLACED_WORD_ROUGHNESS_CONSTANT 12
#define SHADER_LAYERS_REPLACED_WORD_FLAGS 16
#define SHADER_LAYERS_REPLACED_NORMAL_XY_SHIFT 4

#define SHADER_LAYERS_WEIGHTED_MAX_PAINTS 7
#define SHADER_LAYERS_WEIGHTED_WORD_LANES 1
#define SHADER_LAYERS_WEIGHTED_WORD_LANES_AND_BASIS 2
#define SHADER_LAYERS_WEIGHTED_WORD_FLAGS 3
#define SHADER_LAYERS_WEIGHTED_FLAG_TINT (1 << 7)
#define SHADER_LAYERS_WEIGHTED_NORMAL_XY_SHIFT 8
#define SHADER_LAYERS_WEIGHTED_WORD_COLOUR 4
#define SHADER_LAYERS_WEIGHTED_WORD_NORMAL 11
#define SHADER_LAYERS_WEIGHTED_WORD_ROUGHNESS 18
#define SHADER_LAYERS_WEIGHTED_WORD_FEEDBACK 25
#define SHADER_LAYERS_WEIGHTED_WORD_SAMPLER (SHADER_LAYERS_WORDS_PER_ENTRY + 0)
#define SHADER_LAYERS_WEIGHTED_WORD_ROUGHNESS_CONSTANT (SHADER_LAYERS_WORDS_PER_ENTRY + 7)

// The number of entries a record with mapCount maps takes, without the one for replaced paints.
#define SHADER_LAYERS_ENTRY_COUNT(mapCount) (2 + ((mapCount) > 1 ? 1 : 0) + ((mapCount) > 3 ? 1 : 0))

// The first word of map i (0 to 3) and of the shares of layer i, counted from the start of entry 0.
#define SHADER_LAYERS_MAP_WORD(i) ((i) == 0 ? SHADER_LAYERS_WORD_MAP0 : (1 + ((i) + 1) / 2) * SHADER_LAYERS_WORDS_PER_ENTRY + (((i) + 1) % 2) * 16)
#define SHADER_LAYERS_SHARE_WORD(i) ((i) < 2 ? SHADER_LAYERS_WORD_SHARES + (i) * 6 : SHADER_LAYERS_WORDS_PER_ENTRY + ((i) - 2) * 6)

#ifdef __cplusplus
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dxvk {
  // A layered albedo in plain numbers, as the frontend's recipe gives it, for packing into the entries.
  struct ShaderLayersRecord {
    uint32_t layerCount = 0;
    bool sum = false;
    bool hasMask = false;
    bool hasDetail = false;
    bool endToLinear = true;
    uint32_t mode = SHADER_LAYERS_MODE_BASE;
    bool followed = false;
    int gainMap = -1;
    uint32_t mapCount = 0;
    std::array<uint32_t, 4> mapBasis {};
    std::array<std::array<std::array<float, 4>, 2>, 4> maps {};
    std::array<uint32_t, SHADER_LAYERS_SLOTS> textureMap {};
    std::array<uint32_t, SHADER_LAYERS_SLOTS> textures {};
    std::array<uint32_t, SHADER_LAYERS_SLOTS> samplers {};
    // Per layer: mask factors x, y, z, w, the alpha factor and the bias.
    std::array<std::array<float, 6>, 4> shares {};
    std::array<uint32_t, 3> detailChannels { 0, 1, 2 };
    // Scale, offset, scale by gain, offset by gain.
    std::array<float, 4> detail { 1.f, 0.f, 0.f, 0.f };
    // The replacement materials of the paints. Packed only when any paint has one.
    struct Replaced {
      bool any = false;
      std::array<uint32_t, 4> normals { 0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu };
      std::array<uint32_t, 4> roughness { 0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu };
      std::array<uint32_t, 4> feedbackStamps { 0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu };
      std::array<float, 4> roughnessConstants { -1.f, -1.f, -1.f, -1.f };
      std::array<bool, 4> encode {};
      std::array<bool, 4> normalXY {};
    } replaced;
  };

  // A mix by vertex weights in plain numbers (SHADER_LAYERS_FLAG_WEIGHTED).
  struct ShaderLayersWeightedRecord {
    struct Paint {
      uint32_t colour = 0xFFFFu;
      uint32_t sampler = 0xFFFFu;
      uint32_t normal = 0xFFFFu;
      uint32_t roughness = 0xFFFFu;
      uint32_t feedbackStamp = 0xFFFFu;
      float roughnessConstant = -1.f;
      // Which of the eight captured weights is the paint's.
      uint32_t weight = 0;
      bool encode = false;
      bool normalXY = false;
    };
    uint32_t paintCount = 0;
    std::array<Paint, SHADER_LAYERS_WEIGHTED_MAX_PAINTS> paints {};
    bool tint = false;
    bool endToLinear = true;
    bool followed = false;
    uint32_t mapBasis = 0;
    std::array<std::array<float, 4>, 2> map {};
  };

  using ShaderLayersEntry = std::array<uint16_t, SHADER_LAYERS_WORDS_PER_ENTRY>;

  namespace shader_layers {
    inline uint16_t toHalf(float value) {
      uint32_t bits;
      std::memcpy(&bits, &value, sizeof(bits));
      const uint32_t sign = (bits >> 16) & 0x8000u;
      int32_t exponent = int32_t((bits >> 23) & 0xFFu) - 127 + 15;
      uint32_t mantissa = bits & 0x7FFFFFu;
      if (exponent <= 0) {
        if (exponent < -10) {
          return uint16_t(sign);
        }
        mantissa |= 0x800000u;
        const uint32_t shift = uint32_t(14 - exponent);
        uint32_t half = mantissa >> shift;
        if ((mantissa >> (shift - 1)) & 1u) {
          ++half;
        }
        return uint16_t(sign | half);
      }
      if (exponent >= 31) {
        return uint16_t(sign | 0x7BFFu);
      }
      uint32_t half = (uint32_t(exponent) << 10) | (mantissa >> 13);
      if (mantissa & 0x1000u) {
        ++half;
      }
      return uint16_t(sign | half);
    }

    inline float fromHalf(uint16_t half) {
      const uint32_t sign = uint32_t(half & 0x8000u) << 16;
      const uint32_t exponent = (half >> 10) & 0x1Fu;
      const uint32_t mantissa = half & 0x3FFu;
      float value;
      if (exponent == 0) {
        value = float(mantissa) / 1024.f / 16384.f;
      } else {
        uint32_t bits = ((exponent - 15 + 127) << 23) | (mantissa << 13);
        std::memcpy(&value, &bits, sizeof(value));
      }
      return sign ? -value : value;
    }

    inline void putFloat(std::vector<ShaderLayersEntry>& entries, uint32_t word, float value) {
      uint32_t bits;
      std::memcpy(&bits, &value, sizeof(bits));
      entries[word / SHADER_LAYERS_WORDS_PER_ENTRY][word % SHADER_LAYERS_WORDS_PER_ENTRY] = uint16_t(bits & 0xFFFFu);
      entries[(word + 1) / SHADER_LAYERS_WORDS_PER_ENTRY][(word + 1) % SHADER_LAYERS_WORDS_PER_ENTRY] = uint16_t(bits >> 16);
    }

    inline float getFloat(const std::vector<ShaderLayersEntry>& entries, uint32_t word) {
      const uint32_t bits = uint32_t(entries[word / SHADER_LAYERS_WORDS_PER_ENTRY][word % SHADER_LAYERS_WORDS_PER_ENTRY]) |
        (uint32_t(entries[(word + 1) / SHADER_LAYERS_WORDS_PER_ENTRY][(word + 1) % SHADER_LAYERS_WORDS_PER_ENTRY]) << 16);
      float value;
      std::memcpy(&value, &bits, sizeof(value));
      return value;
    }

    inline uint16_t& word(std::vector<ShaderLayersEntry>& entries, uint32_t index) {
      return entries[index / SHADER_LAYERS_WORDS_PER_ENTRY][index % SHADER_LAYERS_WORDS_PER_ENTRY];
    }

    inline uint16_t word(const std::vector<ShaderLayersEntry>& entries, uint32_t index) {
      return entries[index / SHADER_LAYERS_WORDS_PER_ENTRY][index % SHADER_LAYERS_WORDS_PER_ENTRY];
    }
  }

  // Packs a record into its entries. Returns no entries for a record the layout cannot hold.
  inline std::vector<ShaderLayersEntry> packShaderLayers(const ShaderLayersRecord& r) {
    using namespace shader_layers;
    if (r.layerCount == 0 || r.layerCount > 4 || r.mapCount == 0 || r.mapCount > 4) {
      return {};
    }
    const uint32_t entryCount = SHADER_LAYERS_ENTRY_COUNT(r.mapCount);
    std::vector<ShaderLayersEntry> entries(entryCount + (r.replaced.any ? 1 : 0), ShaderLayersEntry {});
    uint16_t flags = uint16_t(r.layerCount) | uint16_t((r.mapCount - 1) << SHADER_LAYERS_MAP_COUNT_SHIFT);
    flags |= r.sum ? SHADER_LAYERS_FLAG_SUM : 0;
    flags |= r.hasMask ? SHADER_LAYERS_FLAG_MASK : 0;
    flags |= r.hasDetail ? SHADER_LAYERS_FLAG_DETAIL : 0;
    flags |= r.endToLinear ? SHADER_LAYERS_FLAG_END_TO_LINEAR : 0;
    flags |= r.gainMap >= 0 ? SHADER_LAYERS_FLAG_GAIN : 0;
    flags |= uint16_t((r.mode & 7u) << SHADER_LAYERS_MODE_SHIFT);
    flags |= r.followed ? SHADER_LAYERS_FLAG_FOLLOWED : 0;
    flags |= r.replaced.any ? SHADER_LAYERS_FLAG_REPLACED : 0;
    word(entries, 0) = flags;
    uint16_t mapsOfSlots = 0;
    for (uint32_t slot = 0; slot < SHADER_LAYERS_SLOTS; ++slot) {
      mapsOfSlots |= uint16_t((r.textureMap[slot] & 3u) << (2 * slot));
    }
    mapsOfSlots |= uint16_t((uint32_t(r.gainMap >= 0 ? r.gainMap : 0) & 3u) << 12);
    word(entries, 1) = mapsOfSlots;
    uint16_t channels = 0;
    for (uint32_t lane = 0; lane < 3; ++lane) {
      channels |= uint16_t((r.detailChannels[lane] & 3u) << (2 * lane));
    }
    for (uint32_t i = 0; i < 4; ++i) {
      channels |= uint16_t((r.mapBasis[i] & 3u) << (6 + 2 * i));
    }
    word(entries, 2) = channels;
    for (uint32_t slot = 0; slot < SHADER_LAYERS_SLOTS; ++slot) {
      word(entries, SHADER_LAYERS_WORD_TEXTURES + slot) = uint16_t(r.textures[slot]);
      word(entries, SHADER_LAYERS_WORD_SAMPLERS + slot) = uint16_t(r.samplers[slot]);
    }
    for (uint32_t i = 0; i < 4; ++i) {
      word(entries, SHADER_LAYERS_WORD_DETAIL + i) = toHalf(r.detail[i]);
    }
    for (uint32_t layer = 0; layer < r.layerCount; ++layer) {
      for (uint32_t i = 0; i < 6; ++i) {
        word(entries, SHADER_LAYERS_SHARE_WORD(layer) + i) = toHalf(r.shares[layer][i]);
      }
    }
    for (uint32_t map = 0; map < r.mapCount; ++map) {
      for (uint32_t row = 0; row < 2; ++row) {
        for (uint32_t column = 0; column < 4; ++column) {
          putFloat(entries, SHADER_LAYERS_MAP_WORD(map) + 2 * (4 * row + column), r.maps[map][row][column]);
        }
      }
    }
    if (r.replaced.any) {
      ShaderLayersEntry& entry = entries[entryCount];
      for (uint32_t paint = 0; paint < 4; ++paint) {
        entry[SHADER_LAYERS_REPLACED_WORD_NORMAL + paint] = uint16_t(r.replaced.normals[paint]);
        entry[SHADER_LAYERS_REPLACED_WORD_ROUGHNESS + paint] = uint16_t(r.replaced.roughness[paint]);
        entry[SHADER_LAYERS_REPLACED_WORD_FEEDBACK + paint] = uint16_t(r.replaced.feedbackStamps[paint]);
        entry[SHADER_LAYERS_REPLACED_WORD_ROUGHNESS_CONSTANT + paint] = toHalf(r.replaced.roughnessConstants[paint]);
        entry[SHADER_LAYERS_REPLACED_WORD_FLAGS] |= uint16_t((r.replaced.encode[paint] ? 1u : 0u) << paint);
        entry[SHADER_LAYERS_REPLACED_WORD_FLAGS] |= uint16_t((r.replaced.normalXY[paint] ? 1u : 0u) << (SHADER_LAYERS_REPLACED_NORMAL_XY_SHIFT + paint));
      }
    }
    return entries;
  }

  // Reads the entries of one group back into a record, as the shader reads them.
  inline ShaderLayersRecord unpackShaderLayers(const std::vector<ShaderLayersEntry>& entries) {
    using namespace shader_layers;
    ShaderLayersRecord r;
    const uint16_t flags = word(entries, 0);
    r.layerCount = flags & 7u;
    r.sum = (flags & SHADER_LAYERS_FLAG_SUM) != 0;
    r.hasMask = (flags & SHADER_LAYERS_FLAG_MASK) != 0;
    r.hasDetail = (flags & SHADER_LAYERS_FLAG_DETAIL) != 0;
    r.endToLinear = (flags & SHADER_LAYERS_FLAG_END_TO_LINEAR) != 0;
    r.mode = (flags >> SHADER_LAYERS_MODE_SHIFT) & 7u;
    r.followed = (flags & SHADER_LAYERS_FLAG_FOLLOWED) != 0;
    r.mapCount = ((flags >> SHADER_LAYERS_MAP_COUNT_SHIFT) & 3u) + 1;
    const uint16_t mapsOfSlots = word(entries, 1);
    for (uint32_t slot = 0; slot < SHADER_LAYERS_SLOTS; ++slot) {
      r.textureMap[slot] = (mapsOfSlots >> (2 * slot)) & 3u;
      r.textures[slot] = word(entries, SHADER_LAYERS_WORD_TEXTURES + slot);
      r.samplers[slot] = word(entries, SHADER_LAYERS_WORD_SAMPLERS + slot);
    }
    r.gainMap = (flags & SHADER_LAYERS_FLAG_GAIN) != 0 ? int((mapsOfSlots >> 12) & 3u) : -1;
    const uint16_t channels = word(entries, 2);
    for (uint32_t lane = 0; lane < 3; ++lane) {
      r.detailChannels[lane] = (channels >> (2 * lane)) & 3u;
    }
    for (uint32_t i = 0; i < 4; ++i) {
      r.mapBasis[i] = (channels >> (6 + 2 * i)) & 3u;
      r.detail[i] = fromHalf(word(entries, SHADER_LAYERS_WORD_DETAIL + i));
    }
    for (uint32_t layer = 0; layer < r.layerCount; ++layer) {
      for (uint32_t i = 0; i < 6; ++i) {
        r.shares[layer][i] = fromHalf(word(entries, SHADER_LAYERS_SHARE_WORD(layer) + i));
      }
    }
    for (uint32_t map = 0; map < r.mapCount; ++map) {
      for (uint32_t row = 0; row < 2; ++row) {
        for (uint32_t column = 0; column < 4; ++column) {
          r.maps[map][row][column] = getFloat(entries, SHADER_LAYERS_MAP_WORD(map) + 2 * (4 * row + column));
        }
      }
    }
    r.replaced.any = (flags & SHADER_LAYERS_FLAG_REPLACED) != 0;
    if (r.replaced.any) {
      const ShaderLayersEntry& entry = entries[SHADER_LAYERS_ENTRY_COUNT(r.mapCount)];
      for (uint32_t paint = 0; paint < 4; ++paint) {
        r.replaced.normals[paint] = entry[SHADER_LAYERS_REPLACED_WORD_NORMAL + paint];
        r.replaced.roughness[paint] = entry[SHADER_LAYERS_REPLACED_WORD_ROUGHNESS + paint];
        r.replaced.feedbackStamps[paint] = entry[SHADER_LAYERS_REPLACED_WORD_FEEDBACK + paint];
        r.replaced.roughnessConstants[paint] = fromHalf(entry[SHADER_LAYERS_REPLACED_WORD_ROUGHNESS_CONSTANT + paint]);
        r.replaced.encode[paint] = ((entry[SHADER_LAYERS_REPLACED_WORD_FLAGS] >> paint) & 1u) != 0;
        r.replaced.normalXY[paint] = ((entry[SHADER_LAYERS_REPLACED_WORD_FLAGS] >> (SHADER_LAYERS_REPLACED_NORMAL_XY_SHIFT + paint)) & 1u) != 0;
      }
    }
    return r;
  }

  // Packs a mix by vertex weights into its entries. Returns no entries for a record the layout cannot hold.
  inline std::vector<ShaderLayersEntry> packShaderLayers(const ShaderLayersWeightedRecord& r) {
    using namespace shader_layers;
    if (r.paintCount == 0 || r.paintCount > SHADER_LAYERS_WEIGHTED_MAX_PAINTS) {
      return {};
    }
    std::vector<ShaderLayersEntry> entries(SHADER_LAYERS_ENTRY_COUNT(1), ShaderLayersEntry {});
    word(entries, 0) = uint16_t(r.paintCount | SHADER_LAYERS_FLAG_WEIGHTED | (r.endToLinear ? SHADER_LAYERS_FLAG_END_TO_LINEAR : 0) |
                                (r.followed ? SHADER_LAYERS_FLAG_FOLLOWED : 0));
    uint32_t lanes = 0;
    uint32_t flags = r.tint ? SHADER_LAYERS_WEIGHTED_FLAG_TINT : 0;
    for (uint32_t i = 0; i < SHADER_LAYERS_WEIGHTED_MAX_PAINTS; ++i) {
      const ShaderLayersWeightedRecord::Paint& paint = r.paints[i];
      lanes |= (paint.weight & 7u) << (3 * i + (i > 4 ? 1 : 0));
      flags |= (paint.encode ? 1u : 0u) << i;
      flags |= (paint.normalXY ? 1u : 0u) << (SHADER_LAYERS_WEIGHTED_NORMAL_XY_SHIFT + i);
      word(entries, SHADER_LAYERS_WEIGHTED_WORD_COLOUR + i) = uint16_t(paint.colour);
      word(entries, SHADER_LAYERS_WEIGHTED_WORD_NORMAL + i) = uint16_t(paint.normal);
      word(entries, SHADER_LAYERS_WEIGHTED_WORD_ROUGHNESS + i) = uint16_t(paint.roughness);
      word(entries, SHADER_LAYERS_WEIGHTED_WORD_FEEDBACK + i) = uint16_t(paint.feedbackStamp);
      word(entries, SHADER_LAYERS_WEIGHTED_WORD_SAMPLER + i) = uint16_t(paint.sampler);
      word(entries, SHADER_LAYERS_WEIGHTED_WORD_ROUGHNESS_CONSTANT + i) = toHalf(paint.roughnessConstant);
    }
    word(entries, SHADER_LAYERS_WEIGHTED_WORD_LANES) = uint16_t(lanes & 0xFFFFu);
    word(entries, SHADER_LAYERS_WEIGHTED_WORD_LANES_AND_BASIS) = uint16_t((lanes >> 16) | ((r.mapBasis & 3u) << 6));
    word(entries, SHADER_LAYERS_WEIGHTED_WORD_FLAGS) = uint16_t(flags);
    for (uint32_t row = 0; row < 2; ++row) {
      for (uint32_t column = 0; column < 4; ++column) {
        putFloat(entries, SHADER_LAYERS_WORD_MAP0 + 2 * (4 * row + column), r.map[row][column]);
      }
    }
    return entries;
  }

  // Reads the entries of a mix by vertex weights back into a record, as the shader reads them.
  inline ShaderLayersWeightedRecord unpackWeightedShaderLayers(const std::vector<ShaderLayersEntry>& entries) {
    using namespace shader_layers;
    ShaderLayersWeightedRecord r;
    r.paintCount = word(entries, 0) & 7u;
    r.endToLinear = (word(entries, 0) & SHADER_LAYERS_FLAG_END_TO_LINEAR) != 0;
    r.followed = (word(entries, 0) & SHADER_LAYERS_FLAG_FOLLOWED) != 0;
    const uint32_t lanes = word(entries, SHADER_LAYERS_WEIGHTED_WORD_LANES) | (uint32_t(word(entries, SHADER_LAYERS_WEIGHTED_WORD_LANES_AND_BASIS)) << 16);
    const uint32_t flags = word(entries, SHADER_LAYERS_WEIGHTED_WORD_FLAGS);
    r.tint = (flags & SHADER_LAYERS_WEIGHTED_FLAG_TINT) != 0;
    r.mapBasis = (word(entries, SHADER_LAYERS_WEIGHTED_WORD_LANES_AND_BASIS) >> 6) & 3u;
    for (uint32_t i = 0; i < SHADER_LAYERS_WEIGHTED_MAX_PAINTS; ++i) {
      ShaderLayersWeightedRecord::Paint& paint = r.paints[i];
      paint.weight = (lanes >> (3 * i + (i > 4 ? 1 : 0))) & 7u;
      paint.encode = ((flags >> i) & 1u) != 0;
      paint.normalXY = ((flags >> (SHADER_LAYERS_WEIGHTED_NORMAL_XY_SHIFT + i)) & 1u) != 0;
      paint.colour = word(entries, SHADER_LAYERS_WEIGHTED_WORD_COLOUR + i);
      paint.normal = word(entries, SHADER_LAYERS_WEIGHTED_WORD_NORMAL + i);
      paint.roughness = word(entries, SHADER_LAYERS_WEIGHTED_WORD_ROUGHNESS + i);
      paint.feedbackStamp = word(entries, SHADER_LAYERS_WEIGHTED_WORD_FEEDBACK + i);
      paint.sampler = word(entries, SHADER_LAYERS_WEIGHTED_WORD_SAMPLER + i);
      paint.roughnessConstant = fromHalf(word(entries, SHADER_LAYERS_WEIGHTED_WORD_ROUGHNESS_CONSTANT + i));
    }
    for (uint32_t row = 0; row < 2; ++row) {
      for (uint32_t column = 0; column < 4; ++column) {
        r.map[row][column] = getFloat(entries, SHADER_LAYERS_WORD_MAP0 + 2 * (4 * row + column));
      }
    }
    return r;
  }
}
#endif
