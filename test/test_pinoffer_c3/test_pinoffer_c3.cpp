#include <unity.h>
#include <string.h>
#include <initializer_list>
// As on the ESP32-C3 (issue #140).
#define CONFIG_IDF_TARGET_ESP32C3 1
#include "PinOffer.h"

void setUp() {}
void tearDown() {}

// What chipPinUsable() says on a C3: GPIO0-21, 12-17 reserved for the flash.
static bool c3Chip(uint8_t pin, bool) {
  return pin < 22 && !(pin >= 12 && pin <= 17);
}
static uint64_t mask(std::initializer_list<uint8_t> pins) {
  uint64_t m = 0;
  for(uint8_t p : pins) m |= 1ULL << p;
  return m;
}

static void test_the_c3_has_22_pins() {
  TEST_ASSERT_EQUAL_UINT8(22, PIN_OFFER_COUNT);
}
// The web UI's pinMaps table for the C3 before the device sent its pins.
static void test_the_c3_offers_what_the_ui_offered() {
  const pin_offer_t offer = offeredPins(c3Chip);
  TEST_ASSERT_TRUE(offer.inputs == mask({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 21}));
  TEST_ASSERT_TRUE(offer.outputs == mask({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 18, 19, 20}));
}
static void test_gpio11_is_avoided_both_ways() {
  TEST_ASSERT_TRUE(pinAvoided(11, false));
  TEST_ASSERT_TRUE(pinAvoided(11, true));
}
static void test_the_c3_strapping_pins() {
  char buf[PIN_LIST_SIZE];
  TEST_ASSERT_TRUE(writeBootPins(buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("8:l,9:d", buf);
}
static void test_the_c3_lists_as_the_header_sends_them() {
  char buf[PIN_LIST_SIZE];
  TEST_ASSERT_TRUE(writePinList(buf, sizeof(buf), offeredPins(c3Chip).inputs));
  TEST_ASSERT_EQUAL_STRING("0,1,2,3,4,5,6,7,8,9,10,21", buf);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_the_c3_has_22_pins);
  RUN_TEST(test_the_c3_offers_what_the_ui_offered);
  RUN_TEST(test_gpio11_is_avoided_both_ways);
  RUN_TEST(test_the_c3_strapping_pins);
  RUN_TEST(test_the_c3_lists_as_the_header_sends_them);
  return UNITY_END();
}
