#include <unity.h>
#include <cmath>
#include <cstring>
#include <set>
#include <string>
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
  r.freqWord = 0x10AB85;
  return r;
}
static const float MHZ = 433.42f;

static void test_frequency_word_converts_to_mhz() {
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 433.42f, radioFrequencyMHz(0x10AB85));
  TEST_ASSERT_EQUAL_FLOAT(0.0f, radioFrequencyMHz(0));
}
static void test_a_healthy_radio_is_ready() {
  TEST_ASSERT_TRUE(radioRegistersReady(healthy(), MHZ));
}
static void test_a_part_that_is_not_a_cc1101_is_refused() {
  radio_readings_t r = healthy();
  r.partnum = 1;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
  r.partnum = 0xFF;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
}
static void test_no_chip_answering_is_refused() {
  radio_readings_t r = healthy();
  r.version = 0;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
  r.version = 0xFF;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
}
static void test_gdo_pins_must_carry_the_async_data() {
  radio_readings_t r = healthy();
  r.iocfg0 = 0;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
  r = healthy();
  r.iocfg2 = 0;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
}
static void test_packet_format_and_modulation_must_be_set() {
  radio_readings_t r = healthy();
  r.pktctrl0 = 0;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
  r = healthy();
  r.pktctrl0 = 0x10; // only part of the async format bits
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
  r = healthy();
  r.mdmcfg2 = 0;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
  r = healthy();
  r.mdmcfg2 = 0x0C; // 2-FSK instead of OOK
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
}
static void test_unrelated_register_bits_are_ignored() {
  radio_readings_t r = healthy();
  r.pktctrl0 = 0x3F;
  r.mdmcfg2 = 0xBF;
  TEST_ASSERT_TRUE(radioRegistersReady(r, MHZ));
}
static void test_the_frequency_readback_must_match_the_request() {
  radio_readings_t r = healthy();
  r.freqWord = 0;
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
  r.freqWord = 0x10AB85 + 100; // 0.04 MHz away
  TEST_ASSERT_FALSE(radioRegistersReady(r, MHZ));
  TEST_ASSERT_FALSE(radioRegistersReady(healthy(), 433.92f));
  TEST_ASSERT_FALSE(radioRegistersReady(healthy(), NAN));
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
  TEST_ASSERT_EQUAL_STRING("The radio is disabled", radioRefusalReason(false, radio_fault_t::none));
  TEST_ASSERT_EQUAL_STRING("The radio is disabled", radioRefusalReason(false, radio_fault_t::not_responding));
}
static void test_refusal_text_says_what_the_fault_is() {
  TEST_ASSERT_EQUAL_STRING(radioFaultText(radio_fault_t::not_responding), radioRefusalReason(true, radio_fault_t::not_responding));
}
static void test_a_working_radio_is_not_refused() {
  TEST_ASSERT_NULL(radioRefusalReason(true, radio_fault_t::none));
}

static void test_repeater_frame_is_kept_while_the_radio_takes_jobs() {
  TEST_ASSERT_FALSE(repeaterFrameDropped(false, true));
}
static void test_repeater_frame_is_dropped_otherwise() {
  TEST_ASSERT_TRUE(repeaterFrameDropped(false, false));
  TEST_ASSERT_TRUE(repeaterFrameDropped(true, true));
  TEST_ASSERT_TRUE(repeaterFrameDropped(true, false));
}

static void test_every_radio_transmits_only_when_available() {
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
  TEST_ASSERT_EQUAL_STRING("", radioFaultText(radio_fault_t::none));
  std::set<std::string> texts;
  for(radio_fault_t f : FAULTS) {
    TEST_ASSERT_TRUE(strlen(radioFaultText(f)) > 0);
    TEST_ASSERT_TRUE(texts.insert(radioFaultText(f)).second);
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
  r.freqWord = 0x1EC4EC;
  TEST_ASSERT_EQUAL(radio_fault_t::settings, radioSetupFault(true, r, MHZ, false));
}
// The words the driver's setMHZ() writes, the same float arithmetic.
static uint32_t driverFreqWord(float mhz) {
  uint8_t freq2 = 0, freq1 = 0, freq0 = 0;
  for(;;) {
    if(mhz >= 26) { mhz -= 26; freq2++; }
    else if(mhz >= 0.1015625) { mhz -= 0.1015625; freq1++; }
    else if(mhz >= 0.00039675) { mhz -= 0.00039675; freq0++; }
    else break;
  }
  return ((uint32_t)freq2 << 16) | ((uint32_t)freq1 << 8) | freq0;
}
static void test_every_frequency_that_can_be_set_reads_back() {
  radio_readings_t r = healthy();
  // 300-928 MHz is what a save takes; the web UI offers 433.000-434.399.
  for(int khz = 300000; khz <= 928000; khz++) {
    const float mhz = khz / 1000.0f;
    r.freqWord = driverFreqWord(mhz);
    if(radioSetupFault(true, r, mhz, false) != radio_fault_t::none) TEST_FAIL_MESSAGE(std::to_string(mhz).c_str());
  }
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
  RUN_TEST(test_every_radio_transmits_only_when_available);
  RUN_TEST(test_a_disabled_generic_radio_still_simulates);
  RUN_TEST(test_every_fault_has_its_own_text);
  RUN_TEST(test_setup_of_a_healthy_radio_has_no_fault);
  RUN_TEST(test_a_clone_is_fine_as_a_generic_radio_only);
  RUN_TEST(test_a_radio_that_does_not_answer);
  RUN_TEST(test_a_radio_back_at_its_reset_values_lost_its_settings);
  RUN_TEST(test_every_frequency_that_can_be_set_reads_back);
  RUN_TEST(test_only_faults_of_the_chip_are_recovered);
  RUN_TEST(test_recovery_is_tried_at_intervals_and_sooner_when_asked);
  RUN_TEST(test_only_the_tx_state_is_transmitting);
  return UNITY_END();
}
