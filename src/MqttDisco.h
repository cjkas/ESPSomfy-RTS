#ifndef MQTT_DISCO_H
#define MQTT_DISCO_H
#include <ArduinoJson.h>
#include "ShadeTypes.h"

// What Home Assistant's MQTT discovery needs to know about a shade.  Kept
// free of the shade model and MQTT so the config it gets can be unit tested
// on the PC (pio test -e native).
// The MQTT and general settings every config needs.
struct device_disco_t {
  const char *rootTopic = "";
  const char *discoTopic = "";
  const char *serverId = "";
  const char *hostname = "";
  const char *fwVersion = "";
};
struct shade_disco_t : device_disco_t {
  uint8_t shadeId = 0;
  const char *name = "";
  shade_types shadeType = shade_types::roller;
  tilt_types tiltType = tilt_types::none;
  bool flipPosition = false;
};
// Dry contacts are switches, the rest covers.
bool isDiscoSwitch(shade_types type);
// Where the shade's config goes: <discoTopic>/cover/<id>/config or
// <discoTopic>/switch/<id>/config.
void shadeDiscoTopic(const char *discoTopic, uint8_t shadeId, bool isSwitch, char *topic, size_t len);
// Fills obj with the shade's config and topic with where it goes.
void shadeDisco(const shade_disco_t &shade, JsonObject obj, char *topic, size_t len);

// The device's health (DeviceHealth.h): a sensor for the radio and one for the
// last issue, on the same device as the shades.  The issue's severity has a
// topic of its own and is an attribute of the issue's sensor.
#define HEALTH_RADIO_TOPIC "radioState"
#define HEALTH_ISSUE_TOPIC "lastIssue"
#define HEALTH_SEVERITY_TOPIC "lastIssueSeverity"
#define HEALTH_NO_SEVERITY "none"
// What lastIssue says when there is none.  Not "None", which Home Assistant
// takes for an unknown state.
#define HEALTH_NO_ISSUE "No issues"
enum class health_sensor_t : uint8_t { radio, issue };
// Fills obj with the sensor's config and topic with where it goes:
// <discoTopic>/sensor/<serverId>/<topic>/config.
void healthDisco(const device_disco_t &device, health_sensor_t sensor, JsonObject obj, char *topic, size_t len);
#endif
