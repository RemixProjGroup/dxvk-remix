#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <utility>
#include <vector>

namespace dxvk {

  // Follows the picture a game draws its scene into, for rtx.worldSpaceCapture.gameScreenEffects. The ray traced image
  // goes into that picture before the game's own full-screen passes read it, and what the game draws over a picture it
  // saved, as behind a menu, is no scene. See documentation/WorldSpaceShaderCapture.md, "The game's own screen effects".
  // Targets and passes are named by ids that the caller never reuses. 0 names none.
  class ScenePicture {
  public:
    // A depth-tested draw goes into a target of the screen's size.
    // Returns true when that target is the picture to follow. The picture of the last frame stays the one while the game
    // draws into it, whatever other targets it draws with a depth test.
    bool sceneDrawn(uint64_t target) {
      m_sceneDrawn = true;
      m_objectDrawn = m_objectDrawn || (m_broughtBack && target == m_scene);
      if (m_scene == 0 || m_scene != m_lastInjected) {
        m_scene = target;
      }
      return m_scene == target;
    }

    // A depth-tested draw goes straight to the screen.
    void sceneDrawnToScreen() {
      m_sceneDrawn = true;
    }

    // The ray traced image goes into the picture. pass is the full-screen pass that reads it next, or 0 when something
    // that always follows the scene does, such as the pass that brings it to the screen.
    void injected(uint64_t pass) {
      m_samePicture = m_scene != 0 && m_scene == m_lastInjected;
      m_injected = m_scene;
      m_lastInjected = m_scene;
      m_pass = pass;
      m_injectedPass = pass;
    }

    // True while a pass brought the image in and nothing after it says yet whether the scene was finished.
    bool passInQuestion() const {
      return m_pass != 0;
    }

    // A scene draw goes into the injected picture, so the pass that ended the scene came too early, as one that copies
    // the picture for a surface that bends what is behind it.
    // Returns true when that is new. The pass ends no scene from then on.
    bool sceneDrawnAfterInjection(uint64_t target) {
      const uint64_t pass = target == m_injected ? m_pass : 0;
      m_pass = 0;
      return pass != 0 && m_earlyPasses.insert(pass).second;
    }

    bool isEarlyPass(uint64_t pass) const {
      return m_earlyPasses.count(pass) != 0 || isLivePass(pass);
    }

    // The game draws a pass that brings no image in, since the scene goes on after it.
    void passedEarly(uint64_t pass) {
      m_livePassDrawn = m_livePassDrawn || isLivePass(pass);
    }

    // With rtx.worldSpaceCapture.objectsOverLivePicture. Off, objects over any saved picture stay the game's own drawing.
    void followLivePictures(bool follow) {
      m_followLive = follow;
    }

    // The game brought a picture of this frame's scene back, and the objects it draws over that belong to the scene.
    bool objectsInScene() const {
      return m_broughtBack;
    }

    // A part of such an object goes into the scene's picture. part names its mesh and texture.
    void objectPartDrawn(uint64_t part) {
      m_objectParts.insert(part);
    }

    // Games draw the object again on the screen after their effects. A part that only comes then, such as the text on a
    // device's screen, is not in the ray traced image.
    bool isNewObjectPart(uint64_t part) const {
      return m_broughtBack && m_objectParts.count(part) == 0;
    }

    // A depth-tested draw goes over a saved picture. Two frames in a row with one over a picture of their own scene
    // show that the game draws the scene anew behind it, where a menu that saves the picture once has a single one.
    // Returns true when that is new.
    bool objectDrawnOverPicture(uint64_t target) {
      if (!m_followLive || m_objectDrawn || !m_overOwnScene || target != m_over || m_injectedPass == 0) {
        return false;
      }
      m_objectDrawn = true;
      return m_livePass == m_injectedPass && m_liveFrames + 1 == kLiveFrames;
    }

    // A full-screen pass covered the target with a rendered picture. Before the scene that picture is from an earlier
    // frame. Over the injected picture it is one the game made from it.
    // Returns true when it brings back a picture of this frame's scene that has no ray traced image yet: that image
    // replaces it once the objects over it are drawn.
    bool covered(uint64_t target) {
      if (m_livePassDrawn && target == m_scene) {
        m_broughtBack = true;
        return true;
      }
      if (m_over == 0 && (!m_sceneDrawn || (m_injected != 0 && target == m_injected))) {
        m_over = target;
        m_overOwnScene = m_sceneDrawn;
      }
      return false;
    }

    // The game cleared the target in full, which takes away what covered it. Scene draws that follow are for another
    // picture, so they say nothing about the pass that ended this one.
    void cleared(uint64_t target) {
      if (m_over == target) {
        m_over = 0;
      }
      if (m_injected == target) {
        m_pass = 0;
      }
    }

    // A full-screen pass reads the scene at positions that the contents of target shift, as for the shimmer of an
    // invisible person or of hot air. Returns true when that is new.
    bool shiftsScene(uint64_t target) {
      return target != 0 && target != m_scene && m_offsetPictures.insert(target).second;
    }

    // The target holds such offsets, so what the game draws into it is no scene. A game can reuse a target for its scene,
    // so this only holds once the frame's scene has gone into another one.
    bool holdsOffsets(uint64_t target) const {
      return m_scene != 0 && target != m_scene && m_offsetPictures.count(target) != 0;
    }

    // True when partDrawn wants to hear of a draw into target: one beside the known picture, or one into that picture
    // while another one holds parts to look for.
    bool wantsPart(uint64_t target) const {
      if (m_lastInjected == 0 || target == 0) {
        return false;
      }
      if (target == m_lastInjected) {
        return !m_beside.empty();
      }
      const auto beside = findBeside(target);
      return beside == m_beside.end() || !beside->full;
    }

    // A draw of an object goes into a target of the screen's size, with or without a depth test and whichever channels it
    // writes. part names its mesh and texture.
    void partDrawn(uint64_t target, uint64_t part) {
      if (target == m_lastInjected) {
        for (Beside& beside : m_beside) {
          beside.shared += beside.parts.erase(part);
        }
        return;
      }
      auto beside = findBeside(target);
      if (beside == m_beside.end()) {
        beside = m_beside.emplace(m_beside.end());
        beside->target = target;
      }
      beside->drawn += beside->parts.insert(part).second ? 1 : 0;
      if (beside->drawn > kMaxParts) {
        beside->full = true;
        beside->parts.clear();
      }
    }

    // True once the ray traced image is in while another target holds parts, so passes that read it are of interest.
    bool wantsReads() const {
      return m_samePicture && m_injected != 0 && !m_beside.empty();
    }

    // A full-screen pass after the scene reads target. When most of the parts in there are in the scene as well, the game
    // drew those objects a second time for its pass, as to mark a person with a coloured outline.
    // Returns true when that was not so in the last frame.
    bool readAfterScene(uint64_t target) {
      const auto beside = findBeside(target);
      if (!wantsReads() || beside == m_beside.end() || beside->full || beside->shared * 2 <= beside->drawn) {
        return false;
      }
      if (std::find(m_nextSecondDrawings.begin(), m_nextSecondDrawings.end(), target) == m_nextSecondDrawings.end()) {
        m_nextSecondDrawings.push_back(target);
      }
      return !holdsSecondDrawing(target);
    }

    // How many parts this frame drew into a target beside the picture, and how many of them the scene has as well.
    std::pair<size_t, size_t> partsBeside(uint64_t target) const {
      const auto beside = findBeside(target);
      return beside == m_beside.end() ? std::pair<size_t, size_t>() : std::pair<size_t, size_t>(beside->drawn, beside->shared);
    }

    // The last frame's target held objects that the scene has as well, so what the game draws into it is no scene. This
    // only looks one frame back, since a game can reuse the target for its scene.
    bool holdsSecondDrawing(uint64_t target) const {
      return target != m_lastInjected &&
             std::find(m_secondDrawings.begin(), m_secondDrawings.end(), target) != m_secondDrawings.end();
    }

    // The game goes on to draw over a saved picture for the rest of the frame.
    bool overSavedPicture() const {
      return m_over != 0;
    }

    void endFrame() {
      const uint64_t livePass = !m_objectDrawn ? 0 : m_livePassDrawn ? m_livePass : m_injectedPass;
      m_liveFrames = livePass == 0 ? 0 : livePass != m_livePass ? 1 : m_liveFrames < kLiveFrames ? m_liveFrames + 1 : kLiveFrames;
      m_livePass = livePass;
      m_scene = 0;
      m_injected = 0;
      m_pass = 0;
      m_injectedPass = 0;
      m_over = 0;
      m_overOwnScene = false;
      m_livePassDrawn = false;
      m_broughtBack = false;
      m_objectParts.clear();
      m_objectDrawn = false;
      m_sceneDrawn = false;
      m_samePicture = false;
      m_beside.clear();
      m_secondDrawings.swap(m_nextSecondDrawings);
      m_nextSecondDrawings.clear();
    }

  private:
    static constexpr uint32_t kLiveFrames = 2;
    // A target with more parts than this is a buffer of the whole scene.
    static constexpr size_t kMaxParts = 512;

    // A target beside the known picture that objects are drawn into in this frame.
    struct Beside {
      uint64_t target = 0;
      // The parts drawn into it that the scene has not shown yet.
      std::unordered_set<uint64_t> parts;
      size_t drawn = 0;
      size_t shared = 0;
      bool full = false;
    };

    std::vector<Beside>::iterator findBeside(uint64_t target) {
      return std::find_if(m_beside.begin(), m_beside.end(), [target](const Beside& beside) { return beside.target == target; });
    }

    std::vector<Beside>::const_iterator findBeside(uint64_t target) const {
      return std::find_if(m_beside.begin(), m_beside.end(), [target](const Beside& beside) { return beside.target == target; });
    }

    // The pass that makes the picture behind an object that the game draws over its live scene.
    bool isLivePass(uint64_t pass) const {
      return m_followLive && pass != 0 && pass == m_livePass && m_liveFrames >= kLiveFrames;
    }

    uint64_t m_scene = 0;
    uint64_t m_lastInjected = 0;
    uint64_t m_injected = 0;
    uint64_t m_pass = 0;
    uint64_t m_injectedPass = 0;
    uint64_t m_over = 0;
    bool m_overOwnScene = false;
    bool m_sceneDrawn = false;
    // The pass of the last frames after which an object was drawn over a picture of the frame's own scene, and in how
    // many frames in a row.
    uint64_t m_livePass = 0;
    uint32_t m_liveFrames = 0;
    bool m_followLive = false;
    bool m_livePassDrawn = false;
    bool m_broughtBack = false;
    bool m_objectDrawn = false;
    // The parts of the object drawn into the scene's picture in this frame.
    std::unordered_set<uint64_t> m_objectParts;
    std::unordered_set<uint64_t> m_earlyPasses;
    std::unordered_set<uint64_t> m_offsetPictures;
    // The image went into the same picture as in the last frame.
    bool m_samePicture = false;
    std::vector<Beside> m_beside;
    // The targets that held a second drawing of the scene's objects in the last frame, and in this one.
    std::vector<uint64_t> m_secondDrawings;
    std::vector<uint64_t> m_nextSecondDrawings;
  };

}
