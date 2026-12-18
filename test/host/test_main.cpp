// Host-side tests for the bridge and power logic. Build and run: make -C test/host
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>

#include "api.h"
#include "bridge.h"
#include "config.h"
#include "power.h"
#include "ring.h"

using namespace psxpsu;

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                       \
  do {                                                                 \
    g_checks++;                                                        \
    if (!(c)) {                                                        \
      g_failed++;                                                      \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
    }                                                                  \
  } while (0)
#define CONTAINS(hay, needle) CHECK(std::string(hay).find(needle) != std::string::npos)

// Run the power machine over a span of time with a constant button level.
static void run(Power& p, uint32_t& now, uint32_t ms, bool button) {
  for (uint32_t i = 0; i < ms; i++) p.tick(++now, button);
}

static void testBootPolicies() {
  Power p;
  p.begin(0, true, false, BootPolicy::Off, true, true, true);
  CHECK(!p.on() && p.cause() == Cause::Boot);  // cold boot ignores RTC
  p.begin(0, true, false, BootPolicy::Last, true, false, false);
  CHECK(p.on());
  p.begin(0, true, false, BootPolicy::Last, false, false, false);
  CHECK(!p.on());
  p.begin(0, true, true, BootPolicy::Button, false, false, false);
  CHECK(p.on());
  p.begin(0, true, false, BootPolicy::Button, true, false, false);
  CHECK(!p.on());
  // Warm reset restores the latched state, whatever the policy.
  p.begin(0, false, false, BootPolicy::Off, false, true, true);
  CHECK(p.on() && p.cause() == Cause::Restored);
  // Warm reset with garbage RTC falls back to the policy.
  p.begin(0, false, false, BootPolicy::Off, true, false, true);
  CHECK(!p.on() && p.cause() == Cause::Boot);
  CHECK(p.takeChanged());
  CHECK(!p.takeChanged());
}

static void testButtonWins() {
  Power p;
  uint32_t now = 1000;
  p.begin(now, true, false, BootPolicy::Off, false, false, false);
  p.takeChanged();
  // No edge at boot: a latched button at boot with policy off stays off.
  Power q;
  q.begin(now, true, true, BootPolicy::Off, false, false, false);
  uint32_t t = now;
  run(q, t, 200, true);
  CHECK(!q.on());

  p.set(now, true);
  CHECK(p.on() && p.cause() == Cause::Remote && p.takeChanged());
  // A 20 ms glitch is not an edge.
  run(p, now, 20, true);
  run(p, now, 100, false);
  CHECK(p.on() && p.cause() == Cause::Remote);
  // A real press latches the button on: no change (already on) but the cause moves.
  run(p, now, 100, true);
  CHECK(p.on() && p.cause() == Cause::Button && p.button());
  // Remote off overrides the latched button...
  p.set(now, false);
  run(p, now, 500, true);
  CHECK(!p.on() && p.cause() == Cause::Remote);
  // ...until the button moves: unlatching it turns off (already off), latching turns on.
  run(p, now, 100, false);
  CHECK(!p.on() && p.cause() == Cause::Button);
  run(p, now, 100, true);
  CHECK(p.on() && p.cause() == Cause::Button);
  // Debounce: accepted after 30 ms stable, not before.
  run(p, now, 29, false);
  CHECK(p.on());
  run(p, now, 2, false);
  CHECK(!p.on());
}

static void testCycle() {
  Power p;
  uint32_t now = 0xfffff000u;  // wraps during the cycle
  p.begin(now, true, false, BootPolicy::Off, false, false, false);
  p.set(now, true);
  CHECK(!p.cycle(now, 99));
  CHECK(!p.cycle(now, 30001));
  CHECK(p.on());
  CHECK(p.cycle(now, 2000));
  CHECK(!p.on() && p.cycling());
  run(p, now, 1999, false);
  CHECK(!p.on());
  run(p, now, 1, false);
  CHECK(p.on() && !p.cycling() && p.cause() == Cause::Cycle);
  // A remote command cancels a pending cycle.
  CHECK(p.cycle(now, 500));
  p.set(now, false);
  run(p, now, 1000, false);
  CHECK(!p.on() && !p.cycling());
  // So does a button edge.
  CHECK(p.cycle(now, 500));
  run(p, now, 100, true);
  CHECK(p.on() && p.cause() == Cause::Button);
  run(p, now, 1000, true);
  CHECK(p.on() && !p.cycling());
}

static void testReset() {
  Reset r;
  uint32_t now = 0;
  r.tick(now, false);
  CHECK(!r.asserted());
  CHECK(!r.pulse(now, 9));
  CHECK(!r.pulse(now, 5001));
  CHECK(r.pulse(now, 250));
  CHECK(r.asserted());
  for (; now < 249; now++) r.tick(now, false);
  CHECK(r.asserted());
  r.tick(250, false);
  CHECK(!r.asserted());
  r.tick(251, true);
  CHECK(r.asserted() && r.button());
  r.tick(252, false);
  CHECK(!r.asserted());
}

static void testConfig() {
  Config c, d;
  defaults(c);
  CHECK(c.baud == 115200 && c.bridge && c.boot == BootPolicy::Button);
  CHECK(setField(c.ssid, sizeof(c.ssid), "farm"));
  CHECK(setField(c.pass, sizeof(c.pass), "hunter22"));
  CHECK(setField(c.host, sizeof(c.host), "psxpsu-3"));
  CHECK(!setField(c.ssid, sizeof(c.ssid), "0123456789012345678901234567890123"));  // 34 chars
  CHECK(!strcmp(c.ssid, "farm"));
  c.baud = 230400;
  c.boot = BootPolicy::Last;
  c.bridge = false;
  c.lastOn = true;
  uint8_t blob[kConfigBlobSize];
  serialize(c, blob);
  defaults(d);
  CHECK(deserialize(blob, d));
  CHECK(!strcmp(d.ssid, "farm") && !strcmp(d.pass, "hunter22") && !strcmp(d.host, "psxpsu-3"));
  CHECK(d.baud == 230400 && d.boot == BootPolicy::Last && !d.bridge && d.lastOn);
  // Every single-bit flip is refused, and the target is left untouched.
  int accepted = 0;
  for (size_t i = 0; i < kConfigBlobSize; i++)
    for (int b = 0; b < 8; b++) {
      uint8_t m[kConfigBlobSize];
      memcpy(m, blob, sizeof(m));
      m[i] ^= 1 << b;
      Config e;
      defaults(e);
      if (deserialize(m, e)) accepted++;
      else if (e.baud != 115200) accepted++;
    }
  CHECK(accepted == 0);
  uint8_t erased[kConfigBlobSize];
  memset(erased, 0xff, sizeof(erased));
  CHECK(!deserialize(erased, d));
  CHECK(validHost("") && validHost("psxpsu-a1") && !validHost("-a") && !validHost("a-") &&
        !validHost("Upper") && !validHost("a.b"));
  CHECK(validBaud(300) && validBaud(2000000) && !validBaud(299) && !validBaud(2000001));
  CHECK(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u);
}

static void testRtc() {
  bool on = false;
  CHECK(rtcUnpack(rtcPack(true), on) && on);
  CHECK(rtcUnpack(rtcPack(false), on) && !on);
  CHECK(!rtcUnpack({0}, on));
  CHECK(!rtcUnpack({0xffffffffu}, on));
  RtcRecord r = rtcPack(true);
  r.word ^= 0x100;
  CHECK(!rtcUnpack(r, on));
}

static void testRing() {
  Ring<8> r;
  uint8_t in[12];
  for (int i = 0; i < 12; i++) in[i] = i;
  CHECK(r.push(in, 6) == 6);
  const uint8_t* p;
  CHECK(r.peek(&p) == 6 && p[0] == 0);
  r.consume(5);
  CHECK(r.push(in + 6, 6) == 6);  // wraps
  CHECK(r.size() == 7 && r.dropped() == 0);
  CHECK(r.push(in, 3) == 1 && r.dropped() == 2);
  std::string out;
  while (!r.empty()) {
    size_t n = r.peek(&p);
    out.append(reinterpret_cast<const char*>(p), n);
    r.consume(n);
  }
  CHECK(out == std::string("\x05\x06\x07\x08\x09\x0a\x0b\x00", 8));
}

// A scripted port: `in` is what it will yield to reads, `out` collects writes,
// readCap/writeCap bound how much one call may take (a slow socket, a full FIFO).
struct FakePort : Port {
  std::string in, out;
  size_t readCap = 1 << 20, writeCap = 1 << 20;
  size_t readable() override { return in.size(); }
  size_t read(uint8_t* p, size_t n) override {
    n = std::min({n, in.size(), readCap});
    memcpy(p, in.data(), n);
    in.erase(0, n);
    return n;
  }
  size_t writable() override { return writeCap; }
  size_t write(const uint8_t* p, size_t n) override {
    n = std::min(n, writeCap);
    out.append(reinterpret_cast<const char*>(p), n);
    return n;
  }
};

static void testBridge() {
  BridgeStats st;
  Bridge b(st);
  FakePort uart, client;

  // No client: console output is discarded, counted, and never replayed.
  uart.in = "stale";
  b.pump(uart, nullptr);
  CHECK(!st.client && st.fromConsole == 5 && uart.in.empty());
  b.attach();
  b.pump(uart, &client);
  CHECK(st.client && client.out.empty());

  // Both directions, byte-exact, including NULs and 0xff (psxmon frames).
  std::string bin("\x00\x01\xff\x7f PING\x00", 9);
  uart.in = bin;
  client.in = std::string("\x00\xfe", 2) + "PONG";
  b.pump(uart, &client);
  CHECK(client.out == bin);
  CHECK(uart.out == std::string("\x00\xfe", 2) + "PONG");
  CHECK(st.toConsole == 6 && st.fromConsole == 14);

  // A slow client: output is held, then delivered in order.
  client.out.clear();
  client.writeCap = 0;
  uart.in = std::string(1000, 'a') + std::string(1000, 'b');
  b.pump(uart, &client);
  CHECK(client.out.empty() && st.dropped == 0);
  client.writeCap = 300;
  for (int i = 0; i < 10; i++) b.pump(uart, &client);
  CHECK(client.out == std::string(1000, 'a') + std::string(1000, 'b'));

  // A stalled client past the 2048-byte buffer: the overflow is dropped and counted.
  client.out.clear();
  client.writeCap = 0;
  uart.in = std::string(3000, 'c');
  b.pump(uart, &client);
  CHECK(st.dropped == 3000 - 2048);
  client.writeCap = 1 << 20;
  b.pump(uart, &client);
  CHECK(client.out == std::string(2048, 'c'));

  // A full UART TX FIFO: client bytes wait in the socket, none are lost.
  uart.out.clear();
  uart.writeCap = 0;
  client.in = std::string(500, 'x');
  b.pump(uart, &client);
  CHECK(uart.out.empty() && client.in.size() == 500);
  uart.writeCap = 128;
  for (int i = 0; i < 4; i++) b.pump(uart, &client);
  CHECK(uart.out == std::string(500, 'x') && client.in.empty());

  // A new client starts clean: nothing buffered for the old one leaks to it.
  client.writeCap = 0;
  uart.in = "for the old client";
  b.pump(uart, &client);
  FakePort fresh;
  b.attach();
  uart.in = "hello";
  b.pump(uart, &fresh);
  CHECK(fresh.out == "hello");
}

struct FakeHooks : Hooks {
  int applied = 0, saved = 0, reboots = 0;
  void applySerial() override { applied++; }
  void saveConfig() override { saved++; }
  void scheduleReboot() override { reboots++; }
  std::string statusExtra() override { return "\"rssi\":-61"; }
};

struct Rig {
  Config cfg;
  Power power;
  Reset reset;
  BridgeStats bridge;
  FakeHooks hooks;
  Api api{cfg, power, reset, bridge, hooks};
  Rig() {
    defaults(cfg);
    power.begin(0, true, false, BootPolicy::Off, false, false, false);
  }
  Response call(const char* method, const char* path, std::map<std::string, std::string> args = {},
                const char* auth = "") {
    Request r;
    r.method = method;
    r.path = path;
    r.args = args;
    r.authorization = auth;
    return api.handle(r, 0);
  }
};

static void testApi() {
  Rig g;
  Response r = g.call("GET", "/api/status");
  CHECK(r.status == 200);
  CONTAINS(r.body, "\"power\":\"off\"");
  CONTAINS(r.body, "\"baud\":115200");
  CONTAINS(r.body, "\"rssi\":-61}");
  CHECK(g.call("GET", "/nope").status == 404);
  CHECK(g.call("GET", "/api/power").status == 405);
  CHECK(g.call("POST", "/api/status").status == 405);

  r = g.call("POST", "/api/power", {{"state", "on"}});
  CHECK(r.status == 200 && g.power.on());
  CONTAINS(r.body, "\"power\":\"on\",\"cause\":\"remote\"");
  CHECK(g.call("POST", "/api/power", {{"state", "toggle"}}).status == 200 && !g.power.on());
  CHECK(g.call("POST", "/api/power", {{"state", "sideways"}}).status == 400);
  CHECK(g.call("POST", "/api/power").status == 400);
  CHECK(g.call("POST", "/api/power", {{"state", "cycle"}, {"ms", "50"}}).status == 400);
  CHECK(g.call("POST", "/api/power", {{"state", "cycle"}, {"ms", "1e3"}}).status == 400);
  r = g.call("POST", "/api/power", {{"state", "cycle"}, {"ms", "1000"}});
  CHECK(r.status == 200 && g.power.cycling());
  CONTAINS(r.body, "\"cycling\":true");

  CHECK(g.call("POST", "/api/reset", {{"ms", "1"}}).status == 400);
  CHECK(g.call("POST", "/api/reset").status == 200 && g.reset.asserted());

  CHECK(g.call("POST", "/api/serial", {{"baud", "99"}}).status == 400);
  CHECK(g.cfg.baud == 115200 && g.hooks.applied == 0);
  CHECK(g.call("POST", "/api/serial", {{"baud", "230400"}, {"enabled", "maybe"}}).status == 400);
  CHECK(g.cfg.baud == 115200);  // a rejected request changes nothing
  CHECK(g.call("POST", "/api/serial", {{"baud", "230400"}}).status == 200);
  CHECK(g.cfg.baud == 230400 && g.hooks.applied == 1 && g.hooks.saved == 1);
  CHECK(g.call("POST", "/api/serial", {{"baud", "230400"}}).status == 200 && g.hooks.applied == 1);
  CHECK(g.call("POST", "/api/serial", {{"enabled", "0"}}).status == 200 && !g.cfg.bridge);

  g.power.set(0, true);
  CHECK(g.call("POST", "/api/config", {{"boot", "last"}}).status == 200);
  CHECK(g.cfg.boot == BootPolicy::Last && g.cfg.lastOn);
  CHECK(g.call("POST", "/api/config", {{"boot", "never"}}).status == 400);
  CHECK(g.call("POST", "/api/config", {{"host", "Bad.Name"}}).status == 400);
  int reboots = g.hooks.reboots;
  CHECK(g.call("POST", "/api/config", {{"host", "psxpsu-farm2"}}).status == 200);
  CHECK(!strcmp(g.cfg.host, "psxpsu-farm2") && g.hooks.reboots == reboots + 1);

  CHECK(g.call("POST", "/api/wifi", {{"pass", "whatever1"}}).status == 400);
  CHECK(g.call("POST", "/api/wifi", {{"ssid", "x"}, {"pass", "short"}}).status == 400);
  r = g.call("POST", "/api/wifi", {{"ssid", "farm \"net\""}, {"pass", "hunter22"}});
  CHECK(r.status == 200 && !strcmp(g.cfg.ssid, "farm \"net\"") && g.hooks.reboots == reboots + 2);
  // Credentials never come back out.
  r = g.call("GET", "/api/status");
  CHECK(r.body.find("hunter22") == std::string::npos);
  CHECK(r.body.find("farm") == std::string::npos);

  // Token: set it, then every POST needs it, status stays open.
  CHECK(g.call("POST", "/api/config", {{"newtoken", "s3cret"}}).status == 200);
  CHECK(g.call("POST", "/api/power", {{"state", "off"}}).status == 401);
  CHECK(g.call("POST", "/api/power", {{"state", "off"}, {"token", "s3cre"}}).status == 401);
  CHECK(g.call("POST", "/api/power", {{"state", "off"}}, "Bearer s3cretx").status == 401);
  CHECK(g.power.on());
  CHECK(g.call("POST", "/api/power", {{"state", "off"}, {"token", "s3cret"}}).status == 200 && !g.power.on());
  CHECK(g.call("POST", "/api/power", {{"state", "on"}}, "Bearer s3cret").status == 200 && g.power.on());
  r = g.call("GET", "/api/status");
  CHECK(r.status == 200 && r.body.find("s3cret") == std::string::npos);
  CONTAINS(r.body, "\"auth\":true");
}

static void testHelpers() {
  CHECK(jsonEscape("a\"b\\c\n\x01") == "a\\\"b\\\\c\\n\\u0001");
  uint32_t v;
  CHECK(parseU32("4294967295", v) && v == 4294967295u);
  CHECK(!parseU32("4294967296", v) && !parseU32("", v) && !parseU32("-1", v) && !parseU32("12a", v));
  CHECK(strstr(kIndexHtml, "/api/status") != nullptr);
}

int main() {
  testBootPolicies();
  testButtonWins();
  testCycle();
  testReset();
  testConfig();
  testRtc();
  testRing();
  testBridge();
  testApi();
  testHelpers();
  printf("%d checks, %d failed\n", g_checks, g_failed);
  if (g_failed == 0) printf("HOST TESTS PASS\n");
  return g_failed ? 1 : 0;
}
