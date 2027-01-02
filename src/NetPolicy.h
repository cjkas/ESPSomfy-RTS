#ifndef NET_POLICY_H
#define NET_POLICY_H
#include <atomic>
#include <stdint.h>
#include "ConnTypes.h"

// The connection loop() aims for, from the stored connType.
//   hasSsid: a WiFi network is set.
//   hasEthernet: the build has Ethernet (HAS_ETHERNET).
//   linkUp, ethStarted: the Ethernet state.
//   ethFailed: ETH.begin failed this boot.  It is not tried again, as each
//     ETH.begin leaks memory, so ethernetpref uses WiFi and ethernet the soft
//     AP from then on.
// ethernetpref without an SSID ends up on the soft AP once Ethernet has no
// link, as wifi without an SSID does.
conn_types_t preferredConn(conn_types_t configured, bool hasSsid, bool hasEthernet,
  bool linkUp, bool ethStarted, bool ethFailed);

// Whether being offline counts toward the offline restart (OfflineWatch).
// preferred is what preferredConn() returned.  The soft AP doesn't count, it
// is where a device without a network belongs, and an Ethernet device without
// a link recovers once the cable is in.  A failed ETH.begin does count: it is
// only tried again after a restart.
bool offlineCounts(conn_types_t preferred, bool ethFailed);

// A drop the device makes itself, to move to another AP or to scan, only counts
// as a lost connection when it lasts longer than this.
#define LINK_DROP_GRACE_MS 30000
// Notices that the connection in use was lost, once for each time.
class LinkWatch {
  conn_types_t up = conn_types_t::unset;
  bool expected = false;
  uint32_t expectedAt = 0;
 public:
  // now is the connection in use, unset for none.  Returns the one that was
  // lost, or unset.  Ethernet taking over from WiFi loses nothing, WiFi
  // standing in for Ethernet does.
  conn_types_t lost(conn_types_t now, uint32_t ms);
  // The device is about to drop the connection itself.
  void expectDrop(uint32_t ms) { this->expected = true; this->expectedAt = ms; }
};

// Hands a connection the network event task reports over to loop(), which
// sets it up.  The event task runs its callbacks holding the core's event
// mutex, so closing the soft AP or changing the WiFi mode there deadlocks it
// (#139).  The event task calls post() and cancel(), loop() take().
class PendingConnect {
  std::atomic<uint8_t> type{(uint8_t)conn_types_t::unset};
 public:
  // Got an IP on that interface.
  void post(conn_types_t t) { this->type.store((uint8_t)t); }
  // Lost that interface: drops it if loop() hasn't set it up yet.
  void cancel(conn_types_t t) {
    uint8_t expected = (uint8_t)t;
    this->type.compare_exchange_strong(expected, (uint8_t)conn_types_t::unset);
  }
  // The connection to set up, or unset.  Clears it.
  conn_types_t take() { return (conn_types_t)this->type.exchange((uint8_t)conn_types_t::unset); }
};
#endif
