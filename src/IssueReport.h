#ifndef ISSUE_REPORT_H
#define ISSUE_REPORT_H
#include <stdint.h>
#include "DeviceHealth.h"
#include "TxBuffer.h"

// The device's health (DeviceHealth.h) in the firmware: components report
// issues, and loop() tells the sockets and MQTT what changed.

// What the user can act on, or why a shade didn't do what was asked.  It
// becomes the last issue and pushes older ones out of the buffer, so leave out what is only worth a log line.  Safe
// from any task, not from an ISR.  The severity is the level it is logged at.
void reportIssue(issue_severity_t severity, const char *format, ...) __attribute__((format(printf, 2, 3)));
// A warning unless the device itself is at fault: only this command was lost.
void reportShadeIssue(const char *name, const char *what, const char *why, issue_severity_t severity = issue_severity_t::warning);
// Why the radio has just not taken a command.
const char *notTakenText();
// What became of a shade's or group's command on the radio, when it wasn't
// sent in full.  loop() only.
void reportTxIssue(const char *name, const somfy_tx_event_t &evt);
// Reported by loop(): the heap's failed allocation callback can't.
void reportAllocFailed();
// Reports why the device restarted, when that was a failure.  From setup().
void reportRestartCause();
// Has reportRestartCause() say so after the restart.
void noteOfflineRestart();

struct device_health_t {
  const char *radio;      // radioHealthText()
  char issue[ISSUE_SIZE]; // "" for none
  const char *severity;   // issueSeverityText()
  uint32_t issueAge;      // seconds
  uint32_t issueTime;     // epoch seconds, 0 while the clock isn't set
};
void readHealth(device_health_t &out);
// Sends the radio's health when it changed, and every issue that waits for a
// receiver that can be reached.  loop() only.
void emitHealth();
// Everything about the health over MQTT, once it connects.  loop() only.
void publishHealth();
#endif
