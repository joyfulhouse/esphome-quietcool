#include "diagnostic_timeline.h"

#include <cstdio>
#include <cstring>

namespace esphome::quietcool {
namespace {

const char* tx_label(::quietcool::TxReason reason) {
  switch (reason) {
    // The query the wall-switch threads are about: recovery after heard OEM
    // activity, its retry, and the timer-expiry recovery query.
    case ::quietcool::TxReason::RecoveryQueryInitial:
    case ::quietcool::TxReason::RecoveryQueryRetry:
    case ::quietcool::TxReason::TimerExpiryRecoveryQuery:
      return "tx rq";
    case ::quietcool::TxReason::HeartbeatQuery: return "tx hb";
    case ::quietcool::TxReason::BootQuery: return "tx boot";
    case ::quietcool::TxReason::ManualQuery: return "tx mq";
    case ::quietcool::TxReason::TransactionFallbackQuery: return "tx fq";
    case ::quietcool::TxReason::TransactionCommand: return nullptr;
  }
  return "tx ?";
}

}  // namespace

void DiagnosticTimeline::note_wake(::quietcool::MonotonicMs now_ms) {
  push(now_ms, "wake");
}

void DiagnosticTimeline::note_heard_state(::quietcool::MonotonicMs now_ms,
                                          std::uint8_t state_byte,
                                          bool in_local_window) {
  char label[12];
  std::snprintf(label, sizeof(label), "rx %02X%s",
                static_cast<unsigned>(state_byte), in_local_window ? "*" : "");
  push(now_ms, label);
}

void DiagnosticTimeline::note_tx(::quietcool::MonotonicMs now_ms,
                                 ::quietcool::TxReason reason,
                                 std::uint8_t command_byte, bool completed) {
  char label[12];
  const char* fixed = tx_label(reason);
  if (fixed != nullptr)
    std::snprintf(label, sizeof(label), "%s%s", fixed, completed ? "" : "!");
  else
    std::snprintf(label, sizeof(label), "tx %02X%s",
                  static_cast<unsigned>(command_byte), completed ? "" : "!");
  push(now_ms, label);
}

bool DiagnosticTimeline::note_confirmed_off(::quietcool::MonotonicMs now_ms,
                                            bool confirmed_off) {
  if (confirmed_off_known_ && confirmed_off_ == confirmed_off) return false;
  confirmed_off_known_ = true;
  confirmed_off_ = confirmed_off;
  push(now_ms, confirmed_off ? "coff=1" : "coff=0");
  return true;
}

void DiagnosticTimeline::push(::quietcool::MonotonicMs now_ms,
                              const char* label) {
  if (count_ > 0) {
    Entry& newest = entries_[(head_ + count_ - 1) % kMaxEntries];
    if (std::strncmp(newest.label.data(), label, newest.label.size()) == 0 &&
        now_ms >= newest.last_ms &&
        now_ms - newest.last_ms <= kRepeatWindowMs) {
      if (newest.repeats < UINT16_MAX) ++newest.repeats;
      newest.last_ms = now_ms;
      return;
    }
  }
  Entry entry;
  entry.ms = now_ms;
  entry.last_ms = now_ms;
  std::snprintf(entry.label.data(), entry.label.size(), "%s", label);
  if (count_ < kMaxEntries) {
    entries_[(head_ + count_) % kMaxEntries] = entry;
    ++count_;
  } else {
    entries_[head_] = entry;
    head_ = (head_ + 1) % kMaxEntries;
  }
}

const DiagnosticTimeline::Entry& DiagnosticTimeline::at(
    std::size_t index) const {
  return entries_[(head_ + index) % kMaxEntries];
}

std::string DiagnosticTimeline::render(const Entry& entry) {
  // Uptime in seconds with milliseconds, e.g. "812.034 rx B2 x3".
  char text[48];
  const auto seconds = static_cast<unsigned long long>(entry.ms / 1000U);
  const auto millis = static_cast<unsigned>(entry.ms % 1000U);
  if (entry.repeats > 1)
    std::snprintf(text, sizeof(text), "%llu.%03u %s x%u", seconds, millis,
                  entry.label.data(), static_cast<unsigned>(entry.repeats));
  else
    std::snprintf(text, sizeof(text), "%llu.%03u %s", seconds, millis,
                  entry.label.data());
  return text;
}

std::string DiagnosticTimeline::text() const {
  // Walk back from the newest entry while the whole line still fits, so the
  // newest events are the ones kept.
  std::size_t first = count_;
  std::size_t length = 0;
  while (first > 0) {
    const std::size_t add =
        render(at(first - 1)).size() + (length == 0 ? 0 : 2);
    if (length + add > kMaxTextLength) break;
    length += add;
    --first;
  }
  std::string out;
  out.reserve(length);
  for (std::size_t index = first; index < count_; ++index) {
    if (!out.empty()) out += "; ";
    out += render(at(index));
  }
  return out;
}

std::string DiagnosticTimeline::last_entry() const {
  if (count_ == 0) return {};
  return render(at(count_ - 1));
}

}  // namespace esphome::quietcool
