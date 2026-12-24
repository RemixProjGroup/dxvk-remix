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

#include "rtx/pass/wind_deform_binding_indices.h"

// rtx.wind.batchedDeform: the CPU half of wind_deform_batched.comp.slang, without Vulkan types, so the unit test
// (test_wind_deform) runs the same code as the runtime.
namespace dxvk {
  namespace wind_batch {

    static_assert(sizeof(WindDeformArgs) == 112, "WindDeformArgs matches the shaders' layout.");
    static_assert(sizeof(WindDeformJob) == 176 && offsetof(WindDeformJob, restAddress) == 112,
                  "WindDeformJob matches wind_deform_batched.comp.slang's scalar layout.");

    // The workgroups of a job with this many vertices.
    inline uint32_t groupsFor(uint32_t vertexCount) {
      return (vertexCount + WIND_DEFORM_BATCH_GROUP_SIZE - 1) / WIND_DEFORM_BATCH_GROUP_SIZE;
    }

    // Lays the jobs' workgroups out back to back (firstGroup). Returns the dispatch's workgroup count.
    inline uint32_t assignGroups(WindDeformJob* jobs, size_t count) {
      uint32_t next = 0;
      for (size_t i = 0; i < count; ++i) {
        jobs[i].firstGroup = next;
        next += groupsFor(jobs[i].args.numVertices);
      }
      return next;
    }

    // The job a workgroup belongs to: the last one whose firstGroup is not after it (as the shader searches).
    inline uint32_t findJob(const WindDeformJob* jobs, uint32_t count, uint32_t group) {
      uint32_t lo = 0;
      uint32_t hi = count - 1;
      while (lo < hi) {
        const uint32_t mid = (lo + hi + 1) / 2;
        if (jobs[mid].firstGroup <= group) {
          lo = mid;
        } else {
          hi = mid - 1;
        }
      }
      return lo;
    }

    // Where one instance's vertex data lies, as buffer device addresses of vertex 0 (offsets already added).
    struct JobBuffers {
      uint64_t rest = 0;
      uint32_t restStride = 0;
      uint64_t position = 0;
      uint32_t positionStride = 0;
      uint64_t previous = 0;     // 0: none
      uint64_t normal = 0;
      uint32_t normalStride = 0;
      uint64_t color = 0;
      uint32_t colorStride = 0;
    };

    // A job from the per-instance push constants wind_deform.comp.slang takes (args: dispatchWindDeform's), so both
    // paths deform with the same values.
    inline WindDeformJob makeJob(const WindDeformArgs& args, const JobBuffers& b, uint32_t previousMode) {
      WindDeformJob job {};
      job.args = args;
      job.args.positionOffset = 0;
      job.args.normalOffset = 0;
      job.args.colorOffset = 0;
      job.args.positionStride = b.positionStride;
      job.args.normalStride = b.normalStride;
      job.args.colorStride = b.colorStride;
      job.restAddress = b.rest;
      job.restStride = b.restStride;
      job.positionAddress = b.position;
      job.previousAddress = b.previous;
      job.normalAddress = b.normal;
      job.colorAddress = b.color;
      job.previousMode = b.previous != 0 ? previousMode : WIND_DEFORM_PREVIOUS_KEEP;
      return job;
    }
  }
}
