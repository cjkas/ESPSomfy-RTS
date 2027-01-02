#ifndef SHADES_HEARING_H
#define SHADES_HEARING_H
#include <stdint.h>

// The shades whose motors hear the remote with this address, a bit each (the
// shade's index): its own remote's, a linked remote's, or those in the group
// whose remote it is.  0 for an address nobody has.  Takes the shade model's
// arrays, so only loop() may call it on the live ones (ADR 0002); the unit
// tests pass their own (pio test -e native).
template<class Shade, uint8_t Shades, class Group, uint8_t Groups>
uint32_t shadesHearing(Shade (&shades)[Shades], Group (&groups)[Groups], uint32_t address) {
  static_assert(Shades <= 32, "a shade needs a bit in somfy_tx_job_t::shades");
  // What an empty slot for a linked remote has.
  if(address == 0) return 0;
  uint32_t found = 0;
  for(uint8_t i = 0; i < Shades; i++) {
    Shade &shade = shades[i];
    if(shade.getShadeId() == 255) continue;
    bool hears = shade.getRemoteAddress() == address;
    for(auto &remote : shade.linkedRemotes) hears = hears || remote.getRemoteAddress() == address;
    for(Group &group : groups) {
      if(hears) break;
      if(group.getGroupId() == 255 || group.getRemoteAddress() != address) continue;
      for(uint8_t id : group.linkedShades) hears = hears || id == shade.getShadeId();
    }
    if(hears) found |= 1UL << i;
  }
  return found;
}
#endif
