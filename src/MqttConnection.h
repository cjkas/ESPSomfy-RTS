#ifndef MQTT_CONNECTION_H
#define MQTT_CONNECTION_H
#include <Arduino.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
class MqttConnection {
  public:
    uint64_t lastConnect = 0;
    bool suspended = false;
    char clientId[32] = {'\0'};
    bool begin();
    bool loop();
    bool end();
    bool connect();
    bool disconnect();
    bool connected();
    void reset();
    // Call it before they change: loop() connects again with the new ones, and
    // that these don't work is an issue again.
    void settingsChange();
    bool unpublish(const char *topic);
    // False when it isn't connected, the payload is too long or sending failed.
    bool publish(const char *topic, const char *payload, bool retain = false);
    bool publish(const char *topic, uint8_t val, bool retain = false);
    bool publish(const char *topic, int8_t val, bool retain = false);
    bool publish(const char *topic, uint32_t val, bool retain = false);
    bool publish(const char *topic, uint16_t val, bool retain = false);
    bool publish(const char *topic, bool val, bool retain = false);
    bool publishBuffer(const char *topic, uint8_t *data, uint16_t len, bool retain = false);
    bool publishDisco(const char *topic, JsonObject &obj, bool retain = false);
    bool subscribe(const char *topic);
    bool unsubscribe(const char *topic);
    static void receive(const char *topic, byte *payload, uint32_t length);
  private:
    // The last try to connect failed: only the first of them is an issue.
    bool failed = false;
};
#endif
