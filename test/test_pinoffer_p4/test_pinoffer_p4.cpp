#include <unity.h>
// As on the ESP32-P4.
#define CONFIG_IDF_TARGET_ESP32P4 1
#include "PinOffer.h"

void setUp() {}
void tearDown() {}

// What chipPinUsable() says on the ESP32-P4: GPIO0-54; its flash has pins of its own.
static bool chip(uint8_t pin, bool) {
  return pin < 55;
}
// The pins the web UI's pinMaps left out before the device sent its pins.
static const uint8_t NOT_INPUT[] = { 14, 15, 16, 17, 18, 19, 24, 25, 28, 29, 30, 31, 34, 35, 36, 37, 38, 49, 50, 51, 52, 54 };
static const uint8_t NOT_OUTPUT[] = { 14, 15, 16, 17, 18, 19, 24, 25, 28, 29, 30, 31, 34, 35, 36, 37, 38, 49, 50, 51, 52, 54 };
static uint64_t allBut(const uint8_t *pins, size_t n) {
  uint64_t mask = (1ULL << PIN_OFFER_COUNT) - 1;
  for(size_t i = 0; i < n; i++) mask &= ~(1ULL << pins[i]);
  return mask;
}

static void test_the_gpio_count() {
  TEST_ASSERT_EQUAL_UINT8(55, PIN_OFFER_COUNT);
}
// The UI's table.
static void test_it_offers_what_the_ui_offered() {
  const pin_offer_t offer = offeredPins(chip);
  TEST_ASSERT_EQUAL_HEX64(allBut(NOT_INPUT, sizeof(NOT_INPUT)), offer.inputs);
  TEST_ASSERT_EQUAL_HEX64(allBut(NOT_OUTPUT, sizeof(NOT_OUTPUT)), offer.outputs);
}
static void test_the_strapping_pins() {
  char buf[PIN_LIST_SIZE];
  TEST_ASSERT_TRUE(writeBootPins(buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("35:d", buf);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_the_gpio_count);
  RUN_TEST(test_it_offers_what_the_ui_offered);
  RUN_TEST(test_the_strapping_pins);
  return UNITY_END();
}
