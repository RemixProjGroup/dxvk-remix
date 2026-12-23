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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace dxvk {

  // The frame times of the last few seconds, for the performance overlay's numbers and graph.
  class PerfOverlayFrameHistory {
  public:
    // The stretch of time that the graph shows and that the slowest frame is taken from.
    static constexpr float kSpanMs = 10000.0f;

    void add(float ms) {
      m_frames.push_back(ms);
      m_totalMs += ms;
      // The oldest frame leaves once the newer ones fill the span on their own.
      while (m_frames.size() > 1 && m_totalMs - m_frames.front() >= kSpanMs) {
        m_totalMs -= m_frames.front();
        m_frames.pop_front();
      }
    }

    void clear() {
      m_frames.clear();
      m_totalMs = 0.0;
    }

    bool empty() const {
      return m_frames.empty();
    }

    float slowestMs() const {
      return m_frames.empty() ? 0.0f : *std::max_element(m_frames.begin(), m_frames.end());
    }

    // Splits the span into columns of equal time, the newest at the end.
    // Each column holds the longest frame that touches it, so a single slow frame stays visible at any width.
    // Columns older than the first frame hold 0.
    std::vector<float> columns(size_t count) const {
      std::vector<float> result(count, 0.0f);
      if (count == 0) {
        return result;
      }
      const double columnMs = double(kSpanMs) / double(count);
      double age = 0.0;
      for (auto it = m_frames.rbegin(); it != m_frames.rend() && age < kSpanMs; ++it) {
        const size_t newest = std::min(size_t(age / columnMs), count - 1);
        age += *it;
        const size_t oldest = std::min(size_t(age / columnMs), count - 1);
        for (size_t column = newest; column <= oldest; ++column) {
          float& value = result[count - 1 - column];
          value = std::max(value, *it);
        }
      }
      return result;
    }

  private:
    std::deque<float> m_frames;
    double m_totalMs = 0.0;
  };

  // The GPU time of a frame's passes, averaged over the newest measured frames and grouped under plain names.
  class PerfOverlayPassTimes {
  public:
    struct Pass {
      std::string name;
      float ms;
    };

    static constexpr size_t kSamples = 4;

    // Takes one measured frame: the stage labels of RtxContext::recordGpuStageTiming and their times.
    void add(const char* const* labels, const double* ms, uint32_t count) {
      std::vector<Pass> sample;
      for (uint32_t i = 0; i < count; ++i) {
        if (isWaiting(labels[i])) {
          continue;
        }
        addTo(sample, plainName(labels[i]), float(ms[i]));
      }
      m_samples.push_back(std::move(sample));
      if (m_samples.size() > kSamples) {
        m_samples.pop_front();
      }
    }

    void clear() {
      m_samples.clear();
    }

    // Returns the most expensive passes, largest first, and the sum of the others in restMs.
    std::vector<Pass> mostExpensive(size_t count, float& restMs) const {
      std::vector<Pass> passes;
      for (const std::vector<Pass>& sample : m_samples) {
        for (const Pass& pass : sample) {
          addTo(passes, pass.name, pass.ms / float(m_samples.size()));
        }
      }
      std::stable_sort(passes.begin(), passes.end(), [](const Pass& a, const Pass& b) { return a.ms > b.ms; });
      restMs = 0.0f;
      for (size_t i = count; i < passes.size(); ++i) {
        restMs += passes[i].ms;
      }
      passes.resize(std::min(count, passes.size()));
      return passes;
    }

    // Returns the name the overlay shows for a stage label.
    // A label without a name of its own is split into words: "TerrainBake" becomes "Terrain bake".
    static std::string plainName(const char* label) {
      struct Name {
        const char* prefix;
        const char* name;
      };
      // The first prefix that fits wins.
      static constexpr Name kNames[] = {
        { "GBuffer", "Visible surfaces" },
        { "RasterFirstHit", "Visible surfaces" },
        { "RTXDI", "Direct light" },
        { "LightBVH", "Direct light" },
        { "DirectIntegration", "Direct light" },
        { "Indirect", "Bounced light" },
        { "ReSTIRGI", "Bounced light" },
        { "NRC", "Bounced light" },
        { "NEECache", "Bounced light" },
        { "Volumetrics", "Fog and light shafts" },
        { "Atmosphere", "Sky and clouds" },
        { "CloudScreen", "Sky and clouds" },
        { "Numos", "Sky and clouds" },
        { "BlasBuild", "Ray scene updates" },
        { "TlasBuild", "Ray scene updates" },
        { "OmmBakeAndBuild", "Cutout micromaps" },
        { "Scene", "Scene preparation" },
        { "FrameResource", "Scene preparation" },
        { "RaytraceArgs", "Scene preparation" },
        { "SparsePreparation", "Scene preparation" },
        { "PomConeMaps", "Scene preparation" },
        { "Demodulation", "Noise removal" },
        { "Denoising", "Noise removal" },
        { "Upscaling", "Upscaling" },
        { "DlssNR", "Neural generation" },
        { "DustParticles", "Particles" },
        { "RasterParticles", "Particles" },
        { "Composition", "Image effects" },
        { "PostFx", "Image effects" },
        { "PostProcessing", "Image effects" },
        { "AutoExposure", "Image effects" },
        { "ToneMapping", "Image effects" },
        { "ScreenOverlay", "Output" },
        { "FeedbackAndPicking", "Output" },
        { "Output", "Output" },
      };
      for (const Name& entry : kNames) {
        if (std::strncmp(label, entry.prefix, std::strlen(entry.prefix)) == 0) {
          return entry.name;
        }
      }
      std::string words;
      for (const char* c = label; *c != '\0'; ++c) {
        const bool upper = *c >= 'A' && *c <= 'Z';
        const bool startsWord = upper && c != label && !(c[-1] >= 'A' && c[-1] <= 'Z');
        if (startsWord) {
          words += ' ';
          words += char(*c - 'A' + 'a');
        } else {
          words += *c;
        }
      }
      return words;
    }

  private:
    // The GPU idles in this stage, so it is no pass (rtx.present.presentWaitPreGateFlush).
    static bool isWaiting(const char* label) {
      return std::strcmp(label, "PresentGateGap") == 0;
    }

    static void addTo(std::vector<Pass>& passes, const std::string& name, float ms) {
      const auto pass = std::find_if(passes.begin(), passes.end(), [&name](const Pass& other) { return other.name == name; });
      if (pass != passes.end()) {
        pass->ms += ms;
      } else {
        passes.push_back({ name, ms });
      }
    }

    std::deque<std::vector<Pass>> m_samples;
  };

}
