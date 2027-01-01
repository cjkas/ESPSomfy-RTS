// The CC1101 driver's time limits: a chip that doesn't answer never hangs the
// caller, and costs one wait, not one for each register.  And what the setup
// writes reads back as it should, whatever the radio is set to, unless the chip
// was reset meanwhile.
#include <unity.h>
#include <cstring>
#include <string>
#include "../../lib/SmartRC-CC1101-Driver-Lib/ELECHOUSE_CC1101_SRC_DRV.cpp"
#include "../../src/RadioSetup.cpp"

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

// A CC1101 as far as its registers go.  The driver begins the SPI anew for each
// access, so that is where CS goes low.
static struct {
  uint8_t reg[0x2F];
  uint8_t pa[8];
  unsigned int begins;   // the access the header below is of
  uint8_t header;
  uint8_t at;            // next register or PATABLE entry
  unsigned int writes;   // accesses that wrote a register or the PATABLE
  unsigned int resetAt;  // the reset comes before this write, 0 for never
} chip;
static void resetChip() {
  memset(chip.reg, 0, sizeof(chip.reg));
  memset(chip.pa, 0, sizeof(chip.pa));
  chip.reg[CC1101_IOCFG2] = 0x29;
  chip.reg[CC1101_IOCFG0] = 0x3F;
  chip.reg[CC1101_PKTCTRL0] = 0x45;
  chip.reg[CC1101_FREQ2] = 0x1E;
  chip.reg[CC1101_FREQ1] = 0xC4;
  chip.reg[CC1101_FREQ0] = 0xEC;
  chip.reg[CC1101_MDMCFG2] = 0x02;
  chip.reg[CC1101_MCSM1] = 0x30;
  chip.reg[CC1101_MCSM0] = 0x04;
  chip.reg[CC1101_FREND0] = 0x10;
  chip.pa[0] = 0xC6;
}
static uint8_t chipTransfer(uint8_t v) {
  const bool first = SPI.begins != chip.begins;
  if(first) {
    chip.begins = SPI.begins;
    chip.header = v;
    chip.at = v & 0x3F;
    if(chip.at == CC1101_PATABLE) chip.at = 0;
    const bool writes = !(v & 0x80) && ((v & 0x3F) < 0x2F || (v & 0x3F) == CC1101_PATABLE);
    if(writes && ++chip.writes == chip.resetAt) resetChip();
    if(v == CC1101_SRES) resetChip();
    return 0;
  }
  const uint8_t addr = chip.header & 0x3F;
  const bool read = chip.header & 0x80, burst = chip.header & 0x40;
  uint8_t *at;
  if(addr == CC1101_PATABLE) at = &chip.pa[chip.at++ & 7];
  else if(addr < 0x2F) at = &chip.reg[burst && !read ? chip.at++ : addr];
  else return read && burst && v == 0 && addr == (CC1101_VERSION & 0x3F) ? 0x14 : 0;
  if(!read) *at = v;
  return *at;
}
static void putChip(unsigned int resetAt = 0) {
  SPI = StubSPI();
  SPI.chip = chipTransfer;
  stubGpioLog.clear();
  chip.begins = chip.writes = 0;
  chip.resetAt = resetAt;
  ELECHOUSE_cc1101.clearFailed();
}
static radio_fault_t setupFault(float mhz) {
  return radioSetupFault(!ELECHOUSE_cc1101.failed(), readRadio(), mhz, true);
}
static const float MHZ = 433.42f;

static void test_a_setup_reads_back_as_written() {
  putChip();
  writeRadioSettings(MHZ, 99.97f, 47.60f, 10);
  TEST_ASSERT_EQUAL_HEX8(0x18, chip.reg[CC1101_MCSM0]);
  TEST_ASSERT_EQUAL_HEX8(0x11, chip.reg[CC1101_FREND0]);
  TEST_ASSERT_EQUAL_HEX8(0xC0, chip.pa[1]);
  TEST_ASSERT_EQUAL_HEX8(0xC0, readRadio().paOn);
  TEST_ASSERT_EQUAL(radio_fault_t::none, setupFault(MHZ));
}
// What keeps the radio in TX until it is told to leave, so finding it elsewhere
// after the last frame means a fault.
static void test_nothing_ends_a_transmission_on_its_own() {
  putChip();
  writeRadioSettings(MHZ, 99.97f, 47.60f, 10);
  // Asynchronous serial mode, which has no FIFO to run empty, and a packet
  // length without a limit.
  TEST_ASSERT_EQUAL_HEX8(0x32, chip.reg[CC1101_PKTCTRL0]);
  // As after a reset: to idle after a packet, and there is none.
  TEST_ASSERT_EQUAL_HEX8(0x30, chip.reg[CC1101_MCSM1]);
}
static void test_every_power_and_band_reads_back() {
  // Each after the last one, as a save does, with a scan at 433 MHz between.
  for(float mhz : {300.0f, 340.0f, 360.0f, 390.0f, 433.42f, 500.0f, 800.0f, 868.3f, 899.995f, 915.0f, 928.0f}) {
    for(int power = -128; power <= 127; power++) {
      putChip();
      writeRadioSettings(mhz, 99.97f, 47.60f, power);
      TEST_ASSERT_EQUAL_MESSAGE(radio_fault_t::none, setupFault(mhz), std::to_string(mhz).c_str());
      ELECHOUSE_cc1101.setMHZ(433.0f);
    }
  }
}
static void test_the_power_of_each_band() {
  // PATABLE[1], the power of "on", in the four bands the driver has.  Written
  // out here: the readback only compares with what the driver sent.
  const struct { float mhz; uint8_t m30, m10, p0, p5, p10, p12; } bands[] = {
    { 315.0f,  0x12, 0x34, 0x51, 0x85, 0xC2, 0xC2 },
    { 433.42f, 0x12, 0x34, 0x60, 0x84, 0xC0, 0xC0 },
    { 868.3f,  0x03, 0x26, 0x50, 0x86, 0xC5, 0xC0 },
    { 915.0f,  0x03, 0x27, 0x8E, 0x84, 0xC3, 0xC0 }
  };
  for(const auto &b : bands) {
    const struct { int8_t power; uint8_t pa; } powers[] = { { -30, b.m30 }, { -10, b.m10 }, { 0, b.p0 }, { 5, b.p5 }, { 10, b.p10 }, { 12, b.p12 } };
    for(const auto &p : powers) {
      const std::string at = std::to_string(b.mhz) + " MHz, " + std::to_string(p.power) + " dBm";
      putChip();
      writeRadioSettings(b.mhz, 99.97f, 47.60f, p.power);
      TEST_ASSERT_EQUAL_HEX8_MESSAGE(p.pa, chip.pa[1], at.c_str());
      // And "off" is no carrier.
      TEST_ASSERT_EQUAL_HEX8_MESSAGE(0, chip.pa[0], at.c_str());
    }
  }
}
static void test_every_bandwidth_and_deviation_reads_back() {
  for(float bw = 58.03f; bw <= 812.5f; bw += 7.0f) {
    for(float dev : {1.58f, 47.60f, 380.85f}) {
      putChip();
      writeRadioSettings(MHZ, bw, dev, 10);
      TEST_ASSERT_EQUAL(radio_fault_t::none, setupFault(MHZ));
      // What the two registers mean by the datasheet (26 MHz crystal).  The chip
      // has 16 bandwidths, up to a quarter apart, and the driver takes a near one.
      const uint8_t m4 = chip.reg[CC1101_MDMCFG4], d = chip.reg[CC1101_DEVIATN];
      const float gotBw = 26000.0f / (8 * (4 + ((m4 >> 4) & 3)) * (1 << (m4 >> 6)));
      const float gotDev = 26000.0f / 131072 * (8 + (d & 7)) * (1 << ((d >> 4) & 7));
      const std::string at = std::to_string(bw) + " kHz, deviation " + std::to_string(dev);
      TEST_ASSERT_FLOAT_WITHIN_MESSAGE(bw * 0.18f, bw, gotBw, at.c_str());
      TEST_ASSERT_FLOAT_WITHIN_MESSAGE(0.25f, dev, gotDev, at.c_str());
      // The data rate shares the bandwidth's register and is left alone.
      TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x07, m4 & 0x0F, at.c_str());
    }
  }
}
static void test_every_frequency_that_can_be_set_reads_back() {
  putChip();
  writeRadioSettings(MHZ, 99.97f, 47.60f, 10);
  // 300-928 MHz is what a save takes; the web UI offers 433.000-434.399.
  for(int khz = 300000; khz <= 928000; khz++) {
    const float mhz = khz / 1000.0f;
    SPI.sent.clear();
    stubGpioLog.clear();
    ELECHOUSE_cc1101.setMHZ(mhz);
    if(setupFault(mhz) != radio_fault_t::none) TEST_FAIL_MESSAGE(std::to_string(mhz).c_str());
  }
}
static void test_a_reset_after_the_setup_is_found() {
  putChip();
  writeRadioSettings(MHZ, 99.97f, 47.60f, 10);
  resetChip();
  TEST_ASSERT_EQUAL(radio_fault_t::settings, setupFault(MHZ));
}
static void test_a_reset_during_the_setup_is_found() {
  putChip();
  writeRadioSettings(MHZ, 99.97f, 47.60f, 10);
  const unsigned int writes = chip.writes;
  // The settings checked, as a whole setup leaves them.
  const radio_readings_t whole = readRadio();
  unsigned int found = 0;
  for(unsigned int at = 1; at <= writes; at++) {
    putChip(at);
    writeRadioSettings(MHZ, 99.97f, 47.60f, 10);
    const radio_readings_t r = readRadio();
    const bool kept = r.iocfg0 == whole.iocfg0 && r.iocfg2 == whole.iocfg2 && r.pktctrl0 == whole.pktctrl0 && r.mcsm0 == whole.mcsm0 &&
      r.frend0 == whole.frend0 && r.paOn == whole.paOn && r.freqWord == whole.freqWord;
    if(kept) continue; // early enough that the rest was written again
    found++;
    TEST_ASSERT_EQUAL_MESSAGE(radio_fault_t::settings, setupFault(MHZ), std::to_string(at).c_str());
  }
  TEST_ASSERT_TRUE(found > 20);
  // Right after Init(): all that is lost for good is what only Init() writes.
  putChip();
  ELECHOUSE_cc1101.Init();
  const unsigned int init = chip.writes;
  putChip(init + 1);
  writeRadioSettings(MHZ, 99.97f, 47.60f, 10);
  TEST_ASSERT_EQUAL_HEX8(0x0D, chip.reg[CC1101_IOCFG0]);
  TEST_ASSERT_EQUAL_HEX8(0x04, chip.reg[CC1101_MCSM0]);
  TEST_ASSERT_EQUAL(radio_fault_t::settings, setupFault(MHZ));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_a_chip_that_answers_is_read);
  RUN_TEST(test_a_chip_that_does_not_answer_is_given_up);
  RUN_TEST(test_a_whole_setup_without_a_chip_waits_once);
  RUN_TEST(test_every_access_is_skipped_until_the_failure_is_cleared);
  RUN_TEST(test_a_setup_with_a_chip_resets_it_and_writes_its_registers);
  RUN_TEST(test_a_setup_reads_back_as_written);
  RUN_TEST(test_nothing_ends_a_transmission_on_its_own);
  RUN_TEST(test_every_power_and_band_reads_back);
  RUN_TEST(test_the_power_of_each_band);
  RUN_TEST(test_every_bandwidth_and_deviation_reads_back);
  RUN_TEST(test_every_frequency_that_can_be_set_reads_back);
  RUN_TEST(test_a_reset_after_the_setup_is_found);
  RUN_TEST(test_a_reset_during_the_setup_is_found);
  return UNITY_END();
}
