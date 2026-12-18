#pragma once

#include <stdint.h>

namespace psxpsu {

// What the console rail does after a cold boot of the ESP (12 V applied, or a
// pulse on the module's RST pin). A warm reset (watchdog, exception, software
// restart) always restores the state held in RTC memory instead.
enum class BootPolicy : uint8_t { Off = 0, Last = 1, Button = 2 };

// Why the rail is in its current state.
enum class Cause : uint8_t { Boot = 0, Restored = 1, Button = 2, Remote = 3, Cycle = 4 };

const char* toString(BootPolicy p);
const char* toString(Cause c);
bool parseBootPolicy(const char* s, BootPolicy& out);

// The console rail. The shell power button is a latching switch read on IO14;
// the rail is driven on IO5 (ENABLE). The last event wins: a button that changes
// position sets the rail to the new position, a remote command after that
// overrides it until the button moves again.
class Power {
 public:
  static constexpr uint32_t kDebounceMs = 30;
  static constexpr uint32_t kMinCycleMs = 100;
  static constexpr uint32_t kMaxCycleMs = 30000;

  // rtcValid/rtcOn: what RTC memory held at boot. lastOn: the flash copy.
  void begin(uint32_t now, bool coldBoot, bool buttonRaw, BootPolicy policy,
             bool lastOn, bool rtcValid, bool rtcOn);
  void tick(uint32_t now, bool buttonRaw);

  void set(uint32_t now, bool on);
  void toggle(uint32_t now) { set(now, !on_); }
  // Off now, back on after offMs. Refused (false) out of range.
  bool cycle(uint32_t now, uint32_t offMs);

  bool on() const { return on_; }
  bool cycling() const { return cycling_; }
  bool button() const { return button_; }
  Cause cause() const { return cause_; }

  // True once after every change of on(), so the caller can persist it.
  bool takeChanged() {
    bool c = changed_;
    changed_ = false;
    return c;
  }

 private:
  void apply(bool on, Cause cause);

  bool on_ = false;
  Cause cause_ = Cause::Boot;
  bool changed_ = false;

  bool button_ = false;       // debounced level
  bool rawLast_ = false;      // last raw sample
  uint32_t rawSince_ = 0;     // when rawLast_ was first seen

  bool cycling_ = false;
  uint32_t cycleUntil_ = 0;
};

// The console !RESET line, driven open-drain on IO4. Asserted while the shell
// reset button (IO12, active low) is held, or during a remote pulse.
class Reset {
 public:
  static constexpr uint32_t kMinPulseMs = 10;
  static constexpr uint32_t kMaxPulseMs = 5000;

  void tick(uint32_t now, bool buttonPressed);
  bool pulse(uint32_t now, uint32_t ms);
  bool asserted() const { return button_ || pulsing_; }
  bool button() const { return button_; }

 private:
  bool button_ = false;
  bool pulsing_ = false;
  uint32_t pulseUntil_ = 0;
};

// Wrap-safe "now has reached t".
inline bool reached(uint32_t now, uint32_t t) { return static_cast<int32_t>(now - t) >= 0; }

}  // namespace psxpsu
