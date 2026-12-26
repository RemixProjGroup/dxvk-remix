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

// Which terrain cascade levels bake in a frame under a budget of levels (rtx.terrainBaker.maxLevelBakesPerFrame) or of
// ground scratch tiles (rtx.terrainBaker.maxGroundTilesPerFrame). How it works: documentation/TerrainSystem.md, "Bake budget".

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <vector>

namespace dxvk {
  namespace level_budget {

    struct Request {
      // The level wants to bake in this frame.
      bool wants = false;
      // The level cannot wait: it holds no usable bake, or the bake it holds cannot be shown at its old place.
      bool urgent = false;
      // The frames the level has waited since it first wanted to bake.
      uint32_t waited = 0;
    };

    // Returns, per level, whether it bakes. Level 0 and urgent levels always bake. Of the others, those that waited longest
    // bake first, then the lower levels, until the frame's bakes reach the budget. A budget of 0 bakes every level that
    // wants to.
    inline std::vector<bool> schedule(const std::vector<Request>& levels, uint32_t budget) {
      std::vector<bool> bakes(levels.size(), false);
      uint32_t count = 0;
      for (size_t i = 0; i < levels.size(); ++i) {
        if (levels[i].wants && (budget == 0 || i == 0 || levels[i].urgent)) {
          bakes[i] = true;
          ++count;
        }
      }
      while (budget != 0 && count < budget) {
        size_t best = levels.size();
        for (size_t i = 0; i < levels.size(); ++i) {
          if (levels[i].wants && !bakes[i] && (best == levels.size() || levels[i].waited > levels[best].waited)) {
            best = i;
          }
        }
        if (best == levels.size()) {
          break;
        }
        bakes[best] = true;
        ++count;
      }
      return bakes;
    }

    struct TileRequest {
      bool wants = false;
      bool urgent = false;
      uint32_t waited = 0;
      // The level bakes all its blocks in one frame or none.
      bool whole = false;
      // The blocks it wants to bake, in the order they bake, as the scratch tiles each is expected to take.
      std::vector<uint32_t> costs;
      // The first this many blocks bake in this frame whatever the budget, as all of them do for a level that bakes whole.
      uint32_t required = 0;
    };

    // Returns, per level, how many blocks from the front of its list bake. Urgent levels bake all of theirs, and every
    // level its required ones. The others, those that waited longest first, then the lower levels, take blocks while the
    // frame's tiles stay within the budget.
    // A level that bakes whole takes all its blocks or none. When nothing else bakes in the frame, the first level in that
    // order bakes at least one block, or all of them if it bakes whole, so every bake finishes.
    inline std::vector<uint32_t> scheduleTiles(const std::vector<TileRequest>& levels, uint32_t budget) {
      std::vector<uint32_t> taken(levels.size(), 0);
      uint64_t spent = 0;
      bool any = false;
      std::vector<size_t> order;
      for (size_t i = 0; i < levels.size(); ++i) {
        if (!levels[i].wants || levels[i].costs.empty()) {
          continue;
        }
        if (levels[i].urgent) {
          taken[i] = uint32_t(levels[i].costs.size());
          spent += std::accumulate(levels[i].costs.begin(), levels[i].costs.end(), uint64_t(0));
          any = true;
        } else {
          order.push_back(i);
        }
      }
      std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return levels[a].waited > levels[b].waited; });
      for (const size_t i : order) {
        const TileRequest& level = levels[i];
        if (level.whole) {
          const uint64_t total = std::accumulate(level.costs.begin(), level.costs.end(), uint64_t(0));
          if (!any || level.required != 0 || spent + total <= budget) {
            taken[i] = uint32_t(level.costs.size());
            spent += total;
            any = true;
          }
          continue;
        }
        uint32_t count = 0;
        while (count < level.costs.size() && (!any || count < level.required || spent + level.costs[count] <= budget)) {
          spent += level.costs[count++];
          any = true;
        }
        taken[i] = count;
      }
      return taken;
    }

    // Texels a draw painted. Rect has the fields x0, y0, x1 and y1, ends exclusive.
    template<typename Rect>
    struct Painted {
      Rect rect;
      uint64_t draw = 0;
    };

    // Whether the union of the rectangles draw painted holds all of part. Paint of other draws does not count: their
    // bounds hold texels they never drew.
    // Returns false when the uncovered rest of part splits into more pieces than this check follows.
    template<typename Rect>
    inline bool paintedBy(const std::vector<Painted<Rect>>& painted, uint64_t draw, const Rect& part) {
      if (part.x1 <= part.x0 || part.y1 <= part.y0) {
        return true;
      }
      constexpr size_t kMaxPieces = 64;
      std::vector<Rect> rest { part };
      std::vector<Rect> next;
      for (const Painted<Rect>& entry : painted) {
        if (entry.draw != draw) {
          continue;
        }
        const Rect& p = entry.rect;
        next.clear();
        for (const Rect& r : rest) {
          if (p.x1 <= r.x0 || p.x0 >= r.x1 || p.y1 <= r.y0 || p.y0 >= r.y1) {
            next.push_back(r);
            continue;
          }

          // The parts of r outside p: the rows above and below it, then the columns left and right of it between them.
          const int32_t y0 = std::max(r.y0, p.y0);
          const int32_t y1 = std::min(r.y1, p.y1);
          if (r.y0 < y0) {
            next.push_back(Rect { r.x0, r.y0, r.x1, y0 });
          }
          if (y1 < r.y1) {
            next.push_back(Rect { r.x0, y1, r.x1, r.y1 });
          }
          if (r.x0 < p.x0) {
            next.push_back(Rect { r.x0, y0, p.x0, y1 });
          }
          if (p.x1 < r.x1) {
            next.push_back(Rect { p.x1, y0, r.x1, y1 });
          }
        }
        if (next.empty()) {
          return true;
        }
        if (next.size() > kMaxPieces) {
          return false;
        }
        rest.swap(next);
      }
      return false;
    }

    // Adds what draw painted, unless a rectangle it painted already holds it, and drops those of its rectangles it holds.
    template<typename Rect>
    inline void addPainted(std::vector<Painted<Rect>>& painted, uint64_t draw, const Rect& rect) {
      if (rect.x1 <= rect.x0 || rect.y1 <= rect.y0) {
        return;
      }
      const auto holds = [](const Rect& a, const Rect& b) {
        return a.x0 <= b.x0 && a.y0 <= b.y0 && a.x1 >= b.x1 && a.y1 >= b.y1;
      };
      for (const Painted<Rect>& p : painted) {
        if (p.draw == draw && holds(p.rect, rect)) {
          return;
        }
      }
      painted.erase(std::remove_if(painted.begin(), painted.end(), [&](const Painted<Rect>& p) {
        return p.draw == draw && holds(rect, p.rect);
      }), painted.end());
      painted.push_back(Painted<Rect> { rect, draw });
    }

    // A level whose bake can stay at its old centre for a frame: the centre moved by at most one snap cell along each
    // axis. The level then still covers its share of the ground, and the next level covers the rest.
    inline bool canWait(double oldRight, double oldForward, double newRight, double newForward, double cell) {
      const double slack = cell * 1e-3;
      return std::abs(newRight - oldRight) <= cell + slack && std::abs(newForward - oldForward) <= cell + slack;
    }

    // A range the terrain bake keeps covering while the range it needs moves inside it (rtx.terrainBaker.keepBakingBounds).
    struct KeptSpan {
      bool valid = false;
      double low = 0.0;
      double high = 0.0;
      uint32_t oversizedFrames = 0;
    };

    // Updates the kept range for a frame that needs [low, high]. A kept range that holds the need stays. One that does not
    // becomes the need widened by slack times its size on either side. One that holds the need but has been more than
    // twice the widened need's size for shrinkFrames frames in a row also becomes the widened need.
    // Returns whether the kept range changed.
    inline bool keepSpan(KeptSpan& kept, double low, double high, double slack, uint32_t shrinkFrames) {
      const double span = std::max(high - low, 0.0);
      const bool holds = kept.valid && kept.low <= low && kept.high >= high;
      if (holds) {
        const bool oversized = kept.high - kept.low > 2.0 * (1.0 + 2.0 * slack) * span;
        kept.oversizedFrames = oversized ? kept.oversizedFrames + 1 : 0;
        if (kept.oversizedFrames < shrinkFrames) {
          return false;
        }
      }
      kept.valid = true;
      kept.low = low - slack * span;
      kept.high = high + slack * span;
      kept.oversizedFrames = 0;
      return true;
    }

  }
}
