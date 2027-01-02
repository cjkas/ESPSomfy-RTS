#include <Arduino.h>
#include <atomic>
#include <stdarg.h>
#include <time.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <esp_timer.h>
#include "ConfigSettings.h"
#include "ESPNetwork.h"
#include "IssueReport.h"
#include "MqttConnection.h"
#include "MqttDisco.h"
#include "ProtoSocket.h"
#include "Somfy.h"

extern SomfyShadeController somfy;
extern ConfigSettings settings;
extern MqttConnection mqtt;
extern ESPNetwork net;

// Any task reports, loop() reads.  Only held to copy or compare the text.
static portMUX_TYPE issueLock = portMUX_INITIALIZER_UNLOCKED;
static IssueBuffer issues;
static std::atomic<bool> allocFailed{false};
// Survives a restart, but not a power cut, which leaves it at random.
#define OFFLINE_RESTART_MARK 0x0FF11E5Au
static RTC_NOINIT_ATTR uint32_t offlineRestart;

// Not millis(), which starts over after 49 days.
// An earlier time means the clock isn't set: it starts at 1970.
#define CLOCK_SET_EPOCH 1577836800  // 2020-01-01
static uint32_t uptimeS() { return static_cast<uint32_t>(esp_timer_get_time() / 1000000); }

static void report(issue_severity_t severity, const char *text) {
  const uint32_t now = uptimeS();
  portENTER_CRITICAL(&issueLock);
  issues.report(severity, text, now);
  portEXIT_CRITICAL(&issueLock);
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
const char *notTakenText() {
  // No reason left: a full queue, or a fault that has just cleared.
  const char *why = somfy.transceiver.refusalText();
  return why ? why : "The radio was busy";
}
void reportTxIssue(const char *name, const somfy_tx_event_t &evt) {
  if(evt.type == tx_event_t::dropped) reportShadeIssue(name, ISSUE_NOT_SENT, somfy.transceiver.refusalText());
  else if(evt.type == tx_event_t::aborted) reportShadeIssue(name, ISSUE_CUT_SHORT, somfy.transceiver.refusalText());
}
void reportAllocFailed() { allocFailed = true; }

void noteOfflineRestart() { offlineRestart = OFFLINE_RESTART_MARK; }
void reportRestartCause() {
  const bool offline = offlineRestart == OFFLINE_RESTART_MARK;
  offlineRestart = 0;
  switch(esp_reset_reason()) {
    case ESP_RST_SW:
      if(offline) reportIssue(issue_severity_t::error, "Restarted after being offline for too long: check the network");
      break;
    case ESP_RST_PANIC:
    case ESP_RST_CPU_LOCKUP:
      reportIssue(issue_severity_t::error, "Restarted after the firmware crashed");
      break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      reportIssue(issue_severity_t::error, "Restarted because the firmware hung");
      break;
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH:
      reportIssue(issue_severity_t::error, "Restarted after its supply voltage dropped: check the power supply");
      break;
    default:
      break;
  }
}

static const char *radioHealth() { return radioHealthText(somfy.transceiver.config.enabled, somfy.transceiver.fault()); }
// Under the lock, so that the time it reads is never before the issue's.
static void fillIssue(device_health_t &out, const issue_t &issue) {
  memcpy(out.issue, issue.text, sizeof(out.issue));
  out.severity = issueSeverityText(issue.severity);
  out.issueAge = issue.number ? uptimeS() - issue.at : 0;
  out.issueTime = issue.epoch;
}
void readHealth(device_health_t &out) {
  out.radio = radioHealth();
  portENTER_CRITICAL(&issueLock);
  fillIssue(out, issues.last());
  portEXIT_CRITICAL(&issueLock);
}
// The oldest issue the receiver has yet to get.  Its number, 0 for none.
static uint32_t readWaiting(issue_receiver_t receiver, device_health_t &out) {
  out.radio = radioHealth();
  uint32_t number = 0;
  portENTER_CRITICAL(&issueLock);
  if(const issue_t *issue = issues.waiting(receiver)) {
    fillIssue(out, *issue);
    number = issue->number;
  }
  portEXIT_CRITICAL(&issueLock);
  return number;
}

static void publishIssue(const device_health_t &health) {
  // The details go first, so that they are there for whoever acts on the issue.
  char details[64];
  issueDetails(details, sizeof(details), health.severity, health.issueTime);
  mqtt.publish(HEALTH_DETAILS_TOPIC, details, true);
  // An empty payload would delete the retained topic.
  mqtt.publish(HEALTH_ISSUE_TOPIC, health.issue[0] ? health.issue : HEALTH_NO_ISSUE, true);
}
void publishHealth() {
  if(!mqtt.connected()) return;
  device_health_t health;
  // emitHealth() sends the issues that wait, oldest first.
  const bool waiting = readWaiting(issue_receiver_t::mqtt, health) != 0;
  mqtt.publish(HEALTH_RADIO_TOPIC, health.radio, true);
  if(!waiting) {
    readHealth(health);
    publishIssue(health);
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
static bool sendToSockets(const device_health_t &health) {
  protoSocket.health(health);
  return true;
}
static bool sendToMqtt(const device_health_t &health) {
  mqtt.publish(HEALTH_RADIO_TOPIC, health.radio, true);
  publishIssue(health);
  return mqtt.connected();
}
// What a receiver was last sent.
struct health_sent_t {
  const char *radio = nullptr;
  uint32_t issueTime = 0;
};
static void emitTo(issue_receiver_t receiver, health_sent_t &sent, bool (*send)(const device_health_t &)) {
  device_health_t health;
  bool any = false;
  for(uint8_t i = 0; i < ISSUE_BUFFER; i++) {
    const uint32_t number = readWaiting(receiver, health);
    if(number == 0) break;
    // It stays in the buffer.
    if(!send(health)) return;
    portENTER_CRITICAL(&issueLock);
    issues.sent(receiver, number);
    portEXIT_CRITICAL(&issueLock);
    any = true;
    sent.radio = health.radio;
    sent.issueTime = health.issueTime;
  }
  if(any) return;
  readHealth(health);
  // radioHealthText() returns one of three literals, always the same ones.  The
  // issue's time changes when the clock is set after it was sent.
  if(health.radio == sent.radio && health.issueTime == sent.issueTime) return;
  if(!send(health)) return;
  sent.radio = health.radio;
  sent.issueTime = health.issueTime;
}
void emitHealth() {
  // Without the size, which would make each one a new issue.
  if(allocFailed.exchange(false)) reportIssue(issue_severity_t::error, "Out of memory");
  const time_t epoch = time(nullptr);
  const uint32_t now = uptimeS();
  portENTER_CRITICAL(&issueLock);
  if(epoch >= CLOCK_SET_EPOCH) issues.clockIs(static_cast<uint32_t>(epoch), now);
  if(!settings.MQTT.enabled) issues.skip(issue_receiver_t::mqtt);
  portEXIT_CRITICAL(&issueLock);
  // MQTT and the sockets take a while to notice that the network is gone, and
  // what they are given meanwhile is lost.
  static health_sent_t sockets, broker;
  if((net.connected() || net.softAPOpened) && protoSocket.hasSynced()) emitTo(issue_receiver_t::sockets, sockets, sendToSockets);
  if(net.connected() && mqtt.connected()) emitTo(issue_receiver_t::mqtt, broker, sendToMqtt);
}
