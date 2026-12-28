# psxpsu2-firmware

Firmware for the ESP-WROOM-02 on the PSXPSU2 rev B, an in-shell 12 V power supply for the
original PlayStation. It bridges the console's serial port to WiFi and gives remote power and
reset.

- Serial bridge: raw TCP on port 23, one client at a time, the newest one wins. UART0 runs on its
  alternate pins (IO13 RX, IO15 TX through the board's inverting buffer), so the ROM boot banner
  stays on the J7 SERIAL header and never reaches the console.
- Power: IO5 drives the console rail. The shell power switch (IO14, latching) and remote commands
  share it: whichever moved last sets it. A warm ESP reset restores the rail from RTC memory; a cold
  boot follows the `boot` policy (`button`, the default, `off` or `last`).
- Reset: IO4 pulls the console's !RESET low and never drives it high. The shell reset button
  (IO12) and remote pulses both assert it.

HTTP API on port 80 (form or query arguments; POSTs need `token=` or `Authorization: Bearer`
once a token is set):

    GET  /api/status
    POST /api/power   state=on|off|toggle|cycle [ms=2000]
    POST /api/reset   [ms=250]
    POST /api/serial  [baud=115200] [enabled=0|1]
    POST /api/config  [boot=button|off|last] [host=name] [newtoken=...]
    POST /api/wifi    ssid=... pass=...

With no WiFi configured, or after 60 s without a connection, the board opens an access point
named after its hostname (`psxpsu-<chip id>` by default); the page at http://192.168.4.1/ sets
the network. The ESP8266 radio is 2.4 GHz only. Later updates go over WiFi
(`pio run -t upload --upload-port <host>`).

An ESP reset always drops the console rail briefly: IO5 floats during reset and the board pulls
ENABLE low.

## Building

    pio run                 # .pio/build/psxpsu2/firmware.bin
    make -C test/host       # host tests of the power, reset, config, API and bridge logic

For clangd, run `pio run -t compiledb`, which writes `compile_commands.json`, and start it with
`--query-driver=**/xtensa-*-g*`, as `.vscode/` does. The host tests need neither.

First flash over J7 with J6 FLASH bridged at power-up:
`esptool.py --port <port> write_flash 0x0 .pio/build/psxpsu2/firmware.bin`.

This firmware has not run on a board yet. On the one rev B board tried so far, the boot log shows
download mode with J6 bridged, but the ROM loader did not answer esptool at any of ten baud rates
from 2400 to 921600.
