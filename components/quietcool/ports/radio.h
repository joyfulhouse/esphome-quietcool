#pragma once

#include "quietcool/core/core_types.h"

namespace quietcool {

// Busy: the radio refused this send without transmitting because it is still
// holding a received packet (or is otherwise not idle) and will release it on
// its own next loop. ESPHome 2026.12 returns SX127X_ERROR_BUSY /
// SX126X_ERROR_BUSY for this; earlier releases overwrote the held packet and
// transmitted, so they never produce it. Nothing went on air, so the frame may
// be offered again later (BurstTransmitter bounds how long), unlike Fault,
// which needs a radio reset (issue #61).
enum class RadioSendResult : std::uint8_t { Sent, Rejected, Fault, Busy };
enum class RadioRecoveryResult : std::uint8_t { Recovered, Fault };

class Radio {
 public:
  virtual ~Radio();
  virtual RadioSendResult send_packet(const FrameBytes& payload) = 0;
  virtual RadioRecoveryResult recover() = 0;
};

}  // namespace quietcool
