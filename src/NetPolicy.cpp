#include "NetPolicy.h"

conn_types_t preferredConn(conn_types_t configured, bool hasSsid, bool hasEthernet,
  bool linkUp, bool ethStarted, bool ethFailed) {
  const conn_types_t wifiOrAp = hasSsid ? conn_types_t::wifi : conn_types_t::ap;
  // Not tried yet, or it has a link.
  const bool ethUsable = linkUp || (!ethStarted && !ethFailed);
  switch(configured) {
    case conn_types_t::wifi:
      return wifiOrAp;
    case conn_types_t::unset:
    case conn_types_t::ap:
      return conn_types_t::ap;
    case conn_types_t::ethernetpref:
      // On a chip without Ethernet it was stored by a backup or an older UI.
      if(!hasEthernet) return wifiOrAp;
      return ethUsable ? conn_types_t::ethernet : wifiOrAp;
    case conn_types_t::ethernet:
      if(!hasEthernet) return wifiOrAp;
      return ethUsable ? conn_types_t::ethernet : conn_types_t::ap;
    default:
      return configured;
  }
}
bool offlineCounts(conn_types_t preferred, bool ethFailed) {
  return preferred != conn_types_t::ap || ethFailed;
}
conn_types_t LinkWatch::lost(conn_types_t now, uint32_t ms) {
  if(this->expected && ms - this->expectedAt >= LINK_DROP_GRACE_MS) this->expected = false;
  if(now == conn_types_t::unset && this->expected) return conn_types_t::unset;
  const conn_types_t before = this->up;
  this->up = now;
  if(now == before) return conn_types_t::unset;
  return now == conn_types_t::unset || before == conn_types_t::ethernet ? before : conn_types_t::unset;
}
