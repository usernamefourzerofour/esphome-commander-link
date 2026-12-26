#include "commander_link.h"

#ifdef USE_ESP32

#include <cinttypes>
#include <cmath>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::commander_link {

static const char *const TAG = "commander_link";

using esp32_ble_tracker::ClientState;
using esp32_ble_tracker::ESPBTUUID;

static const char *const SERVICE_UUID = "5857a678-87c6-11eb-8dcd-0242ac130003";
static constexpr uint16_t NAME_DESCRIPTOR = 0x2901;

static constexpr uint32_t SEARCH_TIMEOUT = 15000;
static constexpr uint32_t CONNECT_TIMEOUT = 20000;
static constexpr uint32_t PAIRING_SEARCH = 120000;
static constexpr uint32_t SHUTDOWN_DELAY = 30000;
static constexpr int32_t LAST_WRITE_MARGIN = 3000;
static constexpr uint32_t RETRY_DELAY = 3000;
static constexpr uint32_t REFUSED_DELAY = 10 * 60 * 1000;
static constexpr uint8_t MISSES_BEFORE_UNKNOWN = 3;

void CommanderLink::setup() {
  BLEClientBase::setup();
  this->preference_ = global_preferences->make_preference<Stored>(fnv1_hash("commander_link.v1"), true);
  if (!this->preference_.load(&this->stored_)) {
    // A stable identity of our own. The Commander remembers it once approved.
    this->stored_ = {};
    random_bytes(this->stored_.phone, sizeof(this->stored_.phone));
    this->save_();
  }
  // A new configured address is not the Commander previously approved.
  if (this->fixed_address_ != 0 && this->fixed_address_ != this->stored_.address)
    this->stored_.approved = 0;
  this->next_check_ = this->next_attempt_ = millis() + 5000;
  this->publish_status_(this->stored_.approved ? "Starting" : "Not paired");
}

void CommanderLink::dump_config() {
  ESP_LOGCONFIG(TAG, "Commander link:\n  Paired: %s", YESNO(this->stored_.approved));
}

void CommanderLink::save_() {
  this->preference_.save(&this->stored_);
  global_preferences->sync();
}

void CommanderLink::publish_status_(const char *status) {
  if (this->status_ == status)
    return;
  this->status_ = status;
  ESP_LOGI(TAG, "%s", status);
  if (this->status_sensor_ != nullptr)
    this->status_sensor_->publish_state(this->status_);
}

uint32_t CommanderLink::interval_ms_() const {
  float seconds = this->interval_number_ != nullptr ? this->interval_number_->state : 60.0f;
  if (!std::isfinite(seconds) || seconds < 15.0f)
    seconds = 60.0f;
  return static_cast<uint32_t>(seconds * 1000.0f);
}

int CommanderLink::selected_level_() const {
  if (this->level_select_ == nullptr)
    return -1;
  auto index = this->level_select_->active_index();
  return index.has_value() && *index < LEVEL_COUNT ? static_cast<int>(*index) : -1;
}

unsigned CommanderLink::approval_seconds() const {
  return this->pairing_ ? this->session_.approval_seconds(millis()) : 0;
}

unsigned CommanderLink::check_seconds(uint32_t now) const {
  return seconds_to_check(now, this->next_check_, this->next_attempt_);
}

unsigned CommanderLink::shutdown_seconds() const {
  const auto left = until(this->shutdown_at_, millis());
  return this->shutdown_active() && left > 0 ? (left + 999) / 1000 : 0;
}

void CommanderLink::restore_result_(Restore result) {
  this->restore_ = result;
  switch (result) {
    case Restore::WAITING: this->publish_status_("USB removed: restoring 100% regen"); break;
    case Restore::SENT: this->publish_status_("USB removed: checking 100% regen"); break;
    case Restore::VERIFIED: this->publish_status_("USB removed: 100% regen confirmed"); break;
    case Restore::UNCONFIRMED: this->publish_status_("USB removed: 100% regen not confirmed"); break;
    case Restore::SKIPPED: this->publish_status_("USB removed: no reset during pairing or without approval"); break;
    case Restore::FAILED: this->publish_status_("USB removed: could not restore 100% regen"); break;
    case Restore::INACTIVE: break;
  }
}

void CommanderLink::usb_removed() {
  if (this->shutdown_active())
    return;
  const auto now = millis();
  const bool allowed = this->paired() && !this->pairing_;
  this->shutdown_at_ = now + SHUTDOWN_DELAY;
  this->pairing_ = false;
  // Discard all work, but keep the user's Hold switch and selected target.
  this->stop_hold();
  // Start a fresh read on the approved device. Never reuse a pre-unplug
  // reading, the address discovered by pairing or a partially completed job.
  if (this->phase_ != Phase::IDLE && this->phase_ != Phase::CLOSING)
    this->close_(now);
  this->next_attempt_ = now;
  this->restore_result_(allowed ? Restore::WAITING : Restore::SKIPPED);
}

void CommanderLink::usb_returned() {
  if (!this->shutdown_active()) {
    // This also covers plugging in after a battery-only start.
    if (this->paired() && !this->pairing_ && this->holding_())
      this->check_now();
    return;
  }
  const auto now = millis();
  if (this->phase_ != Phase::IDLE && this->phase_ != Phase::CLOSING)
    this->close_(now);
  this->stop_hold();
  this->restore_ = Restore::INACTIVE;
  this->feedback_ = Feedback::NONE;
  this->publish_status_(this->paired() ? "USB restored: checking regen" : "Not paired");
  this->next_check_ = this->next_attempt_ = now;
}

void CommanderLink::stop_hold() {
  this->requests_.cancel();
  this->hold_.reset();
}

void CommanderLink::disarm_() {
  this->stop_hold();
  // Keep the factory 100% preference across the very first approval.
  // Never transfer another Commander's saved Hold to a new pairing.
  if (!this->stored_.address && !this->paired() && this->selected_level_() == LEVEL_COUNT - 1)
    return;
  if (this->holding_()) {
    this->hold_switch_->turn_off();
    global_preferences->sync();
  }
}

void CommanderLink::pair() {
  if (this->shutdown_active())
    return;
  const uint32_t now = millis();
  this->feedback_ = Feedback::NONE;
  this->pairing_ = true;
  this->disarm_();
  if (this->phase_ != Phase::IDLE && this->phase_ != Phase::CLOSING)
    this->close_(now);
  this->publish_readings_({});
  this->pairing_deadline_ = now + PAIRING_SEARCH;
  this->next_attempt_ = now;
  this->publish_status_("Looking for the Commander");
}

void CommanderLink::check_now() {
  // The Hold switch also invokes this method on enable. Never let a change
  // during pairing be restored later on either Commander.
  if (this->shutdown_active())
    return;
  if (this->pairing_) {
    this->disarm_();
    return;
  }
  this->next_check_ = this->next_attempt_ = millis();
}

bool CommanderLink::request_level(int level) {
  if (this->pairing_ || this->shutdown_active() || level < 0 || level >= LEVEL_COUNT)
    return false;
  if (!this->stored_.approved) {
    this->publish_status_("Not paired");
    return false;
  }
  const uint32_t now = millis();
  this->requests_.set(level, now);
  this->next_attempt_ = now;
  return true;
}

void CommanderLink::plan_(uint32_t now) {
  if (this->shutdown_active()) {
    if (this->restore_ == Restore::WAITING && until(this->next_attempt_, now) <= 0)
      this->search_(now);
    return;
  }
  if (this->requests_.expire(now)) {
    this->feedback_ = Feedback::UNREACHABLE;
    this->publish_status_("Regen not set: Commander not reached");
  }
  if (this->pairing_ && until(this->pairing_deadline_, now) <= 0) {
    this->disarm_();
    this->pairing_ = false;
    this->feedback_ = Feedback::PAIR_FAILED;
    this->publish_status_("Pairing stopped: could not reach the Commander");
  }
  if (until(this->next_attempt_, now) > 0)
    return;
  if (this->pairing_ ||
      (this->stored_.approved && (this->requests_.pending() || until(this->next_check_, now) <= 0)))
    this->search_(now);
}

void CommanderLink::search_(uint32_t now) {
  this->phase_ = Phase::SEARCHING;
  this->phase_deadline_ = now + SEARCH_TIMEOUT;
}

void CommanderLink::close_(uint32_t now) {
  this->session_.reset();
  this->next_check_ = now + this->interval_ms_();
  this->next_attempt_ = now + RETRY_DELAY;
  this->phase_ = Phase::CLOSING;
  if (this->state() != ClientState::IDLE && this->state() != ClientState::DISCONNECTING)
    this->disconnect();
}

void CommanderLink::publish_readings_(const Report &report) {
  const int level = level_from_raw(report.regen_raw);
  if (this->level_sensor_ != nullptr)
    this->level_sensor_->publish_state(level >= 0 ? level_percent(level) : NAN);
}

void CommanderLink::fail_(const char *status, uint32_t now) {
  if (this->pairing_)
    this->publish_status_("Looking for the Commander");
  if (this->restore_ == Restore::SENT)
    this->restore_result_(Restore::UNCONFIRMED);
  if (!this->pairing_ && !this->shutdown_active()) {
    this->feedback_ = Feedback::UNREACHABLE;
    this->publish_status_(status);
  }
  if (this->misses_ < MISSES_BEFORE_UNKNOWN && ++this->misses_ == MISSES_BEFORE_UNKNOWN) {
    // Do not keep showing an old reading as if it were current.
    this->publish_readings_({});
  }
  this->close_(now);
}

void CommanderLink::loop() {
  // The base class stops the loop when idle, but the timers here must run on.
  if (this->state() != ClientState::IDLE)
    BLEClientBase::loop();

  const uint32_t now = millis();
  const bool completed = this->phase_ == Phase::TALKING && this->session_.result() != Result::RUNNING;
  if (!completed && this->restore_ == Restore::WAITING && until(this->shutdown_at_, now) <= LAST_WRITE_MARGIN) {
    this->restore_result_(Restore::FAILED);
    if (this->phase_ != Phase::IDLE && this->phase_ != Phase::CLOSING)
      this->close_(now);
  }
  if (this->restore_ == Restore::SENT && until(this->shutdown_at_, now) <= 0)
    this->restore_result_(Restore::UNCONFIRMED);
  switch (this->phase_) {
    case Phase::IDLE:
      if (this->state() == ClientState::IDLE)
        this->plan_(now);
      break;
    case Phase::SEARCHING:
      if (until(this->phase_deadline_, now) <= 0)
        this->fail_("Commander asleep, out of range or used by another app", now);
      break;
    case Phase::CONNECTING:
    case Phase::NAMING:
    case Phase::SUBSCRIBING:
      if (this->state() == ClientState::IDLE || this->state() == ClientState::DISCONNECTING ||
          until(this->phase_deadline_, now) <= 0)
        this->fail_("Could not connect to the Commander", now);
      break;
    case Phase::TALKING:
      if (this->state() != ClientState::ESTABLISHED && this->session_.result() == Result::RUNNING) {
        // The sent request has already been consumed. Leave newer choices alone.
        if (this->session_.report().action_sent) {
          if (!this->job_.even_if_unknown)
            this->hold_.note(false, now);
          this->publish_readings_(this->session_.report());
        }
        this->fail_("Connection lost", now);
        break;
      }
      this->session_.tick(now);
      if (this->waiting_for_approval())
        this->publish_status_("Double-press the right scroll wheel in the car");
      else if (this->pairing_ && this->session_.report().approved)
        this->publish_status_("Approved: reading regen");
      else if (this->pairing_)
        this->publish_status_("Connecting to the Commander");
      if (this->session_.result() != Result::RUNNING)
        this->session_finished_(now);
      break;
    case Phase::CLOSING:
      if (this->state() == ClientState::IDLE)
        this->phase_ = Phase::IDLE;
      break;
  }
}

bool CommanderLink::parse_device(const esp32_ble_tracker::ESPBTDevice &device) {
  if (this->phase_ != Phase::SEARCHING || this->state() != ClientState::IDLE || this->gattc_if_ == ESP_GATT_IF_NONE)
    return false;
  const uint64_t address = device.address_uint64();
  const uint64_t wanted = this->fixed_address_ != 0 ? this->fixed_address_ : this->pairing_ ? 0 : this->stored_.address;
  if (wanted != 0) {
    if (address != wanted)
      return false;
  } else {
    const auto service = ESPBTUUID::from_raw(SERVICE_UUID);
    bool found = false;
    for (const auto &uuid : device.get_service_uuids())
      found |= uuid == service;
    if (!found)
      return false;
  }
  this->phase_ = Phase::CONNECTING;
  this->phase_deadline_ = millis() + CONNECT_TIMEOUT;
  this->set_address(address);
  this->remote_addr_type_ = device.get_address_type();
  this->set_state(ClientState::DISCOVERED);
  return true;
}

bool CommanderLink::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                        esp_ble_gattc_cb_param_t *param) {
  if (!BLEClientBase::gattc_event_handler(event, gattc_if, param))
    return false;
  const uint32_t now = millis();
  switch (event) {
    case ESP_GATTC_SEARCH_CMPL_EVT:
      if (this->phase_ == Phase::CONNECTING)
        this->read_names_();
      break;
    case ESP_GATTC_READ_DESCR_EVT:
      if (this->phase_ == Phase::NAMING && this->name_index_ < this->names_.size() &&
          param->read.handle == this->names_[this->name_index_].descriptor) {
        if (param->read.status == ESP_GATT_OK)
          this->name_received_(param->read.value, param->read.value_len);
        this->name_index_++;
        this->read_next_name_();
      }
      break;
    case ESP_GATTC_WRITE_DESCR_EVT:
      // The base class turned notifications on for the push characteristic.
      if (this->phase_ == Phase::SUBSCRIBING) {
        if (param->write.status == ESP_GATT_OK) {
          this->start_session_();
        } else {
          this->fail_("Could not connect to the Commander", now);
        }
      }
      break;
    case ESP_GATTC_WRITE_CHAR_EVT:
      if (this->phase_ == Phase::TALKING && param->write.handle == this->reading_handle_) {
        // Every reply is fetched by reading the characteristic just written.
        if (param->write.status != ESP_GATT_OK ||
            esp_ble_gattc_read_char(this->gattc_if_, this->conn_id_, this->reading_handle_, ESP_GATT_AUTH_REQ_NONE) !=
                ESP_OK)
          ESP_LOGW(TAG, "Write failed, status %d", param->write.status);  // the session times out
      }
      break;
    case ESP_GATTC_READ_CHAR_EVT:
      if (this->phase_ == Phase::TALKING && param->read.handle == this->reading_handle_) {
        if (param->read.status == ESP_GATT_OK) {
          this->session_.on_reply(param->read.value, param->read.value_len, now);
        } else {
          ESP_LOGW(TAG, "Read failed, status %d", param->read.status);
        }
      }
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (this->phase_ == Phase::TALKING && param->notify.handle == this->push_handle_)
        this->session_.on_push(param->notify.value, param->notify.value_len, now);
      break;
    default:
      break;
  }
  return true;
}

// The Commander names its characteristics in their user descriptions. The
// UUIDs alone do not say which one is which, so read the names first.
void CommanderLink::read_names_() {
  this->names_.clear();
  this->name_index_ = 0;
  this->session_handle_ = this->api_handle_ = this->push_handle_ = 0;
  this->phase_ = Phase::NAMING;
  auto *service = this->get_service(ESPBTUUID::from_raw(SERVICE_UUID));
  if (service != nullptr) {
    if (!service->parsed)
      service->parse_characteristics();
    const esp_bt_uuid_t name_uuid = ESPBTUUID::from_uint16(NAME_DESCRIPTOR).get_uuid();
    for (auto *characteristic : service->characteristics) {
      esp_gattc_descr_elem_t descriptor;
      uint16_t count = 1;
      if (esp_ble_gattc_get_descr_by_char_handle(this->gattc_if_, this->conn_id_, characteristic->handle, name_uuid,
                                                 &descriptor, &count) == ESP_GATT_OK &&
          count > 0)
        this->names_.push_back({characteristic->handle, descriptor.handle});
    }
  }
  this->read_next_name_();
}

void CommanderLink::read_next_name_() {
  while (this->name_index_ < this->names_.size()) {
    if (esp_ble_gattc_read_char_descr(this->gattc_if_, this->conn_id_, this->names_[this->name_index_].descriptor,
                                      ESP_GATT_AUTH_REQ_NONE) == ESP_OK)
      return;
    this->name_index_++;
  }
  if (this->session_handle_ == 0 || this->api_handle_ == 0 || this->push_handle_ == 0) {
    this->fail_("Unknown Commander firmware", millis());
    return;
  }
  this->phase_ = Phase::SUBSCRIBING;
  if (this->register_for_notify(this->push_handle_) != ESP_OK)
    this->fail_("Could not connect to the Commander", millis());
}

void CommanderLink::name_received_(const uint8_t *value, size_t len) {
  while (len > 0 && value[len - 1] == 0)
    len--;
  const std::string name(reinterpret_cast<const char *>(value), len);
  const uint16_t handle = this->names_[this->name_index_].characteristic;
  ESP_LOGD(TAG, "Endpoint %s: 0x%04x", name.c_str(), handle);
  if (name == "prov-session") {
    this->session_handle_ = handle;
  } else if (name == "enhapi") {
    this->api_handle_ = handle;
  } else if (name == "push-enhapi") {
    this->push_handle_ = handle;
  }
}

void CommanderLink::start_session_() {
  const uint32_t now = millis();
  // Decide now, not when the search began, so the latest choice counts.
  this->job_ = {};
  if (this->shutdown_active()) {
    if (this->restore_ != Restore::WAITING || until(this->shutdown_at_, now) <= LAST_WRITE_MARGIN) {
      this->close_(now);
      return;
    }
    this->job_.level = LEVEL_COUNT - 1;
    this->job_.even_if_unknown = true;
    this->job_.usb_reset = true;
  } else if (this->pairing_) {
    this->job_.pairing = true;
  } else if (this->requests_.expire(now)) {
    this->feedback_ = Feedback::UNREACHABLE;
    this->publish_status_("Regen not set: request expired");
    this->close_(now);
    return;
  } else {
    const int hold_level = this->hold_target_();
    this->job_ = this->requests_.plan(hold_level);
    if (!this->job_.even_if_unknown && hold_level >= 0 && !this->hold_.may_send(hold_level, now))
      this->job_.level = -1;
  }
  uint8_t secret[32];
  char phone[PHONE_ID_LEN + 1];
  random_bytes(secret, sizeof(secret));
  format_phone_id(this->stored_.phone, phone);
  this->phase_ = Phase::TALKING;
  this->session_.start(this->job_, phone, secret, now);
  memset(secret, 0, sizeof(secret));
}

bool CommanderLink::claim_action(const Job &job, uint32_t now) {
  if (this->pairing_ || !this->stored_.approved || this->address_ != this->stored_.address ||
      this->state() != ClientState::ESTABLISHED)
    return false;
  if (job.usb_reset) {
    if (this->restore_ != Restore::WAITING || job.level != LEVEL_COUNT - 1 ||
        until(this->shutdown_at_, now) <= LAST_WRITE_MARGIN || !this->power_check_ || !this->power_check_(true))
      return false;
    this->restore_result_(Restore::SENT);
    return true;
  }
  if (this->shutdown_active() || (this->power_check_ && !this->power_check_(false)))
    return false;
  return this->requests_.claim(job, this->hold_target_(), now);
}

bool CommanderLink::exchange(Endpoint endpoint, const uint8_t *data, size_t len) {
  this->reading_handle_ = endpoint == Endpoint::SESSION ? this->session_handle_ : this->api_handle_;
  // The stack copies the data before returning.
  return esp_ble_gattc_write_char(this->gattc_if_, this->conn_id_, this->reading_handle_, len,
                                  const_cast<uint8_t *>(data), ESP_GATT_WRITE_TYPE_RSP,
                                  ESP_GATT_AUTH_REQ_NONE) == ESP_OK;
}

void CommanderLink::session_finished_(uint32_t now) {
  const Report report = this->session_.report();
  const Result result = this->session_.result();
  const bool was_pairing = this->job_.pairing;
  const bool was_request = this->job_.level >= 0 && this->job_.even_if_unknown;

  if (this->job_.usb_reset) {
    // A successful action reply alone isn't evidence that regen changed.
    // A fresh reading of 100% before a write also satisfies this request.
    if (result == Result::OK || report.action_sent)
      this->publish_readings_(report);
    if (result == Result::OK && level_from_raw(report.regen_raw) == LEVEL_COUNT - 1 &&
        (!report.action_sent || report.action_confirmed)) {
      this->restore_result_(Restore::VERIFIED);
    } else if (result == Result::ACTION_REJECTED || result == Result::NOT_APPROVED || result == Result::CANCELLED) {
      this->restore_result_(Restore::FAILED);
    } else if (report.action_sent) {
      this->restore_result_(Restore::UNCONFIRMED);
    }
    // Only failed connection attempts before dispatch are retried.
    this->close_(now);
    return;
  }

  if (report.approved && was_pairing) {
    // Drop any Hold selection made during pairing before saving the new identity.
    this->disarm_();
    this->stored_.approved = 1;
    this->stored_.address = this->address_;
    this->save_();
    this->pairing_ = false;
  }
  if (report.action_sent && !was_request)
    this->hold_.note(report.action_confirmed, now);
  if (result == Result::OK)
    this->requests_.complete(this->job_);

  // A completed poll with no usable reading invalidates the previous level.
  if (result == Result::OK || result == Result::NO_DATA || result == Result::CANCELLED || report.action_sent) {
    this->misses_ = 0;
    this->publish_readings_(report);
  }
  ESP_LOGD(TAG, "Regen raw %d, action sent %s, confirmed %s", report.regen_raw,
           YESNO(report.action_sent), YESNO(report.action_confirmed));

  switch (result) {
    case Result::OK:
      this->feedback_ = Feedback::NONE;
      if (was_pairing)
        this->feedback_ = Feedback::PAIRED;
      else if (report.action_sent && !report.action_confirmed)
        this->feedback_ = Feedback::UNCONFIRMED;
      else if (was_request || report.action_confirmed)
        this->feedback_ = Feedback::SET;
      if (report.action_confirmed) {
        this->publish_status_("Regen set");
      } else if (report.action_sent) {
        this->publish_status_("Regen sent, but the car did not confirm it");
      } else {
        this->publish_status_(was_pairing ? "Paired" : "OK");
      }
      this->close_(now);
      break;
    case Result::NOT_APPROVED:
      if (was_pairing)
        this->disarm_();
      else
        this->requests_.cancel();
      this->pairing_ = false;
      this->fail_("Not approved: start pairing again", now);
      this->feedback_ = was_pairing ? Feedback::PAIR_FAILED : Feedback::REJECTED;
      this->next_check_ = now + REFUSED_DELAY;
      break;
    case Result::NO_DATA:
      this->feedback_ = was_pairing && report.approved ? Feedback::PAIRED : Feedback::NO_DATA;
      this->publish_status_(was_pairing && report.approved ? "Paired, but no regen reading yet"
                                                          : "Connected, but no regen reading (is the car awake?)");
      this->close_(now);
      break;
    case Result::CANCELLED:
      this->feedback_ = Feedback::UNCONFIRMED;
      this->publish_status_("Regen not sent: request changed or expired");
      this->close_(now);
      break;
    case Result::ACTION_REJECTED:
      this->fail_("The Commander refused the regen action", now);
      this->feedback_ = Feedback::REJECTED;
      break;
    case Result::HANDSHAKE_FAILED:
      this->fail_("Secure connection failed", now);
      break;
    default:
      this->fail_("Unexpected answer from the Commander", now);
      break;
  }
}

}  // namespace esphome::commander_link

#endif  // USE_ESP32
