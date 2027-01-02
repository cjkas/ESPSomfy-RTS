#include "MqttDisco.h"

bool isDiscoSwitch(shade_types type) { return type == shade_types::drycontact || type == shade_types::drycontact2; }
void shadeDiscoTopic(const char *discoTopic, uint8_t shadeId, bool isSwitch, char *topic, size_t len) {
  snprintf(topic, len, "%s/%s/%d/config", discoTopic, isSwitch ? "switch" : "cover", shadeId);
}
static const char *deviceClass(shade_types type) {
  switch(type) {
    case shade_types::blind:
      return "blind";
    case shade_types::lgate:
    case shade_types::cgate:
    case shade_types::rgate:
    case shade_types::lgate1:
    case shade_types::cgate1:
    case shade_types::rgate1:
    case shade_types::ldrapery:
    case shade_types::rdrapery:
    case shade_types::cdrapery:
      return "curtain";
    case shade_types::garage1:
    case shade_types::garage3:
      return "garage";
    case shade_types::awning:
      return "awning";
    case shade_types::shutter:
      return "shutter";
    default:
      return "shade";
  }
}
// A topic of the device, under its root topic when it has one.  Uses buff.
static const char *deviceTopic(const device_disco_t &device, const char *name, char *buff, size_t len) {
  if(device.rootTopic[0]) snprintf(buff, len, "%s/%s", device.rootTopic, name);
  else snprintf(buff, len, "%s", name);
  return buff;
}
// Puts the entity on the device and has it follow the device's status.
static void entityDevice(const device_disco_t &device, JsonObject obj, char *topic, size_t len) {
  JsonObject dobj = obj["device"].to<JsonObject>();
  dobj["hw_version"] = device.fwVersion;
  dobj["name"] = device.hostname;
  dobj["mf"] = "cjkas";
  JsonArray arrids = dobj["identifiers"].to<JsonArray>();
  snprintf(topic, len, "mqtt_espsomfyrts_%s", device.serverId);
  arrids.add(topic);
  dobj["model"] = "ESPSomfy-RTS MQTT";
  obj["availability_topic"] = deviceTopic(device, "status", topic, len);
  obj["payload_available"] = "online";
  obj["payload_not_available"] = "offline";
}
void shadeDisco(const shade_disco_t &shade, JsonObject obj, char *topic, size_t len) {
  char name[16];
  snprintf(name, sizeof(name), "shades/%d", shade.shadeId);
  obj["~"] = deviceTopic(shade, name, topic, len);
  entityDevice(shade, obj, topic, len);
  obj["name"] = shade.name;
  snprintf(topic, len, "mqtt_%s_shade%d", shade.serverId, shade.shadeId);
  obj["unique_id"] = topic;
  const bool isSwitch = isDiscoSwitch(shade.shadeType);
  if(!isSwitch) {
    obj["device_class"] = deviceClass(shade.shadeType);
    // Positions count down from open: 0 is open and 100 closed, so an
    // upward move (-1) opens.  An awning, which opens downward, and a
    // flipped position turn that around.
    const bool reversed = shade.flipPosition != (shade.shadeType == shade_types::awning);
    obj["payload_close"] = reversed ? "-1" : "1";
    obj["payload_open"] = reversed ? "1" : "-1";
    obj["position_open"] = reversed ? 100 : 0;
    obj["position_closed"] = reversed ? 0 : 100;
    obj["state_closing"] = reversed ? "-1" : "1";
    obj["state_opening"] = reversed ? "1" : "-1";
    if(shade.tiltType != tilt_types::tiltonly) {
      obj["command_topic"] = "~/direction/set";
      obj["position_topic"] = "~/position";
      obj["set_position_topic"] = "~/target/set";
      obj["state_topic"] = "~/direction";
      obj["payload_stop"] = "0";
      obj["state_stopped"] = "0";
    }
    else {
      obj["payload_close"] = nullptr;
      obj["payload_open"] = nullptr;
      obj["payload_stop"] = nullptr;
    }
    if(shade.tiltType != tilt_types::none) {
      obj["tilt_command_topic"] = "~/tiltTarget/set";
      obj["tilt_status_topic"] = "~/tiltPosition";
    }
  }
  else {
    obj["payload_on"] = 100;
    obj["payload_off"] = 0;
    obj["state_off"] = 0;
    obj["state_on"] = 100;
    obj["state_topic"] = "~/position";
    obj["command_topic"] = "~/target/set";
  }
  obj["enabled_by_default"] = true;
  shadeDiscoTopic(shade.discoTopic, shade.shadeId, isSwitch, topic, len);
}
void issueDetails(char *buff, size_t len, const char *severity, uint32_t time) {
  if(!severity[0]) severity = "none";
  if(time) snprintf(buff, len, "{\"severity\":\"%s\",\"time\":%lu}", severity, (unsigned long)time);
  else snprintf(buff, len, "{\"severity\":\"%s\"}", severity);
}
void healthDisco(const device_disco_t &device, health_sensor_t sensor, JsonObject obj, char *topic, size_t len) {
  const bool radio = sensor == health_sensor_t::radio;
  const char *name = radio ? HEALTH_RADIO_TOPIC : HEALTH_ISSUE_TOPIC;
  entityDevice(device, obj, topic, len);
  obj["name"] = radio ? "Radio state" : "Last issue";
  snprintf(topic, len, "mqtt_%s_%s", device.serverId, name);
  obj["unique_id"] = topic;
  obj["state_topic"] = deviceTopic(device, name, topic, len);
  obj["entity_category"] = "diagnostic";
  obj["icon"] = radio ? "mdi:radio-tower" : "mdi:alert-circle-outline";
  if(radio) {
    obj["device_class"] = "enum";
    // radioHealthText() as the template leaves it.
    JsonArray options = obj["options"].to<JsonArray>();
    options.add("Healthy");
    options.add("Not healthy");
    options.add("Disabled");
    obj["value_template"] = "{{ value | capitalize }}";
  }
  else {
    obj["json_attributes_topic"] = deviceTopic(device, HEALTH_DETAILS_TOPIC, topic, len);
  }
  snprintf(topic, len, "%s/sensor/%s/%s/config", device.discoTopic, device.serverId, name);
}
