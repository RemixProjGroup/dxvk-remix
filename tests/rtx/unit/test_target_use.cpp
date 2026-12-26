// Which render targets nothing reads (rtx_target_use.h), for rtx.worldSpaceCapture.skipUnreadTargets.

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

#include "../../../src/dxvk/rtx_render/rtx_target_use.h"

namespace {
  using namespace dxvk::target_use;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  Settings small() {
    Settings s;
    s.steadyFrames = 3;
    s.keepFrames = 5;
    s.forgetFrames = 20;
    return s;
  }

  // One frame of a target that is cleared and then drawn twice. Returns whether the draws could be left out.
  bool clearedFrame(Tracker& t, uint64_t id) {
    t.beginFrame();
    t.clear(id);
    const bool skip = t.unread(id);
    t.write(id);
    t.write(id);
    return skip;
  }

  void testSteadyTargetBecomesUnread() {
    Tracker t(small());
    require(!t.unread(7), "An unknown target must be drawn.");
    require(!clearedFrame(t, 7), "Frame 1 must draw.");
    require(!clearedFrame(t, 7), "Frame 2 must draw.");
    require(!clearedFrame(t, 7), "Frame 3 must draw.");
    require(clearedFrame(t, 7), "After 3 steady frames the draws may be left out.");
    require(clearedFrame(t, 7), "It stays unread while nothing reads it.");
  }

  void testUseKeepsTargetDrawn() {
    Tracker t(small());
    for (int i = 0; i < 4; ++i) {
      clearedFrame(t, 1);
    }
    require(clearedFrame(t, 1), "Steady and unread.");
    t.use(1, Use::RasterSample);
    // The use came after this frame's draws: the next 5 frames, this one counted, draw again.
    for (int i = 0; i < 4; ++i) {
      require(!clearedFrame(t, 1), "A target used within keepFrames must be drawn.");
    }
    require(clearedFrame(t, 1), "keepFrames after its last use the target is unread again.");
    Use why = Use::Count;
    uint32_t ago = 0;
    require(t.lastUse(1, why, ago) && why == Use::RasterSample && ago == 5, "The last use is reported.");
  }

  void testUseBeforeDrawsInSameFrame() {
    Tracker t(small());
    for (int i = 0; i < 4; ++i) {
      clearedFrame(t, 2);
    }
    t.beginFrame();
    // A reader of last frame's picture comes before this frame's draws.
    t.use(2, Use::RayTraced);
    t.clear(2);
    require(!t.unread(2), "A use earlier in the frame keeps the draws.");
  }

  void testWriteWithoutClearIsNeverSkipped() {
    Tracker t(small());
    for (int i = 0; i < 10; ++i) {
      t.beginFrame();
      require(!t.unread(3), "A target drawn without a full clear must be drawn.");
      t.write(3);
    }
    // Drawn first, cleared later in the frame: not made anew.
    Tracker u(small());
    for (int i = 0; i < 10; ++i) {
      u.beginFrame();
      u.write(4);
      u.clear(4);
      require(!u.unread(4), "A target drawn before its clear must be drawn.");
      u.write(4);
    }
  }

  void testDrawBeforeClearInThisFrame() {
    Tracker t(small());
    for (int i = 0; i < 4; ++i) {
      clearedFrame(t, 5);
    }
    t.beginFrame();
    require(!t.unread(5), "Before this frame's clear the target must be drawn.");
    t.clear(5);
    require(t.unread(5), "After the clear it may be left out.");
  }

  void testBrokenFrameResetsSteadiness() {
    Tracker t(small());
    for (int i = 0; i < 4; ++i) {
      clearedFrame(t, 6);
    }
    t.beginFrame();
    t.write(6); // no clear
    for (int i = 0; i < 3; ++i) {
      require(!clearedFrame(t, 6), "After a frame without a clear it takes steadyFrames again.");
    }
    require(clearedFrame(t, 6), "Steady again.");
  }

  void testFramesWithoutDrawsKeepSteadiness() {
    Tracker t(small());
    for (int i = 0; i < 4; ++i) {
      clearedFrame(t, 8);
    }
    t.beginFrame();
    t.beginFrame();
    require(clearedFrame(t, 8), "Frames without draws neither count nor break the streak.");
  }

  void testDepthTestOnlyAfterWrites() {
    Tracker t(small());
    for (int i = 0; i < 4; ++i) {
      t.beginFrame();
      t.clear(9);
      t.write(9);   // a reflection pass writes the shared depth buffer
      t.clear(9);   // the main view clears it
      t.depthTest(9);
    }
    t.beginFrame();
    t.clear(9);
    require(t.unread(9), "Depth tests after a full clear do not read the skipped writes.");
    t.write(9);
    t.depthTest(9);
    require(!t.unread(9), "A depth test of the writes since the last clear is a use.");
    t.depthTest(10);
    require(t.size() == 1, "A depth test of an unknown target is not tracked.");
  }

  void testSharedDepthBuffer() {
    Tracker t(small());
    for (int i = 0; i < 3; ++i) {
      t.beginFrame();
      t.write(12);       // a reflection pass writes it after a clear of only its corner
      t.clear(12);       // the main view clears all of it
      t.depthTest(12);   // and tests against its own writes only
      t.write(12);
    }
    require(!t.unread(12), "It is never cleared in full before it is drawn, so its own draws stay.");
  }

  void testForget() {
    Tracker t(small());
    for (int i = 0; i < 4; ++i) {
      clearedFrame(t, 11);
    }
    for (int i = 0; i < 21; ++i) {
      t.beginFrame();
    }
    require(t.size() == 0, "Untouched targets are forgotten.");
    require(!t.unread(11), "A forgotten target is drawn.");
  }

  // A frame order of a real game: a 1024x512 pass and the water reflection (1024x512) each clear their
  // corner of the screen-sized depth buffer and draw with it, then the scene clears it in full and draws into the back
  // buffer, whose draws' depth tests the caller does not count while the ray traced image replaces them.
  constexpr uint64_t kDepth = 1, kSmall = 2, kReflection = 3, kScene = 4;

  void reflectionFrame(Tracker& t, bool reflectionRead, bool sceneTestAfterInjection = false) {
    t.beginFrame();
    t.write(kDepth);                           // a corner clear is a write too
    t.clearDepthCorner(kDepth, 1024, 512);
    t.writeDepth(kDepth, kSmall);
    t.write(kDepth);
    t.depthTest(kDepth);
    t.depthTestBy(kDepth, 1024, 512);
    t.write(kDepth);
    t.clearDepthCorner(kDepth, 1024, 512);
    t.writeDepth(kDepth, kReflection);
    t.write(kDepth);
    if (reflectionRead) {                      // the caller counts tests only of draws whose colour something reads
      t.depthTest(kDepth);
      t.depthTestBy(kDepth, 1024, 512);
    }
    t.clear(kDepth);                           // the scene's full clear
    t.writeDepth(kDepth, kScene);
    t.write(kDepth);
    if (sceneTestAfterInjection) {             // a depth-tested draw over the ray traced image
      t.depthTest(kDepth);
      t.depthTestBy(kDepth, 2560, 1440);
    }
  }

  void testDepthByWriter() {
    Tracker t(small());
    for (int i = 0; i < 6; ++i) {
      reflectionFrame(t, true);
    }
    require(t.depthUnusedBy(kDepth, kScene), "The scene's depth is cleared away before anything tests it.");
    require(!t.depthUnusedBy(kDepth, kReflection) && !t.depthUnusedBy(kDepth, kSmall), "The small passes test their own depth.");
    for (int i = 0; i < 6; ++i) {
      reflectionFrame(t, false);
    }
    require(t.depthUnusedBy(kDepth, kReflection), "A reflection nothing reads leaves its depth unused.");
    require(!t.depthUnusedBy(kDepth, kSmall), "The read pass still uses its own.");
    reflectionFrame(t, false, true);
    require(!t.depthUnusedBy(kDepth, kScene), "A draw tested against the scene's depth after the injection uses it.");
  }

  void testDepthCornerRules() {
    Tracker t(small());
    t.beginFrame();
    t.writeDepth(kDepth, kScene);
    t.write(kDepth);
    t.clearDepthCorner(kDepth, 1024, 512);
    t.depthTestBy(kDepth, 1024, 1024);
    require(!t.depthUnusedBy(kDepth, kScene), "A test reaching past the cleared corner sees the scene's depth.");
    Tracker u(small());
    u.beginFrame();
    u.writeDepth(kDepth, kScene);
    u.clearDepthCorner(kDepth, 512, 1024);
    u.clearDepthCorner(kDepth, 1024, 512);   // neither holds the other: one of them is kept
    u.depthTestBy(kDepth, 512, 512);
    require(u.depthUnusedBy(kDepth, kScene), "A test inside a cleared corner does not.");
    u.use(kDepth, Use::Readback);
    require(!u.depthUnusedBy(kDepth, kScene), "A read of the whole buffer sees every writer.");
    require(u.depthUnusedBy(kDepth, 99) && u.depthUnusedBy(77, kScene), "Unknown writers and buffers are unused.");
    Tracker v(small());
    v.beginFrame();
    v.writeDepth(kDepth, kScene);
    v.clearDepthCorner(kDepth, 1024, 512);
    v.writeDepth(kDepth, kScene);            // written again after the clear
    v.depthTestBy(kDepth, 256, 256);
    require(!v.depthUnusedBy(kDepth, kScene), "Writes after a corner clear are seen inside it.");
    require(v.depthTestBy(kDepth, 256, 256, kScene) && !v.depthTestBy(kDepth, 256, 256, kSmall), "The watched writer is told.");
  }
}

int main() {
  try {
    testSteadyTargetBecomesUnread();
    testUseKeepsTargetDrawn();
    testUseBeforeDrawsInSameFrame();
    testWriteWithoutClearIsNeverSkipped();
    testDrawBeforeClearInThisFrame();
    testBrokenFrameResetsSteadiness();
    testFramesWithoutDrawsKeepSteadiness();
    testDepthTestOnlyAfterWrites();
    testSharedDepthBuffer();
    testForget();
    testDepthByWriter();
    testDepthCornerRules();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_target_use: all passed" << std::endl;
  return 0;
}
