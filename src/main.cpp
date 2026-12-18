// PSXPSU2 rev B ESP-WROOM-02 firmware: WiFi serial bridge to the console's
// serial port, remote power and reset. The logic lives in lib/psxpsu and is
// host-tested; this file is the hardware and network glue.
//
// Pins (rev B schematic):
//   IO5  ENABLE through R18 1k (R8 10k pull-down): high = console rail on
//   IO4  console !RESET, open-drain only: output low to assert, input to release
//   IO14 shell power button, latching, R15 pull-down: high = latched on
//   IO12 shell reset button, R16 100k pull-up: low = pressed
//   IO13 UART0 RX (swapped) <- console TXD
//   IO15 UART0 TX (swapped) -> U6 SN74LVC1G06 (inverting open-drain) -> console RXD,
//        so the UART runs with TX inverted. Low at reset releases RXD.
//   IO16 console CTS: low = asserted. High-Z when the bridge is off.
//   IO1/IO3 stay on J7 SERIAL for flashing and carry the ROM banner, never the console.
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <EEPROM.h>
#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <user_interface.h>

#include "api.h"
#include "bridge.h"
#include "config.h"
#include "power.h"

using namespace psxpsu;

#ifndef PSXPSU_WIFI_SSID
#define PSXPSU_WIFI_SSID ""
#endif
#ifndef PSXPSU_WIFI_PASS
#define PSXPSU_WIFI_PASS ""
#endif
#ifndef PSXPSU_FW_VERSION
#define PSXPSU_FW_VERSION "dev"
#endif

namespace {

constexpr uint8_t kPinEnable = 5;
constexpr uint8_t kPinReset = 4;
constexpr uint8_t kPinPowerButton = 14;
constexpr uint8_t kPinResetButton = 12;
constexpr uint8_t kPinCts = 16;
constexpr uint8_t kPinConsoleTx = 15;
constexpr uint32_t kRtcOffset = 120;  // RTC user block; eboot's OTA command sits at 64
constexpr uint16_t kBridgePort = 23;
constexpr uint32_t kStaGraceMs = 60000;  // STA unconnected this long -> SoftAP too

Config cfg;
Power power;
Reset resetLine;
BridgeStats stats;
Bridge bridge(stats);
ESP8266WebServer web(80);
WiFiServer bridgeServer(kBridgePort);
WiFiClient bridgeClient;
bool rebootPending = false;
uint32_t rebootAt = 0;
bool apOn = false;
uint32_t staLostSince = 0;
char hostname[33];

void driveEnable(bool on) { digitalWrite(kPinEnable, on ? HIGH : LOW); }

void driveReset(bool asserted) {
  // Never output-high: the console has its own 1k pull-up on !RESET.
  digitalWrite(kPinReset, LOW);
  pinMode(kPinReset, asserted ? OUTPUT : INPUT);
}

void saveConfig() {
  uint8_t blob[kConfigBlobSize];
  serialize(cfg, blob);
  for (size_t i = 0; i < kConfigBlobSize; i++) EEPROM.write(i, blob[i]);
  EEPROM.commit();
}

void loadConfig() {
  EEPROM.begin(kConfigBlobSize);
  uint8_t blob[kConfigBlobSize];
  for (size_t i = 0; i < kConfigBlobSize; i++) blob[i] = EEPROM.read(i);
  if (!deserialize(blob, cfg)) {
    defaults(cfg);
    setField(cfg.ssid, sizeof(cfg.ssid), PSXPSU_WIFI_SSID);
    setField(cfg.pass, sizeof(cfg.pass), PSXPSU_WIFI_PASS);
  }
}

void applySerial() {
  Serial.end();
  if (bridgeClient) bridgeClient.stop();
  bridge.reset();
  if (!cfg.bridge) {
    // Passive: RXD released, CTS left to the console's pull-up, RX an input.
    pinMode(kPinConsoleTx, OUTPUT);
    digitalWrite(kPinConsoleTx, LOW);
    pinMode(kPinCts, INPUT);
    pinMode(13, INPUT);
    return;
  }
  Serial.setRxBufferSize(4096);
  Serial.begin(cfg.baud, SERIAL_8N1);
  // Invert TX before moving it to IO15, so IO15 idles low and never pulls RXD.
  USC0(0) |= (1 << UCTXI);
  Serial.swap();
  pinMode(kPinCts, OUTPUT);
  digitalWrite(kPinCts, LOW);
}

struct GlueHooks : Hooks {
  void applySerial() override { ::applySerial(); }
  void saveConfig() override { ::saveConfig(); }
  void scheduleReboot() override {
    rebootPending = true;
    rebootAt = millis() + 500;
  }
  std::string statusExtra() override {
    char b[200];
    snprintf(b, sizeof(b),
             "\"host\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"ap\":%s,\"uptimeMs\":%lu,\"heap\":%u,\"fw\":\"%s\"",
             hostname, WiFi.localIP().toString().c_str(), WiFi.isConnected() ? WiFi.RSSI() : 0,
             apOn ? "true" : "false", static_cast<unsigned long>(millis()), ESP.getFreeHeap(),
             PSXPSU_FW_VERSION);
    return b;
  }
} hooks;

Api api(cfg, power, resetLine, stats, hooks);

void handleApi() {
  Request req;
  req.method = web.method() == HTTP_GET ? "GET" : web.method() == HTTP_POST ? "POST" : "OTHER";
  req.path = web.uri().c_str();
  for (int i = 0; i < web.args(); i++) {
    if (web.argName(i) == "plain") continue;
    req.args[web.argName(i).c_str()] = web.arg(i).c_str();
  }
  req.authorization = web.header("Authorization").c_str();
  Response r = api.handle(req, millis());
  web.send(r.status, r.type.c_str(), r.body.c_str());
}

void startAp() {
  if (apOn) return;
  WiFi.mode(cfg.ssid[0] ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(hostname);
  apOn = true;
}

void stopAp() {
  if (!apOn) return;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  apOn = false;
}

struct UartPort : Port {
  size_t readable() override { return Serial.available(); }
  size_t read(uint8_t* p, size_t n) override { return Serial.readBytes(p, n); }
  size_t writable() override { return Serial.availableForWrite(); }
  size_t write(const uint8_t* p, size_t n) override { return Serial.write(p, n); }
} uartPort;

struct ClientPort : Port {
  size_t readable() override { return bridgeClient.available(); }
  size_t read(uint8_t* p, size_t n) override {
    int r = bridgeClient.read(p, n);
    return r > 0 ? r : 0;
  }
  size_t writable() override { return bridgeClient.availableForWrite(); }
  size_t write(const uint8_t* p, size_t n) override { return bridgeClient.write(p, n); }
} clientPort;

void pumpBridge() {
  if (!cfg.bridge) {
    if (bridgeServer.hasClient()) bridgeServer.accept().stop();
    stats.client = false;
    return;
  }
  if (bridgeServer.hasClient()) {
    if (bridgeClient) bridgeClient.stop();  // the newest client wins
    bridgeClient = bridgeServer.accept();
    bridgeClient.setNoDelay(true);
    bridge.attach();
  }
  bridge.pump(uartPort, bridgeClient.connected() ? &clientPort : nullptr);
}

}  // namespace

void setup() {
  // Restore the rail first: IO5 floated low through R8 while the ESP was in reset.
  const rst_info* ri = ESP.getResetInfoPtr();
  bool cold = ri->reason == REASON_DEFAULT_RST || ri->reason == REASON_EXT_SYS_RST;
  uint32_t word = 0;
  ESP.rtcUserMemoryRead(kRtcOffset, &word, sizeof(word));
  bool rtcOn = false;
  bool rtcValid = rtcUnpack({word}, rtcOn);
  pinMode(kPinPowerButton, INPUT);
  pinMode(kPinResetButton, INPUT);
  loadConfig();
  power.begin(millis(), cold, digitalRead(kPinPowerButton) == HIGH, cfg.boot, cfg.lastOn, rtcValid, rtcOn);
  pinMode(kPinEnable, OUTPUT);
  driveEnable(power.on());
  driveReset(false);

  applySerial();

  if (cfg.host[0]) strncpy(hostname, cfg.host, sizeof(hostname) - 1);
  else snprintf(hostname, sizeof(hostname), "psxpsu-%06x", ESP.getChipId());
  WiFi.persistent(false);
  WiFi.hostname(hostname);
  if (cfg.ssid[0]) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(cfg.ssid, cfg.pass);
  } else {
    startAp();
  }
  staLostSince = millis();
  MDNS.begin(hostname);
  MDNS.addService("http", "tcp", 80);
  MDNS.addService("psxpsu", "tcp", kBridgePort);

  web.collectHeaders("Authorization");
  web.on("/", HTTP_GET, [] { web.send_P(200, "text/html", kIndexHtml); });
  web.onNotFound(handleApi);
  web.begin();
  bridgeServer.begin();
  bridgeServer.setNoDelay(true);

  ArduinoOTA.setHostname(hostname);
  if (cfg.token[0]) ArduinoOTA.setPassword(cfg.token);
  // An OTA reboot drops the console rail (IO5 floats during reset); say so before it happens.
  ArduinoOTA.onStart([] {
    if (bridgeClient) bridgeClient.stop();
  });
  ArduinoOTA.begin();
}

void loop() {
  uint32_t now = millis();
  power.tick(now, digitalRead(kPinPowerButton) == HIGH);
  resetLine.tick(now, digitalRead(kPinResetButton) == LOW);
  driveEnable(power.on());
  driveReset(resetLine.asserted());
  if (power.takeChanged()) {
    uint32_t w = rtcPack(power.on()).word;
    ESP.rtcUserMemoryWrite(kRtcOffset, &w, sizeof(w));
    if (cfg.boot == BootPolicy::Last && cfg.lastOn != power.on()) {
      cfg.lastOn = power.on();
      saveConfig();
    }
  }

  if (cfg.ssid[0]) {
    if (WiFi.isConnected()) {
      staLostSince = now;
      if (apOn && now > kStaGraceMs) stopAp();
    } else if (now - staLostSince > kStaGraceMs) {
      startAp();
    }
  }

  web.handleClient();
  pumpBridge();
  MDNS.update();
  ArduinoOTA.handle();

  if (rebootPending && reached(millis(), rebootAt)) {
    // The rail is restored from RTC memory after the restart.
    ESP.restart();
  }
}
