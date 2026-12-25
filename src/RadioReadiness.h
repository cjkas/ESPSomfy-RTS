#ifndef RADIO_READINESS_H
#define RADIO_READINESS_H
#include <stdint.h>

// Whether the integrated CC1101 is fit to use, whether a queued job may
// still go on air, and whether the chip can use the radio's pins.  Every
// register is read in Transceiver.cpp and passed in, so this is free of SPI
// and the RTOS and can be unit tested on the PC (pio test -e native).

// What the radio reported after it was set up.
struct radio_readings_t {
  uint8_t partnum = 0;   // CC1101_PARTNUM, 0 for a CC1101
  uint8_t version = 0;   // CC1101_VERSION, 0 and 0xFF mean no chip answered
  uint8_t iocfg0 = 0;    // GDO0, TX data
  uint8_t iocfg2 = 0;    // GDO2, RX data
  uint8_t pktctrl0 = 0;
  uint8_t mdmcfg2 = 0;
  uint32_t freqWord = 0; // FREQ2:FREQ1:FREQ0
};

// The carrier in MHz that FREQ2:FREQ1:FREQ0 selects with the 26 MHz crystal.
float radioFrequencyMHz(uint32_t freqWord);
// True when the registers say a CC1101 is wired up and configured for async
// OOK/ASK on the pins and frequency (MHz) we asked for.
bool radioRegistersReady(const radio_readings_t &r, float requestedMHz);

// CC1101_MARCSTATE value while receiving.
#define RADIO_MARCSTATE_RX 0x0D
// Tries at entering receive before the radio is given up as unavailable.
// One retry: go idle and call SetRx again, so a single missed switch after a
// transmission does not disable the radio until reboot.
#define RADIO_RX_ATTEMPTS 2

enum class rx_outcome_t : uint8_t {
  ready,       // the radio is receiving
  retry,       // not receiving yet, and another try is allowed
  unavailable  // not receiving and no tries are left
};
// What to do after try number `attempt` (counting from 0) at entering receive
// left the radio in `marcstate`.  Only the 5 state bits are looked at.  A
// caller allowed N tries passes maxAttempts = N.
rx_outcome_t radioRxOutcome(uint8_t marcstate, uint8_t attempt, uint8_t maxAttempts);

// Boots in a row the CC1101 setup may hang before the radio is left off.
// Before each setup the firmware stores that it hasn't completed, so a boot
// that hangs (and is reset by the watchdog) leaves that behind.  A single
// hang used to keep the radio off for good until its settings were saved
// again; it may be a one-off, so the setup is retried a few times first.
#define RADIO_INIT_TRIES 3
struct radio_init_step_t {
  bool init = true;   // set the radio up on this boot
  uint8_t hangs = 0;  // what to store as the hangs in a row
};
// What to do on this boot.  lastCompleted is what the previous boot stored
// (true when its setup came back or the settings were just saved), hangs
// the count it stored, maxTries RADIO_INIT_TRIES.
radio_init_step_t radioInitStep(bool lastCompleted, uint8_t hangs, uint8_t maxTries);

// Whether a job for the radio may be queued or sent.  A generic radio is
// always allowed, as before; the integrated one only once it is ready.
bool radioMayTransmit(bool integratedRadio, bool radioAvailable);

// Why a request that needs the radio (a frequency scan) is refused, or nullptr
// when it may go ahead.  Texts are the ones clients show.  A generic radio is
// available exactly when it is enabled, so it only ever gets the first one.
const char *radioRefusalReason(bool enabled, bool radioAvailable);

// Whether a queued repeater frame is discarded instead of kept for another
// try: while transmitting is suspended, or the integrated radio is unavailable
// (a stale repeat must not go out when the radio comes back).
bool repeaterFrameDropped(bool txSuspended, bool integratedRadio, bool radioAvailable);

// The six pins the radio is wired to.
struct radio_pins_t {
  uint8_t sck = 0;
  uint8_t csn = 0;
  uint8_t mosi = 0;
  uint8_t miso = 0;
  uint8_t tx = 0;
  uint8_t rx = 0;
};
// Whether this chip can drive (output) or read the pin.  The firmware asks the
// SoC and IDF (Transceiver.cpp), the tests pass their own.
typedef bool (*radio_pin_usable_t)(uint8_t pin, bool output);
struct radio_pin_problem_t {
  const char *name = nullptr;  // "SCK", "CSN", "MOSI", "MISO", "TX" or "RX"
  uint8_t pin = 0;
};
// True, with the first such pin in `problem`, when the chip can't use one of
// the radio's pins.  A backup made on another chip can hold pins that don't
// exist here, or that hold the flash and hang the chip when touched (#140).
bool findUnusableRadioPin(const radio_pins_t &pins, radio_pin_usable_t usable, radio_pin_problem_t &problem);
// The index of the first of `choices` whose pins the chip can all use, or of
// the last one when none can: the chip's defaults go last.  0 when there are
// no choices, which a caller must not index.
// `problem` has the first bad pin of choices[0] when it isn't taken.
uint8_t firstUsableRadioPins(const radio_pins_t *choices, uint8_t count, radio_pin_usable_t usable, radio_pin_problem_t &problem);

#endif
