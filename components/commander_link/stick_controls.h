#pragma once

#include <cstdint>

namespace esphome::commander_link {

// Power and button logic are independent of Wi-Fi, ESPHome timers and BLE.
class StickPower {
 public:
  enum class Edge : uint8_t { NONE, INSERTED, REMOVED };

  // RTC backup if the very first I2C transaction after wake failed.
  void arm_after_sleep(bool was_usb) { this->armed_ |= was_usb; }

  template<class Bus> void begin(Bus *bus, bool woke) {
    // Capture latched cable events before changing any power outputs.
    uint8_t events = 0;
    this->armed_ = woke && read(bus, 0x44, events) && (events & 0x24);
    // AXP192 LDO2 (backlight) and LDO3 (panel), both at 3.0 V.
    uint8_t outputs = 0;
    if (write(bus, 0x28, 0xCC) && read(bus, 0x12, outputs))
      write(bus, 0x12, outputs | 0x4D);
  }

  template<class Bus> static bool light(Bus *bus, bool on) {
    uint8_t outputs = 0;
    return read(bus, 0x12, outputs) && write(bus, 0x12, on ? outputs | 0x04 : outputs & ~0x04);
  }

  template<class Bus> static int live(Bus *bus) {
    uint8_t value = 0;
    return read(bus, 0x00, value) ? int(bool(value & 0xA0)) : -1;
  }

  // A deliberate battery-only boot has no falling edge. A removal during
  // deep sleep does, provided the PMIC also still reports battery power.
  Edge sample(int power, uint32_t now) {
    const bool gap = now - this->last_ > 350;
    this->last_ = now;
    if (power < 0) {
      this->valid_ = this->pending_ = false;
      return Edge::NONE;
    }
    this->valid_ = true;
    if (power) {
      this->pending_ = false;
      if (this->usb_)
        return Edge::NONE;
      this->usb_ = this->armed_ = true;
      return Edge::INSERTED;
    }
    if (!this->armed_)
      return Edge::NONE;
    if (!this->pending_ || gap) {
      this->lost_ = now;
      this->pending_ = true;
    }
    if (now - this->lost_ < 500)
      return Edge::NONE;
    this->pending_ = this->usb_ = this->armed_ = false;
    return Edge::REMOVED;
  }

  bool stable() const { return this->valid_ && !this->pending_; }
  bool usb() const { return this->usb_; }

  template<class Bus> bool matches(Bus *bus, bool shutdown) const {
    return this->stable() && (!shutdown || !this->usb_) && live(bus) == int(this->usb_);
  }

  template<class Bus> bool power_off(Bus *bus) const {
    uint8_t value = 0;
    return read(bus, 0x32, value) && this->matches(bus, true) && write(bus, 0x32, value | 0x80);
  }

 private:
  template<class Bus> static bool read(Bus *bus, uint8_t reg, uint8_t &value) {
    return bus->write_readv(0x34, &reg, 1, &value, 1) == 0;
  }
  template<class Bus> static bool write(Bus *bus, uint8_t reg, uint8_t value) {
    const uint8_t data[] = {reg, value};
    return bus->write(0x34, data, 2) == 0;
  }
  uint32_t last_{0}, lost_{0};
  bool valid_{false}, pending_{false}, usb_{false}, armed_{false};
};

class StickControls {
 public:
  enum Action : int { NONE = -1, CHECK = -2, PAIR = -3, HOLD_ON = -4, HOLD_OFF = -5 };  // 0..4 select a level
  int choice() const { return this->choice_; }
  bool editing() const { return this->choice_ >= 0; }
  bool confirming_hold() const { return this->hold_action_ != NONE; }
  bool lit() const { return this->lit_; }
  unsigned pair_hold_ms(uint32_t now) const {
    return this->front_ && !this->editing() ? now - this->down_ : 0;
  }
  unsigned side_hold_ms(uint32_t now) const {
    return this->side_ && !this->editing() ? now - this->down_ : 0;
  }
  void wake(uint32_t now) { this->last_use_ = now; }
  void cancel() {
    this->choice_ = NONE;
    this->hold_action_ = NONE;
    this->front_ = this->side_ = false;
  }
  void press(bool front, uint32_t now, bool locked) {
    this->wake(now);
    if (locked || this->front_ || this->side_) {
      this->cancel();
      return;
    }
    // Side B also wakes from sleep. That press must not change anything.
    if (!front && !this->lit_)
      return;
    this->front_ = front;
    this->side_ = !front;
    this->down_ = now;
  }
  int release(bool front, uint32_t now, bool locked, bool paired, int current, int target, bool holding) {
    if (locked || this->expired_(now, target, holding)) {
      this->cancel();
      return NONE;
    }
    if (!(front ? this->front_ : this->side_))
      return NONE;
    this->front_ = this->side_ = false;
    const auto duration = now - this->down_;
    if (duration < 50)
      return NONE;
    this->wake(now);
    if (this->confirming_hold()) {
      const auto action = paired && front && duration < 1000 ? this->hold_action_ : NONE;
      this->cancel();
      return action;
    }
    if (duration >= 1000) {
      if (!front && !this->editing() && paired && duration <= 20000 && target >= 0 && target <= 4) {
        // Hold follows Set regen, which may differ from the last car reading.
        // Capture both values so A can only apply the change shown on screen.
        this->choice_ = target;
        this->hold_action_ = holding ? HOLD_OFF : HOLD_ON;
        this->selected_ = now;
        return NONE;
      }
      const bool pair = front && !this->editing() && duration >= 3000 && duration <= 20000;
      this->cancel();
      return pair ? PAIR : NONE;
    }
    if (front) {
      const int action = this->editing() ? (paired ? this->choice_ : NONE) : CHECK;
      this->cancel();
      return action;
    }
    if (paired) {
      this->choice_ = this->editing() ? (this->choice_ + 1) % 5 :
                      current >= 0 && current <= 4 ? current : 4;
      this->selected_ = now;
    }
    return NONE;
  }
  // Returns whether the backlight should be on. Keep foreground interactions
  // visible through the last confirmation, even with a short screen timeout.
  bool update(uint32_t now, unsigned timeout_s, bool locked, bool setting, int target, bool holding) {
    if (locked || this->expired_(now, target, holding))
      this->cancel();
    if (locked || setting || this->editing() || this->front_ || this->side_)
      this->wake(now);
    this->lit_ = timeout_s == 0 || now - this->last_use_ < timeout_s * 1000U;
    return this->lit_;
  }

 private:
  bool expired_(uint32_t now, int target, bool holding) const {
    if (this->confirming_hold() && (target != this->choice_ || holding != (this->hold_action_ == HOLD_OFF)))
      return true;
    return this->editing() && now - this->selected_ >= 10000;
  }
  uint32_t down_{0}, selected_{0}, last_use_{0};
  Action hold_action_{NONE};
  int choice_{NONE};
  bool lit_{false}, front_{false}, side_{false};
};

}  // namespace esphome::commander_link
