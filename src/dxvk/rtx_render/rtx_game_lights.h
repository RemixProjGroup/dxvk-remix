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
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "rtx_frontend_interface.h"
#include "rtx_lights.h"
#include "rtx_types.h"
#include "../util/util_fast_cache.h"

namespace dxvk {
  struct RtLight;
  class SceneManager;
  struct ReplacementBucket;

  // The game lights frontends send each frame the game sets them (frontend::SceneInterface::addGameLights), with the
  // GameMatched lifetime. A light without a USD light replacement goes to LightManager::addGameLight, which matches it
  // to last frame's lights and ages it out. A light with one is keyed here by its hash and position. Its replacement
  // lights are created once and updated at every emission, and they age out like a scene object the frontend stopped
  // drawing (translator::LifetimePolicy, light anti-culling included). A scene clear removes them all.
  class GameLights {
  public:
    explicit GameLights(SceneManager& scene);
    ~GameLights();

    void add(const frontend::FixedFunctionLight* lights, uint32_t count);
    // Ages out the replaced lights the game stopped setting. Later calls in the same frame do nothing.
    void collect();
    // The render origin moved (rtx_render_origin.h): the entries not seen this frame move by delta and are keyed by their
    // new position, so a light that is set again finds its replacement lights. LightManager moves the lights themselves.
    void shiftOrigin(const Vector3d& delta);
    // Returns the counters since the last call.
    frontend::GameLightStats takeStats();

  private:
    struct Entry {
      std::shared_ptr<const ReplacementBucket> bucket;
      std::vector<RtLight*> lights;     // one per light replacement, in bucket order (null = not created)
      Matrix4 transform;                // LightUtils::getLightTransform of the game light
      AxisAlignedBoundingBox lightBounds;
      Vector3 position;                 // The key hashes the position and the asset hash of the game light.
      XXH64_hash_t assetHash = 0;
      uint32_t frameCreated = 0;
      uint32_t frameLastSeen = 0;
      XXH64_hash_t lastLightHash = 0;   // ConvertedLight key of the game light last applied this frame
    };

    // A game light converted this frame. Games set the same lights again for every model draw, so each distinct
    // light is converted, and its replacement looked up, once per frame. Replacements and options change between
    // frames, so the cache is dropped when the frame changes.
    struct ConvertedLight {
      std::optional<RtLight> rtLight;   // empty if the light could not be converted
      XXH64_hash_t key = 0;             // Entry key: the light's hash and position
      Vector3 position;
      XXH64_hash_t assetHash = 0;
      std::shared_ptr<const ReplacementBucket> bucket;
    };
    const ConvertedLight& convert(const frontend::FixedFunctionLight& light, XXH64_hash_t lightHash);

    // Returns the key of the moved entry that the light belongs to. After a shift the light can round differently.
    XXH64_hash_t findShiftedKey(const ConvertedLight& light) const;
    static void destroy(Entry& entry);

    SceneManager& m_scene;
    std::unordered_map<XXH64_hash_t, Entry> m_entries;
    fast_unordered_cache<ConvertedLight> m_converted;
    uint32_t m_convertedFrame = ~0u;
    uint32_t m_shiftFrame = ~0u;
    uint32_t m_collectFrame = ~0u;
    uint64_t m_clearEpoch = ~0ull;
    frontend::GameLightStats m_stats;
  };

} // namespace dxvk
