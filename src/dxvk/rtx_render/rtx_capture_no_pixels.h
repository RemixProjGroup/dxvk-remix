#pragma once

// Which captured draws can run without pixel work (rtx.worldSpaceCapture.captureWithoutPixels,
// documentation/WorldSpaceShaderCapture.md, "Captured draws without pixel work").
// Pure logic without runtime types, so it can be unit tested (tests/rtx/unit/test_capture_no_pixels.cpp).
//
// A ray traced draw whose vertex shader writes the vertex capture is still drawn as raster, so that the shader runs.
// Before the injection its colour goes into the image that the ray traced image then replaces in full, so its pixel work
// is wasted. Such a draw runs with the rasterizer off, or with its colour writes off when something needs its depth.

#include <cstdint>
#include <iterator>
#include <unordered_map>

namespace dxvk::no_pixels {

  // How a captured draw is drawn.
  enum class Mode : uint8_t {
    Full,       // as the game asked
    DepthOnly,  // colour writes off, depth and stencil as the game asked
    None        // rasterizer off: only the vertex shader runs
  };

  // Why a captured draw keeps its pixel work, or why it keeps its depth.
  enum class Reason : uint8_t {
    None,              // it runs without pixel work
    AfterInjection,    // its target holds the ray traced image already
    Probed,            // the material probe measures the draw
    OtherTargets,      // it writes a colour target besides the first, which the ray traced image does not replace
    NotRayTracedTarget,// its colour target did not take the ray traced image in each of the last frames, or was read before
    OcclusionQuery,    // an occlusion query counts its samples
    DepthUsed,         // it runs without colour, since something uses the depth or stencil it writes
    Count
  };

  inline const char* reasonName(Reason reason) {
    switch (reason) {
    case Reason::None:               return "without pixel work";
    case Reason::AfterInjection:     return "after the injection";
    case Reason::Probed:             return "measured by the material probe";
    case Reason::OtherTargets:       return "writes more than one colour target";
    case Reason::NotRayTracedTarget: return "its target is not the one the ray traced image replaced in the last frames";
    case Reason::OcclusionQuery:     return "inside an occlusion query";
    case Reason::DepthUsed:          return "colour off only, its depth is used";
    default:                         return "unknown";
    }
  }

  // What the caller knows about a captured draw.
  struct DrawFacts {
    bool afterInjection = false;
    bool probed = false;
    bool occlusionQuery = false;
    // It writes a colour target besides the first.
    bool otherTargets = false;
    // Its first colour target is the image the ray traced image replaces (SceneTarget::replaced).
    bool rayTracedTarget = false;
    // It writes depth or stencil.
    bool writesDepth = false;
    // Something uses the depth buffer's contents, as target_use::Tracker::depthUnusedBy tells.
    bool depthUsed = false;
  };

  struct Decision {
    Mode mode = Mode::Full;
    Reason reason = Reason::None;
  };

  inline Decision decide(const DrawFacts& facts) {
    if (facts.afterInjection) {
      return { Mode::Full, Reason::AfterInjection };
    }
    if (facts.probed) {
      return { Mode::Full, Reason::Probed };
    }
    if (facts.otherTargets) {
      return { Mode::Full, Reason::OtherTargets };
    }
    if (!facts.rayTracedTarget) {
      return { Mode::Full, Reason::NotRayTracedTarget };
    }
    // Samples that pass the depth and stencil tests are counted with colour writes off as well.
    if (facts.occlusionQuery) {
      return { Mode::DepthOnly, Reason::OcclusionQuery };
    }
    if (facts.writesDepth && facts.depthUsed) {
      return { Mode::DepthOnly, Reason::DepthUsed };
    }
    return { Mode::None, Reason::None };
  }

  // What read the picture's contents before the injection.
  enum class ReadKind : uint8_t {
    None,
    Draw,       // a draw sampled it and writes no colour target, or several
    Readback,   // the game read it back or locked it
    RayTraced,  // a ray traced material takes it
    CopyUsed,   // a copy of it was used by something other than a draw into the picture
    Count
  };

  inline const char* readKindName(ReadKind kind) {
    switch (kind) {
    case ReadKind::None:      return "nothing";
    case ReadKind::Draw:      return "a draw sampled it";
    case ReadKind::Readback:  return "read back or locked by the game";
    case ReadKind::RayTraced: return "a ray traced material takes it";
    case ReadKind::CopyUsed:  return "a copy of it was used";
    default:                  return "unknown";
    }
  }

  // The pictures the ray traced image replaces, by image. A game may draw its scene into one image every frame or take
  // turns between a few, so each image that took the ray traced image is followed on its own.
  // Images are named by an id that the caller keeps from being reused while it is held here.
  //
  // A picture qualifies when it took the ray traced image in each of the last Settings::steadyFrames frames it took it in,
  // the last time at most Settings::recentFrames frames ago, and nothing read it before the injection in those frames or
  // so far in this one. A read of the image this frame's injection went into, after the injection, reads the ray traced
  // image and is no read. A read of another known image is a read at any time.
  //
  // A game may copy the picture before the injection, by a copy or by a draw into another target that samples it, for
  // surfaces that show the scene behind them, such as water and glass, or for a glow it adds back into the picture. What is
  // made from a copy, by a further copy or by a draw into one other target that samples it, holds the game's picture too
  // (derive), so a glow made in a few steps from a copy and added back into the picture before the injection is no read.
  // A copy is a read only when something uses it other than draws into the picture before the injection, whose colour
  // is replaced, and other than making a further copy: a draw into the picture after the injection, a draw into several
  // targets or into the shown image, a ray traced material, a read-back (useCopy).
  //
  // Copies are followed across frames, since a game may use last frame's copy, until the image is overwritten in full by
  // something else (overwrite) or by a copy of the picture after the injection, which holds the ray traced image.
  //
  // Whether a frame was ray traced is known one or two frames late, from the render thread. The caller passes the number
  // of injections that were not ray traced so far: when it grows, every picture starts again.
  class SceneTarget {
  public:
    struct Settings {
      uint32_t steadyFrames = 8;
      uint32_t recentFrames = 4;
      // Images that took no ray traced image for this many frames are forgotten.
      uint32_t forgetFrames = 16;
    };

    SceneTarget() : m_settings() { }
    explicit SceneTarget(const Settings& settings) : m_settings(settings) { }

    // Something reads the image's contents.
    void read(uint64_t id, ReadKind kind) {
      const auto found = m_images.find(id);
      if (found == m_images.end() || (id == m_injected && m_injectedThisFrame)) {
        return;
      }
      found->second.read = true;
      m_lastRead = kind;
      m_lastReadFrame = m_frame;
    }

    // The image's contents go into the image dest.
    void copy(uint64_t id, uint64_t dest) {
      if (dest == 0 || dest == id || !known(id) || known(dest)) {
        return;
      }
      // After the injection the picture holds the ray traced image, so dest holds no copy of the game's picture any more.
      if (id == m_injected && m_injectedThisFrame) {
        m_copies.erase(dest);
        return;
      }
      addCopy(dest, id);
    }

    // What the copy id holds goes into the image dest, by a further copy or by a draw into dest that samples it.
    void derive(uint64_t id, uint64_t dest) {
      const auto found = m_copies.find(id);
      if (found == m_copies.end() || dest == 0 || dest == id || known(dest)) {
        return;
      }
      addCopy(dest, found->second);
    }

    // The image was overwritten in full by something that holds no copy of a picture, such as a clear.
    void overwrite(uint64_t id) {
      m_copies.erase(id);
    }

    // True when id holds a copy of a picture, or something made from one.
    bool isCopy(uint64_t id) const {
      return id != 0 && m_copies.count(id) != 0;
    }

    // Something other than a draw into a picture uses the copy id.
    void useCopy(uint64_t id) {
      const auto found = m_copies.find(id);
      if (found == m_copies.end()) {
        return;
      }
      const auto image = m_images.find(found->second);
      if (image != m_images.end()) {
        image->second.read = true;
        m_lastRead = ReadKind::CopyUsed;
        m_lastReadFrame = m_frame;
      }
    }

    // The ray traced image goes into the image now. Called at most once per frame, 0 is ignored.
    void inject(uint64_t id) {
      if (id == 0 || m_injectedThisFrame) {
        return;
      }
      m_injected = id;
      m_injectedThisFrame = true;
      m_images.try_emplace(id);
    }

    bool injectedThisFrame() const {
      return m_injectedThisFrame;
    }

    // True when injections that were not ray traced were counted since the last frame ended.
    bool untracedSince(uint64_t untracedInjections) const {
      return untracedInjections != m_untracedSeen;
    }

    // Ends a frame. untracedInjections counts the injections so far that did not ray trace, which left the game's own
    // picture, as the render thread reports them.
    void endFrame(uint64_t untracedInjections) {
      const bool untraced = untracedInjections != m_untracedSeen;
      m_untracedSeen = untracedInjections;
      for (auto it = m_images.begin(); it != m_images.end();) {
        Image& image = it->second;
        if (untraced || image.read) {
          image.steady = 0;
        } else if (m_injectedThisFrame && it->first == m_injected) {
          ++image.steady;
        }
        if (m_injectedThisFrame && it->first == m_injected) {
          image.lastInjected = m_frame;
        }
        image.read = false;
        if (m_frame - image.lastInjected > m_settings.forgetFrames) {
          it = m_images.erase(it);
        } else {
          ++it;
        }
      }
      m_injectedThisFrame = false;
      // Copies of forgotten pictures are forgotten too.
      for (auto it = m_copies.begin(); it != m_copies.end();) {
        it = m_images.count(it->second) != 0 ? std::next(it) : m_copies.erase(it);
      }
      ++m_frame;
    }

    // True when the colour a draw writes into the image now is replaced by the ray traced image before anything sees it.
    bool replaced(uint64_t id) const {
      const auto found = m_images.find(id);
      if (found == m_images.end() || (id == m_injected && m_injectedThisFrame)) {
        return false;
      }
      const Image& image = found->second;
      return !image.read && image.steady >= m_settings.steadyFrames && m_frame - image.lastInjected <= m_settings.recentFrames;
    }

    // True when the image took the ray traced image in one of the last frames.
    bool known(uint64_t id) const {
      return id != 0 && m_images.count(id) != 0;
    }

    // For logs: the image the last injection went into, and its frames in a row.
    uint64_t lastInjected() const {
      return m_injected;
    }

    uint32_t steady(uint64_t id) const {
      const auto found = m_images.find(id);
      return found != m_images.end() ? found->second.steady : 0;
    }

    bool readThisFrame(uint64_t id) const {
      const auto found = m_images.find(id);
      return found != m_images.end() && found->second.read;
    }

    uint32_t steadyFrames() const {
      return m_settings.steadyFrames;
    }

    size_t images() const {
      return m_images.size();
    }

    size_t copies() const {
      return m_copies.size();
    }

    // The last read and how many frames ago it was. ReadKind::None when there was none.
    ReadKind lastRead(uint32_t& framesAgo) const {
      framesAgo = m_frame - m_lastReadFrame;
      return m_lastRead;
    }

    void reset() {
      m_images.clear();
      m_copies.clear();
      m_injected = 0;
      m_injectedThisFrame = false;
      m_lastRead = ReadKind::None;
    }

  private:
    // At most this many copies are followed. A copy past it is not followed, so it counts as a read of its picture at
    // once. That only happens with a game that makes many images from the picture.
    static constexpr size_t kMaxCopies = 64;

    void addCopy(uint64_t dest, uint64_t picture) {
      if (m_copies.size() >= kMaxCopies && m_copies.count(dest) == 0) {
        const auto image = m_images.find(picture);
        if (image != m_images.end()) {
          image->second.read = true;
          m_lastRead = ReadKind::CopyUsed;
          m_lastReadFrame = m_frame;
        }
        return;
      }
      m_copies[dest] = picture;
    }

    struct Image {
      uint32_t steady = 0;        // frames in a row it took the ray traced image without being read first
      uint32_t lastInjected = 0;  // the frame it last took the ray traced image in
      bool read = false;          // it was read this frame
    };

    Settings m_settings;
    std::unordered_map<uint64_t, Image> m_images;
    std::unordered_map<uint64_t, uint64_t> m_copies;  // copy, or an image made from one -> the picture it holds
    uint64_t m_injected = 0;
    bool m_injectedThisFrame = false;
    uint64_t m_untracedSeen = 0;
    uint32_t m_frame = 0;
    ReadKind m_lastRead = ReadKind::None;
    uint32_t m_lastReadFrame = 0;
  };

  // Images that only feed a picture. A game may draw its scene into an image of its own and bring it into the picture with
  // full-screen passes before the injection, some of them through further images such as a glow or a measured brightness.
  // What is drawn into such an image is replaced as well, although the ray traced image never goes into it.
  //
  // Every use of an image is a flow, into the one image it goes into, or something else that ends its case for a while: a
  // ray traced material, a read-back, a draw into several targets, the picture after the injection, or being shown. An
  // image feeds a picture while, for Settings::steadyFrames frames in a row, its flows ended in the picture that took the
  // ray traced image and in no such use, also through other images and also when those kept its contents for a few frames.
  class PictureSources {
  public:
    struct Settings {
      uint32_t steadyFrames = 8;
      // A flow can carry a later use back for this many frames, since an image may be used frames after it was written.
      uint32_t keepFrames = 16;
      // A flow leads to the picture for this many frames after it was last seen.
      uint32_t recentFrames = 4;
    };

    PictureSources() : m_settings() { }
    explicit PictureSources(const Settings& settings) : m_settings(settings) { }

    // The contents of id go into dest and nowhere else, by a copy or by a draw whose one colour target is dest.
    void flow(uint64_t id, uint64_t dest) {
      if (id == 0 || dest == 0) {
        see(id);
        return;
      }
      if (id == dest) {
        return;
      }
      if (Node* pNode = node(id)) {
        pNode->flows[dest] = m_frame;
        // dest is known from here on, so that being shown or read back later is not missed.
        node(dest);
      }
    }

    // Something uses the contents of id that the ray traced image does not replace.
    void see(uint64_t id) {
      if (Node* pNode = node(id)) {
        pNode->seen = true;
      }
    }

    // Ends a frame. picture is the image the ray traced image went into, 0 for none, and pictureRead whether something
    // read it before. presented is the image shown. untraced: an injection was not ray traced, so the game's own picture
    // was shown.
    void endFrame(uint64_t picture, bool pictureRead, uint64_t presented, bool untraced) {
      // The picture shows the ray traced image from the injection on. Any other image shown shows its own contents.
      if (presented != picture) {
        see(presented);
      }
      for (auto it = m_nodes.begin(); it != m_nodes.end();) {
        auto& flows = it->second.flows;
        for (auto flow = flows.begin(); flow != flows.end();) {
          flow = m_frame - flow->second > m_settings.keepFrames ? flows.erase(flow) : std::next(flow);
        }
        it = m_frame - it->second.lastUsed > m_settings.keepFrames ? m_nodes.erase(it) : std::next(it);
      }
      // What a seen image was made from is seen, and what goes into the picture before the injection is not.
      const bool pictureSeen = untraced || pictureRead;
      for (bool changed = true; changed;) {
        changed = false;
        for (auto& [id, node] : m_nodes) {
          if (node.seen || id == picture) {
            continue;
          }
          for (const auto& [dest, frame] : node.flows) {
            const auto next = m_nodes.find(dest);
            if (dest == picture ? pictureSeen : next != m_nodes.end() && next->second.seen) {
              node.seen = true;
              changed = true;
              break;
            }
          }
        }
      }
      // The images that lead to the picture, by one or more recent flows.
      for (auto& [id, node] : m_nodes) {
        node.leads = false;
      }
      for (bool changed = true; changed;) {
        changed = false;
        for (auto& [id, node] : m_nodes) {
          if (node.leads || id == picture) {
            continue;
          }
          for (const auto& [dest, frame] : node.flows) {
            const auto next = m_nodes.find(dest);
            if (m_frame - frame <= m_settings.recentFrames && (dest == picture || (next != m_nodes.end() && next->second.leads))) {
              node.leads = true;
              changed = true;
              break;
            }
          }
        }
      }
      for (auto& [id, node] : m_nodes) {
        node.steady = node.seen || untraced || id == picture ? 0 : node.steady + 1;
        node.seen = false;
      }
      m_full = false;
      ++m_frame;
    }

    // True when what a draw puts into the image now is seen only through a picture that the ray traced image replaces.
    bool feeds(uint64_t id) const {
      const auto found = m_nodes.find(id);
      return found != m_nodes.end() && !found->second.seen && found->second.leads && found->second.steady >= m_settings.steadyFrames;
    }

    bool known(uint64_t id) const {
      return id != 0 && m_nodes.count(id) != 0;
    }

    size_t images() const {
      return m_nodes.size();
    }

    // For logs: how many images feed the picture.
    size_t feeding() const {
      size_t count = 0;
      for (const auto& [id, node] : m_nodes) {
        count += feeds(id) ? 1 : 0;
      }
      return count;
    }

    void reset() {
      m_nodes.clear();
      m_full = false;
    }

  private:
    // A game that uses more images than this in a few frames gets no answer while it does.
    static constexpr size_t kMaxImages = 256;

    struct Node {
      std::unordered_map<uint64_t, uint32_t> flows;  // the images it went into, and the frame it last did
      uint32_t steady = 0;    // frames in a row nothing else saw it
      uint32_t lastUsed = 0;
      bool leads = false;     // its flows led to the picture at the end of the last frame
      bool seen = false;      // used in this frame by something that is not replaced
    };

    Node* node(uint64_t id) {
      if (id == 0) {
        return nullptr;
      }
      auto found = m_nodes.find(id);
      if (found == m_nodes.end()) {
        if (m_nodes.size() >= kMaxImages) {
          // An image that is not followed could be seen, so nothing counts as unseen in this frame.
          if (!m_full) {
            m_full = true;
            for (auto& [other, node] : m_nodes) {
              node.seen = true;
            }
          }
          return nullptr;
        }
        found = m_nodes.try_emplace(id).first;
      }
      found->second.lastUsed = m_frame;
      return &found->second;
    }

    Settings m_settings;
    std::unordered_map<uint64_t, Node> m_nodes;
    uint32_t m_frame = 0;
    bool m_full = false;
  };
}
