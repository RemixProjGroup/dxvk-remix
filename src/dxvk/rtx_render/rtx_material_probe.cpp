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
#include "rtx_material_probe.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "rtx_context.h"
#include "rtx_frontend_interface.h"
#include "rtx_shader_manager.h"
#include "rtx/pass/material_probe/material_probe_binding_indices.h"
#include "../dxvk_buffer.h"
#include "../dxvk_device.h"
#include "../dxvk_scoped_annotation.h"
#include "../../util/log/log.h"
#include "../../util/util_bit.h"
#include "../../util/util_string.h"

#include <rtx_shaders/material_probe_reduce.h>

namespace dxvk {

  namespace {
    using namespace material_probe;

    // Compiled on first use, so the probe costs no pipeline compile while it is off.
    class MaterialProbeReduceShader : public ManagedShader {
      SHADER_SOURCE(MaterialProbeReduceShader, VK_SHADER_STAGE_COMPUTE_BIT, material_probe_reduce)

      PUSH_CONSTANTS(MaterialProbeReduceArgs)

      BEGIN_PARAMETER()
        TEXTURE2D(MATERIAL_PROBE_BINDING_ATLAS)
        RW_STRUCTURED_BUFFER(MATERIAL_PROBE_BINDING_TILES)
      END_PARAMETER()
    };

    // Readbacks in flight: the schedule's jobs per frame for the two or three frames until their results are read.
    constexpr uint32_t kReadbacks = 16;
    constexpr VkDeviceSize kReadbackSize = kTiles * kTileWords * sizeof(uint32_t);
    // Unanswered ends logged per key and reason.
    constexpr uint32_t kEndsLogged = 2;
    // A zoomed tile shows at least this share of the viewport per side.
    constexpr float kMinZoomBox = 1.f / 16.f;
    constexpr uint32_t kCensusFrames = 300;
    // A tile is this fraction of the draw's viewport per side.
    constexpr uint32_t kTileFraction = 8;

    constexpr Scheduler::Settings kSchedule;

    // The tile's box of covered texels, in 0..1 of the draw's viewport, padded by a quarter of its size.
    std::array<float, 4> zoomBox(const MaterialProbe::Job& job, const Tile& tile, uint32_t tileWidth, uint32_t tileHeight) {
      const float jw = job.box[2] - job.box[0];
      const float jh = job.box[3] - job.box[1];
      float x0 = job.box[0] + float(tile.box[0]) / float(tileWidth) * jw;
      float y0 = job.box[1] + float(tile.box[1]) / float(tileHeight) * jh;
      float x1 = job.box[0] + float(tile.box[2] + 1) / float(tileWidth) * jw;
      float y1 = job.box[1] + float(tile.box[3] + 1) / float(tileHeight) * jh;
      const float padX = std::max(0.125f * (x1 - x0), 0.5f * kMinZoomBox - 0.5f * (x1 - x0));
      const float padY = std::max(0.125f * (y1 - y0), 0.5f * kMinZoomBox - 0.5f * (y1 - y0));
      x0 = std::max(0.f, x0 - padX);
      y0 = std::max(0.f, y0 - padY);
      x1 = std::min(1.f, x1 + padX);
      y1 = std::min(1.f, y1 + padY);
      return { x0, y0, x1, y1 };
    }

    std::string formatRgb(const std::array<float, 4>& v) {
      return str::format(v[0], ",", v[1], ",", v[2]);
    }

    // Census slots: 0 analysis, 1 to 6 by rung, 7 no candidates, 8 and 9 the unknown answers whose colour texture also
    // cuts or whose coverage change no candidate explains, 10 dropped before any answer, 11 not measured yet.
    uint32_t censusIndex(const MaterialProbe::Recipe& recipe) {
      if (recipe.status == Status::ColourCut) {
        return 8;
      }
      if (recipe.status == Status::Unexplained) {
        return 9;
      }
      return uint32_t(recipe.rung);
    }
  }

  MaterialProbe::MaterialProbe(DxvkDevice* device)
    : CommonDeviceObject(device) {
  }

  std::shared_ptr<const MaterialProbe::Recipe> MaterialProbe::recipe(uint64_t key, uint64_t textureSet) const {
    std::lock_guard lock(m_mutex);
    const auto found = m_keys.find(key);
    if (found == m_keys.end() || found->second.recipe == nullptr) {
      return nullptr;
    }
    const auto set = found->second.sets.find(textureSet);
    return set != found->second.sets.end() ? set->second.recipe : found->second.unmeasured;
  }

  bool MaterialProbe::settled(const DrawDesc& draw) const {
    if (draw.candidates > kMaxCandidates) {
      return true;
    }
    std::lock_guard lock(m_mutex);
    return m_scheduler.settled(draw.key, draw.textureSet, draw.frame);
  }

  uint32_t MaterialProbe::shaderAnswer(uint64_t pixelShader) const {
    std::lock_guard lock(m_mutex);
    const auto found = m_shaderAnswers.find(pixelShader);
    return found != m_shaderAnswers.end() ? found->second : UINT32_MAX;
  }

  void MaterialProbe::updateSetRecipes(KeyState& state) {
    if (state.recipe == nullptr) {
      return;
    }
    auto unmeasured = std::make_shared<Recipe>(*state.recipe);
    unmeasured->provisional = true;
    unmeasured->source = Recipe::Source::Unmeasured;
    state.unmeasured = unmeasured;
    for (auto& [id, set] : state.sets) {
      const Answer& own = set.answer.answer();
      // A set whose own valid answer differs keeps it; an ambiguous or failed measurement takes the key's.
      const bool differs = own.rung != Rung::Unknown && !own.ambiguous &&
        (own.rung != state.recipe->rung || own.albedoSlot != state.recipe->albedoSlot ||
         (own.rung == Rung::Composite && own.memberSlots != state.recipe->memberSlots));
      if (!differs) {
        set.recipe = state.recipe;
        continue;
      }
      auto recipe = std::make_shared<Recipe>(*state.recipe);
      recipe->rung = own.rung;
      recipe->albedoSlot = own.albedoSlot;
      recipe->memberSlots = own.memberSlots;
      recipe->source = Recipe::Source::Set;
      set.recipe = recipe;
    }
  }

  float MaterialProbe::opacity(uint64_t key) const {
    std::lock_guard lock(m_mutex);
    return m_opacity.value(key);
  }

  std::shared_ptr<const MaterialProbe::Job> MaterialProbe::scheduleOpacity(const DrawDesc& draw) {
    const material_probe::OpacitySchedule::Start start = m_opacity.request(draw.key, draw.surface, draw.frame);
    if (!start.start) {
      return nullptr;
    }
    auto job = std::make_shared<Job>();
    job->stage = 1;
    job->passes = stage1Passes(0);
    job->key = draw.key;
    job->surface = draw.surface;
    job->variant = draw.variant;
    job->textureSet = draw.textureSet;
    job->vertexShader = draw.vertexShader;
    job->pixelShader = draw.pixelShader;
    job->blend = draw.blend;
    job->sourceAlpha = draw.sourceAlpha;
    job->opacityOnly = true;
    job->zoomed = start.zoomed;
    job->box = start.box;
    ++m_jobsStarted;
    return job;
  }

  bool MaterialProbe::emission(uint64_t key, uint64_t surface, std::array<float, 3>& amount) const {
    std::lock_guard lock(m_mutex);
    const auto found = m_emission.find(surface);
    if (found == m_emission.end() || !found->second.measured || (emissionPattern() && m_litEmissionMaps.count(key) != 0)) {
      return false;
    }
    amount = found->second.amount;
    return true;
  }

  std::shared_ptr<const MaterialProbe::Job> MaterialProbe::scheduleEmission(const DrawDesc& draw) {
    if (draw.emissionCandidate < 0 || uint32_t(draw.emissionCandidate) >= draw.candidates ||
        (emissionPattern() && m_litEmissionMaps.count(draw.key) != 0)) {
      return nullptr;
    }
    EmissionState& state = m_emission[draw.surface];
    if (state.pending || m_emissionJobFrame == draw.frame) {
      return nullptr;
    }
    std::array<float, 4> box { 0.f, 0.f, 1.f, 1.f };
    const EmissionRetries::Turn turn = measureSmallEmission() ? m_emissionRetries.turn(draw.surface, draw.frame, box)
                                                              : EmissionRetries::Turn::Normal;
    if (turn == EmissionRetries::Turn::Wait) {
      return nullptr;
    }
    if (turn != EmissionRetries::Turn::Zoomed && !emissionDue(state.measured, state.pending, state.frame, m_emissionJobFrame,
                                                                        draw.frame, state.inputs != draw.emissionInputs)) {
      return nullptr;
    }
    state.pending = true;
    state.inputs = draw.emissionInputs;
    m_emissionJobFrame = draw.frame;
    auto job = std::make_shared<Job>();
    job->stage = 1;
    // The reading is the emission amount the colour texture is multiplied by (emissionPasses).
    job->whiteEmissionMap = emissionPattern();
    job->passes = emissionPasses(draw.candidates, uint32_t(draw.emissionCandidate), job->whiteEmissionMap);
    job->key = draw.key;
    job->surface = draw.surface;
    job->variant = draw.variant;
    job->textureSet = draw.textureSet;
    job->vertexShader = draw.vertexShader;
    job->pixelShader = draw.pixelShader;
    job->candidates = draw.candidates;
    job->slots = draw.slots;
    job->blend = draw.blend;
    job->sourceAlpha = draw.sourceAlpha;
    job->zeroedConstants = draw.addedConstants;
    job->emissionOnly = true;
    job->emissionCandidate = uint32_t(draw.emissionCandidate);
    job->zoomed = turn == EmissionRetries::Turn::Zoomed;
    job->box = box;
    ++m_jobsStarted;
    return job;
  }

  const Rc<DxvkBuffer>& MaterialProbe::whiteVertexColor(RtxContext& ctx) {
    if (m_whiteVertexColor == nullptr) {
      DxvkBufferCreateInfo info;
      info.size = CACHE_LINE_SIZE;
      info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
      info.stages = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
      info.access = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
      m_whiteVertexColor = ctx.getDevice()->createBuffer(info, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                                         DxvkMemoryStats::Category::RTXBuffer, "material probe white vertex color");
      std::memset(m_whiteVertexColor->mapPtr(0), 0xFF, info.size);
    }
    return m_whiteVertexColor;
  }

  std::shared_ptr<const MaterialProbe::Job> MaterialProbe::schedule(const DrawDesc& draw) {
    if (measureEmission() && draw.emissionCandidate >= 0 && draw.candidates <= kMaxCandidates) {
      m_frame.store(draw.frame, std::memory_order_relaxed);
      std::lock_guard lock(m_mutex);
      if (std::shared_ptr<const Job> job = scheduleEmission(draw)) {
        return job;
      }
    }
    // A colour measurement reads the opacity as well, so only a draw without one is measured for its opacity alone.
    const bool colourWanted = draw.candidates != 0 && !draw.colourKnown;
    if (!colourWanted && draw.opacityWanted && draw.blend == BlendClass::Alpha && draw.sourceAlpha) {
      m_frame.store(draw.frame, std::memory_order_relaxed);
      std::lock_guard lock(m_mutex);
      return scheduleOpacity(draw);
    }
    if (!colourWanted || draw.candidates > kMaxCandidates) {
      return nullptr;
    }
    m_frame.store(draw.frame, std::memory_order_relaxed);
    std::lock_guard lock(m_mutex);
    Scheduler::Request request;
    request.key = draw.key;
    request.surface = draw.surface;
    request.variant = draw.variant;
    request.set = draw.textureSet;
    request.weight = uint64_t(draw.primitiveCount) * std::max(draw.instanceCount, 1u);
    request.frame = draw.frame;
    request.view = draw.view;
    request.quickRetry = draw.quickRetry;
    request.candidates = draw.candidates;
    request.slots = draw.slots;
    const Scheduler::Grant grant = m_scheduler.request(request, kSchedule);
    KeyState& state = m_keys[draw.key];
    state.vertexShader = draw.vertexShader;
    state.pixelShader = draw.pixelShader;
    state.primitiveCount = draw.primitiveCount;
    state.instanceCount = draw.instanceCount;
    state.indexed = draw.indexed;
    if (grant.stage == 0) {
      return nullptr;
    }
    auto job = std::make_shared<Job>();
    job->stage = grant.stage;
    job->passes = grant.stage == 1 ? stage1Passes(draw.candidates) : stage2Passes(state.stage1);
    job->key = draw.key;
    job->surface = draw.surface;
    job->variant = draw.variant;
    job->textureSet = draw.textureSet;
    job->vertexShader = draw.vertexShader;
    job->pixelShader = draw.pixelShader;
    job->candidates = draw.candidates;
    job->slots = draw.slots;
    job->flaggedMask = draw.flaggedMask;
    job->highlightMask = draw.highlightMask;
    job->keptTextures = draw.keptTextures;
    job->blend = draw.blend;
    job->sourceAlpha = draw.sourceAlpha;
    // A zoom box is kept until the key's measurement ends, so stage 2 continues zoomed on the same surface.
    job->zoomed = m_zoom.use(draw.key, draw.surface, draw.frame, job->box);
    ++m_jobsStarted;
    m_reprobes += grant.reprobe ? 1 : 0;
    return job;
  }

  void MaterialProbe::noteUse(const Use& use) {
    if (!logCensus()) {
      return;
    }
    uint32_t index = use.noCandidates ? 7 : use.staticAnalysis ? 0
      : use.recipe != nullptr ? censusIndex(*use.recipe) : 11;
    if (use.droppedWithoutRecipe) {
      m_census.draws[10]++;
    }
    m_census.draws[index]++;
    m_census.pixels[index] += use.recipe != nullptr ? use.recipe->pixels : 0.f;
    if (use.recipe != nullptr && !use.staticAnalysis) {
      m_census.provisional += use.recipe->provisional ? 1 : 0;
      m_census.ownSet += use.recipe->source == Recipe::Source::Set ? 1 : 0;
      m_census.unmeasuredSet += use.recipe->source == Recipe::Source::Unmeasured ? 1 : 0;
      m_census.contributionPicks += use.recipe->rule == PickRule::Contribution ? 1 : 0;
      m_census.unprovenCoordinates += use.unprovenCoordinate ? 1 : 0;
    }
    if (use.disagreement) {
      m_census.disagreements[{ use.vertexShader, use.pixelShader }]++;
    }
  }

  void MaterialProbe::endFrontendFrame(uint32_t frame) {
    m_frame.store(frame, std::memory_order_relaxed);
    {
      std::lock_guard lock(m_mutex);
      m_scheduler.endFrame(frame, kSchedule);
    }
    if (logCensus()) {
      logUnanswered(frame);
    }
    if (logCensus() && ++m_census.frames >= kCensusFrames) {
      logCensusLine();
      m_census = Census();
    }
  }

  void MaterialProbe::drop(const std::shared_ptr<const Job>& job) {
    if (job != nullptr) {
      std::lock_guard lock(m_mutex);
      if (job->opacityOnly) {
        m_opacity.release(job->key);
        return;
      }
      if (job->emissionOnly) {
        m_emission[job->surface].pending = false;
        return;
      }
      m_scheduler.dropped(job->key, job->stage);
    }
  }

  bool MaterialProbe::begin(RtxContext& ctx, const std::shared_ptr<const Job>& job) {
    m_current = -1;
    if (job == nullptr || job->passes.empty() || job->passes.size() > kTiles) {
      return false;
    }
    if (m_readbacks.empty()) {
      m_readbacks.resize(kReadbacks);
    }
    for (uint32_t i = 0; i < kReadbacks; ++i) {
      if (!m_readbacks[i].pending) {
        m_current = int32_t(i);
        break;
      }
    }
    if (m_current < 0) {
      // Every slot is in flight: the job is dropped, and its key goes back to waiting.
      std::lock_guard lock(m_mutex);
      if (job->opacityOnly) {
        m_opacity.release(job->key);
      } else if (job->emissionOnly) {
        m_emission[job->surface].pending = false;
      } else {
        m_scheduler.dropped(job->key, job->stage);
      }
      return false;
    }
    Readback& readback = m_readbacks[m_current];
    if (readback.buffer == nullptr) {
      DxvkBufferCreateInfo info;
      info.size = kReadbackSize;
      info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
      info.stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_HOST_BIT;
      info.access = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
      readback.buffer = ctx.getDevice()->createBuffer(info,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        DxvkMemoryStats::Category::RTXBuffer, "Material probe readback");
    }
    readback.job = job;
    return true;
  }

  void MaterialProbe::drawPasses(RtxContext& ctx, const VkViewport& gameViewport,
                                 const std::function<void(const frontend::RasterPass&)>& draw) {
    ScopedGpuProfileZone(&ctx, "Material Probe Passes");
    Readback& readback = m_readbacks[m_current];
    const Job& job = *readback.job;

    // Each tile is an eighth of the draw's viewport per side, and shows the whole viewport or the job's zoom box.
    const float gameWidth = std::abs(gameViewport.width);
    const float gameHeight = std::abs(gameViewport.height);
    const uint32_t tileWidth = std::max(8u, uint32_t(gameWidth) / kTileFraction);
    const uint32_t tileHeight = std::max(8u, uint32_t(gameHeight) / kTileFraction);
    readback.tileWidth = tileWidth;
    readback.tileHeight = tileHeight;
    const VkExtent3D extent { tileWidth * kTileColumns, tileHeight * kTileRows, 1 };
    if (m_atlas.image == nullptr || m_atlas.image->info().extent.width != extent.width ||
        m_atlas.image->info().extent.height != extent.height) {
      Rc<DxvkContext> context(&ctx);
      m_atlas = Resources::createImageResource(context, "material probe atlas", extent, VK_FORMAT_R16G16B16A16_SFLOAT, 1,
                                               VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    }
    VkImageSubresourceRange range = {};
    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.levelCount = 1;
    range.layerCount = 1;
    VkClearColorValue sentinel;
    for (float& channel : sentinel.float32) {
      channel = kSentinel;
    }
    ctx.clearColorImage(m_atlas.image, sentinel, range);

    DxvkRenderTargets targets;
    targets.color[0].view = m_atlas.view;
    targets.color[0].layout = VK_IMAGE_LAYOUT_GENERAL;
    ctx.bindRenderTargets(targets);

    ctx.setRawOutputState();

    // The game's viewport rectangle, which keeps its own orientation (the sign of its height) in every tile.
    const float gameX = gameViewport.x;
    const float gameY = std::min(gameViewport.y, gameViewport.y + gameViewport.height);
    const float boxWidth = std::max(job.box[2] - job.box[0], kMinZoomBox);
    const float boxHeight = std::max(job.box[3] - job.box[1], kMinZoomBox);
    const float scaleX = float(tileWidth) / (boxWidth * gameWidth);
    const float scaleY = float(tileHeight) / (boxHeight * gameHeight);

    frontend::RasterPass pass;
    pass.kind = frontend::RasterPassKind::MaterialProbe;
    for (uint32_t p = 0; p < job.passes.size(); ++p) {
      const float tileX = float((p % kTileColumns) * tileWidth);
      const float tileY = float((p / kTileColumns) * tileHeight);
      VkViewport viewport = gameViewport;
      viewport.x = tileX + (gameViewport.x - gameX - job.box[0] * gameWidth) * scaleX;
      viewport.y = tileY + (gameViewport.y - gameY - job.box[1] * gameHeight) * scaleY;
      viewport.width = gameViewport.width * scaleX;
      viewport.height = gameViewport.height * scaleY;
      const VkRect2D scissor { { int32_t(tileX), int32_t(tileY) }, { tileWidth, tileHeight } };
      ctx.setViewports(1, &viewport, &scissor);
      pass.index = p;
      pass.probeOps = job.passes[p].ops;
      pass.probeKeptBlack = job.passes[p].keptBlack;
      pass.probeAddedWhite = job.passes[p].addedWhite;
      draw(pass);
    }
  }

  void MaterialProbe::reduce(RtxContext& ctx) {
    ScopedGpuProfileZone(&ctx, "Material Probe Reduce");
    Readback& readback = m_readbacks[m_current];
    ctx.bindShader(VK_SHADER_STAGE_COMPUTE_BIT, MaterialProbeReduceShader::getShader());
    ctx.bindResourceView(MATERIAL_PROBE_BINDING_ATLAS, m_atlas.view, nullptr);
    ctx.bindResourceBuffer(MATERIAL_PROBE_BINDING_TILES, DxvkBufferSlice(readback.buffer));
    MaterialProbeReduceArgs args {};
    args.tileSize = uint2(readback.tileWidth, readback.tileHeight);
    args.tileColumns = kTileColumns;
    args.sentinel = kSentinel;
    ctx.setPushConstantBank(DxvkPushConstantBank::RTX);
    ctx.pushConstants(0, sizeof(args), &args);
    ctx.dispatch(uint32_t(readback.job->passes.size()), 1, 1);
    readback.pending = true;
    m_current = -1;
  }

  void MaterialProbe::collect() {
    for (Readback& readback : m_readbacks) {
      if (!readback.pending || readback.buffer->isInUse(DxvkAccess::Read)) {
        continue;
      }
      readback.pending = false;
      const std::shared_ptr<const Job> job = std::move(readback.job);
      const uint32_t* words = static_cast<const uint32_t*>(readback.buffer->mapPtr(0));
      std::vector<Tile> tiles(job->passes.size());
      for (size_t i = 0; i < tiles.size(); ++i) {
        tiles[i] = Tile::read(words + i * kTileWords);
      }
      const uint32_t frame = m_frame.load(std::memory_order_relaxed);

      std::unique_lock lock(m_mutex);
      ++m_jobsFinished;
      if (job->emissionOnly) {
        EmissionState& emission = m_emission[job->surface];
        emission.pending = false;
        const Tile& real = tiles[0];
        // Too few texels keep the last amount; the surface is measured again on a later frame.
        const EmissionReading reading = tiles.size() >= 3 ? readEmission(tiles.data(), !job->zeroedConstants.empty()) : EmissionReading();
        const bool lit = job->whiteEmissionMap && reading.valid && emissionColour(reading.amount).level > 0.f && !emissionIsEven(tiles[0], tiles[1]);
        if (lit) {
          m_litEmissionMaps.insert(job->key);
        }
        if (reading.valid) {
          emission.amount = lit ? std::array<float, 3> {} : reading.amount;
          emission.fogFactor = reading.fogFactor;
          emission.measured = true;
          emission.frame = frame;
          m_emissionRetries.measured(job->surface);
        }
        const bool retry = !reading.valid && measureSmallEmission() &&
          m_emissionRetries.lowCoverage(job->surface, real.count > 0, job->zoomed,
                                        zoomBox(*job, real, readback.tileWidth, readback.tileHeight), frame);
        const EmissionState logged = emission;
        lock.unlock();
        if (logCensus()) {
          Logger::info(str::format("[ShaderMaterialProbe] surface 0x", std::hex, job->surface, " key 0x", job->key, " vs 0x",
                                   job->vertexShader, " ps 0x", job->pixelShader, std::dec, " emission",
                                   job->zoomed ? " zoomed in" : "", ": covered ", real.count,
                                   ", amount (", logged.amount[0], ", ", logged.amount[1], ", ", logged.amount[2], "), fog factor ",
                                   logged.fogFactor, logged.measured ? "" : ", not measured yet",
                                   lit ? ", its effect changes over the surface, so it is lighting and never emits" : "",
                                   retry ? ", too few texels, measured again zoomed in" : ""));
        }
        continue;
      }
      // An alpha-blended draw that reads source alpha keeps that alpha as its opacity, from its plain pass, which
      // draws without blending. A premultiplied draw's alpha is its opacity too.
      const Tile& plain = tiles[0];
      const bool opacityReading = job->blend == BlendClass::Alpha && job->sourceAlpha && plain.count >= kMinCoverage;
      if (opacityReading) {
        m_opacity.measured(job->key, std::clamp(plain.mean()[3], 0.f, 1.f), frame);
      }
      if (job->opacityOnly) {
        // A reading that covered too few texels is taken again zoomed in on its box, as a low-coverage stage 1 is.
        // A key stays thin while its surfaces cover too few texels even zoomed in, and only its first thin reading is
        // logged.
        bool retry = false;
        bool firstThin = false;
        if (opacityReading) {
          m_opacity.release(job->key);
        } else {
          retry = m_opacity.lowCoverage(job->key, job->surface, plain.count > 0, job->zoomed,
                                        zoomBox(*job, plain, readback.tileWidth, readback.tileHeight), frame, firstThin);
        }
        const bool logZoomed = opacityReading && job->zoomed && m_zoomedOpacityLogged.insert(job->key).second;
        lock.unlock();
        if (logZoomed) {
          Logger::kept(str::format("[ShaderMaterialProbe] key 0x", std::hex, job->key, " vs 0x", job->vertexShader, " ps 0x",
                                   job->pixelShader, std::dec, " opacity zoomed in: covered ", plain.count,
                                   ", output alpha ", plain.mean()[3]));
        } else if (logCensus() && (opacityReading || retry || firstThin)) {
          Logger::info(str::format("[ShaderMaterialProbe] key 0x", std::hex, job->key, " vs 0x", job->vertexShader, " ps 0x",
                                   job->pixelShader, std::dec, " opacity", job->zoomed ? " zoomed in" : "", ": covered ", plain.count,
                                   opacityReading ? str::format(", output alpha ", plain.mean()[3])
                                   : retry ? std::string(", too few texels, measured again zoomed in")
                                   : std::string(", too few texels")));
        }
        continue;
      }
      KeyState& state = m_keys[job->key];
      if (job->stage == 1) {
        Stage1Reading stage1 = readStage1(tiles.data(), job->candidates, job->blend, job->sourceAlpha, job->flaggedMask);
        if (stage1.status == Status::Valid) {
          demoteHighlights(stage1, job->highlightMask);
        }
        switch (stage1.status) {
        case Status::LowCoverage:
          lowCoverage(*job, tiles, readback.tileWidth, readback.tileHeight, lock);
          break;
        case Status::TooDark:
          fail(*job, Failure::TooDark, tiles, lock);
          break;
        case Status::NoSignal:
          // Another surface of the key may show its textures. Nothing is stored from this one.
          fail(*job, Failure::NoSignal, tiles, lock);
          break;
        case Status::Valid:
          if (!stage1.colour.empty()) {
            state.stage1 = stage1;
            m_scheduler.stage1Done(job->key, frame, job->surface, job->variant, job->candidates, job->slots);
            lock.unlock();
            if (logCensus()) {
              logMeasurement(*job, nullptr, &stage1, nullptr, tiles, "colour textures found, stage 2 next");
            }
            break;
          }
          [[fallthrough]];
        default: {
          const Decision decision = decideWithoutColour(stage1, job->blend, job->texturesCanShow);
          if (decision.status == Status::NoSignal) {
            fail(*job, Failure::NoSignal, tiles, lock);
            break;
          }
          lock.unlock();
          finish(*job, stage1, decision, tiles);
          break;
        }
        }
        continue;
      }
      const Stage1Reading stage1 = state.stage1;
      const Decision decision = readStage2(stage1, tiles.data(), job->keptTextures, job->blend);
      switch (decision.status) {
      case Status::LowCoverage:
        lowCoverage(*job, tiles, readback.tileWidth, readback.tileHeight, lock);
        break;
      case Status::TooDark:
        fail(*job, Failure::TooDark, tiles, lock);
        break;
      default:
        lock.unlock();
        finish(*job, stage1, decision, tiles);
        break;
      }
    }
  }

  void MaterialProbe::lowCoverage(const Job& job, const std::vector<Tile>& tiles, uint32_t tileWidth, uint32_t tileHeight,
                                  std::unique_lock<dxvk::mutex>& lock) {
    const Tile& plain = tiles[0];
    // Nothing covered: the surface is off screen or hidden. Zoomed and still too few: too small to measure here.
    if (plain.count == 0 || job.zoomed) {
      fail(job, plain.count == 0 ? Failure::Empty : Failure::ZoomedLow, tiles, lock);
      return;
    }
    const uint32_t frame = m_frame.load(std::memory_order_relaxed);
    m_zoom.store(job.key, job.surface, zoomBox(job, plain, tileWidth, tileHeight), frame);
    // A stage 2 starts over at stage 1 with the zoom, so that both stages of the decision measure the same footprint.
    m_scheduler.zoom(job.key, frame, job.surface);
    ++m_ends[0];
    logEnd(job, 0, job.stage == 1 ? "low coverage, measured again zoomed in" : "low coverage, stage 1 again zoomed in", tiles, lock);
  }

  void MaterialProbe::fail(const Job& job, Failure failure, const std::vector<Tile>& tiles, std::unique_lock<dxvk::mutex>& lock) {
    const uint32_t frame = m_frame.load(std::memory_order_relaxed);
    m_zoom.erase(job.key);
    m_scheduler.failed(job.key, frame, job.surface, job.textureSet, failure);
    const uint32_t reason = 1 + uint32_t(failure);
    ++m_ends[reason];
    static const char* const texts[] = {
      "covered nothing, another surface next",
      "still low coverage zoomed in, another surface next",
      "nothing shows on this surface, another surface next",
      "too dark, another surface next",
    };
    logEnd(job, reason, texts[uint32_t(failure)], tiles, lock);
  }

  void MaterialProbe::logEnd(const Job& job, uint32_t reason, const char* text, const std::vector<Tile>& tiles,
                             std::unique_lock<dxvk::mutex>& lock) {
    if (!logCensus() || m_endsLogged[job.key][reason]++ >= kEndsLogged) {
      lock.unlock();
      return;
    }
    lock.unlock();
    const Stage1Reading reading = job.stage == 1
      ? readStage1(tiles.data(), job.candidates, job.blend, job.sourceAlpha, job.flaggedMask) : Stage1Reading();
    logMeasurement(job, nullptr, job.stage == 1 ? &reading : nullptr, nullptr, tiles, text);
  }

  void MaterialProbe::logUnanswered(uint32_t frame) {
    std::vector<Scheduler::Report> reports;
    std::vector<KeyState> states;
    {
      std::lock_guard lock(m_mutex);
      reports = m_scheduler.takeUnanswered(frame);
      for (const Scheduler::Report& r : reports) {
        const auto found = m_keys.find(r.key);
        states.push_back(found != m_keys.end() ? found->second : KeyState());
      }
    }
    for (size_t i = 0; i < reports.size(); ++i) {
      const Scheduler::Report& r = reports[i];
      const KeyState& state = states[i];
      const Scheduler::Stats& st = r.stats;
      const uint32_t failures = st.failures[0] + st.failures[1] + st.failures[2] + st.failures[3];
      // The main reason: what most often stopped it.
      const std::pair<uint32_t, const char*> reasons[] = {
        { st.failures[size_t(Failure::Empty)], r.hidden ? "hidden: its surfaces covered nothing every time"
                                                        : "its measured surfaces covered nothing (off screen or hidden)" },
        { st.failures[size_t(Failure::ZoomedLow)], "its measured surfaces are too small even zoomed in" },
        { st.failures[size_t(Failure::NoSignal)], "nothing of its textures shows on the measured surfaces, as in fog or with a blend of no weight" },
        { st.failures[size_t(Failure::TooDark)], "its measured surfaces are too dark" },
        { st.timeouts + st.dropped, "its stages never came back (timed out or dropped)" },
        { st.grants == 0 ? st.notChosen : 0u, "other keys took every turn" },
        { st.grants == 0 ? st.waitWindow : 0u, "the per-key limit" },
        { st.grants == 0 ? st.waitAvoided : 0u, "it was drawn only on surfaces it avoids" },
      };
      const char* reason = st.draws == 0 ? "never drawn with candidates" : "no stage ever started";
      uint32_t most = 0;
      for (const auto& [count, text] : reasons) {
        if (count > most) {
          most = count;
          reason = text;
        }
      }
      Logger::info(str::format("[ShaderMaterialProbe] key 0x", std::hex, r.key, " vs 0x", state.vertexShader, " ps 0x",
                               state.pixelShader, std::dec, " no answer after ", r.frames, " frames: ", reason,
                               " | last draw ", state.indexed ? "indexed, " : "not indexed, ", state.primitiveCount, " primitives, ",
                               state.instanceCount, " instances | drawn ", st.draws, " stages started ", st.grants, " answers ", st.answers,
                               " | ends: zoomed retries ", st.zooms, ", covered nothing ", st.failures[size_t(Failure::Empty)],
                               ", still low zoomed ", st.failures[size_t(Failure::ZoomedLow)],
                               ", no signal ", st.failures[size_t(Failure::NoSignal)],
                               ", too dark ", st.failures[size_t(Failure::TooDark)], ", timed out ", st.timeouts,
                               ", dropped ", st.dropped, " | failures in a row ", r.failStreak, " of ", failures,
                               " | draws that could not start: waiting after a failure ", st.waitRetry, ", per-key limit ", st.waitWindow,
                               ", avoided surface ", st.waitAvoided, ", stage in progress ", st.waitBusy,
                               ", other keys first ", st.notChosen));
    }
  }

  void MaterialProbe::finish(const Job& job, const Stage1Reading& stage1, const Decision& decision, const std::vector<Tile>& tiles) {
    auto recipe = std::make_shared<Recipe>();
    recipe->rung = decision.status == Status::Valid ? decision.rung : Rung::Unknown;
    recipe->status = decision.status;
    recipe->rule = decision.rule;
    recipe->provenUnlit = decision.provenUnlit;
    recipe->variant = job.variant;
    recipe->candidates = job.candidates;
    recipe->slots = job.slots;
    for (uint32_t i = 0; i < job.candidates; ++i) {
      recipe->roles[i] = stage1.reading[i].role;
    }
    if ((recipe->rung == Rung::Single || recipe->rung == Rung::Composite) && decision.albedo < job.candidates) {
      recipe->albedoSlot = job.slots[decision.albedo];
    }
    // The tile shows an eighth of the viewport per side, or less when zoomed.
    const float zoomArea = (job.box[2] - job.box[0]) * (job.box[3] - job.box[1]);
    recipe->pixels = float(tiles.empty() ? 0u : tiles[0].count) * float(kTileFraction * kTileFraction) * std::max(zoomArea, 1e-6f);

    const uint32_t frame = m_frame.load(std::memory_order_relaxed);
    std::shared_ptr<const Recipe> stored;
    std::string voteText;
    const char* outcomeText = "unchanged";
    {
      std::lock_guard lock(m_mutex);
      KeyState& state = m_keys[job.key];
      m_zoom.erase(job.key);
      Answer measured;
      measured.rung = recipe->rung;
      measured.albedoSlot = recipe->albedoSlot;
      measured.strong = decision.strong;
      measured.ambiguous = decision.ambiguous;
      measured.strength = decision.albedo < job.candidates ? stage1.reading[decision.albedo].strength : 0.f;
      m_ambiguousMeasurements += decision.ambiguous ? 1 : 0;
      // The measurement's own members (a product group or a proven unlit sum), and the slots that responded at all.
      for (uint32_t i = 0; i < job.candidates; ++i) {
        const uint32_t bit = job.slots[i] < Votes::kSlots ? 1u << job.slots[i] : 0u;
        measured.memberSlots |= (decision.members >> i) & 1 ? bit : 0u;
        measured.respondingSlots |= (stage1.colourMask >> i) & 1 ? bit : 0u;
      }
      if (measured.colour() && recipe->albedoSlot < Votes::kSlots) {
        measured.memberSlots |= 1u << recipe->albedoSlot;
      }
      // The colour slots that show layers: each group's dominant member, or all members of merged layers, when their
      // measured role is colour. A ground bake keeps the tone, data, cut and blend slots real and forces the rest.
      uint32_t colourCandidates = 0;
      for (const Group& group : decision.groups) {
        colourCandidates |= group.layers ? group.members : (1u << group.dominant);
      }
      if (decision.groups.empty() && decision.albedo < job.candidates) {
        colourCandidates = 1u << decision.albedo;
      }
      float colourStrength = 0.f;
      for (uint32_t i = 0; i < job.candidates; ++i) {
        if ((colourCandidates >> i) & 1 && stage1.reading[i].role == Role::Colour && job.slots[i] < Votes::kSlots) {
          measured.colourSlots |= 1u << job.slots[i];
          colourStrength += stage1.reading[i].strength;
        }
        const Role role = stage1.reading[i].role;
        if (role != Role::Colour && role != Role::None && job.slots[i] < Votes::kSlots) {
          measured.realSlots |= 1u << job.slots[i];
          measured.shapeSlots |= role == Role::Cut || role == Role::Blend ? 1u << job.slots[i] : 0u;
        }
      }
      // Separate colour terms: each one's share of their summed response, compared between measurements for layers.
      if (bit::popcnt(measured.colourSlots) >= 2 && colourStrength > 0.f) {
        for (uint32_t i = 0; i < job.candidates; ++i) {
          if (job.slots[i] < Votes::kSlots && (measured.colourSlots >> job.slots[i]) & 1) {
            measured.colourShares[job.slots[i]] = stage1.reading[i].strength / colourStrength;
            measured.sharedSlots |= 1u << job.slots[i];
          }
        }
      }
      const Scheduler::Outcome outcome = m_scheduler.finished(job.key, frame, job.surface, job.textureSet, measured);
      if (decision.ruleOneDiffers) {
        ++m_ruleOneDiffers;
        m_ruleOneKeys.insert(job.key);
      }
      recipe->provisional = outcome.provisional;
      if (outcome.held) {
        // One vote beside unclear surfaces is no answer yet. The draws keep the choice made without one.
        recipe->rung = Rung::Unknown;
        recipe->albedoSlot = UINT32_MAX;
        recipe->memberSlots = 0;
        outcomeText = measured.colour() ? "waits for a second surface that agrees" : "flat colour, waits for a second reading that agrees";
      } else if (outcome.doubted) {
        outcomeText = "contradicts the answer, which stays until the next one does too";
      }
      if (outcome.change == Scheduler::Change::Answer) {
        // The votes decide: the measurement's own pick may differ from the key's answer.
        auto answer = std::make_shared<Recipe>(*recipe);
        answer->rung = outcome.answer.rung;
        answer->albedoSlot = outcome.answer.albedoSlot;
        answer->memberSlots = outcome.answer.memberSlots;
        answer->generation = ++state.generation;
        m_replaced += state.recipe != nullptr && state.generation > 1 ? 1 : 0;
        state.recipe = answer;
        if (outcome.answer.colour()) {
          m_shaderAnswers[job.pixelShader] = outcome.answer.albedoSlot;
        }
        outcomeText = "answer changed";
      } else if (outcome.change == Scheduler::Change::Provisional && state.recipe != nullptr) {
        // Same answer, now confirmed: a copy with the flag cleared, same generation.
        auto confirmed = std::make_shared<Recipe>(*state.recipe);
        confirmed->provisional = outcome.provisional;
        state.recipe = confirmed;
        outcomeText = "confirmed";
      } else if (state.recipe == nullptr) {
        // Ambiguous so far: an unknown recipe carries what the measurements do say about the slots.
        state.recipe = recipe;
      }
      state.evidence.add(stage1, job.slots);
      if (const uint32_t notColour = state.evidence.notColour();
          state.recipe != nullptr && state.recipe->notColourSlots != notColour) {
        auto evident = std::make_shared<Recipe>(*state.recipe);
        evident->notColourSlots = notColour;
        state.recipe = evident;
      }
      // Layers and the real slots follow the votes. A change makes a new copy with the same generation, as the
      // frontend describes the material from the rung and the albedo slot alone.
      if (const Votes* votes = m_scheduler.votes(job.key); votes != nullptr && state.recipe != nullptr) {
        state.layered = state.layered || state.recipe->rung == Rung::Composite || votes->layered();
        const uint32_t real = votes->realSlots();
        const uint32_t responded = votes->respondedSlots();
        if (state.recipe->layered != state.layered || state.recipe->realSlots != real || state.recipe->respondedSlots != responded) {
          auto grounded = std::make_shared<Recipe>(*state.recipe);
          grounded->layered = state.layered;
          grounded->realSlots = real;
          grounded->respondedSlots = responded;
          state.recipe = grounded;
        }
      }
      // The measured texture set keeps its own answer where it differs from the key's.
      if (!outcome.held && (state.sets.size() < Scheduler::kMaxSets || state.sets.count(job.textureSet) != 0)) {
        state.sets[job.textureSet].answer.add(measured);
      }
      updateSetRecipes(state);
      stored = state.recipe;
      // Per slot: surfaces where it is the albedo, a measured member, silent.
      if (const Votes* votes = m_scheduler.votes(job.key); votes != nullptr && votes->total() != 0) {
        voteText = str::format(" | votes over ", votes->total(), " surfaces, ", votes->colourSurfaces(), " with colour:");
        for (uint32_t slot = 0; slot < Votes::kSlots; ++slot) {
          const Votes::Share sh = votes->share(slot);
          if (sh.wins != 0 || sh.members != 0) {
            voteText += str::format(" s", slot, " albedo ", sh.wins, " strong ", sh.strongWins, " member ", sh.members, " silent ", sh.silent);
          }
        }
      }
    }
    if (logCensus()) {
      // The measurement's own pick, then the key's answer.
      logMeasurement(job, recipe.get(), job.stage == 1 || !stage1.colour.empty() ? &stage1 : nullptr, &decision, tiles, outcomeText);
      if (stored != nullptr && stored.get() != recipe.get()) {
        Logger::info(str::format("[ShaderMaterialProbe] key 0x", std::hex, job.key, std::dec, " answer: rung ", uint32_t(stored->rung), " ",
                                 rungName(stored->rung), stored->albedoSlot != UINT32_MAX ? str::format(" albedo s", stored->albedoSlot) : std::string(),
                                 stored->memberSlots ? str::format(" members 0x", std::hex, stored->memberSlots, std::dec) : std::string(),
                                 " provisional ", stored->provisional ? 1 : 0, " generation ", stored->generation,
                                 " layered ", stored->layered ? 1 : 0, " real 0x", std::hex, stored->realSlots, std::dec,
                                 voteText));
      }
    }
  }

  void MaterialProbe::logMeasurement(const Job& job, const Recipe* pRecipe, const Stage1Reading* stage1, const Decision* decision,
                                     const std::vector<Tile>& tiles, const char* outcome) const {
    std::string line = str::format("[ShaderMaterialProbe] key 0x", std::hex, job.key, " vs 0x", job.vertexShader, " ps 0x", job.pixelShader,
                                   " set 0x", job.textureSet, std::dec, " stage ", job.stage, " ");
    if (pRecipe == nullptr) {
      line += str::format(statusName(stage1 != nullptr ? stage1->status : Status::Valid), ": ", outcome);
    } else {
      line += str::format(statusName(pRecipe->status), ": rung ", uint32_t(pRecipe->rung), " ", rungName(pRecipe->rung));
      if (pRecipe->albedoSlot != UINT32_MAX) {
        line += str::format(" albedo s", pRecipe->albedoSlot);
      }
      line += str::format(" rule ", ruleName(pRecipe->rule), " provisional ", pRecipe->provisional ? 1 : 0, " proven unlit ",
                          pRecipe->provenUnlit ? 1 : 0, " generation ", pRecipe->generation, " ", outcome);
    }
    line += str::format(job.zoomed ? " zoomed" : "", " variant 0x", std::hex, job.variant, std::dec);
    if (decision != nullptr && decision->ruleOneDiffers && decision->ruleOnePick < job.candidates) {
      line += str::format(" | rule 1 (lit first) would pick s", job.slots[decision->ruleOnePick]);
    }
    if (stage1 != nullptr) {
      line += str::format(" | covered ", stage1->coverage, " scale ", stage1->scale);
    }
    // Tile means per candidate from this job's own passes: stage 1 has white, black and the three channels.
    if (job.stage == 1 && !tiles.empty()) {
      line += str::format(" | plain ", formatRgb(tiles[0].mean()), " a ", tiles[0].mean()[3]);
      for (uint32_t i = 0; i < job.candidates; ++i) {
        const auto mean = [&](Op op) { return tiles[stage1Pass(i, op)].mean(); };
        const Role role = stage1 != nullptr ? stage1->reading[i].role : Role::None;
        line += str::format(" | s", job.slots[i], " ", roleName(role), (job.flaggedMask >> i) & 1 ? " flagged" : "",
                            " white ", formatRgb(mean(Op::White)), " black ", formatRgb(mean(Op::Black)),
                            " red ", formatRgb(mean(Op::Red)), " green ", formatRgb(mean(Op::Green)), " blue ", formatRgb(mean(Op::Blue)),
                            " alpha ", mean(Op::White)[3], "/", mean(Op::Black)[3],
                            " count ", tiles[stage1Pass(i, Op::White)].count, "/", tiles[stage1Pass(i, Op::Black)].count);
      }
    } else if (stage1 != nullptr) {
      for (uint32_t i = 0; i < job.candidates; ++i) {
        const CandidateReading& r = stage1->reading[i];
        line += str::format(" | s", job.slots[i], " ", roleName(r.role), r.flagged ? " flagged" : "", " response ", r.response[0], ",",
                            r.response[1], ",", r.response[2]);
      }
      if (tiles.size() >= 2) {
        line += str::format(" | joint white ", formatRgb(tiles[0].mean()), " min ", tiles[0].minimum[0], " max ", tiles[0].maximum[0],
                            " joint black ", formatRgb(tiles[1].mean()));
      }
      // Each group's members with their own response on this draw. The dominant member is the strongest response,
      // which also depends on the partner's brightness.
      if (decision != nullptr) {
        for (const Group& group : decision->groups) {
          line += str::format(" | group", group.unlit ? " unlit" : " lit", group.layers ? " layers" : "", " size ", group.size, ":");
          for (uint32_t i = 0; i < job.candidates; ++i) {
            if ((group.members >> i) & 1) {
              const auto& own = decision->own[i];
              line += str::format(" s", job.slots[i], i == group.dominant ? "*" : "", " ", own[0], ",", own[1], ",", own[2]);
            }
          }
        }
      }
    }
    Logger::info(line);
  }

  void MaterialProbe::logCensusLine() {
    const Census& c = m_census;
    double totalPixels = 0.0;
    uint64_t totalDraws = 0;
    // Slot 10 counts draws that are also in another slot.
    for (uint32_t i = 0; i < c.draws.size(); ++i) {
      if (i == 10) {
        continue;
      }
      totalPixels += c.pixels[i];
      totalDraws += c.draws[i];
    }
    const auto share = [&](uint32_t i) {
      return str::format(c.draws[i], " draws ", totalPixels > 0.0 ? 100.0 * c.pixels[i] / totalPixels : 0.0, "% px");
    };
    uint32_t keys = 0;
    uint32_t recipes = 0;
    uint32_t provisional = 0;
    uint32_t started = 0;
    uint32_t finished = 0;
    uint32_t replaced = 0;
    uint32_t reprobes = 0;
    uint32_t ruleOneDiffers = 0;
    uint32_t ruleOneKeys = 0;
    uint32_t backingOff = 0;
    uint32_t hidden = 0;
    uint32_t ambiguousMeasurements = 0;
    uint32_t waitingSets = 0;
    std::vector<uint64_t> ambiguousKeys;
    // Keys whose surfaces pick more than one albedo slot, of them those whose runner-up is within the switch band, and
    // the split keys without layers (not ground candidates), with their winning slots.
    uint32_t splitKeys = 0;
    uint32_t bandKeys = 0;
    std::vector<std::pair<uint64_t, uint32_t>> splitSingles;
    std::array<uint32_t, 5> ends {};
    {
      std::lock_guard lock(m_mutex);
      keys = uint32_t(m_keys.size());
      for (const auto& [key, state] : m_keys) {
        recipes += state.recipe != nullptr ? 1 : 0;
        provisional += state.recipe != nullptr && state.recipe->provisional ? 1 : 0;
        waitingSets += state.recipe != nullptr ? m_scheduler.unmeasuredSets(key) : 0;
        const Votes* votes = m_scheduler.votes(key);
        if (votes == nullptr) {
          continue;
        }
        const Votes::Split split = votes->split();
        if (bit::popcnt(split.winningSlots) < 2) {
          continue;
        }
        ++splitKeys;
        bandKeys += split.withinBand ? 1 : 0;
        if (state.recipe == nullptr || (state.recipe->rung != Rung::Composite && !state.layered)) {
          splitSingles.push_back({ key, split.winningSlots });
        }
      }
      started = m_jobsStarted;
      finished = m_jobsFinished;
      replaced = m_replaced;
      reprobes = m_reprobes;
      ruleOneDiffers = m_ruleOneDiffers;
      ruleOneKeys = uint32_t(m_ruleOneKeys.size());
      backingOff = m_scheduler.backingOff();
      hidden = m_scheduler.hidden();
      ambiguousMeasurements = m_ambiguousMeasurements;
      m_ambiguousMeasurements = 0;
      ambiguousKeys = m_scheduler.ambiguousKeys();
      ends = m_ends;
      m_ends = {};
    }
    // While nothing is drawn through captured shaders, such as on a loading screen, the window passes without a line.
    if (totalDraws == 0) {
      return;
    }
    std::string line = str::format("[ShaderMaterialProbe] census over ", c.frames, " frames, ", totalDraws, " captured shader draws:",
                                   " analysis ", share(0), " | single ", share(1), " | light pass ", share(2),
                                   " | untextured ", share(3), " | composite ", share(5), " | unknown ", share(6),
                                   " | no candidates ", share(7),
                                   " | unknown, colour also cuts ", share(8), " | unknown, unexplained coverage ", share(9),
                                   " | not measured ", c.draws[11], " draws | dropped before any answer ", c.draws[10], " draws",
                                   " | provisional ", c.provisional, " draws, picked by contribution ", c.contributionPicks,
                                   " draws | texture sets: own answer ", c.ownSet, " draws, not measured yet ", c.unmeasuredSet,
                                   " draws, sets waiting ", waitingSets,
                                   " draws, unproven coordinate ", c.unprovenCoordinates, " draws",
                                   " | keys ", keys, " answered ", recipes, " provisional ", provisional, " replaced ", replaced,
                                   " | jobs ", started, " finished ", finished, " re-probes ", reprobes,
                                   " | rule 1 would pick another texture in ", ruleOneDiffers, " measurements of ", ruleOneKeys, " keys",
                                   " | ends without an answer: zoomed retry ", ends[0], ", covered nothing ", ends[1],
                                   ", still low zoomed ", ends[2], ", no signal ", ends[3], ", too dark ", ends[4],
                                   " | keys waiting longer after failures ", backingOff, ", of them hidden ", hidden,
                                   " | ambiguous measurements ", ambiguousMeasurements, ", keys left ambiguous ", ambiguousKeys.size());
    // The keys whose measurements could not tell their colour texture apart, so they have no answer.
    constexpr size_t kListedKeys = 16;
    for (size_t i = 0; i < ambiguousKeys.size() && i < kListedKeys; ++i) {
      line += str::format(i == 0 ? ": 0x" : ", 0x", std::hex, ambiguousKeys[i], std::dec);
    }
    line += str::format(" | keys split between albedo slots ", splitKeys, ", within the switch band ", bandKeys,
                        ", without layers ", splitSingles.size());
    for (size_t i = 0; i < splitSingles.size() && i < kListedKeys; ++i) {
      line += str::format(i == 0 ? ": 0x" : ", 0x", std::hex, splitSingles[i].first, " slots 0x", splitSingles[i].second, std::dec);
    }
    Logger::info(line);
    for (const auto& [pair, draws] : c.disagreements) {
      Logger::info(str::format("[ShaderMaterialProbe] disagrees with the shader analysis: vs 0x", std::hex, pair.first, " ps 0x", pair.second,
                               std::dec, " in ", draws, " draws"));
    }
  }

  std::string MaterialProbe::summary() const {
    std::lock_guard lock(m_mutex);
    uint32_t recipes = 0;
    uint32_t provisional = 0;
    for (const auto& [key, state] : m_keys) {
      recipes += state.recipe != nullptr ? 1 : 0;
      provisional += state.recipe != nullptr && state.recipe->provisional ? 1 : 0;
    }
    return str::format(recipes, " of ", m_keys.size(), " shader pairs have an answer, ", provisional, " of them still waiting for a second measurement.");
  }

}
