#pragma once

#include <stdint.h>

#include <map>
#include <string>

#include "config.h"
#include "power.h"

namespace psxpsu {

struct Request {
  std::string method;  // "GET", "POST"
  std::string path;
  std::map<std::string, std::string> args;  // query and form, decoded
  std::string authorization;                // the header, verbatim
};

struct Response {
  int status = 200;
  std::string type = "application/json";
  std::string body;
};

struct BridgeStats {
  bool client = false;
  uint32_t toConsole = 0;
  uint32_t fromConsole = 0;
  uint32_t dropped = 0;
};

// What the API cannot do on its own.
class Hooks {
 public:
  virtual ~Hooks() = default;
  virtual void applySerial() = 0;  // re-apply cfg.baud / cfg.bridge to the UART
  virtual void saveConfig() = 0;
  virtual void scheduleReboot() = 0;
  // Extra status members, a JSON fragment such as "\"rssi\":-60,\"ip\":\"...\"".
  virtual std::string statusExtra() = 0;
};

class Api {
 public:
  Api(Config& cfg, Power& power, Reset& reset, BridgeStats& bridge, Hooks& hooks)
      : cfg_(cfg), power_(power), reset_(reset), bridge_(bridge), hooks_(hooks) {}

  Response handle(const Request& req, uint32_t now);
  std::string status() const;

 private:
  bool authorized(const Request& req) const;
  Response power(const Request& req, uint32_t now);
  Response reset(const Request& req, uint32_t now);
  Response serial(const Request& req);
  Response config(const Request& req);
  Response wifi(const Request& req);

  Config& cfg_;
  Power& power_;
  Reset& reset_;
  BridgeStats& bridge_;
  Hooks& hooks_;
};

std::string jsonEscape(const std::string& s);
// Whole-string unsigned decimal; false on anything else, including overflow.
bool parseU32(const std::string& s, uint32_t& out);

extern const char kIndexHtml[];

}  // namespace psxpsu
