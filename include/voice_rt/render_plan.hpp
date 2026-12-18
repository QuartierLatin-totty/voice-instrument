#pragma once

#include <cstdint>
#include <span>

namespace voice_rt {

// Phase 0 placeholder: validates ownership and callback contracts without
// claiming to provide product DSP. Build/prepare/destroy occur on control.
// Once published, process() is the only mutable access and is audio-owned.
class RenderPlan {
 public:
  virtual ~RenderPlan() = default;  // control thread only
  virtual bool prepare(std::uint32_t sample_rate,
                       std::uint32_t max_frames) noexcept = 0;
  virtual void process(std::span<const float> input,
                       std::span<float> output,
                       std::uint64_t frame_time) noexcept = 0;
  [[nodiscard]] virtual std::uint64_t generation() const noexcept = 0;
};

}  // namespace voice_rt
