#pragma once

#include "voice_rt/audio_backend.hpp"
#include "voice_rt/plan_lifecycle.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <span>

namespace voice_rt {

// Minimal callback-facing adapter. The backend guarantees all spans point to
// preallocated valid buffers for the duration of the call and frames <= prepared
// maximum. This class does not own or start the backend.
template <std::size_t PlanSlots = 4>
class AudioEngine final {
 public:
  explicit AudioEngine(PlanLifecycle<PlanSlots>& plans) noexcept : plans_(plans) {}
  AudioEngine(const AudioEngine&) = delete;
  AudioEngine& operator=(const AudioEngine&) = delete;

  void process(AudioBlockView block) noexcept {
    const auto frames = block.mono_capture.size();
    if (block.processed_mic_mono.size() < frames) {
      zero(block.processed_mic_mono);
      zero(block.monitor_stereo_interleaved);
      malformed_blocks_.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    // The plan receives exactly the valid frame count, never spare capacity.
    // Clear any larger backend-provided tail so stale samples cannot escape.
    plans_.process(block.mono_capture,
                   block.processed_mic_mono.first(frames), block.first_frame);
    for (std::size_t i = frames; i < block.processed_mic_mono.size(); ++i)
      block.processed_mic_mono[i] = 0.0F;
    // Phase 0 routing contract: optional monitor is a bounded duplicate of the
    // processed mono signal into stereo interleaved. No gain DSP or resampling.
    if (!block.monitor_stereo_interleaved.empty()) {
      const auto available_frames = block.monitor_stereo_interleaved.size() / 2U;
      const auto n = std::min(frames, available_frames);
      for (std::size_t i = 0; i < n; ++i) {
        const float sample = block.processed_mic_mono[i];
        block.monitor_stereo_interleaved[2U * i] = sample;
        block.monitor_stereo_interleaved[2U * i + 1U] = sample;
      }
      for (std::size_t i = 2U * n; i < block.monitor_stereo_interleaved.size(); ++i)
        block.monitor_stereo_interleaved[i] = 0.0F;
      if (n != frames) malformed_blocks_.fetch_add(1, std::memory_order_relaxed);
    }
    frames_processed_.fetch_add(static_cast<std::uint32_t>(frames),
                                std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint32_t malformed_blocks() const noexcept {
    return malformed_blocks_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::uint32_t frames_processed_modulo() const noexcept {
    return frames_processed_.load(std::memory_order_relaxed);
  }

 private:
  static void zero(std::span<float> out) noexcept {
    for (float& x : out) x = 0.0F;
  }
  PlanLifecycle<PlanSlots>& plans_;
  std::atomic<std::uint32_t> malformed_blocks_{0};
  std::atomic<std::uint32_t> frames_processed_{0};
};

}  // namespace voice_rt
