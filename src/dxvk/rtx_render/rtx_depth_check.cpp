#include "rtx_depth_check.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "dxvk_device.h"
#include "rtx_context.h"

namespace dxvk {

  namespace {
    constexpr uint32_t kCheckInterval = 10;
    constexpr uint32_t kLogInterval = 300;
    constexpr float kTolerance = 0.1f;
    // The buffer holds the game's depth samples first and the path tracer's after them, 4 bytes each.
    constexpr VkDeviceSize kTracedOffset = 1024;
    constexpr VkDeviceSize kBufferSize = 2048;
    constexpr uint32_t kSlots = 3;
    constexpr uint32_t kGridX = 16;
    constexpr uint32_t kGridY = 9;

    struct Slot {
      Rc<DxvkBuffer> buffer;
      bool pending = false;
      VkFormat depthFormat = VK_FORMAT_UNDEFINED;
      float zScale = 0.f;
      float zOffset = 0.f;
      float missViewZ = 0.f;
    };

    struct State {
      Slot slots[kSlots];
      uint32_t next = 0;
      uint32_t frame = 0;
      uint32_t checks = 0;
      DepthCheckCounts counts;
      std::vector<float> ratios;
    };

    State& state() {
      static State s;
      return s;
    }

    // Returns the depth of a texel copied out of a depth aspect.
    // Returns NaN for a format the check does not read.
    float decodeDepth(VkFormat format, const uint8_t* pTexel) {
      switch (format) {
      case VK_FORMAT_D16_UNORM:
      case VK_FORMAT_D16_UNORM_S8_UINT: {
        uint16_t value;
        std::memcpy(&value, pTexel, sizeof(value));
        return float(value) / 65535.f;
      }
      case VK_FORMAT_X8_D24_UNORM_PACK32:
      case VK_FORMAT_D24_UNORM_S8_UINT: {
        uint32_t value;
        std::memcpy(&value, pTexel, sizeof(value));
        return float(value & 0xFFFFFFu) / 16777215.f;
      }
      case VK_FORMAT_D32_SFLOAT:
      case VK_FORMAT_D32_SFLOAT_S8_UINT: {
        float value;
        std::memcpy(&value, pTexel, sizeof(value));
        return value;
      }
      default:
        return NAN;
      }
    }

    bool readableDepthFormat(VkFormat format) {
      const uint8_t zero[4] = {};
      return !std::isnan(decodeDepth(format, zero));
    }

    void copyTexel(DxvkContext* ctx, const Rc<DxvkBuffer>& buffer, VkDeviceSize offset, const Rc<DxvkImage>& image,
                   VkImageAspectFlags aspect, int32_t x, int32_t y) {
      VkImageSubresourceLayers subresource = {};
      subresource.aspectMask = aspect;
      subresource.layerCount = 1;
      ctx->copyImageToBuffer(buffer, offset, 0, 0, image, subresource, VkOffset3D { x, y, 0 }, VkExtent3D { 1, 1, 1 });
    }

    void log(State& s);

    void collect(State& s) {
      for (Slot& slot : s.slots) {
        if (!slot.pending || slot.buffer == nullptr || slot.buffer->isInUse(DxvkAccess::Read)) {
          continue;
        }
        slot.pending = false;
        const uint8_t* pData = static_cast<const uint8_t*>(slot.buffer->mapPtr(0));
        for (uint32_t i = 0; i < kGridX * kGridY; ++i) {
          float traced;
          std::memcpy(&traced, pData + kTracedOffset + VkDeviceSize(i) * 4, sizeof(traced));
          const float ratio = addDepthCheckSample(s.counts, decodeDepth(slot.depthFormat, pData + VkDeviceSize(i) * 4), traced,
                                                  slot.missViewZ, slot.zScale, slot.zOffset, kTolerance);
          if (ratio > 0.f && s.ratios.size() < 1u << 16) {
            s.ratios.push_back(ratio);
          }
        }
        ++s.checks;
      }
      if (s.frame >= kLogInterval) {
        log(s);
      }
    }

    void log(State& s) {
      float median = 0.f;
      if (!s.ratios.empty()) {
        std::nth_element(s.ratios.begin(), s.ratios.begin() + s.ratios.size() / 2, s.ratios.end());
        median = s.ratios[s.ratios.size() / 2];
      }
      const DepthCheckCounts& c = s.counts;
      const float disagreeShare = c.samples != 0 ? 100.f * float(c.gameOnly + c.pathTracedOnly + c.disagree) / float(c.samples) : 0.f;
      Logger::info(str::format("[DepthCheck] last ", s.frame, " frames, ", s.checks, " checks of ", kGridX * kGridY, " pixels: ",
                               disagreeShare, "% disagree | empty in both ", c.bothEmpty, ", only the game has a surface ", c.gameOnly,
                               ", only the path tracer has one ", c.pathTracedOnly, ", both ", c.bothHit, " of which more than ",
                               int(kTolerance * 100.f), "% apart ", c.disagree, " | median path-traced / game depth ", median));
      s.frame = 0;
      s.checks = 0;
      s.counts = DepthCheckCounts();
      s.ratios.clear();
    }
  }

  void DepthCheck::queue(DxvkContext* ctx, const Resources::RaytracingOutput& rtOutput, const Rc<DxvkImage>& gameDepth,
                         const Matrix4& viewToProjection, float missViewZ) {
    if (!enable()) {
      return;
    }
    State& s = state();
    collect(s);
    if (++s.frame % kCheckInterval != 0) {
      return;
    }
    Slot& slot = s.slots[s.next];
    const Rc<DxvkImage>& traced = rtOutput.m_primaryLinearViewZ.image;
    // A projection that writes view z to clip w is needed to turn the game's depth into a distance.
    if (slot.pending || gameDepth == nullptr || traced == nullptr ||
        (gameDepth->info().usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) == 0 || gameDepth->info().sampleCount != VK_SAMPLE_COUNT_1_BIT || std::abs(std::abs(viewToProjection[2][3]) - 1.f) > 1e-3f ||
        !readableDepthFormat(gameDepth->info().format)) {
      return;
    }
    if (slot.buffer == nullptr) {
      DxvkBufferCreateInfo info;
      info.size = kBufferSize;
      info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      info.stages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
      info.access = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
      slot.buffer = ctx->getDevice()->createBuffer(info,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        DxvkMemoryStats::Category::RTXBuffer, "Depth check readback");
    }
    const VkExtent3D gameExtent = gameDepth->info().extent;
    const VkExtent3D tracedExtent = traced->info().extent;
    // Each sample sits at the centre of its grid cell, at the same place on screen in both images.
    for (uint32_t gy = 0; gy < kGridY; ++gy) {
      for (uint32_t gx = 0; gx < kGridX; ++gx) {
        const float u = (float(gx) + 0.5f) / float(kGridX);
        const float v = (float(gy) + 0.5f) / float(kGridY);
        const VkDeviceSize offset = VkDeviceSize(gy * kGridX + gx) * 4;
        copyTexel(ctx, slot.buffer, offset, gameDepth, VK_IMAGE_ASPECT_DEPTH_BIT,
                  int32_t(u * float(gameExtent.width)), int32_t(v * float(gameExtent.height)));
        copyTexel(ctx, slot.buffer, kTracedOffset + offset, traced, VK_IMAGE_ASPECT_COLOR_BIT,
                  int32_t(u * float(tracedExtent.width)), int32_t(v * float(tracedExtent.height)));
      }
    }
    slot.depthFormat = gameDepth->info().format;
    slot.zScale = viewToProjection[2][2] / viewToProjection[2][3];
    slot.zOffset = viewToProjection[3][2] / viewToProjection[2][3];
    slot.missViewZ = missViewZ;
    slot.pending = true;
    s.next = (s.next + 1) % kSlots;
  }

}
