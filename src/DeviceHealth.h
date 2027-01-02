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

// How many issues wait for a receiver that can't be reached.
#define ISSUE_BUFFER 5
// Who the issues are sent to.  Each gets every one of them once, in order.
enum class issue_receiver_t : uint8_t { sockets, mqtt };
#define ISSUE_RECEIVERS 2
struct issue_t {
  char text[ISSUE_SIZE] = "";  // "" for none.
  issue_severity_t severity = issue_severity_t::none;
  uint32_t at = 0;             // Seconds since boot.
  uint32_t epoch = 0;          // The same as epoch seconds, 0 until the clock is set.
  uint32_t number = 0;         // Counts up from 1.
};
// The last issues.  One waits until every receiver has it; when more than
// ISSUE_BUFFER do, the oldest is lost.  The newest stays after it was sent.
// Times are seconds since boot.  Not thread safe.
class IssueBuffer {
  public:
    // False when it is the newest issue coming back (ISSUE_REPEAT_S).
    bool report(issue_severity_t severity, const char *text, uint32_t nowS);
    // The newest, without a text when there was none since boot.
    const issue_t &last() const { return this->issues[this->count ? (this->count - 1) % ISSUE_BUFFER : 0]; }
    // Dates the issues from before the clock was set.
    void clockIs(uint32_t epoch, uint32_t nowS);
    // The oldest issue the receiver has yet to get, nullptr for none.
    const issue_t *waiting(issue_receiver_t receiver) const;
    // The receiver has the issue with that number.
    void sent(issue_receiver_t receiver, uint32_t number) { this->sentUpTo[static_cast<uint8_t>(receiver)] = number; }
    // Nothing waits for a receiver that is turned off.
    void skip(issue_receiver_t receiver) { this->sent(receiver, this->count); }
  private:
    issue_t issues[ISSUE_BUFFER];
    uint32_t count = 0;  // The newest one's number.
    uint32_t lastReport = 0;
    uint32_t sentUpTo[ISSUE_RECEIVERS] = {};
};

// An issue about a shade or group: "Kitchen: command not sent".  why, a text
// of its own such as the radio's fault, follows when there is one.
void shadeIssueText(char *buff, size_t size, const char *name, const char *what, const char *why);
#endif
