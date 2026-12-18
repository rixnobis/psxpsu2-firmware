#include "bridge.h"

namespace psxpsu {

void Bridge::pump(Port& uart, Port* client) {
  stats_.client = client != nullptr;
  uint8_t buf[256];
  while (size_t n = uart.readable()) {
    if (n > sizeof(buf)) n = sizeof(buf);
    n = uart.read(buf, n);
    if (!n) break;
    stats_.fromConsole += n;
    if (client) fromConsole_.push(buf, n);
  }
  stats_.dropped = fromConsole_.dropped();
  if (!client) {
    fromConsole_.clear();
    return;
  }
  const uint8_t* p;
  while (size_t n = fromConsole_.peek(&p)) {
    size_t room = client->writable();
    if (!room) break;
    size_t w = client->write(p, n < room ? n : room);
    if (!w) break;
    fromConsole_.consume(w);
  }
  while (client->readable()) {
    size_t room = uart.writable();
    if (!room) break;
    size_t n = client->read(buf, room < sizeof(buf) ? room : sizeof(buf));
    if (!n) break;
    stats_.toConsole += uart.write(buf, n);
  }
}

}  // namespace psxpsu
