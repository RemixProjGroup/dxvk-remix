/*
* Copyright (c) 2022-2026, NVIDIA CORPORATION. All rights reserved.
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

#include "rtx/pass/common_binding_indices.h"

#define DEMODULATE_THREAD_GROUP_WIDTH 16
#define DEMODULATE_THREAD_GROUP_HEIGHT 8

// Constants

#define DEMODULATE_BINDING_CONSTANTS                                    0

// Inputs

#define DEMODULATE_BINDING_SHARED_FLAGS_INPUT                           1

#define DEMODULATE_BINDING_PRIMARY_VIRTUAL_WORLD_SHADING_NORMAL_INPUT   2
#define DEMODULATE_BINDING_PRIMARY_LINEAR_VIEW_Z_INPUT                  3
#define DEMODULATE_BINDING_PRIMARY_ALBEDO_INPUT                         4

#define DEMODULATE_BINDING_SECONDARY_VIRTUAL_WORLD_SHADING_NORMAL_INPUT 5
#define DEMODULATE_BINDING_SECONDARY_LINEAR_VIEW_Z_INPUT                6
#define DEMODULATE_BINDING_SECONDARY_ALBEDO_INPUT                       7
#define DEMODULATE_BINDING_INDIRECT_RADIANCE_HIT_DISTANCE_INPUT         8
#define DEMODULATE_BINDING_ACTIVE_PIXEL_MASK_INPUT                      9
#define DEMODULATE_BINDING_PIXEL_SAMPLING_RATE_INPUT                    11

// The integration surface's material and coat weight, for the coat in the specular albedo guide. Bound for both
// kernels, declared only in the layers twin (demodulate_layers).
#define DEMODULATE_BINDING_SHARED_MATERIAL_DATA0_INPUT                  12
#define DEMODULATE_BINDING_SHARED_SURFACE_INDEX_INPUT                   13
#define DEMODULATE_BINDING_SURFACE_MATERIAL_DATA_INPUT                  14
#define DEMODULATE_BINDING_SURFACE_MATERIAL_EXT_DATA_INPUT              15
#define DEMODULATE_BINDING_PRIMARY_LAYERS_INPUT                         90
#define DEMODULATE_BINDING_SECONDARY_LAYERS_INPUT                       91
// The primary and secondary albedo again, written: the diffuse albedo guide of pixels with an OpenPBR fuzz replaces the
// albedo (calcDiffuseAlbedoGuide). Bound for both kernels, declared only in the layers twin.
#define DEMODULATE_BINDING_PRIMARY_ALBEDO_OUTPUT                        92
#define DEMODULATE_BINDING_SECONDARY_ALBEDO_OUTPUT                      93

// Input/Outputs

#define DEMODULATE_BINDING_PRIMARY_DIRECT_DIFFUSE_RADIANCE_INPUT_OUTPUT           32
#define DEMODULATE_BINDING_PRIMARY_DIRECT_SPECULAR_RADIANCE_INPUT_OUTPUT          33
#define DEMODULATE_BINDING_PRIMARY_INDIRECT_DIFFUSE_RADIANCE_INPUT_OUTPUT         34
#define DEMODULATE_BINDING_PRIMARY_INDIRECT_SPECULAR_RADIANCE_INPUT_OUTPUT        35

#define DEMODULATE_BINDING_SECONDARY_COMBINED_DIFFUSE_RADIANCE_INPUT_OUTPUT       36
#define DEMODULATE_BINDING_SECONDARY_COMBINED_SPECULAR_RADIANCE_INPUT_OUTPUT      37

// Outputs

#define DEMODULATE_BINDING_DEBUG_VIEW_OUTPUT                  60

// Aliased Inputs/Outputs 
#define DEMODULATE_BINDING_ALIASED_DATA_0   80
#define DEMODULATE_BINDING_PRIMARY_BASE_REFLECTIVITY_INPUT  (DEMODULATE_BINDING_ALIASED_DATA_0 + 0)
#define DEMODULATE_BINDING_PRIMARY_SPECULAR_ALBEDO_OUTPUT   (DEMODULATE_BINDING_ALIASED_DATA_0 + 1)
#define DEMODULATE_BINDING_ALIASED_DATA_1   82
#define DEMODULATE_BINDING_SECONDARY_BASE_REFLECTIVITY_INPUT  (DEMODULATE_BINDING_ALIASED_DATA_1 + 0)
#define DEMODULATE_BINDING_SECONDARY_SPECULAR_ALBEDO_OUTPUT   (DEMODULATE_BINDING_ALIASED_DATA_1 + 1)
