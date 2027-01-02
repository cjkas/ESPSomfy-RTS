#ifndef ISSUE_REPORT_H
#define ISSUE_REPORT_H
#include <stdint.h>
#include "DeviceHealth.h"
#include "TxBuffer.h"

// The device's health (DeviceHealth.h) in the firmware: components report
// issues, and loop() tells the sockets and MQTT what changed.

// What the user can act on, or why a shade didn't do what was asked.  It
// replaces the last issue, so leave out what is only worth a log line.  Safe
// from any task, not from an ISR.
void reportIssue(const char *format, ...) __attribute__((format(printf, 1, 2)));
void reportShadeIssue(const char *name, const char *what, const char *why);
// What became of a shade's or group's command on the radio, when it wasn't
// sent in full.  loop() only.
void reportTxIssue(const char *name, const somfy_tx_event_t &evt);
// Reported by loop(): the heap's failed allocation callback can't.
void reportAllocFailed(uint32_t size);
// Reports why the device restarted, when that was a failure.  From setup().
void reportRestartCause();
// Has reportRestartCause() say so after the restart.
void noteOfflineRestart();

struct device_health_t {
  const char *radio;      // radioHealthText()
  char issue[ISSUE_SIZE]; // "" for none
  uint32_t issueAge;      // seconds
};
void readHealth(device_health_t &out);
// Sends what changed since the last pass.  loop() only.
void emitHealth();
// Everything about the health over MQTT, once it connects.  loop() only.
void publishHealth();
#endif
