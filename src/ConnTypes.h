#ifndef CONN_TYPES_H
#define CONN_TYPES_H
#include <stdint.h>

// How the device connects, as stored in the settings, and how it is connected
// right now (ESPNetwork::connType).
enum class conn_types_t : uint8_t {
    unset = 0x00,
    wifi = 0x01,
    ethernet = 0x02,
    ethernetpref = 0x03,
    ap = 0x04
};
#endif
