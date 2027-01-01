// The CC1101 driver's time limits: a chip that doesn't answer never hangs the
// caller, and costs one wait, not one for each register.
#include <unity.h>
#include "../../lib/SmartRC-CC1101-Driver-Lib/ELECHOUSE_CC1101_SRC_DRV.cpp"

static const uint8_t SCK_ = 18, MISO_ = 19, MOSI_ = 23, CS_ = 5;
// The driver's limit, plus the steps the stub clock takes around it.
static const unsigned long ONE_WAIT_US = 10100;

void setUp() {
  stubGpioReset();
  SPI = StubSPI();
  stubMicros = 0;
  stubMicrosStep = 10;
  ELECHOUSE_cc1101.clearFailed();
  ELECHOUSE_cc1101.setSpiPin(SCK_, MISO_, MOSI_, CS_);
}
void tearDown() { stubMicrosStep = 0; }

static void noChip() { stubPinReadOverride[MISO_] = HIGH; }

static void test_a_chip_that_answers_is_read() {
  SPI.answer = 0x0D;
  TEST_ASSERT_EQUAL_HEX8(0x0D, ELECHOUSE_cc1101.SpiReadReg(CC1101_IOCFG0));
  TEST_ASSERT_FALSE(ELECHOUSE_cc1101.failed());
  TEST_ASSERT_EQUAL_UINT(2, SPI.sent.size());
  TEST_ASSERT_EQUAL(HIGH, stubPinLevel[CS_]);
  TEST_ASSERT_FALSE(SPI.active);
}
static void test_a_chip_that_does_not_answer_is_given_up() {
  noChip();
  SPI.answer = 0x0D;
  TEST_ASSERT_EQUAL_HEX8(0, ELECHOUSE_cc1101.SpiReadReg(CC1101_IOCFG0));
  TEST_ASSERT_TRUE(ELECHOUSE_cc1101.failed());
  TEST_ASSERT_EQUAL_UINT(0, SPI.sent.size());
  TEST_ASSERT_EQUAL(HIGH, stubPinLevel[CS_]);
  TEST_ASSERT_FALSE(SPI.active);
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(ONE_WAIT_US, stubMicros);
}
static void test_a_whole_setup_without_a_chip_waits_once() {
  noChip();
  ELECHOUSE_cc1101.Init();
  ELECHOUSE_cc1101.setMHZ(433.42f);
  ELECHOUSE_cc1101.setRxBW(99.97f);
  ELECHOUSE_cc1101.setPktFormat(3);
  ELECHOUSE_cc1101.SetRx();
  TEST_ASSERT_TRUE(ELECHOUSE_cc1101.failed());
  TEST_ASSERT_EQUAL_UINT(0, SPI.sent.size());
  TEST_ASSERT_LESS_OR_EQUAL_UINT32(ONE_WAIT_US, stubMicros);
}
static void test_every_access_is_skipped_until_the_failure_is_cleared() {
  noChip();
  ELECHOUSE_cc1101.SpiStrobe(CC1101_SIDLE);
  stubPinReadOverride[MISO_] = LOW;
  SPI.answer = 0x55;
  uint8_t buf[3] = {1, 2, 3};
  ELECHOUSE_cc1101.SpiReadBurstReg(CC1101_PATABLE, buf, 3);
  for(uint8_t b : buf) TEST_ASSERT_EQUAL_HEX8(0, b);
  TEST_ASSERT_EQUAL_HEX8(0, ELECHOUSE_cc1101.SpiReadStatus(CC1101_MARCSTATE));
  ELECHOUSE_cc1101.SpiWriteReg(CC1101_CHANNR, 1);
  ELECHOUSE_cc1101.SpiWriteBurstReg(CC1101_PATABLE, buf, 3);
  TEST_ASSERT_EQUAL_UINT(0, SPI.sent.size());
  ELECHOUSE_cc1101.clearFailed();
  TEST_ASSERT_EQUAL_HEX8(0x55, ELECHOUSE_cc1101.SpiReadStatus(CC1101_MARCSTATE));
  TEST_ASSERT_FALSE(ELECHOUSE_cc1101.failed());
}
static void test_a_setup_with_a_chip_resets_it_and_writes_its_registers() {
  ELECHOUSE_cc1101.Init();
  TEST_ASSERT_FALSE(ELECHOUSE_cc1101.failed());
  TEST_ASSERT_TRUE(SPI.sent.size() > 60);
  TEST_ASSERT_EQUAL_HEX8(CC1101_SRES, SPI.sent[0]);
  TEST_ASSERT_FALSE(SPI.active);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_a_chip_that_answers_is_read);
  RUN_TEST(test_a_chip_that_does_not_answer_is_given_up);
  RUN_TEST(test_a_whole_setup_without_a_chip_waits_once);
  RUN_TEST(test_every_access_is_skipped_until_the_failure_is_cleared);
  RUN_TEST(test_a_setup_with_a_chip_resets_it_and_writes_its_registers);
  return UNITY_END();
}
