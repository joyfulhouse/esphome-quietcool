#pragma once

// Host stub of ESPHome's Action. Only the pure virtual play() is modelled: its
// signature, `virtual void play(const Ts &...x) = 0`, is the contract
// QuietCoolOnPacketAction overrides, and it is the same in ESPHome 2026.11 and
// 2026.12. What changed in 2026.12 is the Ts the radio packet trigger supplies
// (see adapter/on_packet_action_test.cpp).

namespace esphome {

template<typename... Ts> class Action {
 public:
  virtual ~Action() = default;
  virtual void play(const Ts &...x) = 0;
};

}  // namespace esphome
