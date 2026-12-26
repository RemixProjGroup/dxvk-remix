#pragma once

// The buffers captured vertices go into, taken again once nothing reads them any more
// (rtx.worldSpaceCapture.poolCaptureBuffers). See documentation/WorldSpaceShaderCapture.md, "Checking the captured
// positions".
// Pure logic without runtime types, so it can be unit tested (tests/rtx/unit/test_capture_pool.cpp).

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace dxvk::capture_reuse {

  // Buffer is a counted reference whose default value holds nothing.
  template<typename Buffer, size_t SizeClasses>
  class BufferPool {
  public:
    // The processor, the graphics card and the motion of the next frame read a capture for a few frames. A buffer in use
    // for longer holds the kept vertices of an object that stands still, and leaves the pool.
    static constexpr uint32_t kReadFrames = 8;
    // A buffer no capture took for so long is not needed any more.
    static constexpr uint32_t kUnusedFrames = 64;
    // Freeing a buffer costs processor time, so the unused ones of a size go a few at a time.
    static constexpr uint32_t kFreedPerFrame = 8;

    // The buffer of a size that was handed out longest ago, if idle(buffer) says that only the pool holds it.
    template<typename Idle>
    std::optional<Buffer> take(size_t sizeClass, uint32_t frame, Idle&& idle) {
      Queue& queue = m_queues[sizeClass];
      while (!queue.empty()) {
        const Entry& oldest = queue.oldest();
        const bool free = idle(oldest.buffer);
        if (!free && frame - oldest.frame <= kReadFrames) {
          break;
        }
        Buffer buffer = queue.pop();
        if (free) {
          queue.push(buffer, frame);
          return buffer;
        }
      }
      return std::nullopt;
    }

    // Takes a new buffer that is handed out in this frame.
    void add(size_t sizeClass, uint32_t frame, const Buffer& buffer) {
      m_queues[sizeClass].push(buffer, frame);
    }

    // Called once per frame.
    void freeUnused(uint32_t frame) {
      for (Queue& queue : m_queues) {
        for (uint32_t i = 0; i < kFreedPerFrame && !queue.empty() && frame - queue.oldest().frame > kUnusedFrames; ++i) {
          queue.pop();
        }
      }
    }

    size_t size() const {
      size_t buffers = 0;
      for (const Queue& queue : m_queues) {
        buffers += queue.size();
      }
      return buffers;
    }

    static constexpr size_t sizeClasses() {
      return SizeClasses;
    }

  private:
    struct Entry {
      Buffer buffer;
      // The frame it was last handed out in.
      uint32_t frame = 0;
    };

    // The buffers in the order they were handed out.
    class Queue {
    public:
      bool empty() const {
        return m_first == m_entries.size();
      }

      size_t size() const {
        return m_entries.size() - m_first;
      }

      const Entry& oldest() const {
        return m_entries[m_first];
      }

      void push(const Buffer& buffer, uint32_t frame) {
        m_entries.push_back({ buffer, frame });
      }

      Buffer pop() {
        Buffer buffer = std::exchange(m_entries[m_first].buffer, Buffer());
        ++m_first;
        // Removing the empty front once it is half of the array keeps the cost per buffer constant.
        if (m_first * 2 >= m_entries.size()) {
          m_entries.erase(m_entries.begin(), m_entries.begin() + m_first);
          m_first = 0;
        }
        return buffer;
      }

    private:
      std::vector<Entry> m_entries;
      size_t m_first = 0;
    };

    std::array<Queue, SizeClasses> m_queues;
  };

} // namespace dxvk::capture_reuse
