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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dxvk {
  // The normal map of a water surface, turned into the encoding a translucent material reads (two channels of an
  // octahedral hemisphere, 0 to 1). See documentation/WorldSpaceShaderCapture.md, "Water".
  namespace water_normals {

    // Whether a level of this D3D9 format can be read: the signed formats Q8W8V8U8, V8U8 and X8L8V8U8, whose texels
    // hold -1 to 1 as the shader reads them, and A8R8G8B8, X8R8G8B8, A8B8G8R8 and X8B8G8R8, which hold -1 to 1 as 0 to
    // 1 and are read times 2 minus 1.
    bool readable(uint32_t d3dFormat);

    // Whether a render target of this format can be read on the GPU (RtxImageUtils::encodeWaterRipples): A8R8G8B8,
    // X8R8G8B8, A8B8G8R8 and X8B8G8R8.
    bool readableTarget(uint32_t d3dFormat);

    // The bytes of one texel of a readable format, 0 for any other.
    uint32_t texelBytes(uint32_t d3dFormat);

    // Reads one level into unit tangent-space normals, three floats per texel, row by row. X is the first channel
    // (U, or red), Y the second (V, or green) and Z the third (W, or blue); a format with two channels rebuilds Z.
    // rowPitch is the distance between rows of texels. Returns false for a format readable() refuses and for data that
    // is too short.
    bool decodeLevel(const uint8_t* pData, size_t size, uint32_t width, uint32_t height, uint32_t rowPitch,
                     uint32_t d3dFormat, std::vector<float>& normals);

    // The next smaller level of a level of normals: each texel the mean of the 2x2 (or fewer, at an edge of one texel)
    // texels it covers, made unit length again.
    void halveLevel(const std::vector<float>& normals, uint32_t width, uint32_t height, std::vector<float>& smaller);

    // Writes the normals as RGBA8 texels, red and green the octahedral hemisphere encoding of the normal whose X and Y
    // are multiplied by strength, blue 0 and alpha 1. A normal pointing below the surface is taken as lying in it.
    void encodeOctahedral(const std::vector<float>& normals, float strength, std::vector<uint8_t>& texels);

    // The normal that a texel of encodeOctahedral holds, as the path tracer reads it (for tests).
    void decodeOctahedral(uint8_t red, uint8_t green, float normal[3]);
  }
}
