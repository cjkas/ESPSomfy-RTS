#include <unity.h>
// As on the ESP32-C6.
#define CONFIG_IDF_TARGET_ESP32C6 1
#include "PinOffer.h"

void setUp() {}
void tearDown() {}

// What chipPinUsable() says on the ESP32-C6: GPIO0-30 less the flash on 24-26 and 28-30; 27 is VDD_SPI.
static bool chip(uint8_t pin, bool) {
  return pin < 31 && !(pin >= 24 && pin <= 26) && !(pin >= 28 && pin <= 30);
}
// The pins the web UI's pinMaps left out before the device sent its pins.
static const uint8_t NOT_INPUT[] = { 24, 25, 26, 27, 28, 29, 30 };
static const uint8_t NOT_OUTPUT[] = { 24, 25, 26, 27, 28, 29, 30 };
static uint64_t allBut(const uint8_t *pins, size_t n) {
  uint64_t mask = (1ULL << PIN_OFFER_COUNT) - 1;
  for(size_t i = 0; i < n; i++) mask &= ~(1ULL << pins[i]);
  return mask;
}

static void test_the_gpio_count() {
  TEST_ASSERT_EQUAL_UINT8(31, PIN_OFFER_COUNT);
}
// The UI's table offered GPIO0-23.
static void test_it_offers_what_the_ui_offered() {
  const pin_offer_t offer = offeredPins(chip);
  TEST_ASSERT_EQUAL_HEX64(allBut(NOT_INPUT, sizeof(NOT_INPUT)), offer.inputs);
  TEST_ASSERT_EQUAL_HEX64(allBut(NOT_OUTPUT, sizeof(NOT_OUTPUT)), offer.outputs);
}
static void test_the_strapping_pins() {
  char buf[PIN_LIST_SIZE];
  TEST_ASSERT_TRUE(writeBootPins(buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("8:l,9:d", buf);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_the_gpio_count);
  RUN_TEST(test_it_offers_what_the_ui_offered);
  RUN_TEST(test_the_strapping_pins);
  return UNITY_END();
}
