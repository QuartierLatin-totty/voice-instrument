#pragma once

#include "voice_rt/render_plan.hpp"
#include "voice_rt/spsc_queue.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

namespace voice_rt {

// Fixed-slot ownership transfer for Phase 0. One serialized control thread is
// the only publisher/reclaimer; one audio thread is the only adopter/retirer.
// A slot's unique_ptr is written/read only across queue ownership transfer.
template <std::size_t SlotCount = 4>
class PlanLifecycle final {
  static_assert(SlotCount > 0 && SlotCount <= 255);
  static_assert((SlotCount & (SlotCount - 1U)) == 0,
                "SlotCount must be a power of two (queue capacity constraint)");

 public:
  using SlotId = std::uint8_t;
  static constexpr SlotId kInvalid = 0xffU;

  PlanLifecycle() noexcept { states_.fill(SlotState::Free); }
  PlanLifecycle(const PlanLifecycle&) = delete;
  PlanLifecycle& operator=(const PlanLifecycle&) = delete;

  // CONTROL THREAD ONLY: reserve a fixed slot, then install/prepare plan.
  [[nodiscard]] SlotId reserve_slot() noexcept {
    for (std::size_t i = 0; i < SlotCount; ++i) {
      if (states_[i] == SlotState::Free) {
        states_[i] = SlotState::Reserved;
        return static_cast<SlotId>(i);
      }
    }
    return kInvalid;
  }

  // CONTROL THREAD ONLY: takes ownership. On invalid slot/failure caller keeps
  // ownership; on success plan is stored in a stable slot.
  [[nodiscard]] bool install(SlotId id,
                             std::unique_ptr<RenderPlan>& plan,
                             std::uint32_t rate,
                             std::uint32_t max_frames) noexcept {
    if (!valid(id) || states_[id] != SlotState::Reserved || slots_[id]) return false;
    if (!plan || !plan->prepare(rate, max_frames)) return false;
    slots_[id] = std::move(plan);
    states_[id] = SlotState::Prepared;
    return true;
  }

  // CONTROL THREAD ONLY. Success transfers access ownership to audio.
  [[nodiscard]] bool publish(SlotId id) noexcept {
    if (!valid(id) || states_[id] != SlotState::Prepared || !slots_[id]) return false;
    // Set the control-only diagnostic state before release-publication. The
    // audio consumer may adopt and retire immediately after try_push succeeds.
    states_[id] = SlotState::Published;
    if (!publish_.try_push(id)) {
      states_[id] = SlotState::Prepared; // failed push means control still owns it
      return false;
    }
    // Control must not access slots_[id] until this ID returns on retired_.
    return true;
  }

  // CONTROL THREAD ONLY. Cancel a reservation or prepared-but-unpublished slot.
  // If a plan was successfully installed, its destructor runs here on control.
  [[nodiscard]] bool cancel_unpublished(SlotId id) noexcept {
    if (!valid(id)) return false;
    if (states_[id] != SlotState::Reserved && states_[id] != SlotState::Prepared)
      return false;
    slots_[id].reset();
    states_[id] = SlotState::Free;
    return true;
  }

  // CONTROL THREAD ONLY. Reclaim at most max_count retired plans. Destructors
  // execute here, never in the callback. Returns count reclaimed.
  std::size_t reclaim(std::size_t max_count = SlotCount) noexcept {
    std::size_t n = 0;
    SlotId id{};
    while (n < max_count && retired_.try_pop(id)) {
      if (valid(id) && states_[id] == SlotState::Published && slots_[id]) {
        slots_[id].reset();
        states_[id] = SlotState::Free;
        ++n;
      } else {
        protocol_faults_.fetch_add(1, std::memory_order_relaxed);
      }
    }
    return n;
  }

  // AUDIO THREAD ONLY, called once at a block boundary. If an old plan is
  // awaiting retirement, it must transfer before adopting another. Failure is
  // bounded: retain one pending old ID and keep rendering current plan.
  void adopt_at_block_boundary() noexcept {
    if (pending_retire_ != kInvalid) {
      if (!retired_.try_push(pending_retire_)) return;
      pending_retire_ = kInvalid;
    }

    SlotId next{};
    if (!publish_.try_pop(next)) return;
    if (!valid(next) || !slots_[next]) {
      // Invalid queue data is an internal invariant violation. Do not dereference.
      protocol_faults_.fetch_add(1, std::memory_order_relaxed);
      return;
    }

    const SlotId previous = active_slot_;
    active_slot_ = next;
    active_ = slots_[next].get();
    if (previous != kInvalid) pending_retire_ = previous;
  }

  // AUDIO THREAD ONLY. Active plan state is mutated only by this call.
  void process(std::span<const float> input, std::span<float> output,
               std::uint64_t frame_time) noexcept {
    adopt_at_block_boundary();
    if (active_ == nullptr) {
      const auto n = input.size() < output.size() ? input.size() : output.size();
      for (std::size_t i = 0; i < n; ++i) output[i] = input[i];
      for (std::size_t i = n; i < output.size(); ++i) output[i] = 0.0F;
      return;
    }
    active_->process(input, output, frame_time);
  }

  // CONTROL THREAD ONLY after backend join_and_quiesce() proves no callback is
  // executing and no future callback can start. All queue/slot ownership then
  // returns to control; clear exactly once and reset local audio state.
  void shutdown_after_quiescence() noexcept {
    active_ = nullptr;
    active_slot_ = kInvalid;
    pending_retire_ = kInvalid;
    for (std::size_t i = 0; i < SlotCount; ++i) {
      slots_[i].reset();
      states_[i] = SlotState::Free;
    }
    SlotId discarded{};
    while (publish_.try_pop(discarded)) {}
    while (retired_.try_pop(discarded)) {}
  }

  [[nodiscard]] std::uint32_t protocol_faults() const noexcept {
    return protocol_faults_.load(std::memory_order_relaxed);
  }

 private:
  enum class SlotState : std::uint8_t { Free, Reserved, Prepared, Published };

  [[nodiscard]] static constexpr bool valid(SlotId id) noexcept {
    return id != kInvalid && static_cast<std::size_t>(id) < SlotCount;
  }

  std::array<std::unique_ptr<RenderPlan>, SlotCount> slots_{};
  // Control-thread-only lifecycle bookkeeping. Published covers queued, active,
  // and retired-in-flight ownership; only the retirement transfer frees a slot.
  std::array<SlotState, SlotCount> states_{};
  SpscQueue<SlotId, SlotCount> publish_{};
  SpscQueue<SlotId, SlotCount> retired_{};

  // Audio-thread-owned fields. Read by control only after quiescence.
  RenderPlan* active_{nullptr};
  SlotId active_slot_{kInvalid};
  SlotId pending_retire_{kInvalid};
  std::atomic<std::uint32_t> protocol_faults_{0};
};

}  // namespace voice_rt
