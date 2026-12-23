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

// The bindings and constants of the ray view pass (documentation/PerformanceTools.md, "The ray views").

#define RAY_VIEW_BINDING_OUTPUT         40
#define RAY_VIEW_BINDING_STATISTICS     41
#define RAY_VIEW_BINDING_SURFACE_TREES  42

// Every view writes its own statistics. The ray cost view fills a histogram with RAY_VIEW_COST_BUCKETS_PER_OCTAVE buckets
// per power of two of the measured cycles.
#define RAY_VIEW_STATISTICS_SLOTS       256
#define RAY_VIEW_COST_BUCKETS_PER_OCTAVE 8

// The statistics of the cutout view.
#define RAY_VIEW_CUTOUTS_RAYS                   0 // pixels
#define RAY_VIEW_CUTOUTS_STOPS_WITH_MICROMAP    1
#define RAY_VIEW_CUTOUTS_STOPS_WITHOUT_MICROMAP 2
#define RAY_VIEW_CUTOUTS_RAYS_WITHOUT_MICROMAP  3 // pixels whose rays stopped at a cutout without a micromap

// The kinds of tree that can hold a surface (dxvk::RayTreeKind). The statistics of the tree view count the pixels of each
// kind, and the pixels without a surface in the slot after them.
#define RAY_VIEW_TREE_KINDS             4

// The brightness of a pixel whose rays stopped once, relative to one at the end of the scale.
#define RAY_VIEW_FEWEST_STOPS_BRIGHTNESS 0.4f

// The most stops of one pixel that count, which keeps the sums of a picture within 32 bits.
#define RAY_VIEW_MAX_COUNTED_STOPS      255

// RAY_VIEW_BINDING_SURFACE_TREES holds these bits for every surface slot (AccelManager::describeSurfaceTrees).
#define RAY_VIEW_SURFACE_HAS_MICROMAP   (1 << 0)
#define RAY_VIEW_SURFACE_KIND_SHIFT     1
#define RAY_VIEW_SURFACE_KIND_MASK      0x7
#define RAY_VIEW_SURFACE_SHADE_SHIFT    16       // a random number for each tree, to tell trees of one kind apart

#define RAY_VIEW_FLAG_BOUNCE            (1 << 0) // traces one bounce after the camera ray
#define RAY_VIEW_FLAG_LINEAR_OUTPUT     (1 << 1) // the output image is linear instead of gamma encoded

// The number of colors on the heat scale, from cheap to expensive.
#define RAY_VIEW_HEAT_COLORS            6

struct RayViewArgs
{
  uvec2 outputSize;
  uint flags;
  float inverseScaleEnd; // 1 over the cycles or stops at the bright end of the scale

  // Gamma encoded R8G8B8 colors, from the tables that the legend in the menu reads (rtx_ray_view_data.h).
  uvec4 colors[2];
};
