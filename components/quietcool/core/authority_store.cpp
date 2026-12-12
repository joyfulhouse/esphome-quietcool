#include "authority_store.h"

namespace quietcool {
namespace {

std::optional<MonotonicMs> duration_ms(Duration duration) {
  // Explicit Off/Continuous cases, NOT default: this switch is core/'s
  // -Wswitch exhaustiveness gate on Duration (issue-35 round 2, opus — the
  // round-1 collapse silently traded the gate away). A new enumerator must
  // fail the build here, or it silently gets no deadline and no local
  // anchor: the exact stale-display bug issue #35 closes.
  switch (duration) {
    case Duration::Hours1: case Duration::Hours2: case Duration::Hours4:
    case Duration::Hours8: case Duration::Hours12:
      return static_cast<MonotonicMs>(static_cast<std::uint8_t>(duration)) *
             60U * 60U * 1000U;
    case Duration::Off: case Duration::Continuous:
      break;
  }
  return std::nullopt;
}

}  // namespace

bool restorable_state_is_valid(const RestorableState& restored) {
  if (restored.version != kRestoreSchemaVersion) return false;
  switch (restored.seed_policy) {
    case SeedPolicy::AllowCompiledSeed:
    case SeedPolicy::SuppressCompiledSeed:break;
    default:return false;
  }
  if (restored.remembered_speed &&
      !speed_from_value(static_cast<std::uint8_t>(*restored.remembered_speed)))
    return false;
  if (restored.speed_capability) {
    switch (*restored.speed_capability) {
      case SpeedCapability::One: case SpeedCapability::Two:
      case SpeedCapability::Three:break;
      // Unknown is deliberately invalid here: only a CONFIRMED capability is
      // ever persisted, so a stored Unknown means a corrupt or forged record.
      default:return false;
    }
  }
  if (!restored.observation_hint) return true;
  const auto& hint = *restored.observation_hint;
  if (hint.canonical_state > 0x3FU) return false;
  const auto state = FanState::observed(hint.canonical_state);
  if (!state) return false;
  switch (hint.capability) {
    case SpeedCapability::Unknown: case SpeedCapability::One:
    case SpeedCapability::Two: case SpeedCapability::Three:break;
    default:return false;
  }
  const auto speed = state.value().speed();
  return hint.capability == SpeedCapability::Unknown || !speed ||
      static_cast<std::uint8_t>(*speed) <=
          static_cast<std::uint8_t>(hint.capability);
}

AuthorityStore::AuthorityStore()
    : state_(UnknownStateAuthority{AuthorityLossReason::Boot, 0, std::nullopt,
                                   std::nullopt}),
      timer_(UnknownTimerAuthority{TimerLossReason::Unknown, 0}) {}

AuthoritySnapshot AuthorityStore::snapshot(MonotonicMs) const {
  return {state_, timer_, remembered_speed_, confirmed_capability_,
          last_diagnostic_, revision_};
}

std::optional<PriorAuthoritySnapshot> AuthorityStore::capture_prior(
    MonotonicMs now_ms) const {
  const auto* confirmed = std::get_if<ConfirmedStateAuthority>(&state_);
  if (!confirmed) {
    const auto* revalidating = std::get_if<RevalidatingStateAuthority>(&state_);
    return revalidating ? revalidating->previous : std::nullopt;
  }
  if (now_ms < confirmed->observed_ms) return std::nullopt;
  return PriorAuthoritySnapshot{confirmed->state, confirmed->source,
                                confirmed->observed_ms, true,
                                confirmed->revision};
}

void AuthorityStore::begin_local_command(TransactionId, MonotonicMs now_ms) {
  set_unknown(AuthorityLossReason::LocalCommandPending,
              TimerLossReason::StateInvalidated, now_ms);
}

void AuthorityStore::begin_manual_revalidation(MonotonicMs now_ms) {
  state_ = RevalidatingStateAuthority{capture_prior(now_ms), now_ms, std::nullopt};
  timer_ = UnknownTimerAuthority{TimerLossReason::StateInvalidated, now_ms};
  ++revision_;
}

void AuthorityStore::bind_manual_query_token(TxToken token) {
  if (auto* value = std::get_if<RevalidatingStateAuthority>(&state_)) value->token = token;
}

void AuthorityStore::promote(const AcceptedObservation& accepted,
                             MonotonicMs now_ms) {
  // Issue #41: a periodic heartbeat reply that re-confirms exactly the program
  // this controller anchored must not discard the local countdown. Decided
  // BEFORE state_ is overwritten, because "still confirmed since the anchor"
  // is a property of the prior state. Every authority loss (OEM query or
  // external state traffic, a new local command, manual Refresh, estimated
  // expiry) leaves state_ non-Confirmed or timer_ non-anchored, and every other
  // promote (passive OEM observation, recovery/boot/manual query) replaces the
  // anchor — so Confirmed + LocallyAnchored here means nothing but heartbeats
  // has touched authority since our own timer command was confirmed.
  const bool retain_local_timer = local_timer_survives_heartbeat(accepted);
  ++revision_;
  // ConfirmedStateAuthority denotes observational corroboration, not
  // authenticity; the OEM protocol carries no way to prove origin. See SECURITY.md.
  state_ = ConfirmedStateAuthority{
      accepted.state, accepted.source, accepted.confidence,
      accepted.observed_ms, accepted.independent_candidates,
      accepted.transaction, accepted.attempt, revision_};
  if (accepted.state.speed()) remembered_speed_ = accepted.state.speed();
  // Sticky: overwritten by every confirmed report that carries a capability,
  // never cleared by invalidate() — the capability describes the bound fan,
  // not the freshness of the current authority claim (issue #31). It is
  // cleared only through clear_binding_speeds(), when the binding
  // itself changes (Forget, or learning a different fan).
  //
  // Only Unambiguous evidence — a fan-only capability carried by at least two
  // independent frames of the consensus — may CHANGE a known capability.
  // Everything weaker is admitted only into an EMPTY slot:
  //  - CommandShaped (marker bits 10: our own echo, a paired remote's command,
  //    or a genuine 2-speed report — indistinguishable by construction). This
  //    is what lets a 2-speed fan teach its band on a fresh unit while neither
  //    an echo (issue #31 review) nor a remote press (issue #46) can demote a
  //    known fan.
  //  - Uncorroborated (a fan-only capability seen in one frame only). One
  //    reply with bit 6 or 7 lost in both state bytes is a valid frame naming
  //    a different capability; it must not re-teach a known band (issue #46).
  // A fresh unit that mis-learns from weak evidence is corrected by the fan's
  // next corroborated report. The cost: a known capability is never lowered
  // to Two by observation — swapping in a 2-speed fan under the same sender
  // ID needs Forget + Learn.
  if (accepted.capability != SpeedCapability::Unknown &&
      (accepted.capability_evidence == CapabilityEvidence::Unambiguous ||
       !confirmed_capability_))
    confirmed_capability_ = accepted.capability;
  const auto duration = accepted.state.duration();
  const auto duration_anchor = duration_ms(duration);
  if (retain_local_timer) {
    // timer_ stays the existing LocallyAnchoredTimerAuthority: same anchor,
    // same expiry, same owning transaction. Only the state evidence advances.
    // This holds even when the anchor is already due: a heartbeat whose
    // consensus completes at/after the deadline but before poll() observed it
    // must leave that deadline in place, so the next poll() still invalidates
    // authority and arms the timer-expiry recovery from the ORIGINAL deadline
    // instead of re-arming a fresh full-duration one (PR #52 review).
  } else if (duration == Duration::Off || duration == Duration::Continuous) {
    timer_ = NoActiveTimerAuthority{duration == Duration::Off, accepted.source,
                                    accepted.observed_ms};
  } else if (duration_anchor && accepted.anchors_local_timer &&
             accepted.command_completed_ms && accepted.transaction &&
             accepted.attempt) {
    timer_ = LocallyAnchoredTimerAuthority{
        duration, *accepted.transaction, *accepted.attempt,
        *accepted.command_completed_ms,
        saturating_add(*accepted.command_completed_ms, *duration_anchor),
        accepted.source, TimerAnchorPolicy::CommandBurstCompletion};
  } else {
    // A malformed duration nibble (never produced by FanState::observed today)
    // falls back to a programmed-duration timer instead of dereferencing a
    // nullopt anchor.
    timer_ = ProgrammedDurationAuthority{duration, accepted.source,
                                         accepted.observed_ms};
  }
  (void) now_ms;
}

bool AuthorityStore::local_timer_survives_heartbeat(
    const AcceptedObservation& accepted) const {
  if (accepted.source != EvidenceSource::HeartbeatQueryConsensus) return false;
  const auto* confirmed = std::get_if<ConfirmedStateAuthority>(&state_);
  const auto* local = std::get_if<LocallyAnchoredTimerAuthority>(&timer_);
  if (confirmed == nullptr || local == nullptr) return false;
  // Exact program match: same lower-six-bit state (speed AND duration nibble)
  // as the confirmed state, and the same duration the anchor was set for.
  // Any difference — another speed, another timer, Off, continuous — means the
  // fan's program changed behind our back and the anchor is void.
  if (!(accepted.state == confirmed->state)) return false;
  // Deliberately no expiry check: an anchor still held here has not been
  // processed by poll() yet, and dropping it would lose its deadline. The
  // expiry path (invalidate + timer-expiry recovery) owns it at the next poll.
  return accepted.state.duration() == local->duration;
}

void AuthorityStore::invalidate(AuthorityLossReason reason, MonotonicMs now_ms) {
  set_unknown(reason, TimerLossReason::StateInvalidated, now_ms);
}

void AuthorityStore::clear_binding_speeds() {
  confirmed_capability_.reset();
  remembered_speed_.reset();
}

void AuthorityStore::record_diagnostic(FanState state) { last_diagnostic_ = state; }

TimerExpiryDecision AuthorityStore::timer_estimate_expired(MonotonicMs now_ms) {
  const auto deadline = timer_deadline();
  if (!deadline || now_ms < *deadline)
    return {TimerExpiryStatus::NotDue, std::nullopt};
  set_unknown(AuthorityLossReason::EstimatedTimerDeadline,
              TimerLossReason::EstimatedDeadline, now_ms);
  return {TimerExpiryStatus::Due, std::nullopt};
}

std::optional<MonotonicMs> AuthorityStore::timer_deadline() const {
  if (const auto* local = std::get_if<LocallyAnchoredTimerAuthority>(&timer_))
    return local->expiry_ms;
  // A programmed duration's start time is unknown, but the OBSERVATION time
  // bounds its expiry from above: a Hours4 program observed at t0 cannot
  // still be running at t0+4h. Firing the estimated deadline at that upper
  // bound invalidates the stale display and arms the recovery query that
  // re-confirms the true state — the display half of the programmed-duration
  // gap whose energizing half the entity layer closed with the same upper
  // bound (issue #35; the entity-side rule is timer_command.cpp's
  // duration_run_ms). The bound errs only LATE, never early: an early firing
  // would presume a running fan stopped, the disfavored direction.
  // duration_ms() (top of this file) is the single mapping — restating the
  // switch here was the third copy of it in the tree, exactly the
  // copies-drift failure the M2 mutant guards against (issue-35 round 1,
  // opus). It returns nullopt for Off/Continuous, which carry no deadline.
  if (const auto* programmed =
          std::get_if<ProgrammedDurationAuthority>(&timer_)) {
    if (const auto run = duration_ms(programmed->duration))
      return saturating_add(programmed->observed_ms, *run);
  }
  return std::nullopt;
}

void AuthorityStore::restore_hint(const RestorableState& restored,
                                  MonotonicMs now_ms) {
  last_diagnostic_.reset();
  remembered_speed_ = restored.remembered_speed;
  confirmed_capability_ = restored.speed_capability;
  restored_hint_ = restored.observation_hint;
  ++revision_;
  state_ = UnknownStateAuthority{AuthorityLossReason::RestoredUnverified,
      now_ms, last_diagnostic_, restored_hint_};
  timer_ = UnknownTimerAuthority{TimerLossReason::RestoredUnverified, now_ms};
}

void AuthorityStore::set_unknown(AuthorityLossReason reason,
                                 TimerLossReason timer_reason,
                                 MonotonicMs now_ms) {
  ++revision_;
  state_ = UnknownStateAuthority{reason, now_ms, last_diagnostic_, restored_hint_};
  timer_ = UnknownTimerAuthority{timer_reason, now_ms};
}

}  // namespace quietcool
