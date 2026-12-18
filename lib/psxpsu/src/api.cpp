#include "api.h"

#include <stdio.h>
#include <string.h>

#ifdef ARDUINO
#include <pgmspace.h>
#define PSXPSU_PROGMEM PROGMEM
#else
#define PSXPSU_PROGMEM
#endif

namespace psxpsu {

namespace {

Response json(int status, const std::string& body) {
  Response r;
  r.status = status;
  r.body = body;
  return r;
}

Response error(int status, const char* msg) {
  return json(status, std::string("{\"error\":\"") + jsonEscape(msg) + "\"}");
}

const std::string* arg(const Request& req, const char* name) {
  auto it = req.args.find(name);
  return it == req.args.end() ? nullptr : &it->second;
}

bool constTimeEq(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char d = 0;
  for (size_t i = 0; i < a.size(); i++) d |= a[i] ^ b[i];
  return d == 0;
}

const char* onOff(bool b) { return b ? "\"on\"" : "\"off\""; }

}  // namespace

std::string jsonEscape(const std::string& s) {
  std::string o;
  for (unsigned char ch : s) {
    switch (ch) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (ch < 0x20) {
          char b[8];
          snprintf(b, sizeof(b), "\\u%04x", ch);
          o += b;
        } else {
          o += static_cast<char>(ch);
        }
    }
  }
  return o;
}

bool parseU32(const std::string& s, uint32_t& out) {
  if (s.empty() || s.size() > 10) return false;
  uint64_t v = 0;
  for (char ch : s) {
    if (ch < '0' || ch > '9') return false;
    v = v * 10 + (ch - '0');
  }
  if (v > 0xffffffffull) return false;
  out = static_cast<uint32_t>(v);
  return true;
}

bool Api::authorized(const Request& req) const {
  if (!cfg_.token[0]) return true;
  std::string token(cfg_.token);
  if (const std::string* t = arg(req, "token"))
    if (constTimeEq(*t, token)) return true;
  return constTimeEq(req.authorization, "Bearer " + token);
}

std::string Api::status() const {
  char num[128];
  std::string s = "{\"power\":";
  s += onOff(power_.on());
  s += ",\"cause\":\"";
  s += toString(power_.cause());
  s += "\",\"cycling\":";
  s += power_.cycling() ? "true" : "false";
  s += ",\"button\":";
  s += onOff(power_.button());
  s += ",\"reset\":";
  s += reset_.asserted() ? "true" : "false";
  s += ",\"resetButton\":";
  s += reset_.button() ? "true" : "false";
  s += ",\"boot\":\"";
  s += toString(cfg_.boot);
  s += "\",\"bridge\":{\"enabled\":";
  s += cfg_.bridge ? "true" : "false";
  snprintf(num, sizeof(num), ",\"baud\":%lu,\"client\":%s,\"toConsole\":%lu,\"fromConsole\":%lu,\"dropped\":%lu}",
           static_cast<unsigned long>(cfg_.baud), bridge_.client ? "true" : "false",
           static_cast<unsigned long>(bridge_.toConsole), static_cast<unsigned long>(bridge_.fromConsole),
           static_cast<unsigned long>(bridge_.dropped));
  s += num;
  s += ",\"auth\":";
  s += cfg_.token[0] ? "true" : "false";
  std::string extra = hooks_.statusExtra();
  if (!extra.empty()) {
    s += ',';
    s += extra;
  }
  s += '}';
  return s;
}

Response Api::handle(const Request& req, uint32_t now) {
  const std::string& p = req.path;
  if (p == "/api/status") {
    if (req.method != "GET") return error(405, "GET only");
    return json(200, status());
  }
  bool known = p == "/api/power" || p == "/api/reset" || p == "/api/serial" || p == "/api/config" ||
               p == "/api/wifi";
  if (!known) return error(404, "no such endpoint");
  if (req.method != "POST") return error(405, "POST only");
  if (!authorized(req)) return error(401, "bad or missing token");
  if (p == "/api/power") return power(req, now);
  if (p == "/api/reset") return reset(req, now);
  if (p == "/api/serial") return serial(req);
  if (p == "/api/config") return config(req);
  return wifi(req);
}

Response Api::power(const Request& req, uint32_t now) {
  const std::string* state = arg(req, "state");
  if (!state) return error(400, "state=on|off|toggle|cycle required");
  if (*state == "on") power_.set(now, true);
  else if (*state == "off") power_.set(now, false);
  else if (*state == "toggle") power_.toggle(now);
  else if (*state == "cycle") {
    uint32_t ms = 2000;
    if (const std::string* m = arg(req, "ms"))
      if (!parseU32(*m, ms)) return error(400, "ms must be a number");
    if (!power_.cycle(now, ms)) return error(400, "ms out of range (100-30000)");
  } else {
    return error(400, "state=on|off|toggle|cycle required");
  }
  return json(200, status());
}

Response Api::reset(const Request& req, uint32_t now) {
  uint32_t ms = 250;
  if (const std::string* m = arg(req, "ms"))
    if (!parseU32(*m, ms)) return error(400, "ms must be a number");
  if (!reset_.pulse(now, ms)) return error(400, "ms out of range (10-5000)");
  return json(200, status());
}

Response Api::serial(const Request& req) {
  Config next = cfg_;
  if (const std::string* b = arg(req, "baud")) {
    if (!parseU32(*b, next.baud) || !validBaud(next.baud)) return error(400, "baud out of range (300-2000000)");
  }
  if (const std::string* e = arg(req, "enabled")) {
    if (*e == "1" || *e == "true") next.bridge = true;
    else if (*e == "0" || *e == "false") next.bridge = false;
    else return error(400, "enabled must be 0 or 1");
  }
  bool changed = next.baud != cfg_.baud || next.bridge != cfg_.bridge;
  cfg_ = next;
  if (changed) {
    hooks_.applySerial();
    hooks_.saveConfig();
  }
  return json(200, status());
}

Response Api::config(const Request& req) {
  Config next = cfg_;
  if (const std::string* b = arg(req, "boot"))
    if (!parseBootPolicy(b->c_str(), next.boot)) return error(400, "boot must be off, last or button");
  bool reboot = false;
  if (const std::string* h = arg(req, "host")) {
    if (!validHost(h->c_str()) || !setField(next.host, sizeof(next.host), h->c_str()))
      return error(400, "host must be 1-32 of a-z 0-9 -");
    reboot = strcmp(next.host, cfg_.host) != 0;
  }
  if (const std::string* t = arg(req, "newtoken")) {
    if (!setField(next.token, sizeof(next.token), t->c_str())) return error(400, "token longer than 40");
  }
  if (next.boot == BootPolicy::Last && cfg_.boot != BootPolicy::Last) next.lastOn = power_.on();
  cfg_ = next;
  hooks_.saveConfig();
  if (reboot) hooks_.scheduleReboot();
  return json(200, status());
}

Response Api::wifi(const Request& req) {
  const std::string* ssid = arg(req, "ssid");
  if (!ssid || ssid->empty()) return error(400, "ssid required");
  const std::string* pass = arg(req, "pass");
  Config next = cfg_;
  if (!setField(next.ssid, sizeof(next.ssid), ssid->c_str())) return error(400, "ssid longer than 32");
  if (!setField(next.pass, sizeof(next.pass), pass ? pass->c_str() : ""))
    return error(400, "pass longer than 64");
  if (next.pass[0] && strlen(next.pass) < 8) return error(400, "pass shorter than 8");
  cfg_ = next;
  hooks_.saveConfig();
  hooks_.scheduleReboot();
  return json(200, "{\"rebooting\":true}");
}

const char kIndexHtml[] PSXPSU_PROGMEM = R"HTML(<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>PSXPSU2</title>
<style>body{font-family:monospace;max-width:40em;margin:1em auto}button{margin:.2em}
input{width:14em}pre{background:#eee;padding:.5em}</style></head><body>
<h3>PSXPSU2</h3>
<pre id="s">...</pre>
<p>Token (if set): <input id="t" type="password"></p>
<p><button onclick="p('/api/power','state=on')">power on</button>
<button onclick="p('/api/power','state=off')">power off</button>
<button onclick="p('/api/power','state=cycle')">cycle</button>
<button onclick="p('/api/reset','ms=250')">reset</button></p>
<h4>WiFi</h4>
<p>SSID <input id="ss"> password <input id="pw" type="password">
<button onclick="p('/api/wifi','ssid='+e('ss')+'&pass='+e('pw'))">save + reboot</button></p>
<script>
function e(i){return encodeURIComponent(document.getElementById(i).value)}
function show(r){r.text().then(x=>document.getElementById('s').textContent=x)}
function p(u,b){var t=document.getElementById('t').value;if(t)b+='&token='+encodeURIComponent(t);
fetch(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b}).then(show)}
function g(){fetch('/api/status').then(show)}
g();setInterval(g,2000);
</script></body></html>
)HTML";

}  // namespace psxpsu
