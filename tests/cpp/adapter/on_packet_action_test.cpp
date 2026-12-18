// quietcool.on_packet against both radio packet trigger signatures.
//
// Codegen instantiates QuietCoolOnPacketAction with the sx127x/sx126x
// on_packet trigger's own argument list. ESPHome 2026.12 changed that list from
// (std::vector<uint8_t>, float, float) to (esphome::ByteView, float, float),
// where esphome::ByteView is a std::span<const uint8_t> that converts to
// std::vector. An action whose play() named std::vector no longer overrode
// Action::play on 2026.12, so every config using quietcool.on_packet failed to
// compile. Both instantiations below must compile and hand the exact bytes to
// the component; the counters prove the frame reached FrameCodec intact.

#include "quietcool/esphome/automation.h"

#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

#include "support/test.h"
#include "support/test_doubles.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace esphome::quietcool {
namespace {

constexpr std::uint32_t kSenderSeed = 0xCB004739U;
constexpr std::uint32_t kPreferenceKey = 0x51434332U;
constexpr std::uint32_t kJitterSeed = 0x51434332U;

// The surface of ESPHome 2026.12's esphome::ByteView that the action may rely
// on: a read-only view with data()/size() that is NOT a std::vector. (The real
// class derives from std::span, which this C++17 suite cannot name.)
class SpanLikePacket final {
 public:
  SpanLikePacket(const std::uint8_t* data, std::size_t size)
      : data_(data), size_(size) {}
  const std::uint8_t* data() const { return data_; }
  std::size_t size() const { return size_; }
  operator std::vector<std::uint8_t>() const {  // NOLINT: mirrors ESPHome
    return {data_, data_ + size_};
  }

 private:
  const std::uint8_t* data_;
  std::size_t size_;
};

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

// The exact OEM query for kSenderSeed: FrameCodec::decode_strict accepts it.
constexpr std::array<std::uint8_t, 6> kQuery{0xCB, 0x00, 0x47, 0x39, 0x66,
                                             0x66};
// One byte short: decode_strict rejects every length other than 6.
constexpr std::array<std::uint8_t, 5> kShort{0xCB, 0x00, 0x47, 0x39, 0x66};

QC_TEST("on_packet_action", "vector trigger signature (ESPHome <= 2026.11)") {
  ScopedPreferences preferences;
  ::quietcool::test::FakeRadio radio;
  QuietCoolComponent component(&radio, kSenderSeed, kPreferenceKey,
                               kJitterSeed);
  host_test::set_millis(0);
  component.setup();

  QuietCoolOnPacketAction<std::vector<std::uint8_t>, float, float> action(
      &component);
  Action<std::vector<std::uint8_t>, float, float>& base = action;
  base.play(std::vector<std::uint8_t>(kQuery.begin(), kQuery.end()), -80.0f,
            5.0f);
  QC_CHECK_EQ(component.rx_valid_count(), std::uint32_t(1));
  base.play(std::vector<std::uint8_t>(kShort.begin(), kShort.end()), -80.0f,
            5.0f);
  QC_CHECK_EQ(component.rx_rejected_count(), std::uint32_t(1));
  QC_CHECK_EQ(component.rx_valid_count(), std::uint32_t(1));
}

QC_TEST("on_packet_action", "byte view trigger signature (ESPHome 2026.12)") {
  ScopedPreferences preferences;
  ::quietcool::test::FakeRadio radio;
  QuietCoolComponent component(&radio, kSenderSeed, kPreferenceKey,
                               kJitterSeed);
  host_test::set_millis(0);
  component.setup();

  QuietCoolOnPacketAction<SpanLikePacket, float, float> action(&component);
  Action<SpanLikePacket, float, float>& base = action;
  base.play(SpanLikePacket(kQuery.data(), kQuery.size()), -80.0f, 5.0f);
  QC_CHECK_EQ(component.rx_valid_count(), std::uint32_t(1));
  base.play(SpanLikePacket(kShort.data(), kShort.size()), -80.0f, 5.0f);
  QC_CHECK_EQ(component.rx_rejected_count(), std::uint32_t(1));
  QC_CHECK_EQ(component.rx_valid_count(), std::uint32_t(1));
}

}  // namespace
}  // namespace esphome::quietcool
