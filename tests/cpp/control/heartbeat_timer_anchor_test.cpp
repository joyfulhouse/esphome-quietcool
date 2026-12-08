#include "quietcool/core/confirmation_core.h"
#include "support/test.h"

#include <optional>
#include <variant>

// Issue #41: a periodic heartbeat reply that re-confirms exactly the program
// this controller set must keep the locally anchored countdown. Every other
// path — a different program, OEM traffic since the anchor, expiry — must
// behave exactly as before (no countdown revived or invented).

namespace quietcool {
namespace {

constexpr MonotonicMs kHeartbeatIntervalMs = 300000;
constexpr MonotonicMs kCommandCompleteMs = 400;
constexpr MonotonicMs kHours8Ms = 8U * 60U * 60U * 1000U;
constexpr std::uint8_t kLow8h = 0xD8;

SenderId anchor_sender() { return SenderId::from_be_u32(0xCB004739U).value(); }

FrameBytes anchor_frame(std::uint8_t value) {
  return {{0xCB, 0x00, 0x47, 0x39, value, value}};
}

std::optional<TxRequest> anchor_tx(const CoreEffects& effects) {
  for (std::size_t index = 0; index < effects.size(); ++index)
    if (const auto* request = std::get_if<RequestTxBurst>(&effects[index]))
      return request->request;
  return std::nullopt;
}

void anchor_consensus(ConfirmationCore& core, std::uint8_t value,
                      MonotonicMs first_ms) {
  const auto frame = anchor_frame(value);
  core.on_frame(ByteView(frame.bytes), first_ms);
  core.on_frame(ByteView(frame.bytes),
                first_ms + kMinIndependentCandidateGapMs);
}

void drain_to_idle(ConfirmationCore& core, MonotonicMs from_ms,
                   MonotonicMs to_ms) {
  for (MonotonicMs now = from_ms; now <= to_ms; now += 100) core.poll(now);
  QC_CHECK_EQ(core.snapshot(to_ms).state, CoordinatorState::Idle);
}

// Provisioned core whose own Low/8h command was confirmed by the post-command
// reply, i.e. Timer Remaining is counting down from the command-burst anchor.
ConfirmationCore anchored_core() {
  ConfirmationCore core(CoreConfig{41});
  RestorableState restored;
  restored.sender = anchor_sender();
  core.restore(restored, 0);
  core.request_state(FanState::command(Speed::Low, Duration::Hours8), 0);
  const auto command = anchor_tx(core.poll(0));
  QC_CHECK(command.has_value());
  core.on_tx_started(command->token, 0);
  core.on_tx_complete(command->token, kCommandCompleteMs);
  anchor_consensus(core, kLow8h, 1105);
  const auto timer = core.snapshot(1200).authority.timer;
  QC_CHECK(std::holds_alternative<LocallyAnchoredTimerAuthority>(timer));
  QC_CHECK_EQ(std::get<LocallyAnchoredTimerAuthority>(timer).expiry_ms,
              kCommandCompleteMs + kHours8Ms);
  drain_to_idle(core, 1200, 20000);
  return core;
}

// Runs one heartbeat query at `now_ms` and answers it with `reply`.
CoreSnapshot heartbeat_with_reply(ConfirmationCore& core, MonotonicMs now_ms,
                                  std::uint8_t reply) {
  core.request_heartbeat(now_ms, kHeartbeatIntervalMs);
  const auto query = anchor_tx(core.poll(now_ms));
  QC_CHECK(query.has_value());
  QC_CHECK_EQ(query->reason, TxReason::HeartbeatQuery);
  core.on_tx_started(query->token, now_ms);
  core.on_tx_complete(query->token, now_ms + 400);
  anchor_consensus(core, reply, now_ms + 600);
  const auto snapshot = core.snapshot(now_ms + 700);
  QC_CHECK(std::holds_alternative<ConfirmedStateAuthority>(
      snapshot.authority.state));
  QC_CHECK_EQ(std::get<ConfirmedStateAuthority>(snapshot.authority.state).source,
              EvidenceSource::HeartbeatQueryConsensus);
  drain_to_idle(core, now_ms + 700, now_ms + 20000);
  return snapshot;
}

QC_TEST("heartbeat_timer",
        "matching heartbeat reply keeps the local countdown (issue 41)") {
  auto core = anchored_core();
  const auto before = core.snapshot(20000).authority;
  const auto snapshot = heartbeat_with_reply(core, 420000, kLow8h);
  const auto* local =
      std::get_if<LocallyAnchoredTimerAuthority>(&snapshot.authority.timer);
  QC_CHECK(local != nullptr);
  // Same anchor, same expiry: the heartbeat neither restarts nor extends it.
  QC_CHECK_EQ(local->anchor_ms, kCommandCompleteMs);
  QC_CHECK_EQ(local->expiry_ms, kCommandCompleteMs + kHours8Ms);
  QC_CHECK_EQ(local->duration, Duration::Hours8);
  // The state evidence still advances, so the adapter republishes.
  QC_CHECK(snapshot.authority.revision > before.revision);
}

QC_TEST("heartbeat_timer",
        "repeated matching heartbeats keep the anchor and expiry still fires") {
  auto core = anchored_core();
  for (MonotonicMs at = 420000; at < 2400000; at += 420000) {
    const auto snapshot = heartbeat_with_reply(core, at, kLow8h);
    const auto* local =
        std::get_if<LocallyAnchoredTimerAuthority>(&snapshot.authority.timer);
    QC_CHECK(local != nullptr);
    QC_CHECK_EQ(local->expiry_ms, kCommandCompleteMs + kHours8Ms);
  }
  // The retained anchor still drives the original estimated deadline, which
  // invalidates (never Confirmed OFF) exactly as before.
  const MonotonicMs expiry = kCommandCompleteMs + kHours8Ms;
  core.poll(expiry);
  const auto after = core.snapshot(expiry);
  QC_CHECK(std::holds_alternative<UnknownStateAuthority>(after.authority.state));
  QC_CHECK_EQ(std::get<UnknownStateAuthority>(after.authority.state).reason,
              AuthorityLossReason::EstimatedTimerDeadline);
  QC_CHECK(std::holds_alternative<UnknownTimerAuthority>(after.authority.timer));
}

QC_TEST("heartbeat_timer",
        "heartbeat reporting another timer program drops the countdown") {
  auto core = anchored_core();
  const auto snapshot = heartbeat_with_reply(core, 420000, 0xD4);  // low 4h
  const auto* programmed =
      std::get_if<ProgrammedDurationAuthority>(&snapshot.authority.timer);
  QC_CHECK(programmed != nullptr);
  QC_CHECK_EQ(programmed->duration, Duration::Hours4);
}

QC_TEST("heartbeat_timer",
        "heartbeat reporting another speed drops the countdown") {
  auto core = anchored_core();
  const auto snapshot = heartbeat_with_reply(core, 420000, 0xE8);  // medium 8h
  QC_CHECK(std::holds_alternative<ProgrammedDurationAuthority>(
      snapshot.authority.timer));
}

QC_TEST("heartbeat_timer",
        "heartbeat reporting continuous drops the countdown") {
  auto core = anchored_core();
  const auto snapshot = heartbeat_with_reply(core, 420000, 0xDF);  // low cont.
  const auto* none =
      std::get_if<NoActiveTimerAuthority>(&snapshot.authority.timer);
  QC_CHECK(none != nullptr);
  QC_CHECK(!none->confirmed_off);
}

QC_TEST("heartbeat_timer",
        "OEM wake between anchor and heartbeat never revives the countdown") {
  auto core = anchored_core();
  const auto oem = FrameCodec::encode_query(anchor_sender());
  const MonotonicMs wake = 100000;
  core.on_frame(ByteView(oem.bytes), wake);
  const auto invalidated = core.snapshot(wake);
  QC_CHECK_EQ(invalidated.state, CoordinatorState::OemHoldoff);
  QC_CHECK(std::holds_alternative<UnknownStateAuthority>(
      invalidated.authority.state));
  QC_CHECK(std::holds_alternative<UnknownTimerAuthority>(
      invalidated.authority.timer));

  // Recovery query; the fan reports the very same program.
  core.poll(wake + kOemHoldoffMs);
  core.poll(wake + kOemRecoveryQuietMs);
  const auto query = anchor_tx(core.poll(wake + kOemRecoveryQuietMs));
  QC_CHECK(query.has_value());
  core.on_tx_started(query->token, wake + kOemRecoveryQuietMs);
  core.on_tx_complete(query->token, wake + kOemRecoveryQuietMs + 400);
  anchor_consensus(core, kLow8h, wake + kOemRecoveryQuietMs + 600);
  const auto recovered = core.snapshot(wake + kOemRecoveryQuietMs + 700);
  QC_CHECK_EQ(std::get<ConfirmedStateAuthority>(recovered.authority.state).source,
              EvidenceSource::RecoveryQueryConsensus);
  QC_CHECK(std::holds_alternative<ProgrammedDurationAuthority>(
      recovered.authority.timer));
  drain_to_idle(core, wake + kOemRecoveryQuietMs + 700, wake + 40000);

  // A later matching heartbeat must not resurrect the pre-wake anchor.
  const auto snapshot = heartbeat_with_reply(core, 520000, kLow8h);
  QC_CHECK(std::holds_alternative<ProgrammedDurationAuthority>(
      snapshot.authority.timer));
}

// --- Heartbeat straddling the anchored deadline (PR #52 review) -----------
//
// RX is delivered through on_frame() and the estimated expiry only through
// poll(), so a heartbeat's consensus can complete at or after the anchored
// deadline E either before any poll() has observed E (RxFirst) or after poll()
// already fired the expiry (PollFirst). In every interleaving the original
// deadline must still invalidate authority and drive the bounded
// timer-expiry recovery query; the heartbeat reply must neither re-arm a
// fresh full-duration deadline nor cancel that recovery.

enum class Interleaving : std::uint8_t { RxFirst, PollFirst };

constexpr MonotonicMs kAnchoredExpiryMs = kCommandCompleteMs + kHours8Ms;

struct StraddleResult final {
  CoreSnapshot after_consensus;
  std::optional<TxRequest> recovery_query;
  MonotonicMs recovery_query_ms{0};
};

// Heartbeat whose second (consensus-completing) candidate lands at
// E + consensus_offset; the first candidate is 60 ms earlier.
StraddleResult straddle_expiry(ConfirmationCore& core,
                               std::int64_t consensus_offset,
                               Interleaving order, std::uint8_t reply) {
  const MonotonicMs consensus_ms =
      static_cast<MonotonicMs>(static_cast<std::int64_t>(kAnchoredExpiryMs) +
                               consensus_offset);
  const MonotonicMs first_ms = consensus_ms - kMinIndependentCandidateGapMs;
  const MonotonicMs start_ms = consensus_ms - 660;
  core.request_heartbeat(start_ms, kHeartbeatIntervalMs);
  const auto query = anchor_tx(core.poll(start_ms));
  QC_CHECK(query.has_value());
  QC_CHECK_EQ(query->reason, TxReason::HeartbeatQuery);
  core.on_tx_started(query->token, start_ms);
  core.on_tx_complete(query->token, start_ms + 400);
  const auto frame = anchor_frame(reply);
  core.on_frame(ByteView(frame.bytes), first_ms);
  if (order == Interleaving::PollFirst) {
    // poll() observes the deadline while the heartbeat is still listening.
    core.poll(kAnchoredExpiryMs);
    QC_CHECK(std::holds_alternative<UnknownStateAuthority>(
        core.snapshot(kAnchoredExpiryMs).authority.state));
  } else {
    core.poll(consensus_ms - 1);
  }
  core.on_frame(ByteView(frame.bytes), consensus_ms);
  StraddleResult result{core.snapshot(consensus_ms), std::nullopt, 0};
  for (MonotonicMs now = consensus_ms; now <= consensus_ms + 10000;
       now += 10) {
    if (const auto request = anchor_tx(core.poll(now))) {
      result.recovery_query = request;
      result.recovery_query_ms = now;
      break;
    }
  }
  return result;
}

StraddleResult straddle_expiry(std::int64_t consensus_offset,
                               Interleaving order, std::uint8_t reply) {
  auto core = anchored_core();
  return straddle_expiry(core, consensus_offset, order, reply);
}

void check_original_deadline_recovers(const StraddleResult& result) {
  // The anchored deadline was never replaced by a fresh full-duration one.
  if (const auto* programmed = std::get_if<ProgrammedDurationAuthority>(
          &result.after_consensus.authority.timer))
    QC_CHECK(programmed->observed_ms + kHours8Ms <= kAnchoredExpiryMs);
  // The bounded timer-expiry recovery query still goes out, anchored to the
  // original deadline (it is due within its max age of E).
  QC_CHECK(result.recovery_query.has_value());
  if (!result.recovery_query) return;
  QC_CHECK_EQ(result.recovery_query->reason,
              TxReason::TimerExpiryRecoveryQuery);
  QC_CHECK(result.recovery_query_ms >= kAnchoredExpiryMs);
  QC_CHECK(result.recovery_query_ms <=
           kAnchoredExpiryMs + kTimerExpiryRecoveryMaxAgeMs);
}

QC_TEST("heartbeat_timer",
        "heartbeat consensus 1 ms before the deadline still recovers at it") {
  check_original_deadline_recovers(
      straddle_expiry(-1, Interleaving::RxFirst, kLow8h));
}

QC_TEST("heartbeat_timer",
        "heartbeat consensus at the deadline before poll keeps its recovery") {
  check_original_deadline_recovers(
      straddle_expiry(0, Interleaving::RxFirst, kLow8h));
}

QC_TEST("heartbeat_timer",
        "heartbeat consensus 1 ms after the deadline before poll keeps its recovery") {
  check_original_deadline_recovers(
      straddle_expiry(1, Interleaving::RxFirst, kLow8h));
}

QC_TEST("heartbeat_timer",
        "heartbeat consensus after poll fired the expiry does not cancel recovery") {
  for (const std::int64_t offset : {1, 100, 250}) {
    const auto result =
        straddle_expiry(offset, Interleaving::PollFirst, kLow8h);
    // The straddling reply cannot settle the expiry: authority stays Unknown
    // until the timer-expiry recovery query answers.
    QC_CHECK(std::holds_alternative<UnknownStateAuthority>(
        result.after_consensus.authority.state));
    QC_CHECK_EQ(std::get<UnknownStateAuthority>(
                    result.after_consensus.authority.state).reason,
                AuthorityLossReason::EstimatedTimerDeadline);
    check_original_deadline_recovers(result);
  }
}

QC_TEST("heartbeat_timer",
        "straddling heartbeat then expiry recovery confirms the real state") {
  for (const auto order : {Interleaving::RxFirst, Interleaving::PollFirst}) {
    auto core = anchored_core();
    const auto result = straddle_expiry(core, 1, order, kLow8h);
    QC_CHECK(result.recovery_query.has_value());
    if (!result.recovery_query) continue;
    // The fan's own timer has run out by the time the recovery query asks.
    const MonotonicMs at = result.recovery_query_ms;
    core.on_tx_started(result.recovery_query->token, at);
    core.on_tx_complete(result.recovery_query->token, at + 400);
    anchor_consensus(core, 0xD0, at + 600);
    const auto authority = core.snapshot(at + 700).authority;
    const auto* confirmed =
        std::get_if<ConfirmedStateAuthority>(&authority.state);
    QC_CHECK(confirmed != nullptr);
    if (confirmed == nullptr) continue;
    QC_CHECK_EQ(confirmed->source,
                EvidenceSource::TimerExpiryRecoveryConsensus);
    const auto* none = std::get_if<NoActiveTimerAuthority>(&authority.timer);
    QC_CHECK(none != nullptr && none->confirmed_off);
  }
}

}  // namespace
}  // namespace quietcool
