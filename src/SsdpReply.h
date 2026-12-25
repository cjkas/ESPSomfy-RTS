#ifndef SSDP_REPLY_H
#define SSDP_REPLY_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// How the device answers an M-SEARCH, worked out apart from the sockets so
// the native tests can check it.  Every answer goes through SSDPClass's send
// queue and is built in loop(): the async_udp task that parses the search
// has a 4 KB stack, and building a response there can overflow it.

typedef enum {
  root,
  uuid,
  deviceType
} response_types_t;

enum class ssdp_search_t : uint8_t { none, all, root, uuid, urn };

// UPnP 1.1 caps MX at 5 s.
constexpr uint8_t SSDP_MAX_REPLY_WAIT = 5;

inline ssdp_search_t ssdpSearchKind(const char *st) {
  if(strcmp(st, "ssdp:all") == 0) return ssdp_search_t::all;
  if(strcmp(st, "upnp:rootdevice") == 0) return ssdp_search_t::root;
  if(strncmp(st, "uuid:", 5) == 0) return ssdp_search_t::uuid;
  if(strncmp(st, "urn:", 4) == 0) return ssdp_search_t::urn;
  return ssdp_search_t::none;
}

// The MX header, held to what a uint8_t can carry: assigned as it is, 256
// would wrap to 0 and the search be refused.  0 for one that isn't a
// positive number.
inline uint8_t ssdpParseMx(const char *value) {
  const long mx = strtol(value, nullptr, 10);
  if(mx <= 0) return 0;
  return mx > UINT8_MAX ? UINT8_MAX : static_cast<uint8_t>(mx);
}

// The seconds a reply may be spread over: a unicast search is answered on
// the next pass of loop(), a multicast one within its MX, capped so a large
// MX can't hold a queue slot for minutes.
inline uint8_t ssdpReplyWait(bool multicast, uint8_t mx) {
  if(!multicast) return 0;
  return mx > SSDP_MAX_REPLY_WAIT ? SSDP_MAX_REPLY_WAIT : mx;
}

// The UUID a uuid: search asks for.  The device stores it without the
// prefix.
inline const char *ssdpSearchUuid(const char *st) {
  return strncmp(st, "uuid:", 5) == 0 ? st + 5 : st;
}

// The ST of a reply.  Each of the three replies to ssdp:all carries its own
// ST; any other search is answered with the ST it asked for.
inline const char *ssdpReplySt(const char *searchSt, response_types_t type, const char *devUuid,
    const char *devType, char *buf, size_t len) {
  if(strcmp(searchSt, "ssdp:all") != 0) return searchSt;
  switch(type) {
    case response_types_t::root: return "upnp:rootdevice";
    case response_types_t::uuid:
      snprintf(buf, len, "uuid:%s", devUuid);
      return buf;
    default: return devType;
  }
}

// Whether a reply queued for sendTime is due at now, across millis()
// wrapping.
inline bool ssdpReplyDue(uint32_t now, uint32_t sendTime) {
  return static_cast<int32_t>(now - sendTime) >= 0;
}

// Coalescing searches must never postpone a queued reply. Both deadlines
// are close enough to compare with the same wrap-safe check as dispatch.
inline uint32_t ssdpEarlierDeadline(uint32_t queued, uint32_t incoming) {
  return ssdpReplyDue(incoming, queued) ? queued : incoming;
}
#endif
