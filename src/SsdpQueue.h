#ifndef SSDP_QUEUE_H
#define SSDP_QUEUE_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "SsdpReply.h"

// The search replies waiting for loop() to send them.  It has no lock and
// doesn't read the clock, so the native tests can run it: SSDPClass guards
// it, as the async_udp task fills it and loop() empties it.

// One ssdp:all search takes three slots.
#define SSDP_QUEUE_SIZE             10
#define SSDP_DEVICE_TYPE_SIZE       64

class UPNPDeviceType;
struct ssdp_response_t {
  bool waiting = false;
  uint32_t address = 0;           // IPv4, as IPAddress converts it
  uint16_t port = 0;
  UPNPDeviceType *dev = nullptr;
  uint32_t sendTime = 0;
  char st[SSDP_DEVICE_TYPE_SIZE] = "";
  response_types_t responseType = response_types_t::root;
};

enum class ssdp_queued_t : uint8_t { added, merged, dropped };

class SsdpQueue {
  public:
    // Queues a reply for sendTime.  A search repeated by the same client
    // while its reply waits is merged into it, at the earlier of the two
    // times.  A reply that finds the queue full is dropped and counted.
    ssdp_queued_t add(uint32_t address, uint16_t port, UPNPDeviceType *dev, const char *st,
        response_types_t responseType, uint32_t sendTime) {
      ssdp_response_t *free = nullptr;
      for(ssdp_response_t &q : this->slots) {
        if(!q.waiting) {
          if(!free) free = &q;
        }
        else if(q.address == address && q.port == port && q.responseType == responseType &&
            strncmp(q.st, st, sizeof(q.st) - 1) == 0) {
          q.sendTime = ssdpEarlierDeadline(q.sendTime, sendTime);
          return ssdp_queued_t::merged;
        }
      }
      if(!free) {
        if(this->dropped < UINT16_MAX) this->dropped++;
        return ssdp_queued_t::dropped;
      }
      free->address = address;
      free->port = port;
      free->dev = dev;
      free->sendTime = sendTime;
      free->responseType = responseType;
      strncpy(free->st, st, sizeof(free->st) - 1);
      free->st[sizeof(free->st) - 1] = '\0';
      free->waiting = true;
      return ssdp_queued_t::added;
    }
    // Moves the reply that has been due the longest to out.  False when none
    // is due at now.
    bool takeDue(uint32_t now, ssdp_response_t &out) {
      ssdp_response_t *due = nullptr;
      for(ssdp_response_t &q : this->slots) {
        if(!q.waiting || !ssdpReplyDue(now, q.sendTime)) continue;
        if(!due || now - q.sendTime > now - due->sendTime) due = &q;
      }
      if(!due) return false;
      out = *due;
      due->waiting = false;
      return true;
    }
    // The replies dropped since the last call.
    uint16_t takeDropped() {
      const uint16_t n = this->dropped;
      this->dropped = 0;
      return n;
    }
    void reset() {
      for(ssdp_response_t &q : this->slots) q.waiting = false;
      this->dropped = 0;
    }
  private:
    ssdp_response_t slots[SSDP_QUEUE_SIZE];
    uint16_t dropped = 0;
};
#endif
