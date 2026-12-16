#pragma once

#include <cmath>

#include "esphome/components/spi/spi.h"
#include "esphome/components/stepper/stepper.h"
#include "esphome/core/component.h"

namespace esphome::tmc5160 {

/// Stepper driver for the TMC5160 in SPI mode, using the chip's internal
/// ramp generator (RAMPMODE/XTARGET) instead of an external STEP/DIR clock.
/// Positions and speeds are in full steps; the driver converts to the chip's
/// native 1/256 microstep units (MRES=0, always).
class TMC5160 : public Component,
                public stepper::Stepper,
                public spi::SPIDevice<spi::BIT_ORDER_MSB_FIRST, spi::CLOCK_POLARITY_HIGH, spi::CLOCK_PHASE_TRAILING,
                                      spi::DATA_RATE_1MHZ> {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  /// Ramp to a stop from the current position, ignoring the old target.
  void stop_motion();
  /// false coasts the coils; true re-engages and resynchronizes position.
  void set_motor_enabled(bool enabled);

  void set_rsense(float rsense) { this->rsense_ = rsense; }
  void set_initial_run_current(float current) { this->run_current_ = current; }
  void set_initial_hold_current(float current) { this->hold_current_ = current; }
  void set_iholddelay(uint8_t iholddelay) { this->iholddelay_ = iholddelay; }
  void set_tpowerdown(uint8_t tpowerdown) { this->tpowerdown_ = tpowerdown; }
  void set_tpwm_threshold(float threshold) { this->tpwm_threshold_ = threshold; }

  void on_update_speed() override { this->apply_motion_config_(); }

 protected:
  enum Register : uint8_t {
    REGISTER_GCONF = 0x00,
    REGISTER_GSTAT = 0x01,
    REGISTER_GLOBALSCALER = 0x0B,
    REGISTER_IHOLD_IRUN = 0x10,
    REGISTER_TPOWERDOWN = 0x11,
    REGISTER_TPWMTHRS = 0x13,
    REGISTER_RAMPMODE = 0x20,
    REGISTER_XACTUAL = 0x21,
    REGISTER_VSTART = 0x23,
    REGISTER_A1 = 0x24,
    REGISTER_V1 = 0x25,
    REGISTER_AMAX = 0x26,
    REGISTER_VMAX = 0x27,
    REGISTER_DMAX = 0x28,
    REGISTER_D1 = 0x2A,
    REGISTER_VSTOP = 0x2B,
    REGISTER_XTARGET = 0x2D,
    REGISTER_CHOPCONF = 0x6C,
    REGISTER_DRV_STATUS = 0x6F,
  };

  /// 5-bit CS field (IRUN/IHOLD) that yields `rms` amps at full GLOBALSCALER.
  uint32_t current_scale_(float rms) const;

  void write_reg_(uint8_t address, uint32_t value);
  uint32_t read_reg_(uint8_t address);
  void apply_motion_config_();

  float rsense_{0.075f};
  float run_current_{0.0f};
  float hold_current_{NAN};
  uint8_t iholddelay_{6};
  uint8_t tpowerdown_{10};
  float tpwm_threshold_{1.4f};

  /// Last target written to XTARGET, used to detect config changes in loop().
  int32_t written_target_{0};
  uint32_t configured_vmax_{0};
  bool motor_enabled_{true};
};

}  // namespace esphome::tmc5160
