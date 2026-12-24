#include "recovery_scheduler.h"

namespace quietcool {

void RecoveryScheduler::arm_from_oem_activity(MonotonicMs now_ms, bool repeat) {
  initial_report_.reset();
  // Interrupting the last query marks it Complete. The next frame of
  // that same wake must not buy another pair of queries.
  const bool same_cycle =
      cause_ && *cause_ == RecoveryCause::OemActivity &&
      (phase_ != RecoveryPhase::Complete || repeat) &&
      phase_ != RecoveryPhase::Expired &&
      now_ms <= expires_ms_;
  cause_ = RecoveryCause::OemActivity;
  anchor_ms_ = now_ms;
  due_ms_ = saturating_add(now_ms, kOemRecoveryQuietMs);
  expires_ms_ = saturating_add(now_ms, kOemRecoveryMaxAgeMs);
  if (!same_cycle) queries_started_ = 0;
  // Another controller's query is the same frame as a wake, and answering each
  // other's queries would never end (#69). Out of cycles: stay silent and
  // Unknown, and expire to Idle like a spent one.
  if (now_ms > saturating_add(last_cycle_ms_, kUnpromptedRecoveryMemoryMs))
    unprompted_cycles_ = 0;
  const bool spent = queries_started_ >= 2 ||
                     (queries_started_ == 0 &&
                      unprompted_cycles_ >= kMaxUnpromptedRecoveries);
  phase_ = spent ? RecoveryPhase::Complete : RecoveryPhase::QuietWait;
}

void RecoveryScheduler::arm_from_oem_wake(MonotonicMs now_ms, bool repeat) {
  // The fan never sends a wake, so one heard after the first query starts a new
  // exchange. That query's report predates it and cannot corroborate anything
  // later, and the retry alone can never confirm: start over with both queries
  // instead of staying Unknown until the heartbeat (#50). A state frame must
  // not do this; it can be the fan's own answer, and query and answer would
  // then renew each other for ever.
  if (cause_ == RecoveryCause::OemActivity && queries_started_ == 1)
    queries_started_ = 0;
  arm_from_oem_activity(now_ms, repeat);
}

void RecoveryScheduler::arm_from_lone_report(FanState report,
                                              MonotonicMs now_ms) {
  // The query that brought the report counts as the first of the cycle, so one
  // more matching answer settles it (#68).
  cancel();
  arm_from_oem_activity(now_ms);
  queries_started_ = 1;
  phase_ = RecoveryPhase::InitialResponse;
  corroborate_report(report, now_ms);
}

void RecoveryScheduler::arm_from_timer_expiry(MonotonicMs timer_deadline_ms) {
  initial_report_.reset();
  cause_ = RecoveryCause::EstimatedTimerExpiry;
  anchor_ms_ = timer_deadline_ms;
  due_ms_ = saturating_add(timer_deadline_ms, jitter(0x54494D45U));
  expires_ms_ =
      saturating_add(timer_deadline_ms, kTimerExpiryRecoveryMaxAgeMs);
  queries_started_ = 0;
  phase_ = RecoveryPhase::QuietWait;
}

void RecoveryScheduler::cancel() {
  initial_report_.reset();
  cause_.reset();
  phase_ = RecoveryPhase::Inactive;
  queries_started_ = 0;
}

RecoveryDue RecoveryScheduler::poll(MonotonicMs now_ms) const {
  if (!cause_ || phase_ == RecoveryPhase::Inactive)
    return {RecoveryDueStatus::NotDue, std::nullopt};
  if (now_ms < anchor_ms_) return {RecoveryDueStatus::NotDue, std::nullopt};
  // A spent cycle (Complete) still expires: fresh OEM activity can re-arm an
  // already-exhausted query budget into Complete, and the coordinator waiting in
  // RecoveryQuietWait must still return to Idle 30s after the latest evidence.
  if (now_ms > expires_ms_) return {RecoveryDueStatus::Expired, std::nullopt};
  if (phase_ == RecoveryPhase::Complete)
    return {RecoveryDueStatus::NotDue, std::nullopt};
  if (now_ms < due_ms_) return {RecoveryDueStatus::NotDue, std::nullopt};
  if (phase_ != RecoveryPhase::QuietWait && phase_ != RecoveryPhase::RetryWait)
    return {RecoveryDueStatus::NotDue, std::nullopt};
  if (*cause_ == RecoveryCause::EstimatedTimerExpiry)
    return {RecoveryDueStatus::QueryDue, TxReason::TimerExpiryRecoveryQuery};
  return {RecoveryDueStatus::QueryDue,
          queries_started_ == 0 ? TxReason::RecoveryQueryInitial
                                : TxReason::RecoveryQueryRetry};
}

void RecoveryScheduler::note_state_heard(FanState state) {
  // With nobody acting, the fan repeats one state for ever. A changed state is
  // a press, a command or an expired timer, and deserves fresh recoveries.
  if (last_heard_ && !last_heard_->semantically_equals(state))
    unprompted_cycles_ = 0;
  last_heard_ = state;
}

void RecoveryScheduler::note_query_started(MonotonicMs now_ms) {
  if (!cause_ || queries_started_ == 0xFF) return;
  ++queries_started_;
  // Count a cycle at its first query. Its retry stays allowed, so of two
  // controllers the last one to stop can still confirm the state.
  if (cause_ == RecoveryCause::OemActivity && queries_started_ == 1) {
    if (unprompted_cycles_ < kMaxUnpromptedRecoveries) ++unprompted_cycles_;
    last_cycle_ms_ = now_ms;
  }
  phase_ = queries_started_ == 1 ? RecoveryPhase::InitialResponse
                                 : RecoveryPhase::RetryResponse;
}

void RecoveryScheduler::note_consensus() {
  if (cause_) phase_ = RecoveryPhase::Complete;
}

bool RecoveryScheduler::corroborate_report(FanState state, MonotonicMs now_ms) {
  if (phase_ == RecoveryPhase::RetryResponse)
    return initial_report_ && initial_report_->semantically_equals(state);
  if (phase_ == RecoveryPhase::InitialResponse) {
    initial_report_ = state;
    phase_ = RecoveryPhase::RetryWait;
    defer_retry_after(now_ms);
  }
  return false;
}

void RecoveryScheduler::defer_retry_after(MonotonicMs last_activity_ms) {
  // A contradiction re-arms QuietWait inside the same first-query tail.
  if (cause_ != RecoveryCause::OemActivity || queries_started_ != 1 ||
      (phase_ != RecoveryPhase::RetryWait && phase_ != RecoveryPhase::QuietWait))
    return;
  const auto quiet_until = saturating_add(last_activity_ms, kOemRecoveryQuietMs);
  if (due_ms_ < quiet_until) due_ms_ = quiet_until;
}

void RecoveryScheduler::note_empty_window(MonotonicMs epoch_anchor_ms) {
  if (!cause_) return;
  if (*cause_ == RecoveryCause::EstimatedTimerExpiry || queries_started_ >= 2) {
    phase_ = RecoveryPhase::Complete;
    return;
  }
  due_ms_ = saturating_add(
      saturating_add(epoch_anchor_ms, kResponseTailEndMs),
      jitter(queries_started_));
  phase_ = RecoveryPhase::RetryWait;
}

RecoverySnapshot RecoveryScheduler::snapshot() const {
  return {cause_, phase_, anchor_ms_, due_ms_, expires_ms_, queries_started_};
}

MonotonicMs RecoveryScheduler::jitter(std::uint32_t salt) const {
  const auto mixed = deterministic_jitter_mix(jitter_seed_, salt, anchor_ms_);
  return 500U + mixed % 501U;
}

}  // namespace quietcool
