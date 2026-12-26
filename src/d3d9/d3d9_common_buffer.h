#pragma once

#include <cstring>
#include <memory>
#include <utility>

#include "d3d9_device_child.h"
#include "d3d9_format.h"
#include "../dxvk/dxvk_buffer.h"
#include "../util/util_memoization.h"
#include "../frontends/translator/resource_stamp.h"

namespace dxvk {

  /**
   * \brief Buffer map mode
   */
  enum D3D9_COMMON_BUFFER_MAP_MODE {
    D3D9_COMMON_BUFFER_MAP_MODE_BUFFER,
    D3D9_COMMON_BUFFER_MAP_MODE_DIRECT
  };

  /**
   * \brief Common buffer descriptor
   */
  struct D3D9_BUFFER_DESC {
    D3DRESOURCETYPE Type;
    UINT            Size;
    DWORD           Usage;
    D3D9Format      Format;
    D3DPOOL         Pool;
    DWORD           FVF;
  };

  /**
   * \brief The type of buffer you want to use
   */
  enum D3D9_COMMON_BUFFER_TYPE {
    D3D9_COMMON_BUFFER_TYPE_MAPPING,
    D3D9_COMMON_BUFFER_TYPE_STAGING,
    D3D9_COMMON_BUFFER_TYPE_REAL
  };

  struct D3D9Range {
    D3D9Range() { Clear(); }

    D3D9Range(uint32_t min, uint32_t max)
    : min(min),
      max(max) {

    }

    inline bool IsDegenerate() { return min == max; }

    inline void Conjoin(D3D9Range range) {
      if (IsDegenerate())
        *this = range;
      else {
        min = std::min(range.min, min);
        max = std::max(range.max, max);
      }
    }

    inline bool Overlaps(D3D9Range range) {
      if (IsDegenerate())
        return false;

      return range.max > min && range.min < max;
    }

    inline void Clear() { min = 0; max = 0; }

    uint32_t min = 0;
    uint32_t max = 0;
  };

  class D3D9CommonBuffer {
    static constexpr VkDeviceSize BufferSliceAlignment = 64;
  public:

    D3D9CommonBuffer(
            D3D9DeviceEx*      pDevice,
      const D3D9_BUFFER_DESC*  pDesc);

    HRESULT Lock(
            UINT   OffsetToLock,
            UINT   SizeToLock,
            void** ppbData,
            DWORD  Flags);

    HRESULT Unlock();

    /**
    * \brief Determine the mapping mode of the buffer, (ie. direct mapping or backed)
    */
    inline D3D9_COMMON_BUFFER_MAP_MODE DetermineMapMode(const D3D9Options* options) const {
      return (m_desc.Pool == D3DPOOL_DEFAULT && (m_desc.Usage & (D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY)) && options->allowDirectBufferMapping)
        ? D3D9_COMMON_BUFFER_MAP_MODE_DIRECT
        : D3D9_COMMON_BUFFER_MAP_MODE_BUFFER;
    }

    /**
    * \brief Get the mapping mode of the buffer, (ie. direct mapping or backed)
    */
    inline D3D9_COMMON_BUFFER_MAP_MODE GetMapMode() const {
      return m_mapMode;
    }

    /**
    * \brief Abstraction for getting a type of buffer (mapping/staging/the real buffer) across mapping modes.
    */
    template <D3D9_COMMON_BUFFER_TYPE Type>
    inline const Rc<DxvkBuffer>& GetBuffer() const {
      if constexpr (Type == D3D9_COMMON_BUFFER_TYPE_MAPPING)
        return GetMapBuffer();
      else if constexpr (Type == D3D9_COMMON_BUFFER_TYPE_STAGING)
        return GetStagingBuffer();
      else //if constexpr (Type == D3D9_COMMON_BUFFER_TYPE_REAL)
        return GetRealBuffer();
    }

    template <D3D9_COMMON_BUFFER_TYPE Type>
    inline DxvkBufferSlice GetBufferSlice() const {
      return GetBufferSlice<Type>(0, m_desc.Size);
    }

    template <D3D9_COMMON_BUFFER_TYPE Type>
    inline DxvkBufferSlice GetBufferSlice(VkDeviceSize offset) const {
      return GetBufferSlice<Type>(offset, m_desc.Size - offset);
    }

    template <D3D9_COMMON_BUFFER_TYPE Type>
    inline DxvkBufferSlice GetBufferSlice(VkDeviceSize offset, VkDeviceSize length) const {
      if (likely(length && offset < m_desc.Size)) {
        return DxvkBufferSlice(GetBuffer<Type>(), offset,
          std::min<VkDeviceSize>(m_desc.Size - offset, length));
      }

      return DxvkBufferSlice();
    }

    inline DxvkBufferSliceHandle AllocMapSlice() {
      return GetMapBuffer()->allocSlice();
    }

    inline DxvkBufferSliceHandle DiscardMapSlice() {
      m_sliceHandle = GetMapBuffer()->allocSlice();
      return m_sliceHandle;
    }

    inline DxvkBufferSliceHandle GetMappedSlice() const {
      return m_sliceHandle;
    }

    inline DWORD GetMapFlags() const      { return m_mapFlags; }
    inline void SetMapFlags(DWORD Flags)  { m_mapFlags = Flags; }

    inline const D3D9_BUFFER_DESC* Desc() const { return &m_desc; }

    static HRESULT ValidateBufferProperties(const D3D9_BUFFER_DESC* pDesc);

    /**
     * \brief The range of the buffer that was changed using Lock calls
     */
    inline D3D9Range& DirtyRange()  { return m_dirtyRange; }

    /**
     * \brief The range of the buffer that might currently be read by the GPU
     */
    inline D3D9Range& GPUReadingRange() { return m_gpuReadingRange; }

    /**
    * \brief Whether or not the buffer was written to by the GPU (in IDirect3DDevice9::ProcessVertices)
    */
    inline bool WasWrittenByGPU() const     { return m_wasWrittenByGPU; }

    /**
    * \brief Sets whether or not the buffer was written to by the GPU
    */
    inline void SetWrittenByGPU(bool state) { m_wasWrittenByGPU = state; }

    inline uint32_t IncrementLockCount() { return ++m_lockCount; }
    inline uint32_t DecrementLockCount() {
      if (m_lockCount == 0)
        return 0;

      return --m_lockCount;
    }
    inline uint32_t GetLockCount() const { return m_lockCount; }

    /**
     * \brief Whether or not the staging buffer needs to be copied to the actual buffer
     */
    inline bool NeedsUpload() { return m_desc.Pool != D3DPOOL_DEFAULT && !m_dirtyRange.IsDegenerate(); }

    inline bool DoesStagingBufferUploads() const { return m_uploadUsingStaging; }

    inline void EnableStagingBufferUploads() {
      if (GetMapMode() != D3D9_COMMON_BUFFER_MAP_MODE_BUFFER)
        return;

      m_uploadUsingStaging = true;
    }

    /**
     * \brief Whether a draw could have read the buffer, which it can once it was bound
     */
    inline bool WasBound() const { return m_wasBound; }
    inline void SetBound() { m_wasBound = true; }

    /**
     * \brief CPU copy that locks of a directly mapped buffer write to
     *
     * Every unlock uploads the copy to fresh memory, so rewriting the buffer in place never waits for the draws that
     * still read the last contents. Empty until EnableRewriteCopy.
     */
    inline uint8_t* GetRewriteCopy() const { return m_rewriteCopy.get(); }
    inline void DropRewriteCopy() { m_rewriteCopy.reset(); }

    // Whether a lock wrote to the copy since the last upload.
    inline bool TakeRewriteCopyWritten() { return std::exchange(m_rewriteCopyWritten, false); }
    inline void SetRewriteCopyWritten() { m_rewriteCopyWritten = m_rewriteCopy != nullptr; }

    // The caller made sure that nothing writes to the mapped memory any more.
    void EnableRewriteCopy() {
      m_rewriteCopy = std::make_unique<uint8_t[]>(m_desc.Size);
      std::memcpy(m_rewriteCopy.get(), m_sliceHandle.mapPtr, m_desc.Size);
    }

    void PreLoad();

     /**
     * \brief Tracks sequence number
     *
     * Stores which CS chunk the resource was last used on.
     * \param [in] Seq Sequence number
     */
    void TrackMappingBufferSequenceNumber(uint64_t Seq) {
      m_seq = Seq;
    }


    /**
     * \brief Queries sequence number for a given subresource
     *
     * Returns which CS chunk the resource was last used on.
     * \param [in] Subresource Subresource index
     * \returns Sequence number for the given subresource
     */
    uint64_t GetMappingBufferSequenceNumber() const {
      return m_seq;
    }

    // NV-DXVK start: Implement memoization for some expensive CPU operations
    struct RemixIndexBufferMemoizationData {
      DxvkBufferSlice slice;
      uint32_t min, max;
      // The indices use every vertex from min to max. Only found with world-space capture on, false otherwise.
      bool usesEveryVertex = false;
    };
    using RemixIboMemoizer = MemoryRegionMemoizer<RemixIndexBufferMemoizationData>;
    RemixIboMemoizer remixMemoization;

    // Bumped wherever remixMemoization is invalidated, i.e. on every CPU write-lock of this
    // buffer. Callers that want to know "has this buffer's content changed since I last looked"
    // without re-reading it can compare this counter. It intentionally shares the invalidation
    // hooks of the memoizer above so the two can never disagree about what is stale.
    // Values come from one process-wide counter (nextRemixContentVersion), so a new buffer created
    // at a freed buffer's address never repeats a (pointer, version) pair the geometry hash memo
    // (D3D9Rtx::buildGeometryHashMemoizationKey) keys on.
    static uint64_t nextRemixContentVersion() {
      static std::atomic<uint64_t> s_counter { 0 };
      return s_counter.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    uint64_t remixContentVersion = nextRemixContentVersion();
    // NV-DXVK end

    // D3D9 v2: never-reused object id; the version is remixContentVersion.
    uint64_t remixResourceId = translator::nextStamp();
    // Counts the honoured D3DLOCK_DISCARD locks. A buffer discarded more than once is a ring the CPU refills, so the
    // D3D9 v2 frontend treats its draws as dynamic sources (a single discard is often just the initial fill).
    uint32_t remixDiscards = 0;
    // Counts the frames in which the CPU wrote to the buffer without discarding it. A buffer written in more than two
    // frames is a ring the CPU refills in place, which the D3D9 v2 frontend treats as a dynamic source too.
    uint32_t remixRewriteFrames = 0;
    uint32_t remixLastRewriteFrame = UINT32_MAX;

  private:

    Rc<DxvkBuffer> CreateBuffer() const;
    Rc<DxvkBuffer> CreateStagingBuffer() const;

    inline const Rc<DxvkBuffer>& GetMapBuffer() const {
      return m_stagingBuffer != nullptr ? m_stagingBuffer : m_buffer;
    }

    inline const Rc<DxvkBuffer>& GetStagingBuffer() const {
      return m_stagingBuffer;
    }

    inline const Rc<DxvkBuffer>& GetRealBuffer() const {
      return m_buffer;
    }

    D3D9DeviceEx*               m_parent;
    const D3D9_BUFFER_DESC      m_desc;
    D3D9_COMMON_BUFFER_MAP_MODE m_mapMode;
    DWORD                       m_mapFlags = 0;
    bool                        m_wasWrittenByGPU = false;
    bool                        m_uploadUsingStaging = false;
    bool                        m_wasBound = false;
    bool                        m_rewriteCopyWritten = false;
    std::unique_ptr<uint8_t[]>  m_rewriteCopy;

    Rc<DxvkBuffer>              m_buffer;
    Rc<DxvkBuffer>              m_stagingBuffer;

    DxvkBufferSliceHandle       m_sliceHandle;

    D3D9Range                   m_dirtyRange;
    D3D9Range                   m_gpuReadingRange;

    uint32_t                    m_lockCount = 0;

    uint64_t                    m_seq = 0ull;

  };

}