#include "config.h"

#include <string.h>

namespace psxpsu {

namespace {
constexpr uint8_t kMagic[4] = {'P', 'S', 'U', '2'};
constexpr uint8_t kVersion = 1;
// Layout offsets inside the blob.
constexpr size_t kOffVersion = 4;
constexpr size_t kOffSsid = 5;
constexpr size_t kOffPass = kOffSsid + sizeof(Config::ssid);
constexpr size_t kOffHost = kOffPass + sizeof(Config::pass);
constexpr size_t kOffToken = kOffHost + sizeof(Config::host);
constexpr size_t kOffBaud = kOffToken + sizeof(Config::token);
constexpr size_t kOffBoot = kOffBaud + 4;
constexpr size_t kOffBridge = kOffBoot + 1;
constexpr size_t kOffLast = kOffBridge + 1;
constexpr size_t kOffCrc = kConfigBlobSize - 4;
static_assert(kOffLast < kOffCrc, "config blob too small");

void put32(uint8_t* p, uint32_t v) {
  p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}
uint32_t get32(const uint8_t* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
// A stored string must carry its terminator inside its field.
bool terminated(const uint8_t* p, size_t cap) { return memchr(p, 0, cap) != nullptr; }

constexpr uint32_t kRtcMagic = 0x50530000u;  // "PS" in the top half
}  // namespace

uint32_t crc32(const uint8_t* p, size_t n, uint32_t crc) {
  crc = ~crc;
  while (n--) {
    crc ^= *p++;
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

void defaults(Config& c) {
  memset(&c, 0, sizeof(c));
  c.baud = kDefaultBaud;
  // With no shell switch fitted IO14 reads low (R15), so this boots off; with one
  // fitted, the console follows the switch like a plain PSU.
  c.boot = BootPolicy::Button;
  c.bridge = true;
  c.lastOn = false;
}

bool validBaud(uint32_t baud) { return baud >= 300 && baud <= 2000000; }

bool setField(char* dst, size_t cap, const char* src) {
  size_t n = strlen(src);
  if (n >= cap) return false;
  memcpy(dst, src, n + 1);
  return true;
}

bool validHost(const char* s) {
  size_t n = strlen(s);
  if (n == 0) return true;
  if (n > 32 || s[0] == '-' || s[n - 1] == '-') return false;
  for (size_t i = 0; i < n; i++) {
    char ch = s[i];
    if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-')) return false;
  }
  return true;
}

void serialize(const Config& c, uint8_t out[kConfigBlobSize]) {
  memset(out, 0, kConfigBlobSize);
  memcpy(out, kMagic, 4);
  out[kOffVersion] = kVersion;
  memcpy(out + kOffSsid, c.ssid, sizeof(c.ssid));
  memcpy(out + kOffPass, c.pass, sizeof(c.pass));
  memcpy(out + kOffHost, c.host, sizeof(c.host));
  memcpy(out + kOffToken, c.token, sizeof(c.token));
  put32(out + kOffBaud, c.baud);
  out[kOffBoot] = static_cast<uint8_t>(c.boot);
  out[kOffBridge] = c.bridge ? 1 : 0;
  out[kOffLast] = c.lastOn ? 1 : 0;
  put32(out + kOffCrc, crc32(out, kOffCrc));
}

bool deserialize(const uint8_t in[kConfigBlobSize], Config& c) {
  if (memcmp(in, kMagic, 4) || in[kOffVersion] != kVersion) return false;
  if (get32(in + kOffCrc) != crc32(in, kOffCrc)) return false;
  if (!terminated(in + kOffSsid, sizeof(c.ssid)) || !terminated(in + kOffPass, sizeof(c.pass)) ||
      !terminated(in + kOffHost, sizeof(c.host)) || !terminated(in + kOffToken, sizeof(c.token)))
    return false;
  uint32_t baud = get32(in + kOffBaud);
  uint8_t boot = in[kOffBoot];
  if (!validBaud(baud) || boot > static_cast<uint8_t>(BootPolicy::Button) || in[kOffBridge] > 1 ||
      in[kOffLast] > 1)
    return false;
  Config t;
  memcpy(t.ssid, in + kOffSsid, sizeof(t.ssid));
  memcpy(t.pass, in + kOffPass, sizeof(t.pass));
  memcpy(t.host, in + kOffHost, sizeof(t.host));
  memcpy(t.token, in + kOffToken, sizeof(t.token));
  if (!validHost(t.host)) return false;
  t.baud = baud;
  t.boot = static_cast<BootPolicy>(boot);
  t.bridge = in[kOffBridge];
  t.lastOn = in[kOffLast];
  c = t;
  return true;
}

RtcRecord rtcPack(bool on) {
  uint32_t v = kRtcMagic | (on ? 1u : 0u);
  // Bits 8-15 hold the complement of the low byte, so a stray magic match fails.
  v |= ((~v & 0xffu) << 8);
  return {v};
}

bool rtcUnpack(RtcRecord r, bool& on) {
  uint32_t v = r.word;
  if ((v & 0xffff0000u) != kRtcMagic) return false;
  uint8_t lo = v & 0xffu;
  if (lo > 1 || ((v >> 8) & 0xffu) != static_cast<uint8_t>(~lo)) return false;
  on = lo;
  return true;
}

}  // namespace psxpsu
