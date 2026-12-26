// The pure parts of the scene update's speed fixes: the terrain level and ground tile bake budgets (rtx_level_budget.h).

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../../../src/dxvk/rtx_render/rtx_level_budget.h"

namespace {
  using namespace dxvk;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  level_budget::Request want(bool urgent = false, uint32_t waited = 0) {
    level_budget::Request r;
    r.wants = true;
    r.urgent = urgent;
    r.waited = waited;
    return r;
  }

  void testBudget() {
    using level_budget::schedule;
    const level_budget::Request none;

    // Without a budget every level that wants to bake bakes.
    const std::vector<level_budget::Request> all { want(), none, want(), want() };
    require(schedule(all, 0) == std::vector<bool> { true, false, true, true }, "No budget must bake every wanting level.");

    // Level 0 always bakes, the rest fill the budget in level order.
    require(schedule(all, 2) == std::vector<bool> { true, false, true, false }, "Budget 2 must bake level 0 and the next wanting level.");
    require(schedule(all, 1) == std::vector<bool> { true, false, false, false }, "Budget 1 must bake level 0 alone.");

    // Level 0 bakes even past the budget, and so do urgent levels.
    const std::vector<level_budget::Request> urgent { want(), want(), want(true), want(true) };
    require(schedule(urgent, 1) == std::vector<bool> { true, false, true, true }, "Urgent levels must bake past the budget.");

    // A level that waited longer goes first.
    const std::vector<level_budget::Request> waited { none, want(false, 0), want(false, 3), want(false, 1) };
    require(schedule(waited, 1) == std::vector<bool> { false, false, true, false }, "The level that waited longest must bake first.");
    require(schedule(waited, 2) == std::vector<bool> { false, false, true, true }, "Waiting levels must bake by wait, then by level.");

    // Equal waits go by level.
    const std::vector<level_budget::Request> tie { none, want(false, 2), want(false, 2) };
    require(schedule(tie, 1) == std::vector<bool> { false, true, false }, "Equal waits must bake the lower level first.");

    // Nothing wants to bake.
    require(schedule({ none, none }, 2) == std::vector<bool> { false, false }, "No level wants to bake.");

    // A burst of levels spreads over frames: each frame the waits grow, and every level bakes within a few frames.
    std::vector<level_budget::Request> burst(6);
    for (auto& r : burst) {
      r = want();
    }
    std::vector<bool> done(6, false);
    for (int frame = 0; frame < 6; ++frame) {
      const std::vector<bool> bakes = schedule(burst, 2);
      for (size_t i = 0; i < burst.size(); ++i) {
        if (bakes[i]) {
          done[i] = true;
          burst[i].wants = i == 0;
          burst[i].waited = 0;
        } else if (burst[i].wants) {
          ++burst[i].waited;
        }
      }
    }
    for (size_t i = 0; i < done.size(); ++i) {
      require(done[i], "A level of a burst never baked.");
    }
  }

  level_budget::TileRequest blocks(std::vector<uint32_t> costs, bool urgent = false, uint32_t waited = 0, bool whole = false) {
    level_budget::TileRequest r;
    r.wants = true;
    r.urgent = urgent;
    r.waited = waited;
    r.whole = whole;
    r.costs = std::move(costs);
    return r;
  }

  void testTileBudget() {
    using level_budget::scheduleTiles;
    const level_budget::TileRequest none;

    // Blocks fill the budget in order, level by level.
    require(scheduleTiles({ blocks({ 10, 10, 10, 10 }), blocks({ 5, 5 }) }, 25) == std::vector<uint32_t> { 2, 1 },
            "Blocks must fill the budget in level order.");
    // Urgent levels take all their blocks past the budget, and the rest must still fit.
    require(scheduleTiles({ blocks({ 10, 10 }), blocks({ 30 }, true) }, 25) == std::vector<uint32_t> { 0, 1 },
            "An urgent level must bake whole and use up the budget.");
    // A level that bakes whole takes all its blocks or none, and a later level can still fit.
    require(scheduleTiles({ blocks({ 20 }), blocks({ 10, 10 }, false, 0, true), blocks({ 4 }) }, 26) == std::vector<uint32_t> { 1, 0, 1 },
            "A whole level must not bake in part.");
    // With nothing else baking, one block bakes even past the budget, so every bake finishes.
    require(scheduleTiles({ none, blocks({ 50, 50 }) }, 10) == std::vector<uint32_t> { 0, 1 }, "One block must bake past the budget.");
    require(scheduleTiles({ blocks({ 30, 30 }, false, 0, true) }, 10) == std::vector<uint32_t> { 2 }, "A lone whole level must bake.");
    // The level that waited longest goes first.
    require(scheduleTiles({ blocks({ 10 }), blocks({ 10 }, false, 3) }, 10) == std::vector<uint32_t> { 0, 1 },
            "The level that waited longest must bake first.");
    // A block that costs nothing always fits.
    require(scheduleTiles({ blocks({ 10 }), blocks({ 0, 0 }) }, 10) == std::vector<uint32_t> { 1, 2 }, "Empty blocks must fit.");
    require(scheduleTiles({ none, none }, 10) == std::vector<uint32_t> { 0, 0 }, "No level wants to bake.");
    // Required blocks bake past the budget, and a whole level with any required bakes whole.
    level_budget::TileRequest required = blocks({ 30, 30, 30 });
    required.required = 2;
    require(scheduleTiles({ blocks({ 10 }), required }, 10) == std::vector<uint32_t> { 1, 2 }, "Required blocks must bake past the budget.");
    level_budget::TileRequest wholeRequired = blocks({ 30, 30 }, false, 0, true);
    wholeRequired.required = 2;
    require(scheduleTiles({ blocks({ 10 }), wholeRequired }, 10) == std::vector<uint32_t> { 1, 2 }, "A required whole level must bake.");
  }

  struct Box {
    int32_t x0 = 0;
    int32_t y0 = 0;
    int32_t x1 = 0;
    int32_t y1 = 0;
  };

  void testPainted() {
    using level_budget::addPainted;
    using level_budget::paintedBy;
    std::vector<level_budget::Painted<Box>> painted;
    require(!paintedBy(painted, 1, Box { 0, 0, 4, 4 }), "Nothing painted covers nothing.");
    require(paintedBy(painted, 1, Box { 2, 2, 2, 4 }), "An empty part counts as painted.");
    addPainted(painted, 1, Box { 0, 0, 8, 4 });
    addPainted(painted, 1, Box { 2, 1, 6, 3 });
    require(painted.size() == 1, "A rectangle inside one the same draw painted is not added.");
    require(paintedBy(painted, 1, Box { 1, 1, 5, 4 }), "A part inside one painted rectangle is painted.");
    // Another draw's bounds can hold texels it never drew, so they do not count.
    require(!paintedBy(painted, 2, Box { 1, 1, 5, 4 }), "Another draw's paint does not count.");
    addPainted(painted, 2, Box { 2, 1, 6, 3 });
    require(painted.size() == 2 && paintedBy(painted, 2, Box { 2, 1, 6, 3 }), "Each draw keeps its own rectangles.");
    // Two rectangles of one draw that meet, as after a move and a band bake, cover a part that straddles them.
    addPainted(painted, 1, Box { 0, 4, 8, 8 });
    require(paintedBy(painted, 1, Box { 2, 2, 6, 6 }), "A part covered by two rectangles of its draw is painted.");
    require(!paintedBy(painted, 1, Box { 6, 6, 10, 10 }), "A part reaching past the paint is not painted.");
    // A gap inside the union is found.
    std::vector<level_budget::Painted<Box>> ring { { Box { 0, 0, 9, 3 }, 1 }, { Box { 0, 6, 9, 9 }, 1 }, { Box { 0, 3, 3, 6 }, 1 },
                                                   { Box { 6, 3, 9, 6 }, 1 }, { Box { 3, 3, 6, 6 }, 2 } };
    require(!paintedBy(ring, 1, Box { 0, 0, 9, 9 }), "A hole inside a draw's painted rectangles is not painted.");
    require(paintedBy(ring, 1, Box { 0, 0, 9, 3 }), "A part on the ring is painted.");
    addPainted(ring, 1, Box { 0, 0, 9, 9 });
    require(ring.size() == 2, "A rectangle holding a draw's painted ones replaces them, not other draws' ones.");
  }


  void testCanWait() {
    using level_budget::canWait;
    require(canWait(0.0, 0.0, 0.0, 0.0, 10.0), "An unmoved level can wait.");
    require(canWait(0.0, 0.0, 10.0, -10.0, 10.0), "A level moved by one cell can wait.");
    require(!canWait(0.0, 0.0, 20.0, 0.0, 10.0), "A level moved by two cells cannot wait.");
    require(!canWait(0.0, 0.0, 0.0, -20.0, 10.0), "A level moved by two cells forward cannot wait.");
  }
}

namespace {
  void testKeepSpan() {
    using level_budget::KeptSpan;
    using level_budget::keepSpan;
    KeptSpan kept;
    require(keepSpan(kept, 10.0, 50.0, 0.125, 300) && kept.low == 5.0 && kept.high == 55.0,
            "The first need becomes the kept range, widened by the slack.");
    require(!keepSpan(kept, 12.0, 52.0, 0.125, 300) && kept.low == 5.0 && kept.high == 55.0,
            "A need inside the kept range keeps it.");
    require(keepSpan(kept, 10.0, 60.0, 0.125, 300) && kept.high == 66.25, "A need past the kept range widens it.");
    // A small need inside a large kept range keeps it until it has been oversized for the given frames.
    for (uint32_t frame = 1; frame < 300; ++frame) {
      require(!keepSpan(kept, 20.0, 30.0, 0.125, 300), "An oversized kept range stays for a while.");
    }
    require(keepSpan(kept, 20.0, 30.0, 0.125, 300) && kept.low == 18.75 && kept.high == 31.25,
            "An oversized kept range shrinks to the need after the given frames.");
    require(!keepSpan(kept, 20.0, 30.0, 0.125, 300) && kept.oversizedFrames == 0, "The widened need is not oversized.");
    // An oversized range that holds a larger need in between starts counting again.
    keepSpan(kept, 0.0, 100.0, 0.0, 3);
    keepSpan(kept, 40.0, 50.0, 0.0, 3);
    keepSpan(kept, 40.0, 50.0, 0.0, 3);
    keepSpan(kept, 0.0, 90.0, 0.0, 3);
    require(!keepSpan(kept, 40.0, 50.0, 0.0, 3) && kept.high == 100.0, "A need that fills the range resets the count.");
  }
}

int main() {
  try {
    testBudget();
    testTileBudget();
    testCanWait();
    testKeepSpan();
    testPainted();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_perf_scheduling: all tests passed" << std::endl;
  return 0;
}
