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
// An issue that is still in the buffer isn't a new one while it keeps coming
// back within this many seconds, such as a connection that fails at every try.
#define ISSUE_REPEAT_S 600

// Like the log's levels, and the same as the log line of the same trouble.
enum class issue_severity_t : uint8_t { none, warning, error };
// "error", "warning", or "" when there is no issue.
const char *issueSeverityText(issue_severity_t severity);

// How many issues wait for a receiver that can't be reached.
#define ISSUE_BUFFER 5
// How often a receiver that can be reached may refuse one before it is skipped,
// so that one that can't be sent doesn't hold up the others.
#define ISSUE_SEND_TRIES 3
// Who the issues are sent to.  Each gets every one of them once, in order.
enum class issue_receiver_t : uint8_t { sockets, mqtt };
#define ISSUE_RECEIVERS 2
struct issue_t {
  char text[ISSUE_SIZE] = "";  // "" for none.
  issue_severity_t severity = issue_severity_t::none;
  uint32_t at = 0;             // Seconds since boot.
  uint32_t lastReport = 0;     // The same, of the last time it came back.
  uint32_t epoch = 0;          // The same as epoch seconds, 0 until the clock is set.
  uint32_t number = 0;         // Counts up from 1.
};
// The last issues.  One waits until every receiver has it; when more than
// ISSUE_BUFFER do, the oldest is lost.  The newest stays after it was sent.
// Times are seconds since boot.  Not thread safe.
class IssueBuffer {
  public:
    // False when it is one of the issues in the buffer coming back
    // (ISSUE_REPEAT_S).  That one keeps its place and time, so last() is the
    // newest that was new, not the last to come back.
    bool report(issue_severity_t severity, const char *text, uint32_t nowS);
    // The newest, without a text when there was none since boot.
    const issue_t &last() const { return this->issues[this->count ? (this->count - 1) % ISSUE_BUFFER : 0]; }
    // Dates the issues from before the clock was set.
    void clockIs(uint32_t epoch, uint32_t nowS);
    // The oldest issue the receiver has yet to get, nullptr for none.
    const issue_t *waiting(issue_receiver_t receiver) const;
    // Nothing waits for a receiver that is turned off.
    void skip(issue_receiver_t receiver) { this->record(receiver).upTo = this->count; }
    // The receiver starts from nothing, such as a broker that was just
    // connected: it gets the radio's health and the newest issue again.
    void resend(issue_receiver_t receiver) { this->record(receiver).radio = nullptr; }

    // For sendHealth().  What the receiver gets next, with the radio's health:
    // the oldest issue that waits, or the newest again when the health or its
    // time (clockIs()) changed.  False for nothing.
    bool next(issue_receiver_t receiver, const char *radio, issue_t &out) const;
    void sent(issue_receiver_t receiver, const char *radio, const issue_t &issue);
    // True when it was the last try (ISSUE_SEND_TRIES) and it now counts as
    // sent.
    bool failed(issue_receiver_t receiver, const char *radio, const issue_t &issue);
  private:
    // What a receiver was last sent.
    struct sent_t {
      uint32_t upTo = 0;  // The issue's number.
      const char *radio = nullptr;
      uint32_t epoch = 0;
      uint8_t failures = 0;
    };
    sent_t &record(issue_receiver_t receiver) { return this->records[static_cast<uint8_t>(receiver)]; }
    const sent_t &record(issue_receiver_t receiver) const { return this->records[static_cast<uint8_t>(receiver)]; }
    issue_t issues[ISSUE_BUFFER];
    uint32_t count = 0;  // The newest one's number.
    sent_t records[ISSUE_RECEIVERS];
};

enum class issue_send_t : uint8_t {
  sent,
  failed,  // refused, though the receiver can be reached
  gone     // it can't be reached: everything stays in the buffer
};
// Sends a receiver that can be reached everything it has yet to get.  radio
// returns radioHealthText() as it is now, and send(radio, issue) sends both.
// Guard holds the buffer's lock while it exists, which is never during a send.
template<typename Guard, typename Radio, typename Send>
void sendHealth(IssueBuffer &buffer, issue_receiver_t receiver, Radio radio, Send send) {
  issue_t issue;
  // Bounded, as other tasks go on reporting.
  for(uint8_t i = 0; i <= ISSUE_BUFFER; i++) {
    const char *health = radio();
    {
      Guard guard;
      if(!buffer.next(receiver, health, issue)) return;
    }
    const issue_send_t result = send(health, issue);
    if(result == issue_send_t::gone) return;
    Guard guard;
    if(result == issue_send_t::sent) buffer.sent(receiver, health, issue);
    else if(!buffer.failed(receiver, health, issue)) return;
  }
}

// An issue about a shade or group: "Kitchen: command not sent".  why, a text
// of its own such as the radio's fault, follows when there is one.
void shadeIssueText(char *buff, size_t size, const char *name, const char *what, const char *why);
#endif
