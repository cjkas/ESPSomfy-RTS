#include "RadioReadiness.h"

float radioFrequencyMHz(uint32_t freqWord) {
  return freqWord * (26.0f / 65536.0f);
}

bool radioRegistersReady(const radio_readings_t &r, float requestedMHz) {
  const float actual = radioFrequencyMHz(r.freqWord);
  return r.partnum == 0 && r.version != 0 && r.version != 0xFF &&
    r.iocfg0 == 0x0D && r.iocfg2 == 0x0D && (r.pktctrl0 & 0x30) == 0x30 &&
    (r.mdmcfg2 & 0x70) == 0x30 && actual > requestedMHz - 0.01f && actual < requestedMHz + 0.01f;
}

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

bool radioMayTransmit(bool integratedRadio, bool radioAvailable) {
  return !integratedRadio || radioAvailable;
}

const char *radioRefusalReason(bool enabled, bool radioAvailable) {
  if(!enabled) return "The radio is disabled";
  if(!radioAvailable) return "The radio did not respond";
  return nullptr;
}

bool repeaterFrameDropped(bool txSuspended, bool integratedRadio, bool radioAvailable) {
  return txSuspended || !radioMayTransmit(integratedRadio, radioAvailable);
}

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
