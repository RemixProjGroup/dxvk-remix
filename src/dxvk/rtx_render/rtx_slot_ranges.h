#pragma once

// The surface table, described by runs of slots instead of by slot.
//
// Every surface slot belongs to one run. An ordinary surface is a run of one slot. A point instancer is one run of a slot
// per placement: the CPU writes the first slot (the template), and the other slots are copies of it. The tables that are
// indexed by surface slot keep one entry per run, so a frame's CPU cost follows the number of runs, not the number of slots.
//
// Every table remembers what its GPU buffer holds, together with the layout it was written for, and uploads only what
// differs. Nothing here needs a device, so tests/rtx/unit/test_slot_ranges.cpp checks it against plain per-slot tables.

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

namespace dxvk::slot_ranges {

  struct SlotRun {
    uint32_t first = 0;
    uint32_t count = 0;

    uint32_t end() const { return first + count; }
    bool operator==(const SlotRun& o) const { return first == o.first && count == o.count; }
    bool operator!=(const SlotRun& o) const { return !(*this == o); }
  };

  // Slots [begin, end) to upload.
  struct SlotSpan {
    uint32_t begin = 0;
    uint32_t end = 0;
  };

  constexpr uint32_t kNoRun = UINT32_MAX;

  // Changed slots separated by at most this many unchanged ones are uploaded in one write.
  constexpr uint32_t kMergeGap = 8;

  // The largest single write, which bounds the scratch memory for expanded copies.
  constexpr size_t kMaxWriteBytes = size_t(4) << 20;

  // Adds changed slots to a list in ascending order.
  inline void addChangedSlots(std::vector<SlotSpan>& spans, uint32_t begin, uint32_t end) {
    if (!spans.empty() && begin <= spans.back().end + kMergeGap) {
      spans.back().end = std::max(spans.back().end, end);
    } else {
      spans.push_back({ begin, end });
    }
  }

  // The runs of a table, in slot order and without gaps.
  class SlotLayout {
  public:
    void clear() {
      m_runs.clear();
      m_slotCount = 0;
    }

    // Returns the first slot of the new run.
    uint32_t append(uint32_t count) {
      const uint32_t first = m_slotCount;
      m_runs.push_back({ first, count });
      m_slotCount += count;
      return first;
    }

    // Sets the size, for callers that write the new runs themselves with setRun.
    void resize(size_t runCount, uint32_t slotCount) {
      m_runs.resize(runCount);
      m_slotCount = slotCount;
    }
    void setRun(size_t index, const SlotRun& run) { m_runs[index] = run; }

    const std::vector<SlotRun>& runs() const { return m_runs; }
    size_t runCount() const { return m_runs.size(); }
    uint32_t slotCount() const { return m_slotCount; }

    // Returns the run that holds a slot, or kNoRun.
    // The hint is a run index, updated to the found one. Lookups in ascending order then rarely search.
    uint32_t findRun(uint32_t slot, uint32_t& hint) const {
      if (slot >= m_slotCount) {
        return kNoRun;
      }
      for (uint32_t candidate = hint; candidate < m_runs.size() && candidate - hint < 2; ++candidate) {
        if (slot >= m_runs[candidate].first && slot < m_runs[candidate].end()) {
          hint = candidate;
          return candidate;
        }
      }
      const auto next = std::upper_bound(m_runs.begin(), m_runs.end(), slot,
                                         [](uint32_t s, const SlotRun& run) { return s < run.first; });
      hint = uint32_t(next - m_runs.begin()) - 1;
      return hint;
    }

  private:
    std::vector<SlotRun> m_runs;
    uint32_t m_slotCount = 0;
  };

  // Who writes the slots of a run after its first.
  enum class CopySlots {
    WrittenByGpu,   // The point instancer culling pass. The CPU does not know their content.
    RepeatTemplate, // The CPU, with the record of the first slot.
  };

  // A GPU buffer with one fixed-size record per slot.
  //
  // Per frame: begin(), then write every run's record, then noteRecord() for each run (WrittenByGpu only), then upload().
  // record() and noteRecord() may run on several threads for different runs.
  class SlotRecordTable {
  public:
    SlotRecordTable(size_t recordSize, CopySlots copies)
      : m_recordSize(recordSize)
      , m_copies(copies) { }

    void begin(const std::vector<SlotRun>& runs) {
      m_runs.assign(runs.begin(), runs.end());
      m_records.resize(m_runs.size() * m_recordSize);
      if (m_copies == CopySlots::WrittenByGpu) {
        m_changed.assign(m_runs.size(), 0);
        matchTemplates();
      }
    }

    // Adds one more slot after the table's last.
    void appendSlot() {
      m_runs.push_back({ slotCount(), 1 });
      m_records.resize(m_runs.size() * m_recordSize);
      if (m_copies == CopySlots::WrittenByGpu) {
        m_changed.push_back(0);
        matchTemplates();
      }
    }

    unsigned char* records() { return m_records.data(); }
    unsigned char* record(size_t run) { return m_records.data() + run * m_recordSize; }

    void noteRecord(size_t run) {
      const uint32_t uploaded = m_uploadedRunOf[run];
      m_changed[run] = uploaded == kNoRun ||
        std::memcmp(record(run), m_uploadedRecords.data() + size_t(uploaded) * m_recordSize, m_recordSize) != 0;
    }

    // Writes the changed records with write(byteOffset, byteSize, bytes) and returns the number of bytes written.
    // A template slot counts as unchanged only when the last upload had a template in that slot with the same record. A slot
    // the GPU wrote since is never taken for one the CPU wrote.
    template<typename Write>
    size_t upload(Write&& write) {
      findChangedSpans();
      size_t written = 0;
      const uint32_t slotsPerWrite = uint32_t(std::max<size_t>(kMaxWriteBytes / m_recordSize, 1));
      for (const SlotSpan& span : m_spans) {
        for (uint32_t begin = span.begin; begin < span.end; begin += std::min(slotsPerWrite, span.end - begin)) {
          const uint32_t end = begin + std::min(slotsPerWrite, span.end - begin);
          const unsigned char* bytes = expand(begin, end);
          const size_t offset = size_t(begin) * m_recordSize;
          const size_t size = size_t(end - begin) * m_recordSize;
          write(offset, size, bytes);
          written += size;
          if (m_mirrorEnabled) {
            m_mirror.resize(std::max(m_mirror.size(), offset + size));
            std::memcpy(m_mirror.data() + offset, bytes, size);
          }
        }
      }
      if (m_mirrorEnabled && m_copies == CopySlots::WrittenByGpu) {
        m_mirror.resize(std::max(m_mirror.size(), size_t(slotCount()) * m_recordSize));
        for (const SlotRun& run : m_runs) {
          std::memset(m_mirror.data() + (size_t(run.first) + 1) * m_recordSize, 0xA5, size_t(run.count - 1) * m_recordSize);
        }
      }
      m_uploadedRuns.swap(m_runs);
      m_uploadedRecords.swap(m_records);
      return written;
    }

    // The buffer's content is unknown from here on, for example because it is new. With WrittenByGpu, call it before begin().
    void forget() {
      m_uploadedRuns.clear();
      m_uploadedRecords.clear();
      m_mirror.clear();
    }

    // What the buffer holds: the runs of the last upload and one record per run.
    const std::vector<SlotRun>& uploadedRuns() const { return m_uploadedRuns; }
    const unsigned char* uploadedRecord(size_t run) const { return m_uploadedRecords.data() + run * m_recordSize; }

    // Self-check: keeps a full copy of the buffer, written only by the uploads. Turning it on forgets the buffer.
    void setMirror(bool enabled) {
      if (enabled != m_mirrorEnabled) {
        m_mirrorEnabled = enabled;
        forget();
        m_mirror.shrink_to_fit();
      }
    }

    // Counts the slots whose bytes in the full copy differ from the last upload's table, built slot by slot.
    uint32_t countMirrorMismatches() const {
      if (!m_mirrorEnabled) {
        return 0;
      }
      uint32_t mismatches = 0;
      for (size_t r = 0; r < m_uploadedRuns.size(); ++r) {
        const SlotRun& run = m_uploadedRuns[r];
        for (uint32_t slot = run.first; slot < run.end(); ++slot) {
          const size_t offset = size_t(slot) * m_recordSize;
          if (offset + m_recordSize > m_mirror.size()) {
            ++mismatches;
          } else if (slot != run.first && m_copies == CopySlots::WrittenByGpu) {
            const unsigned char* bytes = m_mirror.data() + offset;
            mismatches += std::all_of(bytes, bytes + m_recordSize, [](unsigned char b) { return b == 0xA5; }) ? 0 : 1;
          } else {
            mismatches += std::memcmp(m_mirror.data() + offset, uploadedRecord(r), m_recordSize) != 0 ? 1 : 0;
          }
        }
      }
      return mismatches;
    }

  private:
    uint32_t slotCount() const { return m_runs.empty() ? 0 : m_runs.back().end(); }

    // For every run, the uploaded run with the same first slot.
    void matchTemplates() {
      m_uploadedRunOf.resize(m_runs.size());
      size_t uploaded = 0;
      for (size_t r = 0; r < m_runs.size(); ++r) {
        while (uploaded < m_uploadedRuns.size() && m_uploadedRuns[uploaded].first < m_runs[r].first) {
          ++uploaded;
        }
        m_uploadedRunOf[r] = uploaded < m_uploadedRuns.size() && m_uploadedRuns[uploaded].first == m_runs[r].first
          ? uint32_t(uploaded)
          : kNoRun;
      }
    }

    void findChangedSpans() {
      m_spans.clear();
      if (m_copies == CopySlots::WrittenByGpu) {
        for (size_t r = 0; r < m_runs.size(); ++r) {
          if (m_changed[r]) {
            addChangedSlots(m_spans, m_runs[r].first, m_runs[r].first + 1);
          }
        }
        return;
      }

      // Both tables are constant over a run, so one comparison covers each overlap of a new run with an uploaded one.
      size_t uploaded = 0;
      for (size_t r = 0; r < m_runs.size(); ++r) {
        const SlotRun& run = m_runs[r];
        for (uint32_t slot = run.first; slot < run.end();) {
          while (uploaded < m_uploadedRuns.size() && m_uploadedRuns[uploaded].end() <= slot) {
            ++uploaded;
          }
          if (uploaded == m_uploadedRuns.size()) {
            addChangedSlots(m_spans, slot, run.end());
            break;
          }
          const uint32_t end = std::min(run.end(), m_uploadedRuns[uploaded].end());
          if (std::memcmp(record(r), uploadedRecord(uploaded), m_recordSize) != 0) {
            addChangedSlots(m_spans, slot, end);
          }
          slot = end;
        }
      }
    }

    // Returns the records of slots [begin, end). Slots the GPU writes read as zero.
    const unsigned char* expand(uint32_t begin, uint32_t end) {
      const auto next = std::upper_bound(m_runs.begin(), m_runs.end(), begin,
                                         [](uint32_t s, const SlotRun& run) { return s < run.first; });
      size_t r = size_t(next - m_runs.begin()) - 1;
      const size_t lastRun = r + (end - begin) - 1;
      if (m_runs[r].first == begin && lastRun < m_runs.size() && m_runs[lastRun].first == end - 1) {
        return record(r);
      }
      m_scratch.resize(size_t(end - begin) * m_recordSize);
      unsigned char* out = m_scratch.data();
      for (uint32_t slot = begin; slot < end; ++slot, out += m_recordSize) {
        if (slot == m_runs[r].end()) {
          ++r;
        }
        if (slot != m_runs[r].first && m_copies == CopySlots::WrittenByGpu) {
          std::memset(out, 0, m_recordSize);
        } else {
          std::memcpy(out, record(r), m_recordSize);
        }
      }
      return m_scratch.data();
    }

    const size_t m_recordSize;
    const CopySlots m_copies;
    std::vector<SlotRun> m_runs;
    std::vector<unsigned char> m_records;
    std::vector<uint8_t> m_changed;
    std::vector<uint32_t> m_uploadedRunOf;
    std::vector<SlotRun> m_uploadedRuns;
    std::vector<unsigned char> m_uploadedRecords;
    std::vector<SlotSpan> m_spans;
    std::vector<unsigned char> m_scratch;
    bool m_mirrorEnabled = false;
    std::vector<unsigned char> m_mirror;
  };

  // Entries first + k hold value + k * step, for k in [0, count).
  struct ValueRun {
    uint32_t first = 0;
    uint32_t count = 0;
    uint32_t value = 0;
    uint32_t step = 0;

    uint32_t end() const { return first + count; }
    uint32_t at(uint32_t entry) const { return value + (entry - first) * step; }
  };

  // A GPU buffer of uint32_t made of runs that are constant or rise evenly. Entries without a run hold the fill value.
  // Per frame: begin(), then add() for every run in any order, then upload().
  class SlotValueTable {
  public:
    explicit SlotValueTable(uint32_t fillValue)
      : m_fillValue(fillValue) { }

    void begin() { m_added.clear(); }

    void add(uint32_t first, uint32_t count, uint32_t value, uint32_t step = 0) {
      if (count != 0) {
        m_added.push_back({ first, count, value, step });
      }
    }

    // Writes the changed entries of [0, entryCount) with write(byteOffset, byteSize, bytes) and returns the bytes written.
    template<typename Write>
    size_t upload(uint32_t entryCount, Write&& write) {
      fillGaps(entryCount);
      findChangedSpans();
      size_t written = 0;
      constexpr uint32_t kEntriesPerWrite = uint32_t(kMaxWriteBytes / sizeof(uint32_t));
      for (const SlotSpan& span : m_spans) {
        for (uint32_t begin = span.begin; begin < span.end; begin += std::min(kEntriesPerWrite, span.end - begin)) {
          const uint32_t end = begin + std::min(kEntriesPerWrite, span.end - begin);
          expand(m_runs, begin, end, m_scratch);
          const size_t offset = size_t(begin) * sizeof(uint32_t);
          const size_t size = size_t(end - begin) * sizeof(uint32_t);
          write(offset, size, m_scratch.data());
          written += size;
          if (m_mirrorEnabled) {
            m_mirror.resize(std::max<size_t>(m_mirror.size(), end));
            std::copy(m_scratch.begin(), m_scratch.end(), m_mirror.begin() + begin);
          }
        }
      }
      m_uploadedRuns.swap(m_runs);
      return written;
    }

    void forget() {
      m_uploadedRuns.clear();
      m_mirror.clear();
    }

    // The entries of the last upload, one by one.
    std::vector<uint32_t> uploadedEntries() const {
      std::vector<uint32_t> entries;
      expand(m_uploadedRuns, 0, m_uploadedRuns.empty() ? 0 : m_uploadedRuns.back().end(), entries);
      return entries;
    }

    // Self-check: as SlotRecordTable::setMirror.
    void setMirror(bool enabled) {
      if (enabled != m_mirrorEnabled) {
        m_mirrorEnabled = enabled;
        forget();
        m_mirror.shrink_to_fit();
      }
    }
    uint32_t countMirrorMismatches() const {
      if (!m_mirrorEnabled) {
        return 0;
      }
      const std::vector<uint32_t> entries = uploadedEntries();
      uint32_t mismatches = 0;
      for (size_t i = 0; i < entries.size(); ++i) {
        mismatches += i >= m_mirror.size() || m_mirror[i] != entries[i] ? 1 : 0;
      }
      return mismatches;
    }

  private:
    void fillGaps(uint32_t entryCount) {
      const auto byFirst = [](const ValueRun& a, const ValueRun& b) { return a.first < b.first; };
      if (!std::is_sorted(m_added.begin(), m_added.end(), byFirst)) {
        std::sort(m_added.begin(), m_added.end(), byFirst);
      }
      m_runs.clear();
      uint32_t covered = 0;
      for (ValueRun run : m_added) {
        assert(run.first >= covered);
        if (run.first >= entryCount) {
          break;
        }
        run.count = std::min(run.count, entryCount - run.first);
        if (run.first > covered) {
          m_runs.push_back({ covered, run.first - covered, m_fillValue, 0 });
        }
        m_runs.push_back(run);
        covered = run.end();
      }
      if (covered < entryCount) {
        m_runs.push_back({ covered, entryCount - covered, m_fillValue, 0 });
      }
    }

    void findChangedSpans() {
      m_spans.clear();
      size_t uploaded = 0;
      for (const ValueRun& run : m_runs) {
        for (uint32_t entry = run.first; entry < run.end();) {
          while (uploaded < m_uploadedRuns.size() && m_uploadedRuns[uploaded].end() <= entry) {
            ++uploaded;
          }
          if (uploaded == m_uploadedRuns.size()) {
            addChangedSlots(m_spans, entry, run.end());
            break;
          }
          const ValueRun& old = m_uploadedRuns[uploaded];
          const uint32_t end = std::min(run.end(), old.end());
          if (run.at(entry) != old.at(entry) || (end - entry > 1 && run.step != old.step)) {
            addChangedSlots(m_spans, entry, end);
          }
          entry = end;
        }
      }
    }

    static void expand(const std::vector<ValueRun>& runs, uint32_t begin, uint32_t end, std::vector<uint32_t>& out) {
      out.resize(end - begin);
      if (begin == end) {
        return;
      }
      auto run = std::upper_bound(runs.begin(), runs.end(), begin,
                                  [](uint32_t s, const ValueRun& r) { return s < r.first; }) - 1;
      for (uint32_t entry = begin; entry < end; ++entry) {
        if (entry == run->end()) {
          ++run;
        }
        out[entry - begin] = run->at(entry);
      }
    }

    const uint32_t m_fillValue;
    std::vector<ValueRun> m_added;
    std::vector<ValueRun> m_runs;
    std::vector<ValueRun> m_uploadedRuns;
    std::vector<SlotSpan> m_spans;
    std::vector<uint32_t> m_scratch;
    bool m_mirrorEnabled = false;
    std::vector<uint32_t> m_mirror;
  };

  // A GPU buffer of shared immutable lists, one after another. A list that was uploaded to the same place is recognized by
  // its pointer (the table keeps it alive, so the address is not reused), or else by its content.
  // Per frame: begin(), then add() for every list, then upload().
  template<typename T>
  class SharedListTable {
  public:
    using List = std::shared_ptr<const std::vector<T>>;

    void begin() {
      m_entries.clear();
      m_size = 0;
    }

    // Adds the list's first count elements and returns the index of the first one in the buffer.
    uint32_t add(const List& list, uint32_t count) {
      const uint32_t first = m_size;
      if (count != 0) {
        m_entries.push_back({ list, { first, count } });
        m_size += count;
      }
      return first;
    }

    uint32_t size() const { return m_size; }

    // Writes the changed lists with write(byteOffset, byteSize, bytes) and returns the number of bytes written.
    template<typename Write>
    size_t upload(Write&& write) {
      size_t written = 0;
      size_t uploaded = 0;
      size_t changedBegin = SIZE_MAX;
      const auto flush = [&](size_t changedEnd) {
        if (changedBegin != SIZE_MAX) {
          written += writeEntries(changedBegin, changedEnd, write);
          changedBegin = SIZE_MAX;
        }
      };
      for (size_t i = 0; i < m_entries.size(); ++i) {
        const Entry& entry = m_entries[i];
        while (uploaded < m_uploadedEntries.size() && m_uploadedEntries[uploaded].run.first < entry.run.first) {
          ++uploaded;
        }
        const bool unchanged = uploaded < m_uploadedEntries.size() && m_uploadedEntries[uploaded].run == entry.run &&
          (m_uploadedEntries[uploaded].list == entry.list ||
           std::memcmp(m_uploadedEntries[uploaded].list->data(), entry.list->data(), size_t(entry.run.count) * sizeof(T)) == 0);
        if (unchanged) {
          flush(i);
        } else if (changedBegin == SIZE_MAX) {
          changedBegin = i;
        }
      }
      flush(m_entries.size());
      m_uploadedEntries.swap(m_entries);
      return written;
    }

    void forget() {
      m_uploadedEntries.clear();
      m_mirror.clear();
    }

    // Self-check: as SlotRecordTable::setMirror. It also finds a list that was changed in place.
    void setMirror(bool enabled) {
      if (enabled != m_mirrorEnabled) {
        m_mirrorEnabled = enabled;
        forget();
        m_mirror.shrink_to_fit();
      }
    }
    uint32_t countMirrorMismatches() const {
      uint32_t mismatches = 0;
      for (size_t i = 0; m_mirrorEnabled && i < m_uploadedEntries.size(); ++i) {
        const SlotRun& run = m_uploadedEntries[i].run;
        const size_t size = size_t(run.count) * sizeof(T);
        const size_t offset = size_t(run.first) * sizeof(T);
        mismatches += offset + size > m_mirror.size() ||
          std::memcmp(m_mirror.data() + offset, m_uploadedEntries[i].list->data(), size) != 0 ? 1 : 0;
      }
      return mismatches;
    }

  private:
    struct Entry {
      List list;
      SlotRun run;
    };

    // Writes consecutive entries, small ones together.
    template<typename Write>
    size_t writeEntries(size_t begin, size_t end, Write&& write) {
      size_t written = 0;
      const auto writeBytes = [&](uint32_t first, size_t size, const void* bytes) {
        const size_t offset = size_t(first) * sizeof(T);
        write(offset, size, bytes);
        written += size;
        if (m_mirrorEnabled) {
          m_mirror.resize(std::max(m_mirror.size(), offset + size));
          std::memcpy(m_mirror.data() + offset, bytes, size);
        }
      };
      while (begin < end) {
        size_t groupEnd = begin + 1;
        size_t groupSize = size_t(m_entries[begin].run.count) * sizeof(T);
        while (groupEnd < end && groupSize + size_t(m_entries[groupEnd].run.count) * sizeof(T) <= kMaxWriteBytes) {
          groupSize += size_t(m_entries[groupEnd].run.count) * sizeof(T);
          ++groupEnd;
        }
        const uint32_t first = m_entries[begin].run.first;
        if (groupEnd == begin + 1) {
          writeBytes(first, groupSize, m_entries[begin].list->data());
        } else {
          m_scratch.resize(groupSize);
          for (size_t i = begin; i < groupEnd; ++i) {
            const SlotRun& run = m_entries[i].run;
            std::memcpy(m_scratch.data() + size_t(run.first - first) * sizeof(T), m_entries[i].list->data(), size_t(run.count) * sizeof(T));
          }
          writeBytes(first, groupSize, m_scratch.data());
        }
        begin = groupEnd;
      }
      return written;
    }

    std::vector<Entry> m_entries;
    std::vector<Entry> m_uploadedEntries;
    uint32_t m_size = 0;
    std::vector<unsigned char> m_scratch;
    bool m_mirrorEnabled = false;
    std::vector<unsigned char> m_mirror;
  };

  // Adds the exclusive prefix sum of a run whose slots hold valuePerSlot each, starting at sum. Entries stop at limit.
  // Returns the sum after the run, which does not stop there.
  inline uint64_t addPrefixSumRun(SlotValueTable& table, const SlotRun& run, uint32_t valuePerSlot, uint64_t sum, uint32_t limit) {
    uint32_t below = sum < limit ? run.count : 0;
    if (below != 0 && valuePerSlot != 0) {
      below = uint32_t(std::min<uint64_t>(below, (limit - sum + valuePerSlot - 1) / valuePerSlot));
    }
    table.add(run.first, below, uint32_t(std::min<uint64_t>(sum, limit)), valuePerSlot);
    table.add(run.first + below, run.count - below, limit);
    return sum + uint64_t(run.count) * valuePerSlot;
  }

  // The bounds of an instancer's placement origins, in the space its transforms lead to.
  struct PlacementBounds {
    float min[3] = { FLT_MAX, FLT_MAX, FLT_MAX };
    float max[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };

    void add(float x, float y, float z) {
      const float position[3] = { x, y, z };
      for (int axis = 0; axis < 3; ++axis) {
        min[axis] = std::min(min[axis], position[axis]);
        max[axis] = std::max(max[axis], position[axis]);
      }
    }
  };

  // A distance no placement origin is nearer to the camera than, also when the GPU computes it in single precision.
  // objectToWorld[c][r] is column c, row r. Returns 0 when the transform is not finite.
  template<typename Matrix>
  float minPlacementDistance(const float (&camera)[3], const Matrix& objectToWorld, const PlacementBounds& bounds) {
    double distanceSq = 0.0;
    double magnitude = 0.0;
    for (int r = 0; r < 3; ++r) {
      double center = double(objectToWorld[3][r]);
      double extent = 0.0;
      double largest = std::abs(center);
      for (int c = 0; c < 3; ++c) {
        const double column = double(objectToWorld[c][r]);
        center += column * 0.5 * (double(bounds.min[c]) + double(bounds.max[c]));
        extent += std::abs(column) * 0.5 * (double(bounds.max[c]) - double(bounds.min[c]));
        largest += std::abs(column) * std::max(std::abs(double(bounds.min[c])), std::abs(double(bounds.max[c])));
      }
      const double outside = std::max(0.0, std::abs(double(camera[r]) - center) - extent);
      distanceSq += outside * outside;
      magnitude += largest + std::abs(double(camera[r]));
    }
    // A few single precision roundings of the largest term.
    const double error = magnitude * 1e-6;
    return float(std::max(0.0, std::sqrt(distanceSq) - error));
  }

  // Whether an instancer whose nearest placement is at distance has nothing within radius. It leaves the frame a little
  // farther out than it comes back, so one near the boundary does not change the layout every frame.
  inline bool isOutOfRange(float distance, float radius, bool wasOutOfRange) {
    constexpr double kLeaveFactor = 1.10;
    constexpr double kReturnFactor = 1.05;
    // Double, because the largest radius times a factor does not fit into a float.
    return double(distance) > double(radius) * (wasOutOfRange ? kReturnFactor : kLeaveFactor);
  }

  // A point instancer that asks for surface slots.
  struct SlotRequest {
    uint32_t count = 0;
    float distance = 0.f;  // From the camera to its nearest placement.
    bool hadSlots = false; // In the last frame.
    uint32_t granted = 0;
  };

  // The slots left for point instancers next to the ordinary surfaces. What is kept for those changes in large steps, so a
  // few new ones do not change which instancers fit.
  inline uint32_t instancerSlotBudget(uint32_t limit, uint32_t ordinaryCount) {
    constexpr uint32_t kReserveStep = 16384;
    const uint64_t reserved = (uint64_t(ordinaryCount) + kReserveStep - 1) / kReserveStep * kReserveStep;
    return reserved >= limit ? 0 : uint32_t(limit - reserved);
  }

  // Grants slots to all requests, or, when they do not fit, to whole instancers from the nearest one on until the first that
  // does not fit. Only the nearest one is ever cut short, when it exceeds the budget on its own. An instancer that had slots
  // counts as a little nearer, so two at about the same distance do not take turns.
  inline void grantSlots(std::vector<SlotRequest>& requests, uint32_t budget) {
    uint64_t total = 0;
    for (SlotRequest& request : requests) {
      request.granted = request.count;
      total += request.count;
    }
    if (total <= budget) {
      return;
    }

    constexpr float kHadSlotsFactor = 0.9f;
    const auto sortKey = [&](uint32_t i) { return requests[i].distance * (requests[i].hadSlots ? kHadSlotsFactor : 1.f); };
    std::vector<uint32_t> order;
    for (uint32_t i = 0; i < requests.size(); ++i) {
      if (requests[i].count != 0) {
        order.push_back(i);
      }
    }
    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return sortKey(a) < sortKey(b); });

    uint32_t left = budget;
    bool full = false;
    for (size_t i = 0; i < order.size(); ++i) {
      SlotRequest& request = requests[order[i]];
      full = full || request.count > left;
      request.granted = !full ? request.count : i == 0 ? left : 0;
      left -= request.granted;
    }
  }

} // namespace dxvk::slot_ranges
