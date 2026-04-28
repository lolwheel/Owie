#ifndef BLE_TRANSPORT_H
#define BLE_TRANSPORT_H

#include <cstddef>
#include <cstdint>

class BmsRelay;

void setupBleTransport(BmsRelay* bmsRelay);
void streamBMSPacket(uint8_t* const buffer, size_t len);

#endif  // BLE_TRANSPORT_H
