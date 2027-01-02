#ifndef RADIO_SETUP_H
#define RADIO_SETUP_H
#include <stdint.h>
#include "RadioReadiness.h"

// What is written to the CC1101 to send and receive Somfy frames, and read
// back.  Only the driver is used, so the tests run it against a made-up chip.

// Resets the CC1101 and writes its settings.  The driver has its pins.
void writeRadioSettings(float frequency, float rxBandwidth, float deviation, int8_t txPower);
// Reads back what radioSetupFault() looks at.
radio_readings_t readRadio();
#endif
