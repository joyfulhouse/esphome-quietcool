#pragma once

#include "quietcool_component.h"

#include "esphome/core/automation.h"

#include <type_traits>
#include <utility>
#include <vector>

namespace esphome::quietcool {

// Codegen instantiates this action with the radio packet trigger's own
// argument list, so play() must not name the packet type: ESPHome 2026.12
// changed the sx127x/sx126x trigger from (std::vector<uint8_t>, float, float)
// to (esphome::ByteView, float, float), and an override spelled with
// std::vector stopped overriding, failing every build on that release. Any
// contiguous byte container with data()/size() is accepted; the bytes are only
// viewed for the duration of the call, as on_radio_packet requires.
template<typename... Ts> class QuietCoolOnPacketAction : public Action<Ts...> {
  static_assert(sizeof...(Ts) >= 1,
                "quietcool.on_packet needs the radio packet as its first argument");

 public:
  explicit QuietCoolOnPacketAction(QuietCoolComponent* controller)
      : controller_(controller) {}

  void play(const Ts&... x) override { this->deliver_(x...); }

 private:
  template<typename Packet, typename... Rest>
  void deliver_(const Packet& packet, const Rest&... /* rssi, snr */) {
    controller_->on_radio_packet(
        ::quietcool::ByteView(packet.data(), packet.size()));
  }

  QuietCoolComponent* controller_;
};

}  // namespace esphome::quietcool
