#ifndef PIN_OFFER_H
#define PIN_OFFER_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "BootPins.h"

// The pins the web UI offers in its pin selects (the radio's and the GPIO
// motors'), worked out here and sent in the header (inputPins, outputPins
// and bootPins), so the firmware is the one place that knows them.  A pin is
// offered when the chip can use it (chipPinUsable(): it has it, can drive it
// for an output, and didn't reserve it for the flash or PSRAM) and it isn't
// one the UI avoids below.  Header only, like BootPins.h, so a test picks the
// chip with CONFIG_IDF_TARGET_* before including it.

// The chip's GPIO count (SOC_GPIO_PIN_COUNT, which Transceiver.cpp checks).
#if defined(CONFIG_IDF_TARGET_ESP32S2)
constexpr uint8_t PIN_OFFER_COUNT = 47;
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
constexpr uint8_t PIN_OFFER_COUNT = 49;
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
constexpr uint8_t PIN_OFFER_COUNT = 22;
#elif defined(CONFIG_IDF_TARGET_ESP32C5)
constexpr uint8_t PIN_OFFER_COUNT = 29;
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
constexpr uint8_t PIN_OFFER_COUNT = 31;
#elif defined(CONFIG_IDF_TARGET_ESP32P4)
constexpr uint8_t PIN_OFFER_COUNT = 55;
#else
constexpr uint8_t PIN_OFFER_COUNT = 40;
#endif

// Pins the chip can use that the UI doesn't offer: they hold the USB port,
// the serial console or the Ethernet, power the flash, or the board boots
// wrongly with them.  Each chip's list keeps its selects as they were before
// the device sent them (the pinMaps the web UI had).
inline bool pinAvoided(uint8_t pin, bool output) {
#if defined(CONFIG_IDF_TARGET_ESP32S2)
  // GPIO0 and 45 are strapping pins, 19 and 20 the USB port, and 26 the
  // PSRAM's chip select, which the IDF only reserves with PSRAM fitted.
  (void)output;
  return pin == 0 || pin == 19 || pin == 20 || pin == 26 || pin == 45;
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
  // The USB port.
  (void)output;
  return pin == 19 || pin == 20;
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
  // GPIO11 powers the flash on many modules.  18 and 19 are the USB port and
  // 20 and 21 UART0: 18-20 are left to outputs and 21 to inputs.
  if(pin == 11) return true;
  return output ? pin == 21 : (pin >= 18 && pin <= 20);
#elif defined(CONFIG_IDF_TARGET_ESP32C5)
  // UART0, the USB port and the flash.
  (void)output;
  return pin >= 13 && pin <= 22;
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
  // GPIO27 powers the flash (VDD_SPI) on many modules.
  (void)output;
  return pin == 27;
#elif defined(CONFIG_IDF_TARGET_ESP32P4)
  // The C6's SDIO link (14-19, 54), USB Serial/JTAG (24, 25), Ethernet
  // (28-31, 34, 35, 49-52), UART0 (37, 38) and the strapping pins (34-38).
  (void)output;
  return (pin >= 14 && pin <= 19) || pin == 24 || pin == 25 || (pin >= 28 && pin <= 31) ||
    (pin >= 34 && pin <= 38) || (pin >= 49 && pin <= 52) || pin == 54;
#else
  // GPIO20 is only bonded out on a few packages.
  (void)output;
  return pin == 20;
#endif
}

// The pins offered for each direction, bit n for GPIOn.
struct pin_offer_t {
  uint64_t inputs = 0;
  uint64_t outputs = 0;
};
typedef bool (*pin_usable_t)(uint8_t pin, bool output);
inline pin_offer_t offeredPins(pin_usable_t chipUsable) {
  pin_offer_t offer;
  for(uint8_t pin = 0; pin < PIN_OFFER_COUNT; pin++) {
    if(chipUsable(pin, false) && !pinAvoided(pin, false)) offer.inputs |= 1ULL << pin;
    if(chipUsable(pin, true) && !pinAvoided(pin, true)) offer.outputs |= 1ULL << pin;
  }
  return offer;
}

// Appends the pin, and ":code" when code isn't 0, comma separated.  False
// when it doesn't fit; buf then ends after the last pin that did.
inline bool appendPin(char *buf, size_t size, size_t &len, uint8_t pin, char code) {
  const char *sep = len ? "," : "";
  const int n = code ? snprintf(buf + len, size - len, "%s%u:%c", sep, pin, code)
                     : snprintf(buf + len, size - len, "%s%u", sep, pin);
  if(n < 0 || (size_t)n >= size - len) {
    buf[len] = '\0';
    return false;
  }
  len += n;
  return true;
}

// The pins of the mask as the header sends them: "0,1,4".  Returns false
// when buf is too small; it then holds as many as fit.
inline bool writePinList(char *buf, size_t size, uint64_t mask) {
  size_t len = 0;
  if(size == 0) return false;
  buf[0] = '\0';
  for(uint8_t pin = 0; pin < 64; pin++) {
    if((mask & (1ULL << pin)) && !appendPin(buf, size, len, pin, 0)) return false;
  }
  return true;
}

// The strapping pins and their codes (BootPins.h) as the header sends them:
// "0:d,2:h,12:f".  Returns false when buf is too small.
inline bool writeBootPins(char *buf, size_t size) {
  size_t len = 0;
  if(size == 0) return false;
  buf[0] = '\0';
  for(uint8_t pin = 0; pin < PIN_OFFER_COUNT; pin++) {
    const char code = bootPinCode(pin);
    if(code && !appendPin(buf, size, len, pin, code)) return false;
  }
  return true;
}

// Long enough for every pin of the largest chip ("0,1,...,54").
constexpr size_t PIN_LIST_SIZE = 192;
#endif
