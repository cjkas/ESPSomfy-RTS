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
  uint8_t mcsm0 = 0;     // calibration on the way to RX and TX
  uint8_t frend0 = 0;    // which PATABLE entry is "on"
  uint8_t paOn = 0;      // that entry, PATABLE[1]
  uint8_t paSet = 0;     // what the driver last wrote to it
  uint32_t freqWord = 0; // FREQ2:FREQ1:FREQ0
};

// The carrier in MHz that FREQ2:FREQ1:FREQ0 selects with the 26 MHz crystal.
float radioFrequencyMHz(uint32_t freqWord);
// True when the registers hold what the setup wrote: async OOK/ASK on the pins
// and frequency (MHz) we asked for.  After a reset of the CC1101 they don't.
bool radioSettingsKept(const radio_readings_t &r, float requestedMHz);

// Why the radio can't be used.
enum class radio_fault_t : uint8_t {
  none,
  pins,           // wired to a pin this chip can't use (#140)
  frequency,      // the board's radio can't use the frequency
  not_responding, // no chip answers on the SPI
  settings,       // the registers don't hold what was written
  receive,        // it doesn't switch to receive
  transmit,       // it doesn't switch to transmit
  hung            // the setup was interrupted on RADIO_INIT_TRIES boots
};
// What the fault is, for people: the log, the web UI's banner and a refused
// op.  "" for none.  integratedRadio as for radioSends().
const char *radioFaultText(radio_fault_t fault, bool integratedRadio);
// What the registers read back after the setup say.  answered is false when an
// SPI access timed out.  Only the integrated radio is known to be a genuine
// CC1101: clones report other part and version numbers, so those of a generic
// radio don't count.
radio_fault_t radioSetupFault(bool answered, const radio_readings_t &r, float requestedMHz, bool integratedRadio);
// Whether setting the radio up again may clear the fault without the user.
// Not pins and frequency, which only change with the settings, and not hung,
// since another try could hang again.
bool radioFaultRecoverable(radio_fault_t fault);
// Whether an enabled radio with this fault still sends.  A generic radio that
// only doesn't receive does: many boards just send.
bool radioSends(bool integratedRadio, radio_fault_t fault);

// Times the setup is tried at boot, after a save of the settings, and when a
// radio that could send is set up again (radioRecover()).
#define RADIO_SETUP_TRIES 3
#define RADIO_SETUP_PAUSE_MS 50
// How often a radio with a fault is set up again, and how soon after the last
// try when a command was just refused because of the fault.
#define RADIO_RECOVERY_MS 30000
#define RADIO_RECOVERY_ASKED_MS 2000
#define RADIO_RECOVERY_NEVER 0xFFFFFFFFu
// How long until the radio is set up again, 0 for now and RADIO_RECOVERY_NEVER
// when it won't be.  sinceLast is the time since the last try.
uint32_t radioRecoveryWait(radio_fault_t fault, bool asked, uint32_t sinceLast);

// How often a radio that works is checked while it has nothing to send, so a
// fault shows before the next command.
#define RADIO_CHECK_MS 60000
// How long until that check, 0 for now and RADIO_RECOVERY_NEVER for a radio
// that is disabled, or has a fault, which the recovery sees to.  sinceLast is
// the time since the radio was last found working.
uint32_t radioCheckWait(bool enabled, radio_fault_t fault, uint32_t sinceLast);
// What the check finds on a radio that should be receiving, from its registers
// (radioSetupFault()) and CC1101_MARCSTATE.
radio_fault_t radioIdleFault(radio_fault_t setupFault, uint8_t marcstate);
// The check: one bad read must not stop a healthy radio, so it takes two.
// check() reads the radio and returns radioIdleFault().
template<class Check>
radio_fault_t radioCheckIdle(Check check) {
  return check() == radio_fault_t::none ? radio_fault_t::none : check();
}

// Sets a radio up again and returns the fault it is left with.  before is the
// one it had.  setup() writes the settings and starts receiving, transmit()
// has the radio transmit and receive() goes back from that; each returns what
// it found.  pause() waits between tries.
template<class Setup, class Pause, class Transmit, class Receive>
radio_fault_t radioRecover(bool integratedRadio, radio_fault_t before, Setup setup, Pause pause, Transmit transmit, Receive receive) {
  radio_fault_t fault = setup();
  // One that could send gets the tries of a boot, so a single bad setup
  // doesn't stop it sending.
  for(uint8_t tries = 1; radioSends(integratedRadio, before) && !radioSends(integratedRadio, fault) && tries < RADIO_SETUP_TRIES; tries++) {
    pause();
    fault = setup();
  }
  // One that didn't transmit has to show that it does now.
  if(before == radio_fault_t::transmit && radioSends(integratedRadio, fault)) {
    fault = transmit();
    if(fault == radio_fault_t::none) fault = receive();
  }
  return fault;
}
// Has the radio transmit for a job, after setting it up once more when it has
// to.  fault is the one it has.  Returns none when it transmits, otherwise the
// job is to be dropped for the fault returned.
template<class Transmit, class Recover>
radio_fault_t radioPrepareTransmit(bool integratedRadio, radio_fault_t fault, Transmit transmit, Recover recover) {
  if(radioSends(integratedRadio, fault)) {
    fault = transmit();
    if(fault == radio_fault_t::none) return fault;
  }
  if(!radioFaultRecoverable(fault)) return fault;
  fault = recover();
  return radioSends(integratedRadio, fault) ? transmit() : fault;
}

// What a transmission left the radio with, asked after its last frame and
// before the radio is taken out of TX.  The CC1101 stays in TX until it is told
// to leave it: in asynchronous serial mode no packet ends and no FIFO runs
// empty.  One that isn't there was reset (a dip in its supply) or has gone.
// stillTransmitting() reads the state once, and is asked again before the radio
// is taken for stopped: one bad read must not stop a healthy one.  setupFault()
// then finds out why.
template<class StillTransmitting, class SetupFault>
radio_fault_t radioSentFault(StillTransmitting stillTransmitting, SetupFault setupFault) {
  if(stillTransmitting() || stillTransmitting()) return radio_fault_t::none;
  const radio_fault_t fault = setupFault();
  return fault == radio_fault_t::none ? radio_fault_t::transmit : fault;
}

// Whether the motor got all of a job: every frame was sent, and the radio was
// transmitting to the end (radioSentFault()).  One that wasn't is reported as
// cut short, so a favorite the motor may not have stored isn't kept.
bool radioJobComplete(bool allSent, radio_fault_t sentFault);

// CC1101_MARCSTATE value while receiving.
#define RADIO_MARCSTATE_RX 0x0D
// The two states after it, which end a reception, are receive as well.
#define RADIO_MARCSTATE_RX_LAST 0x0F
// CC1101_MARCSTATE value while transmitting.
#define RADIO_MARCSTATE_TX 0x13
// How long the radio may take to get there from idle.  It calibrates on the
// way, which takes under 1 ms.
#define RADIO_TX_WAIT_US 3000
// How long it may take to receive, for each of RADIO_RX_ATTEMPTS.
#define RADIO_RX_WAIT_US 20000
// Whether the radio is transmitting.  Only the 5 state bits are looked at.
bool radioIsTransmitting(uint8_t marcstate);
// Waits until the radio is in the MARCSTATE wanted or limitUs has passed, and
// returns the state it was in last.  read() reads the register, clock() is
// micros() and pause() waits between reads.  When it gives up, the last read
// started after the limit: a task held up meanwhile would otherwise judge by an old one.
template<class Read, class Clock, class Pause>
uint8_t radioWaitForState(uint8_t want, uint32_t limitUs, Read read, Clock clock, Pause pause) {
  const uint32_t since = clock();
  for(;;) {
    const bool last = static_cast<uint32_t>(clock()) - since >= limitUs;
    const uint8_t state = read() & 0x1F;
    if(state == want || last) return state;
    pause();
  }
}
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

// Whether a job for the radio may be queued or sent: only once the radio is
// set up and sends, see radioSends().  A disabled generic radio takes every job
// and sends nothing, so its shades are simulated, as before.
bool radioMayTransmit(bool integratedRadio, bool enabled, bool sends);
// Whether the radio takes a job now.  One it can't send is refused, which keeps
// the rolling code, except a stop (somfy_tx_job_t::stopWaitMs): that waits for
// the radio to be set up again, which takes about 0.1 s, rather than let the
// motor run on.  Only for the first try after the fault was found: once that
// failed (recoveryFailed) a dead radio costs no more tries and rolling codes.
bool radioTakesJob(bool integratedRadio, bool enabled, bool sends, radio_fault_t fault, bool stop, bool recoveryFailed);

// Why a request that needs the whole radio (a frequency scan, which receives)
// is refused, or nullptr when it may go ahead.  Texts are the ones clients show.
const char *radioRefusalReason(bool enabled, radio_fault_t fault, bool integratedRadio);
// What a command is refused with during a frequency scan or an update.
#define RADIO_PAUSED "The radio is paused"
// Why the radio didn't take a command, or nullptr when it isn't the radio's
// state: its queue is full, or what stood in the way has just gone.  A fault
// the radio still sends with is never the reason.
const char *radioCommandRefusal(bool enabled, radio_fault_t fault, bool integratedRadio, bool txSuspended);

// Whether a queued repeater frame is discarded instead of kept for another
// try: while transmitting is suspended, or the radio takes no jobs (a stale
// repeat must not go out when the radio comes back).
bool repeaterFrameDropped(bool txSuspended, bool mayTransmit);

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
