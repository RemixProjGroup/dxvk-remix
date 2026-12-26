// Which captured draws run without pixel work (rtx_capture_no_pixels.h), for rtx.worldSpaceCapture.captureWithoutPixels.

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

#include "../../../src/dxvk/rtx_render/rtx_capture_no_pixels.h"

namespace {
  using namespace dxvk::no_pixels;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  DrawFacts sceneDraw() {
    DrawFacts f;
    f.rayTracedTarget = true;
    return f;
  }

  void testSceneDrawRunsWithoutRasterizer() {
    const Decision d = decide(sceneDraw());
    require(d.mode == Mode::None && d.reason == Reason::None, "A captured draw into the replaced picture needs no rasterizer.");
    DrawFacts f = sceneDraw();
    f.writesDepth = true;
    require(decide(f).mode == Mode::None, "Depth nothing uses need not be written.");
    f.writesDepth = false;
    f.depthUsed = true;
    require(decide(f).mode == Mode::None, "A draw that writes no depth leaves the used depth alone.");
  }

  void testUsedDepthKeepsDepth() {
    DrawFacts f = sceneDraw();
    f.writesDepth = true;
    f.depthUsed = true;
    const Decision d = decide(f);
    require(d.mode == Mode::DepthOnly && d.reason == Reason::DepthUsed, "Used depth is still written, with colour off.");
  }

  void testOcclusionQueryKeepsSamples() {
    DrawFacts f = sceneDraw();
    f.occlusionQuery = true;
    const Decision d = decide(f);
    require(d.mode == Mode::DepthOnly && d.reason == Reason::OcclusionQuery, "A counted draw must still pass its samples.");
  }

  void testFullDraws() {
    DrawFacts f = sceneDraw();
    f.afterInjection = true;
    require(decide(f).mode == Mode::Full && decide(f).reason == Reason::AfterInjection, "After the injection the colour shows.");
    f = sceneDraw();
    f.probed = true;
    require(decide(f).reason == Reason::Probed, "A probed draw is drawn in full.");
    f = sceneDraw();
    f.otherTargets = true;
    require(decide(f).reason == Reason::OtherTargets, "Other colour targets are not replaced.");
    f = sceneDraw();
    f.rayTracedTarget = false;
    require(decide(f).mode == Mode::Full && decide(f).reason == Reason::NotRayTracedTarget, "Another picture is not replaced.");
  }

  SceneTarget::Settings small() {
    SceneTarget::Settings s;
    s.steadyFrames = 3;
    s.recentFrames = 2;
    s.forgetFrames = 6;
    return s;
  }

  // One frame in the order a game runs it: scene draws into the picture, a copy of it for water, water draws into the
  // picture that sample the copy, the draw that triggers the injection, post effects that read the picture, the present.
  // Returns whether the scene draws ran without pixel work.
  struct Game {
    SceneTarget t { small() };
    uint64_t untraced = 0;  // as the render thread reports it

    bool frame(uint64_t picture, bool copyUsedElsewhere = false, bool readBeforeInjection = false) {
      const bool noPixels = t.replaced(picture);
      t.copy(picture, 900);           // StretchRect of the picture into the water's copy
      if (t.isCopy(900) && copyUsedElsewhere) {
        t.useCopy(900);               // a draw into another target samples the copy
      }
      if (readBeforeInjection) {
        t.read(picture, ReadKind::Draw);
      }
      t.inject(picture);              // the screen pass that reads the picture triggers the injection
      t.read(picture, ReadKind::Draw);  // post effects read the ray traced image
      require(!t.replaced(picture), "After the injection the picture's draws are drawn in full.");
      t.endFrame(untraced);           // the present
      return noPixels;
    }
  };

  // A frame in the order a real game runs it with its glow on: the scene draws into the back buffer,
  // a copy of it for the water, the water draws into it sampling the copy, a second copy for glass, the glass draws, a
  // third copy that a glow is made from in a few steps between two smaller targets, the glow added back into the picture,
  // then the UI draw that triggers the injection, and the present. The next frame clears the glow target first.
  struct GlowGame {
    SceneTarget t { small() };
    uint64_t untraced = 0;
    static constexpr uint64_t kPicture = 5, kCopy = 900, kBlur = 901, kLuminance = 902;

    enum class Glow { BeforeInjection, AfterInjection, CopiedAfterInjection };

    bool frame(Glow glow = Glow::BeforeInjection) {
      t.overwrite(kBlur);             // cleared at the frame's start
      t.read(kLuminance, ReadKind::Draw);  // the luminance made from last frame's blur, an image no picture
      const bool noPixels = t.replaced(kPicture);
      t.copy(kPicture, kCopy);        // StretchRect for the water; the water draws into the picture sample it
      t.copy(kPicture, kCopy);        // StretchRect for glass; the glass draws into the picture sample it
      if (glow == Glow::CopiedAfterInjection) {
        t.inject(kPicture);
      }
      t.copy(kPicture, kCopy);        // StretchRect for the glow
      t.derive(kCopy, kBlur);         // a draw into the blur target samples the copy
      t.derive(kBlur, kCopy);         // and back, twice
      t.derive(kCopy, kBlur);
      t.derive(kBlur, kCopy);
      if (glow == Glow::AfterInjection) {
        t.inject(kPicture);
      }
      if (glow != Glow::BeforeInjection) {
        // The glow added into the picture after the injection shows over the ray traced image. When the copy was taken
        // after the injection it holds the ray traced image, so that is no read.
        t.useCopy(kCopy);
      }
      t.inject(kPicture);             // the first UI draw, when not injected before
      t.endFrame(untraced);
      return noPixels;
    }
  };

  void testGlowFrameOrder() {
    GlowGame g;
    require(!g.frame() && !g.frame() && !g.frame(), "Three frames to qualify.");
    require(g.frame() && g.frame(), "Copies for water, glass and a glow added back before the injection are no reads.");
    require(g.t.isCopy(GlowGame::kCopy) && g.t.isCopy(GlowGame::kBlur), "The glow's steps hold the picture too.");
    uint32_t ago = 0;
    require(g.t.lastRead(ago) == ReadKind::None, "Nothing read the picture.");
  }

  void testGlowAfterInjectionIsRead() {
    GlowGame g;
    for (int i = 0; i < 4; ++i) {
      g.frame();
    }
    require(g.frame(GlowGame::Glow::AfterInjection), "This frame's draws ran before the glow was added.");
    require(!g.frame(), "A glow added over the ray traced image shows the game's picture, so it is a read.");
    uint32_t ago = 0;
    require(g.t.lastRead(ago) == ReadKind::CopyUsed, "The log names the copy.");
  }

  void testCopyAfterInjectionHoldsRayTracedImage() {
    GlowGame g;
    for (int i = 0; i < 4; ++i) {
      g.frame(GlowGame::Glow::CopiedAfterInjection);
    }
    require(g.frame(GlowGame::Glow::CopiedAfterInjection) && g.frame(GlowGame::Glow::CopiedAfterInjection),
            "A copy taken after the injection holds the ray traced image, also when it held an earlier copy that frame.");
  }

  void testDerivedCopyRules() {
    GlowGame g;
    for (int i = 0; i < 5; ++i) {
      g.frame();
    }
    require(g.t.replaced(GlowGame::kPicture), "Steady.");
    // The blur target made last frame, read back by the game this frame: the game's picture leaves the GPU.
    g.t.copy(GlowGame::kPicture, GlowGame::kCopy);
    g.t.derive(GlowGame::kCopy, GlowGame::kBlur);
    g.t.useCopy(GlowGame::kBlur);
    require(!g.t.replaced(GlowGame::kPicture), "A read-back of an image made from a copy is a read.");
    g.t.inject(GlowGame::kPicture);
    g.t.endFrame(g.untraced);
    for (int i = 0; i < 4; ++i) {
      g.frame();
    }
    require(g.t.replaced(GlowGame::kPicture), "Steady again.");
    // Last frame's copy, used this frame after the injection, still holds last frame's picture.
    g.t.inject(GlowGame::kPicture);
    g.t.useCopy(GlowGame::kCopy);
    g.t.endFrame(g.untraced);
    require(!g.t.replaced(GlowGame::kPicture) && g.t.steady(GlowGame::kPicture) == 0, "Copies are followed across frames.");
    g.t.overwrite(GlowGame::kCopy);
    g.t.useCopy(GlowGame::kCopy);
    require(!g.t.isCopy(GlowGame::kCopy), "An image overwritten in full holds no copy.");
    g.t.derive(GlowGame::kCopy, 77);
    require(!g.t.isCopy(77), "Nothing is made from an image that holds no copy.");
  }

  void testTooManyCopies() {
    Game g;
    for (int i = 0; i < 4; ++i) {
      g.frame(5);
    }
    // The water's copy is followed already.
    for (uint64_t i = 0; i < 63; ++i) {
      g.t.copy(5, 1000 + i);
    }
    require(g.t.copies() == 64 && g.t.replaced(5), "64 copies are followed.");
    g.t.copy(5, 2000);
    require(!g.t.isCopy(2000) && !g.t.replaced(5), "A copy past them is not followed, so it counts as a read at once.");
    g.t.inject(5);
    g.t.endFrame(g.untraced);
  }

  void testFrameOrder() {
    Game g;
    require(!g.frame(5) && !g.frame(5) && !g.frame(5), "The first frames name the picture and count up.");
    require(g.frame(5), "After 3 frames in a row without a read the scene draws need no pixels.");
    require(g.frame(5), "It stays so.");
    uint32_t ago = 0;
    require(g.t.lastRead(ago) == ReadKind::None, "Reads after the injection and copies only the picture's draws use are no reads.");
  }

  void testCopyUsedElsewhere() {
    Game g;
    for (int i = 0; i < 4; ++i) {
      g.frame(5);
    }
    require(g.frame(5, true), "The frame's draws ran before the copy was used.");
    require(!g.frame(5), "A copy something else uses is a read, so the next frame draws in full.");
    uint32_t ago = 0;
    require(g.t.lastRead(ago) == ReadKind::CopyUsed && ago == 2, "The log names the read and how many frames ago.");
  }

  void testReadBeforeInjection() {
    Game g;
    for (int i = 0; i < 4; ++i) {
      g.frame(5);
    }
    g.t.read(5, ReadKind::Draw);
    require(!g.t.replaced(5), "A read before the injection keeps the rest of the frame's draws.");
    g.t.inject(5);
    g.t.endFrame(g.untraced);
    require(!g.frame(5) && !g.frame(5) && !g.frame(5) && g.frame(5), "The count starts again.");
  }

  void testUntracedReportedLate() {
    Game g;
    for (int i = 0; i < 4; ++i) {
      g.frame(5);
    }
    require(g.frame(5), "Steady.");
    g.untraced = 1;                   // the render thread reports an injection that was not ray traced
    g.frame(5);
    require(!g.frame(5), "Every picture starts again.");
    g.frame(5);
    g.frame(5);
    require(g.frame(5), "And qualifies again without counting the same report twice.");
  }

  void testAlternatingPictures() {
    Game g;
    for (int i = 0; i < 6; ++i) {
      g.frame(i % 2 == 0 ? 5 : 6);
    }
    require(g.frame(5) && g.frame(6), "Pictures the game takes turns with each qualify.");
    g.t.read(6, ReadKind::Draw);      // a draw reads the other picture this frame
    require(g.frame(5), "This frame's picture is not read.");
    require(!g.frame(6), "The other picture was read, so it starts again.");
  }

  void testForgottenPicture() {
    Game g;
    for (int i = 0; i < 4; ++i) {
      g.frame(5);
    }
    g.frame(7);
    g.frame(7);
    g.frame(7);
    require(!g.t.replaced(5), "A picture not injected for more than 2 frames no longer qualifies.");
    for (int i = 0; i < 4; ++i) {
      g.frame(7);
    }
    require(!g.t.known(5), "It is forgotten after 6 frames.");
    require(!g.t.replaced(0) && !g.t.known(0), "No image is no picture.");
  }

  void testCopyRules() {
    Game g;
    g.frame(5);
    g.t.copy(6, 10);
    g.t.copy(5, 5);
    require(!g.t.isCopy(10) && !g.t.isCopy(5), "Only copies of a known picture into another image count.");
    g.t.inject(5);
    g.t.copy(5, 11);
    require(!g.t.isCopy(11), "A copy after the injection holds the ray traced image.");
    g.t.endFrame(g.untraced);
  }

  // A game that draws its scene into an image of its own. Scene, the glow's two images, the measured brightness of the
  // last frames, a shadow map and the back buffer, which takes the ray traced image.
  constexpr uint64_t kScene = 1, kGlowA = 2, kGlowB = 3, kBright = 4, kBrightLast = 5, kShadow = 6, kBack = 7, kOther = 8;

  // One frame of it: the shadow map goes into the scene, the scene through the glow and the brightness into the picture.
  void sourceFrame(PictureSources& sources, uint32_t frame, bool untraced = false, uint64_t injected = kBack) {
    sources.flow(kShadow, kScene);
    sources.flow(kScene, kGlowA);
    sources.flow(kGlowA, kGlowB);
    sources.flow(kGlowB, kGlowA);
    // The brightness takes turns between two images and reads the last frame's.
    sources.flow(kScene, frame & 1 ? kBright : kBrightLast);
    sources.flow(frame & 1 ? kBrightLast : kBright, frame & 1 ? kBright : kBrightLast);
    sources.flow(frame & 1 ? kBright : kBrightLast, kBack);
    sources.flow(kGlowA, kBack);
    sources.flow(kScene, kBack);
    sources.endFrame(injected, false, kBack, untraced);
  }

  void testSceneImageFeedsPicture() {
    PictureSources sources;
    for (uint32_t frame = 0; frame < 7; ++frame) {
      sourceFrame(sources, frame);
      require(!sources.feeds(kScene), "The scene image qualified before its steady frames.");
    }
    sourceFrame(sources, 7);
    for (const uint64_t id : { kScene, kGlowA, kGlowB, kBright, kBrightLast, kShadow }) {
      require(sources.feeds(id), "Image " + std::to_string(id) + " only feeds the picture and did not qualify.");
    }
    require(!sources.feeds(kBack), "The picture itself counted as one of its sources.");
    require(!sources.feeds(kOther), "An unknown image qualified.");
    require(sources.feeding() == 6, "The feeding images were not counted.");
  }

  void testSeenSourceStops() {
    PictureSources sources;
    uint32_t frame = 0;
    const auto run = [&](uint32_t frames) { for (uint32_t i = 0; i < frames; ++i) { sourceFrame(sources, frame++); } };
    run(12);
    // A ray traced material takes the glow: the scene it was made from is seen too, at the end of the frame.
    sources.see(kGlowB);
    require(!sources.feeds(kGlowB), "A seen image still qualified in the same frame.");
    run(1);
    require(!sources.feeds(kScene) && !sources.feeds(kShadow), "What a seen image was made from still qualified.");
    run(7);
    require(!sources.feeds(kScene), "The scene image came back before its steady frames.");
    run(1);
    require(sources.feeds(kScene), "The scene image did not come back.");

    // An image kept for some frames and used then, as a menu's still picture of the scene.
    sources.flow(kScene, kOther);
    run(10);
    require(sources.feeds(kScene), "A copy nothing uses stopped the scene image.");
    sources.see(kOther);
    run(1);
    require(!sources.feeds(kScene), "A copy used ten frames later did not stop the scene image.");
  }

  void testSourceNeedsRayTracedPicture() {
    PictureSources sources;
    uint32_t frame = 0;
    for (; frame < 12; ++frame) { sourceFrame(sources, frame); }
    // A frame that was not ray traced shows the game's own picture.
    sourceFrame(sources, frame++, true);
    require(!sources.feeds(kScene), "A frame that was not ray traced kept the scene image.");
    for (uint32_t i = 0; i < 8; ++i) { sourceFrame(sources, frame++); }
    require(sources.feeds(kScene), "The scene image did not come back after ray tracing did.");
    // The ray traced image goes into another image, and the back buffer is shown with what the game put there.
    sourceFrame(sources, frame++, false, kOther);
    require(!sources.feeds(kScene), "The scene image qualified although the picture made from it was shown.");
    for (uint32_t i = 0; i < 8; ++i) { sourceFrame(sources, frame++); }
    // Something reads the picture before the injection.
    sources.flow(kScene, kBack);
    sources.endFrame(kBack, true, kBack, false);
    require(!sources.feeds(kScene), "The scene image qualified although its picture was read.");
  }

  void testSourceIsForgotten() {
    PictureSources sources;
    uint32_t frame = 0;
    for (; frame < 12; ++frame) { sourceFrame(sources, frame); }
    // The game stops bringing the scene image into the picture.
    for (uint32_t i = 0; i < 5; ++i) { sources.endFrame(kBack, false, kBack, false); }
    require(!sources.feeds(kScene), "An image that no longer goes into the picture qualified.");
    for (uint32_t i = 0; i < 20; ++i) { sources.endFrame(kBack, false, kBack, false); }
    require(sources.images() == 0, "Unused images were not forgotten.");
  }

  void testTooManySources() {
    PictureSources sources;
    uint32_t frame = 0;
    for (; frame < 12; ++frame) { sourceFrame(sources, frame); }
    for (uint64_t id = 100; id < 500; ++id) { sources.flow(kScene, id); }
    sourceFrame(sources, frame++);
    require(!sources.feeds(kScene), "Images that were not followed left the scene image qualified.");
  }
}

int main() {
  try {
    testSceneImageFeedsPicture();
    testSeenSourceStops();
    testSourceNeedsRayTracedPicture();
    testSourceIsForgotten();
    testTooManySources();
    testSceneDrawRunsWithoutRasterizer();
    testUsedDepthKeepsDepth();
    testOcclusionQueryKeepsSamples();
    testFullDraws();
    testFrameOrder();
    testCopyUsedElsewhere();
    testReadBeforeInjection();
    testUntracedReportedLate();
    testAlternatingPictures();
    testForgottenPicture();
    testCopyRules();
    testGlowFrameOrder();
    testGlowAfterInjectionIsRead();
    testCopyAfterInjectionHoldsRayTracedImage();
    testDerivedCopyRules();
    testTooManyCopies();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "test_capture_no_pixels: all passed" << std::endl;
  return 0;
}
