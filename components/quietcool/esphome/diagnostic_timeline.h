#pragma once

// Opt-in event timeline for field reports (issues #40 and #50).
//
// Those threads ask for one thing the existing diagnostics cannot give in a
// single read: the order and spacing of an OEM wake, the wall-switch command,
// the fan's reply, the controller's own transmissions (in particular the
// recovery query) and Fan Confirmed Off. Each of those is visible somewhere —
// Last Valid RX Frame, TX Count, Fan Confirmed Off — but only as the latest
// value, so a reporter has to line up three entity histories by hand.
//
// This keeps the most recent events, each with its uptime timestamp, and
// renders them as one line that fits Home Assistant's 255-character state
// limit, newest last. It holds only facts the adapter already has: the state
// byte of a heard frame, whether it was a 66 66 query, the reason and byte of
// a burst that went on air, and Confirmed Off edges. It never holds the sender
// ID or anything network-related, so the text can be pasted publicly as is.
//
// It is pure (no ESPHome types) so the formatting is host-tested directly;
// QuietCoolComponent feeds it only when the `event_timeline` text sensor is
// configured, so a build without that sensor does no work.

#include "quietcool/core/core_types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace esphome::quietcool {

class DiagnosticTimeline final {
 public:
  // Home Assistant rejects a state longer than 255 characters.
  static constexpr std::size_t kMaxTextLength = 255;
  static constexpr std::size_t kMaxEntries = 24;
  // Frames of one OEM burst arrive ~100 ms apart and the documented duplicate
  // epoch spans 300 ms (kPassiveInterBurstSilenceMs), so an identical event
  // within that silence of the previous one is the same burst: it is counted
  // ("x3") rather than given its own entry.
  static constexpr ::quietcool::MonotonicMs kRepeatWindowMs =
      ::quietcool::kPassiveInterBurstSilenceMs;

  // A 66 66 query heard under the paired sender ID: the OEM remote's wake or
  // query (the controller never hears its own transmissions).
  void note_wake(::quietcool::MonotonicMs now_ms);
  // A strictly valid state frame heard under the paired sender ID. Whether it
  // is a wall-switch command or the fan's reply is not decided here; the byte
  // and the timing are what a reader needs. `in_local_window` marks a frame
  // that arrived while the controller was listening for a reply to its own
  // transmission (rendered with a trailing '*').
  void note_heard_state(::quietcool::MonotonicMs now_ms, std::uint8_t state_byte,
                        bool in_local_window);
  // A burst the controller transmitted. `completed` is false for a burst that
  // faulted part-way (rendered with a trailing '!').
  void note_tx(::quietcool::MonotonicMs now_ms, ::quietcool::TxReason reason,
               std::uint8_t command_byte, bool completed);
  // The published Fan Confirmed Off value. Only changes are recorded; returns
  // whether an entry was written.
  bool note_confirmed_off(::quietcool::MonotonicMs now_ms, bool confirmed_off);

  // Newest last; the oldest entries are dropped until it fits kMaxTextLength.
  std::string text() const;
  // The newest entry alone, for the log line.
  std::string last_entry() const;
  std::size_t size() const { return count_; }

 private:
  struct Entry final {
    ::quietcool::MonotonicMs ms{0};
    ::quietcool::MonotonicMs last_ms{0};
    std::array<char, 12> label{};
    std::uint16_t repeats{1};
  };
  void push(::quietcool::MonotonicMs now_ms, const char* label);
  const Entry& at(std::size_t index) const;  // 0 = oldest held
  static std::string render(const Entry& entry);

  std::array<Entry, kMaxEntries> entries_{};
  std::size_t head_{0};  // index of the oldest held entry
  std::size_t count_{0};
  bool confirmed_off_known_{false};
  bool confirmed_off_{false};
};

}  // namespace esphome::quietcool
