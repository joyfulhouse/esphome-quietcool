#include "support/shared_ether.h"

namespace quietcool {
namespace {

using test::SharedEther;

constexpr MonotonicMs kMinuteMs = 60000;
constexpr std::array<std::uint8_t, 2> kReplyMarkers{{0x80, 0xC0}};

SharedEther::Config setup(std::size_t controllers, std::uint8_t marker,
                          std::uint32_t seed, MonotonicMs heartbeat_ms = 0) {
  SharedEther::Config config;
  config.controllers = controllers;
  config.reply_marker = marker;
  config.seed = seed;
  config.heartbeat_ms = heartbeat_ms;
  return config;
}

// #69: each controller's query is the other one's wake. Out of each other's
// range they still hear the fan answer the other one.
QC_TEST("shared_sender", "two controllers stop querying each other after one switch use") {
  for (const bool hear_each_other : {true, false}) {
    for (const auto marker : kReplyMarkers) {
      for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        auto config = setup(2, marker, seed);
        config.controllers_hear_each_other = hear_each_other;
        SharedEther ether(config);
        ether.use_switch(1000, 0x94);
        ether.run_until(5 * kMinuteMs);
        QC_CHECK(!ether.queries().empty());
        QC_CHECK(ether.queries().size() <= 8U);
        QC_CHECK(ether.queries().back() < 2 * kMinuteMs);
        QC_CHECK_EQ(ether.false_states(), std::size_t{0});
        for (std::size_t i = 0; i < 2; ++i)
          QC_CHECK_EQ(ether.snapshot(i).state, CoordinatorState::Idle);
      }
    }
  }
}

QC_TEST("shared_sender", "heartbeats of two controllers do not restart the loop") {
  for (const bool hear_each_other : {true, false}) {
    for (const auto marker : kReplyMarkers) {
      for (const std::uint8_t command : {0x94, 0x90}) {
        auto config = setup(2, marker, 1, 5 * kMinuteMs);
        config.controllers_hear_each_other = hear_each_other;
        SharedEther ether(config);
        ether.use_switch(1000, command);
        ether.run_until(20 * kMinuteMs);
        QC_CHECK(ether.queries().size() <= 30U);
        QC_CHECK_EQ(ether.false_states(), std::size_t{0});
      }
    }
  }
}

QC_TEST("shared_sender", "one controller still recovers after every switch use") {
  for (const auto marker : kReplyMarkers) {
    SharedEther ether(setup(1, marker, 1));
    // Far enough apart for a full recovery each time, more often than the bound.
    for (MonotonicMs use = 0; use < 5; ++use) {
      ether.use_switch(1000 + use * 40000, use % 2 ? 0x90 : 0x94);
      ether.run_until((use + 1) * 40000);
      QC_CHECK(ether.known());
    }
    QC_CHECK_EQ(ether.queries().size(), marker == 0x80 ? std::size_t{10} : std::size_t{5});
    // The TIME button seven times, 15 s apart, as in the #50 retest.
    for (MonotonicMs use = 0; use < 7; ++use)
      ether.use_switch(200000 + use * 15000, use == 6 ? 0x90 : 0x91);
    ether.run_until(200000 + 6 * 15000 + 35000);
    QC_CHECK(ether.known());
    QC_CHECK_EQ(ether.false_states(), std::size_t{0});
  }
}

QC_TEST("shared_sender", "a press soon after its wake still recovers") {
  for (const auto marker : kReplyMarkers) {
    auto config = setup(1, marker, 1);
    config.press_delay_ms = 1500;
    SharedEther ether(config);
    for (MonotonicMs use = 0; use < 5; ++use) {
      ether.use_switch(1000 + use * 40000, use % 2 ? 0x90 : 0x94);
      ether.run_until((use + 1) * 40000);
      QC_CHECK(ether.known());
    }
  }
}

QC_TEST("shared_sender", "wakes that change nothing get two recoveries in 15 minutes") {
  for (const auto marker : kReplyMarkers) {
    for (const std::uint8_t state : {0x90, 0x94}) {
      auto config = setup(1, marker, 1);
      config.fan_state = state;
      SharedEther ether(config);
      MonotonicMs now = 0;
      const auto known_after_wake = [&](std::optional<std::uint8_t> command = {}) {
        ether.use_switch(now + 1000, command);
        ether.run_until(now += 40000);
        return ether.known();
      };
      QC_CHECK(known_after_wake());
      QC_CHECK(known_after_wake());
      QC_CHECK(!known_after_wake());
      QC_CHECK_EQ(ether.snapshot().state, CoordinatorState::Idle);
      ether.run_until(now += 15 * kMinuteMs);
      QC_CHECK(known_after_wake());
      QC_CHECK(known_after_wake());
      QC_CHECK(!known_after_wake());
      // A press changes the state, so it recovers at once.
      QC_CHECK(known_after_wake(static_cast<std::uint8_t>(state ^ 0x04)));
      QC_CHECK_EQ(ether.false_states(), std::size_t{0});
    }
  }
}

// #68: the query that checks a lone Off report must not use up a recovery.
QC_TEST("shared_sender", "checking a lone Off report does not use up a recovery") {
  RecoveryScheduler recovery(5);
  const auto off = FanState::observed(0x90).value();
  recovery.arm_from_lone_report(off, 1000);
  recovery.cancel();
  recovery.arm_from_lone_report(off, 40000);
  recovery.cancel();
  recovery.arm_from_oem_wake(80000, false);
  QC_CHECK_EQ(recovery.poll(80000 + kOemRecoveryQuietMs).status,
              RecoveryDueStatus::QueryDue);
}

}  // namespace
}  // namespace quietcool
