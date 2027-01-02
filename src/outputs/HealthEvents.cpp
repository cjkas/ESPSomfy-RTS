#include <Arduino.h>
#include <atomic>
#include <stdarg.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <esp_timer.h>
#include "ConfigSettings.h"
#include "IssueReport.h"
#include "MqttConnection.h"
#include "MqttDisco.h"
#include "ProtoSocket.h"
#include "Somfy.h"

extern SomfyShadeController somfy;
extern ConfigSettings settings;
extern MqttConnection mqtt;

// Any task reports, loop() reads.  Only held to copy or compare the text.
static portMUX_TYPE issueLock = portMUX_INITIALIZER_UNLOCKED;
static LastIssue lastIssue;
static std::atomic<bool> allocFailed{false};
// Survives a restart, but not a power cut, which leaves it at random.
#define OFFLINE_RESTART_MARK 0x0FF11E5Au
static RTC_NOINIT_ATTR uint32_t offlineRestart;

// Not millis(), which starts over after 49 days.
static uint32_t uptimeS() { return static_cast<uint32_t>(esp_timer_get_time() / 1000000); }

static void report(issue_severity_t severity, const char *text) {
  const uint32_t now = uptimeS();
  portENTER_CRITICAL(&issueLock);
  lastIssue.report(severity, text, now);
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
void readHealth(device_health_t &out) {
  out.radio = radioHealth();
  const uint32_t now = uptimeS();
  portENTER_CRITICAL(&issueLock);
  memcpy(out.issue, lastIssue.text(), sizeof(out.issue));
  out.severity = issueSeverityText(lastIssue.severity());
  out.issueAge = lastIssue.age(now);
  portEXIT_CRITICAL(&issueLock);
}

static void publishState(const device_health_t &health) {
  mqtt.publish(HEALTH_RADIO_TOPIC, health.radio, true);
  // An empty payload would delete the retained topic.  The severity goes first,
  // so that it is there for whoever acts on the issue.
  mqtt.publish(HEALTH_SEVERITY_TOPIC, health.severity[0] ? health.severity : HEALTH_NO_SEVERITY, true);
  mqtt.publish(HEALTH_ISSUE_TOPIC, health.issue[0] ? health.issue : HEALTH_NO_ISSUE, true);
}
void publishHealth() {
  if(!mqtt.connected()) return;
  device_health_t health;
  readHealth(health);
  publishState(health);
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
  // Without the size, which would make each one a new issue.
  if(allocFailed.exchange(false)) reportIssue(issue_severity_t::error, "Out of memory");
  static const char *sentRadio = nullptr;
  static uint32_t sentVersion = 0;
  portENTER_CRITICAL(&issueLock);
  const uint32_t version = lastIssue.version();
  portEXIT_CRITICAL(&issueLock);
  // radioHealthText() returns one of three literals, always the same ones.
  if(radioHealth() == sentRadio && version == sentVersion) return;
  device_health_t health;
  readHealth(health);
  // What is sent, not what was compared: the radio task may have changed it.
  sentRadio = health.radio;
  sentVersion = version;
  protoSocket.health(health);
  // While it isn't connected, publishHealth() sends it once it is.
  if(mqtt.connected()) publishState(health);
}
