#pragma once

#include <array>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../util/util_matrix.h"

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
    // A candidate from an unknown source must lie less than reach world units from the previous camera,
    // and the cosine between their view directions must be above minFacing.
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
    std::unordered_map<uint64_t, Vote> frameValues;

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
    std::unordered_map<uint64_t, Sample> m_current;
    std::unordered_map<uint64_t, Sample> m_previous;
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
    std::unordered_map<uint64_t, Sample> m_current, m_previous;
    Matrix4 m_projection, m_pending;
    uint32_t m_frame = 0, m_pendingFrames = 0, m_emptyFrames = 0, m_badFrames = 0;
    bool m_validated = false;
  };

  // A clip matrix of positions given relative to a point, such as the camera, solved against the frame's camera.
  // See documentation/WorldSpaceShaderCapture.md, "Camera-relative clip matrices".
  struct ShaderRelativeClip {
    // Replaces the clip matrix in the replay, which then writes world positions.
    Matrix4 objectToWorld;
    bool accepted = false;
    // The clip matrix shares the camera's first three columns, so the transform is a translation.
    bool exact = false;
  };
  ShaderRelativeClip solveShaderRelativeClip(const Matrix4& clip, const Matrix4& worldToView, const Matrix4& viewToProjection);

  // Returns the register whose xyz lies nearest to the eye, up to the float error of a position read back from a matrix.
  // pMask selects the registers to search.
  // Returns -1 when none lies there, or with unique, when two registers hold different points there.
  int32_t findShaderEyeRegister(const Vector4* pRegisters, uint32_t count, const uint64_t* pMask, const Vector3& eye, bool unique);

  // True when the combined matrix is a camera at the origin while the scene's camera is elsewhere.
  // Such a matrix takes positions relative to the camera and holds no object transform.
  bool shaderCameraAtOrigin(const Matrix4& combined, const Vector3& sceneEye);

  // A camera that draws of the current frame gave.
  struct ShaderDrawnCamera {
    ShaderCameraPose camera;
    Vector3 eye;
    // The first vertex shader that gave it.
    uint64_t shader = 0;
    uint32_t draws = 0;
    // A second vertex shader gave it too.
    bool shared = false;
  };

  // The cameras that draws of the current frame gave, which confirm a camera-relative draw's own camera.
  // See documentation/WorldSpaceShaderCapture.md, "Camera-relative clip matrices".
  class ShaderFrameCameras {
  public:
    void record(const ShaderCameraPose& camera, uint64_t shader);
    void reset() { m_cameras.clear(); }
    // Finds the register with the eye position the clip matrix projects relative to, and sets the camera both give.
    // Only a camera that another shader recorded in this frame confirms it.
    // Tries the learned register first when it is not negative, then the registers in pMask.
    // Returns -1 when no register is confirmed.
    int32_t confirmEye(const Matrix4& clip, uint64_t shader, const Vector4* pRegisters, uint32_t count, const uint64_t* pMask,
                       int32_t learned, ShaderCameraPose& camera) const;

  private:
    std::vector<ShaderDrawnCamera> m_cameras;
  };

  // Keeps the main camera with the scene when none of the frame's draws holds the whole camera in one constant, or when
  // the game moves the scene's near plane, so that no draw has the main camera's projection any more.
  // See documentation/WorldSpaceShaderCapture.md, "Main camera of scenes with camera-relative draws".
  class ShaderCameraHandover {
  public:
    // Frames in a row that a camera needs the majority of the draws when some still have the main camera's projection.
    static constexpr uint32_t kMajorityFrames = 3;
    // The same for a camera with few draws, such as a small preview shown alone for a moment.
    static constexpr uint32_t kFewDrawsFrames = 30;

    // Takes a camera that a draw of this frame gave exactly, and whether its projection is the main camera's.
    void record(const ShaderCameraPose& camera, uint64_t shader, bool mainProjection);
    // Returns the camera of the first draws when they agree on the main camera's lens with a moved near or far plane.
    // Returns null otherwise, also when the last frame drew that projection beside the main camera's, as a weapon's is.
    const ShaderCameraPose* movedPlanes(const ShaderCameraPose& main) const;
    // Counts the draws so far as the main camera's, after it took the projection movedPlanes returned.
    void takeMovedPlanes();
    // True when the camera is the only one with the main camera's projection, in this frame so far and in the last frame
    // that had any. It is then the scene's camera however far it moved.
    bool onlyView(const ShaderCameraPose& camera) const;
    // Returns the cameras with the main camera's projection that two or more vertex shaders agree on.
    std::vector<ShaderDrawnCamera> mainVotes() const;
    // Returns the camera that takes over from the main camera, or null to keep it. It is valid until reset.
    const ShaderDrawnCamera* finishFrame();
    // Starts the next frame.
    void reset();

  private:
    std::vector<ShaderDrawnCamera> m_mainCameras;
    std::vector<ShaderDrawnCamera> m_otherCameras;
    uint32_t m_draws = 0;
    uint32_t m_mainDraws = 0;
    // The draws of the main camera in the last frame that had any.
    uint32_t m_lastMainDraws = 0;
    uint32_t m_majorityFrames = 0;
    // The last frame with draws of the main camera's projection had one such camera.
    bool m_oneView = false;
    // The projections drawn beside the main camera's in the last frame.
    std::vector<Matrix4> m_besideMain;
  };

  // True when the views are less than maxDistance world units apart and the cosine between their directions is above minFacing.
  bool shaderCamerasNear(const Matrix4& worldToView, const Matrix4& reference, float maxDistance, float minFacing);

  // True when the view is the main camera's, or where it can be after moving on by up to about twice its last step.
  // pPrevious is the main camera's view one frame earlier, or null when there is none.
  bool shaderCameraInMotion(const Matrix4& worldToView, const Matrix4& main, const Matrix4* pPrevious);

  // Finds the registers of camera-relative draws that follow the camera, such as a tree's place minus the camera position
  // or the camera position itself, and gives the world value each stands for. A draw identified by these values keeps its
  // identity while the camera moves.
  // See documentation/WorldSpaceShaderCapture.md, "Identity of camera-relative draws".
  class ShaderEyeRegisters {
  public:
    // Returns the registers in pMask that follow the camera with their world values, in register order.
    // A value stays the same to the bit while the camera-relative one only changes by rounding.
    // The source names the mesh and shader, whose copies are told apart by their world values.
    std::vector<std::pair<uint32_t, Vector4>> stabilize(uint64_t shader, uint64_t source, const Vector3& eye,
                                                        const Vector4* pRegisters, uint32_t count, const uint64_t* pMask);
    void finishFrame();

  private:
    static constexpr uint32_t kRegisters = 256;
    struct Learned {
      // What times the camera position turns the register into its world value: 1 for a place minus the camera position,
      // -1 for the camera position itself and 0 for a register that does not follow the camera.
      std::array<int8_t, kRegisters> eyeScale {};
      // The registers that follow the camera, in order.
      std::vector<uint32_t> registers;
    };
    struct Sample {
      Vector3 eye;
      std::vector<Vector4> raw;
      // The world values handed out, for the registers set in valid.
      std::vector<Vector4> world;
      std::array<uint64_t, kRegisters / 64> valid {};
      uint32_t lastFrame = 0;
    };
    struct Source {
      std::vector<Sample> copies;
      // Where the search for the next draw's copy starts, since most games keep their draw order.
      size_t next = 0;
      uint32_t frame = 0;
    };
    Sample& findCopy(Source& source, const Learned& learned, const Vector3& eye, const Vector4* pRegisters, uint32_t count,
                     const uint64_t* pMask);

    std::unordered_map<uint64_t, Learned> m_shaders;
    std::unordered_map<uint64_t, Source> m_sources;
    uint32_t m_frame = 1;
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
  Matrix4 loadShaderMatrix(const Vector4* pRegisters, uint32_t registerCount, bool transposed);
  bool shaderMatrixHasPerspective(const Matrix4& matrix);
  bool similarShaderProjection(const Matrix4& a, const Matrix4& b);
  Matrix4 shaderObjectToWorld(const Matrix4& objectToProjection, const Matrix4& worldToView,
                             const Matrix4& viewToProjection, const Matrix4* pWorldToProjection = nullptr);
}
