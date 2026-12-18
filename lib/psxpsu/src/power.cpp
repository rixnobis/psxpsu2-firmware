#include "power.h"

#include <string.h>

namespace psxpsu {

const char* toString(BootPolicy p) {
  switch (p) {
    case BootPolicy::Off: return "off";
    case BootPolicy::Last: return "last";
    case BootPolicy::Button: return "button";
  }
  return "off";
}

const char* toString(Cause c) {
  switch (c) {
    case Cause::Boot: return "boot";
    case Cause::Restored: return "restored";
    case Cause::Button: return "button";
    case Cause::Remote: return "remote";
    case Cause::Cycle: return "cycle";
  }
  return "boot";
}

bool parseBootPolicy(const char* s, BootPolicy& out) {
  if (!strcmp(s, "off")) out = BootPolicy::Off;
  else if (!strcmp(s, "last")) out = BootPolicy::Last;
  else if (!strcmp(s, "button")) out = BootPolicy::Button;
  else return false;
  return true;
}

void Power::begin(uint32_t now, bool coldBoot, bool buttonRaw, BootPolicy policy,
                  bool lastOn, bool rtcValid, bool rtcOn) {
  button_ = rawLast_ = buttonRaw;
  rawSince_ = now;
  cycling_ = false;
  if (!coldBoot && rtcValid) {
    on_ = rtcOn;
    cause_ = Cause::Restored;
  } else {
    switch (policy) {
      case BootPolicy::Off: on_ = false; break;
      case BootPolicy::Last: on_ = lastOn; break;
      case BootPolicy::Button: on_ = buttonRaw; break;
    }
    cause_ = Cause::Boot;
  }
  changed_ = true;
}

void Power::apply(bool on, Cause cause) {
  if (on != on_) changed_ = true;
  on_ = on;
  cause_ = cause;
}

void Power::tick(uint32_t now, bool buttonRaw) {
  if (buttonRaw != rawLast_) {
    rawLast_ = buttonRaw;
    rawSince_ = now;
  } else if (buttonRaw != button_ && now - rawSince_ >= kDebounceMs) {
    button_ = buttonRaw;
    cycling_ = false;
    apply(button_, Cause::Button);
  }
  if (cycling_ && reached(now, cycleUntil_)) {
    cycling_ = false;
    apply(true, Cause::Cycle);
  }
}

void Power::set(uint32_t, bool on) {
  cycling_ = false;
  apply(on, Cause::Remote);
}

bool Power::cycle(uint32_t now, uint32_t offMs) {
  if (offMs < kMinCycleMs || offMs > kMaxCycleMs) return false;
  apply(false, Cause::Cycle);
  cycling_ = true;
  cycleUntil_ = now + offMs;
  return true;
}

void Reset::tick(uint32_t now, bool buttonPressed) {
  button_ = buttonPressed;
  if (pulsing_ && reached(now, pulseUntil_)) pulsing_ = false;
}

bool Reset::pulse(uint32_t now, uint32_t ms) {
  if (ms < kMinPulseMs || ms > kMaxPulseMs) return false;
  pulsing_ = true;
  pulseUntil_ = now + ms;
  return true;
}

}  // namespace psxpsu
