#pragma once

#include <Arduino.h>

#include "types.h"

size_t protoEncodeJsonTelemetry(const AttitudeFrame& frame, const NetStatus& net,
                                const BatterySnapshot& bat, const LinkStats& link,
                                char* dst, size_t cap);
size_t protoEncodeJsonLive(const AttitudeFrame& frame, char* dst, size_t cap);
size_t protoEncodeJsonStatus(const StatusSnapshot& st, char* dst, size_t cap);
size_t protoEncodeJsonOta(const OtaSnapshot& ota, char* dst, size_t cap);
size_t protoEncodeBinTelemetry(const AttitudeFrame& frame, const BatterySnapshot& bat,
                               uint8_t* dst, size_t cap);
size_t protoEncodeEvent(EventCode ev, uint32_t msgId, uint16_t code, char* dst, size_t cap);
size_t protoEncodeBinEvent(EventCode ev, uint32_t msgId, uint16_t code, uint8_t* dst,
                           size_t cap);
size_t protoEncodeSubscribeAck(uint32_t msgId, uint16_t rate, uint8_t code, uint8_t* dst,
                               size_t cap);
size_t protoEncodeControlAck(uint8_t cmd, uint32_t msgId, uint16_t code, int32_t value,
                             uint8_t* dst, size_t cap);
size_t protoEncodeHeartbeat(uint32_t uptime, uint32_t seq, uint32_t msgId, char* dst,
                            size_t cap);
bool protoDecode(const uint8_t* src, size_t len, ParsedFrame& out);
size_t protoEncodeDiscover(uint8_t* dst, size_t cap);
size_t protoEncodeDiscoverAck(uint16_t udpPort, uint32_t ip, uint8_t* dst, size_t cap);