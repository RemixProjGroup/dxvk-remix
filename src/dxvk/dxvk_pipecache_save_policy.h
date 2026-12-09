#pragma once

#include <cstdint>

namespace dxvk {

  // When DxvkPipelineCache writes its file. A pipeline that the driver found in the cache (a hit) adds nothing to
  // it, so a burst of hits does not rewrite the file: only a miss or a pipeline created without creation feedback
  // (the runtime cannot tell whether it was compiled) counts as a change. A save that failed is retried.
  namespace PipelineCacheSavePolicy {

    // Failed saves in a row that are retried without a new change.
    constexpr uint32_t kMaxSaveRetries = 3;
    // At most one background save in this many seconds, except the first one that changes the file.
    constexpr double kMinSecondsBetweenSaves = 30.0;

    struct State {
      uint32_t changes = 0;            // cacheChanges() now
      uint32_t changesAtLastSave = 0;  // cacheChanges() when the last save started
      bool     lastSaveFailed = false; // the last save did not reach the file
      uint32_t failedSaves = 0;        // failed saves in a row
      bool     restampPending = false; // the file loaded carries another runtime build's stamp
      double   secondsSinceLastSave = 0.0;
    };

    // What the driver cache can have gained: misses, pipelines without creation feedback, and hits that cannot be
    // trusted. A hit is trusted only once the cache holds data from a file this run loaded or saved, because a driver
    // that reports hits on a cache that started empty would otherwise never get its file written.
    inline uint32_t cacheChanges(uint32_t misses, uint32_t withoutFeedback, uint32_t untrustedHits = 0) {
      return misses + withoutFeedback + untrustedHits;
    }

    // Whether onFrame starts a background save, once the compiles have settled.
    inline bool backgroundSaveDue(const State& s) {
      const bool retry = s.lastSaveFailed && s.failedSaves < kMaxSaveRetries;
      if (s.changes == s.changesAtLastSave && !retry && !s.restampPending)
        return false;
      // The first save that changes the file runs at once.
      return s.changesAtLastSave == 0 || s.secondsSinceLastSave >= kMinSecondsBetweenSaves;
    }

    // Whether the destructor saves.
    inline bool shutdownSaveDue(const State& s) {
      return s.changes != s.changesAtLastSave || s.lastSaveFailed || s.restampPending;
    }

  }

}
