#include "voice_rt/audio_engine.hpp"
#include "voice_rt/parameter_store.hpp"
#include "voice_rt/plan_lifecycle.hpp"
#include "voice_rt/spsc_queue.hpp"

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <limits>
#include <span>
#include <thread>
#include <vector>

namespace {
int failures = 0;
#define CHECK(expr) do { if (!(expr)) { \
  std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << ": " #expr "\n"; \
  ++failures; } } while (false)

class ConstantPlan final : public voice_rt::RenderPlan {
 public:
  ConstantPlan(std::uint64_t generation, float value,
               std::atomic<std::uint32_t>& destroyed) noexcept
      : generation_(generation), value_(value), destroyed_(destroyed) {}
  ~ConstantPlan() override { destroyed_.fetch_add(1, std::memory_order_relaxed); }
  bool prepare(std::uint32_t rate, std::uint32_t max_frames) noexcept override {
    return rate == 48000 && max_frames > 0;
  }
  void process(std::span<const float> input, std::span<float> output,
               std::uint64_t) noexcept override {
    const auto n = input.size() < output.size() ? input.size() : output.size();
    for (std::size_t i=0;i<n;++i) output[i] = input[i] + value_;
    for (std::size_t i=n;i<output.size();++i) output[i] = 0.0F;
  }
  std::uint64_t generation() const noexcept override { return generation_; }
 private:
  std::uint64_t generation_;
  float value_;
  std::atomic<std::uint32_t>& destroyed_;
};

class SpanAuditPlan final : public voice_rt::RenderPlan {
 public:
  std::size_t seen_input{};
  std::size_t seen_output{};
  bool prepare(std::uint32_t rate, std::uint32_t max_frames) noexcept override {
    return rate == 48000 && max_frames >= 3;
  }
  void process(std::span<const float> input, std::span<float> output,
               std::uint64_t) noexcept override {
    seen_input = input.size();
    seen_output = output.size();
    const auto n = input.size() < output.size() ? input.size() : output.size();
    for (std::size_t i = 0; i < n; ++i) output[i] = input[i] + 1.0F;
    for (std::size_t i = n; i < output.size(); ++i) output[i] = -99.0F;
  }
  std::uint64_t generation() const noexcept override { return 77; }
};

void test_audio_engine_bounds_and_monitor_routing() {
  voice_rt::PlanLifecycle<4> life;
  auto slot = life.reserve_slot(); CHECK(slot != life.kInvalid);
  std::unique_ptr<voice_rt::RenderPlan> plan = std::make_unique<SpanAuditPlan>();
  auto* audit = static_cast<SpanAuditPlan*>(plan.get());
  CHECK(life.install(slot, plan, 48000, 128));
  CHECK(life.publish(slot));
  voice_rt::AudioEngine<4> engine(life);

  std::array<float, 3> input{1.0F, 2.0F, 3.0F};
  std::array<float, 5> mic_out{9.0F, 9.0F, 9.0F, 9.0F, 9.0F};
  std::array<float, 8> monitor{};
  voice_rt::AudioBlockView block{input, mic_out, monitor, 120};
  engine.process(block);
  CHECK(audit->seen_input == 3);
  CHECK(audit->seen_output == 3); // spare output capacity is not passed to the plan
  CHECK(mic_out[0] == 2.0F && mic_out[1] == 3.0F && mic_out[2] == 4.0F);
  CHECK(mic_out[3] == 0.0F && mic_out[4] == 0.0F); // no stale tail samples
  CHECK(monitor[0] == 2.0F && monitor[1] == 2.0F);
  CHECK(monitor[2] == 3.0F && monitor[3] == 3.0F);
  CHECK(monitor[4] == 4.0F && monitor[5] == 4.0F);
  CHECK(monitor[6] == 0.0F && monitor[7] == 0.0F);

  // Invalid output capacity must silence every supplied output, including the
  // monitor, rather than leaving a previous callback's samples in a sink.
  std::array<float, 2> short_mic{7.0F, 7.0F};
  std::array<float, 6> stale_monitor{8.0F, 8.0F, 8.0F, 8.0F, 8.0F, 8.0F};
  voice_rt::AudioBlockView malformed{input, short_mic, stale_monitor, 123};
  engine.process(malformed);
  CHECK(short_mic[0] == 0.0F && short_mic[1] == 0.0F);
  for (float sample : stale_monitor) CHECK(sample == 0.0F);
  CHECK(engine.malformed_blocks() == 1);
  life.shutdown_after_quiescence();
}

void test_spsc_capacity_and_fifo() {
  voice_rt::SpscQueue<std::uint32_t, 4> q;
  CHECK(q.approximate_size() == 0);
  CHECK(q.try_push(10)); CHECK(q.try_push(11)); CHECK(q.try_push(12)); CHECK(q.try_push(13));
  CHECK(!q.try_push(14));
  std::uint32_t value{};
  for (std::uint32_t expected=10; expected<14; ++expected) {
    CHECK(q.try_pop(value)); CHECK(value == expected);
  }
  CHECK(!q.try_pop(value));
}

void test_spsc_concurrent_order() {
  constexpr std::uint32_t count = 1'000'000;
  voice_rt::SpscQueue<std::uint32_t, 1024> q;
  std::atomic<bool> producer_done{false};
  std::atomic<bool> ok{true};
  std::thread producer([&] {
    for (std::uint32_t i=0;i<count;) {
      if (q.try_push(i)) ++i;
    }
    producer_done.store(true, std::memory_order_release);
  });
  std::thread consumer([&] {
    std::uint32_t expected=0, value{};
    while (expected<count) {
      if (q.try_pop(value)) {
        if (value != expected) ok.store(false, std::memory_order_relaxed);
        ++expected;
      } else if (producer_done.load(std::memory_order_acquire) &&
                 q.approximate_size()==0) break;
    }
    if (expected != count) ok.store(false, std::memory_order_relaxed);
  });
  producer.join(); consumer.join();
  CHECK(ok.load());
  CHECK(q.approximate_size()==0);
}

void test_parameter_store() {
  voice_rt::ParameterStore<4> p;
  const auto h = p.allocate(0.25F);
  CHECK(h != voice_rt::ParameterStore<4>::kInvalid);
  CHECK(std::fabs(p.read(h)-0.25F)<1e-6F);
  CHECK(p.publish(h, 0.75F));
  CHECK(std::fabs(p.read(h)-0.75F)<1e-6F);
  CHECK(!p.publish(h, std::nanf("")));
  CHECK(!p.publish(h, std::numeric_limits<float>::infinity()));
  CHECK(p.release(h));
  CHECK(!p.publish(h, 0.1F));
  CHECK(p.allocate(0.5F)==h);
  for (int i=0;i<3;++i) CHECK(p.allocate(0.0F)!=voice_rt::ParameterStore<4>::kInvalid);
  CHECK(p.allocate(0.0F)==voice_rt::ParameterStore<4>::kInvalid);
}

void test_plan_publish_adopt_retire() {
  voice_rt::PlanLifecycle<4> life;
  std::atomic<std::uint32_t> destroyed{0};
  std::array<float,4> input{1,2,3,4}, output{};
  auto slot1=life.reserve_slot(); CHECK(slot1!=life.kInvalid);
  std::unique_ptr<voice_rt::RenderPlan> one=std::make_unique<ConstantPlan>(1,10,destroyed);
  CHECK(life.install(slot1,one,48000,128)); CHECK(!one); CHECK(life.publish(slot1));
  life.process(input,output,0);
  CHECK(output[0]==11 && output[3]==14);
  CHECK(destroyed.load()==0);

  auto slot2=life.reserve_slot(); CHECK(slot2!=life.kInvalid);
  std::unique_ptr<voice_rt::RenderPlan> two=std::make_unique<ConstantPlan>(2,20,destroyed);
  CHECK(life.install(slot2,two,48000,128)); CHECK(life.publish(slot2));
  life.process(input,output,4); // adopts generation 2; generation 1 pending retirement
  CHECK(output[0]==21);
  CHECK(destroyed.load()==0); // audio must not destroy old plan
  life.process(input,output,8); // transfers retired ID only
  CHECK(destroyed.load()==0);
  CHECK(life.reclaim()==1); // control thread destroys generation 1
  CHECK(destroyed.load()==1);
  life.process(input,output,12);
  CHECK(output[0]==21);
  life.shutdown_after_quiescence(); // destroys active plan on control
  CHECK(destroyed.load()==2);
}

void test_publish_saturation_cancel_and_shutdown() {
  voice_rt::PlanLifecycle<4> life;
  std::atomic<std::uint32_t> destroyed{0};
  std::array<voice_rt::PlanLifecycle<4>::SlotId,4> ids{};
  for (std::uint64_t i=0;i<4;++i) {
    ids[i]=life.reserve_slot(); CHECK(ids[i]!=life.kInvalid);
    std::unique_ptr<voice_rt::RenderPlan> p=std::make_unique<ConstantPlan>(i,0,destroyed);
    CHECK(life.install(ids[i],p,48000,128)); CHECK(life.publish(ids[i]));
  }
  CHECK(life.reserve_slot()==life.kInvalid); // fixed slot cap
  // With four slots, publish queue capacity four is exactly reachable.
  auto extra=std::make_unique<ConstantPlan>(9,0,destroyed);
  auto extra_slot=life.reserve_slot(); CHECK(extra_slot==life.kInvalid);
  CHECK(destroyed.load()==0);
  life.shutdown_after_quiescence();
  CHECK(destroyed.load()==4); // queued-but-never-adopted plans reclaimed once
}

void test_prepare_failure_returns_to_control() {
  class FailedPlan final : public voice_rt::RenderPlan {
   public:
    bool prepare(std::uint32_t, std::uint32_t) noexcept override { return false; }
    void process(std::span<const float>,std::span<float>,std::uint64_t) noexcept override {}
    std::uint64_t generation() const noexcept override { return 0; }
  };
  voice_rt::PlanLifecycle<4> life;
  auto slot=life.reserve_slot(); CHECK(slot!=life.kInvalid);
  std::unique_ptr<voice_rt::RenderPlan> p=std::make_unique<FailedPlan>();
  CHECK(!life.install(slot,p,48000,128));
  CHECK(p); // ownership remains with caller on failed prepare
  CHECK(life.cancel_unpublished(slot));
  p.reset();
  life.shutdown_after_quiescence();
}

void test_lifecycle_concurrent_stress() {
  constexpr std::uint32_t plans_to_publish=10'000;
  voice_rt::PlanLifecycle<4> life;
  std::atomic<std::uint32_t> destroyed{0};
  std::atomic<bool> producer_done{false};
  std::atomic<bool> audio_failed{false};
  std::thread audio([&] {
    std::array<float,16> in{},out{};
    std::uint64_t frame=0;
    while (!producer_done.load(std::memory_order_acquire)) {
      life.process(in,out,frame);
      frame+=in.size();
      // This is test-harness pacing outside the callback implementation.
      std::this_thread::yield();
      if (life.protocol_faults()!=0) audio_failed.store(true);
      // End only after the producer is done and all published plans have had
      // enough block boundaries to be adopted/retired; control then signals stop.
      if (producer_done.load(std::memory_order_acquire) && frame > 1'000'000) break;
    }
  });
  for (std::uint32_t i=0;i<plans_to_publish;++i) {
    auto id=life.reserve_slot();
    if (id==life.kInvalid) { life.reclaim(); --i; std::this_thread::yield(); continue; }
    std::unique_ptr<voice_rt::RenderPlan> p=std::make_unique<ConstantPlan>(i,0,destroyed);
    if (!life.install(id,p,48000,16)) { CHECK(false); CHECK(life.cancel_unpublished(id)); continue; }
    if (!life.publish(id)) { CHECK(life.cancel_unpublished(id)); --i; std::this_thread::yield(); continue; }
    life.reclaim();
  }
  producer_done.store(true,std::memory_order_release);
  audio.join();
  life.reclaim();
  CHECK(!audio_failed.load());
  CHECK(life.protocol_faults()==0);
  life.shutdown_after_quiescence();
  CHECK(destroyed.load()==plans_to_publish);
}

}  // namespace

int main() {
  test_audio_engine_bounds_and_monitor_routing();
  test_spsc_capacity_and_fifo();
  test_spsc_concurrent_order();
  test_parameter_store();
  test_plan_publish_adopt_retire();
  test_publish_saturation_cancel_and_shutdown();
  test_prepare_failure_returns_to_control();
  test_lifecycle_concurrent_stress();
  if (failures != 0) {
    std::cerr << failures << " test assertion(s) failed\n";
    return EXIT_FAILURE;
  }
  std::cout << "PASS: portable real-time foundation tests\n";
  std::cout << "  callback span bounds, output tail clearing, malformed-block silence, monitor duplication\n";
  std::cout << "  SPSC exact capacity/FIFO and concurrent 1,000,000-item order\n";
  std::cout << "  parameter latest-value, finite validation, and capacity\n";
  std::cout << "  plan publish/adopt/retire/reclaim, cancellation, and quiescent shutdown\n";
  std::cout << "  10,000-plan concurrent lifecycle stress; exact-once destruction\n";
  std::cout << "These tests do not validate Windows devices, audio timing, or latency.\n";
  return EXIT_SUCCESS;
}
