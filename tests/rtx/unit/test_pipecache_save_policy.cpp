/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#include <cstdint>
#include <iostream>

#include "../../test_utils.h"
#include "../../../src/dxvk/dxvk_pipecache_save_policy.h"

namespace dxvk {
  // Note: Logger needed by some shared code used in this Unit Test.
  Logger Logger::s_instance("test_pipecache_save_policy.log");
}

namespace {
  using namespace dxvk::PipelineCacheSavePolicy;

  void check(bool condition, const char* message) {
    if (!condition) {
      throw dxvk::DxvkError(message);
    }
  }

  void testHitsDoNotSave() {
    // A warm cache: the startup save ran after the 34 pipelines without feedback, then only hits.
    State s;
    s.changes = cacheChanges(0, 34);
    s.changesAtLastSave = s.changes;
    s.secondsSinceLastSave = 600.0;
    check(!backgroundSaveDue(s), "a burst of cache hits must not rewrite the file");
    check(!shutdownSaveDue(s), "shutdown must not save when only hits followed the last save");
  }

  void testFirstChangeSavesAtOnce() {
    State s;
    s.changes = cacheChanges(0, 34); // a driver that reports no feedback for some pipelines still saves once
    s.secondsSinceLastSave = 0.5;
    check(backgroundSaveDue(s), "the first change must save at once");
    check(shutdownSaveDue(s), "shutdown must save an unsaved change");
  }

  void testMissesAreSpacedBy30Seconds() {
    State s;
    s.changesAtLastSave = 10;
    s.changes = 11;
    s.secondsSinceLastSave = kMinSecondsBetweenSaves - 1.0;
    check(!backgroundSaveDue(s), "a miss within 30 s of the last save must wait");
    s.secondsSinceLastSave = kMinSecondsBetweenSaves;
    check(backgroundSaveDue(s), "a miss 30 s after the last save must save");
  }

  void testFailedSaveIsRetried() {
    State s;
    s.changes = 10;
    s.changesAtLastSave = 10;
    s.lastSaveFailed = true;
    s.secondsSinceLastSave = kMinSecondsBetweenSaves;
    for (uint32_t failed = 1; failed < kMaxSaveRetries; ++failed) {
      s.failedSaves = failed;
      check(backgroundSaveDue(s), "a failed save must be retried");
    }
    s.failedSaves = kMaxSaveRetries;
    check(!backgroundSaveDue(s), "retries stop after kMaxSaveRetries failures in a row");
    check(shutdownSaveDue(s), "shutdown must retry a save that failed");
    s.secondsSinceLastSave = 1.0;
    s.failedSaves = 1;
    check(!backgroundSaveDue(s), "a retry must keep the 30 s spacing");
  }

  void testUntrustedHitsSave() {
    // A cache that started empty: a driver that reports every pipeline as a hit must still get its file written.
    State s;
    s.changes = cacheChanges(0, 0, 120);
    s.secondsSinceLastSave = 0.5;
    check(backgroundSaveDue(s), "hits on a cache that started empty must save");
    check(shutdownSaveDue(s), "shutdown must save hits on a cache that started empty");
    s.changesAtLastSave = s.changes;
    check(!backgroundSaveDue(s), "after that save, nothing new must not save again");
  }

  void testRestampSavesOnce() {
    State s;
    s.restampPending = true;
    s.secondsSinceLastSave = 0.0;
    check(backgroundSaveDue(s), "a file from another build must be saved with this build's stamp");
    check(shutdownSaveDue(s), "shutdown must restamp a file from another build");
    s.restampPending = false;
    check(!backgroundSaveDue(s) && !shutdownSaveDue(s), "after the restamp, hits must not save again");
  }
}

int main() {
  try {
    testHitsDoNotSave();
    testUntrustedHitsSave();
    testFirstChangeSavesAtOnce();
    testMissesAreSpacedBy30Seconds();
    testFailedSaveIsRetried();
    testRestampSavesOnce();
    std::cout << "All passed\n";
  } catch (const dxvk::DxvkError& error) {
    std::cerr << error.message() << std::endl;
    return 1;
  }

  return 0;
}
