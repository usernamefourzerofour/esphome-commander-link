// Connects an ESP32 to the Commander the way a phone does: briefly, on a timer
// or when asked, and then lets go so the phone apps can connect.
#pragma once

#ifdef USE_ESP32

#include <string>
#include <vector>

#include "esphome/components/esp32_ble_client/ble_client_base.h"
#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/preferences.h"

#include "commander_session.h"

namespace esphome::commander_link {

enum class Restore : uint8_t { INACTIVE, WAITING, SENT, VERIFIED, UNCONFIRMED, SKIPPED, FAILED };
enum class Feedback : uint8_t { NONE, PAIRED, PAIR_FAILED, SET, UNCONFIRMED, UNREACHABLE, REJECTED, NO_DATA };

class CommanderLink final : public esp32_ble_client::BLEClientBase, protected Transport {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  bool parse_device(const esp32_ble_tracker::ESPBTDevice &device) override;
  bool gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;

  void set_fixed_address(uint64_t address) { this->fixed_address_ = address; }
  void set_level_sensor(sensor::Sensor *sensor) { this->level_sensor_ = sensor; }
  void set_status_sensor(text_sensor::TextSensor *sensor) { this->status_sensor_ = sensor; }
  void set_level_select(select::Select *select) { this->level_select_ = select; }
  void set_hold_switch(switch_::Switch *hold) { this->hold_switch_ = hold; }
  void set_interval_number(number::Number *number) { this->interval_number_ = number; }

  /// Look for the Commander and wait for the double press in the car.
  void pair();
  /// Read now, without waiting for the interval.
  void check_now();
  /// Invalidate outstanding work on the falling edge, even if re-enabled quickly.
  void stop_hold();
  /// Set a regen level once. The option index is 0..4 for 0..100 %.
  bool request_level(int level);
  bool paired() const { return this->stored_.approved; }
  bool pairing() const { return this->pairing_; }
  bool registering() const { return this->pairing_ && this->phase_ == Phase::TALKING; }
  bool approved_now() const { return this->registering() && this->session_.report().approved; }
  unsigned approval_seconds() const;
  unsigned check_seconds(uint32_t now) const;
  bool waiting_for_approval() const { return this->approval_seconds() > 0; }
  bool busy() const { return this->phase_ != Phase::IDLE || this->requests_.pending() || this->pairing_; }
  bool setting() const {
    return this->requests_.pending() || (this->phase_ == Phase::TALKING && this->session_.report().action_sent);
  }
  Feedback feedback() const { return this->feedback_; }

  // Used by the M5Stick package only. The callback checks live PMIC power
  // immediately before a write, including between the periodic power samples.
  void set_power_check(bool (*check)(bool shutdown), bool (*usb)() = nullptr) {
    this->power_check_ = check;
    this->usb_powered_ = usb;
  }
  void usb_removed();
  void usb_returned();
  Restore restore() const { return this->restore_; }
  bool shutdown_active() const { return this->restore_ != Restore::INACTIVE; }
  unsigned shutdown_seconds() const;

 protected:
  enum class Phase : uint8_t { IDLE, SEARCHING, CONNECTING, NAMING, SUBSCRIBING, TALKING, CLOSING };

  struct Stored {
    uint64_t address;
    uint8_t phone[16];
    uint8_t approved;
  };

  bool exchange(Endpoint endpoint, const uint8_t *data, size_t len) override;
  bool claim_action(const Job &job, uint32_t now) override;
  void disarm_();
  void restore_result_(Restore result);
  void publish_readings_(const Report &report);
  void save_();
  void plan_(uint32_t now);
  void search_(uint32_t now);
  void close_(uint32_t now);
  void fail_(const char *status, uint32_t now);
  void read_names_();
  void read_next_name_();
  void name_received_(const uint8_t *value, size_t len);
  void start_session_();
  void session_finished_(uint32_t now);
  void publish_status_(const char *status);
  uint32_t interval_ms_() const;
  int selected_level_() const;
  bool holding_() const { return this->hold_switch_ != nullptr && this->hold_switch_->state; }
  int hold_target_() const {
    return this->holding_() && (!this->usb_powered_ || this->usb_powered_()) ? this->selected_level_() : -1;
  }

  struct Name {
    uint16_t characteristic;
    uint16_t descriptor;
  };

  Session session_{this};
  RequestQueue requests_;
  HoldPolicy hold_;
  Stored stored_{};
  ESPPreferenceObject preference_;

  sensor::Sensor *level_sensor_{nullptr};
  text_sensor::TextSensor *status_sensor_{nullptr};
  select::Select *level_select_{nullptr};
  switch_::Switch *hold_switch_{nullptr};
  number::Number *interval_number_{nullptr};

  uint64_t fixed_address_{0};
  std::string status_;
  std::vector<Name> names_;
  size_t name_index_{0};
  uint16_t session_handle_{0};
  uint16_t api_handle_{0};
  uint16_t push_handle_{0};
  uint16_t reading_handle_{0};

  Phase phase_{Phase::IDLE};
  Job job_{};
  uint32_t phase_deadline_{0};
  uint32_t next_check_{0};
  uint32_t next_attempt_{0};
  uint32_t pairing_deadline_{0};
  uint8_t misses_{0};
  bool pairing_{false};
  Feedback feedback_{Feedback::NONE};
  bool (*power_check_)(bool){nullptr};
  bool (*usb_powered_)(){nullptr};
  Restore restore_{Restore::INACTIVE};
  uint32_t shutdown_at_{0};
};

}  // namespace esphome::commander_link

#endif  // USE_ESP32
