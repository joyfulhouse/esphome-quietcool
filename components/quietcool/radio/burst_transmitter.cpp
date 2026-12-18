#include "burst_transmitter.h"

#include <limits>

namespace quietcool {

TxAcceptResult BurstTransmitter::accept(const TxRequest& request) {
  if (phase_ != BurstPhase::Idle) return TxAcceptResult::Busy;
  request_ = request;
  phase_ = BurstPhase::Accepted;
  frames_sent_ = 0;
  next_frame_ms_.reset();
  busy_deferrals_ = 0;
  return TxAcceptResult::Accepted;
}

std::optional<BurstEvent> BurstTransmitter::poll() {
  return poll(clock_.now_ms());
}

std::optional<BurstEvent> BurstTransmitter::poll(MonotonicMs now_ms) {
  if (phase_ == BurstPhase::Complete || phase_ == BurstPhase::Fault) {
    clear();
    return std::nullopt;
  }
  if (phase_ == BurstPhase::Accepted) {
    phase_ = BurstPhase::SendingFrame1;
    started_ms_ = now_ms;
    return BurstStarted{request_->token};
  }
  if (phase_ == BurstPhase::SendingFrame1 && frames_sent_ == 0)
    return send_next(now_ms);
  if ((phase_ == BurstPhase::Gap1 || phase_ == BurstPhase::Gap2) &&
      next_frame_ms_ && now_ms >= *next_frame_ms_)
    return send_next(now_ms);
  return std::nullopt;
}

// "Unstarted" means nothing on air. Normally that is only Accepted: the
// component sends frame 1 in the same loop pass that emits BurstStarted.
// A BUSY refusal of frame 1 (issue #61) leaves SendingFrame1 with no frame on
// air across loop passes, and the packet the radio was holding is delivered
// in that window. If it is OEM traffic the core yields and revokes; the burst
// must then not go out behind it (#62 review). busy_deferrals_ > 0 keeps the
// transient post-BurstStarted state of an ordinary burst non-revocable, as
// before.
bool BurstTransmitter::revoke_if_unstarted(TxToken token) {
  const bool nothing_on_air =
      phase_ == BurstPhase::Accepted ||
      (phase_ == BurstPhase::SendingFrame1 && frames_sent_ == 0 &&
       busy_deferrals_ > 0);
  if (!nothing_on_air || !request_ || request_->token != token)
    return false;
  clear();
  return true;
}

BurstSnapshot BurstTransmitter::snapshot() const {
  return {phase_, request_ ? std::optional<TxToken>(request_->token)
                           : std::nullopt,
          frames_sent_, next_frame_ms_, busy_deferrals_};
}

// INVARIANT: at most one synchronous transmit per loop iteration.
// radio_.send_packet() maps to the upstream SX127x::transmit_packet, which
// busy-waits on DIO0 for up to 4000 ms with no yield and no watchdog feed. The
// loop task's watchdog is 5000 ms (panic), fed once per iteration, so a single
// stuck transmit stalls the loop up to ~4 s but leaves ~1 s of margin — a
// liveness hit to API/OTA, not a reboot. send_next() issues exactly one
// send_packet per call, and poll() calls it at most once per iteration (the
// next frame is gated behind kInterFrameGapMs into a later iteration). Do not
// issue a second synchronous transmit in one iteration, and do not lower the
// watchdog below the transmit timeout: either turns the stall into a panic
// reboot. See docs/hardware.md, "Transmit timing and the task watchdog", and
// issue #13.
//
// BUSY (issue #61). ESPHome 2026.12 refuses a send while the radio still holds
// a received packet; the radio's own next loop() delivers that packet and
// returns to idle. Nothing went on air, so the frame that was refused is
// offered again on a later poll — the phase is restored to the one poll()
// re-enters (SendingFrame1, Gap1 or Gap2) and frames_sent_ is unchanged, so a
// frame that went out is never repeated. The wait is bounded per frame: a
// frame may be offered until one inter-frame gap past the time it was due,
// and a refusal at or after that is a Fault, exactly as before, so the core's
// bounded RadioRecovery still owns a radio that stays busy. Three frames each
// slipping their full allowance stretch the burst by at most
// 3 * kInterFrameGapMs, far inside kTxBurstWatchdogMs. The next gap is
// measured from when a frame actually went out, so on-air frames are never
// closer than kInterFrameGapMs. Each offer is still one call per poll, so the
// one-transmit-per-iteration invariant above is unchanged; a refused offer
// does not transmit or block.
std::optional<BurstEvent> BurstTransmitter::send_next(MonotonicMs now_ms) {
  if (!request_) return std::nullopt;
  const auto waiting_phase = phase_;
  const MonotonicMs due_ms =
      frames_sent_ == 0 ? started_ms_ : next_frame_ms_.value_or(started_ms_);
  phase_ = frames_sent_ == 0 ? BurstPhase::SendingFrame1
      : frames_sent_ == 1 ? BurstPhase::SendingFrame2
                          : BurstPhase::SendingFrame3;
  const auto result = radio_.send_packet(request_->payload);
  if (result == RadioSendResult::Busy &&
      now_ms < saturating_add(due_ms, kInterFrameGapMs)) {
    phase_ = waiting_phase;
    if (busy_deferrals_ < std::numeric_limits<std::uint8_t>::max())
      ++busy_deferrals_;
    return std::nullopt;
  }
  if (result != RadioSendResult::Sent) {
    phase_ = BurstPhase::Fault;
    return BurstFault{request_->token};
  }
  ++frames_sent_;
  if (frames_sent_ == 3) {
    phase_ = BurstPhase::Complete;
    next_frame_ms_.reset();
    return BurstComplete{request_->token};
  }
  next_frame_ms_ = saturating_add(now_ms, kInterFrameGapMs);
  phase_ = frames_sent_ == 1 ? BurstPhase::Gap1 : BurstPhase::Gap2;
  return std::nullopt;
}

void BurstTransmitter::clear() {
  request_.reset();
  phase_ = BurstPhase::Idle;
  frames_sent_ = 0;
  next_frame_ms_.reset();
  busy_deferrals_ = 0;
}

}  // namespace quietcool
