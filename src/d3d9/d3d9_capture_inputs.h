#pragma once

#include <cstdint>

#include "../util/xxHash/xxhash.h"

namespace dxvk {

  // The streams a vertex declaration names, one bit per stream. Any other stream holds what an earlier draw left bound.
  template<typename Elements>
  uint32_t declaredStreams(const Elements& elements, uint32_t maxStreams) {
    uint32_t streams = 0;
    for (const auto& element : elements) {
      streams |= element.Stream < maxStreams ? 1u << element.Stream : 0u;
    }
    return streams;
  }

  // Returns true when a stream the vertex declaration names passes the test, which takes the number of the stream.
  template<typename Elements, typename Test>
  bool anyDeclaredStream(const Elements& elements, uint32_t maxStreams, Test&& test) {
    const uint32_t streams = declaredStreams(elements, maxStreams);
    for (uint32_t i = 0; i < maxStreams; ++i) {
      if (((streams >> i) & 1u) != 0 && test(i)) {
        return true;
      }
    }
    return false;
  }

  // One vertex stream a world-space capture reads.
  struct CaptureStream {
    uint32_t index = 0;
    uint32_t stride = 0;
    uint64_t offset = 0;
    uint64_t resource = 0;
    uint64_t version = 0;
    // The hash of the bytes the draw reads, for a buffer the game refills. 0 for other buffers, and when the bytes cannot
    // be read.
    XXH64_hash_t content = 0;
  };

  // Adds one stream to a key over the vertex data of a capture. A refilled buffer counts by its content, so the same
  // vertices written again keep the key. Other streams count by buffer, content version and offset.
  inline XXH64_hash_t mixCaptureStream(XXH64_hash_t key, const CaptureStream& stream) {
    if (stream.content != 0) {
      const uint64_t parts[3] = { stream.index, stream.stride, stream.content };
      return XXH3_64bits_withSeed(parts, sizeof(parts), key);
    }
    const uint64_t parts[5] = { stream.index, stream.resource, stream.version, stream.offset, stream.stride };
    return XXH3_64bits_withSeed(parts, sizeof(parts), key);
  }

  // The vertex shader part of a captured draw's geometry hash. The other parts cover the positions and texcoords the draw
  // gives the shader, so this one covers what else moves its output: the shader with its constants, and every stream it
  // reads, such as a second one with a flag per vertex that raises or lowers it. The scene keeps its copy of an object
  // while the geometry hash stays the same.
  inline XXH64_hash_t captureShaderHash(XXH64_hash_t shaderAndConstants, XXH64_hash_t streams) {
    return streams != 0 ? XXH3_64bits_withSeed(&streams, sizeof(streams), shaderAndConstants) : shaderAndConstants;
  }

}
