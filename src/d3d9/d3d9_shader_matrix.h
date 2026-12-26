#pragma once

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "../util/util_fast_cache.h"
#include "../util/util_matrix.h"
#include "d3d9_capture_tag.h"

namespace dxvk {
  struct ShaderCameraPose {
    Matrix4 worldToView;
    Matrix4 viewToProjection;
    uint32_t draws = 0;
  };

  struct ShaderCameraReference {
    ShaderCameraPose camera;
    bool resolved = false;
    bool current = false;
    bool committed = false;

    // Rejected draws leave the reference provisional. The first accepted capture commits it for the frame.
    // A candidate from an unknown source is accepted within reach world units of the previous camera's position and
    // with its forward axis within minFacing (a cosine) of the previous one's.
    // Why the last candidate was not taken.
    enum class Rejection : uint8_t { None, NoCandidate, AlreadyCurrent, Projection, Distance, Turn };
    Rejection rejection = Rejection::None;
    bool resolve(const ShaderCameraPose* pCandidate, const ShaderCameraPose& previous, bool knownSource,
                 float reach = 1.f, float minFacing = 0.99f);
    void commit() { committed = resolved && current; }
  };

  struct ShaderCameraStatistics {
    struct Vote {
      Matrix4 matrix;
      uint64_t shader = 0;
      uint32_t draws = 0;
      bool multipleShaders = false;
    };
    uint32_t draws = 0;
    uint32_t rigid = 0;
    uint32_t projection = 0;
    uint32_t combined = 0;
    uint32_t perspective = 0;
    uint32_t frames = 0;
    uint32_t distinctSum = 0;
    uint32_t dominantSum = 0;
    uint32_t runnerUpSum = 0;
    uint32_t diverseDominantFrames = 0;
    uint32_t equalsCamera = 0;
    uint32_t holdsCamera = 0;
    bool traced = false;
    Matrix4 dominantMatrix;
    fast_unordered_map<Vote> frameValues;

    void observe(const Matrix4& matrix, uint64_t shader = 0);
    void finishFrame();
    bool shared() const;
    bool hasCameraConsensus() const;
  };

  // Measures shared movement of stable source meshes without changing the capture camera.
  class ShaderSceneMotion {
  public:
    struct Result {
      uint32_t sources = 0, ambiguous = 0, matched = 0, rigid = 0;
      uint32_t translationVotes = 0, motionVotes = 0;
      Matrix4 translation;
      Matrix4 motion;
      bool commonMotion = false;
    };

    void observe(uint64_t source, const Matrix4& placement);
    Result finishFrame();
    void reset();

  private:
    struct Sample {
      Matrix4 placement;
      bool ambiguous = false;
    };
    fast_unordered_map<Sample> m_current;
    fast_unordered_map<Sample> m_previous;
  };

  // Validates scene projection choices by the rigidity of stable source meshes in consecutive frames.
  class ShaderProjectionResolver {
  public:
    struct Result {
      uint32_t matched = 0, support = 0, runnerUp = 0, candidates = 0;
      uint32_t pendingFrames = 0, badFrames = 0;
      float error = 0.f, runnerError = 0.f;
      struct Score { float fov = 0.f, error = 0.f; uint32_t support = 0; };
      std::array<Score, 8> scores;
      bool changed = false, validated = false;
    };

    void observeProjection(const Matrix4& projection, bool supplied = true);
    void observe(uint64_t source, const Matrix4& objectToProjection);
    Result finishFrame();
    Matrix4 projectionFor(uint64_t source, const Matrix4& objectToProjection, const Matrix4& fallback) const;
    const Matrix4* sceneProjection() const { return m_validated ? &m_projection : nullptr; }
    bool supportsView(const Matrix4& worldToView) const;
    void reset();

  private:
    struct Sample {
      Matrix4 clip;
      Matrix4 preferred;
      bool ambiguous = false, hasPreferred = false;
    };
    struct Candidate {
      Matrix4 projection;
      uint32_t lastFrame = 0;
      bool supplied = false;
    };
    std::vector<Candidate> m_candidates;
    fast_unordered_map<Sample> m_current, m_previous;
    Matrix4 m_projection, m_pending;
    uint32_t m_frame = 0, m_pendingFrames = 0, m_emptyFrames = 0, m_badFrames = 0;
    bool m_validated = false;
  };

  // A clip matrix of positions given relative to a point, such as the camera, solved against the frame's camera.
  // See documentation/WorldSpaceShaderCapture.md, "Camera-relative clip matrices".
  struct ShaderRelativeClip {
    // The transform the replay uses instead of the clip matrix, so that the replay writes world positions.
    Matrix4 objectToWorld;
    bool accepted = false;
    // The clip matrix shares the camera's first three columns, so the transform is a translation.
    bool exact = false;
  };
  // How far a clip matrix is from the camera times a transform, for the report of a failed fit.
  struct ShaderRelativeClipResidual {
    enum class Stage : uint8_t { Fits, NoPerspective, SingularCamera, NoScale, NotFinite, Rows, FlatAxes };
    // The first test the matrix failed, or Fits.
    Stage stage = Stage::Fits;
    // The largest difference between the camera times the transform and the matrix, divided by its row's tolerance,
    // and the entry it was found in. Above 1 fails the row test.
    double ratio = 0.0;
    uint32_t row = 0;
    uint32_t column = 0;
    // The largest difference of the matrix's first three columns from the camera's, relative to their largest entry.
    // Up to 1e-5 the exact test applies.
    double axes = 0.0;
  };
  // The camera clip matrices are solved against, with the products that every solve needs.
  struct ShaderRelativeClipCamera {
    ShaderRelativeClipCamera() = default;
    ShaderRelativeClipCamera(const Matrix4& worldToView, const Matrix4& viewToProjection);
    Matrix4 worldToView;
    Matrix4 viewToProjection;
    Matrix4d worldToClip;
    Matrix4d clipToWorld;
    // The largest entry of the first three columns of worldToClip.
    double axisScale = 0.0;
    bool singular = true;
    Vector3 position;
  };
  ShaderRelativeClip solveShaderRelativeClip(const Matrix4& clip, const ShaderRelativeClipCamera& camera,
                                             ShaderRelativeClipResidual* pResidual = nullptr);
  ShaderRelativeClip solveShaderRelativeClip(const Matrix4& clip, const Matrix4& worldToView, const Matrix4& viewToProjection,
                                             ShaderRelativeClipResidual* pResidual = nullptr);
  // True when the transform only adds the camera's position back, so it changes whenever the camera moves.
  // Any other translation is the place of the object itself.
  bool shaderClipFollowsCamera(const ShaderRelativeClip& fit, const ShaderRelativeClipCamera& camera);

  // True when the clip matrix is the projection times an affine transform whose linear part is a rotation with uniform
  // scale, as the scene camera times a rigid object placement is. The view and the translation can be any, so the test
  // holds for a camera a frame old. A light's or another view's matrix, with another field of view, aspect or an
  // orthographic projection, fails, and so does an object with non-uniform scale.
  bool shaderClipUsesProjection(const Matrix4& clip, const Matrix4& viewToProjection);

  // Where a vertex shader puts its positions, from its clip outputs for probe inputs.
  // Screen: clip w does not depend on the position, as a screen-space or orthographic draw's does not.
  // Perspective: clip w depends on the position, as it does through a camera.
  // Unknown: an output is not finite.
  enum class ShaderDrawSpace : uint8_t { Unknown, Screen, Perspective };
  // probes holds the clip positions of the inputs (0, 0, 0, 1) and the same point moved by scale along x, y and z. pClip
  // receives the linear map from input to clip position the probes describe, when not null.
  ShaderDrawSpace probeShaderDrawSpace(const Vector4 probes[4], float scale, Matrix4* pClip = nullptr);

  // One draw as the test for untextured UI sees it.
  struct ScreenDraw {
    bool blended = false;
    bool textured = false;
    bool usesDepth = false;
    bool usesStencil = false;
    ShaderDrawSpace space = ShaderDrawSpace::Unknown;
    // The clip positions of the draw's vertices. None when they could not be read.
    const Vector4* pPositions = nullptr;
    uint32_t count = 0;
    // The viewport and the size of the render target, in pixels.
    float viewportX = 0.f, viewportY = 0.f, viewportWidth = 0.f, viewportHeight = 0.f;
    float targetWidth = 0.f, targetHeight = 0.f;
  };
  // True for a blended draw without a texture that is placed on the screen, uses neither depth nor stencil, and whose
  // bounds leave a part of the render target free. A fade or another pass over the whole picture is none, and a draw
  // whose vertices are not known is none either.
  bool isUntexturedUiShape(const ScreenDraw& draw);

  // Tells which screen draws come after the scene's last draw. Nothing in a draw says what follows it, so each kind of
  // draw is first watched for one frame, and counts from the next frame on when no scene draw followed it. A kind that a
  // scene draw ever follows stops counting. Both are forgotten after a pause without a scene, as a loading screen is, so
  // what was learned in one place does not carry over to the next. The keys are the caller's.
  class ScreenDrawOrder {
  public:
    // A draw through the scene's camera into the given target. The target the scene was last drawn into before a screen
    // draw is the scene's, so a reflection drawn first does not stand in for it.
    void sceneDraw(const void* pTarget);
    // A screen draw into the given target. Returns whether its kind comes after the scene.
    bool screenDraw(uint64_t key, const void* pTarget);
    // Whether a scene draw into the target would still change an answer, so the caller can skip looking for one.
    bool wantsSceneDraws(const void* pTarget) const { return m_pScene != pTarget || !m_drawn.empty(); }
    void finishFrame();
    void reset();

  private:
    // The frames without a scene draw after which everything is learned anew.
    static constexpr uint32_t kForgetFrames = 30;
    enum class Place : uint8_t { AfterScene, InScene };
    fast_unordered_map<Place> m_places;
    // The kinds drawn this frame since the last scene draw.
    std::vector<uint64_t> m_drawn;
    const void* m_pScene = nullptr;
    uint32_t m_framesWithoutScene = 0;
  };

  // True when the transform's linear part is a rotation with one uniform scale, as a rigid object placement is.
  bool isRigidPlacement(const Matrix4& transform);

  // The camera of a clip matrix that projects positions relative to an eye point: clip times translate(-eye), split
  // into a view and a projection. Returns false when the product has no perspective or does not split.
  bool shaderRelativeOwnCamera(const Matrix4& clip, const Vector3& eye, Matrix4& worldToView, Matrix4& viewToProjection);

  // Returns the register, among those set in pMask (all when null), whose xyz lies nearest the expected eye within
  // reach. Returns -1 when none does, and -2 when two registers within reach hold points further apart than rounding.
  int32_t findShaderEyeRegister(const Vector4* pRegisters, uint32_t count, const uint64_t* pMask, const Vector3& expected, float reach);

  // The cameras that draws of the current frame gave, each with the vertex shader it came from. A camera-relative draw's
  // own camera is trusted only when its whole pose equals one that another shader gave in the same frame, since a wrong
  // camera position leaves the view direction and the projection right. How far the camera moved plays no part.
  // See documentation/WorldSpaceShaderCapture.md, "Camera-relative clip matrices".
  class ShaderFrameCameras {
  public:
    void record(const ShaderCameraPose& camera, uint64_t shader);
    void reset() { m_cameras.clear(); }
    // The register that holds the eye point the clip matrix projects relative to. learned, when not negative, is tried
    // before the registers in pMask. A register is taken only when it holds the position of a camera that another shader
    // recorded, up to float rounding, and the clip matrix has that camera's view direction and projection. The camera the
    // register gives must stand there as well, so a clip matrix that takes world or object positions is refused.
    // Returns -1 when none does. Sets the camera otherwise.
    int32_t confirmEye(const Matrix4& clip, uint64_t shader, const Vector4* pRegisters, uint32_t count, const uint64_t* pMask,
                       int32_t learned, ShaderCameraPose& camera) const;

  private:
    // More cameras than a frame's views need, so an object matrix taken for a camera does not crowd them out.
    static constexpr size_t kMaxCameras = 32;
    struct Entry {
      ShaderCameraPose camera;
      Vector3 eye;
      uint64_t shader = 0;
      // A second shader gave the same camera, so it confirms any shader's.
      bool shared = false;
    };
    std::vector<Entry> m_cameras;
  };

  // Finds the scene's camera when the draws no longer have the main camera's projection, as when a game moves its near
  // plane while the view zooms out. Such a frame gives the main camera no votes, so it would stay where it was and
  // every later draw would be tested against a camera that is gone.
  // See documentation/WorldSpaceShaderCapture.md, "A moved near plane".
  class ShaderCameraHandover {
  public:
    struct Result {
      // The camera to go on with, or null to keep the main camera.
      const ShaderCameraPose* camera = nullptr;
      // The draws that gave that camera, and the draws of the frame that gave any.
      uint32_t draws = 0;
      uint32_t total = 0;
      // The draws of the frame with the main camera's projection.
      uint32_t mainDraws = 0;
    };

    // A camera that a draw of this frame gave exactly, and whether its projection is the main camera's.
    void record(const ShaderCameraPose& camera, uint64_t shader, bool mainProjection);
    // Ends the frame's draws and decides. The camera that two or more vertex shaders and more than half of the draws
    // gave takes over: at once when no draw has the main camera's projection and it has a fair share of the draws the
    // main camera had, otherwise after it held that majority for a few frames in a row.
    Result finishFrame();
    // Starts the next frame. The returned camera of finishFrame is valid until then.
    void reset();
    // While the frame is still being drawn: the camera of its first draws, when every one of them gave it and it is the
    // main camera's view with only the near or far plane moved. Null otherwise, also when that projection was drawn
    // beside the main camera's in the last frame, as a weapon's is.
    const ShaderCameraPose* movedPlanes(const ShaderCameraPose& main) const;
    // The main camera took the projection movedPlanes returned, so the frame's draws so far have the main projection.
    void takeMovedPlanes();
    // A camera with the main camera's projection, and the draws of the frame that gave it.
    struct Vote {
      ShaderCameraPose camera;
      uint32_t draws = 0;
    };
    // The cameras with the main camera's projection that two or more vertex shaders of this frame agree on. They keep the
    // main camera moving in a frame without a draw that holds the whole camera in one named constant.
    // See documentation/WorldSpaceShaderCapture.md, "A frame without a camera vote".
    std::vector<Vote> mainVotes() const;
    // True when the camera is the scene's only one with the main camera's projection, in this frame so far and in the last
    // frame that had any. It is then the scene's camera however far it moved, since there is no second view to confuse it with.
    bool onlyView(const ShaderCameraPose& camera) const;

    // Frames in a row a majority needs when it cannot take over at once.
    static constexpr uint32_t kMajorityFrames = 3;
    // The same for a camera with few draws, such as a small preview drawn alone for a moment.
    static constexpr uint32_t kFewDrawsFrames = 30;

  private:
    static constexpr size_t kMaxCameras = 32;
    struct Entry {
      ShaderCameraPose camera;
      Vector3 eye;
      uint64_t shader = 0;
      uint32_t draws = 0;
      bool shared = false;
    };
    static bool same(const Entry& entry, const Vector3& eye, const ShaderCameraPose& camera);
    static void add(std::vector<Entry>& cameras, const ShaderCameraPose& camera, uint64_t shader);
    std::vector<Entry> m_cameras;
    // The same for the draws with the main camera's projection.
    std::vector<Entry> m_mainCameras;
    uint32_t m_total = 0;
    uint32_t m_mainDraws = 0;
    // The draws the main camera had in the last frame that had any.
    uint32_t m_supportedDraws = 0;
    uint32_t m_majorityFrames = 0;
    // The draws with the main camera's projection all gave one camera in the last frame that had any.
    bool m_oneView = false;
    // Other projections that were drawn beside the main camera's in the last frame.
    std::vector<Matrix4> m_besideMain;
  };

  // Tells a small view inside the scene's picture, such as a portrait in a menu, from the scene. Such a view has a camera
  // of its own, and dividing the scene's camera out of its matrices would place it across the whole picture.
  // See documentation/WorldSpaceShaderCapture.md, "Views inside the picture".
  class ShaderSceneViewport {
  public:
    struct Extent {
      uint32_t width = 0;
      uint32_t height = 0;
    };
    // A draw into target that was placed in the scene.
    void note(const Extent& target, const Extent& viewport);
    // True when the last frame's scene drew into a target of this size with a viewport more than a third wider or higher.
    bool inset(const Extent& target, const Extent& viewport) const;
    void finishFrame();

  private:
    struct View {
      Extent target;
      Extent viewport;
    };
    static const View* find(const std::vector<View>& views, const Extent& target);
    // Games draw into few target sizes. More than this stay unknown.
    static constexpr size_t kMaxTargets = 16;
    // For each target size, the largest viewport of this frame's and of the last drawn frame's scene.
    std::vector<View> m_current;
    std::vector<View> m_previous;
  };

  // True when the view can be the main camera's one frame on: it is near the main camera, or where the main camera's last
  // step leads. pPrevious is the main camera one frame earlier, or null when there is none.
  bool shaderCameraInMotion(const Matrix4& worldToView, const Matrix4& main, const Matrix4* pPrevious);

  // True when the two views are at most the distance apart and the cosine between their directions is above minFacing.
  bool shaderCamerasNear(const Matrix4& worldToView, const Matrix4& reference, float maxDistance, float minFacing);

  // The distance two values of one camera position can lie apart: a position read back from a combined matrix carries
  // float error that grows with its distance from the origin.
  float shaderEyeTolerance(const Vector3& eye);

  // Returns the register nearest to the transform's translation, or the first of three registers that hold its
  // rows, as a camera position constant does.
  // Returns -1 when no register holds it. The transform is exact when it is a translation by the camera position. Only
  // float rounding then separates the register from it, since another camera position lies as near as the camera's last step.
  int32_t findShaderTransformRegister(const Vector4* pRegisters, uint32_t count, const Matrix4& objectToWorld, bool exact = false);

  // True when the combined matrix is a camera that stands at the origin while the scene's camera does not, so the matrix
  // takes positions relative to the camera. It then holds no object transform.
  bool shaderCameraAtOrigin(const Matrix4& combined, const Vector3& sceneEye);

  // Rewrites registers that follow the camera, such as a point minus the camera position or the position itself, as
  // the world values they stand for, so that a draw's identity does not change while the camera moves. Registers are
  // learned per shader from the same draw in consecutive frames: a register whose change is the camera's move, or its
  // negation, follows the camera. A stable value is kept while new values stay within rounding of it.
  // See documentation/WorldSpaceShaderCapture.md, "Camera-relative clip matrices".
  class ShaderEyeRegisters {
  public:
    // Draws of one source in a frame are told apart by their order until the shader's registers that follow the camera
    // are known. Then a draw is matched to the sample whose world values its own equal within rounding, so copies drawn
    // in another order each find their own sample. pRewritten receives the registers whose value changed, with the new
    // value. Returns the number of registers rewritten.
    uint32_t stabilize(uint64_t shader, uint64_t source, const Vector3& eye, Vector4* pRegisters, uint32_t count,
                       std::vector<std::pair<uint32_t, Vector4>>* pRewritten = nullptr);
    void finishFrame();
    void reset();

  private:
    static constexpr uint32_t kRegisters = 256;
    struct Learned {
      std::array<uint64_t, kRegisters / 64> minus {};
      std::array<uint64_t, kRegisters / 64> plus {};
      // The registers set in minus or plus, in order, rebuilt when a bit is added.
      std::vector<uint16_t> registers;
      bool changed = false;
    };
    struct Sample {
      Vector3 eye;
      std::vector<Vector4> raw;
      std::vector<Vector4> stable;
      std::vector<bool> stableValid;
      uint32_t lastFrame = 0;
      bool used = false;
    };
    fast_unordered_map<Learned> m_shaders;
    Sample& findCopy(uint64_t source, const Learned& learned, const Vector3& eye, const Vector4* pRegisters, uint32_t count, float rounding);

    // Per source, the samples of its copies.
    fast_unordered_map<std::vector<Sample>> m_copies;
    fast_frame_map<uint32_t> m_ordinals;
    uint32_t m_frame = 0;
  };

  Matrix4 shaderCaptureReferenceTransform(const ShaderCameraPose& captured, const ShaderCameraPose& target);

  bool shaderMatrixIsProjection(const Matrix4& matrix);
  // A pure projection in the declared register layout or transposed.
  bool shaderMatrixIsProjectionInEitherLayout(const Matrix4& matrix);
  // An inverse projection, as deferred renderers use to rebuild view-space positions from depth: its inverse, in
  // either register layout, is a pure projection. It is never a camera.
  bool shaderMatrixIsInverseProjection(const Matrix4& matrix);
  bool shaderCameraCombinedCandidate(const Matrix4& matrix);
  bool splitShaderCamera(const Matrix4& combined, Matrix4& worldToView, Matrix4& viewToProjection);
  bool shaderObjectFollowsCamera(const Matrix4& objectToWorld, const Matrix4& worldToView);

  // Returns whether a draw is the game's sky: on the far plane, or an object that follows the camera.
  // A game may place its sky with the camera of the frame before, so only the far plane finds that one in motion.
  bool shaderDrawIsSky(bool onFarPlane, const Matrix4* pObjectToWorld, const Matrix4& worldToView);
  // Returns whether a matrix from object to clip space puts the object's origin at the camera, as it does for a sky dome
  // that follows the camera. It needs no camera and does not look at the depth row, which a sky often has of its own.
  bool shaderClipIsAtCamera(const Matrix4& objectToClip);

  // The clip matrix that draws an object of the game's sky into a face of a cube around the camera, from the clip matrix
  // the game draws it with and the scene camera. Only directions count, so the camera's position and both projections'
  // depth ranges drop out, and the depth is always half the clip w.
  Matrix4 skyFaceClip(const Matrix4& objectToClip, const Matrix4& worldToView, const Matrix4& viewToProjection,
                      const Matrix4& worldToFace);
  Matrix4 loadShaderMatrix(const Vector4* pRegisters, uint32_t registerCount, bool transposed);
  bool shaderMatrixHasPerspective(const Matrix4& matrix);
  bool similarShaderProjection(const Matrix4& a, const Matrix4& b);
  // True when the two projections show a different width or height of the scene. Other near and far planes do not count.
  bool differentFieldOfView(const Matrix4& a, const Matrix4& b);
  Matrix4 shaderObjectToWorld(const Matrix4& objectToProjection, const Matrix4& worldToView,
                             const Matrix4& viewToProjection, const Matrix4* pWorldToProjection = nullptr);

  // rtx.worldSpaceCapture.checkCaptures: the bits a checked capture buffer is filled with before the draw, a quiet NaN
  // the capture code never writes.
  constexpr uint32_t kCaptureCheckMarker = 0x7fc0beefu;

  // A read-back capture of one draw. The captured vertices hold object-space positions as the first three floats of each
  // stride. pOwnClip is the draw's own capture with the game's clip position stored raw as x, y and w, null when the
  // draw has no replay. pRepeat is a second replay of the same draw, null when there is none.
  struct CaptureCheckInput {
    const uint8_t* pCaptured = nullptr;
    const uint8_t* pOwnClip = nullptr;
    const uint8_t* pRepeat = nullptr;
    uint32_t stride = 48;
    uint32_t vertexCount = 0;
    // The indices of the captured mesh, after the per-instance copies. Empty for a draw without indices.
    std::vector<uint32_t> indices;
    Matrix4 objectToWorld;
    // The camera the capture placed the draw with, and the clip w of its near plane.
    Matrix4 worldToClip;
    float nearW = 1e-3f;
    float viewportWidth = 0.f;
    float viewportHeight = 0.f;
    // The vertices or indices form a triangle list, so triangles with a hidden vertex can be counted.
    bool triangleList = false;
    // The world's up axis, for the placement distance across it.
    Vector3 up { 0.f, 0.f, 1.f };
    // rtx.worldSpaceCapture.unprojectedCapture 2: unproject the game's clip positions with this camera as well and
    // measure how far they land from the replayed world positions.
    bool crossCheck = false;
    Matrix4 crossCheckWorldToClip;
    // A second camera of the same frame to unproject with as well, such as the frame camera for a draw placed with
    // its own camera.
    bool crossCheckSecond = false;
    Matrix4 crossCheckSecondWorldToClip;
    // A vertex slot to report the placed positions of: -2 for none, -1 to choose the compared slot lowest along the up
    // axis in the replay, which wind and sway move least, or the slot chosen in an earlier check of the same object.
    int32_t anchor = -2;
  };

  struct CaptureCheckResult {
    // Vertex slots the indices use.
    uint32_t referenced = 0;
    // Used slots the capture left holding the marker, and the first and last of them.
    uint32_t unwritten = 0;
    uint32_t firstUnwritten = 0;
    uint32_t lastUnwritten = 0;
    // Used slots the draw's own capture left holding the marker.
    uint32_t ownUnwritten = 0;
    // Indices at or past the vertex count.
    uint32_t outOfRange = 0;
    // Used slots with a position that is not a finite number and not one of the markers.
    uint32_t notFinite = 0;
    // The box around the finite captured positions in the world. The minimum is above the maximum without any.
    Vector3 boundsMin { std::numeric_limits<float>::max() };
    Vector3 boundsMax { -std::numeric_limits<float>::max() };
    // Used slots the replay marked as hidden by the shader (kHiddenVertexMarker), which are neither compared nor
    // failures, and the triangles of a triangle list that use one, which the ray tracing geometry leaves out.
    uint32_t hidden = 0;
    uint32_t hiddenTriangles = 0;
    // Used slots whose position in the second replay differs from the first, bit for bit.
    uint32_t repeatDiffers = 0;
    // Used slots nearer than the near plane in the game's draw, and in the replay placed by worldToClip. They are
    // still compared.
    uint32_t behindOwn = 0;
    uint32_t behindReplay = 0;
    // The distance between the replay's and the game's clip position, 0.5 * viewport * |clip.xy difference| /
    // max(|game's w|, nearW), over the slots compared. It is the screen distance for vertices in view and stays
    // finite near and behind the camera.
    uint32_t compared = 0;
    float medianPixels = 0.f;
    float p99Pixels = 0.f;
    float maxPixels = 0.f;
    // Where a pass that unprojects the game's clip position with worldToClip places each compared slot (the terrain bake
    // does), against the replayed world position: the distance across the up axis in world units, which is what a
    // top-down bake sees. The unprojection takes clip x, y and w, which holds for projections whose clip w follows view
    // depth alone. Slots behind the near plane in the game's draw are left out.
    uint32_t placed = 0;
    float medianPlacement = 0.f;
    float p99Placement = 0.f;
    float maxPlacement = 0.f;
    // With crossCheck: the 3D distance in world units between each compared slot unprojected with crossCheckWorldToClip
    // and its replayed world position, for slots in front of the near plane in the game's draw, and the diagonal of the
    // box around the replayed world positions compared.
    std::vector<float> crossOffsets;
    // The same with crossCheckSecondWorldToClip.
    std::vector<float> crossSecondOffsets;
    float objectSize = 0.f;
    // With an anchor: the slot, its replayed world position, and its position unprojected with
    // crossCheckSecondWorldToClip when that is set and the slot is in front of the near plane in the game's draw.
    int32_t anchor = -1;
    Vector3 anchorReplay { 0.f, 0.f, 0.f };
    bool anchorSecondValid = false;
    Vector3 anchorSecond { 0.f, 0.f, 0.f };
  };

  // The world position whose clip x, y and w under worldToClip are the given ones, or nothing when the matrix has no
  // such inverse.
  std::optional<Vector3> unprojectClipXYW(const Matrix4& worldToClip, const Vector3& clipXYW);

  // The world-space plane of a clip-space user clip plane: a world point is on its kept side (dot >= 0) exactly when
  // the point's clip position under worldToClip is on the kept side of the clip-space plane. The result is scaled to a
  // unit normal when it has one, which keeps the side and makes w the signed distance from the origin.
  Vector4 clipPlaneToWorld(const Matrix4& worldToClip, const Vector4& clipPlane);

  // Whether clip-space user clip planes cut a window out of the picture: at least three go through the eye, the window's
  // sides, and at least one does not, the plane the view starts behind. The eye has clip x, y and w 0, so a plane goes
  // through it when its z term is 0. Degenerate planes do not count.
  bool isWindowView(const Vector4* clipPlanes, uint32_t count);

  // The clip w of the near plane of a projection, where its clip z is 0. Returns the fallback when the projection
  // has none.
  float projectionNearW(const Matrix4& viewToProjection, float fallback = 1e-3f);

  CaptureCheckResult checkCapture(const CaptureCheckInput& input);

  // Where a captured mesh lies, seen from above: the height of its highest triangle at the centers of a grid of cells
  // over its box, -infinity where no triangle lies.
  struct GroundCover {
    static constexpr uint32_t kCells = 32;
    Vector3 minPos { 0.f, 0.f, 0.f };
    Vector3 maxPos { 0.f, 0.f, 0.f };
    std::vector<float> heights;
  };
  GroundCover measureGroundCover(const uint8_t* vertices, uint32_t stride, uint32_t vertexCount, const std::vector<uint32_t>& indices,
                                 const Vector3& minPos, const Vector3& maxPos, uint32_t upAxis);
  // At least half of the upper mesh, seen from above, has a triangle of the lower one more than gap below it.
  bool coverStackedAbove(const GroundCover& upper, const GroundCover& lower, uint32_t upAxis, float gap);
  // At least half of a mesh, seen from above, has one of the grounds no more than gap below it. The ground can rise within
  // one of its cells, so the highest of the nine cells around a place counts.
  // Returns nothing for a mesh too thin to cover the center of any cell.
  std::optional<bool> coverRestsOn(const GroundCover& mesh, const std::vector<const GroundCover*>& grounds, uint32_t upAxis, float gap);

  // The facing of a captured triangle-list mesh, from the face normals of its captured positions (ground vertex shaders
  // often write no normal). area: the triangles' total area; upArea and downArea: the areas of triangles whose normal has
  // a dot product of at least upDot, and of at most -upDot, with the up axis. Which winding faces up is not known, so
  // the side with the larger area counts as up: a height field's triangles all face one way, an overhang or a
  // triangle wound against the rest faces the other. footprint: the summed area of the up side's triangles projected
  // onto the plane across the up axis, so a wall or a skirt adds nearly nothing. minPos and maxPos: the bounds of the measured triangles' corners. Triangles with a hidden,
  // unwritten or non-finite corner, or an index out of range, are left out.
  struct GroundFacing {
    double area = 0.0;
    double upArea = 0.0;
    double downArea = 0.0;
    double footprint = 0.0;
    uint32_t triangles = 0;
    // The mesh's triangles, measured or left out.
    uint32_t meshTriangles = 0;
    // The area of its skirts: vertical triangles none of whose corners stands in a vertical part of the mesh taller than
    // the skirt height asked for. A ground tile hangs them from its edges to hide the gaps to the tiles beside it.
    double skirtArea = 0.0;
    Vector3 minPos { 0.f, 0.f, 0.f };
    Vector3 maxPos { 0.f, 0.f, 0.f };
    // Set by the caller.
    std::shared_ptr<const GroundCover> cover;
  };
  // The corners of a triangle strip or fan as a triangle list, each triangle wound the way it is drawn. Triangles that use
  // a corner twice, as those that join strips do, are left out. Without indices the vertices are taken in order.
  std::vector<uint32_t> triangleListIndices(const std::vector<uint32_t>& indices, uint32_t vertexCount, bool fan);

  // skirtHeight: the height in world units up to which vertical parts count as skirts, 0 for none.
  GroundFacing measureGroundFacing(const uint8_t* vertices, uint32_t stride, uint32_t vertexCount,
                                   const std::vector<uint32_t>& indices, const Vector3& up, float upDot, float skirtHeight = 0.f);

  // Whether a surface lies like ground: it faces up over at least two thirds of its area and hardly anywhere down. Its
  // skirts are left out of that area when it faces up over a twelfth of all of it, which a wall or a fence with a flat top
  // does not.
  bool liesLikeGround(const GroundFacing& facing);
  // A steep or small piece of a mesh whose other pieces are ground, such as the cliffs of a terrain tile drawn with other
  // textures than its meadows. It joins them unless part of it faces the other way, as an overhang does.
  bool continuesGround(const GroundFacing& facing);

  // What the read-backs of one surface say together. A vertex shader can hide a part of the surface that changes with
  // its constants, so one read-back can hold a part of the triangles.
  struct GroundMeasurement {
    // Read-backs in a row that contradict the kept facing before one with no more triangles replaces it.
    static constexpr uint32_t kContradictions = 3;
    // At least one read-back held a triangle.
    bool measured = false;
    GroundFacing facing;
    // The union of the bounds of all read-backs.
    Vector3 minPos { 0.f, 0.f, 0.f };
    Vector3 maxPos { 0.f, 0.f, 0.f };
    uint32_t contradictions = 0;
  };
  // Adds a read-back. A read-back without triangles says nothing. The bounds grow when it reaches more than tolerance
  // beyond them. The facing follows the read-back with the most triangles, and any other only after kContradictions of
  // them in a row contradict it. contradicts: the read-back alone would give another verdict than the kept facing.
  // Returns whether the facing or the bounds changed.
  bool addGroundFacing(GroundMeasurement& measurement, const GroundFacing& next, bool contradicts, float tolerance);

  // A classification that others follow only once it has held for a while.
  struct HeldClass {
    uint8_t shown = 0;
    uint8_t pending = 0;
    // The frame pending was first seen, UINT32_MAX while it is the shown one.
    uint32_t since = UINT32_MAX;
  };
  // Takes a frame's class. known: the shown class rests on a measurement. Without one the new class shows at once, as it
  // does with delay 0. Returns whether the shown class was held back.
  bool followClass(HeldClass& held, uint8_t next, bool known, uint32_t frame, uint32_t delay);

  // Whether a pass over a ground surface stays in the terrain bake once it was baked.
  enum class GroundAnswer : uint8_t { Colour, None, NotColour };
  struct GroundRoute {
    // Frames with an answer other than a colour, without a colour answer in between, before the pass leaves the bake.
    static constexpr uint32_t kDenials = 300;
    // Frames a pass that waits for the camera shows the paint of its last bake.
    static constexpr uint32_t kKeepFrames = 8;
    bool settled = false;
    uint32_t bakedFrame = 0;
    uint32_t denials = 0;
    uint32_t deniedFrame = UINT32_MAX;
  };
  // Takes the answer of a frame the pass is drawn in. Returns whether the pass bakes. A settled pass stays without an
  // answer, and leaves after kDenials frames that say it shows no colour.
  bool followAnswer(GroundRoute& route, GroundAnswer answer, uint32_t frame);
  // Whether a pass that cannot bake in this frame shows its baked paint.
  bool showsLastBake(const GroundRoute& route, uint32_t frame);

  // The textures a ground pass bakes as its paint, one bit per sampler. shaderPaints: those its pixel shader shows to be
  // layers, 0 when it shows none. answerPaints: those of a measured colour answer, 0 without one. The shader's own layers
  // hold until an answer is final, so an answer that names the same ones changes nothing.
  // Returns 0 when the pass has to wait.
  uint32_t groundPaints(uint32_t shaderPaints, uint32_t answerPaints, bool provisional);

  // Whether a ground pass that cannot be baked yet, such as one on a new tile, still waits with the paint that lies in the
  // cascades. since: the frame the wait began, UINT32_MAX while the pass does not wait.
  bool waitsForGround(uint32_t& since, uint32_t frame);

  // The captured triangles as Wavefront OBJ "v" and "f" lines, without the triangles that have a hidden, unwritten or
  // non-finite corner or an index out of range.
  // Each written vertex is listed once, in slot order of first use. triangles receives the number of "f" lines.
  std::string capturedTrianglesObj(const uint8_t* vertices, uint32_t stride, uint32_t vertexCount,
                                   const std::vector<uint32_t>& indices, uint32_t& triangles);

  // A box lies stacked above another: the lower box lies wholly more than gap below it along the up axis, and covers at
  // least half of its area across the up axis.
  bool boxStackedAbove(const Vector3& upperMin, const Vector3& upperMax, const Vector3& lowerMin, const Vector3& lowerMax,
                       uint32_t upAxis, float gap);

  // Two boxes overlap across the up axis.
  bool boxFootprintsOverlap(const Vector3& aMin, const Vector3& aMax, const Vector3& bMin, const Vector3& bMax, uint32_t upAxis);

  // Two measured meshes cover the same plane: both are flat, at one height and overlap, or one is the other drawn again.
  // Pieces of uneven ground that only share their bounds do not, as each covers its own triangles.
  bool liesInSamePlane(const GroundFacing& a, const GroundFacing& b, uint32_t upAxis, float tolerance);

  // Whether a game fills a texture again frame after frame, such as the weight map of ground that is being painted. True
  // from the second frame in a row with an upload until kRestFrames frames went by without one.
  struct TextureRewrites {
    static constexpr uint32_t kRestFrames = 8;
    // uploads: the texture's upload count at a draw that reads it, frame: the draw's frame.
    bool note(uint32_t uploads, uint32_t frame);

  private:
    bool m_known = false;
    bool m_rewritten = false;
    uint32_t m_uploads = 0;
    uint32_t m_frame = 0;
    // The frames since the last upload seen, counted up to kRestFrames.
    uint32_t m_rest = kRestFrames;
  };

  // The instances a D3D9 draw has: the stream 0 frequency, when a stream the draw reads is instanced, else one.
  inline uint32_t drawInstanceCount(uint32_t instancedStreamsRead, uint32_t streamFrequency0) {
    return instancedStreamsRead ? std::max(streamFrequency0 & 0x7FFFFFu, 1u) : 1u;
  }
}
