#include "tmc5160.h"

#include <algorithm>
#include <array>
#include <cinttypes>

#include "esphome/core/log.h"

namespace esphome::tmc5160 {

ESPHOME_LOG_TAG(TAG, "tmc5160");

// The TMC5160 ramps in units of 1/256 microsteps and internal clock ticks.
// Register value = full steps (or full steps/s, steps/s^2) times these factors,
// with the chip's native 1/256 microstep units and an internal clock of 12 MHz:
//   velocity: 2^24 * 256 / 12e6, acceleration: 2^41 * 256 / 12e6^2
static constexpr double VELOCITY_REG_PER_STEP_PER_S = 357.91394;
static constexpr double ACCEL_REG_PER_STEP_PER_S2 = 3.90937;

// Largest value the chip accepts for the 23-bit VMAX, and the 16-bit A1/AMAX/DMAX fields.
static constexpr uint32_t MAX_VELOCITY = (1U << 23) - 1U;
static constexpr uint32_t MAX_ACCEL = (1U << 16) - 1U;

// Smallest threshold velocity for the final ramp phase (native units).
static constexpr uint32_t VSTOP_NATIVE = 10;

// Position mode, full run current, no standstill reduction.
static constexpr uint32_t RAMPMODE_POSITION = 0x00;

// Sense input peak threshold (V_FS) at full GLOBALSCALER, per the datasheet
// electrical characteristics; I_rms = V_FS / sqrt(2) / R_sense * (CS + 1) / 32.
static constexpr float SENSE_THRESHOLD_V = 0.325f;

// en_pwm_mode: StealthChop below TPWMTHRS, spreadCycle above it.
static constexpr uint32_t GCONF_PWM_MODE = 0x00000004;

// TOFF=3, HSTRT=3, HEND=1, TBL=2, MRES=0 (256 microsteps). Clearing TOFF
// (bits 3:0) in the derived value below switches the outputs off.
static constexpr uint32_t CHOPCONF_DEFAULT = 0x000100C3;
static constexpr uint32_t CHOPCONF_OUTPUTS_OFF = CHOPCONF_DEFAULT & ~0xFU;

uint32_t TMC5160::current_scale_(float rms) const {
  const long cs = std::lround(rms * M_SQRT2 * this->rsense_ * 32.0f / SENSE_THRESHOLD_V) - 1;
  return static_cast<uint32_t>(std::clamp<long>(cs, 0, 31));
}

void TMC5160::write_reg_(uint8_t address, uint32_t value) {
  std::array<uint8_t, 5> data{
      static_cast<uint8_t>(address | 0x80), static_cast<uint8_t>(value >> 24), static_cast<uint8_t>(value >> 16),
      static_cast<uint8_t>(value >> 8),     static_cast<uint8_t>(value),
  };

  ESP_LOGV(TAG, "WRITE reg 0x%02X: %02X %02X %02X %02X %02X", address, data[0], data[1], data[2], data[3], data[4]);

  this->enable();
  this->transfer_array(data.data(), data.size());
  this->disable();
}

uint32_t TMC5160::read_reg_(uint8_t address) {
  std::array<uint8_t, 5> request{static_cast<uint8_t>(address & 0x7F), 0, 0, 0, 0};
  std::array<uint8_t, 5> response{};

  this->enable();
  this->transfer_array(request.data(), request.size());
  this->disable();

  this->enable();
  this->transfer_array(response.data(), response.size());
  this->disable();

  return (uint32_t(response[1]) << 24) | (uint32_t(response[2]) << 16) | (uint32_t(response[3]) << 8) |
         uint32_t(response[4]);
}

void TMC5160::apply_motion_config_() {
  this->configured_vmax_ =
      static_cast<uint32_t>(std::min<float>(this->max_speed_ * VELOCITY_REG_PER_STEP_PER_S, MAX_VELOCITY));
  const uint32_t amax =
      static_cast<uint32_t>(std::min<float>(this->acceleration_ * ACCEL_REG_PER_STEP_PER_S2, MAX_ACCEL));
  const uint32_t dmax =
      static_cast<uint32_t>(std::min<float>(this->deceleration_ * ACCEL_REG_PER_STEP_PER_S2, MAX_ACCEL));
  this->write_reg_(REGISTER_VSTART, 0);
  this->write_reg_(REGISTER_V1, 0);
  this->write_reg_(REGISTER_A1, amax);
  this->write_reg_(REGISTER_AMAX, amax);
  this->write_reg_(REGISTER_VMAX, this->configured_vmax_);
  this->write_reg_(REGISTER_DMAX, dmax);
  this->write_reg_(REGISTER_D1, dmax);
  this->write_reg_(REGISTER_VSTOP, VSTOP_NATIVE);
}

void TMC5160::setup() {
  this->spi_setup();

  // Clear latched status flags and run the digital current scale at full
  // scale (GLOBALSCALER=0 means 256/256); IRUN/IHOLD come from the config.
  this->write_reg_(REGISTER_GSTAT, 0x00000007);
  this->write_reg_(REGISTER_GLOBALSCALER, 0);
  this->write_reg_(REGISTER_CHOPCONF, CHOPCONF_DEFAULT);

  const float hold = std::isnan(this->hold_current_) ? this->run_current_ : this->hold_current_;
  this->write_reg_(REGISTER_IHOLD_IRUN, (uint32_t(this->iholddelay_) << 16) |
                                            (this->current_scale_(this->run_current_) << 8) |
                                            this->current_scale_(hold));
  this->write_reg_(REGISTER_TPOWERDOWN, this->tpowerdown_);

  this->write_reg_(REGISTER_TPWMTHRS,
                   static_cast<uint32_t>(std::lround(this->tpwm_threshold_ * VELOCITY_REG_PER_STEP_PER_S)));
  this->write_reg_(REGISTER_GCONF, GCONF_PWM_MODE);

  this->apply_motion_config_();
  this->write_reg_(REGISTER_RAMPMODE, RAMPMODE_POSITION);

  // Start from where the carriage actually is, not from 0.
  const uint32_t actual = this->read_reg_(REGISTER_XACTUAL);
  this->current_position = static_cast<int32_t>(actual) >> 8;
  this->written_target_ = this->current_position;
  this->write_reg_(REGISTER_XTARGET, actual);
}

void TMC5160::loop() {
  if (this->target_position != this->written_target_) {
    this->written_target_ = this->target_position;

    // Restore the configured speed if stop_motion() had overridden it.
    this->write_reg_(REGISTER_VSTART, 0);
    this->write_reg_(REGISTER_VMAX, this->configured_vmax_);

    ESP_LOGD(TAG, "Target changed to %" PRId32 ", writing XTARGET", this->written_target_);

    this->write_reg_(REGISTER_XTARGET, static_cast<uint32_t>(this->written_target_) * 256U);
  }

  const int32_t actual = static_cast<int32_t>(this->read_reg_(REGISTER_XACTUAL)) >> 8;

  if (actual != this->current_position) {
    this->current_position = actual;
  }
}

void TMC5160::stop_motion() {
  // Snapshot the current hardware position for ESPHome bookkeeping.
  const int32_t actual_steps = static_cast<int32_t>(this->read_reg_(REGISTER_XACTUAL)) >> 8;

  // Prevent loop() from rewriting the old target.
  this->current_position = actual_steps;
  this->target_position = actual_steps;
  this->written_target_ = actual_steps;

  // Early ramp termination in positioning mode: stop with AMAX/DMAX by
  // dropping the cruise velocity instead of chasing the old target.
  this->write_reg_(REGISTER_VSTART, 0);
  this->write_reg_(REGISTER_VMAX, 0);

  ESP_LOGI(TAG, "Controlled stop requested at position %" PRId32, actual_steps);
}

void TMC5160::set_motor_enabled(bool enabled) {
  if (enabled == this->motor_enabled_)
    return;

  if (!enabled) {
    // Hold ramp generation and disable the chopper output stage.
    this->write_reg_(REGISTER_RAMPMODE, 3);
    this->write_reg_(REGISTER_CHOPCONF, CHOPCONF_OUTPUTS_OFF);
    this->motor_enabled_ = false;
    ESP_LOGI(TAG, "Motor unlocked; driver outputs disabled");
    return;
  }

  // Restore the chopper output stage.
  this->write_reg_(REGISTER_CHOPCONF, CHOPCONF_DEFAULT);

  // Resynchronize hardware coordinates so it won't chase an old target.
  const int32_t pos = this->current_position;
  const uint32_t raw_pos = static_cast<uint32_t>(pos) * 256U;
  this->write_reg_(REGISTER_XACTUAL, raw_pos);
  this->write_reg_(REGISTER_XTARGET, raw_pos);
  this->written_target_ = pos;
  this->target_position = pos;

  // Return to position mode.
  this->write_reg_(REGISTER_RAMPMODE, RAMPMODE_POSITION);
  this->motor_enabled_ = true;
  ESP_LOGI(TAG, "Motor locked; driver outputs enabled");
}

void TMC5160::dump_config() {
  ESP_LOGCONFIG(TAG, "TMC5160:");
  LOG_STEPPER(this);
  ESP_LOGCONFIG(TAG, "  Run current: %.2f A RMS, Hold current: %.2f A RMS", this->run_current_,
                std::isnan(this->hold_current_) ? this->run_current_ : this->hold_current_);
  ESP_LOGCONFIG(TAG, "  Sense resistor: %.4f ohms", this->rsense_);
}

}  // namespace esphome::tmc5160
