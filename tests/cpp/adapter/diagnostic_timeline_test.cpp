// Opt-in field diagnostics: the event timeline (issues #40, #50) and the
// speed-band text (issue #46). The formatting is pure and tested directly;
// the wiring is tested through the real component, real core and real
// BurstTransmitter, with only ESPHome's entity surface stubbed.

#include "quietcool/esphome/quietcool_component.h"

#include "quietcool/esphome/diagnostic_format.h"
#include "quietcool/esphome/diagnostic_timeline.h"

#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

#include "support/test.h"
#include "support/test_doubles.h"

#include <array>
#include <cstdint>
#include <string>

namespace esphome::quietcool {
namespace {

using ::quietcool::SpeedCapability;
using ::quietcool::TxReason;

constexpr std::uint32_t kSenderSeed = 0xCB004739U;
constexpr std::uint32_t kPreferenceKey = 0x51434332U;
constexpr std::uint32_t kJitterSeed = 0x51434332U;

class ScopedPreferences final {
 public:
  ScopedPreferences() {
    previous_ = global_preferences;
    global_preferences = &preferences_;
  }
  ~ScopedPreferences() { global_preferences = previous_; }

 private:
  ESPPreferences preferences_;
  ESPPreferences* previous_{nullptr};
};

bool contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

// --- pure timeline ---------------------------------------------------------

QC_TEST("timeline", "renders the wall-switch sequence in one line, newest last") {
  DiagnosticTimeline timeline;
  // The #40/#50 sequence: wake 66 66 x3, the switch command 4 s later, the
  // fan's reply in a local window, Confirmed Off, then a recovery query.
  timeline.note_wake(812034);
  timeline.note_wake(812136);
  timeline.note_wake(812238);
  timeline.note_heard_state(816050, 0xB2, false);
  timeline.note_heard_state(816520, 0xB1, true);
  timeline.note_confirmed_off(816600, false);
  timeline.note_tx(827100, TxReason::RecoveryQueryInitial, 0x66, true);
  QC_CHECK_EQ(timeline.text(),
              std::string("812.034 wake x3; 816.050 rx B2; 816.520 rx B1*; "
                          "816.600 coff=0; 827.100 tx rq"));
  QC_CHECK_EQ(timeline.last_entry(), std::string("827.100 tx rq"));
}

QC_TEST("timeline", "repeats collapse only inside the burst silence") {
  DiagnosticTimeline timeline;
  timeline.note_heard_state(1000, 0x92, false);
  timeline.note_heard_state(1000 + DiagnosticTimeline::kRepeatWindowMs, 0x92,
                            false);
  // A gap longer than the silence is a new press, not the same burst.
  timeline.note_heard_state(1001 + 2 * DiagnosticTimeline::kRepeatWindowMs,
                            0x92, false);
  // A different byte is always its own entry.
  timeline.note_heard_state(1002 + 2 * DiagnosticTimeline::kRepeatWindowMs,
                            0x12, false);
  QC_CHECK_EQ(timeline.size(), 3U);
  QC_CHECK_EQ(timeline.text(),
              std::string("1.000 rx 92 x2; 1.601 rx 92; 1.602 rx 12"));
}

QC_TEST("timeline", "labels every transmit reason and marks a faulted burst") {
  DiagnosticTimeline timeline;
  timeline.note_tx(1000, TxReason::BootQuery, 0x66, true);
  timeline.note_tx(2000, TxReason::HeartbeatQuery, 0x66, true);
  timeline.note_tx(3000, TxReason::ManualQuery, 0x66, true);
  timeline.note_tx(4000, TxReason::TransactionFallbackQuery, 0x66, true);
  timeline.note_tx(5000, TxReason::RecoveryQueryRetry, 0x66, true);
  timeline.note_tx(6000, TxReason::TimerExpiryRecoveryQuery, 0x66, true);
  timeline.note_tx(7000, TxReason::TransactionCommand, 0xB1, true);
  timeline.note_tx(8000, TxReason::TransactionCommand, 0x90, false);
  QC_CHECK_EQ(timeline.text(),
              std::string("1.000 tx boot; 2.000 tx hb; 3.000 tx mq; "
                          "4.000 tx fq; 5.000 tx rq; 6.000 tx rq; "
                          "7.000 tx B1; 8.000 tx 90!"));
}

QC_TEST("timeline", "confirmed off records only changes") {
  DiagnosticTimeline timeline;
  QC_CHECK(timeline.note_confirmed_off(10, false));
  QC_CHECK(!timeline.note_confirmed_off(20, false));
  QC_CHECK(timeline.note_confirmed_off(30, true));
  QC_CHECK(!timeline.note_confirmed_off(40, true));
  QC_CHECK(timeline.note_confirmed_off(50, false));
  QC_CHECK_EQ(timeline.text(),
              std::string("0.010 coff=0; 0.030 coff=1; 0.050 coff=0"));
}

QC_TEST("timeline", "keeps the newest events within Home Assistant's 255 chars") {
  DiagnosticTimeline timeline;
  // Large uptimes give the longest timestamps (about 11.5 days here).
  for (std::uint32_t index = 0; index < 60; ++index)
    timeline.note_heard_state(1000000000ULL + index * 1000ULL,
                              static_cast<std::uint8_t>(index), true);
  const auto text = timeline.text();
  QC_CHECK(text.size() <= DiagnosticTimeline::kMaxTextLength);
  QC_CHECK(text.size() > DiagnosticTimeline::kMaxTextLength - 30);
  // Newest kept, oldest dropped.
  QC_CHECK(contains(text, "1000059.000 rx 3B*"));
  QC_CHECK(!contains(text, "1000000.000"));
  QC_CHECK_EQ(timeline.size(), DiagnosticTimeline::kMaxEntries);
  // The text never carries a sender ID or other identifiers: only uptime,
  // the fixed labels and single state bytes.
  QC_CHECK(!contains(text, "CB"));
}

QC_TEST("timeline", "an empty timeline renders empty") {
  DiagnosticTimeline timeline;
  QC_CHECK_EQ(timeline.text(), std::string());
  QC_CHECK_EQ(timeline.last_entry(), std::string());
}

// --- pure speed band (#46) -------------------------------------------------

QC_TEST("speed_band", "shows capability, listed count and Home Assistant's step") {
  QC_CHECK_EQ(format_speed_band(SpeedCapability::Three, 3),
              std::string("capability 3, listed 3, step 33.33%"));
  QC_CHECK_EQ(format_speed_band(SpeedCapability::Three, 2),
              std::string("capability 3, listed 2, step 50.00%"));
  QC_CHECK_EQ(format_speed_band(SpeedCapability::Two, 2),
              std::string("capability 2, listed 2, step 50.00%"));
  QC_CHECK_EQ(format_speed_band(std::nullopt, 3),
              std::string("capability unknown, listed 3, step 33.33%"));
  QC_CHECK_EQ(format_speed_band(SpeedCapability::One, 1),
              std::string("capability 1, listed 1, step 100.00%"));
}

// --- wiring through the real component -------------------------------------

void loop_for(QuietCoolComponent& component, std::size_t passes,
              std::uint32_t step_ms = 10) {
  for (std::size_t pass = 0; pass < passes; ++pass) {
    host_test::advance_millis(step_ms);
    component.call_loop();
  }
}

void feed(QuietCoolComponent& component, std::uint8_t byte4,
          std::uint8_t byte5) {
  const std::array<std::uint8_t, 6> frame{0xCB, 0x00, 0x47, 0x39, byte4, byte5};
  component.on_radio_packet(::quietcool::ByteView(frame.data(), frame.size()));
}

QC_TEST("timeline", "without the sensor configured nothing is recorded") {
  ScopedPreferences preferences;
  ::quietcool::test::FakeRadio radio;
  QuietCoolComponent component(&radio, kSenderSeed, kPreferenceKey,
                               kJitterSeed);
  host_test::set_millis(0);
  component.setup();
  loop_for(component, 30);
  feed(component, 0x66, 0x66);
  QC_CHECK_EQ(component.event_timeline().size(), 0U);
}

QC_TEST("timeline", "records the boot query on air, a reply in its window and a wake") {
  ScopedPreferences preferences;
  ::quietcool::test::FakeRadio radio;
  QuietCoolComponent component(&radio, kSenderSeed, kPreferenceKey,
                               kJitterSeed);
  text_sensor::TextSensor timeline;
  component.set_event_timeline_sensor(&timeline);
  host_test::set_millis(0);
  component.setup();
  // The boot query goes out as one burst; it is recorded once, when the
  // burst completes.
  loop_for(component, 30);
  QC_CHECK_EQ(radio.packets().size(), 3U);
  QC_CHECK(contains(timeline.state(), "tx boot"));
  QC_CHECK(!contains(timeline.state(), "tx boot x"));
  // A fan reply heard while the boot query's response window is open is
  // marked as heard in a local window.
  QC_CHECK_EQ(component.snapshot().state,
              ::quietcool::CoordinatorState::BootResponseListening);
  // Before any evidence, Fan Confirmed Off reads off: recorded once.
  QC_CHECK(contains(timeline.state(), "coff=0"));
  // Two matching Off replies inside the boot window's acceptance (300-1100 ms
  // after the query started) confirm Off, which the timeline records as the
  // Confirmed Off edge the threads ask about.
  loop_for(component, 20);
  QC_CHECK_EQ(component.snapshot().state,
              ::quietcool::CoordinatorState::BootResponseListening);
  feed(component, 0xD0, 0xD0);
  QC_CHECK(contains(timeline.state(), "rx D0*"));
  loop_for(component, 7);
  feed(component, 0xD0, 0xD0);
  QC_CHECK(contains(timeline.state(), "rx D0* x2"));
  loop_for(component, 300);
  QC_CHECK(contains(timeline.state(), "coff=1"));
  // A 66 66 heard under the paired ID is the OEM wake.
  loop_for(component, 400);
  feed(component, 0x66, 0x66);
  // The whole block, as a reporter would paste it: the heard wake withdraws
  // confirmed authority, so Confirmed Off drops in the same instant.
  QC_CHECK_EQ(timeline.state(),
              std::string("0.000 coff=0; 0.120 tx boot; 0.500 rx D0* x2; "
                          "0.570 coff=1; 7.570 wake; 7.570 coff=0"));
  // Sanitized: no sender ID bytes in the published text.
  QC_CHECK(!contains(timeline.state(), "CB"));
}

QC_TEST("timeline", "a burst refused before any frame is not recorded as a transmission") {
  ScopedPreferences preferences;
  ::quietcool::test::FakeRadio radio;
  radio.push_result(::quietcool::RadioSendResult::Fault);
  QuietCoolComponent component(&radio, kSenderSeed, kPreferenceKey,
                               kJitterSeed);
  text_sensor::TextSensor timeline;
  component.set_event_timeline_sensor(&timeline);
  host_test::set_millis(0);
  component.setup();
  loop_for(component, 3);
  // Frame 1 faulted: nothing went on air, so no "tx" entry for it.
  QC_CHECK(!contains(timeline.state(), "tx boot!"));
}

// #61/#62: a burst revoked while frame 1 waits out BUSY never went on air, so
// the timeline must not record it — not then, and not against a later burst.
QC_TEST("timeline", "a burst revoked during a busy wait is not recorded") {
  ScopedPreferences preferences;
  ::quietcool::test::FakeRadio radio;
  radio.push_result(::quietcool::RadioSendResult::Busy);
  QuietCoolComponent component(&radio, kSenderSeed, kPreferenceKey,
                               kJitterSeed);
  text_sensor::TextSensor timeline;
  component.set_event_timeline_sensor(&timeline);
  host_test::set_millis(0);
  component.setup();
  for (std::size_t pass = 0; pass < 20 && radio.packets().empty(); ++pass)
    loop_for(component, 1, 1);
  QC_CHECK_EQ(radio.packets().size(), 1U);  // the refused offer
  feed(component, 0x66, 0x66);  // the held OEM query; the core revokes
  QC_CHECK_EQ(component.snapshot().state,
              ::quietcool::CoordinatorState::OemHoldoff);
  loop_for(component, 20);
  QC_CHECK_EQ(radio.packets().size(), 1U);
  QC_CHECK(!contains(timeline.state(), "tx boot"));
  QC_CHECK(contains(timeline.state(), "wake"));
}

QC_TEST("speed_band", "publishes through the component only on change") {
  ScopedPreferences preferences;
  ::quietcool::test::FakeRadio radio;
  QuietCoolComponent component(&radio, kSenderSeed, kPreferenceKey,
                               kJitterSeed);
  text_sensor::TextSensor band;
  component.set_speed_band_sensor(&band);
  component.publish_speed_band(SpeedCapability::Three, 3);
  component.publish_speed_band(SpeedCapability::Three, 3);
  component.publish_speed_band(SpeedCapability::Three, 2);
  QC_CHECK_EQ(band.published().size(), 2U);
  QC_CHECK_EQ(band.state(), std::string("capability 3, listed 2, step 50.00%"));
}

}  // namespace
}  // namespace esphome::quietcool
