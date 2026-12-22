#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <vector>

#include "d3d9_shader_matrix.h"
#include "../util/xxHash/xxhash.h"

namespace dxvk {
  namespace {
    Matrix4d preciseMatrix(const Matrix4& source) {
      Matrix4d result;
      for (uint32_t column = 0; column < 4; ++column) {
        for (uint32_t row = 0; row < 4; ++row) { result[column][row] = source[column][row]; }
      }
      return result;
    }

    Matrix4 captureMatrix(const Matrix4d& source) {
      Matrix4 result;
      for (uint32_t column = 0; column < 4; ++column) {
        for (uint32_t row = 0; row < 4; ++row) { result[column][row] = float(source[column][row]); }
      }
      return result;
    }

    Matrix4d unprojectPrecise(const Matrix4d& clipTransform, const Matrix4& projection) {
      Matrix4d result;
      for (uint32_t column = 0; column < 4; ++column) {
        const double w = column == 3 ? 1.0 : 0.0;
        const double z = clipTransform[column].w / projection[2].w;
        const double x = (clipTransform[column].x - double(projection[2].x) * z - double(projection[3].x) * w) / projection[0].x;
        const double y = (clipTransform[column].y - double(projection[2].y) * z - double(projection[3].y) * w) / projection[1].y;
        result[column] = Vector4d(x, y, z, w);
      }
      return result;
    }
  }

  bool ShaderCameraReference::resolve(const ShaderCameraPose* pCandidate, const ShaderCameraPose& previous, bool knownSource,
                                      float reach, float minFacing) {
    if (committed) {
      return false;
    }
    bool select = false;
    if (pCandidate != nullptr && (!current || knownSource) &&
        similarShaderProjection(pCandidate->viewToProjection, previous.viewToProjection)) {
      const Matrix4 candidate = inverseAffine(pCandidate->worldToView);
      const Matrix4 reference = inverseAffine(previous.worldToView);
      const float distance = length(candidate[3].xyz() - reference[3].xyz());
      const float facing = dot(normalize(candidate[2].xyz()), normalize(reference[2].xyz()));
      select = knownSource || (distance < reach && facing > minFacing);
    }
    if (select) {
      camera = *pCandidate;
      current = true;
    } else if (!current) {
      camera = previous;
    }
    resolved = true;
    return select;
  }

  Matrix4 shaderCaptureReferenceTransform(const ShaderCameraPose& captured, const ShaderCameraPose& target) {
    if (captured.worldToView == target.worldToView && captured.viewToProjection == target.viewToProjection) {
      return Matrix4();
    }
    // A projection without a perspective divide or with a zero scale cannot be undone, and the correction stays identity.
    const Matrix4& projection = target.viewToProjection;
    if (std::abs(projection[2].w) < 1e-6f || std::abs(projection[0].x) < 1e-6f || std::abs(projection[1].y) < 1e-6f) {
      return Matrix4();
    }
    const Matrix4d clip = preciseMatrix(captured.viewToProjection) * preciseMatrix(captured.worldToView);
    const Matrix4 result = captureMatrix(inverseAffine(preciseMatrix(target.worldToView)) * unprojectPrecise(clip, projection));
    for (uint32_t column = 0; column < 4; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        if (!std::isfinite(result[column][row])) {
          return Matrix4();
        }
      }
    }
    return result;
  }

  void ShaderCameraStatistics::observe(const Matrix4& matrix, uint64_t shader) {
    ++draws;
    auto& vote = frameValues[XXH3_64bits(&matrix, sizeof(matrix))];
    if (vote.draws++ == 0) {
      vote.matrix = matrix;
      vote.shader = shader;
    } else if (shader != 0 && vote.shader != 0 && shader != vote.shader) {
      vote.multipleShaders = true;
    }
  }

  void ShaderCameraStatistics::finishFrame() {
    if (frameValues.empty()) {
      return;
    }
    ++frames;
    distinctSum += uint32_t(frameValues.size());
    uint32_t dominant = 0;
    uint32_t runnerUp = 0;
    const Vote* pDominant = nullptr;
    for (const auto& [hash, vote] : frameValues) {
      if (vote.draws > dominant) {
        runnerUp = dominant;
        dominant = vote.draws;
        pDominant = &vote;
      } else {
        runnerUp = std::max(runnerUp, vote.draws);
      }
    }
    dominantSum += dominant;
    runnerUpSum += runnerUp;
    if (pDominant != nullptr) {
      dominantMatrix = pDominant->matrix;
      diverseDominantFrames += pDominant->multipleShaders;
    }
    frameValues.clear();
  }

  bool ShaderCameraStatistics::shared() const {
    return frames > 0 && (float(distinctSum) / float(frames) <= 2.5f || uint64_t(dominantSum) * 2 >= draws);
  }

  bool ShaderCameraStatistics::hasCameraConsensus() const {
    return frames >= 60 && (distinctSum == frames ||
      (uint64_t(diverseDominantFrames) * 10 >= uint64_t(frames) * 9 &&
       uint64_t(dominantSum) * 3 >= draws && uint64_t(dominantSum) >= uint64_t(runnerUpSum) * 2));
  }

  bool shaderMatrixIsProjection(const Matrix4& m) {
    if (!shaderMatrixHasPerspective(m)) {
      return false;
    }
    const auto zero = [](float value) { return std::abs(value) < 1e-4f; };
    return !zero(m[0][0]) && !zero(m[1][1]) && zero(m[0][1]) && zero(m[0][2]) && zero(m[0][3]) && zero(m[1][0]) &&
           zero(m[1][2]) && zero(m[1][3]) && std::abs(std::abs(m[2][3]) - 1.f) < 1e-3f && zero(m[3][0]) && zero(m[3][1]) &&
           zero(m[3][3]) && !zero(m[3][2]);
  }

  bool shaderMatrixIsProjectionInEitherLayout(const Matrix4& matrix) {
    return shaderMatrixIsProjection(matrix) || shaderMatrixIsProjection(transpose(matrix));
  }

  bool shaderMatrixIsInverseProjection(const Matrix4& matrix) {
    for (uint32_t column = 0; column < 4; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        if (!std::isfinite(matrix[column][row])) {
          return false;
        }
      }
    }
    // A deferred renderer's unprojection matrix turns clip or screen positions back into view space. Its inverse, in
    // either register layout, is a pure projection.
    const double scale = std::abs(determinant(matrix));
    if (!(scale > 1e-12)) {
      return false;
    }
    return shaderMatrixIsProjectionInEitherLayout(inverse(matrix));
  }

  bool shaderCameraCombinedCandidate(const Matrix4& matrix) {
    return shaderMatrixHasPerspective(matrix) && !shaderMatrixIsProjectionInEitherLayout(matrix) &&
      !shaderMatrixIsInverseProjection(matrix);
  }

  bool splitShaderCamera(const Matrix4& combined, Matrix4& worldToView, Matrix4& viewToProjection) {
    if (!shaderMatrixHasPerspective(combined)) {
      return false;
    }
    const auto row = [&](uint32_t j) {
      return Vector4(combined[0][j], combined[1][j], combined[2][j], combined[3][j]);
    };
    const Vector4 clipW = row(3);
    if (std::abs(length(clipW.xyz()) - 1.f) > 1e-2f) {
      return false;
    }
    const float shiftX = dot(row(0).xyz(), clipW.xyz());
    const float shiftY = dot(row(1).xyz(), clipW.xyz());
    const Vector4 scaledX = row(0) - clipW * shiftX;
    const Vector4 scaledY = row(1) - clipW * shiftY;
    const float sx = length(scaledX.xyz());
    const float sy = length(scaledY.xyz());
    if (sx < 1e-4f || sy < 1e-4f) {
      return false;
    }
    const Vector4 viewX = scaledX / sx;
    const Vector4 viewY = scaledY / sy;
    if (std::abs(dot(viewX.xyz(), viewY.xyz())) > 1e-2f || std::abs(dot(viewX.xyz(), clipW.xyz())) > 1e-2f ||
        std::abs(dot(viewY.xyz(), clipW.xyz())) > 1e-2f) {
      return false;
    }
    // Keep a proper camera rotation and put the handedness in the projection's clip-W term.
    const float sign = dot(cross(viewX.xyz(), viewY.xyz()), clipW.xyz()) < 0.f ? -1.f : 1.f;
    const Vector4 viewZ = clipW * sign;
    const float a = dot(row(2).xyz(), viewZ.xyz());
    const float b = row(2).w - a * viewZ.w;
    if (!std::isfinite(b) || std::abs(b) <= 1e-6f) {
      return false;
    }
    for (uint32_t column = 0; column < 4; ++column) {
      worldToView[column] = Vector4(viewX[column], viewY[column], viewZ[column], column == 3 ? 1.f : 0.f);
    }
    viewToProjection[0] = Vector4(sx, 0.f, 0.f, 0.f);
    viewToProjection[1] = Vector4(0.f, sy, 0.f, 0.f);
    viewToProjection[2] = Vector4(shiftX * sign, shiftY * sign, a, sign);
    viewToProjection[3] = Vector4(0.f, 0.f, b, 0.f);
    return true;
  }

  namespace {
    bool validScenePlacement(const Matrix4& matrix) {
      for (uint32_t column = 0; column < 4; ++column) {
        for (uint32_t row = 0; row < 4; ++row) {
          if (!std::isfinite(matrix[column][row])) {
            return false;
          }
        }
      }
      return std::abs(matrix[0].w) < 1e-4f && std::abs(matrix[1].w) < 1e-4f &&
        std::abs(matrix[2].w) < 1e-4f && std::abs(matrix[3].w - 1.f) < 1e-4f &&
        std::abs(dot(cross(matrix[0].xyz(), matrix[1].xyz()), matrix[2].xyz())) > 1e-8f;
    }

    bool nearScenePlacement(const Matrix4& a, const Matrix4& b) {
      for (uint32_t column = 0; column < 4; ++column) {
        for (uint32_t row = 0; row < 4; ++row) {
          const float tolerance = column == 3 && row < 3 ? 0.05f : 1e-3f;
          if (std::abs(a[column][row] - b[column][row]) > tolerance) {
            return false;
          }
        }
      }
      return true;
    }

    float sceneRigidityError(const Matrix4& matrix) {
      if (!validScenePlacement(matrix)) { return std::numeric_limits<float>::infinity(); }
      const Vector3 x = matrix[0].xyz(), y = matrix[1].xyz(), z = matrix[2].xyz();
      if (dot(cross(x, y), z) <= 0.f) { return std::numeric_limits<float>::infinity(); }
      return std::max({ std::abs(lengthSqr(x) - 1.f), std::abs(lengthSqr(y) - 1.f),
        std::abs(lengthSqr(z) - 1.f), std::abs(dot(x, y)), std::abs(dot(x, z)), std::abs(dot(y, z)) });
    }

    bool rigidSceneMotion(const Matrix4& matrix) {
      return sceneRigidityError(matrix) < 1e-2f;
    }

    uint32_t sceneMotionMajority(const std::vector<Matrix4>& samples, Matrix4& winner) {
      uint32_t balance = 0;
      for (const auto& matrix : samples) {
        if (balance == 0) {
          winner = matrix;
          balance = 1;
        } else if (nearScenePlacement(winner, matrix)) {
          ++balance;
        } else {
          --balance;
        }
      }
      return uint32_t(std::count_if(samples.begin(), samples.end(), [&](const Matrix4& matrix) {
        return nearScenePlacement(winner, matrix);
      }));
    }
  }

  void ShaderSceneMotion::observe(uint64_t source, const Matrix4& placement) {
    if (source == 0 || !validScenePlacement(placement)) {
      return;
    }
    constexpr size_t kMaxSources = 8192;
    auto found = m_current.find(source);
    if (found != m_current.end()) {
      found->second.ambiguous |= !nearScenePlacement(found->second.placement, placement);
    } else if (m_current.size() < kMaxSources) {
      m_current.emplace(source, Sample { placement, false });
    }
  }

  ShaderSceneMotion::Result ShaderSceneMotion::finishFrame() {
    Result result;
    result.sources = uint32_t(m_current.size());
    std::vector<Matrix4> translations, motions;
    translations.reserve(m_current.size());
    motions.reserve(m_current.size());
    for (const auto& [source, sample] : m_current) {
      if (sample.ambiguous) {
        ++result.ambiguous;
        continue;
      }
      Matrix4 translation;
      translation[3] = sample.placement[3];
      if (nearScenePlacement(translation, sample.placement)) {
        translations.push_back(sample.placement);
      }
      const auto previous = m_previous.find(source);
      if (previous == m_previous.end() || previous->second.ambiguous) {
        continue;
      }
      ++result.matched;
      const Matrix4 delta = captureMatrix(preciseMatrix(sample.placement) * inverseAffine(preciseMatrix(previous->second.placement)));
      if (rigidSceneMotion(delta)) {
        motions.push_back(delta);
      }
    }
    result.rigid = uint32_t(motions.size());
    result.translationVotes = sceneMotionMajority(translations, result.translation);
    result.motionVotes = sceneMotionMajority(motions, result.motion);
    result.commonMotion = result.motionVotes >= 3 && uint64_t(result.motionVotes) * 4 >= uint64_t(result.matched) * 3;
    m_previous.swap(m_current);
    m_current.clear();
    return result;
  }

  void ShaderSceneMotion::reset() {
    m_current.clear();
    m_previous.clear();
  }

  namespace {
    bool sameCaptureProjection(const Matrix4& a, const Matrix4& b) {
      // Clip Z is not used by unprojectPrecise, so near/far differences are one position-recovery candidate.
      const float valuesA[] = { a[0].x, a[1].y, a[2].x, a[2].y, a[2].w, a[3].x, a[3].y };
      const float valuesB[] = { b[0].x, b[1].y, b[2].x, b[2].y, b[2].w, b[3].x, b[3].y };
      for (uint32_t i = 0; i < 7; ++i) {
        if (std::abs(valuesA[i] - valuesB[i]) > 1e-3f * std::max({ std::abs(valuesA[i]), std::abs(valuesB[i]), 1.f })) {
          return false;
        }
      }
      return true;
    }

  }

  void ShaderProjectionResolver::observeProjection(const Matrix4& projection, bool supplied) {
    if (!shaderMatrixIsProjection(projection)) { return; }
    for (auto& candidate : m_candidates) {
      if (sameCaptureProjection(candidate.projection, projection)) {
        candidate.lastFrame = m_frame;
        candidate.supplied |= supplied;
        return;
      }
    }
    constexpr size_t kMaxCandidates = 8;
    if (m_candidates.size() == kMaxCandidates) {
      auto oldest = m_candidates.end();
      for (auto it = m_candidates.begin(); it != m_candidates.end(); ++it) {
        if (m_validated && sameCaptureProjection(it->projection, m_projection)) { continue; }
        // Model-derived variants must not evict a recently supplied camera projection.
        if (!supplied && it->supplied && m_frame - it->lastFrame < 120) { continue; }
        if (oldest == m_candidates.end() || (oldest->supplied && !it->supplied) ||
            (oldest->supplied == it->supplied && it->lastFrame < oldest->lastFrame)) { oldest = it; }
      }
      if (oldest == m_candidates.end()) { return; }
      m_candidates.erase(oldest);
    }
    m_candidates.push_back(Candidate { projection, m_frame, supplied });
  }

  void ShaderProjectionResolver::observe(uint64_t source, const Matrix4& objectToProjection) {
    if (source == 0 || !shaderMatrixHasPerspective(objectToProjection)) { return; }
    const auto found = m_current.find(source);
    if (found != m_current.end()) {
      // A shared mesh drawn at multiple placements cannot identify a frame-to-frame object on its own.
      found->second.ambiguous |= found->second.clip != objectToProjection;
      return;
    }
    constexpr size_t kMaxSources = 1024;
    if (m_current.size() >= kMaxSources) { return; }
    Sample sample;
    sample.clip = objectToProjection;
    const auto previous = m_previous.find(source);
    if (previous != m_previous.end() && !previous->second.ambiguous) {
      sample.preferred = previous->second.preferred;
      sample.hasPreferred = previous->second.hasPreferred;
    }
    m_current.emplace(source, sample);
    Matrix4 view, projection;
    if (splitShaderCamera(objectToProjection, view, projection)) { observeProjection(projection, false); }
  }

  ShaderProjectionResolver::Result ShaderProjectionResolver::finishFrame() {
    Result result;
    result.candidates = uint32_t(m_candidates.size());
    struct Pair { uint64_t source; Matrix4 current, previous; };
    std::vector<Pair> pairs;
    pairs.reserve(m_current.size());
    for (const auto& [source, sample] : m_current) {
      const auto previous = m_previous.find(source);
      if (!sample.ambiguous && previous != m_previous.end() && !previous->second.ambiguous) {
        pairs.push_back({ source, sample.clip, previous->second.clip });
      }
    }
    result.matched = uint32_t(pairs.size());
    const float infinity = std::numeric_limits<float>::infinity();
    std::vector<std::vector<float>> errors(m_candidates.size(), std::vector<float>(pairs.size(), infinity));
    std::vector<float> medians(m_candidates.size(), infinity);
    std::vector<uint32_t> supports(m_candidates.size(), 0);
    size_t best = 0;
    for (size_t c = 0; c < m_candidates.size(); ++c) {
      const auto& projection = m_candidates[c].projection;
      for (size_t i = 0; i < pairs.size(); ++i) {
        const Matrix4d current = unprojectPrecise(preciseMatrix(pairs[i].current), projection);
        const Matrix4d previous = unprojectPrecise(preciseMatrix(pairs[i].previous), projection);
        if (!validScenePlacement(captureMatrix(current)) || !validScenePlacement(captureMatrix(previous))) { continue; }
        errors[c][i] = sceneRigidityError(captureMatrix(current * inverseAffine(previous)));
        supports[c] += errors[c][i] < 1e-2f ? 1 : 0;
      }
      if (!pairs.empty()) {
        auto sorted = errors[c];
        auto middle = sorted.begin() + sorted.size() / 2;
        std::nth_element(sorted.begin(), middle, sorted.end());
        medians[c] = *middle;
      }
      const bool eligible = supports[c] * 4 >= result.matched * 3;
      const bool bestEligible = supports[best] * 4 >= result.matched * 3;
      if ((eligible && (!bestEligible || medians[c] < medians[best])) ||
          (!eligible && !bestEligible && supports[c] > supports[best])) { best = c; }
      result.scores[c] = { 2.f * std::atan(1.f / std::abs(projection[1].y)) * 57.2957795f, medians[c], supports[c] };
    }
    if (!m_candidates.empty()) {
      result.support = supports[best];
      result.error = medians[best];
      result.runnerError = infinity;
      for (size_t c = 0; c < m_candidates.size(); ++c) {
        if (c != best) {
          result.runnerUp = std::max(result.runnerUp, supports[c]);
          result.runnerError = std::min(result.runnerError, medians[c]);
        }
      }
      // A numerical floor prevents stationary/translation-only rounding noise from identifying a projection.
      const auto separatedError = [](float error, float runner) {
        return std::isfinite(error) && (!std::isfinite(runner) || runner - error >= std::max(1e-5f, runner * 0.25f));
      };
      const bool decisive = m_candidates.size() >= 2 && result.matched >= 8 && result.support * 4 >= result.matched * 3 &&
        (result.support >= result.runnerUp + std::max(3u, result.matched / 4) || separatedError(result.error, result.runnerError));
      if (decisive) {
        const auto& winner = m_candidates[best].projection;
        m_pendingFrames = m_pendingFrames != 0 && sameCaptureProjection(m_pending, winner) ? m_pendingFrames + 1 : 1;
        m_pending = winner;
        if (m_pendingFrames >= 3) {
          result.changed = !m_validated || !sameCaptureProjection(m_projection, winner);
          m_validated = true;
          m_projection = winner;
        }
        // Secondary projections need their own evidence; a scene majority cannot overwrite them.
        if (m_validated && sameCaptureProjection(m_projection, winner)) {
          for (size_t i = 0; i < pairs.size(); ++i) {
            size_t choice = best;
            float sourceRunner = infinity;
            for (size_t c = 0; c < m_candidates.size(); ++c) {
              if (errors[c][i] < errors[choice][i]) { choice = c; }
            }
            for (size_t c = 0; c < m_candidates.size(); ++c) {
              if (c != choice) { sourceRunner = std::min(sourceRunner, errors[c][i]); }
            }
            if (errors[choice][i] < 1e-2f && separatedError(errors[choice][i], sourceRunner) &&
                (choice == best || m_candidates[choice].supplied)) {
              auto& sample = m_current.at(pairs[i].source);
              sample.preferred = m_candidates[choice].projection;
              sample.hasPreferred = true;
            }
          }
        }
      } else {
        m_pendingFrames = 0;
      }
      bool bad = false;
      if (m_validated && result.matched >= 8) {
        for (size_t c = 0; c < m_candidates.size(); ++c) {
          if (sameCaptureProjection(m_candidates[c].projection, m_projection)) { bad = supports[c] * 4 < result.matched * 3; }
        }
      }
      m_badFrames = bad ? m_badFrames + 1 : 0;
      if (m_badFrames >= 3) {
        m_validated = false;
        result.changed = true;
        m_pendingFrames = 0;
        for (auto& [source, sample] : m_current) { sample.hasPreferred = false; }
      }
    }
    m_emptyFrames = m_current.empty() ? m_emptyFrames + 1 : 0;
    if (m_emptyFrames >= 120) { reset(); }
    m_previous.swap(m_current);
    m_current.clear();
    ++m_frame;
    result.pendingFrames = m_pendingFrames;
    result.badFrames = m_badFrames;
    result.validated = m_validated;
    return result;
  }

  Matrix4 ShaderProjectionResolver::projectionFor(uint64_t source, const Matrix4& clip, const Matrix4& fallback) const {
    if (!m_validated) { return fallback; }
    const auto known = m_previous.find(source);
    if (known != m_previous.end() && !known->second.ambiguous && known->second.hasPreferred) {
      return known->second.preferred;
    }
    Matrix4 view, own;
    if (splitShaderCamera(clip, view, own)) {
      for (const auto& candidate : m_candidates) {
        if (sameCaptureProjection(own, candidate.projection)) { return candidate.projection; }
      }
    }
    return m_projection;
  }

  bool ShaderProjectionResolver::supportsView(const Matrix4& worldToView) const {
    if (!m_validated || !validScenePlacement(worldToView)) { return false; }
    uint32_t support = 0;
    for (const auto& [source, sample] : m_previous) {
      if (sample.ambiguous) { continue; }
      Matrix4 view, projection;
      if (!splitShaderCamera(sample.clip, view, projection) || !sameCaptureProjection(projection, m_projection)) { continue; }
      bool sameRotation = true;
      for (uint32_t column = 0; column < 3; ++column) {
        for (uint32_t row = 0; row < 3; ++row) {
          sameRotation &= std::abs(view[column][row] - worldToView[column][row]) <= 1e-3f;
        }
      }
      if (sameRotation && ++support >= 3) { return true; }
    }
    return false;
  }

  void ShaderProjectionResolver::reset() {
    m_candidates.clear();
    m_current.clear();
    m_previous.clear();
    m_validated = false;
    m_pendingFrames = 0;
    m_emptyFrames = 0;
    m_badFrames = 0;
  }

  bool shaderObjectFollowsCamera(const Matrix4& objectToWorld, const Matrix4& worldToView) {
    const Vector3 cameraPosition = inverseAffine(worldToView)[3].xyz();
    const float scale = std::max({ length(objectToWorld[0].xyz()), length(objectToWorld[1].xyz()), length(objectToWorld[2].xyz()) });
    return length(cameraPosition) > 0.f &&
      length(objectToWorld[3].xyz() - cameraPosition) <= std::max(0.05f, 0.001f * scale);
  }

  Matrix4 shaderObjectToWorld(const Matrix4& objectToProjection, const Matrix4& worldToView,
                             const Matrix4& viewToProjection, const Matrix4* pWorldToProjection) {
    if (pWorldToProjection != nullptr && objectToProjection == *pWorldToProjection) {
      return Matrix4();
    }
    return captureMatrix(inverseAffine(preciseMatrix(worldToView)) *
                         unprojectPrecise(preciseMatrix(objectToProjection), viewToProjection));
  }

  namespace {
    // True for a rotation with one uniform scale, whatever the translation.
    bool isRigidPlacement(const Matrix4& transform) {
      const Vector3 axes[3] = { transform[0].xyz(), transform[1].xyz(), transform[2].xyz() };
      const float lengths[3] = { length(axes[0]), length(axes[1]), length(axes[2]) };
      const float shortest = std::min({ lengths[0], lengths[1], lengths[2] });
      const float longest = std::max({ lengths[0], lengths[1], lengths[2] });
      if (!(shortest > 0.f) || !(longest <= 1.01f * shortest)) {
        return false;
      }
      const float limit = 0.01f * longest * longest;
      return std::abs(dot(axes[0], axes[1])) <= limit && std::abs(dot(axes[0], axes[2])) <= limit &&
             std::abs(dot(axes[1], axes[2])) <= limit;
    }

    // The error of a camera position read back from a combined matrix, which grows with its distance from the origin.
    float shaderEyeTolerance(const Vector3& eye) {
      return 0.02f + 2e-5f * length(eye);
    }

    // The camera of a clip matrix that projects positions relative to the eye.
    bool splitRelativeCamera(const Matrix4& clip, const Vector3& eye, ShaderCameraPose& camera) {
      return splitShaderCamera(clip * Matrix4(-eye), camera.worldToView, camera.viewToProjection);
    }

    // The same view direction, roll and projection, whatever the position.
    bool sameShaderViewAxes(const ShaderCameraPose& a, const ShaderCameraPose& b) {
      constexpr float kAxisTolerance = 2e-3f;
      for (uint32_t column = 0; column < 3; ++column) {
        if (!(length(a.worldToView[column].xyz() - b.worldToView[column].xyz()) <= kAxisTolerance)) {
          return false;
        }
      }
      for (uint32_t axis = 0; axis < 2; ++axis) {
        const float scale = a.viewToProjection[axis][axis];
        if (!(std::abs(scale - b.viewToProjection[axis][axis]) <= kAxisTolerance * std::abs(scale))) {
          return false;
        }
      }
      return similarShaderProjection(a.viewToProjection, b.viewToProjection);
    }

    bool sameCamera(const ShaderDrawnCamera& known, const ShaderCameraPose& camera) {
      return length(known.eye - inverseAffine(camera.worldToView)[3].xyz()) <= shaderEyeTolerance(known.eye) &&
        sameShaderViewAxes(known.camera, camera);
    }

    void addCamera(std::vector<ShaderDrawnCamera>& cameras, const ShaderCameraPose& camera, uint64_t shader) {
      const Vector3 eye = inverseAffine(camera.worldToView)[3].xyz();
      if (!std::isfinite(eye.x) || !std::isfinite(eye.y) || !std::isfinite(eye.z)) {
        return;
      }
      for (ShaderDrawnCamera& known : cameras) {
        if (sameCamera(known, camera)) {
          known.shared = known.shared || known.shader != shader;
          ++known.draws;
          return;
        }
      }
      constexpr size_t kMaxCameras = 32;
      if (cameras.size() < kMaxCameras) {
        cameras.push_back({ camera, eye, shader, 1, false });
      }
    }

    bool hasRegister(const uint64_t* pMask, uint32_t reg) {
      return ((pMask[reg / 64] >> (reg % 64)) & 1u) != 0;
    }

    // The rounding of a world value made from a camera-relative one and the camera position.
    float shaderWorldRounding(const Vector3& eye) {
      return 1e-3f + 4e-6f * length(eye);
    }

    bool sameWorldValue(const Vector4& a, const Vector4& b, float rounding) {
      return length(a.xyz() - b.xyz()) <= rounding + 4e-6f * length(a.xyz()) && a.w == b.w;
    }

    Vector4 worldValue(const Vector4& value, const Vector3& eye, float eyeScale) {
      return Vector4(value.xyz() + eye * eyeScale, value.w);
    }
  }

  ShaderRelativeClip solveShaderRelativeClip(const Matrix4& clip, const Matrix4& worldToView, const Matrix4& viewToProjection) {
    if (!shaderMatrixHasPerspective(clip)) {
      return {};
    }
    const Matrix4d m = preciseMatrix(clip);
    const Matrix4d main = preciseMatrix(viewToProjection) * preciseMatrix(worldToView);
    if (std::abs(determinant(main)) < 1e-30) {
      return {};
    }
    const Matrix4d inverseMain = inverse(main);

    // Positions relative to the camera share the camera's axes, and only the fourth column differs.
    double axisScale = 0.0;
    double axisDifference = 0.0;
    for (uint32_t column = 0; column < 3; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        axisScale = std::max(axisScale, std::abs(main[column][row]));
        axisDifference = std::max(axisDifference, std::abs(m[column][row] - main[column][row]));
      }
    }
    ShaderRelativeClip result;
    Matrix4d transform;
    double lastRow[3] = {};
    double scale = 1.0;
    if (axisDifference <= 1e-5 * axisScale) {
      const Vector4d offset = inverseMain * m[3];
      if (std::abs(offset.w - 1.0) <= 1e-3) {
        transform[3] = Vector4d(offset.x / offset.w, offset.y / offset.w, offset.z / offset.w, 1.0);
        result.exact = true;
      }
    }
    if (!result.exact) {
      transform = inverseMain * m;
      scale = transform[3][3];
      if (!std::isfinite(scale) || std::abs(scale) < 1e-12) {
        return {};
      }
      transform = transform * (1.0 / scale);
      for (uint32_t column = 0; column < 3; ++column) {
        lastRow[column] = transform[column].w;
        transform[column].w = 0.0;
      }
      transform[3].w = 1.0;
    }

    // The camera times the transform must give the clip matrix back, row by row. This rejects a projection of the draw's own.
    // A clip matrix built in single precision leaves rounding in the last row of the transform, which was set to 0, 0, 0, 1.
    // The camera's fourth column scales that rounding, so far from the origin it needs a tolerance of its own.
    const Matrix4d reproduced = main * transform * scale;
    constexpr double kRoundingTerms = 2.0 * double(std::numeric_limits<float>::epsilon());
    double lastRowRounding[4] = {};
    double overall = 0.0;
    for (uint32_t column = 0; column < 4; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        overall = std::max(overall, std::abs(m[column][row]));
        if (!result.exact && column < 3) {
          lastRowRounding[column] += kRoundingTerms * std::abs(inverseMain[row][3] * m[column][row]);
        }
      }
    }
    for (uint32_t row = 0; row < 4; ++row) {
      double rowScale = 0.0;
      for (uint32_t column = 0; column < 4; ++column) {
        rowScale = std::max(rowScale, std::abs(m[column][row]));
      }
      const double rowTolerance = 1e-3 * std::max(rowScale, 1e-6 * overall);
      for (uint32_t column = 0; column < 4; ++column) {
        const double tolerance = rowTolerance + std::abs(main[3][row]) * lastRowRounding[column];
        if (!(std::abs(reproduced[column][row] - m[column][row]) <= tolerance)) {
          return {};
        }
      }
    }
    // Far from the origin, leaving out the division by the last row would bend the axes toward the camera's position.
    for (uint32_t column = 0; column < 3; ++column) {
      transform[column] = transform[column] - Vector4d(transform[3].x, transform[3].y, transform[3].z, 0.0) * lastRow[column];
    }
    result.objectToWorld = captureMatrix(transform);
    // Dividing out a camera with another field of view leaves a scale across the view, which would stretch the mesh.
    if (!isRigidPlacement(result.objectToWorld)) {
      return {};
    }
    result.accepted = true;
    return result;
  }

  int32_t findShaderEyeRegister(const Vector4* pRegisters, uint32_t count, const uint64_t* pMask, const Vector3& eye, bool unique) {
    // Unused registers hold zero, so they are no evidence for a camera at the origin.
    if (!(length(eye) > 1e-2f)) {
      return -1;
    }
    const float reach = shaderEyeTolerance(eye);
    const float rounding = shaderWorldRounding(eye);
    int32_t nearest = -1;
    float nearestDistance = reach;
    for (uint32_t reg = 0; reg < count; ++reg) {
      if (!hasRegister(pMask, reg)) {
        continue;
      }
      const float distance = length(pRegisters[reg].xyz() - eye);
      if (!(distance <= reach)) {
        continue;
      }
      if (unique && nearest >= 0 && length(pRegisters[reg].xyz() - pRegisters[nearest].xyz()) > rounding) {
        return -1;
      }
      if (nearest < 0 || distance < nearestDistance) {
        nearest = int32_t(reg);
        nearestDistance = distance;
      }
    }
    return nearest;
  }

  bool shaderCameraAtOrigin(const Matrix4& combined, const Vector3& sceneEye) {
    Matrix4 worldToView;
    Matrix4 viewToProjection;
    return length(sceneEye) > 1.f && splitShaderCamera(combined, worldToView, viewToProjection) &&
      length(inverseAffine(worldToView)[3].xyz()) < 1e-2f;
  }

  void ShaderFrameCameras::record(const ShaderCameraPose& camera, uint64_t shader) {
    addCamera(m_cameras, camera, shader);
  }

  int32_t ShaderFrameCameras::confirmEye(const Matrix4& clip, uint64_t shader, const Vector4* pRegisters, uint32_t count,
                                         const uint64_t* pMask, int32_t learned, ShaderCameraPose& camera) const {
    ShaderCameraPose atOrigin;
    if (m_cameras.empty() || !splitRelativeCamera(clip, Vector3(0.f), atOrigin)) {
      return -1;
    }
    for (const ShaderDrawnCamera& known : m_cameras) {
      if ((known.shader == shader && !known.shared) || !sameShaderViewAxes(known.camera, atOrigin)) {
        continue;
      }
      const float tolerance = shaderEyeTolerance(known.eye);
      const bool learnedHolds = learned >= 0 && uint32_t(learned) < count && length(pRegisters[learned].xyz() - known.eye) <= tolerance;
      const int32_t reg = learnedHolds ? learned : findShaderEyeRegister(pRegisters, count, pMask, known.eye, true);
      // A clip matrix that takes world positions gives a camera somewhere else, and is refused here.
      if (reg >= 0 && splitRelativeCamera(clip, pRegisters[reg].xyz(), camera) &&
          length(inverseAffine(camera.worldToView)[3].xyz() - known.eye) <= 2.f * tolerance) {
        return reg;
      }
    }
    return -1;
  }

  void ShaderCameraHandover::record(const ShaderCameraPose& camera, uint64_t shader, bool mainProjection) {
    ++m_draws;
    m_mainDraws += mainProjection ? 1 : 0;
    addCamera(mainProjection ? m_mainCameras : m_otherCameras, camera, shader);
  }

  const ShaderCameraPose* ShaderCameraHandover::movedPlanes(const ShaderCameraPose& main) const {
    // A first object with a projection of its own does not decide alone.
    constexpr uint32_t kMinDraws = 4;
    if (m_mainDraws != 0 || m_draws < kMinDraws || m_otherCameras.size() != 1 || !m_otherCameras[0].shared ||
        m_otherCameras[0].draws != m_draws) {
      return nullptr;
    }
    // Only the row that gives clip z follows the near and far plane.
    const ShaderCameraPose& camera = m_otherCameras[0].camera;
    constexpr float kTolerance = 1e-3f;
    for (uint32_t column = 0; column < 4; ++column) {
      for (const uint32_t row : { 0u, 1u, 3u }) {
        if (std::abs(camera.viewToProjection[column][row] - main.viewToProjection[column][row]) > kTolerance) {
          return nullptr;
        }
      }
    }
    for (const Matrix4& beside : m_besideMain) {
      if (similarShaderProjection(beside, camera.viewToProjection)) {
        return nullptr;
      }
    }
    return &camera;
  }

  void ShaderCameraHandover::takeMovedPlanes() {
    m_mainCameras.swap(m_otherCameras);
    m_otherCameras.clear();
    m_mainDraws = m_draws;
  }

  bool ShaderCameraHandover::onlyView(const ShaderCameraPose& camera) const {
    return m_oneView && m_mainCameras.size() == 1 && sameCamera(m_mainCameras[0], camera);
  }

  std::vector<ShaderDrawnCamera> ShaderCameraHandover::mainVotes() const {
    std::vector<ShaderDrawnCamera> votes;
    for (const ShaderDrawnCamera& camera : m_mainCameras) {
      if (camera.shared) {
        votes.push_back(camera);
      }
    }
    return votes;
  }

  const ShaderDrawnCamera* ShaderCameraHandover::finishFrame() {
    const ShaderDrawnCamera* pBest = nullptr;
    for (const ShaderDrawnCamera& camera : m_otherCameras) {
      if (camera.shared && (pBest == nullptr || camera.draws > pBest->draws)) {
        pBest = &camera;
      }
    }
    if (pBest != nullptr && pBest->draws * 2 > m_draws) {
      ++m_majorityFrames;
      const bool fewDraws = pBest->draws * 4 < m_lastMainDraws;
      if (m_majorityFrames < (fewDraws ? kFewDrawsFrames : m_mainDraws == 0 ? 1 : kMajorityFrames)) {
        pBest = nullptr;
      }
    } else {
      pBest = nullptr;
      m_majorityFrames = 0;
    }

    m_besideMain.clear();
    if (pBest != nullptr) {
      m_majorityFrames = 0;
      m_lastMainDraws = pBest->draws;
    } else if (m_mainDraws != 0) {
      m_lastMainDraws = m_mainDraws;
      for (const ShaderDrawnCamera& camera : m_otherCameras) {
        m_besideMain.push_back(camera.camera.viewToProjection);
      }
    }
    if (!m_mainCameras.empty()) {
      m_oneView = m_mainCameras.size() == 1 && m_mainCameras[0].shared;
    }
    return pBest;
  }

  void ShaderCameraHandover::reset() {
    m_mainCameras.clear();
    m_otherCameras.clear();
    m_draws = 0;
    m_mainDraws = 0;
  }

  bool shaderCamerasNear(const Matrix4& worldToView, const Matrix4& reference, float maxDistance, float minFacing) {
    const Matrix4 viewToWorld = inverseAffine(worldToView);
    const Matrix4 referenceViewToWorld = inverseAffine(reference);
    const float distance = length(viewToWorld[3].xyz() - referenceViewToWorld[3].xyz());
    const float facing = dot(normalize(viewToWorld[2].xyz()), normalize(referenceViewToWorld[2].xyz()));
    return distance < maxDistance && facing > minFacing;
  }

  bool shaderCameraInMotion(const Matrix4& worldToView, const Matrix4& main, const Matrix4* pPrevious) {
    if (shaderCamerasNear(worldToView, main, 1.f, 0.99f)) {
      return true;
    }
    if (pPrevious == nullptr) {
      return false;
    }
    const Matrix4 mainToWorld = inverseAffine(main);
    const Matrix4 previousToWorld = inverseAffine(*pPrevious);
    const float speed = length(mainToWorld[3].xyz() - previousToWorld[3].xyz());
    const float turn = std::acos(std::clamp(dot(normalize(mainToWorld[2].xyz()), normalize(previousToWorld[2].xyz())), -1.f, 1.f));
    // A cut jumps further than a camera moves in a frame, and its first frame is not followed.
    if (speed > 50.f || turn > 0.8f) {
      return false;
    }
    // The camera keeps its last frame's motion: the same step from the main camera again.
    const Matrix4 predicted = main * inverseAffine(*pPrevious) * main;
    const float maxDistance = 1.f + 2.f * speed;
    const float minFacing = std::cos(std::min(0.6f, 0.15f + 2.f * turn));
    return shaderCamerasNear(worldToView, predicted, maxDistance, minFacing) ||
           shaderCamerasNear(worldToView, main, maxDistance, minFacing);
  }

  ShaderEyeRegisters::Sample& ShaderEyeRegisters::findCopy(Source& source, const Learned& learned, const Vector3& eye,
                                                           const Vector4* pRegisters, uint32_t count, const uint64_t* pMask) {
    std::vector<Sample>& copies = source.copies;
    if (source.frame != m_frame) {
      source.frame = m_frame;
      source.next = 0;
    }
    const size_t first = source.next++;

    const float rounding = shaderWorldRounding(eye);
    for (size_t i = 0; i < copies.size() && !learned.registers.empty(); ++i) {
      const size_t index = (first + i) % copies.size();
      Sample& sample = copies[index];
      if (sample.lastFrame == m_frame) {
        continue;
      }
      bool compared = false;
      bool same = true;
      for (const uint32_t reg : learned.registers) {
        if (reg < count && hasRegister(pMask, reg) && hasRegister(sample.valid.data(), reg)) {
          compared = true;
          same = sameWorldValue(worldValue(pRegisters[reg], eye, learned.eyeScale[reg]), sample.world[reg], rounding);
          if (!same) {
            break;
          }
        }
      }
      if (compared && same) {
        source.next = index + 1;
        return sample;
      }
    }

    // Before anything is learned, only the draw order tells copies apart.
    if (learned.registers.empty() && first < copies.size() && copies[first].lastFrame != m_frame) {
      return copies[first];
    }

    // The draw is new or has moved, so it takes over a sample that no copy used in this frame or the last one.
    constexpr size_t kMaxCopies = 1024;
    Sample* pOldest = nullptr;
    for (Sample& sample : copies) {
      if (pOldest == nullptr || sample.lastFrame < pOldest->lastFrame) {
        pOldest = &sample;
      }
    }
    if (pOldest != nullptr && (pOldest->lastFrame + 1 < m_frame || copies.size() >= kMaxCopies)) {
      *pOldest = Sample();
      return *pOldest;
    }
    copies.emplace_back();
    return copies.back();
  }

  std::vector<std::pair<uint32_t, Vector4>> ShaderEyeRegisters::stabilize(uint64_t shader, uint64_t source, const Vector3& eye,
                                                                          const Vector4* pRegisters, uint32_t count,
                                                                          const uint64_t* pMask) {
    count = std::min(count, kRegisters);
    Learned& learned = m_shaders[shader];
    Sample& sample = findCopy(m_sources[source], learned, eye, pRegisters, count, pMask);
    sample.lastFrame = m_frame;

    // A register whose change is the camera's move, or its negation, follows the camera.
    const float rounding = shaderWorldRounding(eye);
    const Vector3 move = eye - sample.eye;
    const float distance = length(move);
    if (sample.raw.size() == count && distance > 4.f * rounding) {
      const float tolerance = rounding + 1e-3f * distance;
      for (uint32_t reg = 0; reg < count; ++reg) {
        if (learned.eyeScale[reg] != 0 || !hasRegister(pMask, reg)) {
          continue;
        }
        const Vector3 change = pRegisters[reg].xyz() - sample.raw[reg].xyz();
        if (length(change + move) <= tolerance) {
          learned.eyeScale[reg] = 1;
        } else if (length(change - move) <= tolerance) {
          learned.eyeScale[reg] = -1;
        } else {
          continue;
        }
        learned.registers.insert(std::lower_bound(learned.registers.begin(), learned.registers.end(), reg), reg);
      }
    }
    sample.eye = eye;
    sample.raw.assign(pRegisters, pRegisters + count);
    sample.world.resize(count);

    std::vector<std::pair<uint32_t, Vector4>> stable;
    for (const uint32_t reg : learned.registers) {
      if (reg >= count || !hasRegister(pMask, reg)) {
        continue;
      }
      const Vector4 value = worldValue(pRegisters[reg], eye, learned.eyeScale[reg]);
      if (!hasRegister(sample.valid.data(), reg) || !sameWorldValue(value, sample.world[reg], rounding)) {
        sample.world[reg] = value;
        sample.valid[reg / 64] |= uint64_t(1) << (reg % 64);
      }
      stable.emplace_back(reg, sample.world[reg]);
    }
    return stable;
  }

  void ShaderEyeRegisters::finishFrame() {
    ++m_frame;
    // A mesh in a buffer the game refills is a new source in every frame, so sources are forgotten soon.
    constexpr uint32_t kForgetFrames = 60;
    if (m_frame % kForgetFrames != 0) {
      return;
    }
    for (auto it = m_sources.begin(); it != m_sources.end();) {
      it = it->second.frame + kForgetFrames < m_frame ? m_sources.erase(it) : std::next(it);
    }
  }

  Matrix4 loadShaderMatrix(const Vector4* pRegisters, uint32_t registerCount, bool transposed) {
    Matrix4 matrix;
    for (uint32_t row = 0; row < std::min(registerCount, 4u); ++row) {
      matrix[row] = pRegisters[row];
    }
    return transposed ? transpose(matrix) : matrix;
  }

  bool shaderMatrixHasPerspective(const Matrix4& matrix) {
    for (uint32_t column = 0; column < 4; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        if (!std::isfinite(matrix[column][row])) {
          return false;
        }
      }
    }
    return std::abs(matrix[0].w) > 1e-6f || std::abs(matrix[1].w) > 1e-6f || std::abs(matrix[2].w) > 1e-6f;
  }

  bool similarShaderProjection(const Matrix4& a, const Matrix4& b) {
    for (uint32_t row = 0; row < 4; ++row) {
      for (uint32_t column = 0; column < 4; ++column) {
        const float x = a[row][column];
        const float y = b[row][column];
        if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x - y) > 0.05f * std::max({ std::abs(x), std::abs(y), 1e-4f })) {
          return false;
        }
      }
    }
    return true;
  }
}
