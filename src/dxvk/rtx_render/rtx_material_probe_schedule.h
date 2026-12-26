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

// The material probe's scheduling: which draw starts which stage, and how a finished measurement changes a key's
// answer. No device state and no locking, so the unit tests run it frame by frame. MaterialProbe calls it under its
// lock. See documentation/ShaderMaterialProbe.md, "When to probe again".

#include <array>
#include <cstdint>
#include <vector>
#include <unordered_map>
#include <unordered_set>

#include "rtx_material_probe_math.h"

namespace dxvk {
  namespace material_probe {

    // A key's answer: the rung, the albedo slot, and for a composite its members.
    struct Answer {
      Rung rung = Rung::Unknown;
      uint32_t albedoSlot = UINT32_MAX;
      uint32_t memberSlots = 0;  // mask of frontend slots
      // One measurement's slots that responded as colour or tone. Not part of the answer.
      uint32_t respondingSlots = 0;
      // One measurement's slots a ground bake forces: the dominant member of each colour group and the layers of a
      // composite, whose role is colour. Not part of the answer.
      uint32_t colourSlots = 0;
      // One measurement's slots whose role was tone, data, cut or blend. A ground bake keeps them real unless some
      // colour surface measured them as colour. Not part of the answer.
      uint32_t realSlots = 0;
      // One measurement's slots whose role was cut or blend, which shape coverage or the layer weights. A ground bake
      // keeps them real on every surface. Not part of the answer.
      uint32_t shapeSlots = 0;
      // One measurement's vote: strong when its pick was clear by response, normal when only by contribution. An
      // ambiguous measurement does not vote. Not part of the answer.
      bool strong = false;
      bool ambiguous = false;
      // One measurement's response strength of its albedo texture, which breaks ties between slots. Not part of the
      // answer.
      float strength = 0.f;
      // One measurement's share of each colour slot in the summed response of its colour slots, by frontend slot, when
      // two or more colour slots responded as separate terms. Not part of the answer.
      std::array<float, 16> colourShares {};
      uint32_t sharedSlots = 0;  // mask of the slots colourShares holds

      bool operator==(const Answer& other) const {
        return rung == other.rung && albedoSlot == other.albedoSlot && memberSlots == other.memberSlots;
      }
      bool operator!=(const Answer& other) const {
        return !(*this == other);
      }
      bool colour() const {
        return rung == Rung::Single || rung == Rung::Composite;
      }
    };

    // Whether a measurement contradicts an accepted answer: another albedo slot, a colour where there was none, or none where
    // there was one. Another slot that responds less than Votes::kSwitch times as strongly as the accepted one in the
    // same measurement is a tie between layers, not a contradiction.
    bool disagrees(const Answer& accepted, const Answer& measured);

    // One texture set's own answer. It changes only after two measurements in a row that contradict it, and a first
    // reading without any colour texture counts only once a second one agrees. A colour replaces no colour at once. A
    // colour that was measured once stays until four in five readings found none: the same shader with the same textures
    // showed it, so a reading without it says that the paint does not reach that surface, such as a layer whose weight is
    // zero there, and not that the textures hold none.
    class SteadyAnswer {
    public:
      void add(const Answer& measured);
      // Unknown until a measurement is accepted.
      const Answer& answer() const {
        return m_answer;
      }

    private:
      Answer m_answer;
      uint32_t m_doubts = 0;
      // Readings with and without a colour texture.
      uint32_t m_coloured = 0;
      uint32_t m_flat = 0;
    };

    // The latest valid measurement of each of a key's last kSurfaces surfaces. The answer's albedo is the slot that
    // wins on most surfaces, counting only strong votes when there are any. Slots that win on as many surfaces are
    // ordered by their summed response strength over those surfaces (a difference under kStrengthTie counts as equal),
    // then by the lower slot, so a tie never depends on the order the measurements came in. A slot that wins on fewer
    // surfaces replaces the current one only when it wins on a quarter more surfaces than the current one. A key is a composite when the measurements themselves make one (the
    // layers of a proven unlit draw) on most surfaces, or when a slot wins on a fifth of the surfaces and does not respond
    // on at least one other: a layer whose weight comes and goes. A composite's members are then every slot that won or
    // was a measured member on any surface. A shine term responds everywhere but never wins, so it stays out. A colour
    // answer replaces a light pass or untextured answer at once; the reverse needs four in five surfaces. See
    // documentation/ShaderMaterialProbe.md, "When to probe again".
    class Votes {
    public:
      // Frontend slots that can be voted for.
      static constexpr uint32_t kSlots = 16;
      // Surfaces remembered, the latest measurement of each.
      static constexpr uint32_t kSurfaces = 16;
      // A slot that wins on this share of the colour surfaces, and is silent on another, is a member.
      static constexpr float kMemberShare = 0.2f;
      // A new albedo slot needs this many times the surfaces of the current one.
      static constexpr float kSwitch = 1.25f;
      // Summed strengths closer than this share of the larger one are equal, and the lower slot wins.
      static constexpr float kStrengthTie = 0.01f;

      // measured: one measurement's answer, Single, Composite, LightPass or Untextured.
      void add(uint64_t surface, const Answer& measured);
      // Every finished measurement, also an ambiguous one that does not vote: widens the range of each colour slot's
      // share of the response.
      void addShares(const Answer& measured);
      // A colour slot's share differing by more than this between measurements shows layers whose weights vary.
      static constexpr float kShareSpread = 0.15f;
      // current: the key's answer so far, for the hysteresis.
      Answer answer(const Answer& current = Answer()) const;
      // Whether the surfaces agree enough for a first colour answer of the slot. unclearSurfaces: surfaces whose
      // measurement could not tell the colour, measuredSurfaces: all surfaces measured. Without an unclear surface one
      // vote is enough. With one, two surfaces have to agree, except for a strong vote while fewer than three surfaces
      // were measured.
      bool agreed(uint32_t slot, uint32_t unclearSurfaces, uint32_t measuredSurfaces) const;
      // Surfaces held.
      uint32_t total() const {
        return m_count;
      }

      struct Share {
        uint32_t wins = 0;     // colour surfaces where the slot is the albedo
        uint32_t strongWins = 0;  // of them, surfaces whose vote is strong
        uint32_t members = 0;  // colour surfaces where the measurement made the slot a member
        uint32_t silent = 0;   // surfaces where the slot did not respond
        float strength = 0.f;      // summed strength over the surfaces it wins
        float strongStrength = 0.f;  // summed strength over the surfaces it wins with a strong vote
      };
      Share share(uint32_t slot) const;

      // How the albedo pick stands: slots that win on any surface, and whether the runner-up wins on at least
      // 1 / kSwitch of the winner's surfaces.
      struct Split {
        uint32_t winningSlots = 0;  // mask
        bool withinBand = false;
      };
      Split split() const;

      // Every colour surface's colourSlots together.
      uint32_t colourSlots() const;
      // The slots a ground bake keeps real: every surface's shapeSlots, and every surface's realSlots that no colour
      // surface measured as colour. A layer's colour slot reads as tone or data where another layer dominates it, and
      // kept real there it would leave only the forced layer's colour in the ratio.
      uint32_t realSlots() const;
      // Every colour surface's respondingSlots together.
      uint32_t respondedSlots() const;
      // Evidence of layers: one of the colour slots responds on one colour surface and is silent on another, as a
      // layer whose weight comes and goes over a painted ground does, or a colour slot's share of the response
      // differs by more than kShareSpread between measurements, as in a mix of layers that never falls silent.
      bool layered() const;
      uint32_t colourSurfaces() const;
      uint32_t strongSurfaces() const;

    private:
      // a ranks before b: more wins, then a larger summed strength, counting strong votes only when strongOnly.
      static bool beats(const Share& a, const Share& b, bool strongOnly);

      struct Entry {
        uint64_t surface = 0;
        Answer answer;
      };
      std::array<Entry, kSurfaces> m_entries {};
      std::array<float, kSlots> m_shareMin {};
      std::array<float, kSlots> m_shareMax {};
      uint32_t m_sharedSlots = 0;
      uint32_t m_count = 0;
      uint32_t m_next = 0;
    };

    // Why a stage ended without an answer.
    enum class Failure : uint8_t {
      Empty,      // the tile covered nothing: the surface is off screen or hidden
      ZoomedLow,  // still too few covered texels when zoomed in
      NoSignal,   // a blended draw that adds nothing on this surface, or a surface hidden in fog
      TooDark,    // too dark to tell
      Count,
    };

    class Scheduler {
    public:
      // Frames a stage may stay in flight, or a bound stage (zoom, stage 2) may wait for its draw.
      static constexpr uint32_t kFlightTimeout = 30;
      // A key that just finished a measurement waits this many frames before it is measured again.
      static constexpr uint32_t kCooldownFrames = 30;
      // A key gets at most this many answers per window of frames. Failed stages do not count.
      static constexpr uint32_t kMeasurementsPerWindow = 4;
      static constexpr uint32_t kWindowFrames = 600;
      // Surfaces remembered per key for confirmations.
      static constexpr uint32_t kSurfaces = 16;
      // A provisional answer is confirmed on another surface, or on any after this many frames.
      static constexpr uint32_t kConfirmAnyFrames = 120;
      // Surfaces a key avoids after a failure, or an ambiguous measurement without an answer, on them. Cleared when every surface drawn in a frame is avoided.
      // As many as a key may draw off screen before the one in view, so each gets its turn.
      static constexpr uint32_t kAvoidSurfaces = 64;
      // Failures in a row after which the wait doubles with every further one, up to kMaxBackoff frames.
      static constexpr uint32_t kBackoffAfter = 3;
      static constexpr uint32_t kMaxBackoff = 2400;
      // With Request::quickRetry, a key without an answer whose stages covered something waits no longer than this: its
      // surfaces are in view, and the light on them can come back at any moment.
      static constexpr uint32_t kVisibleWait = 120;
      // A key seen this many frames without an answer is reported once.
      static constexpr uint32_t kReportFrames = 600;
      // A key whose stages covered nothing this many times in a row, and never gave an answer, is hidden: it waits
      // kHiddenWait frames between tries (kQuickHiddenWait with Request::quickRetry), or until the view changes. Its
      // surfaces are covered by others, off screen or have no weight.
      static constexpr uint32_t kHiddenAfter = 4;
      static constexpr uint32_t kHiddenWait = 6000;
      static constexpr uint32_t kQuickHiddenWait = 600;
      // Stages that covered nothing per window of frames. Past them a key tries again only after the view changed.
      static constexpr uint32_t kEmptyPerWindow = 4;
      // Stages that covered nothing per view, as long as the key draws surfaces it did not try in that view.
      static constexpr uint32_t kEmptyPerView = 4;
      // Texture sets tracked per key. A set past them is treated as measured.
      static constexpr size_t kMaxSets = 64;
      // Failed stages on a texture set after which the set no longer waits to be measured.
      static constexpr uint32_t kSetFailures = 3;

      struct Settings {
        // Keys measured per frame at most. Each measurement replays one draw up to 32 times.
        uint32_t perFrame = 2;
        // Every this many frames one answered key is measured again, in turn. 0 never does.
        uint32_t revalidationInterval = 30;
      };

      struct Request {
        uint64_t key = 0;
        uint64_t surface = 0;
        uint64_t variant = 0;
        // The textures the draw binds, without its placement. An answered key measures each set it draws, the set with
        // the most weight in the last frame first.
        uint64_t set = 0;
        // The draw's share of the screen as far as the frontend knows it before measuring: its primitives times instances.
        uint64_t weight = 0;
        uint32_t frame = 0;
        // Changes whenever the main camera moved or turned noticeably. A key whose stages covered nothing is tried again
        // in a new view, since its surfaces may have come into sight.
        uint32_t view = 0;
        // Shortens the waits of a key without an answer (kVisibleWait, kQuickHiddenWait).
        bool quickRetry = false;
        uint32_t candidates = 0;
        std::array<uint32_t, kMaxCandidates> slots {};
      };

      // The stage the draw starts, 0 for none. A re-probe is a stage on a key that already has an answer.
      struct Grant {
        uint32_t stage = 0;
        bool reprobe = false;
      };

      enum class Change : uint8_t {
        None,         // the key's answer and its provisional state are unchanged
        Provisional,  // the answer is unchanged and now confirmed
        Answer,       // the answer changed
      };

      struct Outcome {
        // The measurement voted, but the key waits for a second one that agrees (Votes::agreed, or a first reading
        // without any colour texture).
        bool held = false;
        // The measurement contradicts the key's answer, which stays until the next one does too.
        bool doubted = false;
        Answer answer;
        bool provisional = true;
        Change change = Change::None;
      };

      // Per key, for the report of keys without an answer.
      struct Stats {
        uint32_t draws = 0;
        uint32_t grants = 0;
        uint32_t answers = 0;
        uint32_t zooms = 0;
        std::array<uint32_t, size_t(Failure::Count)> failures {};
        uint32_t timeouts = 0;
        uint32_t dropped = 0;
        uint32_t ambiguous = 0;
        // Draws that could not start a stage, by reason.
        uint32_t waitRetry = 0;
        uint32_t waitWindow = 0;
        uint32_t waitAvoided = 0;
        uint32_t waitBusy = 0;
        uint32_t notChosen = 0;
      };

      struct Report {
        uint64_t key = 0;
        uint32_t frames = 0;
        uint32_t failStreak = 0;
        bool hidden = false;
        Stats stats;
      };

      // Frontend thread, for every draw with candidates. A key starts a stage on the frame after it was chosen, for its
      // first draw that qualifies. Stage 2 and a zoomed retry run only on the draw that asked for them.
      Grant request(const Request& request, const Settings& settings);
      // Frontend thread, once per frame after its draws: the revalidation turn, and the keys chosen for the next frame.
      // Bound stages (stage 2, zoomed retries) go first, then keys without an answer, then the keys that waited longest.
      // Keys with an answer are not measured again while a key without one could start.
      void endFrame(uint32_t frame, const Settings& settings);

      // Render thread. Stage 1 found colour textures, and stage 2 waits for the same draw.
      void stage1Done(uint64_t key, uint32_t frame, uint64_t surface, uint64_t variant, uint32_t candidates,
                      const std::array<uint32_t, kMaxCandidates>& slots);
      // Render thread. The stage covered a few texels: stage 1 runs again zoomed in, on the same surface. A stage 2
      // also starts over at stage 1, so that both stages of a decision measure the same footprint.
      void zoom(uint64_t key, uint32_t frame, uint64_t surface);
      // Render thread. The stage ended without an answer: the surface is avoided and the key waits, longer after
      // several failures in a row.
      void failed(uint64_t key, uint32_t frame, uint64_t surface, uint64_t set, Failure failure);
      // Render thread. The stage never ran, so the key waits for its next draw.
      void dropped(uint64_t key, uint32_t stage);
      // Render thread. A measurement on the surface finished with an answer. An ambiguous one counts as a measurement
      // but does not vote. An accepted answer changes its albedo only after two voting measurements in a row that
      // contradict it (disagrees), and a first reading without any colour texture needs a second one: from another
      // surface, or from the same one kConfirmAnyFrames later. A colour replaces no colour at once.
      Outcome finished(uint64_t key, uint32_t frame, uint64_t surface, uint64_t set, const Answer& measured);
      // Texture sets of the key that wait for a measurement.
      uint32_t unmeasuredSets(uint64_t key) const;
      // Whether the key has an answer it does not doubt and nothing left to measure for this texture set, so that its
      // draws need no request in every frame.
      bool settled(uint64_t key, uint64_t set, uint32_t frame) const;

      bool hasAnswer(uint64_t key) const;
      // The key's votes, or null.
      const Votes* votes(uint64_t key) const;
      size_t keys() const {
        return m_keys.size();
      }
      // Keys waiting longer after several failures in a row.
      uint32_t backingOff() const;
      // Keys whose stages covered nothing kHiddenAfter times in a row.
      uint32_t hidden() const;
      // Keys without an answer whose measurements were all ambiguous.
      std::vector<uint64_t> ambiguousKeys() const;
      // Keys seen kReportFrames frames without an answer and not reported yet. Each is reported once.
      std::vector<Report> takeUnanswered(uint32_t frame);

    private:
      enum class Phase : uint8_t {
        Idle,
        Stage1,         // stage 1 in flight
        ZoomPending,    // stage 1 covered a few texels and runs again zoomed on the same draw
        Stage2Pending,  // stage 1 found colour textures, stage 2 waits for the same draw
        Stage2,         // stage 2 in flight
      };

      struct SetState {
        bool measured = false;
        uint32_t failures = 0;
        // Weight drawn in the frame of `frame`, and in the frame before it.
        uint64_t weight = 0;
        uint64_t lastWeight = 0;
        uint32_t frame = UINT32_MAX;
        uint32_t firstFrame = UINT32_MAX;
      };

      struct Key {
        Phase phase = Phase::Idle;
        uint32_t phaseFrame = 0;
        uint32_t retryFrame = 0;
        uint32_t cooldownUntil = 0;
        uint32_t lastGrantFrame = 0;
        // The view counter of the request that started the last stage.
        uint32_t grantView = 0;
        uint32_t answerFrame = 0;
        // Measurements in a row that contradict the answer, and the frame of the last one.
        uint32_t doubts = 0;
        uint32_t doubtFrame = 0;
        // A first reading without any colour texture waits for a second one: its surface and frame.
        bool flat = false;
        uint64_t flatSurface = 0;
        uint32_t flatFrame = 0;
        uint32_t firstSeen = 0;
        bool seen = false;
        bool reported = false;
        bool hasAnswer = false;
        bool provisional = true;
        bool revalidate = false;
        Answer answer;
        Votes votes;
        // Surfaces measured, the last kSurfaces of them.
        std::array<uint64_t, kSurfaces> surfaces {};
        uint32_t surfaceCount = 0;
        // The draw a bound stage waits for.
        uint64_t boundSurface = 0;
        uint64_t boundVariant = 0;
        uint32_t boundCandidates = 0;
        std::array<uint32_t, kMaxCandidates> boundSlots {};
        // Surfaces avoided after failures and ambiguous measurements.
        std::array<uint64_t, kAvoidSurfaces> avoid {};
        uint32_t avoidCount = 0;
        uint32_t avoidNext = 0;
        // The last frame the key was drawn on a surface it does not avoid.
        uint32_t freeFrame = UINT32_MAX;
        uint32_t failStreak = 0;
        // A stage covered texels of one of its surfaces.
        bool visible = false;
        // Request::quickRetry of the draw that started the last stage.
        bool quickRetry = false;
        // Stages in a row that covered nothing, the view and frame of the last one, and the empty stages of this window.
        uint32_t emptyStreak = 0;
        uint32_t emptyView = 0;
        uint32_t emptyFrame = 0;
        uint32_t windowEmpties = 0;
        // Empty stages in emptyView, the view of the last request, the view the round of surfaces began in, and whether
        // every surface had its turn in that view.
        uint32_t viewEmpties = 0;
        uint32_t lastView = 0;
        uint32_t roundView = UINT32_MAX;
        bool roundDone = false;
        uint32_t ambiguous = 0;
        // Surfaces with an ambiguous measurement before the key had an answer, the first kSurfaces of them.
        std::vector<uint64_t> unclear;
        uint32_t windowStart = 0;
        uint32_t windowAnswers = 0;
        std::unordered_map<uint64_t, SetState> sets;
        Stats stats;
      };

      struct Eligible {
        uint32_t stage = 0;
        bool reprobe = false;
        bool bound = false;
        uint32_t waited = 0;
      };

      static bool voted(const Key& key, uint64_t surface);
      // The set waits for a measurement, was drawn before this frame, and drew the most weight in the last frame of all
      // sets that wait.
      static bool nextSet(const Key& key, uint64_t set, uint32_t frame);
      // Some set drawn before this frame waits for a measurement.
      static bool waitingSet(const Key& key, uint32_t frame);
      static bool avoided(const Key& key, uint64_t surface);
      static void avoidSurface(Key& key, uint64_t surface);

      std::unordered_map<uint64_t, Key> m_keys;
      uint32_t m_grantFrame = UINT32_MAX;
      uint32_t m_grantsThisFrame = 0;
      // Keys that could start a stage this frame, and the keys chosen to start one in the next frame.
      std::unordered_map<uint64_t, Eligible> m_eligible;
      std::unordered_set<uint64_t> m_chosen;
      // Keys drawn this frame, for the revalidation turn and the avoided surfaces, and the last key revalidated.
      std::unordered_set<uint64_t> m_seenThisFrame;
      uint64_t m_revalidationCursor = 0;
      uint64_t m_revalidationKey = 0;
      bool m_revalidationPending = false;
    };

    // Zoom boxes of keys whose stage covered too few texels on a surface. A box is kept until the key's measurement
    // ends, so the zoomed stage 1 and its stage 2 both use it, and lapses kFlightTimeout frames after its last use.
    class ZoomBoxes {
    public:
      using Box = std::array<float, 4>;
      void store(uint64_t key, uint64_t surface, const Box& box, uint32_t frame);
      // The key's box for a draw of the surface, or false.
      bool use(uint64_t key, uint64_t surface, uint32_t frame, Box& box);
      // Returns true while the key holds a box that has not lapsed.
      bool holds(uint64_t key, uint32_t frame) const;
      void erase(uint64_t key);

    private:
      struct Entry {
        uint64_t surface = 0;
        Box box {};
        uint32_t untilFrame = 0;
      };
      std::unordered_map<uint64_t, Entry> m_boxes;
    };

    // The opacity-only measurements of blended sheets (MaterialProbe::scheduleOpacity). One job starts per frame. A
    // measured key is measured again after kRemeasureFrames, since its alpha can follow constants such as the time of
    // day. A reading that covers some texels but too few is taken again on the next draw of the same surface, zoomed in
    // on the covered box, as a low-coverage stage 1 is. A surface that covers nothing, or still too few zoomed in, is
    // thin: it is passed over for kThinSurfaceFrames, so the key's other surfaces get the job.
    class OpacitySchedule {
    public:
      static constexpr uint32_t kRemeasureFrames = 600;
      static constexpr uint32_t kThinSurfaceFrames = 60;

      struct Start {
        bool start = false;
        bool zoomed = false;
        ZoomBoxes::Box box { 0.f, 0.f, 1.f, 1.f };
      };

      // Whether a draw of the key's surface starts a job in this frame, and the box it shows.
      Start request(uint64_t key, uint64_t surface, uint32_t frame);
      // A reading that covered enough texels, from an opacity job or a stage that reads the same alpha.
      void measured(uint64_t key, float value, uint32_t frame);
      // A reading that covered too few texels. Returns true when the next draw of the surface measures it again zoomed
      // in on box, and false when the surface is thin. firstThin is set when the key was not thin before.
      bool lowCoverage(uint64_t key, uint64_t surface, bool coveredAny, bool zoomed, const ZoomBoxes::Box& box,
                       uint32_t frame, bool& firstThin);
      // An opacity job that ended with a reading, or never ran. The key's next draw may start a job again.
      void release(uint64_t key);
      // The key's measured opacity, or -1 before its first reading.
      float value(uint64_t key) const;

    private:
      struct State {
        float value = -1.f;
        uint32_t frame = 0;
        bool pending = false;
        // The last thin surface and when it was thin.
        uint64_t thinSurface = 0;
        uint32_t thinFrame = 0;
        bool thin = false;
      };
      std::unordered_map<uint64_t, State> m_states;
      ZoomBoxes m_zoom;
      uint32_t m_jobFrame = UINT32_MAX;
    };

    // Second tries for emission measurements that covered too few texels (rtx.materialProbe.measureSmallEmission). A
    // surface that covered some is measured again zoomed in on the covered box. One that covered nothing, or still too few
    // zoomed in, is passed over for kThinSurfaceFrames, so it does not take the one job of every frame from the others.
    class EmissionRetries {
    public:
      static constexpr uint32_t kThinSurfaceFrames = OpacitySchedule::kThinSurfaceFrames;

      enum class Turn {
        Normal,  // measure it when it is due
        Zoomed,  // measure it now, on box
        Wait,    // pass it over
      };
      Turn turn(uint64_t surface, uint32_t frame, ZoomBoxes::Box& box);
      void measured(uint64_t surface);
      // A reading that covered too few texels. Returns true when the surface is measured again zoomed in on box.
      bool lowCoverage(uint64_t surface, bool coveredAny, bool zoomed, const ZoomBoxes::Box& box, uint32_t frame);

    private:
      ZoomBoxes m_zoom;
      // When each passed over surface covered too little.
      std::unordered_map<uint64_t, uint32_t> m_thin;
    };

  } // namespace material_probe
} // namespace dxvk
