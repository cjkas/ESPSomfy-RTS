#ifndef ISSUE_REPORT_H
#define ISSUE_REPORT_H
#include <stdint.h>
#include "DeviceHealth.h"
#include "ShadeBehaviour.h"
#include "TxBuffer.h"

// The device's health (DeviceHealth.h) in the firmware: components report
// issues, and loop() tells the sockets and MQTT what changed.

// What the user can act on, or why a shade didn't do what was asked.  It
// becomes the last issue and pushes older ones out of the buffer, so leave out
// what is only worth a log line.  One failure is one issue.  Safe from any
// task, not from an ISR.  The severity is the level it is logged at.
//
// What reports for one shade after the other calls emitNewIssues() after each,
// or the buffer overflows before loop() gets to send it.
void reportIssue(issue_severity_t severity, const char *format, ...) __attribute__((format(printf, 2, 3)));
// A warning unless the device itself is at fault: only this command was lost.
void reportShadeIssue(const char *name, const char *what, const char *why, issue_severity_t severity = issue_severity_t::warning);
// Why the radio has just not taken a command, and how bad that is.
send_result_t notTaken();
// What became of a shade's or group's command on the radio, when it wasn't
// sent in full.  False when it was.  loop() only.
bool reportTxIssue(const char *name, const somfy_tx_event_t &evt);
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
// receiver that can be reached.  Uses the sockets' frame buffer and MQTT, so
// loop() only, with no radio lock held and not while either is being written.
void emitHealth();
// The same, but does nothing when no issue came since the last one.
void emitNewIssues();
// Once MQTT connects: the discovery, and has emitHealth() send the health again
// with any issue that waits.  loop() only.
void publishHealth();
#endif
