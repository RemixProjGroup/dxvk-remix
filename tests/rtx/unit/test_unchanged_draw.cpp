// The constants, the refresh rule and the pass rules of draws that need no preparation (d3d9_unchanged_draw.h), for
// rtx.worldSpaceCapture.skipUnchangedDraws.

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "../../../src/d3d9/d3d9_unchanged_draw.h"

namespace {
  using namespace dxvk::unchanged_draw;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  std::vector<float> registers(uint32_t count) {
    std::vector<float> values(size_t(count) * 4);
    for (size_t i = 0; i < values.size(); ++i) {
      values[i] = float(i) + 0.5f;
    }
    return values;
  }

  void testComponents() {
    std::vector<float> values = registers(256);
    ComponentMask read = {};
    addComponent(read, 3 * 4 + 1);
    addComponent(read, 200 * 4 + 3);
    addComponent(read, 256 * 4);
    ConstantRecord record;
    record.take(values.data(), 256, read);
    require(record.size() == 2, "one entry per read register");
    require(record.firstChanged(values.data(), 256) == -1, "the same values are unchanged");
    values[3 * 4 + 0] = -1.f;
    values[7 * 4 + 1] = -1.f;
    require(record.firstChanged(values.data(), 256) == -1, "a component nothing read does not count");
    values[200 * 4 + 3] = -1.f;
    require(record.firstChanged(values.data(), 256) == 200 * 4 + 3, "a read component counts");
    values[3 * 4 + 1] = -1.f;
    require(record.firstChanged(values.data(), 256) == 3 * 4 + 1, "the lowest changed component is named");
  }

  void testBits() {
    std::vector<float> values = registers(4);
    values[4] = 0.f;
    ComponentMask whole = {};
    addRegister(whole, 1);
    addRegister(whole, 900);
    ConstantRecord record;
    record.take(values.data(), 4, whole);
    require(record.size() == 1, "a register past the file is ignored");
    values[4] = -0.f;
    require(record.firstChanged(values.data(), 4) == 1 * 4, "values are compared bit for bit, as the hashes take them");
    values[4] = 0.f;
    require(record.firstChanged(values.data(), 4) == -1, "the old bits are unchanged again");
    require(record.firstChanged(values.data(), 1) == 1 * 4, "a register the draw no longer has counts as changed");
  }

  void testLeftOut() {
    std::vector<float> values = registers(16);
    ComponentMask read;
    read.fill(~uint64_t(0));
    RegisterMask left = {};
    left[0] = 0xf0;
    ConstantRecord record;
    record.take(values.data(), 16, read, left);
    require(record.size() == 12, "replaced registers are not taken");
    for (uint32_t i = 16; i < 32; ++i) {
      values[i] = -5.f;
    }
    require(record.firstChanged(values.data(), 16) == -1, "a replaced register may change");
    values[8 * 4 + 2] = -5.f;
    require(record.firstChanged(values.data(), 16) == 8 * 4 + 2, "the next register may not");
    record.take(values.data(), 16, ComponentMask {});
    require(record.size() == 0 && record.firstChanged(values.data(), 16) == -1, "taking again replaces the record");
  }

  void testRefresh() {
    std::set<uint32_t> frames;
    for (uint64_t key = 0; key < 4096; ++key) {
      const uint32_t frame = refreshFrame(1000, key * 0x9e3779b97f4a7c15ull);
      require(frame >= 1000 + kRefreshFrames / 2 && frame < 1000 + kRefreshFrames, "a draw is refreshed within the interval");
      frames.insert(frame);
    }
    require(frames.size() == kRefreshFrames / 2, "the refreshes are spread over all frames of the second half");
  }

  void testPasses() {
    const PassState plain;
    PassState shown;
    shown.drawnBefore = true;
    PassState layered = shown;
    layered.joinsLayers = true;
    PassState lit = shown;
    lit.lightingOnly = true;
    PassState black = lit;
    black.addsNothing = true;

    require(!endsAlike(PassEnd::None, plain) && !endsAlike(PassEnd::None, black), "a draw without a recorded end is prepared");
    require(endsAlike(PassEnd::NoAlbedo, plain) && endsAlike(PassEnd::NoAlbedo, layered), "a pass without a colour ends whatever came before it");
    require(!endsAlike(PassEnd::RepeatedLight, plain) && !endsAlike(PassEnd::RepeatedPass, plain),
            "the first pass of a mesh is prepared, also when it was a later one in the last frame");
    require(endsAlike(PassEnd::RepeatedLight, shown) && endsAlike(PassEnd::RepeatedPass, shown), "a later pass ends again");
    require(endsAlike(PassEnd::RepeatedLight, layered) && !endsAlike(PassEnd::RepeatedPass, layered),
            "a pass over a mesh with layers can join them, but light never does");
    require(endsAlike(PassEnd::LightingOnly, lit) && !endsAlike(PassEnd::LightingOnly, shown),
            "a light pass depends on the opaque pass of its surface");
    require(!endsAlike(PassEnd::RepeatedLight, lit) && !endsAlike(PassEnd::NoAlbedo, lit), "the light rule is asked before the others");
    require(endsAlike(PassEnd::AddsNothing, black) && !endsAlike(PassEnd::AddsNothing, lit), "a light that is on again is prepared");
    require(!endsAlike(PassEnd::LightingOnly, black) && !endsAlike(PassEnd::RepeatedPass, black), "a black pass is asked about first");
  }

  void testAccount() {
    Account account;
    account.add(Reason::Skipped);
    account.add(Reason::Skipped);
    account.add(Reason::Refresh);
    account.addConstant(false, 12);
    account.addConstant(true, 12);
    account.addConstant(true, 12);
    require(account.draws[size_t(Reason::Skipped)] == 2 && account.draws[size_t(Reason::Refresh)] == 1, "outcomes are counted");
    require(account.constants.size() == 2 && account.constants[{ true, 12 }] == 2, "vertex and pixel constants are told apart");
    account.addRefusal("ground or sky");
    account.addRefusal("ground or sky");
    account.addRefusal("captured in this frame");
    require(account.refusals.size() == 2 && account.refusals["ground or sky"] == 2, "refused records are counted by their reason");
    std::set<std::string> names;
    for (size_t i = 0; i < size_t(Reason::Count); ++i) {
      names.insert(reasonName(Reason(i)));
    }
    require(names.size() == size_t(Reason::Count) && names.count("unknown") == 0, "every outcome has a name of its own");
  }
}

int main() {
  try {
    testComponents();
    testBits();
    testLeftOut();
    testRefresh();
    testPasses();
    testAccount();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "All unchanged draw tests passed." << std::endl;
  return 0;
}
