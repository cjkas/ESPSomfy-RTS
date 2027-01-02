#include <unity.h>
#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#include "RadioReadiness.h"

void setUp() {}
void tearDown() {}

// What a healthy CC1101 reports when set up for 433.42 MHz async OOK.
static radio_readings_t healthy() {
  radio_readings_t r;
  r.partnum = 0;
  r.version = 0x14;
  r.iocfg0 = 0x0D;
  r.iocfg2 = 0x0D;
  r.pktctrl0 = 0x32;
  r.mdmcfg2 = 0x3C;
  r.mcsm0 = 0x18;
  r.frend0 = 0x11;
  r.paOn = r.paSet = 0xC0;
  r.freqWord = 0x10AB85;
  return r;
}
static const float MHZ = 433.42f;
// As the integrated radio, whose part and version count too.
static bool ready(const radio_readings_t &r, float mhz) { return radioSetupFault(true, r, mhz, true) == radio_fault_t::none; }

static void test_frequency_word_converts_to_mhz() {
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 433.42f, radioFrequencyMHz(0x10AB85));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, radioFrequencyMHz(0));
}
static void test_a_healthy_radio_is_ready() {
  TEST_ASSERT_TRUE(ready(healthy(), MHZ));
}
static void test_a_part_that_is_not_a_cc1101_is_refused() {
  radio_readings_t r = healthy();
  r.partnum = 1;
  TEST_ASSERT_FALSE(ready(r, MHZ));
  r.partnum = 0xFF;
  TEST_ASSERT_FALSE(ready(r, MHZ));
}
static void test_no_chip_answering_is_refused() {
  radio_readings_t r = healthy();
  r.version = 0;
  TEST_ASSERT_FALSE(ready(r, MHZ));
  r.version = 0xFF;
  TEST_ASSERT_FALSE(ready(r, MHZ));
}
static void test_gdo_pins_must_carry_the_async_data() {
  radio_readings_t r = healthy();
  r.iocfg0 = 0;
  TEST_ASSERT_FALSE(ready(r, MHZ));
  r = healthy();
  r.iocfg2 = 0;
  TEST_ASSERT_FALSE(ready(r, MHZ));
}
static void test_packet_format_and_modulation_must_be_set() {
  radio_readings_t r = healthy();
  r.pktctrl0 = 0;
  TEST_ASSERT_FALSE(ready(r, MHZ));
  r = healthy();
  r.pktctrl0 = 0x10; // only part of the async format bits
  TEST_ASSERT_FALSE(ready(r, MHZ));
  r = healthy();
  r.mdmcfg2 = 0;
  TEST_ASSERT_FALSE(ready(r, MHZ));
  r = healthy();
  r.mdmcfg2 = 0x0C; // 2-FSK instead of OOK
  TEST_ASSERT_FALSE(ready(r, MHZ));
}
static void test_unrelated_register_bits_are_ignored() {
  radio_readings_t r = healthy();
  r.pktctrl0 = 0x3F;
  r.mdmcfg2 = 0xBF;
  TEST_ASSERT_TRUE(ready(r, MHZ));
}
static void test_the_frequency_readback_must_match_the_request() {
  radio_readings_t r = healthy();
  r.freqWord = 0;
  TEST_ASSERT_FALSE(ready(r, MHZ));
  r.freqWord = 0x10AB85 + 100; // 0.04 MHz away
  TEST_ASSERT_FALSE(ready(r, MHZ));
  TEST_ASSERT_FALSE(ready(healthy(), 433.92f));
  TEST_ASSERT_FALSE(ready(healthy(), NAN));
}

static void test_rx_state_ready() {
  TEST_ASSERT_EQUAL(rx_outcome_t::ready, radioRxOutcome(RADIO_MARCSTATE_RX, 0, 1));
  TEST_ASSERT_EQUAL(rx_outcome_t::ready, radioRxOutcome(0xED, 0, 1)); // upper bits are not state
}
static void test_a_radio_not_in_rx_is_unavailable_with_one_try() {
  TEST_ASSERT_EQUAL(rx_outcome_t::unavailable, radioRxOutcome(0x00, 0, 1));
  TEST_ASSERT_EQUAL(rx_outcome_t::unavailable, radioRxOutcome(0x01, 0, 1)); // IDLE
  TEST_ASSERT_EQUAL(rx_outcome_t::unavailable, radioRxOutcome(0x11, 0, 1)); // RXFIFO_OVERFLOW
}
static void test_a_radio_not_in_rx_may_retry_while_tries_are_left() {
  TEST_ASSERT_EQUAL(rx_outcome_t::retry, radioRxOutcome(0x01, 0, 2));
  TEST_ASSERT_EQUAL(rx_outcome_t::unavailable, radioRxOutcome(0x01, 1, 2));
  TEST_ASSERT_EQUAL(rx_outcome_t::ready, radioRxOutcome(RADIO_MARCSTATE_RX, 1, 2));
}
static void test_zero_tries_never_retry() {
  TEST_ASSERT_EQUAL(rx_outcome_t::unavailable, radioRxOutcome(0x01, 0, 0));
}
static void test_the_firmware_retries_receive_once() {
  TEST_ASSERT_EQUAL(2, RADIO_RX_ATTEMPTS);
}
static void test_receive_retry_succeeds_on_the_second_try() {
  TEST_ASSERT_EQUAL(rx_outcome_t::retry, radioRxOutcome(0x01, 0, RADIO_RX_ATTEMPTS));
  TEST_ASSERT_EQUAL(rx_outcome_t::ready, radioRxOutcome(RADIO_MARCSTATE_RX, 1, RADIO_RX_ATTEMPTS));
}
static void test_receive_retry_fails_after_the_second_try() {
  TEST_ASSERT_EQUAL(rx_outcome_t::retry, radioRxOutcome(0x01, 0, RADIO_RX_ATTEMPTS));
  TEST_ASSERT_EQUAL(rx_outcome_t::unavailable, radioRxOutcome(0x01, 1, RADIO_RX_ATTEMPTS));
}

static void test_refusal_text_for_a_disabled_radio() {
  TEST_ASSERT_EQUAL_STRING("The radio is disabled", radioRefusalReason(false, radio_fault_t::none, false));
  TEST_ASSERT_EQUAL_STRING("The radio is disabled", radioRefusalReason(false, radio_fault_t::not_responding, false));
}
static void test_refusal_text_says_what_the_fault_is() {
  TEST_ASSERT_EQUAL_STRING(radioFaultText(radio_fault_t::not_responding, false), radioRefusalReason(true, radio_fault_t::not_responding, false));
}
static void test_a_working_radio_is_not_refused() {
  TEST_ASSERT_NULL(radioRefusalReason(true, radio_fault_t::none, false));
}

static void test_repeater_frame_is_kept_while_the_radio_takes_jobs() {
  TEST_ASSERT_FALSE(repeaterFrameDropped(false, true));
}
static void test_repeater_frame_is_dropped_otherwise() {
  TEST_ASSERT_TRUE(repeaterFrameDropped(false, false));
  TEST_ASSERT_TRUE(repeaterFrameDropped(true, true));
  TEST_ASSERT_TRUE(repeaterFrameDropped(true, false));
}

static void test_an_enabled_radio_transmits_only_when_it_sends() {
  TEST_ASSERT_TRUE(radioMayTransmit(true, true, true));
  TEST_ASSERT_TRUE(radioMayTransmit(false, true, true));
  TEST_ASSERT_FALSE(radioMayTransmit(true, true, false));
  TEST_ASSERT_FALSE(radioMayTransmit(false, true, false));
}
static void test_a_disabled_generic_radio_still_simulates() {
  TEST_ASSERT_TRUE(radioMayTransmit(false, false, false));
  TEST_ASSERT_FALSE(radioMayTransmit(true, false, false));
}

static const radio_fault_t FAULTS[] = {
  radio_fault_t::pins, radio_fault_t::frequency, radio_fault_t::not_responding, radio_fault_t::settings,
  radio_fault_t::receive, radio_fault_t::transmit, radio_fault_t::hung
};
static void test_every_fault_has_its_own_text() {
  TEST_ASSERT_EQUAL_STRING("", radioFaultText(radio_fault_t::none, false));
  for(bool integrated : {false, true}) {
    std::set<std::string> texts;
    for(radio_fault_t f : FAULTS) {
      TEST_ASSERT_TRUE(strlen(radioFaultText(f, integrated)) > 0);
      TEST_ASSERT_TRUE(texts.insert(radioFaultText(f, integrated)).second);
    }
  }
}
static void test_setup_of_a_healthy_radio_has_no_fault() {
  TEST_ASSERT_EQUAL(radio_fault_t::none, radioSetupFault(true, healthy(), MHZ, true));
  TEST_ASSERT_EQUAL(radio_fault_t::none, radioSetupFault(true, healthy(), MHZ, false));
}
static void test_a_clone_is_fine_as_a_generic_radio_only() {
  radio_readings_t r = healthy();
  r.partnum = 0x80;
  r.version = 0;
  TEST_ASSERT_EQUAL(radio_fault_t::none, radioSetupFault(true, r, MHZ, false));
  TEST_ASSERT_EQUAL(radio_fault_t::not_responding, radioSetupFault(true, r, MHZ, true));
}
static void test_a_radio_that_does_not_answer() {
  // Timed out.
  TEST_ASSERT_EQUAL(radio_fault_t::not_responding, radioSetupFault(false, healthy(), MHZ, false));
  // MISO stuck low or high, so nothing timed out.
  radio_readings_t r;
  TEST_ASSERT_EQUAL(radio_fault_t::not_responding, radioSetupFault(true, r, MHZ, false));
  r.partnum = r.version = r.iocfg0 = r.iocfg2 = r.pktctrl0 = r.mdmcfg2 = 0xFF;
  r.freqWord = 0xFFFFFF;
  TEST_ASSERT_EQUAL(radio_fault_t::not_responding, radioSetupFault(true, r, MHZ, false));
}
static void test_a_radio_back_at_its_reset_values_lost_its_settings() {
  radio_readings_t r;
  r.version = 0x14;
  r.iocfg0 = 0x3F;
  r.iocfg2 = 0x29;
  r.pktctrl0 = 0x45;
  r.mdmcfg2 = 0x02;
  r.mcsm0 = 0x04;
  r.frend0 = 0x10;
  r.freqWord = 0x1EC4EC;
  TEST_ASSERT_EQUAL(radio_fault_t::settings, radioSetupFault(true, r, MHZ, false));
}
static void test_settings_that_keep_it_from_sending_are_checked() {
  // Each on its own as after a reset, with every other one kept.
  radio_readings_t r = healthy();
  r.mcsm0 = 0x04; // no calibration
  TEST_ASSERT_EQUAL(radio_fault_t::settings, radioSetupFault(true, r, MHZ, false));
  r = healthy();
  r.frend0 = 0x10; // "on" is PATABLE[0], which is no carrier
  TEST_ASSERT_EQUAL(radio_fault_t::settings, radioSetupFault(true, r, MHZ, false));
  r = healthy();
  r.paOn = 0;
  TEST_ASSERT_EQUAL(radio_fault_t::settings, radioSetupFault(true, r, MHZ, false));
}

// Only a generic radio that just doesn't receive works in part.
static void test_a_generic_radio_that_does_not_receive_still_sends() {
  TEST_ASSERT_TRUE(radioSends(false, radio_fault_t::none));
  TEST_ASSERT_TRUE(radioSends(true, radio_fault_t::none));
  for(radio_fault_t f : FAULTS) {
    TEST_ASSERT_EQUAL(f == radio_fault_t::receive, radioSends(false, f));
    TEST_ASSERT_FALSE(radioSends(true, f));
  }
  TEST_ASSERT_TRUE(radioMayTransmit(false, true, radioSends(false, radio_fault_t::receive)));
  TEST_ASSERT_FALSE(radioMayTransmit(true, true, radioSends(true, radio_fault_t::receive)));
  // Only the banner of one that sends says so.
  TEST_ASSERT_NOT_NULL(strstr(radioFaultText(radio_fault_t::receive, false), "still sent"));
  TEST_ASSERT_NULL(strstr(radioFaultText(radio_fault_t::receive, true), "still sent"));
  // A frequency scan needs it to receive.
  TEST_ASSERT_NOT_NULL(radioRefusalReason(true, radio_fault_t::receive, false));
}

// A radio for radioPrepareTransmit() and radioRecover(): what each step finds,
// in turn (the last one over and over), and the steps taken.
struct Steps {
  std::vector<radio_fault_t> setups{radio_fault_t::none}, transmits{radio_fault_t::none}, receives{radio_fault_t::none};
  std::string log;
  static radio_fault_t take(std::vector<radio_fault_t> &v) {
    const radio_fault_t f = v.front();
    if(v.size() > 1) v.erase(v.begin());
    return f;
  }
  radio_fault_t prepare(bool integrated, radio_fault_t fault) {
    return radioPrepareTransmit(integrated, fault, [this]() { log += 't'; return take(transmits); }, [this]() { log += 'R'; return take(setups); });
  }
  radio_fault_t recover(bool integrated, radio_fault_t before) {
    return radioRecover(integrated, before, [this]() { log += 's'; return take(setups); }, [this]() { log += '.'; },
      [this]() { log += 't'; return take(transmits); }, [this]() { log += 'r'; return take(receives); });
  }
};
#define ASSERT_STEPS(expectedFault, expectedLog, call) do { \
    TEST_ASSERT_EQUAL(expectedFault, call); \
    TEST_ASSERT_EQUAL_STRING(expectedLog, s.log.c_str()); \
  } while(0)
static const radio_fault_t OK = radio_fault_t::none;

static void test_a_working_radio_just_transmits() {
  Steps s;
  ASSERT_STEPS(OK, "t", s.prepare(true, OK));
}
static void test_a_radio_that_only_does_not_receive_sends_without_a_setup() {
  { Steps s; ASSERT_STEPS(OK, "t", s.prepare(false, radio_fault_t::receive)); }
  // The integrated one has to be set up first.
  { Steps s; ASSERT_STEPS(OK, "Rt", s.prepare(true, radio_fault_t::receive)); }
}
static void test_a_radio_that_does_not_transmit_is_set_up_once() {
  { Steps s; s.transmits = {radio_fault_t::settings, OK}; ASSERT_STEPS(OK, "tRt", s.prepare(false, OK)); }
  // And still sends when it then doesn't receive.
  { Steps s; s.transmits = {radio_fault_t::settings, OK}; s.setups = {radio_fault_t::receive}; ASSERT_STEPS(OK, "tRt", s.prepare(false, OK)); }
}
static void test_a_job_is_dropped_for_the_fault_last_found() {
  { Steps s; s.transmits = {radio_fault_t::transmit}; ASSERT_STEPS(radio_fault_t::transmit, "tRt", s.prepare(false, OK)); }
  { Steps s; s.transmits = {radio_fault_t::transmit, radio_fault_t::not_responding}; ASSERT_STEPS(radio_fault_t::not_responding, "tRt", s.prepare(false, OK)); }
  { Steps s; s.transmits = {radio_fault_t::transmit}; s.setups = {radio_fault_t::not_responding}; ASSERT_STEPS(radio_fault_t::not_responding, "tR", s.prepare(false, OK)); }
}
static void test_a_job_is_dropped_at_once_for_a_fault_of_the_settings() {
  for(radio_fault_t f : { radio_fault_t::pins, radio_fault_t::frequency, radio_fault_t::hung }) {
    Steps s;
    ASSERT_STEPS(f, "", s.prepare(false, f));
  }
}
static void test_recovery_sets_a_dead_radio_up_once_each_time() {
  Steps s;
  s.setups = {radio_fault_t::not_responding};
  ASSERT_STEPS(radio_fault_t::not_responding, "s", s.recover(false, radio_fault_t::not_responding));
}
static void test_recovery_does_not_leave_a_radio_that_sent_unable_to() {
  { Steps s; s.setups = {radio_fault_t::settings, radio_fault_t::receive}; ASSERT_STEPS(radio_fault_t::receive, "s.s", s.recover(false, radio_fault_t::receive)); }
  { Steps s; s.setups = {radio_fault_t::settings}; ASSERT_STEPS(radio_fault_t::settings, "s.s.s", s.recover(false, radio_fault_t::receive)); }
  // Still not receiving is no reason to try again.
  { Steps s; s.setups = {radio_fault_t::receive}; ASSERT_STEPS(radio_fault_t::receive, "s", s.recover(false, radio_fault_t::receive)); }
}
static void test_a_radio_that_did_not_transmit_has_to_show_it_does() {
  { Steps s; ASSERT_STEPS(OK, "str", s.recover(false, radio_fault_t::transmit)); }
  { Steps s; s.transmits = {radio_fault_t::transmit}; ASSERT_STEPS(radio_fault_t::transmit, "st", s.recover(false, radio_fault_t::transmit)); }
  // One that doesn't receive either must not pass for one that sends.
  { Steps s; s.setups = {radio_fault_t::receive}; s.transmits = {radio_fault_t::transmit}; ASSERT_STEPS(radio_fault_t::transmit, "st", s.recover(false, radio_fault_t::transmit)); }
  { Steps s; s.setups = s.receives = {radio_fault_t::receive}; ASSERT_STEPS(radio_fault_t::receive, "str", s.recover(false, radio_fault_t::transmit)); }
}

static void test_a_stop_waits_for_a_radio_that_may_come_back() {
  for(bool integrated : { false, true }) {
    for(radio_fault_t f : FAULTS) {
      const bool sends = radioSends(integrated, f);
      // Anything else keeps its rolling code.
      TEST_ASSERT_EQUAL(sends, radioTakesJob(integrated, true, sends, f, false, false));
      // A bad pin, frequency or a setup that hangs isn't tried again.
      TEST_ASSERT_EQUAL(sends || radioFaultRecoverable(f), radioTakesJob(integrated, true, sends, f, true, false));
      // Nor does a stop wait for a radio that was tried since.
      TEST_ASSERT_EQUAL(sends, radioTakesJob(integrated, true, sends, f, true, true));
    }
    TEST_ASSERT_TRUE(radioTakesJob(integrated, true, true, OK, false, false));
    // While a save sets it up there is no fault yet.
    TEST_ASSERT_FALSE(radioTakesJob(integrated, true, false, OK, true, false));
  }
  // Disabled: a generic one takes everything, as before.
  TEST_ASSERT_TRUE(radioTakesJob(false, false, false, OK, false, false));
  TEST_ASSERT_FALSE(radioTakesJob(true, false, false, radio_fault_t::transmit, true, false));
}
static void test_a_job_the_radio_stopped_during_is_not_complete() {
  TEST_ASSERT_TRUE(radioJobComplete(true, OK));
  TEST_ASSERT_FALSE(radioJobComplete(false, OK));
  for(radio_fault_t f : FAULTS) TEST_ASSERT_FALSE(radioJobComplete(true, f));
}

// What is asked after the last frame, and how often.
static radio_fault_t sentFault(bool stillTransmitting, radio_fault_t found, std::string &log) {
  return radioSentFault([&]() { log += 'm'; return stillTransmitting; }, [&]() { log += 'r'; return found; });
}
static void test_a_radio_still_transmitting_after_a_job_has_no_fault() {
  std::string log;
  // The registers aren't read, whatever they'd say.
  TEST_ASSERT_EQUAL(OK, sentFault(true, radio_fault_t::settings, log));
  TEST_ASSERT_EQUAL_STRING("m", log.c_str());
}
static void test_a_radio_that_stopped_while_sending_gets_the_fault_it_has() {
  for(radio_fault_t f : { radio_fault_t::settings, radio_fault_t::not_responding }) {
    std::string log;
    TEST_ASSERT_EQUAL(f, sentFault(false, f, log));
    TEST_ASSERT_EQUAL_STRING("mmr", log.c_str());
  }
  // Its settings are whole, so all there is to say is that it left TX.
  std::string log;
  TEST_ASSERT_EQUAL(radio_fault_t::transmit, sentFault(false, OK, log));
}
static void test_one_bad_read_after_a_job_is_no_fault() {
  unsigned int reads = 0;
  TEST_ASSERT_EQUAL(OK, radioSentFault([&]() { return ++reads == 2; }, []() { return radio_fault_t::settings; }));
  TEST_ASSERT_EQUAL_UINT(2, reads);
}
static void test_a_radio_that_stopped_while_sending_is_set_up_for_the_next_job() {
  for(radio_fault_t found : { OK, radio_fault_t::settings, radio_fault_t::not_responding }) {
    std::string log;
    const radio_fault_t fault = sentFault(false, found, log);
    for(bool integrated : { false, true }) {
      // Never one the radio still sends with, which no job would wait for.
      TEST_ASSERT_FALSE(radioSends(integrated, fault));
      Steps s;
      ASSERT_STEPS(OK, "Rt", s.prepare(integrated, fault));
    }
    // And with no job waiting, at once when it wasn't tried just now.
    TEST_ASSERT_EQUAL_UINT32(0, radioRecoveryWait(fault, true, RADIO_RECOVERY_ASKED_MS));
  }
}

static void test_a_refused_command_names_the_fault_in_its_way() {
  for(radio_fault_t f : FAULTS) {
    for(bool integrated : { false, true }) {
      // Only what stops it sending.  A radio that just doesn't receive took no
      // part in the refusal, a full queue did.
      const char *why = radioCommandRefusal(true, f, integrated, false);
      if(radioSends(integrated, f)) TEST_ASSERT_NULL(why);
      else TEST_ASSERT_EQUAL_STRING(radioFaultText(f, integrated), why);
    }
  }
}
static void test_a_refused_command_without_a_fault() {
  // A full queue, or a fault that cleared before the reply.
  TEST_ASSERT_NULL(radioCommandRefusal(true, OK, false, false));
  TEST_ASSERT_NULL(radioCommandRefusal(true, OK, true, false));
  TEST_ASSERT_EQUAL_STRING(RADIO_PAUSED, radioCommandRefusal(true, OK, false, true));
  TEST_ASSERT_EQUAL_STRING(RADIO_PAUSED, radioCommandRefusal(true, radio_fault_t::receive, false, true));
  // The fault is checked before the pause.
  TEST_ASSERT_EQUAL_STRING(radioFaultText(radio_fault_t::settings, false), radioCommandRefusal(true, radio_fault_t::settings, false, true));
  // A disabled generic radio takes commands, one on the board doesn't.
  TEST_ASSERT_NULL(radioCommandRefusal(false, OK, false, false));
  TEST_ASSERT_EQUAL_STRING("The radio is disabled", radioCommandRefusal(false, OK, true, false));
}

static void test_waiting_for_a_state_stops_as_soon_as_it_is_there() {
  uint32_t now = 0;
  unsigned int reads = 0;
  const uint8_t state = radioWaitForState(RADIO_MARCSTATE_TX, 3000,
    [&]() -> uint8_t { return ++reads == 3 ? 0xE0 | RADIO_MARCSTATE_TX : 0x01; }, [&]() { return now; }, [&]() { now += 100; });
  TEST_ASSERT_EQUAL_HEX8(RADIO_MARCSTATE_TX, state);
  TEST_ASSERT_EQUAL_UINT32(200, now);
}
static void test_waiting_for_a_state_gives_up_after_the_limit() {
  uint32_t now = 0xFFFFFF00u; // across a wrap of micros()
  const uint32_t since = now;
  TEST_ASSERT_EQUAL_HEX8(0x01, radioWaitForState(RADIO_MARCSTATE_TX, 3000, []() -> uint8_t { return 0x01; }, [&]() { return now; }, [&]() { now += 100; }));
  TEST_ASSERT_EQUAL_UINT32(3000, now - since);
}
static void test_a_task_held_up_past_the_limit_reads_the_state_once_more() {
  // Held up between a read and the look at the clock: the radio got there.
  uint32_t now = 0;
  const uint8_t state = radioWaitForState(RADIO_MARCSTATE_TX, 3000,
    [&]() -> uint8_t { return now >= 500 ? RADIO_MARCSTATE_TX : 0x08; }, [&]() { return now; }, [&]() { now += 50000; });
  TEST_ASSERT_TRUE(radioIsTransmitting(state));
}
static void test_only_faults_of_the_chip_are_recovered() {
  for(radio_fault_t f : { radio_fault_t::not_responding, radio_fault_t::settings, radio_fault_t::receive, radio_fault_t::transmit })
    TEST_ASSERT_TRUE(radioFaultRecoverable(f));
  for(radio_fault_t f : { radio_fault_t::none, radio_fault_t::pins, radio_fault_t::frequency, radio_fault_t::hung }) {
    TEST_ASSERT_FALSE(radioFaultRecoverable(f));
    TEST_ASSERT_EQUAL_UINT32(RADIO_RECOVERY_NEVER, radioRecoveryWait(f, true, 0xFFFFFFF0u));
  }
}
static void test_recovery_is_tried_at_intervals_and_sooner_when_asked() {
  const radio_fault_t f = radio_fault_t::not_responding;
  TEST_ASSERT_EQUAL_UINT32(RADIO_RECOVERY_MS, radioRecoveryWait(f, false, 0));
  TEST_ASSERT_EQUAL_UINT32(1, radioRecoveryWait(f, false, RADIO_RECOVERY_MS - 1));
  TEST_ASSERT_EQUAL_UINT32(0, radioRecoveryWait(f, false, RADIO_RECOVERY_MS));
  TEST_ASSERT_EQUAL_UINT32(RADIO_RECOVERY_ASKED_MS, radioRecoveryWait(f, true, 0));
  TEST_ASSERT_EQUAL_UINT32(0, radioRecoveryWait(f, true, RADIO_RECOVERY_ASKED_MS));
}
static void test_only_the_tx_state_is_transmitting() {
  TEST_ASSERT_TRUE(radioIsTransmitting(RADIO_MARCSTATE_TX));
  TEST_ASSERT_TRUE(radioIsTransmitting(0xE0 | RADIO_MARCSTATE_TX));
  TEST_ASSERT_FALSE(radioIsTransmitting(RADIO_MARCSTATE_RX));
  TEST_ASSERT_FALSE(radioIsTransmitting(0x16)); // TXFIFO_UNDERFLOW
  TEST_ASSERT_FALSE(radioIsTransmitting(0));
}

// As on the ESP32-C3: GPIO0-21, with 12-17 holding the flash.
static bool c3PinUsable(uint8_t pin, bool) {
  return pin <= 21 && !(pin >= 12 && pin <= 17);
}
// An input only pin, as GPIO34-39 on the ESP32.
static bool inputOnly7(uint8_t pin, bool output) {
  return !(output && pin == 7);
}
static radio_pins_t c3Defaults() {
  radio_pins_t p;
  p.sck = 4;
  p.csn = 7;
  p.mosi = 6;
  p.miso = 5;
  p.tx = 10;
  p.rx = 3;
  return p;
}
// The ESP32's defaults before RX moved off 12: what a backup from an
// rstrouse ESP32 holds.
static radio_pins_t esp32BackupPins() {
  radio_pins_t p;
  p.sck = 18;
  p.csn = 5;
  p.mosi = 23;
  p.miso = 19;
  p.tx = 13;
  p.rx = 12;
  return p;
}
static void test_usable_pins_have_no_problem() {
  radio_pin_problem_t bad;
  TEST_ASSERT_FALSE(findUnusableRadioPin(c3Defaults(), c3PinUsable, bad));
  TEST_ASSERT_NULL(bad.name);
}
static void test_an_esp32_backup_is_refused_on_a_c3() {
  radio_pin_problem_t bad;
  TEST_ASSERT_TRUE(findUnusableRadioPin(esp32BackupPins(), c3PinUsable, bad));
  // MOSI on 23, a pin the C3 doesn't have, is the first one checked that fails.
  TEST_ASSERT_EQUAL_STRING("MOSI", bad.name);
  TEST_ASSERT_EQUAL_UINT8(23, bad.pin);
}
static void test_a_flash_pin_is_refused() {
  radio_pins_t p = c3Defaults();
  p.tx = 13;
  radio_pin_problem_t bad;
  TEST_ASSERT_TRUE(findUnusableRadioPin(p, c3PinUsable, bad));
  TEST_ASSERT_EQUAL_STRING("TX", bad.name);
  TEST_ASSERT_EQUAL_UINT8(13, bad.pin);
}
static void test_each_pin_is_checked() {
  const char *names[] = { "SCK", "CSN", "MOSI", "MISO", "TX", "RX" };
  for(uint8_t i = 0; i < 6; i++) {
    radio_pins_t p = c3Defaults();
    uint8_t *fields[] = { &p.sck, &p.csn, &p.mosi, &p.miso, &p.tx, &p.rx };
    *fields[i] = 40;
    radio_pin_problem_t bad;
    TEST_ASSERT_TRUE(findUnusableRadioPin(p, c3PinUsable, bad));
    TEST_ASSERT_EQUAL_STRING(names[i], bad.name);
  }
}
static void test_an_input_only_pin_may_take_miso_and_rx_only() {
  radio_pins_t p;
  p.sck = 1; p.csn = 2; p.mosi = 3; p.miso = 7; p.tx = 5; p.rx = 6;
  radio_pin_problem_t bad;
  TEST_ASSERT_FALSE(findUnusableRadioPin(p, inputOnly7, bad));
  p.miso = 4;
  p.rx = 7;
  TEST_ASSERT_FALSE(findUnusableRadioPin(p, inputOnly7, bad));
  p.rx = 6;
  p.tx = 7;
  TEST_ASSERT_TRUE(findUnusableRadioPin(p, inputOnly7, bad));
  TEST_ASSERT_EQUAL_STRING("TX", bad.name);
  p.tx = 5;
  p.csn = 7;
  TEST_ASSERT_TRUE(findUnusableRadioPin(p, inputOnly7, bad));
  TEST_ASSERT_EQUAL_STRING("CSN", bad.name);
}
// A restore offers the backup's pins, then the radio's own, then the chip's
// defaults; a boot offers the saved pins, then the defaults.
static void test_usable_backup_pins_are_taken() {
  const radio_pins_t choices[] = { c3Defaults(), esp32BackupPins(), c3Defaults() };
  radio_pin_problem_t bad;
  TEST_ASSERT_EQUAL_UINT8(0, firstUsableRadioPins(choices, 3, c3PinUsable, bad));
  TEST_ASSERT_NULL(bad.name);
}
static void test_a_foreign_backup_keeps_the_radios_pins() {
  radio_pins_t own = c3Defaults();
  own.tx = 1;
  own.rx = 1;
  const radio_pins_t choices[] = { esp32BackupPins(), own, c3Defaults() };
  radio_pin_problem_t bad;
  TEST_ASSERT_EQUAL_UINT8(1, firstUsableRadioPins(choices, 3, c3PinUsable, bad));
  // The problem logged is the backup's.
  TEST_ASSERT_EQUAL_STRING("MOSI", bad.name);
  TEST_ASSERT_EQUAL_UINT8(23, bad.pin);
}
static void test_bad_saved_pins_take_the_defaults() {
  // As on the reporter's C3: the earlier restore saved the ESP32's pins.
  const radio_pins_t choices[] = { esp32BackupPins(), esp32BackupPins(), c3Defaults() };
  radio_pin_problem_t bad;
  TEST_ASSERT_EQUAL_UINT8(2, firstUsableRadioPins(choices, 3, c3PinUsable, bad));
  const radio_pins_t boot[] = { esp32BackupPins(), c3Defaults() };
  TEST_ASSERT_EQUAL_UINT8(1, firstUsableRadioPins(boot, 2, c3PinUsable, bad));
}
static void test_the_last_choice_is_taken_when_none_is_usable() {
  const radio_pins_t choices[] = { esp32BackupPins(), esp32BackupPins() };
  radio_pin_problem_t bad;
  TEST_ASSERT_EQUAL_UINT8(1, firstUsableRadioPins(choices, 2, c3PinUsable, bad));
}
static void test_no_choices_does_not_underflow() {
  radio_pin_problem_t problem;
  TEST_ASSERT_EQUAL_UINT8(0, firstUsableRadioPins(nullptr, 0, c3PinUsable, problem));
}

static void test_a_completed_setup_is_tried_with_no_hangs() {
  const radio_init_step_t step = radioInitStep(true, 2, RADIO_INIT_TRIES);
  TEST_ASSERT_TRUE(step.init);
  TEST_ASSERT_EQUAL_UINT8(0, step.hangs);
}
static void test_one_hang_is_retried() {
  const radio_init_step_t step = radioInitStep(false, 0, RADIO_INIT_TRIES);
  TEST_ASSERT_TRUE(step.init);
  TEST_ASSERT_EQUAL_UINT8(1, step.hangs);
}
static void test_hangs_in_a_row_are_retried_until_the_tries_run_out() {
  // Boot 1 hangs, boots 2 and 3 retry and hang too, boot 4 gives up.
  radio_init_step_t step = radioInitStep(false, 0, RADIO_INIT_TRIES);
  TEST_ASSERT_TRUE(step.init);
  step = radioInitStep(false, step.hangs, RADIO_INIT_TRIES);
  TEST_ASSERT_TRUE(step.init);
  TEST_ASSERT_EQUAL_UINT8(2, step.hangs);
  step = radioInitStep(false, step.hangs, RADIO_INIT_TRIES);
  TEST_ASSERT_FALSE(step.init);
  TEST_ASSERT_EQUAL_UINT8(3, step.hangs);
}
static void test_a_radio_given_up_stays_off_until_saved() {
  // Nothing is tried, so the flag stays false and the count keeps it off.
  radio_init_step_t step = radioInitStep(false, RADIO_INIT_TRIES, RADIO_INIT_TRIES);
  TEST_ASSERT_FALSE(step.init);
  step = radioInitStep(false, step.hangs, RADIO_INIT_TRIES);
  TEST_ASSERT_FALSE(step.init);
  // Those boots tried nothing, so they don't add to the hangs.
  TEST_ASSERT_EQUAL_UINT8(RADIO_INIT_TRIES, step.hangs);
  // A save stores radioInit true and clears the count.
  step = radioInitStep(true, 0, RADIO_INIT_TRIES);
  TEST_ASSERT_TRUE(step.init);
}
static void test_the_hang_count_stops_at_the_tries() {
  // Also a count stored by a build that let it grow.
  const radio_init_step_t step = radioInitStep(false, 255, RADIO_INIT_TRIES);
  TEST_ASSERT_FALSE(step.init);
  TEST_ASSERT_EQUAL_UINT8(RADIO_INIT_TRIES, step.hangs);
}
static void test_one_try_gives_up_on_the_first_hang() {
  // The behaviour before the retries: a single hang keeps the radio off.
  TEST_ASSERT_FALSE(radioInitStep(false, 0, 1).init);
}

static void test_a_working_radio_is_checked_once_a_minute() {
  TEST_ASSERT_EQUAL_UINT32(RADIO_CHECK_MS, radioCheckWait(true, radio_fault_t::none, 0));
  TEST_ASSERT_EQUAL_UINT32(1, radioCheckWait(true, radio_fault_t::none, RADIO_CHECK_MS - 1));
  TEST_ASSERT_EQUAL_UINT32(0, radioCheckWait(true, radio_fault_t::none, RADIO_CHECK_MS));
  TEST_ASSERT_EQUAL_UINT32(0, radioCheckWait(true, radio_fault_t::none, 0xFFFFFFFF));
}
// A disabled radio is left alone, and the recovery sees to one with a fault.
static void test_no_other_radio_is_checked() {
  TEST_ASSERT_EQUAL_UINT32(RADIO_RECOVERY_NEVER, radioCheckWait(false, radio_fault_t::none, RADIO_CHECK_MS));
  for(uint8_t f = 1; f <= static_cast<uint8_t>(radio_fault_t::hung); f++)
    TEST_ASSERT_EQUAL_UINT32(RADIO_RECOVERY_NEVER, radioCheckWait(true, static_cast<radio_fault_t>(f), RADIO_CHECK_MS));
}
static void test_an_idle_radio_has_to_be_receiving() {
  for(uint8_t state = 0; state < 0x20; state++) {
    const bool rx = state >= 0x0D && state <= 0x0F;  // RX, RX_END, RX_RST
    TEST_ASSERT_EQUAL(rx ? radio_fault_t::none : radio_fault_t::receive, radioIdleFault(radio_fault_t::none, state));
  }
  // Only the 5 state bits count, and the registers go first.
  TEST_ASSERT_EQUAL(radio_fault_t::none, radioIdleFault(radio_fault_t::none, 0xE0 | RADIO_MARCSTATE_RX));
  TEST_ASSERT_EQUAL(radio_fault_t::not_responding, radioIdleFault(radio_fault_t::not_responding, RADIO_MARCSTATE_RX));
  TEST_ASSERT_EQUAL(radio_fault_t::settings, radioIdleFault(radio_fault_t::settings, 0));
}
static void test_one_bad_read_is_not_a_fault() {
  const auto checks = [](std::vector<radio_fault_t> found, size_t reads) {
    size_t n = 0;
    const radio_fault_t fault = radioCheckIdle([&]() { return found[n++]; });
    TEST_ASSERT_EQUAL(reads, n);
    return fault;
  };
  const radio_fault_t ok = radio_fault_t::none, gone = radio_fault_t::not_responding;
  TEST_ASSERT_EQUAL(ok, checks({ok}, 1));
  TEST_ASSERT_EQUAL(ok, checks({gone, ok}, 2));
  TEST_ASSERT_EQUAL(gone, checks({radio_fault_t::settings, gone}, 2));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_frequency_word_converts_to_mhz);
  RUN_TEST(test_a_healthy_radio_is_ready);
  RUN_TEST(test_a_part_that_is_not_a_cc1101_is_refused);
  RUN_TEST(test_no_chip_answering_is_refused);
  RUN_TEST(test_gdo_pins_must_carry_the_async_data);
  RUN_TEST(test_packet_format_and_modulation_must_be_set);
  RUN_TEST(test_unrelated_register_bits_are_ignored);
  RUN_TEST(test_the_frequency_readback_must_match_the_request);
  RUN_TEST(test_rx_state_ready);
  RUN_TEST(test_a_radio_not_in_rx_is_unavailable_with_one_try);
  RUN_TEST(test_a_radio_not_in_rx_may_retry_while_tries_are_left);
  RUN_TEST(test_zero_tries_never_retry);
  RUN_TEST(test_the_firmware_retries_receive_once);
  RUN_TEST(test_receive_retry_succeeds_on_the_second_try);
  RUN_TEST(test_receive_retry_fails_after_the_second_try);
  RUN_TEST(test_usable_pins_have_no_problem);
  RUN_TEST(test_an_esp32_backup_is_refused_on_a_c3);
  RUN_TEST(test_a_flash_pin_is_refused);
  RUN_TEST(test_each_pin_is_checked);
  RUN_TEST(test_an_input_only_pin_may_take_miso_and_rx_only);
  RUN_TEST(test_usable_backup_pins_are_taken);
  RUN_TEST(test_a_foreign_backup_keeps_the_radios_pins);
  RUN_TEST(test_bad_saved_pins_take_the_defaults);
  RUN_TEST(test_the_last_choice_is_taken_when_none_is_usable);
  RUN_TEST(test_no_choices_does_not_underflow);
  RUN_TEST(test_a_completed_setup_is_tried_with_no_hangs);
  RUN_TEST(test_one_hang_is_retried);
  RUN_TEST(test_hangs_in_a_row_are_retried_until_the_tries_run_out);
  RUN_TEST(test_a_radio_given_up_stays_off_until_saved);
  RUN_TEST(test_the_hang_count_stops_at_the_tries);
  RUN_TEST(test_one_try_gives_up_on_the_first_hang);
  RUN_TEST(test_refusal_text_for_a_disabled_radio);
  RUN_TEST(test_refusal_text_says_what_the_fault_is);
  RUN_TEST(test_a_working_radio_is_not_refused);
  RUN_TEST(test_repeater_frame_is_kept_while_the_radio_takes_jobs);
  RUN_TEST(test_repeater_frame_is_dropped_otherwise);
  RUN_TEST(test_an_enabled_radio_transmits_only_when_it_sends);
  RUN_TEST(test_a_disabled_generic_radio_still_simulates);
  RUN_TEST(test_every_fault_has_its_own_text);
  RUN_TEST(test_setup_of_a_healthy_radio_has_no_fault);
  RUN_TEST(test_a_clone_is_fine_as_a_generic_radio_only);
  RUN_TEST(test_a_radio_that_does_not_answer);
  RUN_TEST(test_a_radio_back_at_its_reset_values_lost_its_settings);
  RUN_TEST(test_only_faults_of_the_chip_are_recovered);
  RUN_TEST(test_recovery_is_tried_at_intervals_and_sooner_when_asked);
  RUN_TEST(test_only_the_tx_state_is_transmitting);
  RUN_TEST(test_settings_that_keep_it_from_sending_are_checked);
  RUN_TEST(test_a_generic_radio_that_does_not_receive_still_sends);
  RUN_TEST(test_a_working_radio_just_transmits);
  RUN_TEST(test_a_radio_that_only_does_not_receive_sends_without_a_setup);
  RUN_TEST(test_a_radio_that_does_not_transmit_is_set_up_once);
  RUN_TEST(test_a_job_is_dropped_for_the_fault_last_found);
  RUN_TEST(test_a_job_is_dropped_at_once_for_a_fault_of_the_settings);
  RUN_TEST(test_recovery_sets_a_dead_radio_up_once_each_time);
  RUN_TEST(test_recovery_does_not_leave_a_radio_that_sent_unable_to);
  RUN_TEST(test_a_radio_that_did_not_transmit_has_to_show_it_does);
  RUN_TEST(test_a_radio_still_transmitting_after_a_job_has_no_fault);
  RUN_TEST(test_a_radio_that_stopped_while_sending_gets_the_fault_it_has);
  RUN_TEST(test_a_radio_that_stopped_while_sending_is_set_up_for_the_next_job);
  RUN_TEST(test_a_refused_command_names_the_fault_in_its_way);
  RUN_TEST(test_a_refused_command_without_a_fault);
  RUN_TEST(test_a_stop_waits_for_a_radio_that_may_come_back);
  RUN_TEST(test_a_job_the_radio_stopped_during_is_not_complete);
  RUN_TEST(test_one_bad_read_after_a_job_is_no_fault);
  RUN_TEST(test_waiting_for_a_state_stops_as_soon_as_it_is_there);
  RUN_TEST(test_waiting_for_a_state_gives_up_after_the_limit);
  RUN_TEST(test_a_task_held_up_past_the_limit_reads_the_state_once_more);
  RUN_TEST(test_a_working_radio_is_checked_once_a_minute);
  RUN_TEST(test_no_other_radio_is_checked);
  RUN_TEST(test_an_idle_radio_has_to_be_receiving);
  RUN_TEST(test_one_bad_read_is_not_a_fault);
  return UNITY_END();
}
