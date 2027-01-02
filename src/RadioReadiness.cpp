#include "RadioReadiness.h"

float radioFrequencyMHz(uint32_t freqWord) {
  return freqWord * (26.0f / 65536.0f);
}

bool radioSettingsKept(const radio_readings_t &r, float requestedMHz) {
  const float actual = radioFrequencyMHz(r.freqWord);
  return r.iocfg0 == 0x0D && r.iocfg2 == 0x0D && (r.pktctrl0 & 0x30) == 0x30 &&
    (r.mdmcfg2 & 0x70) == 0x30 &&
    // FS_AUTOCAL from idle, PA_POWER 1 and the power of "on".  After a reset the
    // radio doesn't calibrate and "on" is no carrier.
    (r.mcsm0 & 0x30) == 0x10 && (r.frend0 & 0x07) == 0x01 && r.paOn == r.paSet &&
    actual > requestedMHz - 0.01f && actual < requestedMHz + 0.01f;
}

static bool isCC1101(const radio_readings_t &r) { return r.partnum == 0 && r.version != 0 && r.version != 0xFF; }

const char *radioFaultText(radio_fault_t fault, bool integratedRadio) {
  switch(fault) {
    case radio_fault_t::pins: return "The radio is on a pin this chip can't use: pick another pin";
    case radio_fault_t::frequency: return "This board's radio can't use the frequency set";
    case radio_fault_t::not_responding: return "The radio is not responding: check its wiring and power";
    case radio_fault_t::settings: return "The radio did not keep its settings";
    case radio_fault_t::receive: return radioSends(integratedRadio, fault) ?
      "The radio does not switch to receiving: commands are still sent, but remotes are not heard" :
      "The radio does not switch to receiving";
    case radio_fault_t::transmit: return "The radio does not switch to transmitting";
    case radio_fault_t::hung: return "The radio setup was interrupted on the last boots: save the radio settings to try again";
    default: return "";
  }
}

// Whether every register read the same: what a bus with no chip on it gives.
static bool allRead(const radio_readings_t &r, uint8_t v) {
  const uint32_t freq = (static_cast<uint32_t>(v) << 16) | (static_cast<uint32_t>(v) << 8) | v;
  return r.iocfg0 == v && r.iocfg2 == v && r.pktctrl0 == v && r.mdmcfg2 == v && r.freqWord == freq;
}

radio_fault_t radioSetupFault(bool answered, const radio_readings_t &r, float requestedMHz, bool integratedRadio) {
  if(!answered || allRead(r, 0) || allRead(r, 0xFF)) return radio_fault_t::not_responding;
  if(integratedRadio && !isCC1101(r)) return radio_fault_t::not_responding;
  return radioSettingsKept(r, requestedMHz) ? radio_fault_t::none : radio_fault_t::settings;
}

bool radioFaultRecoverable(radio_fault_t fault) {
  return fault == radio_fault_t::not_responding || fault == radio_fault_t::settings ||
    fault == radio_fault_t::receive || fault == radio_fault_t::transmit;
}

bool radioSends(bool integratedRadio, radio_fault_t fault) {
  return fault == radio_fault_t::none || (fault == radio_fault_t::receive && !integratedRadio);
}

uint32_t radioRecoveryWait(radio_fault_t fault, bool asked, uint32_t sinceLast) {
  if(!radioFaultRecoverable(fault)) return RADIO_RECOVERY_NEVER;
  const uint32_t interval = asked ? RADIO_RECOVERY_ASKED_MS : RADIO_RECOVERY_MS;
  return sinceLast >= interval ? 0 : interval - sinceLast;
}

uint32_t radioCheckWait(bool enabled, radio_fault_t fault, uint32_t sinceLast) {
  if(!enabled || fault != radio_fault_t::none) return RADIO_RECOVERY_NEVER;
  return sinceLast >= RADIO_CHECK_MS ? 0 : RADIO_CHECK_MS - sinceLast;
}

radio_fault_t radioIdleFault(radio_fault_t setupFault, uint8_t marcstate) {
  if(setupFault != radio_fault_t::none) return setupFault;
  const uint8_t state = marcstate & 0x1F;
  return state >= RADIO_MARCSTATE_RX && state <= RADIO_MARCSTATE_RX_LAST ? radio_fault_t::none : radio_fault_t::receive;
}

bool radioJobComplete(bool allSent, radio_fault_t sentFault) { return allSent && sentFault == radio_fault_t::none; }

bool radioIsTransmitting(uint8_t marcstate) { return (marcstate & 0x1F) == RADIO_MARCSTATE_TX; }

rx_outcome_t radioRxOutcome(uint8_t marcstate, uint8_t attempt, uint8_t maxAttempts) {
  if((marcstate & 0x1F) == RADIO_MARCSTATE_RX) return rx_outcome_t::ready;
  return attempt + 1 < maxAttempts ? rx_outcome_t::retry : rx_outcome_t::unavailable;
}

radio_init_step_t radioInitStep(bool lastCompleted, uint8_t hangs, uint8_t maxTries) {
  radio_init_step_t step;
  if(lastCompleted) return step;
  // Once the radio is given up no setup is tried, so a later boot can't
  // have hung in it: the count stops at maxTries.
  step.hangs = hangs < maxTries ? (uint8_t)(hangs + 1) : maxTries;
  step.init = step.hangs < maxTries;
  return step;
}

bool radioMayTransmit(bool integratedRadio, bool enabled, bool sends) {
  return sends || (!integratedRadio && !enabled);
}
bool radioTakesJob(bool integratedRadio, bool enabled, bool sends, radio_fault_t fault, bool stop, bool recoveryFailed) {
  if(radioMayTransmit(integratedRadio, enabled, sends)) return true;
  return stop && enabled && !recoveryFailed && radioFaultRecoverable(fault);
}

const char *radioRefusalReason(bool enabled, radio_fault_t fault, bool integratedRadio) {
  if(!enabled) return "The radio is disabled";
  return fault == radio_fault_t::none ? nullptr : radioFaultText(fault, integratedRadio);
}

const char *radioCommandRefusal(bool enabled, radio_fault_t fault, bool integratedRadio, bool txSuspended) {
  if(!radioMayTransmit(integratedRadio, enabled, enabled && radioSends(integratedRadio, fault)))
    return radioRefusalReason(enabled, fault, integratedRadio);
  return txSuspended ? RADIO_PAUSED : nullptr;
}

bool repeaterFrameDropped(bool txSuspended, bool mayTransmit) { return txSuspended || !mayTransmit; }

bool findUnusableRadioPin(const radio_pins_t &pins, radio_pin_usable_t usable, radio_pin_problem_t &problem) {
  // The chip drives SCK, CSN and MOSI, and GDO0 (TX) when sending.  It reads
  // MISO, and GDO2 (RX).
  const struct { const char *name; uint8_t pin; bool output; } uses[] = {
    { "SCK", pins.sck, true }, { "CSN", pins.csn, true }, { "MOSI", pins.mosi, true },
    { "MISO", pins.miso, false }, { "TX", pins.tx, true }, { "RX", pins.rx, false }
  };
  for(const auto &u : uses) {
    if(!usable(u.pin, u.output)) {
      problem.name = u.name;
      problem.pin = u.pin;
      return true;
    }
  }
  return false;
}

uint8_t firstUsableRadioPins(const radio_pins_t *choices, uint8_t count, radio_pin_usable_t usable, radio_pin_problem_t &problem) {
  for(uint8_t i = 0; i < count; i++) {
    radio_pin_problem_t bad;
    if(!findUnusableRadioPin(choices[i], usable, bad)) return i;
    if(i == 0) problem = bad;
  }
  return count > 0 ? count - 1 : 0;
}
