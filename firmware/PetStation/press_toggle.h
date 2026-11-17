#pragma once
#include <stdint.h>
// A second distinct debounced press stops recording; release alone never does.
struct PressToggle {
  bool initial_released = false;
  bool tracking = false;
  uint32_t changed_at = 0;
  bool update(bool pressed, uint32_t now) {
    bool wanted = initial_released ? pressed : !pressed;
    if (!wanted) { tracking = false; return false; }
    if (!tracking) { tracking = true; changed_at = now; return false; }
    if ((uint32_t)(now - changed_at) < 45) return false;
    tracking = false;
    if (!initial_released) { initial_released = true; return false; }
    return true;
  }
};
