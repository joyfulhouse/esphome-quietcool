#pragma once

#include "quietcool/core/core_types.h"
#include "quietcool/ports/clock.h"
#include "quietcool/ports/radio.h"

namespace quietcool {

enum class BurstPhase : std::uint8_t {
  Idle, Accepted, SendingFrame1, Gap1, SendingFrame2, Gap2, SendingFrame3,
  Complete, Fault
};
enum class TxAcceptResult : std::uint8_t { Accepted, Busy };
struct BurstStarted final { TxToken token; };
struct BurstComplete final { TxToken token; };
struct BurstRejected final { TxToken token; };
struct BurstFault final { TxToken token; };
using BurstEvent = std::variant<BurstStarted, BurstComplete, BurstRejected,
                                BurstFault>;
struct BurstSnapshot final {
  BurstPhase phase;
  std::optional<TxToken> token;
  std::uint8_t frames_sent;
  std::optional<MonotonicMs> next_frame_ms;
  // Sends of this burst the radio refused as Busy and that were offered again
  // (issue #61). Zero on ESPHome before 2026.12, which never refuses as Busy.
  std::uint8_t busy_deferrals;
};

class BurstTransmitter final {
 public:
  BurstTransmitter(Clock& clock, Radio& radio) : clock_(clock), radio_(radio) {}
  TxAcceptResult accept(const TxRequest& request);
  std::optional<BurstEvent> poll();
  std::optional<BurstEvent> poll(MonotonicMs now_ms);
  bool revoke_if_unstarted(TxToken token);
  BurstSnapshot snapshot() const;
 private:
  std::optional<BurstEvent> send_next(MonotonicMs now_ms);
  void clear();
  Clock& clock_;
  Radio& radio_;
  std::optional<TxRequest> request_;
  BurstPhase phase_{BurstPhase::Idle};
  std::uint8_t frames_sent_{0};
  std::optional<MonotonicMs> next_frame_ms_;
  // When frame 1 became due: the poll that emitted BurstStarted, which is
  // also the core's burst-watchdog anchor. Frames 2 and 3 are due at
  // next_frame_ms_.
  MonotonicMs started_ms_{0};
  std::uint8_t busy_deferrals_{0};
};

}  // namespace quietcool
