#pragma once

// M5StickC Plus stillness detection and wake setup, adapted from BLE Button
// Bridge's m5_motion.h. See NOTICE.md. No samples are recorded or transmitted.
#include <cstdint>

namespace esphome::commander_link {

class StickMotion {
 public:
  // Read any latched wake evidence before calling this on boot.
  template<class Bus> bool configure(Bus *bus) {
    this->phase_ = Phase::SAMPLING;
    this->valid_ = false;
    uint8_t who = 0;
    // MPU6886, +/-2 g, gyro off. Share GPIO35 with the AXP192 using a
    // latched, active-low, open-drain interrupt.
    this->configured_ = read(bus, IMU, 0x75, &who) && who == 0x19 &&
                        put(bus, IMU, 0x38, 0) && put(bus, IMU, 0x37, 0xE0) &&
                        put(bus, IMU, 0x69, 0) && put(bus, IMU, 0x6B, 0x01) &&
                        put(bus, IMU, 0x6C, 0x07) && put(bus, IMU, 0x1C, 0) &&
                        put(bus, IMU, 0x1D, 0x04) && put(bus, IMU, 0x19, 9);
    return this->configured_;
  }

  void reset_timer(uint32_t now) {
    this->last_motion_ = now;
    if (this->phase_ != Phase::SAMPLING)
      this->valid_ = false;  // User input while arming cancels the transition.
  }

  int remaining(uint32_t now) const {
    if (!this->valid_ || now - this->last_tick_ > MAX_GAP_MS)
      return -1;
    const uint32_t elapsed = now - this->last_motion_;
    return elapsed >= this->duration_ ? 0 : (this->duration_ - elapsed + 999) / 1000;
  }

  // Call at 10 Hz. A busy link defers sleep without losing time already
  // spent stationary. A delay of zero disables the timer entirely.
  // On true, enter deep sleep immediately. If entry fails, call configure().
  template<class Bus> bool tick(Bus *bus, uint32_t now, unsigned delay_minutes, unsigned wake_threshold,
                                bool may_sleep, bool usb_present) {
    const uint32_t duration = delay_minutes <= 120 ? delay_minutes * 60000U : 0;
    const bool enabled = duration != 0 && wake_threshold >= 1 && wake_threshold <= 64;
    if (!enabled || duration != this->duration_ || now - this->last_tick_ > MAX_GAP_MS)
      this->valid_ = false;
    this->duration_ = duration;
    this->last_tick_ = now;

    if (this->phase_ != Phase::SAMPLING) {
      if (!this->valid_ || !may_sleep || usb_present != this->usb_at_arm_ ||
          wake_threshold != this->threshold_at_arm_ || !power_matches(bus, usb_present))
        return this->cancel_(bus);

      // Allow the new filter to settle, discard the transition interrupt,
      // then check for fresh motion. Do not mix samples from different filters.
      uint8_t irq = 0;
      if (this->phase_ == Phase::SETTLING) {
        if (now - this->changed_at_ >= 250) {
          if (!read(bus, IMU, 0x3A, &irq))
            return this->cancel_(bus);
          this->phase_ = Phase::VERIFYING;
          this->changed_at_ = now;
        }
        return false;
      }
      if (now - this->changed_at_ < 120)
        return false;
      if (!read(bus, IMU, 0x3A, &irq) || (irq & 0xE0))
        return this->cancel_(bus);
      return true;
    }

    if (!enabled)
      return false;
    if (!this->configured_) {
      if (now - this->last_probe_ >= 5000) {
        this->last_probe_ = now;
        this->configure(bus);
      }
      return false;
    }

    uint8_t raw[6];
    if (!read(bus, IMU, 0x3B, raw, sizeof(raw))) {
      this->valid_ = false;
      return false;
    }
    this->sample_(now, raw);
    if (!may_sleep || this->remaining(now) != 0)
      return false;
    if (!arm(bus, wake_threshold) || !power_matches(bus, usb_present))
      return this->cancel_(bus);
    this->usb_at_arm_ = usb_present;
    this->threshold_at_arm_ = wake_threshold;
    this->changed_at_ = now;
    this->phase_ = Phase::SETTLING;
    return false;
  }

 private:
  static constexpr uint8_t IMU = 0x68;
  static constexpr uint8_t AXP = 0x34;
  static constexpr uint8_t POWER_EVENTS = 0x6C;  // ACIN and VBUS insertion and removal
  static constexpr uint32_t MAX_GAP_MS = 1000;
  enum class Phase : uint8_t { SAMPLING, SETTLING, VERIFYING };

  void sample_(uint32_t now, const uint8_t *raw) {
    // Compare to a slow reference, independent of mounting orientation.
    float delta2 = 0, magnitude2 = 0;
    for (int i = 0; i < 3; ++i) {
      const float g = int16_t((uint16_t(raw[2 * i]) << 8) | raw[2 * i + 1]) / 16384.0f;
      magnitude2 += g * g;
      if (!this->valid_)
        this->baseline_[i] = g;
      const float d = g - this->baseline_[i];
      delta2 += d * d;
      this->baseline_[i] += 0.05f * d;
    }
    if (!this->valid_ || delta2 >= 0.018f * 0.018f)
      this->last_motion_ = now;
    // Zero readings, free fall and shocks cannot count as stillness.
    this->valid_ = magnitude2 > 0.25f && magnitude2 < 2.25f;
  }

  template<class Bus> bool cancel_(Bus *bus) {
    this->configure(bus);
    return false;
  }

  template<class Bus> static bool power_matches(Bus *bus, bool usb) {
    uint8_t power = 0, events = 0;
    return read(bus, AXP, 0x00, &power) && bool(power & 0xA0) == usb &&
           read(bus, AXP, 0x44, &events) && !(events & POWER_EVENTS);
  }

  template<class Bus> static bool arm(Bus *bus, uint8_t threshold) {
    // Only cable edges should wake us through the PMIC. Clear historical
    // flags before enabling and leave all subsequent events latched for boot.
    if (!put(bus, AXP, 0x40, 0) || !put(bus, AXP, 0x41, 0) || !put(bus, AXP, 0x42, 0) ||
        !put(bus, AXP, 0x43, 0) || !put(bus, AXP, 0x4A, 0) || !put(bus, AXP, 0x44, 0xFF) ||
        !checked_put(bus, AXP, 0x40, POWER_EVENTS) || !put(bus, IMU, 0x1D, 1))
      return false;
    // DS-000193 rev 1.1 sections 8.20-8.22 specify 0x20-0x22, despite
    // section 5.1 listing 0x1F. Verify all axes before arming.
    for (uint8_t reg = 0x20; reg <= 0x22; ++reg) {
      if (!checked_put(bus, IMU, reg, threshold))
        return false;
    }
    // Wake on motion, 25 Hz, all axes, low-power cycle mode.
    return put(bus, IMU, 0x69, 0xC0) && put(bus, IMU, 0x19, 39) &&
           checked_put(bus, IMU, 0x38, 0xE0) && put(bus, IMU, 0x6B, 0x21);
  }

  template<class Bus> static bool read(Bus *bus, uint8_t addr, uint8_t reg, uint8_t *out, unsigned n = 1) {
    return bus->write_readv(addr, &reg, 1, out, n) == 0;
  }

  template<class Bus> static bool put(Bus *bus, uint8_t addr, uint8_t reg, uint8_t value) {
    const uint8_t data[] = {reg, value};
    return bus->write(addr, data, 2) == 0;
  }

  template<class Bus> static bool checked_put(Bus *bus, uint8_t addr, uint8_t reg, uint8_t value) {
    uint8_t actual = 0;
    return put(bus, addr, reg, value) && read(bus, addr, reg, &actual) && actual == value;
  }

  float baseline_[3]{};
  uint32_t duration_{0}, last_motion_{0}, last_tick_{0}, changed_at_{0}, last_probe_{0};
  uint8_t threshold_at_arm_{0};
  Phase phase_{Phase::SAMPLING};
  bool valid_{false}, configured_{false}, usb_at_arm_{false};
};

}  // namespace esphome::commander_link
