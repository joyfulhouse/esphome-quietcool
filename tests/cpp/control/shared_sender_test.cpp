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

// #69: each controller's query is the other one's wake.
QC_TEST("shared_sender", "two controllers stop querying each other after one switch use") {
  for (const auto marker : kReplyMarkers) {
    for (std::uint32_t seed = 1; seed <= 4; ++seed) {
      SharedEther ether(setup(2, marker, seed));
      ether.use_switch(1000, 0x94);
      ether.run_until(5 * kMinuteMs);
      QC_CHECK(!ether.queries().empty());
      QC_CHECK(ether.queries().size() <= 8U);
      QC_CHECK(ether.queries().back() < kMinuteMs);
      QC_CHECK_EQ(ether.false_states(), std::size_t{0});
      for (std::size_t i = 0; i < 2; ++i)
        QC_CHECK_EQ(ether.snapshot(i).state, CoordinatorState::Idle);
    }
  }
}

QC_TEST("shared_sender", "heartbeats of two controllers do not restart the loop") {
  for (const auto marker : kReplyMarkers) {
    for (std::uint32_t seed = 1; seed <= 2; ++seed) {
      SharedEther ether(setup(2, marker, seed, 5 * kMinuteMs));
      ether.use_switch(1000, 0x94);
      ether.run_until(20 * kMinuteMs);
      QC_CHECK(ether.queries().size() <= 20U);  // about 180 to 270 without the bound
      QC_CHECK_EQ(ether.false_states(), std::size_t{0});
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

QC_TEST("shared_sender", "wakes alone get two recoveries until someone uses the switch or HA") {
  for (const bool local_command : {false, true}) {
    RecoveryScheduler recovery(5);
    MonotonicMs now = 100000;
    const auto wake_gets_query = [&] {
      recovery.arm_from_oem_wake(now, false);
      const auto due = saturating_add(now, kOemRecoveryQuietMs);
      const bool query = recovery.poll(due).status == RecoveryDueStatus::QueryDue;
      if (query) {
        recovery.note_wake_or_query(due);
        recovery.note_query_started(due);
      }
      recovery.cancel();  // confirming the state does not renew the bound
      now += 40000;
      return query;
    };
    QC_CHECK(wake_gets_query());
    QC_CHECK(wake_gets_query());
    QC_CHECK(!wake_gets_query());
    if (local_command) {
      recovery.note_local_command();
      QC_CHECK(wake_gets_query());
      continue;
    }
    // A reply to that wake proves nothing; the switch's command 4 s later does.
    recovery.arm_from_oem_wake(now, false);
    recovery.arm_from_oem_activity(now + 450);
    QC_CHECK_EQ(recovery.snapshot().phase, RecoveryPhase::Complete);
    recovery.arm_from_oem_activity(now + 4000);
    QC_CHECK_EQ(recovery.poll(now + 4000 + kOemRecoveryQuietMs).status,
                RecoveryDueStatus::QueryDue);
    // A silent cycle still ends.
    QC_CHECK_EQ(recovery.poll(now + 4001 + kOemRecoveryMaxAgeMs).status,
                RecoveryDueStatus::Expired);
  }
}

}  // namespace
}  // namespace quietcool
