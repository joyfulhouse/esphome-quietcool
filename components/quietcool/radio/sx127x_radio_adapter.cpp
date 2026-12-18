#include "sx127x_radio_adapter.h"

#ifdef QUIETCOOL_USE_SX127X
#include <vector>

#include "esphome/core/version.h"

namespace esphome::quietcool {
namespace {

// ESPHome 2026.12.0 renamed the SX127X result enumerators (NONE ->
// SX127X_ERROR_NONE, INVALID_PARAMS -> SX127X_ERROR_INVALID_PARAMS) without
// changing their values or the blocking transmit_packet() contract. Every
// other result, including the NOT_READY/BUSY/CANCELLED codes, stays a Fault.
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 12, 0)
constexpr auto kTxSent = sx127x::SX127xError::SX127X_ERROR_NONE;
constexpr auto kTxRejected = sx127x::SX127xError::SX127X_ERROR_INVALID_PARAMS;
#else
constexpr auto kTxSent = sx127x::SX127xError::NONE;
constexpr auto kTxRejected = sx127x::SX127xError::INVALID_PARAMS;
#endif

}  // namespace

::quietcool::RadioSendResult Sx127xRadioAdapter::send_packet(
    const ::quietcool::FrameBytes& payload) {
  const std::vector<std::uint8_t> packet(payload.bytes.begin(),
                                         payload.bytes.end());
  const auto result = radio_.transmit_packet(packet);
  if (result == kTxSent)
    return ::quietcool::RadioSendResult::Sent;
  if (result == kTxRejected)
    return ::quietcool::RadioSendResult::Rejected;
  return ::quietcool::RadioSendResult::Fault;
}

::quietcool::RadioRecoveryResult Sx127xRadioAdapter::recover() {
  radio_.configure();
  return radio_.is_failed() ? ::quietcool::RadioRecoveryResult::Fault
                            : ::quietcool::RadioRecoveryResult::Recovered;
}

}  // namespace esphome::quietcool
#endif
