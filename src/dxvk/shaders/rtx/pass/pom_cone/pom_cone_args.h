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

#include "rtx/utility/shader_types.h"

// The cone map passes of PomConeMapManager (rtx_fork_pom_cone_map.cpp).

// Texture2D: the source height texture (all of its mips), a pyramid level, or the whole pyramid.
#define POM_CONE_BINDING_SOURCE 0
// RWTexture2D: the level being written.
#define POM_CONE_BINDING_OUTPUT 1
// Texture2D: generated cones (R), read by POM_CONE_COPY_HEIGHT_CONE, coarse cones per cell, read by
// POM_CONE_COPY_HEIGHT_COARSE, or the cells of pom_cone_coarse (POM_CONE_COARSE_CONES).
#define POM_CONE_BINDING_CONE 2

// pom_cone_copy modes.
// output = (source.r at sourceMip, 0)
#define POM_CONE_COPY_HEIGHT 0
// output = (source.r at sourceMip, cone.r)
#define POM_CONE_COPY_HEIGHT_CONE 1
// output.r = the largest of the 2x2 texels under it in mip 0 of source (a one-mip view of sourceExtent).
#define POM_CONE_REDUCE_MAX 2
// output = (source.r at sourceMip, cone.r of the cell holding the texel, cells of 2^coarseShift texels)
#define POM_CONE_COPY_HEIGHT_COARSE 3
// Soften steep edges (rtx.displacement.coneMap.softenSteepEdges, PomConeMapManager::recordSoften), made once per height
// map before every other pass reads it. The height is raised to the cone envelope of the higher texels around it,
// h_env(p) = max_q (h(q) - softenStep * |p - q|_1), so no edge is steeper than softenStep per texel, but only by what
// exceeds softenMinHeight: h' = max(h, h_env - softenMinHeight), so bumps lower than that keep their shape. The L1 envelope
// is separable: X reads mip 0 of the source (Source) and writes the row pass; Y reads that (Source) and the source
// (Cone) and writes mip 0 of the softened height. Both wrap and look softenRadius texels either way.
#define POM_CONE_SOFTEN_X 5
#define POM_CONE_SOFTEN_Y 6
// output.r = the mean of the 2x2 texels under it in mip 0 of source (a one-mip view of sourceExtent): the softened mips.
#define POM_CONE_SOFTEN_DOWN 7
// Smooth wall faces (rtx.displacement.coneMap.smoothWallFaces): output.r = source.r, averaged along the wall (across the
// gradient) over softenRadius texels either way where the slope passes softenStep (height per texel). Mip 0 of source,
// wrapping; after the soften passes when both run.
#define POM_CONE_SMOOTH_WALLS 8

struct PomConeCopyArgs {
  // The whole level written. The dispatch covers the texels from origin on, and a merge of single tiles writes only those.
  uvec2 extent;
  uvec2 sourceExtent;
  uint sourceMip;
  uint mode;
  uvec2 origin;
  uint coarseShift;
  // POM_CONE_SOFTEN_*: the reach in texels, the largest height change per texel, and the height kept as detail.
  uint softenRadius;
  float softenStep;
  float softenMinHeight;
  // POM_CONE_SOFTEN_*: the ramp's shape, the drop at o texels from an edge being (o x softenStep)^softenCurve (1 =
  // straight, below 1 = a steep shoulder easing into a long foot, above 1 = a rounded top dropping steeply at the foot).
  float softenCurve;
  // POM_CONE_SOFTEN_Y: 0 = fill the foot of an edge (raise the low side), 1 = cut into its top (lower the high side).
  float softenCut;
  uint softenPad1;
  uint softenPad2;
};

// pom_cone_generate: the cone ratios of one tile of mip 0.
#define POM_CONE_TILE_SIZE 64
#define POM_CONE_GENERATE_GROUP_SIZE 8
// Pyramid reads per texel after which the hierarchical search stops refining cells and bounds them as they are, which
// only narrows the cone.
#define POM_CONE_MAX_VISITS 2048

struct PomConeGenerateArgs {
  uvec2 extent;
  uvec2 tileOrigin;
  // Candidates within nearRadius texels get the relaxed constraint, walking their ray up to rayStepsPerCandidate texels.
  // 0 steps gives conservative cones (PomConeMapManager::ConeVariant::Conservative), and with a pyramid the near field is
  // then left to the hierarchical search.
  uint nearRadius;
  uint rayStepsPerCandidate;
  // Max-height pyramid levels above mip 0. It is log2(width) on square power-of-two maps, where the pyramid reaches 1x1
  // and a hierarchical search finds every texel outside the near field. It is 0 otherwise, and the window bounds them.
  uint farLevels;
  // 255 or 65535: the cone texture's quantisation, rounded down so the stored cone never exceeds the computed one.
  float coneQuantization;
};

// pom_cone_coarse: conservative cones per cell of 2^coarseShift texels, for every texel of a map until its tiles are
// generated (square power-of-two maps only).
// One group per cell writes Output = (largest depth difference between 8-neighbours with the first one in the cell,
// largest depth in the cell). It reads mip 0 of the max-height pyramid.
#define POM_CONE_COARSE_CELLS 0
// One thread per cell writes Output.r = the cell's conservative cone, quantised like the generator's. It reads the cells
// (POM_CONE_BINDING_CONE) and the max-height pyramid from level coarseShift to topLevel.
#define POM_CONE_COARSE_CONES 1
#define POM_CONE_COARSE_GROUP_SIZE 8
// Cells are at least 8x8 texels. Maps of more than 2048 texels get larger cells, so a map never has more than 256x256.
#define POM_CONE_COARSE_MIN_SHIFT 3
#define POM_CONE_COARSE_MAX_CELLS_LOG2 8
// The far field tests the rings of cells 2..POM_CONE_COARSE_RING around the cell at every pyramid level.
#define POM_CONE_COARSE_RING 3

struct PomConeCoarseArgs {
  uvec2 extent;
  uint coarseShift;
  // The coarsest pyramid level read: the first with POM_CONE_COARSE_RING cells reaching a texture width.
  uint topLevel;
  uint mode;
  // As PomConeGenerateArgs::coneQuantization.
  float coneQuantization;
  uint pad0;
  uint pad1;
};
