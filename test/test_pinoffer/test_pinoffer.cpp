#include <unity.h>
#include <string.h>
#include <string>
// No CONFIG_IDF_TARGET_*: the original ESP32.
#include "PinOffer.h"

void setUp() {}
void tearDown() {}

// What chipPinUsable() says on an ESP32 without PSRAM: GPIO0-39 less 20, 24
// and 28-31, which it doesn't have, and the flash on 6-11; 34-39 are input
// only.
static bool esp32Chip(uint8_t pin, bool output) {
  if(pin >= 40 || pin == 20 || pin == 24 || (pin >= 28 && pin <= 31)) return false;
  if(pin >= 6 && pin <= 11) return false;
  return !(output && pin >= 34);
}
static bool noPins(uint8_t, bool) { return false; }
static bool allPins(uint8_t, bool) { return true; }

static void test_the_esp32_has_40_pins() {
  TEST_ASSERT_EQUAL_UINT8(40, PIN_OFFER_COUNT);
}
static void test_the_esp32_avoids_nothing_the_chip_allows() {
  for(uint8_t pin = 0; pin < PIN_OFFER_COUNT; pin++) {
    TEST_ASSERT_FALSE(pinAvoided(pin, false));
    TEST_ASSERT_FALSE(pinAvoided(pin, true));
  }
}
static void test_the_offer_follows_the_chip() {
  const pin_offer_t offer = offeredPins(esp32Chip);
  for(uint8_t pin = 0; pin < PIN_OFFER_COUNT; pin++) {
    TEST_ASSERT_EQUAL_MESSAGE(esp32Chip(pin, false), (offer.inputs >> pin) & 1, "input");
    TEST_ASSERT_EQUAL_MESSAGE(esp32Chip(pin, true), (offer.outputs >> pin) & 1, "output");
  }
  // Nothing past the chip's last pin.
  TEST_ASSERT_TRUE((offer.inputs >> PIN_OFFER_COUNT) == 0);
  TEST_ASSERT_TRUE(offeredPins(allPins).inputs == (1ULL << PIN_OFFER_COUNT) - 1);
}
static void test_an_empty_offer_is_an_empty_list() {
  char buf[8] = "x";
  TEST_ASSERT_TRUE(writePinList(buf, sizeof(buf), offeredPins(noPins).outputs));
  TEST_ASSERT_EQUAL_STRING("", buf);
}
static void test_the_list_is_comma_separated_in_order() {
  char buf[PIN_LIST_SIZE];
  TEST_ASSERT_TRUE(writePinList(buf, sizeof(buf), (1ULL << 0) | (1ULL << 5) | (1ULL << 39)));
  TEST_ASSERT_EQUAL_STRING("0,5,39", buf);
}
static void test_every_pin_of_the_largest_chip_fits() {
  // The P4's 55 pins, all offered.
  char buf[PIN_LIST_SIZE];
  TEST_ASSERT_TRUE(writePinList(buf, sizeof(buf), (1ULL << 55) - 1));
  TEST_ASSERT_EQUAL_STRING("0,1,2", std::string(buf).substr(0, 5).c_str());
  TEST_ASSERT_NOT_NULL(strstr(buf, ",53,54"));
}
static void test_a_short_buffer_is_refused_and_ends_cleanly() {
  char buf[6];
  TEST_ASSERT_FALSE(writePinList(buf, sizeof(buf), (1ULL << 10) | (1ULL << 11) | (1ULL << 12)));
  TEST_ASSERT_EQUAL_STRING("10,11", buf);
  TEST_ASSERT_FALSE(writePinList(buf, 0, 1));
}
static void test_the_esp32_strapping_pins() {
  char buf[PIN_LIST_SIZE];
  TEST_ASSERT_TRUE(writeBootPins(buf, sizeof(buf)));
  TEST_ASSERT_EQUAL_STRING("0:d,2:h,12:f", buf);
}
static void test_codes_and_texts_agree() {
  TEST_ASSERT_EQUAL_STRING(BOOT_PIN_DOWNLOAD, bootPinEffect(0));
  TEST_ASSERT_EQUAL_STRING(BOOT_PIN_NO_USB_HIGH, bootPinEffect(2));
  TEST_ASSERT_EQUAL_STRING(BOOT_PIN_FLASH_1V8, bootPinEffect(12));
  TEST_ASSERT_NULL(bootPinEffect(13));
  TEST_ASSERT_EQUAL_CHAR(0, bootPinCode(13));
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_the_esp32_has_40_pins);
  RUN_TEST(test_the_esp32_avoids_nothing_the_chip_allows);
  RUN_TEST(test_the_offer_follows_the_chip);
  RUN_TEST(test_an_empty_offer_is_an_empty_list);
  RUN_TEST(test_the_list_is_comma_separated_in_order);
  RUN_TEST(test_every_pin_of_the_largest_chip_fits);
  RUN_TEST(test_a_short_buffer_is_refused_and_ends_cleanly);
  RUN_TEST(test_the_esp32_strapping_pins);
  RUN_TEST(test_codes_and_texts_agree);
  return UNITY_END();
}
