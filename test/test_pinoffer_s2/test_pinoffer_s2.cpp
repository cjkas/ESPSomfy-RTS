#include <unity.h>
// As on the ESP32-S2.
#define CONFIG_IDF_TARGET_ESP32S2 1
#include "PinOffer.h"

void setUp() {}
void tearDown() {}

// What chipPinUsable() says on the ESP32-S2: GPIO0-46 less 22-25, which it doesn't have, and the flash on 27-32
// (no PSRAM, so 26 isn't reserved); 46 is input only.
static bool chip(uint8_t pin, bool output) {
  return pin < 47 && !(pin >= 22 && pin <= 25) && !(pin >= 27 && pin <= 32) && !(output && pin == 46);
}
// The pins the web UI's pinMaps left out before the device sent its pins.
static const uint8_t NOT_INPUT[] = { 0, 19, 20, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 45 };
static const uint8_t NOT_OUTPUT[] = { 0, 19, 20, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 45, 46 };
static uint64_t allBut(const uint8_t *pins, size_t n) {
  uint64_t mask = (1ULL << PIN_OFFER_COUNT) - 1;
  for(size_t i = 0; i < n; i++) mask &= ~(1ULL << pins[i]);
  return mask;
}

static void test_the_gpio_count() {
  TEST_ASSERT_EQUAL_UINT8(47, PIN_OFFER_COUNT);
}
// The UI's table, less 22-25 for outputs: the S2 doesn't have them.
static void test_it_offers_what_the_ui_offered() {
  const pin_offer_t offer = offeredPins(chip);
  TEST_ASSERT_EQUAL_HEX64(allBut(NOT_INPUT, sizeof(NOT_INPUT)), offer.inputs);
  TEST_ASSERT_EQUAL_HEX64(allBut(NOT_OUTPUT, sizeof(NOT_OUTPUT)), offer.outputs);
}
static void test_the_strapping_pins() {
  char buf[PIN_LIST_SIZE];
  TEST_ASSERT_TRUE(writeBootPins(buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("0:d,45:f,46:h", buf);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_the_gpio_count);
  RUN_TEST(test_it_offers_what_the_ui_offered);
  RUN_TEST(test_the_strapping_pins);
  return UNITY_END();
}
