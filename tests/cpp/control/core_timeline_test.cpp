#include "quietcool/core/confirmation_core.h"
#include "support/recursion_probe.h"
#include "support/test.h"

#include <array>
#include <optional>
#include <variant>

namespace quietcool {
namespace {

SenderId sender() { return SenderId::from_be_u32(0xCB004739U).value(); }
FrameBytes frame(std::uint8_t state) {
  return {{0xCB, 0x00, 0x47, 0x39, state, state}};
}

std::optional<TxRequest> requested_tx(const CoreEffects& effects) {
  for (std::size_t i = 0; i < effects.size(); ++i) {
    if (const auto* value = std::get_if<RequestTxBurst>(&effects[i]))
      return value->request;
  }
  return std::nullopt;
}

std::size_t tx_count(const CoreEffects& effects) {
  std::size_t count = 0;
  for (std::size_t i = 0; i < effects.size(); ++i)
    if (std::holds_alternative<RequestTxBurst>(effects[i])) ++count;
  return count;
}

ConfirmationCore provisioned() {
  ConfirmationCore core(CoreConfig{17});
  RestorableState restored;
  restored.sender = sender();
  core.restore(restored, 0);
  return core;
}

TxRequest lease_and_start(ConfirmationCore& core, MonotonicMs lease_ms,
                          MonotonicMs start_ms) {
  const auto request = requested_tx(core.poll(lease_ms));
  QC_CHECK(request.has_value());
  core.on_tx_started(request->token, start_ms);
  return *request;
}

void consensus(ConfirmationCore& core, std::uint8_t state,
               MonotonicMs first_ms) {
  const auto value = frame(state);
  core.on_frame(ByteView(value.bytes), first_ms);
  core.on_frame(ByteView(value.bytes), first_ms + 60);
}

QC_TEST("control", "provisioned boot emits once and repeated ready is silent") {
  auto core = provisioned();
  QC_CHECK_EQ(core.snapshot(0).state, CoordinatorState::Idle);
  QC_CHECK_EQ(tx_count(core.on_radio_ready(0)), 0U);
  QC_CHECK_EQ(core.snapshot(0).state, CoordinatorState::BootQueryPending);
  const auto query = requested_tx(core.poll(0));
  QC_CHECK(query.has_value());
  QC_CHECK_EQ(query->reason, TxReason::BootQuery);
  QC_CHECK_EQ(query->payload, FrameCodec::encode_query(sender()));
  QC_CHECK_EQ(tx_count(core.on_radio_ready(1)), 0U);
}

QC_TEST("control", "unprovisioned boot and restore are RF silent") {
  ConfirmationCore core(CoreConfig{1});
  RestorableState restored;
  restored.observation_hint = RestoredObservationHint{0x3F,
                                                       SpeedCapability::Three};
  QC_CHECK_EQ(tx_count(core.restore(restored, 0)), 0U);
  QC_CHECK_EQ(tx_count(core.on_radio_ready(1)), 0U);
  QC_CHECK_EQ(core.snapshot(1).state, CoordinatorState::Unprovisioned);
  QC_CHECK_EQ(tx_count(core.request_state(
                  FanState::command(Speed::Low, Duration::Continuous), 2)),
              0U);
}

QC_TEST("REG-D", "unsolicited report confirms with no query") {
  auto core = provisioned();
  core.request_state(FanState::command(Speed::Low, Duration::Continuous), 0);
  const auto command = lease_and_start(core, 0, 0);
  QC_CHECK_EQ(command.reason, TxReason::TransactionCommand);
  core.on_tx_complete(command.token, 400);
  QC_CHECK_EQ(core.snapshot(400).state, CoordinatorState::PostCommandListening);
  test::start_recursion_probe();
  consensus(core, 0xDF, 1105);
  const bool recursive_consensus_path = test::stop_recursion_probe();
  QC_CHECK(!recursive_consensus_path);
  const auto snapshot = core.snapshot(1165);
  QC_CHECK_EQ(snapshot.state, CoordinatorState::ResponseTailQuarantine);
  QC_CHECK_EQ(snapshot.last_transaction_outcome.value(),
              TransactionOutcome::Confirmed);
  QC_CHECK(std::holds_alternative<ConfirmedStateAuthority>(
      snapshot.authority.state));
  QC_CHECK_EQ(std::get<ConfirmedStateAuthority>(snapshot.authority.state).source,
              EvidenceSource::PostCommandConsensus);
  QC_CHECK_EQ(snapshot.logical_command_bursts, 1U);
  QC_CHECK_EQ(snapshot.logical_query_bursts, 0U);
  core.on_frame(ByteView(frame(0xDF).bytes), 1265);
  QC_CHECK_EQ(core.snapshot(1265).state,
              CoordinatorState::ResponseTailQuarantine);
}

QC_TEST("REG-R4-REFRESH", "Refresh at plus 800 is inert and refused") {
  auto core = provisioned();
  core.request_state(FanState::command(Speed::Low, Duration::Continuous), 0);
  const auto command = lease_and_start(core, 0, 0);
  core.on_tx_complete(command.token, 400);
  const auto before = core.snapshot(1199);
  const auto effects = core.request_manual_refresh(1200);
  QC_CHECK_EQ(tx_count(effects), 0U);
  QC_CHECK_EQ(core.snapshot(1200).state, CoordinatorState::PostCommandListening);
  QC_CHECK_EQ(core.snapshot(1200).authority.revision, before.authority.revision);
  QC_CHECK_EQ(core.snapshot(1200).transaction->prior_authority,
              before.transaction->prior_authority);
  consensus(core, 0xDF, 1201);
  QC_CHECK_EQ(core.snapshot(1261).last_transaction_outcome.value(),
              TransactionOutcome::Confirmed);
}

QC_TEST("REG-R4-STALL", "late poll preserves all five OFF refires") {
  auto core = provisioned();
  core.request_state(FanState::command(Speed::Low, Duration::Off), 0);
  const auto command = lease_and_start(core, 0, 0);
  core.on_tx_complete(command.token, 400);
  const auto effects = core.poll(5400);
  QC_CHECK_EQ(tx_count(effects), 0U);
  const auto snapshot = core.snapshot(5400);
  QC_CHECK_EQ(snapshot.state, CoordinatorState::PostCommandTailWait);
  QC_CHECK(snapshot.transaction.has_value());
  QC_CHECK_EQ(snapshot.transaction->remaining_refires, RefireCount(5));
  QC_CHECK(!snapshot.last_transaction_outcome.has_value());
  core.poll(5400);
  QC_CHECK_EQ(core.snapshot(5400).state, CoordinatorState::FallbackQueryPending);
}

QC_TEST("REG-B", "OEM timer separates state and remaining-time authority") {
  auto core = provisioned();
  core.request_manual_refresh(0);
  const auto query = lease_and_start(core, 10, 10);
  core.on_tx_complete(query.token, 400);
  consensus(core, 0xF1, 427);
  const auto authority = core.snapshot(487).authority;
  QC_CHECK(std::holds_alternative<ConfirmedStateAuthority>(authority.state));
  QC_CHECK(std::get<ConfirmedStateAuthority>(authority.state).state.is_on());
  QC_CHECK(std::holds_alternative<ProgrammedDurationAuthority>(authority.timer));
}

QC_TEST("REG-A", "prior-state echo retries instead of yielding") {
  auto core = provisioned();
  core.request_manual_refresh(0);
  const auto query = lease_and_start(core, 10, 10);
  core.on_tx_complete(query.token, 400);
  consensus(core, 0xDF, 427);
  core.poll(2511);
  QC_CHECK_EQ(core.snapshot(2511).state, CoordinatorState::Idle);

  core.request_state(FanState::command(Speed::High, Duration::Continuous), 10000);
  const auto first = lease_and_start(core, 10000, 10000);
  core.on_tx_complete(first.token, 10400);
  consensus(core, 0x9F, 11105);
  auto snapshot = core.snapshot(11165);
  QC_CHECK(!snapshot.last_transaction_outcome.has_value());
  QC_CHECK(snapshot.transaction.has_value());
  QC_CHECK_EQ(snapshot.state, CoordinatorState::ResponseTailQuarantine);
  core.poll(12901);
  const auto second = lease_and_start(core, 12901, 12901);
  core.on_tx_complete(second.token, 13301);
  consensus(core, 0xFF, 14006);
  QC_CHECK_EQ(core.snapshot(14066).last_transaction_outcome.value(),
              TransactionOutcome::Confirmed);
}

QC_TEST("REG-TAIL", "partial old tail cannot seed fallback consensus") {
  auto core = provisioned();
  core.request_state(FanState::command(Speed::Low, Duration::Continuous), 0);
  const auto command = lease_and_start(core, 0, 0);
  core.on_tx_complete(command.token, 400);
  core.on_frame(ByteView(frame(0xDF).bytes), 1105);
  core.on_frame(ByteView(frame(0xDF).bytes), 2899);
  QC_CHECK_EQ(core.snapshot(2899).state, CoordinatorState::PostCommandTailWait);
  core.poll(2901);
  const auto query = lease_and_start(core, 2901, 2901);
  core.on_tx_complete(query.token, 3000);
  core.on_frame(ByteView(frame(0xDF).bytes), 3201);
  QC_CHECK_EQ(core.snapshot(3201).state,
              CoordinatorState::FallbackResponseListening);
  core.on_frame(ByteView(frame(0xDF).bytes), 3261);
  QC_CHECK_EQ(core.snapshot(3261).last_transaction_outcome.value(),
              TransactionOutcome::Confirmed);
}

QC_TEST("REG-C", "repeated OEM traffic keeps bridge silent") {
  auto core = provisioned();
  const auto query = FrameCodec::encode_query(sender());
  for (MonotonicMs now = 0; now <= 11000; now += 1000) {
    QC_CHECK_EQ(tx_count(core.on_frame(ByteView(query.bytes), now)), 0U);
    QC_CHECK_EQ(tx_count(core.poll(now)), 0U);
  }
  QC_CHECK_EQ(tx_count(core.poll(21999)), 0U);
  core.poll(22000);
  QC_CHECK_EQ(core.snapshot(22000).state, CoordinatorState::RecoveryQueryPending);
  QC_CHECK(requested_tx(core.poll(22000)).has_value());
}

QC_TEST("wall_switch", "wake, delayed TIME and SPEED retries restart quiet") {
  auto core = provisioned();
  core.on_frame(ByteView(frame(0x66).bytes), 0);
  consensus(core, 0xE0, 725);
  core.poll(3000);
  for (MonotonicMs now = 4000; now <= 7000; now += 100) {
    QC_CHECK(!requested_tx(core.poll(now)));
    QC_CHECK(!requested_tx(core.request_heartbeat(now, 60000)));
  }
  consensus(core, 0xBC, 7100);
  consensus(core, 0x3C, 7800);
  core.poll(10000);
  QC_CHECK(!requested_tx(core.poll(18859)));
  QC_CHECK_EQ(core.snapshot(18859).state, CoordinatorState::RecoveryQuietWait);
  core.poll(18860);
  const auto query = lease_and_start(core, 18860, 18860);
  QC_CHECK_EQ(query.reason, TxReason::RecoveryQueryInitial);
  QC_CHECK_EQ(core.snapshot(18860).logical_command_bursts, 0U);
}

QC_TEST("wall_switch", "marker 00 cannot corroborate a passive press") {
  for (const auto value : {0x11, 0x31, 0x34, 0x38, 0x3F, 0x3C, 0x30, 0x1F}) {
    auto core = provisioned();
    consensus(core, 0x80 | value, 100);
    consensus(core, value, 750);
    const auto snapshot = core.snapshot(810);
    QC_CHECK_EQ(snapshot.passive_confirmations_promoted, 0U);
    QC_CHECK_EQ(snapshot.state, CoordinatorState::OemHoldoff);
    QC_CHECK(std::holds_alternative<UnknownStateAuthority>(snapshot.authority.state));

    auto lone = provisioned();
    consensus(lone, value, 100);
    QC_CHECK_EQ(lone.snapshot(160).state, CoordinatorState::OemHoldoff);
  }
}

QC_TEST("wall_switch", "local windows still accept genuine running 1F but not switch Off 30") {
  for (const auto value : {0x1F, 0x30}) {
    auto manual = provisioned();
    manual.request_manual_refresh(0);
    const auto query = lease_and_start(manual, 0, 0);
    manual.on_tx_complete(query.token, 200);
    consensus(manual, value, 450);
    const auto snapshot = manual.snapshot(510);
    QC_CHECK_EQ(std::holds_alternative<ConfirmedStateAuthority>(snapshot.authority.state),
                value == 0x1F);
  }
  auto command = provisioned();
  command.request_state(FanState::command(Speed::Low, Duration::Continuous), 0);
  const auto burst = lease_and_start(command, 0, 0);
  command.on_tx_complete(burst.token, 400);
  consensus(command, 0x1F, 1200);
  QC_CHECK_EQ(command.snapshot(1260).last_transaction_outcome, TransactionOutcome::Confirmed);
}

QC_TEST("wall_switch", "recovery requires matching running reports across windows") {
  for (const auto retry : {0x1F, 0x9F, 0x3C, 0xB0}) {
    auto core = provisioned();
    core.on_frame(ByteView(frame(0x66).bytes), 0);
    core.poll(kOemHoldoffMs);
    MonotonicMs due = kOemRecoveryQuietMs;
    for (const int value : {0x1F, retry}) {
      core.poll(due);
      const auto query = lease_and_start(core, due, due);
      core.on_tx_complete(query.token, due + 200);
      consensus(core, value, due + 450);
      QC_CHECK(std::holds_alternative<UnknownStateAuthority>(
          core.snapshot(due + 510).authority.state));
      core.poll(due + kResponseTailEndMs + 1);
      due = core.snapshot(due + kResponseTailEndMs + 1).recovery.due_ms;
    }
    const auto snapshot = core.snapshot(30000);
    QC_CHECK_EQ(snapshot.state, CoordinatorState::Idle);
    QC_CHECK_EQ(std::holds_alternative<ConfirmedStateAuthority>(snapshot.authority.state),
                retry == 0x1F || retry == 0x9F);
  }
}

QC_TEST("wall_switch", "ambiguous recovery Off needs two clean query epochs") {
  for (const int conflict : {0, 1, 2}) {
    auto core = provisioned();
    core.on_frame(ByteView(frame(0x66).bytes), 0);
    core.poll(kOemHoldoffMs);
    MonotonicMs due = kOemRecoveryQuietMs;
    for (int attempt = 1; attempt <= 2; ++attempt) {
      core.poll(due);
      const auto query = lease_and_start(core, due, due);
      core.on_tx_complete(query.token, due + 200);
      consensus(core, 0xB0, due + 450);
      QC_CHECK(std::holds_alternative<UnknownStateAuthority>(
          core.snapshot(due + 510).authority.state));
      if (conflict == attempt) consensus(core, 0xBF, due + 850);
      const auto end = due + kResponseTailEndMs + 1;
      core.poll(end);
      const auto snapshot = core.snapshot(end);
      if (attempt == 1) {
        QC_CHECK_EQ(snapshot.state, CoordinatorState::RecoveryRetryWait);
        QC_CHECK(snapshot.recovery.due_ms >= due + 510 + kOemRecoveryQuietMs);
        due = snapshot.recovery.due_ms;
      } else {
        QC_CHECK_EQ(snapshot.state, CoordinatorState::Idle);
        QC_CHECK_EQ(snapshot.logical_query_bursts, 2U);
        const auto* timer = std::get_if<NoActiveTimerAuthority>(&snapshot.authority.timer);
        QC_CHECK_EQ(timer && timer->confirmed_off, conflict == 0);
      }
    }
  }
}

QC_TEST("wall_switch", "repeated wake preempts boot and pending OEM recovery") {
  auto core = provisioned();
  core.on_radio_ready(0);
  for (const MonotonicMs wake : {0U, 11725U}) {
    for (const auto offset : {0U, 102U, 204U})
      core.on_frame(ByteView(frame(0x66).bytes), wake + offset);
    core.on_frame(ByteView(frame(0xE0).bytes), wake + 725);
    core.on_radio_ready(wake + 1000);
    core.poll(wake + 2725);
    core.request_heartbeat(wake + 4000, 60000);
    core.poll(wake + 11724);
    QC_CHECK_EQ(core.snapshot(wake + 11724).state, CoordinatorState::RecoveryQuietWait);
    core.poll(wake + 11725);
    QC_CHECK_EQ(core.snapshot(wake + 11725).state, CoordinatorState::RecoveryQueryPending);
  }
  const auto query = lease_and_start(core, 23451, 23451);
  QC_CHECK_EQ(query.reason, TxReason::RecoveryQueryInitial);
  QC_CHECK_EQ(core.snapshot(23451).logical_query_bursts, 1U);
}

ConfirmationCore listening_for_oem_recovery() {
  auto core = provisioned();
  core.on_frame(ByteView(frame(0x66).bytes), 0);
  core.poll(kOemHoldoffMs);
  core.poll(kOemRecoveryQuietMs);
  const auto query = lease_and_start(core, kOemRecoveryQuietMs, kOemRecoveryQuietMs);
  core.on_tx_complete(query.token, kOemRecoveryQuietMs + 200);
  return core;
}

QC_TEST("wall_switch", "an exchange during the last query can recover after the wake burst") {
  for (const auto gap : {200U, 500U}) {
    auto core = listening_for_oem_recovery();
    consensus(core, 0xB0, kOemRecoveryQuietMs + 450);
    core.poll(kOemRecoveryQuietMs + 2501);
    const auto retry = core.snapshot(kOemRecoveryQuietMs + 2501).recovery.due_ms;
    core.poll(retry);
    const auto query = lease_and_start(core, retry, retry);
    core.on_tx_complete(query.token, retry + 200);
    core.on_frame(ByteView(frame(0x66).bytes), retry + 300);
    core.on_frame(ByteView(frame(0xB0).bytes), retry + 300 + gap);
    QC_CHECK_EQ(core.snapshot(retry + 300 + gap).recovery.phase, RecoveryPhase::QuietWait);
    core.on_frame(ByteView(frame(0xBF).bytes), retry + 1300);
    core.poll(retry + 3300);
    const auto due = retry + 12300;
    core.poll(due - 1);
    QC_CHECK_EQ(core.snapshot(due - 1).state, CoordinatorState::RecoveryQuietWait);
    core.poll(due);
    const auto fresh = lease_and_start(core, due, due);
    QC_CHECK_EQ(fresh.reason, TxReason::RecoveryQueryInitial);
    QC_CHECK(std::holds_alternative<UnknownStateAuthority>(core.snapshot(due).authority.state));
  }
}

// Runs one recovery query at its due time and answers it. Returns the time just
// after the response tail closed.
MonotonicMs answer_oem_recovery(ConfirmationCore& core, TxReason expected,
                                std::uint8_t reply) {
  const auto due = core.snapshot(0).recovery.due_ms;
  core.poll(due);
  const auto query = lease_and_start(core, due, due);
  QC_CHECK_EQ(query.reason, expected);
  core.on_tx_complete(query.token, due + 200);
  consensus(core, reply, due + 390);
  core.poll(due + kResponseTailEndMs + 1);
  return due + kResponseTailEndMs + 1;
}

// #50 retest on v0.3.3-rc.4, test C: H->L with a second wake 9.9 s after the
// first query. The surviving query was the retry, with no first report left to
// match, so the state stayed Unknown until the heartbeat.
QC_TEST("wall_switch", "a wake after the first recovery query gets a full recovery of its own") {
  // before the reply, in the tail, and in the retry wait (the field case)
  for (const auto offset : {300U, 1500U, 9859U}) {
    auto core = provisioned();
    core.on_frame(ByteView(frame(0x66).bytes), 0);
    consensus(core, 0xB4, 4378);
    core.poll(4378 + 60 + kOemHoldoffMs);
    const auto first = core.snapshot(0).recovery.due_ms;
    core.poll(first);
    const auto query = lease_and_start(core, first, first);
    core.on_tx_complete(query.token, first + 200);
    if (offset != 300U) consensus(core, 0xB4, first + 390);
    if (offset == 9859U) core.poll(first + kResponseTailEndMs + 1);

    const auto wake = first + offset;
    for (const auto repeat : {0U, 102U, 204U})
      core.on_frame(ByteView(frame(0x66).bytes), wake + repeat);
    consensus(core, 0xB4, wake + 450);
    consensus(core, 0x14, wake + 4370);
    consensus(core, 0x94, wake + 4986);
    core.poll(wake + 5046 + kOemHoldoffMs);
    QC_CHECK(core.snapshot(0).recovery.due_ms >= wake + 5046 + kOemRecoveryQuietMs);

    auto end = answer_oem_recovery(core, TxReason::RecoveryQueryInitial, 0x94);
    QC_CHECK(std::holds_alternative<UnknownStateAuthority>(core.snapshot(end).authority.state));
    end = answer_oem_recovery(core, TxReason::RecoveryQueryRetry, 0x94);
    const auto snapshot = core.snapshot(end);
    const auto* confirmed = std::get_if<ConfirmedStateAuthority>(&snapshot.authority.state);
    QC_CHECK(confirmed != nullptr);
    QC_CHECK_EQ(snapshot.logical_query_bursts, 3U);
    QC_CHECK(end - wake < 32000U);
  }
}

QC_TEST("wall_switch", "a report from before a new wake cannot corroborate an Off after it") {
  auto core = listening_for_oem_recovery();
  consensus(core, 0xB0, kOemRecoveryQuietMs + 390);
  core.poll(kOemRecoveryQuietMs + kResponseTailEndMs + 1);
  core.on_frame(ByteView(frame(0x66).bytes), kOemRecoveryQuietMs + 9859);
  core.poll(kOemRecoveryQuietMs + 9859 + kOemHoldoffMs);
  const auto end = answer_oem_recovery(core, TxReason::RecoveryQueryInitial, 0xB0);
  QC_CHECK(std::holds_alternative<UnknownStateAuthority>(core.snapshot(end).authority.state));
  const auto off = answer_oem_recovery(core, TxReason::RecoveryQueryRetry, 0xB0);
  const auto snapshot = core.snapshot(off);
  const auto* timer = std::get_if<NoActiveTimerAuthority>(&snapshot.authority.timer);
  QC_CHECK(timer && timer->confirmed_off);
}

// Only a wake renews the budget: a state frame can be the fan's own answer to
// the query, and renewing on it would let query and answer repeat for ever.
QC_TEST("wall_switch", "a state frame answering the first query cannot renew the budget") {
  auto core = listening_for_oem_recovery();
  MonotonicMs now = kOemRecoveryQuietMs;
  for (const auto offset : {390U, 492U, 594U})
    core.on_frame(ByteView(frame(0x30).bytes), now + offset);
  core.poll(now + 594 + kOemHoldoffMs);
  now = core.snapshot(0).recovery.due_ms;
  core.poll(now);
  const auto retry = lease_and_start(core, now, now);
  QC_CHECK_EQ(retry.reason, TxReason::RecoveryQueryRetry);
  core.on_tx_complete(retry.token, now + 200);
  for (const auto offset : {390U, 492U, 594U})
    core.on_frame(ByteView(frame(0x30).bytes), now + offset);
  for (MonotonicMs at = now + 600; at < now + 60000; at += 500)
    QC_CHECK(!requested_tx(core.poll(at)));
  QC_CHECK_EQ(core.snapshot(now + 60000).state, CoordinatorState::Idle);
  QC_CHECK_EQ(core.snapshot(now + 60000).logical_query_bursts, 2U);
}

QC_TEST("wall_switch", "partial and late reports restart quiet without renewing the budget") {
  for (const unsigned last : {450U, 610U, 1800U, 2400U}) {
    auto core = listening_for_oem_recovery();
    const auto start = kOemRecoveryQuietMs;
    if (last == 450) core.on_frame(ByteView(frame(0xB0).bytes), start + last);
    if (last == 610 || last == 2400) consensus(core, 0xB0, start + 450);
    if (last == 610) core.on_frame(ByteView(frame(0xB0).bytes), start + last);
    core.poll(start + 1101);
    if (last == 2400) core.on_frame(ByteView(frame(0xBF).bytes), start + 1200);
    if (last >= 1800) core.on_frame(ByteView(frame(0xB0).bytes), start + last);
    core.poll(start + 2501);
    const auto due = start + last + 11000;
    core.poll(due - 1);
    QC_CHECK_EQ(core.snapshot(due - 1).state, CoordinatorState::RecoveryRetryWait);
    core.poll(due);
    const auto query = lease_and_start(core, due, due);
    QC_CHECK_EQ(query.reason, TxReason::RecoveryQueryRetry);
    QC_CHECK_EQ(core.snapshot(due).recovery.queries_started, 2U);
  }
}

QC_TEST("wall_switch", "a running frame before Off consensus cannot be voted away") {
  for (const int attempt : {1, 2}) {
    auto core = listening_for_oem_recovery();
    const auto start = kOemRecoveryQuietMs;
    if (attempt == 1) core.on_frame(ByteView(frame(0xBF).bytes), start + 350);
    consensus(core, 0xB0, start + 450);
    core.poll(start + 2511);
    const auto retry = core.snapshot(start + 2511).recovery.due_ms;
    core.poll(retry);
    const auto query = lease_and_start(core, retry, retry);
    core.on_tx_complete(query.token, retry + 200);
    if (attempt == 2) core.on_frame(ByteView(frame(0xBF).bytes), retry + 350);
    consensus(core, 0xB0, retry + 450);
    core.poll(retry + 2501);
    const auto snapshot = core.snapshot(retry + 2501);
    QC_CHECK(std::holds_alternative<UnknownStateAuthority>(snapshot.authority.state));
    QC_CHECK(std::holds_alternative<UnknownTimerAuthority>(snapshot.authority.timer));
    QC_CHECK(!snapshot.authority.remembered_speed);
    QC_CHECK_EQ(snapshot.logical_query_bursts, 2U);
    if (attempt == 2) QC_CHECK_EQ(snapshot.recovery.phase, RecoveryPhase::Complete);
  }
}

QC_TEST("wall_switch", "RX before the expiry poll vetoes deferred Off") {
  for (const auto offset : {850U, 2500U, 2501U}) {
    auto core = listening_for_oem_recovery();
    consensus(core, 0xB0, kOemRecoveryQuietMs + 450);
    core.poll(kOemRecoveryQuietMs + 2501);
    const auto retry = core.snapshot(kOemRecoveryQuietMs + 2501).recovery.due_ms;
    core.poll(retry);
    const auto query = lease_and_start(core, retry, retry);
    core.on_tx_complete(query.token, retry + 200);
    consensus(core, 0xB0, retry + 450);
    core.on_frame(ByteView(frame(offset == 850 ? 0x30 : 0xBF).bytes), retry + offset);
    core.poll(retry + 2501);
    const auto snapshot = core.snapshot(retry + 2501);
    QC_CHECK(std::holds_alternative<UnknownStateAuthority>(snapshot.authority.state));
    QC_CHECK(!snapshot.authority.speed_capability);
  }
}

// #68: outside recovery, a two-speed fan's Off reply and the switch's Off
// command are the same bytes. Starts one query of each kind that has no
// expectation of its own; returns the time its window opened.
enum class LoneQuery { Boot, Manual, Heartbeat };
constexpr std::array<LoneQuery, 3> kLoneQueries{
    {LoneQuery::Boot, LoneQuery::Manual, LoneQuery::Heartbeat}};

MonotonicMs start_lone_query(ConfirmationCore& core, LoneQuery kind,
                             MonotonicMs at) {
  if (kind == LoneQuery::Boot) core.on_radio_ready(at);
  if (kind == LoneQuery::Manual) core.request_manual_refresh(at);
  if (kind == LoneQuery::Heartbeat) core.request_heartbeat(at, 60000);
  const auto query = lease_and_start(core, at, at);
  core.on_tx_complete(query.token, at + 200);
  return at;
}

bool confirmed_off(const ConfirmationCore& core, MonotonicMs at) {
  const auto snapshot = core.snapshot(at);
  const auto* timer = std::get_if<NoActiveTimerAuthority>(&snapshot.authority.timer);
  return timer && timer->confirmed_off;
}

QC_TEST("wall_switch", "a switch Off the fan missed cannot confirm Off in a lone query window") {
  for (const auto kind : kLoneQueries) {
    auto core = provisioned();
    const auto start = start_lone_query(core, kind, 100000);
    consensus(core, 0xB0, start + 450);  // the switch; its wake was not heard
    QC_CHECK(!confirmed_off(core, start + 510));
    core.poll(start + kResponseTailEndMs + 1);
    QC_CHECK(!confirmed_off(core, start + kResponseTailEndMs + 1));
    // The fan still runs and says so.
    const auto end = answer_oem_recovery(core, TxReason::RecoveryQueryRetry, 0xBF);
    QC_CHECK(!confirmed_off(core, end));
    for (auto at = end; at <= end + 40000; at += 500) {
      QC_CHECK(!requested_tx(core.poll(at)));
      QC_CHECK(!confirmed_off(core, at));
    }
    QC_CHECK_EQ(core.snapshot(end + 40000).state, CoordinatorState::Idle);
    QC_CHECK_EQ(core.snapshot(end + 40000).logical_query_bursts, 2U);
  }
}

QC_TEST("wall_switch", "a lone query's Off is confirmed by one more matching query") {
  for (const auto kind : kLoneQueries) {
    auto core = provisioned();
    const auto start = start_lone_query(core, kind, 100000);
    consensus(core, 0x90, start + 390);
    core.poll(start + kResponseTailEndMs + 1);
    const auto end = answer_oem_recovery(core, TxReason::RecoveryQueryRetry, 0x90);
    QC_CHECK(confirmed_off(core, end));
    QC_CHECK(end - start < 15000U);
    QC_CHECK_EQ(core.snapshot(end).logical_query_bursts, 2U);

    // Once Off is known, a heartbeat or refresh that agrees costs nothing extra.
    std::uint32_t bursts = 2;
    for (const auto next : {LoneQuery::Heartbeat, LoneQuery::Manual}) {
      const auto again = start_lone_query(core, next, end + 300000U * (bursts - 1U));
      consensus(core, 0x90, again + 390);
      QC_CHECK(confirmed_off(core, again + 450));
      core.poll(again + kResponseTailEndMs + 1);
      const auto snapshot = core.snapshot(again + kResponseTailEndMs + 1);
      QC_CHECK_EQ(snapshot.state, CoordinatorState::Idle);
      QC_CHECK_EQ(snapshot.logical_query_bursts, ++bursts);
    }
  }
}

QC_TEST("wall_switch", "an unanswered second query leaves a lone Off unknown") {
  auto core = provisioned();
  consensus(core, 0x5F, 1000);  // known running
  const auto start = start_lone_query(core, LoneQuery::Heartbeat, 100000);
  consensus(core, 0x90, start + 390);
  QC_CHECK(std::holds_alternative<UnknownStateAuthority>(
      core.snapshot(start + 450).authority.state));
  for (auto at = start + 500; at <= start + 60000; at += 100) {
    if (const auto query = requested_tx(core.poll(at))) {
      core.on_tx_started(query->token, at);
      core.on_tx_complete(query->token, at + 200);
    }
    QC_CHECK(!confirmed_off(core, at));
  }
  QC_CHECK_EQ(core.snapshot(start + 60000).state, CoordinatorState::Idle);
  QC_CHECK_EQ(core.snapshot(start + 60000).logical_query_bursts, 2U);
}

QC_TEST("wall_switch", "a three-speed Off still confirms from one query") {
  for (const auto kind : kLoneQueries) {
    auto core = provisioned();
    const auto start = start_lone_query(core, kind, 100000);
    consensus(core, 0xE0, start + 390);  // no command carries these bits
    QC_CHECK(confirmed_off(core, start + 450));
  }
}

QC_TEST("recovery", "missed initial query quarantines its tail before retry wait") {
  auto core = provisioned();
  const auto oem = FrameCodec::encode_query(sender());
  core.on_frame(ByteView(oem.bytes), 0);
  core.poll(kOemHoldoffMs);
  core.poll(kOemRecoveryQuietMs);
  QC_CHECK_EQ(core.snapshot(kOemRecoveryQuietMs).state,
              CoordinatorState::RecoveryQueryPending);

  const auto query = lease_and_start(core, kOemRecoveryQuietMs,
                                     kOemRecoveryQuietMs);
  core.on_tx_complete(query.token, kOemRecoveryQuietMs + 100);
  core.poll(kOemRecoveryQuietMs + kDirectQueryAcceptEndMs + 1);

  const auto tail = core.snapshot(kOemRecoveryQuietMs +
                                  kDirectQueryAcceptEndMs + 1);
  QC_CHECK_EQ(tail.state, CoordinatorState::ResponseTailQuarantine);
  QC_CHECK(std::holds_alternative<BeginRecoveryRetryWait>(
      std::get<TailQuarantineContext>(tail.context).exit));

  core.poll(kOemRecoveryQuietMs + kResponseTailEndMs + 1);
  QC_CHECK_EQ(core.snapshot(kOemRecoveryQuietMs + kResponseTailEndMs + 1).state,
              CoordinatorState::RecoveryRetryWait);
}

}  // namespace
}  // namespace quietcool
