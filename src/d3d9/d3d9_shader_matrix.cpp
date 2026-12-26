#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_map>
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

    // Solves main * (a, k) = b for a, with main's x, y and w rows. A perspective clip matrix's depth row is nearly its
    // w row far from the camera, so a float rounding of the game's depth row moves a full inverse's result by tens of
    // units at a distance of 100000, while these three rows give it to the float precision of the input.
    // Returns false when the three rows do not fix the result.
    bool solveWithoutDepth(const Matrix4d& main, const Vector4d& b, double k, Vector3d& a) {
      constexpr uint32_t kRows[3] = { 0, 1, 3 };
      double m[3][3];
      double rhs[3];
      for (uint32_t i = 0; i < 3; ++i) {
        for (uint32_t column = 0; column < 3; ++column) {
          m[i][column] = main[column][kRows[i]];
        }
        rhs[i] = b[kRows[i]] - k * main[3][kRows[i]];
      }
      const auto det3 = [](const double (&x)[3][3]) {
        return x[0][0] * (x[1][1] * x[2][2] - x[1][2] * x[2][1]) - x[0][1] * (x[1][0] * x[2][2] - x[1][2] * x[2][0]) +
               x[0][2] * (x[1][0] * x[2][1] - x[1][1] * x[2][0]);
      };
      double scale = 0.0;
      for (uint32_t i = 0; i < 3; ++i) {
        for (uint32_t column = 0; column < 3; ++column) {
          scale = std::max(scale, std::abs(m[i][column]));
        }
      }
      const double det = det3(m);
      if (!(scale > 0.0) || std::abs(det) <= 1e-9 * scale * scale * scale) {
        return false;
      }
      for (uint32_t column = 0; column < 3; ++column) {
        double replaced[3][3];
        for (uint32_t i = 0; i < 3; ++i) {
          for (uint32_t j = 0; j < 3; ++j) {
            replaced[i][j] = j == column ? rhs[i] : m[i][j];
          }
        }
        a[column] = det3(replaced) / det;
      }
      return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
    }
  }

  bool ShaderCameraReference::resolve(const ShaderCameraPose* pCandidate, const ShaderCameraPose& previous, bool knownSource,
                                      float reach, float minFacing) {
    if (committed) {
      return false;
    }
    bool select = false;
    rejection = Rejection::None;
    if (pCandidate == nullptr) {
      rejection = Rejection::NoCandidate;
    } else if (current && !knownSource) {
      rejection = Rejection::AlreadyCurrent;
    } else if (!similarShaderProjection(pCandidate->viewToProjection, previous.viewToProjection)) {
      rejection = Rejection::Projection;
    } else {
      const Matrix4 candidate = inverseAffine(pCandidate->worldToView);
      const Matrix4 reference = inverseAffine(previous.worldToView);
      const float distance = length(candidate[3].xyz() - reference[3].xyz());
      const float facing = dot(normalize(candidate[2].xyz()), normalize(reference[2].xyz()));
      select = knownSource || (distance < reach && facing > minFacing);
      if (!select) {
        rejection = distance >= reach ? Rejection::Distance : Rejection::Turn;
      }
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

  bool shaderDrawIsSky(bool onFarPlane, const Matrix4* pObjectToWorld, const Matrix4& worldToView) {
    return onFarPlane || (pObjectToWorld != nullptr && shaderObjectFollowsCamera(*pObjectToWorld, worldToView));
  }

  bool shaderClipIsAtCamera(const Matrix4& objectToClip) {
    // World units, along the view and across it. The game's own rounding leaves about a hundredth far from the origin.
    constexpr float kTolerance = 0.05f;
    const auto axis = [&](uint32_t row) { return length(Vector3(objectToClip[0][row], objectToClip[1][row], objectToClip[2][row])); };
    const float depth = axis(3);
    const float across = axis(0);
    const float up = axis(1);
    // An affine matrix has no camera, and a matrix with an empty row draws nothing.
    if (!(depth > 0.f) || !(across > 0.f) || !(up > 0.f)) {
      return false;
    }
    // clip.w is the distance along the view, and the first two rows are the projection's scale times it.
    const Vector4& origin = objectToClip[3];
    return std::abs(origin.w) <= kTolerance && std::abs(origin.x) <= kTolerance * across / depth &&
           std::abs(origin.y) <= kTolerance * up / depth;
  }

  Matrix4 skyFaceClip(const Matrix4& objectToClip, const Matrix4& worldToView, const Matrix4& viewToProjection,
                      const Matrix4& worldToFace) {
    const auto rotation = [](Matrix4 matrix) {
      matrix[3] = Vector4(0.f, 0.f, 0.f, 1.f);
      return preciseMatrix(matrix);
    };
    // A face looks along its z with a field of view of 90 degrees.
    const Matrix4 faceToClip { Vector4(1.f, 0.f, 0.f, 0.f), Vector4(0.f, 1.f, 0.f, 0.f), Vector4(0.f, 0.f, 0.5f, 1.f), Vector4(0.f) };
    return captureMatrix(preciseMatrix(faceToClip) * rotation(worldToFace) * inverse(rotation(worldToView)) *
                         inverse(preciseMatrix(viewToProjection)) * preciseMatrix(objectToClip));
  }

  Matrix4 shaderObjectToWorld(const Matrix4& objectToProjection, const Matrix4& worldToView,
                             const Matrix4& viewToProjection, const Matrix4* pWorldToProjection) {
    if (pWorldToProjection != nullptr && objectToProjection == *pWorldToProjection) {
      return Matrix4();
    }
    return captureMatrix(inverseAffine(preciseMatrix(worldToView)) *
                         unprojectPrecise(preciseMatrix(objectToProjection), viewToProjection));
  }

  ShaderRelativeClipCamera::ShaderRelativeClipCamera(const Matrix4& view, const Matrix4& projection)
    : worldToView(view), viewToProjection(projection), worldToClip(preciseMatrix(projection) * preciseMatrix(view)) {
    singular = std::abs(determinant(worldToClip)) < 1e-30;
    if (!singular) {
      clipToWorld = inverse(worldToClip);
    }
    for (uint32_t column = 0; column < 3; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        axisScale = std::max(axisScale, std::abs(worldToClip[column][row]));
      }
    }
    position = inverseAffine(view)[3].xyz();
  }

  bool shaderClipFollowsCamera(const ShaderRelativeClip& fit, const ShaderRelativeClipCamera& camera) {
    return fit.exact && length(fit.objectToWorld[3].xyz() - camera.position) <= shaderEyeTolerance(camera.position);
  }

  ShaderRelativeClip solveShaderRelativeClip(const Matrix4& clip, const Matrix4& worldToView, const Matrix4& viewToProjection,
                                             ShaderRelativeClipResidual* pResidual) {
    return solveShaderRelativeClip(clip, ShaderRelativeClipCamera(worldToView, viewToProjection), pResidual);
  }

  ShaderRelativeClip solveShaderRelativeClip(const Matrix4& clip, const ShaderRelativeClipCamera& camera,
                                             ShaderRelativeClipResidual* pResidual) {
    using Stage = ShaderRelativeClipResidual::Stage;
    ShaderRelativeClipResidual residual;
    ShaderRelativeClip result;
    const auto fail = [&](Stage stage) {
      residual.stage = stage;
      if (pResidual != nullptr) {
        *pResidual = residual;
      }
      result.exact = false;
      return result;
    };
    if (!shaderMatrixHasPerspective(clip)) {
      return fail(Stage::NoPerspective);
    }
    const Matrix4d m = preciseMatrix(clip);
    if (camera.singular) {
      return fail(Stage::SingularCamera);
    }
    const Matrix4d& main = camera.worldToClip;
    const Matrix4d& inverseMain = camera.clipToWorld;

    // Positions relative to the camera share the camera's axes, and only the fourth column holds the camera's offset.
    const double axisScale = camera.axisScale;
    double axesDifference = 0.0;
    for (uint32_t column = 0; column < 3; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        axesDifference = std::max(axesDifference, std::abs(m[column][row] - main[column][row]));
      }
    }
    residual.axes = axisScale > 0.0 ? axesDifference / axisScale : 0.0;
    const bool sameAxes = axisScale > 0.0 && axesDifference <= 1e-5 * axisScale;
    // The rounding of a clip matrix that the game built in single precision, relative to the terms summed into an entry.
    constexpr double kRoundingTerms = 2.0 * double(std::numeric_limits<float>::epsilon());
    // The inverse's last row divides the depth and w of the fourth column by the near distance, so far from the camera
    // their rounding alone moves the scale. The solve without the depth row stays precise there.
    double scaleTolerance = 1e-3;
    for (uint32_t k = 0; k < 4; ++k) {
      scaleTolerance += kRoundingTerms * std::abs(inverseMain[k][3] * m[3][k]);
    }
    Matrix4d transform;
    double scale = 1.0;
    if (sameAxes) {
      const Vector4d offset = inverseMain * m[3];
      if (std::abs(offset.w - 1.0) <= scaleTolerance) {
        Vector3d translation;
        transform[3] = solveWithoutDepth(main, m[3], 1.0, translation)
          ? Vector4d(translation.x, translation.y, translation.z, 1.0)
          : Vector4d(offset.x / offset.w, offset.y / offset.w, offset.z / offset.w, 1.0);
        result.exact = true;
      }
    }
    // Any other transform is what is left after dividing out the camera. Its last row is not tested: the
    // reproduction below rejects a clip matrix with a projection of its own, such as a sky's or a view model's.
    if (!result.exact) {
      transform = inverseMain * m;
      scale = transform[3][3];
      if (!std::isfinite(scale) || std::abs(scale) < 1e-12) {
        return fail(Stage::NoScale);
      }
      transform = transform * (1.0 / scale);
      for (uint32_t column = 0; column < 3; ++column) {
        transform[column].w = 0.0;
      }
      transform[3].w = 1.0;

      // A clip matrix that carries no scale of its own is solved again without its depth row, for the precision.
      if (std::abs(scale - 1.0) <= scaleTolerance) {
        Matrix4d precise = transform;
        bool solved = true;
        for (uint32_t column = 0; column < 4 && solved; ++column) {
          Vector3d part;
          solved = solveWithoutDepth(main, m[column], column == 3 ? 1.0 : 0.0, part);
          precise[column] = Vector4d(part.x, part.y, part.z, column == 3 ? 1.0 : 0.0);
        }
        if (solved) {
          transform = precise;
          scale = 1.0;
        }
      }
    }

    // The camera times the transform must give back the clip matrix, row by row.
    const Matrix4d reproduced = main * transform * scale;
    double overall = 0.0;
    for (uint32_t column = 0; column < 4; ++column) {
      for (uint32_t row = 0; row < 4; ++row) {
        if (!std::isfinite(transform[column][row])) {
          return fail(Stage::NotFinite);
        }
        overall = std::max(overall, std::abs(m[column][row]));
      }
    }
    // The transform's last row was set to 0, 0, 0 for its axes. The values it had are float rounding when the game
    // built the clip matrix in single precision, of the order of the float epsilon times the terms summed into them,
    // and the camera's fourth column, which holds the camera's distance from the origin, scales them into the
    // reproduction. That floor is added to each element's tolerance, so it scales with any unit and distance, while
    // a projection of the draw's own gives values far above it.
    double lastRowRounding[3] = {};
    if (!result.exact) {
      for (uint32_t column = 0; column < 3; ++column) {
        for (uint32_t k = 0; k < 4; ++k) {
          lastRowRounding[column] += std::abs(inverseMain[k][3] * m[column][k]);
        }
        lastRowRounding[column] *= kRoundingTerms;
      }
    }
    for (uint32_t row = 0; row < 4; ++row) {
      double rowScale = 0.0;
      for (uint32_t column = 0; column < 4; ++column) {
        rowScale = std::max(rowScale, std::abs(m[column][row]));
      }
      const double rowTolerance = 1e-3 * std::max(rowScale, 1e-6 * overall);
      for (uint32_t column = 0; column < 4; ++column) {
        const double tolerance = rowTolerance + (column < 3 ? std::abs(main[3][row]) * lastRowRounding[column] : 0.0);
        const double ratio = tolerance > 0.0 ? std::abs(reproduced[column][row] - m[column][row]) / tolerance : 0.0;
        if (ratio > residual.ratio) {
          residual.ratio = ratio;
          residual.row = row;
          residual.column = column;
        }
      }
    }
    if (residual.ratio > 1.0) {
      return fail(Stage::Rows);
    }
    const double axes = transform[0].x * (transform[1].y * transform[2].z - transform[2].y * transform[1].z) -
                        transform[1].x * (transform[0].y * transform[2].z - transform[2].y * transform[0].z) +
                        transform[2].x * (transform[0].y * transform[1].z - transform[1].y * transform[0].z);
    if (std::abs(axes) < 1e-12) {
      return fail(Stage::FlatAxes);
    }
    if (pResidual != nullptr) {
      *pResidual = residual;
    }
    result.objectToWorld = captureMatrix(transform);
    result.accepted = true;
    return result;
  }

  bool shaderClipUsesProjection(const Matrix4& clip, const Matrix4& viewToProjection) {
    const Matrix4& p = viewToProjection;
    // A D3D perspective projection writes view z to clip w and keeps x and y apart, apart from an off-centre shift.
    if (!shaderMatrixHasPerspective(clip) || std::abs(p[2].w) < 1e-6f || std::abs(p[3].w) > 1e-6f ||
        std::abs(p[0].x) < 1e-6f || std::abs(p[1].y) < 1e-6f) {
      return false;
    }
    // The rows of the transform after the projection: z from clip w, then x and y with the projection's scale and shift
    // taken out.
    const auto row = [&](uint32_t r) { return Vector3(clip[0][r], clip[1][r], clip[2][r]); };
    const Vector3 axisZ = row(3) / p[2].w;
    const Vector3 axisX = (row(0) - p[2].x * axisZ) / p[0].x;
    const Vector3 axisY = (row(1) - p[2].y * axisZ) / p[1].y;
    const float lengths[3] = { length(axisX), length(axisY), length(axisZ) };
    const float shortest = std::min({ lengths[0], lengths[1], lengths[2] });
    const float longest = std::max({ lengths[0], lengths[1], lengths[2] });
    if (!std::isfinite(longest) || shortest <= 0.f || longest > 1.05f * shortest) {
      return false;
    }
    const float limit = 0.05f * longest * longest;
    return std::abs(dot(axisX, axisY)) <= limit && std::abs(dot(axisX, axisZ)) <= limit && std::abs(dot(axisY, axisZ)) <= limit;
  }

  ShaderDrawSpace probeShaderDrawSpace(const Vector4 probes[4], float scale, Matrix4* pClip) {
    float largest = 0.f;
    for (uint32_t i = 0; i < 4; ++i) {
      for (uint32_t c = 0; c < 4; ++c) {
        if (!std::isfinite(probes[i][c])) {
          return ShaderDrawSpace::Unknown;
        }
        largest = std::max(largest, std::abs(probes[i][c]));
      }
    }
    if (pClip != nullptr) {
      for (uint32_t axis = 0; axis < 3; ++axis) {
        (*pClip)[axis] = (probes[axis + 1] - probes[0]) * (1.f / scale);
      }
      (*pClip)[3] = probes[0];
    }
    // Float rounding of the other clip components can reach w through a shared term, so the tolerance follows the
    // largest output.
    float change = 0.f;
    for (uint32_t axis = 1; axis < 4; ++axis) {
      change = std::max(change, std::abs(probes[axis].w - probes[0].w));
    }
    return change <= 1e-5f * std::max(largest, 1.f) ? ShaderDrawSpace::Screen : ShaderDrawSpace::Perspective;
  }

  bool isUntexturedUiShape(const ScreenDraw& draw) {
    if (!draw.blended || draw.textured || draw.usesDepth || draw.usesStencil || draw.space != ShaderDrawSpace::Screen ||
        draw.pPositions == nullptr || draw.count == 0 || !(draw.targetWidth > 0.f) || !(draw.targetHeight > 0.f)) {
      return false;
    }
    float left = std::numeric_limits<float>::max();
    float top = left;
    float right = -left;
    float bottom = -left;
    for (uint32_t i = 0; i < draw.count; ++i) {
      const Vector4& position = draw.pPositions[i];
      const float x = draw.viewportX + (position.x / position.w + 1.f) * 0.5f * draw.viewportWidth;
      const float y = draw.viewportY + (1.f - position.y / position.w) * 0.5f * draw.viewportHeight;
      if (!(position.w > 0.f) || !std::isfinite(x) || !std::isfinite(y)) {
        return false;
      }
      left = std::min(left, x);
      right = std::max(right, x);
      top = std::min(top, y);
      bottom = std::max(bottom, y);
    }
    left = std::max(left, std::max(draw.viewportX, 0.f));
    top = std::max(top, std::max(draw.viewportY, 0.f));
    right = std::min(right, std::min(draw.viewportX + draw.viewportWidth, draw.targetWidth));
    bottom = std::min(bottom, std::min(draw.viewportY + draw.viewportHeight, draw.targetHeight));
    if (right <= left || bottom <= top) {
      return false;
    }
    // A pass over the picture can leave a thin border.
    constexpr float kWholeScreen = 0.9f;
    return right - left < kWholeScreen * draw.targetWidth || bottom - top < kWholeScreen * draw.targetHeight;
  }

  void ScreenDrawOrder::sceneDraw(const void* pTarget) {
    if (pTarget != m_pScene && !m_drawn.empty()) {
      return;
    }
    m_pScene = pTarget;
    for (const uint64_t key : m_drawn) {
      m_places[key] = Place::InScene;
    }
    m_drawn.clear();
  }

  bool ScreenDrawOrder::screenDraw(uint64_t key, const void* pTarget) {
    if (m_pScene == nullptr || pTarget != m_pScene) {
      return false;
    }
    const auto place = m_places.find(key);
    if (place != m_places.end() && place->second == Place::InScene) {
      return false;
    }
    if (std::find(m_drawn.begin(), m_drawn.end(), key) == m_drawn.end()) {
      m_drawn.push_back(key);
    }
    return place != m_places.end();
  }

  void ScreenDrawOrder::finishFrame() {
    for (const uint64_t key : m_drawn) {
      m_places.emplace(key, Place::AfterScene);
    }
    m_framesWithoutScene = m_pScene != nullptr ? 0 : m_framesWithoutScene + 1;
    if (m_framesWithoutScene >= kForgetFrames) {
      m_places.clear();
    }
    m_drawn.clear();
    m_pScene = nullptr;
  }

  void ScreenDrawOrder::reset() {
    *this = ScreenDrawOrder();
  }

  bool isRigidPlacement(const Matrix4& transform) {
    const Vector3 axes[3] = { transform[0].xyz(), transform[1].xyz(), transform[2].xyz() };
    const float lengths[3] = { length(axes[0]), length(axes[1]), length(axes[2]) };
    const float shortest = std::min({ lengths[0], lengths[1], lengths[2] });
    const float longest = std::max({ lengths[0], lengths[1], lengths[2] });
    if (!std::isfinite(longest) || !(shortest > 0.f) || longest > 1.01f * shortest) {
      return false;
    }
    const float limit = 0.01f * longest * longest;
    return std::abs(dot(axes[0], axes[1])) <= limit && std::abs(dot(axes[0], axes[2])) <= limit &&
           std::abs(dot(axes[1], axes[2])) <= limit;
  }

  bool shaderRelativeOwnCamera(const Matrix4& clip, const Vector3& eye, Matrix4& worldToView, Matrix4& viewToProjection) {
    Matrix4 toEye;
    toEye[3] = Vector4(-eye.x, -eye.y, -eye.z, 1.f);
    return shaderMatrixHasPerspective(clip) && splitShaderCamera(clip * toEye, worldToView, viewToProjection);
  }

  int32_t findShaderEyeRegister(const Vector4* pRegisters, uint32_t count, const uint64_t* pMask, const Vector3& expected, float reach) {
    int32_t nearest = -1;
    float nearestDistance = reach;
    for (uint32_t reg = 0; reg < count; ++reg) {
      if (pMask != nullptr && ((pMask[reg / 64] >> (reg % 64)) & 1u) == 0) {
        continue;
      }
      const Vector3 value = pRegisters[reg].xyz();
      if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
        continue;
      }
      const float distance = length(value - expected);
      if (distance > reach) {
        continue;
      }
      if (nearest >= 0) {
        // The same point in two registers is one candidate. Two points within reach are ambiguous.
        const float rounding = 1e-3f + 4e-6f * length(value);
        if (length(value - pRegisters[nearest].xyz()) > rounding) {
          return -2;
        }
      }
      if (nearest < 0 || distance < nearestDistance) {
        nearest = int32_t(reg);
        nearestDistance = distance;
      }
    }
    return nearest;
  }

  float shaderEyeTolerance(const Vector3& eye) {
    return 0.02f + 2e-5f * length(eye);
  }

  namespace {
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
  }

  void ShaderFrameCameras::record(const ShaderCameraPose& camera, uint64_t shader) {
    const Vector3 eye = inverseAffine(camera.worldToView)[3].xyz();
    if (!std::isfinite(eye.x) || !std::isfinite(eye.y) || !std::isfinite(eye.z)) {
      return;
    }
    for (Entry& entry : m_cameras) {
      if (length(entry.eye - eye) <= shaderEyeTolerance(entry.eye) && sameShaderViewAxes(entry.camera, camera)) {
        entry.shared = entry.shared || entry.shader != shader;
        return;
      }
    }
    if (m_cameras.size() < kMaxCameras) {
      m_cameras.push_back({ camera, eye, shader, false });
    }
  }

  int32_t ShaderFrameCameras::confirmEye(const Matrix4& clip, uint64_t shader, const Vector4* pRegisters, uint32_t count,
                                         const uint64_t* pMask, int32_t learned, ShaderCameraPose& camera) const {
    ShaderCameraPose atOrigin;
    if (m_cameras.empty() || !shaderRelativeOwnCamera(clip, Vector3(0.f), atOrigin.worldToView, atOrigin.viewToProjection)) {
      return -1;
    }
    for (const Entry& entry : m_cameras) {
      if ((entry.shader == shader && !entry.shared) || !sameShaderViewAxes(entry.camera, atOrigin)) {
        continue;
      }
      const float tolerance = shaderEyeTolerance(entry.eye);
      const bool learnedHolds = learned >= 0 && uint32_t(learned) < count && length(pRegisters[learned].xyz() - entry.eye) <= tolerance;
      const int32_t reg = learnedHolds ? learned : findShaderEyeRegister(pRegisters, count, pMask, entry.eye, tolerance);
      if (reg >= 0 && shaderRelativeOwnCamera(clip, pRegisters[reg].xyz(), camera.worldToView, camera.viewToProjection) &&
          length(inverseAffine(camera.worldToView)[3].xyz() - entry.eye) <= 2.f * tolerance) {
        return reg;
      }
    }
    return -1;
  }

  bool ShaderCameraHandover::same(const Entry& entry, const Vector3& eye, const ShaderCameraPose& camera) {
    return length(entry.eye - eye) <= shaderEyeTolerance(entry.eye) && sameShaderViewAxes(entry.camera, camera) &&
      similarShaderProjection(entry.camera.viewToProjection, camera.viewToProjection);
  }

  void ShaderCameraHandover::add(std::vector<Entry>& cameras, const ShaderCameraPose& camera, uint64_t shader) {
    const Vector3 eye = inverseAffine(camera.worldToView)[3].xyz();
    if (!std::isfinite(eye.x) || !std::isfinite(eye.y) || !std::isfinite(eye.z)) {
      return;
    }
    for (Entry& entry : cameras) {
      if (same(entry, eye, camera)) {
        entry.shared = entry.shared || entry.shader != shader;
        ++entry.draws;
        return;
      }
    }
    if (cameras.size() < kMaxCameras) {
      cameras.push_back({ camera, eye, shader, 1, false });
    }
  }

  void ShaderCameraHandover::record(const ShaderCameraPose& camera, uint64_t shader, bool mainProjection) {
    ++m_total;
    m_mainDraws += mainProjection ? 1 : 0;
    add(mainProjection ? m_mainCameras : m_cameras, camera, shader);
  }

  std::vector<ShaderCameraHandover::Vote> ShaderCameraHandover::mainVotes() const {
    std::vector<Vote> votes;
    for (const Entry& entry : m_mainCameras) {
      if (entry.shared) {
        votes.push_back({ entry.camera, entry.draws });
      }
    }
    return votes;
  }

  bool ShaderCameraHandover::onlyView(const ShaderCameraPose& camera) const {
    return m_oneView && m_mainCameras.size() == 1 && same(m_mainCameras[0], inverseAffine(camera.worldToView)[3].xyz(), camera);
  }

  ShaderCameraHandover::Result ShaderCameraHandover::finishFrame() {
    Result result;
    result.total = m_total;
    result.mainDraws = m_mainDraws;
    const Entry* pBest = nullptr;
    for (const Entry& entry : m_cameras) {
      if (entry.shared && (pBest == nullptr || entry.draws > pBest->draws)) {
        pBest = &entry;
      }
    }
    if (pBest != nullptr && uint64_t(pBest->draws) * 2 > m_total) {
      ++m_majorityFrames;
      const bool fairShare = uint64_t(pBest->draws) * 4 >= m_supportedDraws;
      const uint32_t framesNeeded = !fairShare ? kFewDrawsFrames : m_mainDraws == 0 ? 1 : kMajorityFrames;
      if (m_majorityFrames >= framesNeeded) {
        result.camera = &pBest->camera;
        result.draws = pBest->draws;
        m_majorityFrames = 0;
        m_supportedDraws = pBest->draws;
      }
    } else {
      m_majorityFrames = 0;
    }
    if (result.camera == nullptr && m_mainDraws != 0) {
      m_supportedDraws = m_mainDraws;
    }
    if (!m_mainCameras.empty()) {
      m_oneView = m_mainCameras.size() == 1 && m_mainCameras[0].shared;
    }
    m_besideMain.clear();
    for (const Entry& entry : m_cameras) {
      if (m_mainDraws != 0 && result.camera == nullptr) {
        m_besideMain.push_back(entry.camera.viewToProjection);
      }
    }
    return result;
  }

  void ShaderCameraHandover::reset() {
    m_cameras.clear();
    m_mainCameras.clear();
    m_total = 0;
    m_mainDraws = 0;
  }

  void ShaderCameraHandover::takeMovedPlanes() {
    m_mainCameras.swap(m_cameras);
    m_cameras.clear();
    m_mainDraws = m_total;
  }

  const ShaderCameraPose* ShaderCameraHandover::movedPlanes(const ShaderCameraPose& main) const {
    // Two shaders and a few draws, so that a first object with a projection of its own does not decide alone.
    constexpr uint32_t kMinDraws = 4;
    if (m_mainDraws != 0 || m_total < kMinDraws || m_cameras.size() != 1 || !m_cameras[0].shared || m_cameras[0].draws != m_total) {
      return nullptr;
    }
    const ShaderCameraPose& camera = m_cameras[0].camera;
    // The depth row and the translation of depth follow the planes. Everything else of the projection is the lens.
    constexpr float kTolerance = 1e-3f;
    for (uint32_t row = 0; row < 4; ++row) {
      for (uint32_t column = 0; column < 4; ++column) {
        if (column != 2 && std::abs(camera.viewToProjection[row][column] - main.viewToProjection[row][column]) > kTolerance) {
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

  const ShaderSceneViewport::View* ShaderSceneViewport::find(const std::vector<View>& views, const Extent& target) {
    for (const View& view : views) {
      if (view.target.width == target.width && view.target.height == target.height) {
        return &view;
      }
    }
    return nullptr;
  }

  void ShaderSceneViewport::note(const Extent& target, const Extent& viewport) {
    if (const View* pKnown = find(m_current, target)) {
      View& view = m_current[pKnown - m_current.data()];
      if (uint64_t(viewport.width) * viewport.height > uint64_t(view.viewport.width) * view.viewport.height) {
        view.viewport = viewport;
      }
    } else if (m_current.size() < kMaxTargets) {
      m_current.push_back({ target, viewport });
    }
  }

  bool ShaderSceneViewport::inset(const Extent& target, const Extent& viewport) const {
    const View* pScene = find(m_previous, target);
    return pScene != nullptr && (uint64_t(viewport.width) * 4 < uint64_t(pScene->viewport.width) * 3 ||
                                 uint64_t(viewport.height) * 4 < uint64_t(pScene->viewport.height) * 3);
  }

  void ShaderSceneViewport::finishFrame() {
    if (!m_current.empty()) {
      m_previous.swap(m_current);
      m_current.clear();
    }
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
    return shaderCamerasNear(worldToView, predicted, maxDistance, minFacing) || shaderCamerasNear(worldToView, main, maxDistance, minFacing);
  }

  bool shaderCameraAtOrigin(const Matrix4& combined, const Vector3& sceneEye) {
    constexpr float kAtOrigin = 1e-2f;
    Matrix4 worldToView;
    Matrix4 viewToProjection;
    return length(sceneEye) > 1.f && splitShaderCamera(combined, worldToView, viewToProjection) &&
      length(inverseAffine(worldToView)[3].xyz()) < kAtOrigin;
  }

  int32_t findShaderTransformRegister(const Vector4* pRegisters, uint32_t count, const Matrix4& objectToWorld, bool exact) {
    const Vector3 translation = objectToWorld[3].xyz();
    const float tolerance = exact ? shaderEyeTolerance(translation) : 1e-3f * (1.f + length(translation));
    const auto matches = [&](const Vector4& a, const Vector4& b) {
      return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance && std::abs(a.z - b.z) <= tolerance &&
             std::abs(a.w - b.w) <= tolerance;
    };
    // A translation of zero is no evidence, since unused registers hold zero too.
    if (length(translation) > 1e-2f) {
      // A register the shader does not read can still hold an earlier camera position, so the nearest one is taken.
      int32_t nearest = -1;
      float nearestDistance = tolerance;
      for (uint32_t reg = 0; reg < count; ++reg) {
        // Nearly every register fails here already.
        if (!(std::abs(pRegisters[reg].x - translation.x) <= tolerance)) {
          continue;
        }
        const float distance = length(pRegisters[reg].xyz() - translation);
        if (distance <= tolerance && (nearest < 0 || distance < nearestDistance)) {
          nearest = int32_t(reg);
          nearestDistance = distance;
        }
      }
      if (nearest >= 0) {
        return nearest;
      }
    }
    const Vector4 rows[3] = {
      Vector4(objectToWorld[0].x, objectToWorld[1].x, objectToWorld[2].x, objectToWorld[3].x),
      Vector4(objectToWorld[0].y, objectToWorld[1].y, objectToWorld[2].y, objectToWorld[3].y),
      Vector4(objectToWorld[0].z, objectToWorld[1].z, objectToWorld[2].z, objectToWorld[3].z)
    };
    for (uint32_t reg = 0; reg + 2 < count; ++reg) {
      if (matches(pRegisters[reg], rows[0]) && matches(pRegisters[reg + 1], rows[1]) && matches(pRegisters[reg + 2], rows[2])) {
        return int32_t(reg);
      }
    }
    return -1;
  }

  ShaderEyeRegisters::Sample& ShaderEyeRegisters::findCopy(uint64_t source, const Learned& learned, const Vector3& eye,
                                                           const Vector4* pRegisters, uint32_t count, float rounding) {
    std::vector<Sample>& copies = m_copies[source];
    const uint32_t ordinal = m_ordinals[source]++;
    const bool anyLearned = !learned.registers.empty();

    // A sample this frame has not taken whose world values equal the draw's within rounding.
    if (anyLearned) {
      for (Sample& sample : copies) {
        if ((sample.used && sample.lastFrame == m_frame) || sample.raw.size() != count) {
          continue;
        }
        uint32_t compared = 0;
        bool same = true;
        for (size_t i = 0; i < learned.registers.size() && same; ++i) {
          const uint32_t reg = learned.registers[i];
          if (reg >= count) {
            break;
          }
          const uint64_t bit = uint64_t(1) << (reg % 64);
          const bool minus = (learned.minus[reg / 64] & bit) != 0;
          const bool plus = !minus && (learned.plus[reg / 64] & bit) != 0;
          if ((!minus && !plus) || !sample.stableValid[reg]) {
            continue;
          }
          const Vector3 world = minus ? pRegisters[reg].xyz() + eye : pRegisters[reg].xyz() - eye;
          const float tolerance = rounding + 4e-6f * length(world);
          same = length(world - sample.stable[reg].xyz()) <= tolerance && pRegisters[reg].w == sample.stable[reg].w;
          ++compared;
        }
        if (same && compared != 0) {
          return sample;
        }
      }
    }

    // While nothing is learned, the draw order tells copies apart. Afterwards an unmatched draw is a copy that moved or
    // a new one: it takes a sample no copy drew in this or the last frame, or a new one.
    if (!anyLearned && ordinal < copies.size() && !(copies[ordinal].used && copies[ordinal].lastFrame == m_frame)) {
      return copies[ordinal];
    }
    for (Sample& sample : copies) {
      if (sample.lastFrame + 1 < m_frame) {
        sample = Sample();
        return sample;
      }
    }
    // A source whose copies keep moving gets at most this many samples, after which the oldest is taken again.
    constexpr size_t kMaxCopies = 1024;
    if (copies.size() >= kMaxCopies) {
      Sample* pOldest = &copies[0];
      for (Sample& sample : copies) {
        if (!(sample.used && sample.lastFrame == m_frame) && sample.lastFrame < pOldest->lastFrame) {
          pOldest = &sample;
        }
      }
      *pOldest = Sample();
      return *pOldest;
    }
    copies.emplace_back();
    return copies.back();
  }

  uint32_t ShaderEyeRegisters::stabilize(uint64_t shader, uint64_t source, const Vector3& eye, Vector4* pRegisters, uint32_t count,
                                         std::vector<std::pair<uint32_t, Vector4>>* pRewritten) {
    count = std::min(count, kRegisters);
    Learned& learned = m_shaders[shader];
    // The camera position comes from a float solve, so it carries rounding that grows with its distance from the origin.
    const float rounding = 1e-3f + 4e-6f * length(eye);
    Sample& sample = findCopy(source, learned, eye, pRegisters, count, rounding);
    sample.lastFrame = m_frame;
    sample.used = true;

    if (sample.raw.size() == count) {
      const Vector3 move = eye - sample.eye;
      const float distance = length(move);
      if (distance > 4.f * rounding) {
        const float tolerance = rounding + 1e-3f * distance;
        for (uint32_t reg = 0; reg < count; ++reg) {
          const Vector4& previous = sample.raw[reg];
          const Vector4& current = pRegisters[reg];
          // Nearly every register fails one of these already.
          const float changeX = current.x - previous.x;
          if (std::abs(current.w - previous.w) > tolerance ||
              (std::abs(changeX + move.x) > tolerance && std::abs(changeX - move.x) > tolerance)) {
            continue;
          }
          const Vector3 change = current.xyz() - previous.xyz();
          const uint64_t bit = uint64_t(1) << (reg % 64);
          const bool known = ((learned.minus[reg / 64] | learned.plus[reg / 64]) & bit) != 0;
          if (length(change + move) <= tolerance) {
            learned.minus[reg / 64] |= bit;
            learned.changed = learned.changed || !known;
          } else if (length(change - move) <= tolerance) {
            learned.plus[reg / 64] |= bit;
            learned.changed = learned.changed || !known;
          }
        }
      }
    }
    if (learned.changed) {
      learned.changed = false;
      learned.registers.clear();
      for (uint32_t reg = 0; reg < kRegisters; ++reg) {
        if (((learned.minus[reg / 64] | learned.plus[reg / 64]) >> (reg % 64)) & 1u) {
          learned.registers.push_back(uint16_t(reg));
        }
      }
    }
    sample.eye = eye;
    sample.raw.assign(pRegisters, pRegisters + count);
    if (sample.stable.size() != count) {
      sample.stable.assign(count, Vector4(0.f));
      sample.stableValid.assign(count, false);
    }

    uint32_t rewritten = 0;
    for (const uint16_t learnedRegister : learned.registers) {
      const uint32_t reg = learnedRegister;
      if (reg >= count) {
        break;
      }
      const uint64_t bit = uint64_t(1) << (reg % 64);
      const bool minus = (learned.minus[reg / 64] & bit) != 0;
      const Vector3 world = minus ? pRegisters[reg].xyz() + eye : pRegisters[reg].xyz() - eye;
      const Vector4 value(world.x, world.y, world.z, pRegisters[reg].w);
      const float tolerance = rounding + 4e-6f * length(world);
      const Vector4& stable = sample.stable[reg];
      const bool keep = sample.stableValid[reg] && length(value.xyz() - stable.xyz()) <= tolerance && value.w == stable.w;
      if (!keep) {
        sample.stable[reg] = value;
        sample.stableValid[reg] = true;
      }
      if (pRewritten != nullptr && std::memcmp(&pRegisters[reg], &sample.stable[reg], sizeof(Vector4)) != 0) {
        pRewritten->emplace_back(reg, sample.stable[reg]);
      }
      pRegisters[reg] = sample.stable[reg];
      ++rewritten;
    }
    return rewritten;
  }

  void ShaderEyeRegisters::finishFrame() {
    m_ordinals.clear();
    ++m_frame;
    // Sources not drawn for a while are forgotten, so the table does not grow with every draw ever made.
    static constexpr uint32_t kForgetFrames = 600;
    if (m_frame % kForgetFrames == 0) {
      for (auto it = m_copies.begin(); it != m_copies.end();) {
        auto& copies = it->second;
        copies.erase(std::remove_if(copies.begin(), copies.end(),
                                    [this](const Sample& sample) { return m_frame - sample.lastFrame > kForgetFrames; }), copies.end());
        it = copies.empty() ? m_copies.erase(it) : std::next(it);
      }
    }
  }

  void ShaderEyeRegisters::reset() {
    m_shaders.clear();
    m_copies.clear();
    m_ordinals.clear();
    m_frame = 0;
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

  bool differentFieldOfView(const Matrix4& a, const Matrix4& b) {
    const auto differs = [](float x, float y) { return std::abs(x - y) > 1e-3f * std::max(std::abs(x), std::abs(y)); };
    return differs(a[0].x, b[0].x) || differs(a[1].y, b[1].y);
  }

  float projectionNearW(const Matrix4& viewToProjection, float fallback) {
    // Clip z and w are linear in view z: z = a * viewZ + b and w = c * viewZ + d, with the matrix's columns as vectors.
    const float a = viewToProjection[2].z;
    const float b = viewToProjection[3].z;
    const float c = viewToProjection[2].w;
    const float d = viewToProjection[3].w;
    if (std::abs(a) < 1e-12f) {
      return fallback;
    }
    const float nearW = std::abs(c * (-b / a) + d);
    return std::isfinite(nearW) && nearW > 0.f ? nearW : fallback;
  }

  Vector4 clipPlaneToWorld(const Matrix4& worldToClip, const Vector4& clipPlane) {
    // dot(plane, M * world) = dot(transpose(M) * plane, world).
    const Vector4 world = transpose(worldToClip) * clipPlane;
    const float normal = length(world.xyz());
    return normal > 0.f && std::isfinite(normal) ? world * (1.f / normal) : world;
  }

  bool isWindowView(const Vector4* clipPlanes, uint32_t count) {
    uint32_t sides = 0;
    uint32_t others = 0;
    for (uint32_t i = 0; i < count; ++i) {
      const Vector4& plane = clipPlanes[i];
      const float scale = std::max(std::abs(plane.x), std::max(std::abs(plane.y), std::abs(plane.w)));
      if (!(scale > 0.f)) {
        others += plane.z != 0.f ? 1 : 0;
        continue;
      }
      ++(std::abs(plane.z) <= 1e-5f * scale ? sides : others);
    }
    return sides >= 3 && others >= 1;
  }

  std::optional<Vector3> unprojectClipXYW(const Matrix4& worldToClip, const Vector3& clipXYW) {
    // Rows x, y and w of the matrix, with the matrix's columns as vectors: clip = A * world + t.
    const int rows[3] = { 0, 1, 3 };
    double a[3][3];
    double b[3];
    for (int r = 0; r < 3; ++r) {
      for (int c = 0; c < 3; ++c) {
        a[r][c] = double(worldToClip[c][rows[r]]);
      }
      b[r] = double(clipXYW[r]) - double(worldToClip[3][rows[r]]);
    }
    const auto det3 = [](const double m[3][3]) {
      return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
             m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
             m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    };
    const double det = det3(a);
    if (!std::isfinite(det) || std::abs(det) < 1e-30) {
      return std::nullopt;
    }
    double result[3];
    for (int c = 0; c < 3; ++c) {
      double m[3][3];
      for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k) {
          m[r][k] = k == c ? b[r] : a[r][k];
        }
      }
      result[c] = det3(m) / det;
    }
    return Vector3(float(result[0]), float(result[1]), float(result[2]));
  }

  bool boxStackedAbove(const Vector3& upperMin, const Vector3& upperMax, const Vector3& lowerMin, const Vector3& lowerMax,
                       uint32_t upAxis, float gap) {
    if (lowerMax[upAxis] >= upperMin[upAxis] - gap) {
      return false;
    }
    const uint32_t a = upAxis == 0 ? 1 : 0;
    const uint32_t b = upAxis == 2 ? 1 : 2;
    const float overlapA = (std::min)(upperMax[a], lowerMax[a]) - (std::max)(upperMin[a], lowerMin[a]);
    const float overlapB = (std::min)(upperMax[b], lowerMax[b]) - (std::max)(upperMin[b], lowerMin[b]);
    const float box = (upperMax[a] - upperMin[a]) * (upperMax[b] - upperMin[b]);
    return overlapA > 0.f && overlapB > 0.f && overlapA * overlapB >= 0.5f * box;
  }

  bool liesInSamePlane(const GroundFacing& a, const GroundFacing& b, uint32_t upAxis, float tolerance) {
    const auto agrees = [&](uint32_t axis) {
      return std::abs(a.minPos[axis] - b.minPos[axis]) <= tolerance && std::abs(a.maxPos[axis] - b.maxPos[axis]) <= tolerance;
    };
    const auto isFlat = [&](const GroundFacing& mesh) { return mesh.maxPos[upAxis] - mesh.minPos[upAxis] <= tolerance; };
    if (!agrees(upAxis)) {
      return false;
    }
    if (isFlat(a) && isFlat(b)) {
      return boxFootprintsOverlap(a.minPos, a.maxPos, b.minPos, b.maxPos, upAxis);
    }
    return a.meshTriangles == b.meshTriangles && agrees((upAxis + 1) % 3) && agrees((upAxis + 2) % 3);
  }

  bool TextureRewrites::note(uint32_t uploads, uint32_t frame) {
    if (m_known) {
      m_rest = (std::min)(uint32_t(kRestFrames), m_rest + (frame - m_frame));
    }
    if (m_known && uploads != m_uploads) {
      // A second upload in one frame says nothing about the next frame.
      m_rewritten = m_rewritten || m_rest == 1;
      m_rest = 0;
    } else if (m_rest == kRestFrames) {
      m_rewritten = false;
    }
    m_known = true;
    m_uploads = uploads;
    m_frame = frame;
    return m_rewritten;
  }

  bool boxFootprintsOverlap(const Vector3& aMin, const Vector3& aMax, const Vector3& bMin, const Vector3& bMax, uint32_t upAxis) {
    const uint32_t a = upAxis == 0 ? 1 : 0;
    const uint32_t b = upAxis == 2 ? 1 : 2;
    return aMin[a] < bMax[a] && bMin[a] < aMax[a] && aMin[b] < bMax[b] && bMin[b] < aMax[b];
  }

  namespace {
    // Calls visit(slots, positions) for each triangle whose corners are all written, finite and in range.
    template<typename Visit>
    void forEachCapturedTriangle(const uint8_t* vertices, uint32_t stride, uint32_t vertexCount,
                                 const std::vector<uint32_t>& indices, Visit&& visit) {
      if (vertices == nullptr || stride < sizeof(Vector3)) {
        return;
      }
      const auto load = [&](uint32_t slot, Vector3& position) {
        if (slot >= vertexCount) {
          return false;
        }
        const uint8_t* pVertex = vertices + size_t(slot) * stride;
        uint32_t bits;
        std::memcpy(&bits, pVertex, sizeof(bits));
        if (bits == kHiddenVertexMarker) {
          return false;
        }
        std::memcpy(&position, pVertex, sizeof(position));
        return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
      };
      const uint32_t corners = indices.empty() ? vertexCount : uint32_t(indices.size());
      for (uint32_t first = 0; first + 3 <= corners; first += 3) {
        uint32_t slots[3];
        Vector3 p[3];
        bool valid = true;
        for (uint32_t c = 0; c < 3 && valid; ++c) {
          slots[c] = indices.empty() ? first + c : indices[first + c];
          valid = load(slots[c], p[c]);
        }
        if (valid) {
          visit(slots, p);
        }
      }
    }
  }

  std::vector<uint32_t> triangleListIndices(const std::vector<uint32_t>& indices, uint32_t vertexCount, bool fan) {
    const uint32_t corners = indices.empty() ? vertexCount : uint32_t(indices.size());
    std::vector<uint32_t> list;
    list.reserve(corners > 2 ? size_t(corners - 2) * 3 : 0);
    const auto corner = [&](uint32_t i) { return indices.empty() ? i : indices[i]; };
    for (uint32_t i = 0; i + 2 < corners; ++i) {
      // Every second triangle of a strip is wound the other way round.
      const bool turned = !fan && (i & 1) != 0;
      const uint32_t a = corner(fan ? 0 : i);
      const uint32_t b = corner(turned ? i + 2 : i + 1);
      const uint32_t c = corner(turned ? i + 1 : i + 2);
      if (a != b && b != c && a != c) {
        list.insert(list.end(), { a, b, c });
      }
    }
    return list;
  }

  GroundFacing measureGroundFacing(const uint8_t* vertices, uint32_t stride, uint32_t vertexCount,
                                   const std::vector<uint32_t>& indices, const Vector3& up, float upDot, float skirtHeight) {
    GroundFacing out;
    const double upLength = length(up);
    const Vector3 axis = upLength > 0.0 ? up / float(upLength) : Vector3(0.f, 0.f, 1.f);
    double positiveFootprint = 0.0;
    double negativeFootprint = 0.0;
    // The lowest and highest point of the vertical triangles over each place seen from above, and each such triangle's
    // three places and area.
    struct Vertical {
      std::array<uint64_t, 3> places;
      double area;
    };
    std::vector<Vertical> verticals;
    std::unordered_map<uint64_t, std::pair<float, float>> columns;
    forEachCapturedTriangle(vertices, stride, vertexCount, indices, [&](const uint32_t*, const Vector3* p) {
      const Vector3 normal = cross(p[1] - p[0], p[2] - p[0]);
      const double twiceArea = length(normal);
      // An unwritten corner holds the origin, which gives a degenerate or a stray triangle; zero-area ones are skipped.
      if (!(twiceArea > 0.0)) {
        return;
      }
      const double area = 0.5 * twiceArea;
      const double along = double(dot(normal, axis)) / twiceArea;
      out.area += area;
      out.upArea += along >= double(upDot) ? area : 0.0;
      out.downArea += along <= -double(upDot) ? area : 0.0;
      (along >= 0.0 ? positiveFootprint : negativeFootprint) += area * std::abs(along);
      constexpr double kVerticalDot = 0.05;
      if (skirtHeight > 0.f && std::abs(along) < kVerticalDot) {
        Vertical vertical { {}, area };
        for (uint32_t c = 0; c < 3; ++c) {
          const float height = dot(p[c], axis);
          const Vector3 flat = p[c] - axis * height;
          // Corners within a hundredth of the skirt height stand over the same place.
          const float cell = skirtHeight * 0.01f;
          const int64_t place[3] = { std::llround(flat.x / cell), std::llround(flat.y / cell), std::llround(flat.z / cell) };
          vertical.places[c] = XXH3_64bits(place, sizeof(place));
          const auto [column, added] = columns.try_emplace(vertical.places[c], height, height);
          if (!added) {
            column->second.first = (std::min)(column->second.first, height);
            column->second.second = (std::max)(column->second.second, height);
          }
        }
        verticals.push_back(vertical);
      }
      for (uint32_t c = 0; c < 3; ++c) {
        out.minPos = out.triangles == 0 && c == 0 ? p[c] : (min)(out.minPos, p[c]);
        out.maxPos = out.triangles == 0 && c == 0 ? p[c] : (max)(out.maxPos, p[c]);
      }
      ++out.triangles;
    });
    out.meshTriangles = (indices.empty() ? vertexCount : uint32_t(indices.size())) / 3;
    out.footprint = (std::max)(positiveFootprint, negativeFootprint);
    for (const Vertical& vertical : verticals) {
      const bool skirt = std::all_of(vertical.places.begin(), vertical.places.end(), [&](uint64_t place) {
        const auto& [low, high] = columns.at(place);
        return high - low <= skirtHeight;
      });
      out.skirtArea += skirt ? vertical.area : 0.0;
    }
    if (out.downArea > out.upArea) {
      std::swap(out.upArea, out.downArea);
    }
    return out;
  }

  namespace {
    // The share of a ground surface's area that may face down.
    constexpr double kDownShare = 0.02;
  }

  bool liesLikeGround(const GroundFacing& facing) {
    constexpr double kUpShare = 2.0 / 3.0;
    constexpr double kUpShareWithSkirts = 1.0 / 12.0;
    const double area = facing.upArea >= kUpShareWithSkirts * facing.area ? facing.area - facing.skirtArea : facing.area;
    return facing.upArea > 0.0 && facing.upArea >= kUpShare * area && facing.downArea < kDownShare * facing.area;
  }

  bool continuesGround(const GroundFacing& facing) {
    return facing.area > 0.0 && facing.downArea < kDownShare * facing.area;
  }

  GroundCover measureGroundCover(const uint8_t* vertices, uint32_t stride, uint32_t vertexCount, const std::vector<uint32_t>& indices,
                                 const Vector3& minPos, const Vector3& maxPos, uint32_t upAxis) {
    static constexpr uint32_t kCells = GroundCover::kCells;
    GroundCover out;
    out.minPos = minPos;
    out.maxPos = maxPos;
    out.heights.assign(size_t(kCells) * kCells, -std::numeric_limits<float>::infinity());
    const uint32_t a = upAxis == 0 ? 1 : 0;
    const uint32_t b = upAxis == 2 ? 1 : 2;
    const double cellA = (double(maxPos[a]) - minPos[a]) / kCells;
    const double cellB = (double(maxPos[b]) - minPos[b]) / kCells;
    if (!(cellA > 0.0) || !(cellB > 0.0)) {
      return out;
    }
    forEachCapturedTriangle(vertices, stride, vertexCount, indices, [&](const uint32_t*, const Vector3* p) {
      // Corner positions in cells, with the cell centers at whole numbers.
      double x[3];
      double y[3];
      for (uint32_t c = 0; c < 3; ++c) {
        x[c] = (double(p[c][a]) - minPos[a]) / cellA - 0.5;
        y[c] = (double(p[c][b]) - minPos[b]) / cellB - 0.5;
      }
      const double area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
      if (!(std::abs(area) > 0.0)) {
        return;
      }
      const auto first = [](double v0, double v1, double v2) {
        return int32_t(std::ceil((std::max)(0.0, (std::min)({ v0, v1, v2 }))));
      };
      const auto last = [](double v0, double v1, double v2) {
        return int32_t(std::floor((std::min)(double(kCells - 1), (std::max)({ v0, v1, v2 }))));
      };
      for (int32_t row = first(y[0], y[1], y[2]); row <= last(y[0], y[1], y[2]); ++row) {
        for (int32_t column = first(x[0], x[1], x[2]); column <= last(x[0], x[1], x[2]); ++column) {
          const double w1 = ((column - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (row - y[0])) / area;
          const double w2 = ((x[1] - x[0]) * (row - y[0]) - (column - x[0]) * (y[1] - y[0])) / area;
          const double w0 = 1.0 - w1 - w2;
          // Centers on a shared edge belong to both triangles.
          constexpr double kEdge = -1e-9;
          if (w0 >= kEdge && w1 >= kEdge && w2 >= kEdge) {
            float& height = out.heights[size_t(row) * kCells + column];
            height = (std::max)(height, float(w0 * p[0][upAxis] + w1 * p[1][upAxis] + w2 * p[2][upAxis]));
          }
        }
      }
    });
    return out;
  }

  bool coverStackedAbove(const GroundCover& upper, const GroundCover& lower, uint32_t upAxis, float gap) {
    constexpr uint32_t kCells = GroundCover::kCells;
    constexpr size_t kCount = size_t(kCells) * kCells;
    if (upper.heights.size() != kCount || lower.heights.size() != kCount) {
      return false;
    }
    const uint32_t a = upAxis == 0 ? 1 : 0;
    const uint32_t b = upAxis == 2 ? 1 : 2;
    const Vector3 upperSize = upper.maxPos - upper.minPos;
    const Vector3 lowerSize = lower.maxPos - lower.minPos;
    if (!(lowerSize[a] > 0.f) || !(lowerSize[b] > 0.f)) {
      return false;
    }
    uint32_t covered = 0;
    uint32_t above = 0;
    for (uint32_t row = 0; row < kCells; ++row) {
      for (uint32_t column = 0; column < kCells; ++column) {
        const float height = upper.heights[size_t(row) * kCells + column];
        if (!std::isfinite(height)) {
          continue;
        }
        ++covered;
        const float x = upper.minPos[a] + (column + 0.5f) / kCells * upperSize[a];
        const float y = upper.minPos[b] + (row + 0.5f) / kCells * upperSize[b];
        const float lowerColumn = (x - lower.minPos[a]) / lowerSize[a] * kCells;
        const float lowerRow = (y - lower.minPos[b]) / lowerSize[b] * kCells;
        if (!(lowerColumn >= 0.f) || !(lowerColumn < float(kCells)) || !(lowerRow >= 0.f) || !(lowerRow < float(kCells))) {
          continue;
        }
        const float below = lower.heights[size_t(lowerRow) * kCells + size_t(lowerColumn)];
        above += std::isfinite(below) && below < height - gap ? 1 : 0;
      }
    }
    return covered != 0 && above * 2 >= covered;
  }

  std::optional<bool> coverRestsOn(const GroundCover& mesh, const std::vector<const GroundCover*>& grounds, uint32_t upAxis, float gap) {
    constexpr int32_t kCells = int32_t(GroundCover::kCells);
    constexpr size_t kCount = size_t(kCells) * kCells;
    if (mesh.heights.size() != kCount) {
      return std::nullopt;
    }
    const uint32_t a = upAxis == 0 ? 1 : 0;
    const uint32_t b = upAxis == 2 ? 1 : 2;
    const Vector3 size = mesh.maxPos - mesh.minPos;
    const auto hasGround = [&](const GroundCover& ground, float x, float y, float height) {
      const Vector3 groundSize = ground.maxPos - ground.minPos;
      if (ground.heights.size() != kCount || !(groundSize[a] > 0.f) || !(groundSize[b] > 0.f)) {
        return false;
      }
      const float column = (x - ground.minPos[a]) / groundSize[a] * kCells;
      const float row = (y - ground.minPos[b]) / groundSize[b] * kCells;
      if (!(column >= 0.f) || !(column < float(kCells)) || !(row >= 0.f) || !(row < float(kCells))) {
        return false;
      }
      for (int32_t j = (std::max)(int32_t(row) - 1, 0); j <= (std::min)(int32_t(row) + 1, kCells - 1); ++j) {
        for (int32_t i = (std::max)(int32_t(column) - 1, 0); i <= (std::min)(int32_t(column) + 1, kCells - 1); ++i) {
          if (ground.heights[size_t(j) * kCells + i] >= height - gap) {
            return true;
          }
        }
      }
      return false;
    };
    uint32_t covered = 0;
    uint32_t resting = 0;
    for (int32_t row = 0; row < kCells; ++row) {
      for (int32_t column = 0; column < kCells; ++column) {
        const float height = mesh.heights[size_t(row) * kCells + column];
        if (!std::isfinite(height)) {
          continue;
        }
        ++covered;
        const float x = mesh.minPos[a] + (column + 0.5f) / kCells * size[a];
        const float y = mesh.minPos[b] + (row + 0.5f) / kCells * size[b];
        resting += std::any_of(grounds.begin(), grounds.end(), [&](const GroundCover* pGround) { return hasGround(*pGround, x, y, height); }) ? 1 : 0;
      }
    }
    if (covered == 0) {
      return std::nullopt;
    }
    return resting * 2 >= covered;
  }

  bool addGroundFacing(GroundMeasurement& measurement, const GroundFacing& next, bool contradicts, float tolerance) {
    if (next.triangles == 0) {
      return false;
    }
    if (!measurement.measured) {
      measurement.measured = true;
      measurement.facing = next;
      measurement.minPos = next.minPos;
      measurement.maxPos = next.maxPos;
      return true;
    }
    bool changed = false;
    for (uint32_t axis = 0; axis < 3; ++axis) {
      changed = changed || next.minPos[axis] < measurement.minPos[axis] - tolerance ||
                next.maxPos[axis] > measurement.maxPos[axis] + tolerance;
    }
    if (changed) {
      measurement.minPos = (min)(measurement.minPos, next.minPos);
      measurement.maxPos = (max)(measurement.maxPos, next.maxPos);
    }
    const bool more = next.triangles > measurement.facing.triangles;
    measurement.contradictions = contradicts && !more ? measurement.contradictions + 1 : 0;
    if (more || measurement.contradictions >= GroundMeasurement::kContradictions) {
      measurement.facing = next;
      measurement.contradictions = 0;
      changed = true;
    }
    return changed;
  }

  bool followClass(HeldClass& held, uint8_t next, bool known, uint32_t frame, uint32_t delay) {
    if (next == held.shown || !known || delay == 0) {
      held.shown = next;
      held.since = UINT32_MAX;
      return false;
    }
    if (held.since == UINT32_MAX || held.pending != next) {
      held.pending = next;
      held.since = frame;
    }
    if (frame - held.since < delay) {
      return true;
    }
    held.shown = next;
    held.since = UINT32_MAX;
    return false;
  }

  bool followAnswer(GroundRoute& route, GroundAnswer answer, uint32_t frame) {
    if (answer == GroundAnswer::Colour) {
      route.denials = 0;
      return true;
    }
    if (route.settled && answer == GroundAnswer::NotColour && route.deniedFrame != frame) {
      route.deniedFrame = frame;
      ++route.denials;
      route.settled = route.denials < GroundRoute::kDenials;
    }
    return route.settled;
  }

  bool showsLastBake(const GroundRoute& route, uint32_t frame) {
    return route.settled && frame - route.bakedFrame <= GroundRoute::kKeepFrames;
  }

  uint32_t groundPaints(uint32_t shaderPaints, uint32_t answerPaints, bool provisional) {
    return answerPaints == 0 || (provisional && shaderPaints != 0) ? shaderPaints : answerPaints;
  }

  bool waitsForGround(uint32_t& since, uint32_t frame) {
    since = since == UINT32_MAX ? frame : since;
    return frame - since < GroundRoute::kKeepFrames;
  }

  std::string capturedTrianglesObj(const uint8_t* vertices, uint32_t stride, uint32_t vertexCount,
                                   const std::vector<uint32_t>& indices, uint32_t& triangles) {
    std::string vertexLines;
    std::string faceLines;
    std::unordered_map<uint32_t, uint32_t> objIndex;
    triangles = 0;
    forEachCapturedTriangle(vertices, stride, vertexCount, indices, [&](const uint32_t* slots, const Vector3* p) {
      uint32_t corner[3];
      for (uint32_t c = 0; c < 3; ++c) {
        const auto [entry, added] = objIndex.try_emplace(slots[c], uint32_t(objIndex.size() + 1));
        if (added) {
          char line[96];
          std::snprintf(line, sizeof(line), "v %.6f %.6f %.6f\n", p[c].x, p[c].y, p[c].z);
          vertexLines += line;
        }
        corner[c] = entry->second;
      }
      char line[64];
      std::snprintf(line, sizeof(line), "f %u %u %u\n", corner[0], corner[1], corner[2]);
      faceLines += line;
      ++triangles;
    });
    return vertexLines + faceLines;
  }

  CaptureCheckResult checkCapture(const CaptureCheckInput& input) {
    CaptureCheckResult result;
    if (input.pCaptured == nullptr || input.vertexCount == 0) {
      return result;
    }
    std::vector<bool> used(input.vertexCount, input.indices.empty());
    for (const uint32_t index : input.indices) {
      if (index >= input.vertexCount) {
        ++result.outOfRange;
      } else {
        used[index] = true;
      }
    }

    const auto isHidden = [&](uint32_t slot) {
      uint32_t bits;
      std::memcpy(&bits, input.pCaptured + size_t(slot) * input.stride, sizeof(bits));
      return bits == kHiddenVertexMarker;
    };
    if (input.triangleList) {
      const uint32_t corners = input.indices.empty() ? input.vertexCount : uint32_t(input.indices.size());
      for (uint32_t first = 0; first + 3 <= corners; first += 3) {
        bool hiddenCorner = false;
        for (uint32_t corner = first; corner < first + 3; ++corner) {
          const uint32_t slot = input.indices.empty() ? corner : input.indices[corner];
          hiddenCorner = hiddenCorner || (slot < input.vertexCount && isHidden(slot));
        }
        result.hiddenTriangles += hiddenCorner;
      }
    }

    const auto load = [&](const uint8_t* pBase, uint32_t slot, Vector3& value) {
      uint32_t bits[3];
      std::memcpy(bits, pBase + size_t(slot) * input.stride, sizeof(bits));
      if (bits[0] == kCaptureCheckMarker && bits[1] == kCaptureCheckMarker && bits[2] == kCaptureCheckMarker) {
        return false;
      }
      std::memcpy(&value, bits, sizeof(value));
      return true;
    };

    const double nearW = std::max(double(input.nearW), 1e-6);
    std::vector<float> distances;
    std::vector<float> placements;
    const float upLength = length(input.up);
    const Vector3 up = upLength > 0.f ? input.up / upLength : Vector3(0.f, 0.f, 1.f);
    float lowestUp = std::numeric_limits<float>::max();
    Vector3 boxMin(std::numeric_limits<float>::max());
    Vector3 boxMax(-std::numeric_limits<float>::max());
    for (uint32_t slot = 0; slot < input.vertexCount; ++slot) {
      if (!used[slot]) {
        continue;
      }
      ++result.referenced;
      if (input.pRepeat != nullptr &&
          std::memcmp(input.pCaptured + size_t(slot) * input.stride, input.pRepeat + size_t(slot) * input.stride, sizeof(Vector3))) {
        ++result.repeatDiffers;
      }
      if (isHidden(slot)) {
        ++result.hidden;
        continue;
      }
      Vector3 captured;
      if (!load(input.pCaptured, slot, captured)) {
        if (result.unwritten == 0) {
          result.firstUnwritten = slot;
        }
        result.lastUnwritten = slot;
        ++result.unwritten;
        continue;
      }
      if (!std::isfinite(captured.x) || !std::isfinite(captured.y) || !std::isfinite(captured.z)) {
        ++result.notFinite;
        continue;
      }
      const Vector4 world = input.objectToWorld * Vector4(captured.x, captured.y, captured.z, 1.f);
      result.boundsMin = Vector3(std::min(result.boundsMin.x, world.x), std::min(result.boundsMin.y, world.y), std::min(result.boundsMin.z, world.z));
      result.boundsMax = Vector3(std::max(result.boundsMax.x, world.x), std::max(result.boundsMax.y, world.y), std::max(result.boundsMax.z, world.z));
      if (input.pOwnClip == nullptr) {
        continue;
      }
      Vector3 own;
      if (!load(input.pOwnClip, slot, own)) {
        ++result.ownUnwritten;
        continue;
      }
      if (!std::isfinite(own.x) || !std::isfinite(own.y) || !std::isfinite(own.z)) {
        ++result.notFinite;
        continue;
      }
      const Vector4 clip = input.worldToClip * Vector4(world.x, world.y, world.z, 1.f);
      result.behindOwn += own.z < nearW;
      result.behindReplay += clip.w < nearW;
      const double scale = 1.0 / std::max(double(std::abs(own.z)), nearW);
      const double dx = (double(clip.x) - own.x) * scale * 0.5 * input.viewportWidth;
      const double dy = (double(clip.y) - own.y) * scale * 0.5 * input.viewportHeight;
      distances.push_back(float(std::hypot(dx, dy)));
      if (own.z >= nearW) {
        if (const std::optional<Vector3> placed = unprojectClipXYW(input.worldToClip, own)) {
          const Vector3 offset = *placed - Vector3(world.x, world.y, world.z);
          const Vector3 across = offset - up * dot(offset, up);
          placements.push_back(length(across));
        }
        if (input.crossCheck) {
          if (const std::optional<Vector3> unprojected = unprojectClipXYW(input.crossCheckWorldToClip, own)) {
            result.crossOffsets.push_back(length(*unprojected - Vector3(world.x, world.y, world.z)));
          }
        }
        std::optional<Vector3> second;
        if (input.crossCheckSecond) {
          second = unprojectClipXYW(input.crossCheckSecondWorldToClip, own);
          if (second.has_value()) {
            result.crossSecondOffsets.push_back(length(*second - Vector3(world.x, world.y, world.z)));
          }
        }
        const Vector3 placedWorld(world.x, world.y, world.z);
        const bool anchorSlot = input.anchor >= 0 ? int32_t(slot) == input.anchor
          : input.anchor == -1 && dot(placedWorld, up) < lowestUp;
        if (anchorSlot) {
          lowestUp = dot(placedWorld, up);
          result.anchor = int32_t(slot);
          result.anchorReplay = placedWorld;
          result.anchorSecondValid = second.has_value();
          if (second.has_value()) {
            result.anchorSecond = *second;
          }
        }
      }
      if (input.crossCheck || input.crossCheckSecond) {
        boxMin = Vector3(std::min(boxMin.x, world.x), std::min(boxMin.y, world.y), std::min(boxMin.z, world.z));
        boxMax = Vector3(std::max(boxMax.x, world.x), std::max(boxMax.y, world.y), std::max(boxMax.z, world.z));
      }
    }
    if ((input.crossCheck || input.crossCheckSecond) && boxMin.x <= boxMax.x) {
      result.objectSize = length(boxMax - boxMin);
    }
    result.compared = uint32_t(distances.size());
    result.placed = uint32_t(placements.size());
    if (!placements.empty()) {
      std::sort(placements.begin(), placements.end());
      result.medianPlacement = placements[placements.size() / 2];
      result.p99Placement = placements[std::min(placements.size() - 1, size_t(double(placements.size()) * 0.99))];
      result.maxPlacement = placements.back();
    }
    if (!distances.empty()) {
      std::sort(distances.begin(), distances.end());
      result.medianPixels = distances[distances.size() / 2];
      result.p99Pixels = distances[std::min(distances.size() - 1, size_t(double(distances.size()) * 0.99))];
      result.maxPixels = distances.back();
    }
    return result;
  }
}
