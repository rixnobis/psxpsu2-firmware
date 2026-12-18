#pragma once

#include <stddef.h>
#include <stdint.h>

#include "power.h"

namespace psxpsu {

struct Config {
  char ssid[33];
  char pass[65];
  char host[33];   // empty = psxpsu-<chip id>
  char token[41];  // empty = no auth on POSTs
  uint32_t baud;
  BootPolicy boot;
  bool bridge;     // false = console serial pins left passive
  bool lastOn;     // rail state for BootPolicy::Last
};

constexpr uint32_t kDefaultBaud = 115200;
constexpr size_t kConfigBlobSize = 256;

void defaults(Config& c);
bool validBaud(uint32_t baud);
// Copies a NUL-terminated string into a fixed field; false (field untouched)
// if it does not fit.
bool setField(char* dst, size_t cap, const char* src);
// Hostname rule (RFC 952/1123 label): 1-32 of [a-z0-9-], no leading or
// trailing dash. Empty is allowed and means the default.
bool validHost(const char* s);

// Fixed-size blob: "PSU2", version, fields, CRC32 over everything before it.
void serialize(const Config& c, uint8_t out[kConfigBlobSize]);
bool deserialize(const uint8_t in[kConfigBlobSize], Config& c);

// Four bytes of RTC user memory: survives a warm reset, not a power cycle.
struct RtcRecord {
  uint32_t word;
};
RtcRecord rtcPack(bool on);
bool rtcUnpack(RtcRecord r, bool& on);

uint32_t crc32(const uint8_t* p, size_t n, uint32_t crc = 0);

}  // namespace psxpsu
