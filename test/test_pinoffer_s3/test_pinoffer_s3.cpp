#include <unity.h>
// As on the ESP32-S3.
#define CONFIG_IDF_TARGET_ESP32S3 1
#include "PinOffer.h"

void setUp() {}
void tearDown() {}

// What chipPinUsable() says on the ESP32-S3: GPIO0-48 less 22-25, which it doesn't have, and the flash on 27-32
// (no PSRAM).
static bool chip(uint8_t pin, bool) {
  return pin < 49 && !(pin >= 22 && pin <= 25) && !(pin >= 27 && pin <= 32);
}
// The pins the web UI's pinMaps left out before the device sent its pins.
static const uint8_t NOT_INPUT[] = { 19, 20, 22, 23, 24, 25, 27, 28, 29, 30, 31, 32 };
static const uint8_t NOT_OUTPUT[] = { 19, 20, 22, 23, 24, 25, 27, 28, 29, 30, 31, 32 };
static uint64_t allBut(const uint8_t *pins, size_t n) {
  uint64_t mask = (1ULL << PIN_OFFER_COUNT) - 1;
  for(size_t i = 0; i < n; i++) mask &= ~(1ULL << pins[i]);
  return mask;
}

static void test_the_gpio_count() {
  TEST_ASSERT_EQUAL_UINT8(49, PIN_OFFER_COUNT);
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
  TEST_ASSERT_EQUAL_STRING("0:d,45:f,46:h", buf);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_the_gpio_count);
  RUN_TEST(test_it_offers_what_the_ui_offered);
  RUN_TEST(test_the_strapping_pins);
  return UNITY_END();
}
