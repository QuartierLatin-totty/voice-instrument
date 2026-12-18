#pragma once

#include <cstdint>
#include <span>

namespace voice_rt {

enum class BackendCode : std::uint8_t {
  Ok, DeviceUnavailable, UnsupportedFormat, Busy, Invalidated, InternalError
};
enum class ShareMode : std::uint8_t { Shared, Exclusive, Asio };
enum class SampleFormat : std::uint8_t { Float32, Int16, Int24, Int32 };

struct DeviceId { std::uint64_t value{}; };
struct StreamRequest {
  DeviceId capture{};
  DeviceId processed_mic_render{};
  DeviceId monitor_render{}; // value 0 means disabled
  std::uint32_t preferred_rate{48000};
  std::uint32_t preferred_period_frames{128};
  std::uint8_t capture_channels{1};
  std::uint8_t render_channels{2};
  ShareMode mode{ShareMode::Shared};
};
struct NegotiatedStream {
  std::uint32_t capture_rate{};
  std::uint32_t processed_render_rate{};
  std::uint32_t monitor_render_rate{};
  std::uint32_t capture_period_frames{};
  std::uint32_t render_period_frames{};
  std::uint8_t capture_channels{};
  std::uint8_t processed_render_channels{};
  std::uint8_t monitor_render_channels{};
  SampleFormat capture_format{SampleFormat::Float32};
  SampleFormat render_format{SampleFormat::Float32};
  bool capture_and_render_share_clock{false};
};

// Backend interface contract only; Phase 0 Windows implementation is not
// supplied by this portable foundation. Methods other than process_callback()
// are called on the control/backend service side as documented by an adapter.
struct AudioBlockView {
  std::span<const float> mono_capture{};
  std::span<float> processed_mic_mono{};
  std::span<float> monitor_stereo_interleaved{};
  std::uint64_t first_frame{};
};

class IAudioBackend {
 public:
  virtual ~IAudioBackend() = default;
  virtual BackendCode enumerate_devices() = 0;
  virtual BackendCode open(const StreamRequest&, NegotiatedStream&) = 0;
  virtual BackendCode start() = 0;
  virtual void request_stop() noexcept = 0;
  // Must return only after the adapter guarantees no callback is executing or
  // can start; only then may the control thread destroy engine/plan memory.
  virtual void join_and_quiesce() = 0;
  virtual BackendCode recover() = 0;
};

using AudioProcessFn = void (*)(void* context, AudioBlockView block) noexcept;

}  // namespace voice_rt
