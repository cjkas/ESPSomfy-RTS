#ifndef DEVICE_HEALTH_H
#define DEVICE_HEALTH_H
#include <stddef.h>
#include <stdint.h>
#include "RadioReadiness.h"

// How the device is doing, for people: whether the radio works, and the last
// issue of any component.  Kept free of the RTOS and the network so it can be
// unit tested on the PC (pio test -e native).  IssueReport.h is how the
// firmware reports to it.

// "healthy", "not healthy" or "disabled": what the sockets and MQTT say.  A
// radio that only doesn't receive isn't healthy, even where it still sends.
const char *radioHealthText(bool enabled, radio_fault_t fault);

// Holds the longest shade name, what happened to its command and the longest
// radio fault text, and stays under the 255 characters of a Home Assistant
// state.
#define ISSUE_SIZE 160
// The same issue again is the one already shown while it keeps coming back
// within this many seconds, such as a connection that fails at every try.
#define ISSUE_REPEAT_S 600

// Like the log's levels, and the same as the log line of the same trouble.
enum class issue_severity_t : uint8_t { none, warning, error };
// "error", "warning", or "" when there is no issue.
const char *issueSeverityText(issue_severity_t severity);

// The last issue and when it happened.  Times are seconds since boot.
class LastIssue {
  public:
    // False when it is the issue already shown.
    bool report(issue_severity_t severity, const char *text, uint32_t nowS);
    // "" when there was none since boot.
    const char *text() const { return this->issue; }
    issue_severity_t severity() const { return this->level; }
    // Seconds since it happened, 0 when there was none.
    uint32_t age(uint32_t nowS) const { return this->issue[0] ? nowS - this->since : 0; }
    // Changes with every issue that is new.
    uint32_t version() const { return this->count; }
  private:
    char issue[ISSUE_SIZE] = "";
    issue_severity_t level = issue_severity_t::none;
    uint32_t since = 0;
    uint32_t lastReport = 0;
    uint32_t count = 0;
};

// An issue about a shade or group: "Kitchen: command not sent".  why, a text
// of its own such as the radio's fault, follows when there is one.
void shadeIssueText(char *buff, size_t size, const char *name, const char *what, const char *why);
#endif
