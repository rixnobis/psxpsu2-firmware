#pragma once

#include <stddef.h>
#include <stdint.h>

#include "api.h"
#include "ring.h"

namespace psxpsu {

// One end of the bridge. The UART and the TCP client both look like this.
class Port {
 public:
  virtual ~Port() = default;
  virtual size_t readable() = 0;
  virtual size_t read(uint8_t* p, size_t n) = 0;
  virtual size_t writable() = 0;
  virtual size_t write(const uint8_t* p, size_t n) = 0;
};

// Moves bytes between the console UART and at most one network client.
// Console bytes are buffered while the client is slow and dropped (and
// counted) when the buffer is full; with no client they are discarded, so a
// new client never receives stale output. Client bytes go to the UART only
// as fast as its TX FIFO takes them; the rest stays in the socket.
class Bridge {
 public:
  explicit Bridge(BridgeStats& stats) : stats_(stats) {}

  // A new client replaces the old one; the caller closes the old socket.
  void attach() { fromConsole_.clear(); }
  void pump(Port& uart, Port* client);
  void reset() { fromConsole_.clear(); }

 private:
  BridgeStats& stats_;
  Ring<2048> fromConsole_;
};

}  // namespace psxpsu
