#pragma once

#include "quietcool/core/confirmation_core.h"
#include "support/test.h"

#include <algorithm>
#include <array>
#include <optional>
#include <variant>
#include <vector>

namespace quietcool::test {

// One fan, its wall switch and one or more controllers with the same sender ID
// on one channel (#69). Timing follows the field logs in #50: bursts of three
// frames 102 ms apart, and a fan reply about 0.4 s after a query or command.
// The model adds only the usual half-duplex limits: overlapping frames are lost
// and a transmitter hears nothing. The fan always reports its real state.
class SharedEther final {
 public:
  struct Config final {
    std::size_t controllers{2};
    std::uint8_t fan_state{0x90};
    // Marker bits of every fan reply: 0x80 two-speed, 0xC0 three-speed.
    std::uint8_t reply_marker{0x80};
    std::uint32_t seed{1};
    MonotonicMs heartbeat_ms{0};
    // Chance that a receiver misses a whole burst.
    std::uint32_t loss_percent{0};
    // False: too far apart, though both hear the fan and the switch.
    bool controllers_hear_each_other{true};
    MonotonicMs press_delay_ms{4400};
  };
  struct Controller final {
    explicit Controller(std::uint32_t seed) : core(CoreConfig{seed}) {}
    ConfirmationCore core;
    std::optional<TxToken> live;
    MonotonicMs next_poll_ms{0};
    MonotonicMs next_heartbeat_ms{0};
    MonotonicMs tx_start_ms{0};
    MonotonicMs tx_end_ms{0};
    MonotonicMs known_ms{0};
    MonotonicMs known_since_ms{0};
    std::uint64_t revision{0};
    bool known{false};
  };

  explicit SharedEther(const Config& config)
      : config_(config), random_(config.seed * 2654435761U + 1U),
        fan_(config.fan_state) {
    RestorableState restored;
    restored.sender = SenderId::from_be_u32(0xCB004739U).value();
    for (std::size_t i = 0; i < config.controllers; ++i) {
      controllers_.emplace_back(random());
      controllers_[i].core.restore(restored, 0);
      controllers_[i].next_poll_ms = random() % 20U;
      controllers_[i].next_heartbeat_ms = heartbeat_delay();
    }
  }

  // A person at the switch: the wake, and the command later if there is one.
  void use_switch(MonotonicMs at_ms, std::optional<std::uint8_t> command) {
    send(at_ms, kSwitch, 0x66);
    if (command) send(at_ms + config_.press_delay_ms, kSwitch, *command);
  }

  // Home Assistant commands one controller now.
  void command(std::size_t i, FanState state) {
    apply(i, controllers_[i].core.request_state(state, now_ms_));
  }

  void run_until(MonotonicMs end_ms) {
    while (true) {
      MonotonicMs next = end_ms;
      for (const auto& c : controllers_) {
        next = std::min(next, c.next_poll_ms);
        if (c.live) next = std::min(next, c.tx_end_ms);
      }
      for (const auto& f : frames_)
        if (!f.done) next = std::min(next, f.end_ms);
      if (next >= end_ms) break;
      now_ms_ = next;
      for (std::size_t i = 0; i < frames_.size(); ++i)
        if (!frames_[i].done && frames_[i].end_ms == now_ms_) deliver(i);
      for (std::size_t i = 0; i < controllers_.size(); ++i) step(i);
      frames_.erase(std::remove_if(frames_.begin(), frames_.end(),
                                   [&](const Frame& f) {
                                     return f.done && f.end_ms + 400U < now_ms_;
                                   }),
                    frames_.end());
    }
    now_ms_ = end_ms;
    for (auto& c : controllers_) {
      if (c.known) c.known_ms += now_ms_ - c.known_since_ms;
      c.known_since_ms = now_ms_;
    }
  }

  ConfirmationCore& core(std::size_t i = 0) { return controllers_[i].core; }
  CoreSnapshot snapshot(std::size_t i = 0) const {
    return controllers_[i].core.snapshot(now_ms_);
  }
  MonotonicMs unknown_ms(std::size_t i = 0) const {
    return now_ms_ - controllers_[i].known_ms;
  }
  bool known(std::size_t i = 0) const { return controllers_[i].known; }
  // Start times of all query bursts, from every controller.
  const std::vector<MonotonicMs>& queries() const { return queries_; }
  std::size_t false_states() const { return false_states_; }

 private:
  static constexpr std::size_t kFan = 100, kSwitch = 101;
  static constexpr MonotonicMs kPeriodMs = 102, kAirtimeMs = 57;
  struct Frame final {
    MonotonicMs start_ms, end_ms;
    std::size_t source;
    std::uint8_t state;
    std::uint32_t missed_by;  // one bit per controller
    bool done;
  };

  std::uint32_t random() {
    random_ = random_ * 1664525U + 1013904223U;
    return random_ >> 8U;
  }
  MonotonicMs heartbeat_delay() {
    if (config_.heartbeat_ms == 0) return ~MonotonicMs{0};
    return now_ms_ + config_.heartbeat_ms * (90U + random() % 21U) / 100U;
  }
  void send(MonotonicMs at_ms, std::size_t source, std::uint8_t state) {
    std::uint32_t missed_by = 0;
    for (std::size_t i = 0; i < controllers_.size(); ++i)
      if (random() % 100U < config_.loss_percent) missed_by |= 1U << i;
    for (MonotonicMs n = 0; n < 3; ++n)
      frames_.push_back({at_ms + n * kPeriodMs, at_ms + n * kPeriodMs + kAirtimeMs,
                         source, state, missed_by, false});
  }

  void deliver(std::size_t index) {
    frames_[index].done = true;
    const auto frame = frames_[index];
    for (const auto& other : frames_)
      if (other.source != frame.source && other.start_ms < frame.end_ms &&
          other.end_ms > frame.start_ms)
        return;
    const FrameBytes bytes{{0xCB, 0x00, 0x47, 0x39, frame.state, frame.state}};
    for (std::size_t i = 0; i < controllers_.size(); ++i) {
      auto& c = controllers_[i];
      const bool deaf = c.tx_start_ms < frame.end_ms && c.tx_end_ms > frame.start_ms;
      const bool hidden = frame.source < controllers_.size() &&
                          !config_.controllers_hear_each_other;
      if (frame.source == i || deaf || hidden || (frame.missed_by >> i & 1U))
        continue;
      apply(i, c.core.on_frame(ByteView(bytes.bytes), now_ms_));
    }
    if (frame.source == kFan) return;
    if (now_ms_ - fan_heard_ms_ > 300U || fan_heard_ms_ == 0) {
      if (frame.state != 0x66) fan_ = frame.state;
      send(now_ms_ + 350U + random() % 100U, kFan,
           static_cast<std::uint8_t>((fan_ & 0x3FU) | config_.reply_marker));
    }
    fan_heard_ms_ = now_ms_;
  }

  void step(std::size_t i) {
    auto& c = controllers_[i];
    if (c.live && now_ms_ >= c.tx_end_ms) {
      const auto token = *c.live;
      c.live.reset();
      apply(i, c.core.on_tx_complete(token, now_ms_));
    }
    if (now_ms_ >= c.next_heartbeat_ms) {
      apply(i, c.core.request_heartbeat(now_ms_, config_.heartbeat_ms));
      c.next_heartbeat_ms = heartbeat_delay();
    }
    if (now_ms_ < c.next_poll_ms) return;
    apply(i, c.core.poll(now_ms_));
    // Nothing is due in Idle, so poll it less often to save time.
    const bool idle = c.core.snapshot(now_ms_).state == CoordinatorState::Idle;
    c.next_poll_ms = now_ms_ + (idle ? 400U : 15U) + random() % 5U;
  }

  void apply(std::size_t i, const CoreEffects& effects) {
    auto& c = controllers_[i];
    for (std::size_t n = 0; n < effects.size(); ++n) {
      const auto* tx = std::get_if<RequestTxBurst>(&effects[n]);
      if (!tx) continue;
      c.live = tx->request.token;
      c.tx_start_ms = now_ms_;
      c.tx_end_ms = now_ms_ + 2U * kPeriodMs + kAirtimeMs;
      const auto state = tx->request.payload.bytes[4];
      if (state == 0x66) queries_.push_back(now_ms_);
      send(now_ms_, i, state);
      c.core.on_tx_started(*c.live, now_ms_);
    }
    if (c.core.authority_revision() == c.revision) return;
    c.revision = c.core.authority_revision();
    const auto authority = c.core.snapshot(now_ms_).authority;
    const auto* confirmed = std::get_if<ConfirmedStateAuthority>(&authority.state);
    if (confirmed && !confirmed->state.semantically_equals(
                         FanState::observed(fan_).value()))
      ++false_states_;
    if (c.known) c.known_ms += now_ms_ - c.known_since_ms;
    c.known = confirmed != nullptr;
    c.known_since_ms = now_ms_;
  }

  Config config_;
  std::uint32_t random_;
  std::uint8_t fan_;
  MonotonicMs fan_heard_ms_{0};
  MonotonicMs now_ms_{0};
  std::vector<Controller> controllers_;
  std::vector<Frame> frames_;
  std::vector<MonotonicMs> queries_;
  std::size_t false_states_{0};
};

}  // namespace quietcool::test
