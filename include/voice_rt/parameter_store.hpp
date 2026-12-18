#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace voice_rt {

// Fixed latest-value store. Exactly one control-side writer is required;
// audio is the reader. Slot lifetime is the lifetime of this store. Values are
// independent scalar targets, so relaxed ordering is sufficient.
template <std::size_t Count>
class ParameterStore final {
  static_assert(Count > 0);
  static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
                "Supported targets require lock-free 32-bit atomics");

 public:
  using Handle = std::uint16_t;
  static constexpr Handle kInvalid = static_cast<Handle>(0xffffU);
  static_assert(Count < kInvalid);

  ParameterStore() noexcept {
    for (auto& slot : values_) slot.store(std::bit_cast<std::uint32_t>(0.0F),
                                          std::memory_order_relaxed);
  }

  // Control thread only. Fixed allocation-free first-fit handle assignment.
  [[nodiscard]] Handle allocate(float initial) noexcept {
    if (!std::isfinite(initial)) return kInvalid;
    for (std::size_t i = 0; i < Count; ++i) {
      if (!used_[i]) {
        used_[i] = true;
        values_[i].store(std::bit_cast<std::uint32_t>(initial),
                         std::memory_order_relaxed);
        return static_cast<Handle>(i);
      }
    }
    return kInvalid;
  }

  // Control thread only. The caller must release a handle only after every
  // RenderPlan that references it has been reclaimed.
  [[nodiscard]] bool release(Handle h) noexcept {
    if (!valid_index(h) || !used_[h]) return false;
    used_[h] = false;
    return true;
  }

  // Control thread only. Latest value wins; reject NaN/Inf before publishing.
  [[nodiscard]] bool publish(Handle h, float value) noexcept {
    if (!valid_index(h) || !used_[h] || !std::isfinite(value)) return false;
    values_[h].store(std::bit_cast<std::uint32_t>(value),
                     std::memory_order_relaxed);
    return true;
  }

  // Audio thread only for a handle referenced by its active plan.
  [[nodiscard]] float read(Handle h) const noexcept {
    if (!valid_index(h)) return 0.0F;
    return std::bit_cast<float>(values_[h].load(std::memory_order_relaxed));
  }

 private:
  [[nodiscard]] static constexpr bool valid_index(Handle h) noexcept {
    return h != kInvalid && static_cast<std::size_t>(h) < Count;
  }

  std::array<std::atomic<std::uint32_t>, Count> values_{};
  // Deliberately non-atomic: accessed only by serialized control thread.
  std::array<bool, Count> used_{};
};

}  // namespace voice_rt
