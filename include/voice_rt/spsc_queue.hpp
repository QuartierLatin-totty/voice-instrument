#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace voice_rt {

// Single-producer/single-consumer only. Capacity is exactly Capacity; unlike
// sentinel-slot rings, monotonic indices allow all physical slots to be used.
// try_push/try_pop are bounded and never wait or allocate.
template <class T, std::size_t Capacity>
class SpscQueue final {
  static_assert(Capacity > 0);
  static_assert((Capacity & (Capacity - 1U)) == 0,
                "Capacity must be a power of two for wrap-safe index masking");
  static_assert(Capacity < (std::uint32_t{1} << 31U),
                "Capacity must be less than half the 32-bit index range");
  static_assert(std::is_trivially_copyable_v<T>,
                "Queue payloads must be trivially copyable fixed-size values");
  static_assert(std::is_default_constructible_v<T> && std::is_copy_assignable_v<T>,
                "Queue payloads must be default constructible and copy assignable");
  static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
                "Supported targets require lock-free 32-bit atomics");

 public:
  SpscQueue() noexcept = default;
  SpscQueue(const SpscQueue&) = delete;
  SpscQueue& operator=(const SpscQueue&) = delete;

  [[nodiscard]] bool try_push(const T& value) noexcept {
    const auto head = head_.load(std::memory_order_relaxed); // producer-owned
    const auto tail = tail_.load(std::memory_order_acquire);
    if (static_cast<std::uint32_t>(head - tail) >= Capacity) return false;
    storage_[head & static_cast<std::uint32_t>(Capacity - 1U)] = value;
    head_.store(head + 1U, std::memory_order_release);
    return true;
  }

  [[nodiscard]] bool try_pop(T& out) noexcept {
    const auto tail = tail_.load(std::memory_order_relaxed); // consumer-owned
    const auto head = head_.load(std::memory_order_acquire);
    if (tail == head) return false;
    out = storage_[tail & static_cast<std::uint32_t>(Capacity - 1U)];
    tail_.store(tail + 1U, std::memory_order_release);
    return true;
  }

  // Diagnostic snapshot only; safe for approximate telemetry, not ownership.
  [[nodiscard]] std::uint32_t approximate_size() const noexcept {
    const auto head = head_.load(std::memory_order_acquire);
    const auto tail = tail_.load(std::memory_order_acquire);
    return static_cast<std::uint32_t>(head - tail);
  }

 private:
  alignas(64) std::atomic<std::uint32_t> head_{0};
  alignas(64) std::atomic<std::uint32_t> tail_{0};
  std::array<T, Capacity> storage_{};
};

}  // namespace voice_rt
