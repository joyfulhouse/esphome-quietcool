#include "sx126x_radio_adapter.h"

#ifdef QUIETCOOL_USE_SX126X
#include <vector>

#include "esphome/core/version.h"

namespace esphome::quietcool {
namespace {

// ESPHome 2026.12.0 renamed the SX126X result enumerators (NONE ->
// SX126X_ERROR_NONE, INVALID_PARAMS -> SX126X_ERROR_INVALID_PARAMS) without
// changing their values or the blocking transmit_packet() contract. Every
// other result, including the NOT_READY/BUSY/CANCELLED codes, stays a Fault.
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 12, 0)
constexpr auto kTxSent = sx126x::SX126xError::SX126X_ERROR_NONE;
constexpr auto kTxRejected = sx126x::SX126xError::SX126X_ERROR_INVALID_PARAMS;
#else
constexpr auto kTxSent = sx126x::SX126xError::NONE;
constexpr auto kTxRejected = sx126x::SX126xError::INVALID_PARAMS;
#endif

}  // namespace

::quietcool::RadioSendResult Sx126xRadioAdapter::send_packet(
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

::quietcool::RadioRecoveryResult Sx126xRadioAdapter::recover() {
  radio_.configure();
  return radio_.is_failed() ? ::quietcool::RadioRecoveryResult::Fault
                            : ::quietcool::RadioRecoveryResult::Recovered;
}

}  // namespace esphome::quietcool
#endif
