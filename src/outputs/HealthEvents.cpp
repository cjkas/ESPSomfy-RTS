#include <Arduino.h>
#include <atomic>
#include <stdarg.h>
#include <time.h>
#include <esp_attr.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include "ConfigSettings.h"
#include "ESPNetwork.h"
#include "IssueReport.h"
#include "MqttConnection.h"
#include "MqttDisco.h"
#include "ProtoSocket.h"
#include "Somfy.h"

static const char *TAG = "Health";

extern SomfyShadeController somfy;
extern ConfigSettings settings;
extern MqttConnection mqtt;
extern ESPNetwork net;

// Any task reports, loop() reads.  Only held to copy or compare the text.
static portMUX_TYPE issueLock = portMUX_INITIALIZER_UNLOCKED;
static IssueBuffer issues;
struct IssueGuard {
  IssueGuard() { portENTER_CRITICAL(&issueLock); }
  ~IssueGuard() { portEXIT_CRITICAL(&issueLock); }
};
// An issue came since emitHealth() last looked.
static std::atomic<bool> newIssue{false};
static std::atomic<bool> allocFailed{false};
// Survives a restart, but not a power cut, which leaves it at random.
#define OFFLINE_RESTART_MARK 0x0FF11E5Au
static RTC_NOINIT_ATTR uint32_t offlineRestart;

// An earlier time means the clock isn't set: it starts at 1970.
#define CLOCK_SET_EPOCH 1577836800  // 2020-01-01
// Not millis(), which starts over after 49 days.
static uint32_t uptimeS() { return static_cast<uint32_t>(esp_timer_get_time() / 1000000); }

static void report(issue_severity_t severity, const char *text) {
  IssueGuard guard;
  if(issues.report(severity, text, uptimeS())) newIssue = true;
}
void reportIssue(issue_severity_t severity, const char *format, ...) {
  char text[ISSUE_SIZE];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  report(severity, text);
}
void reportShadeIssue(const char *name, const char *what, const char *why, issue_severity_t severity) {
  char text[ISSUE_SIZE];
  shadeIssueText(text, sizeof(text), name, what, why);
  report(severity, text);
}
send_result_t notTaken() {
  send_result_t result;
  result.why = somfy.transceiver.refusalText();
  if(result.why) return result;
  // No reason left: a full queue, or a fault that has just cleared.
  result.why = "The radio was busy";
  if(!somfy.transceiver.txHasRoom()) result.severity = issue_severity_t::error;
  return result;
}
bool reportTxIssue(const char *name, const somfy_tx_event_t &evt) {
  if(evt.type != tx_event_t::dropped && evt.type != tx_event_t::aborted) return false;
  reportShadeIssue(name, evt.type == tx_event_t::dropped ? ISSUE_NOT_SENT : ISSUE_CUT_SHORT, somfy.transceiver.refusalText());
  return true;
}
void reportAllocFailed() { allocFailed = true; }

void noteOfflineRestart() { offlineRestart = OFFLINE_RESTART_MARK; }
static void restarted(const char *text) {
  ESP_LOGE(TAG, "%s", text);
  reportIssue(issue_severity_t::error, "%s", text);
}
void reportRestartCause() {
  const bool offline = offlineRestart == OFFLINE_RESTART_MARK;
  offlineRestart = 0;
  switch(esp_reset_reason()) {
    case ESP_RST_SW:
      if(offline) restarted("Restarted after being offline for too long: check the network");
      break;
    case ESP_RST_PANIC:
    case ESP_RST_CPU_LOCKUP:
      restarted("Restarted after the firmware crashed");
      break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      restarted("Restarted because the firmware hung");
      break;
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH:
      restarted("Restarted after its supply voltage dropped: check the power supply");
      break;
    default:
      break;
  }
}

static const char *radioHealth() { return radioHealthText(somfy.transceiver.config.enabled, somfy.transceiver.fault()); }
static void fillHealth(device_health_t &out, const char *radio, const issue_t &issue) {
  out.radio = radio;
  memcpy(out.issue, issue.text, sizeof(out.issue));
  out.severity = issueSeverityText(issue.severity);
  out.issueAge = issue.number ? uptimeS() - issue.at : 0;
  out.issueTime = issue.epoch;
}
void readHealth(device_health_t &out) {
  issue_t last;
  {
    IssueGuard guard;
    last = issues.last();
  }
  fillHealth(out, radioHealth(), last);
}

static issue_send_t sendToSockets(const char *radio, const issue_t &issue) {
  device_health_t health;
  fillHealth(health, radio, issue);
  protoSocket.health(health);
  return issue_send_t::sent;
}
static issue_send_t sendToMqtt(const char *radio, const issue_t &issue) {
  // The details go before the issue, so that they are there for whoever acts
  // on it.
  char details[64];
  issueDetails(details, sizeof(details), issueSeverityText(issue.severity), issue.epoch);
  if(mqtt.publish(HEALTH_RADIO_TOPIC, radio, true) && mqtt.publish(HEALTH_DETAILS_TOPIC, details, true) &&
    // An empty payload would delete the retained topic.
    mqtt.publish(HEALTH_ISSUE_TOPIC, issue.text[0] ? issue.text : HEALTH_NO_ISSUE, true)) return issue_send_t::sent;
  if(!mqtt.connected()) return issue_send_t::gone;
  ESP_LOGW(TAG, "MQTT didn't take an issue: %s", issue.text);
  return issue_send_t::failed;
}
void publishHealth() {
  if(!mqtt.connected()) return;
  {
    IssueGuard guard;
    issues.resend(issue_receiver_t::mqtt);
  }
  if(!settings.MQTT.pubDisco) return;
  device_disco_t device;
  device.rootTopic = settings.MQTT.rootTopic;
  device.discoTopic = settings.MQTT.discoTopic;
  device.serverId = settings.serverId;
  device.hostname = settings.hostname;
  device.fwVersion = settings.fwVersion.name;
  for(const health_sensor_t sensor : {health_sensor_t::radio, health_sensor_t::issue}) {
    char topic[128] = "";
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();
    healthDisco(device, sensor, obj, topic, sizeof(topic));
    mqtt.publishDisco(topic, obj, true);
  }
}
void emitHealth() {
  newIssue = false;
  // Without the size, which would make each one a new issue.
  if(allocFailed.exchange(false)) reportIssue(issue_severity_t::error, "Out of memory");
  const time_t epoch = time(nullptr);
  {
    IssueGuard guard;
    if(epoch >= CLOCK_SET_EPOCH) issues.clockIs(static_cast<uint32_t>(epoch), uptimeS());
    if(!settings.MQTT.enabled) issues.skip(issue_receiver_t::mqtt);
  }
  // MQTT and the sockets take a while to notice that the network is gone, and
  // what they are given meanwhile is lost.
  if((net.connected() || net.softAPOpened) && protoSocket.hasSynced())
    sendHealth<IssueGuard>(issues, issue_receiver_t::sockets, radioHealth, sendToSockets);
  if(net.connected() && mqtt.connected())
    sendHealth<IssueGuard>(issues, issue_receiver_t::mqtt, radioHealth, sendToMqtt);
}
void emitNewIssues() {
  if(newIssue) emitHealth();
}
