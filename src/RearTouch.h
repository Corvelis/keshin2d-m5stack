#pragma once

#include <cstdint>

namespace keshin2d {

class RearTouchPress {
 public:
  void reset(uint32_t now) {
    *this = {};
    changedAt_ = now;
  }

  bool update(uint32_t now, bool down) {
    if (down != down_) {
      down_ = down;
      changedAt_ = now;
    }
    const uint32_t elapsed = now - changedAt_;
    if (!down_) {
      if (elapsed >= (calibrated_ ? 180u : 800u)) calibrated_ = armed_ = true;
      return false;
    }
    if (!armed_ || elapsed < 85) return false;
    armed_ = false;
    return true;
  }

 private:
  uint32_t changedAt_ = 0;
  bool down_ = false, calibrated_ = false, armed_ = false;
};

}  // namespace keshin2d

#if defined(ARDUINO) && !STACKCHAN_DEVICE_STOPWATCH
#include <M5Unified.h>

namespace keshin2d {

// SI12T configuration adapted from StackChan-BSP's Si12T driver.
// Copyright (c) 2026 M5Stack Technology CO LTD. See LICENSES/StackChan-BSP.txt.
class RearTouchSensor : private m5::I2C_Device {
 public:
  RearTouchSensor() : m5::I2C_Device(0x68, 100000) {}

  bool begin() const {
    if (M5.getBoard() != m5::board_t::board_M5StackChan ||
        !m5::In_I2C.scanID(getAddress())) return false;
    // Enable channel references and release the calibration holds.
    for (uint8_t reg = 0x0a; reg <= 0x0f; ++reg) {
      if (!writeRegister8(reg, 0)) return false;
    }
    if (!writeRegister8(0x09, 0x0f) || !writeRegister8(0x09, 0x07) ||
        !writeRegister8(0x08, 0x22)) return false;
    // Same sensitivity as the StackChan-BSP touch class (high, level 4).
    for (uint8_t reg = 0x02; reg <= 0x06; ++reg) {
      if (!writeRegister8(reg, 0xcc)) return false;
    }
    return true;
  }

  bool read(bool& touching) const {
    uint8_t status = 0;
    if (!readRegister(0x10, &status, 1)) return false;
    touching = (status & 0x3f) != 0;
    return true;
  }
};

}  // namespace keshin2d
#endif
