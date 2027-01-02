#include <Arduino.h>
#include <WiFi.h>
#include "Utils.h"
#include "NetPolicy.h"

#ifndef ESPNetwork_h
#define ESPNetwork_h

#define CONNECT_TIMEOUT 20000
#define SSID_SCAN_INTERVAL 600000
// A weak signal moves a dBm or two all the time, so only broadcast real
// changes.
#define RSSI_EMIT_MIN_DBM 3
// How often loop() broadcasts the status: memory, then wifi or ethernet.
// memory is the one event that is always sent, so this must stay well under
// Home Assistant's 60s receive timeout.  A client that connects gets all of it
// straight away in its sync.
#define STATUS_EMIT_MS 30000
// A roaming scan only moves to another AP at least this much stronger.
#define ROAM_MIN_GAIN_DB 6
// How long the device may be offline, with a network configured and no one
// on the soft AP, before it restarts (#139).  Long enough for a router to
// reboot.
#define OFFLINE_RESTART_MS 900000
// The same while someone is on the soft AP: time to set the device up, but
// a phone that stays on the open soft AP can't keep it offline for good.
#define OFFLINE_RESTART_AP_CLIENT_MS 3600000
class ESPNetwork {
  protected:
    OfflineWatch offlineWatch;
    uint32_t lastOfflineCheck = 0;
    void restartIfOffline(conn_types_t ctype);
    void closeSoftAPIfIdle();
    void reportLostLink();
    unsigned long lastEmit = 0;
    unsigned long lastMDNS = 0;
    RssiBroadcast rssiBroadcast;
    int linkSpeed = 0;
    bool _connecting = false;
  public:
    unsigned long lastWifiScan = 0;
    // What the event task reported, for loop() to set up.
    PendingConnect pendingConnect;
    LinkWatch linkWatch;
    bool ethStarted = false;
    // ETH.begin failed this boot, see preferredConn().
    bool ethFailed = false;
    bool wifiFallback = false;
    bool softAPOpened = false;
    bool openingSoftAP = false;
    // Whether the soft AP is open and someone is on it.
    bool softAPHasClient() const { return this->softAPOpened && WiFi.softAPgetStationNum() > 0; }
    conn_types_t connType = conn_types_t::unset;
    conn_types_t connTarget = conn_types_t::unset;
    bool connected();
    bool connecting();
    void clearConnecting();
    conn_types_t preferredConnType();
    // How the device is connected, as clients are told: Ethernet, Wifi or Unknown.
    const char *connTypeName() const {
      if(this->connType == conn_types_t::ethernet) return "Ethernet";
      if(this->connType == conn_types_t::wifi) return "Wifi";
      return "Unknown";
    }
    String ssid;
    String mac;
    int channel;
    int strength;
    int disconnected = 0;
    int connectAttempts = 0;
    uint32_t disconnectTime = 0;
    uint32_t connectStart = 0;
    uint32_t connectTime = 0;
    bool openSoftAP();
    bool connect(conn_types_t ctype);
    bool connectWiFi(const uint8_t *bssid = nullptr, const int32_t channel = -1);
    bool connectWired();
    void setConnected(conn_types_t connType);
    bool getStrongestAP(const char *ssid, uint8_t *bssid, int32_t *channel);
    bool changeAP(const uint8_t *bssid, const int32_t channel);
    //int getStrengthByMac(const char *mac);
    //int getStrengthBySSID(const char *ssid);
    void updateHostname();
    // A scan of every network, hidden ones included, for the WiFi settings.
    // It runs once no roaming scan is, and its networks go to the protocol 2
    // clients that asked (ProtoSocket::wifiNetworks).  loop() only.
    void scanForClients();
    bool setup();
    void loop();
    void end();
    void emitStatus();
    void emitHeap();
    uint32_t getChipId();
    static void networkEvent(WiFiEvent_t event);
};
#endif
