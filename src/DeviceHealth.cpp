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

bool LastIssue::report(issue_severity_t severity, const char *text, uint32_t nowS) {
  if(!text || !text[0]) return false;
  const bool same = severity == this->level && strncmp(this->issue, text, sizeof(this->issue) - 1) == 0;
  const bool repeated = same && nowS - this->lastReport < ISSUE_REPEAT_S;
  this->lastReport = nowS;
  if(repeated) return false;
  if(!same) {
    strncpy(this->issue, text, sizeof(this->issue) - 1);
    this->issue[sizeof(this->issue) - 1] = '\0';
  }
  this->level = severity;
  this->since = nowS;
  this->count++;
  return true;
}

void shadeIssueText(char *buff, size_t size, const char *name, const char *what, const char *why) {
  if(why && why[0]) snprintf(buff, size, "%s: %s. %s", name, what, why);
  else snprintf(buff, size, "%s: %s", name, what);
}
