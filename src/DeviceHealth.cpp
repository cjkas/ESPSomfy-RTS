#include <stdio.h>
#include <string.h>
#include "DeviceHealth.h"

const char *radioHealthText(bool enabled, radio_fault_t fault) {
  if(!enabled) return "disabled";
  return fault == radio_fault_t::none ? "healthy" : "not healthy";
}

const char *issueSeverityText(issue_severity_t severity) {
  switch(severity) {
    case issue_severity_t::error: return "error";
    case issue_severity_t::warning: return "warning";
    default: return "";
  }
}

bool IssueBuffer::report(issue_severity_t severity, const char *text, uint32_t nowS) {
  if(!text || !text[0]) return false;
  const issue_t &newest = this->last();
  const bool same = severity == newest.severity && strncmp(newest.text, text, sizeof(newest.text) - 1) == 0;
  const bool repeated = same && nowS - this->lastReport < ISSUE_REPEAT_S;
  this->lastReport = nowS;
  if(repeated) return false;
  issue_t &issue = this->issues[this->count % ISSUE_BUFFER];
  strncpy(issue.text, text, sizeof(issue.text) - 1);
  issue.text[sizeof(issue.text) - 1] = '\0';
  issue.severity = severity;
  issue.at = nowS;
  issue.epoch = 0;
  issue.number = ++this->count;
  return true;
}
void IssueBuffer::clockIs(uint32_t epoch, uint32_t nowS) {
  for(issue_t &issue : this->issues)
    if(issue.number != 0 && issue.epoch == 0) issue.epoch = epoch - (nowS - issue.at);
}
const issue_t *IssueBuffer::waiting(issue_receiver_t receiver) const {
  uint32_t number = this->sentUpTo[static_cast<uint8_t>(receiver)] + 1;
  if(number > this->count) return nullptr;
  // The ones before it were replaced.
  if(this->count - number >= ISSUE_BUFFER) number = this->count - ISSUE_BUFFER + 1;
  return &this->issues[(number - 1) % ISSUE_BUFFER];
}

void shadeIssueText(char *buff, size_t size, const char *name, const char *what, const char *why) {
  if(why && why[0]) snprintf(buff, size, "%s: %s. %s", name, what, why);
  else snprintf(buff, size, "%s: %s", name, what);
}
