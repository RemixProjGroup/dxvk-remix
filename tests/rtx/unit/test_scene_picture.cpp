// Which picture takes the ray traced image, and when the game draws over a picture it saved (d3d9_scene_picture.h), for
// rtx.worldSpaceCapture.gameScreenEffects.

#include <iostream>
#include <stdexcept>
#include <string>

#include "../../../src/d3d9/d3d9_scene_picture.h"

namespace {
  using dxvk::ScenePicture;

  constexpr uint64_t kScene = 1;
  constexpr uint64_t kSaved = 2;
  constexpr uint64_t kOther = 3;
  constexpr uint64_t kScreen = 4;
  constexpr uint64_t kPass = 100;

  void require(bool condition, const std::string& message) {
    if (!condition) {
      throw std::runtime_error(message);
    }
  }

  void playFrame(ScenePicture& picture) {
    picture.sceneDrawn(kScene);
    picture.injected(0);
    picture.endFrame();
  }

  void testWhichPicture() {
    ScenePicture picture;
    require(picture.sceneDrawn(kOther), "the first target of a frame is the picture");
    require(picture.sceneDrawn(kScene), "a later target takes over while no picture is known");
    picture.injected(0);
    picture.endFrame();
    require(picture.sceneDrawn(kOther), "another target is the picture until the known one is drawn into");
    require(picture.sceneDrawn(kScene), "the known picture takes over");
    require(!picture.sceneDrawn(kOther), "another target does not take over from the known picture");
    require(picture.sceneDrawn(kScene), "the known picture stays the picture");
  }

  // The frame that opens a menu: the scene, its picture saved, the saved picture back over the scene, then the object.
  void testMenuOpens() {
    ScenePicture picture;
    playFrame(picture);
    picture.sceneDrawn(kScene);
    picture.injected(kPass);
    picture.covered(kSaved);
    require(!picture.overSavedPicture(), "an effect that draws the picture into another target is no menu");
    picture.cleared(kScene);
    picture.covered(kScene);
    require(picture.overSavedPicture(), "a picture over the injected one is a saved picture");
    picture.endFrame();
    require(!picture.overSavedPicture(), "the next frame starts over");
    require(!picture.isEarlyPass(kPass), "the pass that saved the picture still ends the scene");
  }

  // The later frames of a menu show the saved picture first and draw no scene.
  void testMenuStays() {
    ScenePicture picture;
    playFrame(picture);
    picture.covered(kScene);
    require(picture.overSavedPicture(), "a picture before any scene draw is a saved one");
    picture.cleared(kOther);
    require(picture.overSavedPicture(), "a clear of another target changes nothing");
    picture.cleared(kScene);
    require(!picture.overSavedPicture(), "a clear takes the picture away");
    picture.sceneDrawn(kScene);
    picture.covered(kScene);
    require(!picture.overSavedPicture(), "a pass over the scene before the injection is an effect");
    picture.endFrame();
    picture.covered(kScreen);
    require(picture.overSavedPicture(), "a menu without an object shows the picture on the screen at once");
    picture.endFrame();
    picture.sceneDrawnToScreen();
    picture.covered(kScreen);
    require(!picture.overSavedPicture(), "a scene drawn to the screen counts as a scene");
  }

  void testEarlyPass() {
    ScenePicture picture;
    picture.sceneDrawn(kScene);
    require(!picture.passInQuestion(), "no pass is in question before the image is in");
    picture.injected(kPass);
    require(picture.passInQuestion(), "the pass is in question until the frame shows more");
    require(!picture.sceneDrawnAfterInjection(kOther), "a draw into another target says nothing about the pass");
    picture.endFrame();
    picture.sceneDrawn(kScene);
    picture.injected(kPass);
    require(picture.sceneDrawnAfterInjection(kScene), "a scene draw after the pass shows that it came too early");
    require(!picture.passInQuestion(), "one scene draw answers the question");
    require(!picture.sceneDrawnAfterInjection(kScene), "only the first such draw is news");
    require(picture.isEarlyPass(kPass), "the pass ends no scene any more");
    picture.endFrame();
    require(picture.isEarlyPass(kPass), "also not in later frames");

    picture.sceneDrawn(kScene);
    picture.injected(kPass + 1);
    picture.cleared(kScene);
    require(!picture.sceneDrawnAfterInjection(kScene), "a scene drawn after a clear is another picture");
    require(!picture.isEarlyPass(kPass + 1), "so the pass still ends the scene");
    picture.endFrame();

    picture.sceneDrawn(kScene);
    picture.injected(0);
    require(!picture.passInQuestion(), "what brings the picture to the screen is not in question");
    require(!picture.sceneDrawnAfterInjection(kScene), "what brings the picture to the screen is never too early");
  }

  // One frame of a game that draws its scene, saves the picture, brings it back and draws an object over it. Returns
  // true when the object counts as part of the scene.
  bool playObjectFrame(ScenePicture& picture, bool scene = true) {
    if (scene) {
      picture.sceneDrawn(kScene);
      if (picture.isEarlyPass(kPass)) {
        picture.passedEarly(kPass);
      } else {
        picture.injected(kPass);
      }
      picture.covered(kSaved);
    }
    picture.cleared(kScene);
    const bool broughtBack = picture.covered(kScene);
    require(broughtBack == picture.objectsInScene(), "the picture that comes back says whether the object is in the scene");
    if (picture.overSavedPicture()) {
      require(!broughtBack, "a picture is live or saved, not both");
      picture.objectDrawnOverPicture(kScene);
      picture.endFrame();
      return false;
    }
    require(broughtBack, "the object is over a saved picture or in the scene");
    picture.sceneDrawn(kScene);
    picture.injected(0);
    require(!picture.covered(kScreen), "the pass that brings the finished picture to the screen brings nothing back");
    require(!picture.overSavedPicture(), "and it is no saved picture");
    picture.endFrame();
    return true;
  }

  void testObjectOverLivePicture() {
    ScenePicture picture;
    playFrame(picture);
    for (uint32_t frame = 0; frame < 4; ++frame) {
      require(!playObjectFrame(picture), "without the option the object stays the game's own drawing");
    }

    picture.followLivePictures(true);
    playFrame(picture);
    require(!playObjectFrame(picture), "one frame can be a menu that opens");
    require(!playObjectFrame(picture, false), "a menu over one saved picture draws no scene");
    require(!playObjectFrame(picture), "so the count starts over");
    require(!playObjectFrame(picture), "the second frame in a row shows a live picture");
    for (uint32_t frame = 0; frame < 4; ++frame) {
      require(playObjectFrame(picture), "from then on the object is in the scene");
    }

    // The object is put away: the pass still counts as early once, and the scene ends at the screen.
    picture.sceneDrawn(kScene);
    require(picture.isEarlyPass(kPass), "the frame does not know yet that the object is gone");
    picture.passedEarly(kPass);
    picture.injected(0);
    picture.endFrame();
    require(!picture.isEarlyPass(kPass), "the next picture takes the image again");
    require(!playObjectFrame(picture), "and an object has to show again that it is over a live picture");

    playObjectFrame(picture);
    require(picture.isEarlyPass(kPass), "the object is in the scene again");
    picture.followLivePictures(false);
    require(!picture.isEarlyPass(kPass), "the option off ends that at once");
  }

  void testObjectParts() {
    ScenePicture picture;
    require(!picture.isNewObjectPart(7), "without an object nothing is a part of one");
    picture.followLivePictures(true);
    playFrame(picture);
    while (!picture.isEarlyPass(kPass)) {
      playObjectFrame(picture);
    }
    picture.sceneDrawn(kScene);
    picture.passedEarly(kPass);
    picture.covered(kScene);
    require(picture.objectsInScene(), "the object goes into the scene");
    picture.objectPartDrawn(7);
    picture.injected(0);
    require(!picture.isNewObjectPart(7), "a part the ray traced image shows is not new when it is drawn again");
    require(picture.isNewObjectPart(8), "one that only comes after the game's effects is");
    picture.endFrame();
    require(!picture.isNewObjectPart(8), "the next frame starts without an object");
  }

  void testPictureWithoutObject() {
    ScenePicture picture;
    picture.followLivePictures(true);
    playFrame(picture);
    for (uint32_t frame = 0; frame < 4; ++frame) {
      picture.sceneDrawn(kScene);
      picture.injected(kPass);
      picture.cleared(kScene);
      picture.covered(kScene);
      require(!picture.objectDrawnOverPicture(kOther), "an object in another target is not over the picture");
      picture.endFrame();
      require(!picture.isEarlyPass(kPass), "a live picture without an object keeps the image in the picture");
    }
  }

  void testOffsetPicture() {
    ScenePicture picture;
    playFrame(picture);
    picture.sceneDrawn(kScene);
    picture.sceneDrawn(kOther);
    require(!picture.holdsOffsets(kOther), "nothing says yet what the other target holds");
    require(!picture.shiftsScene(kScene), "the picture does not shift itself");
    require(picture.shiftsScene(kOther), "a target whose texels shift the scene is found");
    require(!picture.shiftsScene(kOther), "and is not new after that");
    require(picture.holdsOffsets(kOther), "what goes into it is no scene");
    picture.injected(kPass);
    picture.endFrame();

    require(!picture.holdsOffsets(kOther), "a frame can start with its scene in that target");
    picture.sceneDrawn(kScene);
    require(picture.holdsOffsets(kOther), "once the scene is in the picture the other target holds offsets again");
    require(!picture.holdsOffsets(kSaved), "a target that shifts nothing is not affected");
    picture.injected(kPass);
    picture.endFrame();
  }

  void drawPart(ScenePicture& picture, uint64_t target, uint64_t part) {
    if (picture.wantsPart(target)) {
      picture.partDrawn(target, part);
    }
  }

  // A frame that draws parts 1 to 3 into kOther, then parts firstInScene to 6 into the scene, and reads kOther at the end.
  bool playMarkedFrame(ScenePicture& picture, uint64_t firstInScene) {
    for (uint64_t part = 1; part <= 3; ++part) {
      drawPart(picture, kOther, part);
      // The game lays the depth down first.
      drawPart(picture, kOther, part);
    }
    for (uint64_t part = firstInScene; part <= 6; ++part) {
      picture.sceneDrawn(kScene);
      drawPart(picture, kScene, part);
      drawPart(picture, kScene, part);
    }
    require(!picture.readAfterScene(kOther), "a pass before the image is in says nothing");
    picture.injected(kPass);
    const bool found = picture.readAfterScene(kOther);
    picture.readAfterScene(kOther);
    require(!picture.readAfterScene(kScene), "the scene's picture is no second drawing of itself");
    require(!picture.readAfterScene(kSaved), "nor is a target without objects");
    picture.endFrame();
    return found;
  }

  void testSecondDrawing() {
    ScenePicture picture;
    require(!playMarkedFrame(picture, 1), "nothing is known before the image went into the picture once");
    require(playMarkedFrame(picture, 1), "objects that the scene has as well are found");
    require(picture.holdsSecondDrawing(kOther), "what goes into that target is no scene in the next frame");
    require(!playMarkedFrame(picture, 1), "and it is not new after that");
    require(picture.holdsSecondDrawing(kOther), "it stays so while the game goes on");
    playFrame(picture);
    require(!picture.holdsSecondDrawing(kOther), "a frame without the pass ends it");
    require(playMarkedFrame(picture, 2), "one object that only the target has does not matter");
    playFrame(picture);
    require(!playMarkedFrame(picture, 3), "a target whose objects are mostly missing in the scene is no second drawing");
    require(!picture.holdsSecondDrawing(kOther), "so it stays a part of the scene");
  }

  void testSecondDrawingOfEverything() {
    ScenePicture picture;
    playFrame(picture);
    constexpr uint64_t kParts = 1000;
    for (uint64_t part = 1; part <= kParts; ++part) {
      drawPart(picture, kOther, part);
    }
    require(!picture.wantsPart(kOther), "a target with the whole scene in it is not followed any further");
    for (uint64_t part = 1; part <= kParts; ++part) {
      picture.sceneDrawn(kScene);
      drawPart(picture, kScene, part);
    }
    picture.injected(kPass);
    require(!picture.readAfterScene(kOther), "and it is no second drawing of single objects");
    require(picture.partsBeside(kScene).first == 0, "the picture itself is not beside the scene");
    picture.endFrame();
  }

  void testSceneMovesIntoMarkedTarget() {
    ScenePicture picture;
    playFrame(picture);
    playMarkedFrame(picture, 1);
    require(picture.holdsSecondDrawing(kOther), "the target holds a second drawing");
    picture.sceneDrawn(kOther);
    picture.injected(kPass);
    require(!picture.holdsSecondDrawing(kOther), "the picture that took the image never does");
    picture.endFrame();
    require(!picture.holdsSecondDrawing(kOther), "nor in the frame after");
  }
}

int main() {
  try {
    testWhichPicture();
    testMenuOpens();
    testMenuStays();
    testEarlyPass();
    testObjectOverLivePicture();
    testObjectParts();
    testPictureWithoutObject();
    testOffsetPicture();
    testSecondDrawing();
    testSecondDrawingOfEverything();
    testSceneMovesIntoMarkedTarget();
  } catch (const std::exception& e) {
    std::cerr << "FAILED: " << e.what() << std::endl;
    return 1;
  }
  std::cout << "All scene picture tests passed." << std::endl;
  return 0;
}
