#include "commander_session.h"

#include <cstring>

#include "pb.h"

namespace esphome::commander_link {

// Message types and the payload field each one uses. Replies have type + 1.
static constexpr uint32_t REQ_TRY_ACTION = 28, FIELD_TRY_ACTION = 39;
static constexpr uint32_t REQ_SEND_UUID = 32, FIELD_SEND_UUID = 43;
static constexpr uint32_t REQ_REFRESH = 48, FIELD_REFRESH = 59;
static constexpr uint32_t REQ_SUBSCRIBE = 124, FIELD_SUBSCRIBE = 135;
static constexpr uint32_t PUSH_VEHICLE_DATA = 16, FIELD_VEHICLE_DATA = 25;

static constexpr uint32_t DATA_REGEN = 67, DATA_BATTERY = 111;
static constexpr uint32_t ACTION_REGEN = 5, SWITCH_ON_OFF = 1;
static constexpr uint32_t REGEN_SET_FIRST = 10;  // 10..14 = set 0, 25, 50, 75, 100 %

static constexpr uint32_t REPLY_TIMEOUT = 6000;
static constexpr uint32_t READ_TIMEOUT = 4000;
static constexpr uint32_t VERIFY_TIMEOUT = 4000;
static constexpr uint32_t APPROVAL_RETRY = 2000;
static constexpr uint32_t APPROVAL_TIMEOUT = 60000;
static constexpr uint32_t REQUEST_LIFETIME = 60000;

int level_from_raw(int raw) {
  if (raw < 0 || raw > 200)
    return -1;
  return (raw + 49) / 50;  // 0, 1-50, 51-100, 101-150, 151-200
}

void RequestQueue::set(int level, uint32_t now) {
  this->generation_++;
  this->level_ = level;
  this->deadline_ = now + REQUEST_LIFETIME;
}

void RequestQueue::cancel() {
  this->generation_++;
  this->level_ = -1;
}

bool RequestQueue::expire(uint32_t now) {
  if (!this->pending() || until(this->deadline_, now) > 0)
    return false;
  this->cancel();
  return true;
}

Job RequestQueue::plan(int hold_level) const {
  return {false, this->pending() ? this->level_ : hold_level, this->pending(), this->generation_};
}

bool RequestQueue::claim(const Job &job, int hold_level, uint32_t now) {
  if (job.pairing || job.level < 0 || job.level >= LEVEL_COUNT || job.generation != this->generation_)
    return false;
  if (!job.even_if_unknown)
    return !this->pending() && job.level == hold_level;
  if (job.level != this->level_ || this->expire(now))
    return false;
  // Consume before dispatch. A disconnect cannot replay this command or
  // erase a new one that arrived while its reply was in flight.
  this->cancel();
  return true;
}

void RequestQueue::complete(const Job &job) {
  // An already-satisfied request finishes without ever claiming a write.
  if (job.even_if_unknown && job.generation == this->generation_)
    this->cancel();
}

void format_phone_id(const uint8_t random[16], char out[PHONE_ID_LEN + 1]) {
  static const char HEX_DIGITS[] = "0123456789abcdef";
  char *p = out;
  *p++ = '{';
  for (int i = 0; i < 16; i++) {
    uint8_t b = random[i];
    if (i == 6)
      b = (b & 0x0F) | 0x40;  // version 4
    if (i == 8)
      b = (b & 0x3F) | 0x80;  // RFC 4122 variant
    if (i == 4 || i == 6 || i == 8 || i == 10)
      *p++ = '-';
    *p++ = HEX_DIGITS[b >> 4];
    *p++ = HEX_DIGITS[b & 0x0F];
  }
  *p++ = '}';
  *p = 0;
}

void Session::reset() {
  sec1_wipe(&this->security_);
  this->step_ = Step::IDLE;
  this->asked_for_approval_ = false;
}

void Session::finish_(Result result) {
  this->reset();
  this->result_ = result;
}

void Session::start(const Job &job, const char *phone_id, const uint8_t secret[32], uint32_t now) {
  this->job_ = job;
  this->report_ = {};
  this->result_ = Result::RUNNING;
  this->asked_for_approval_ = false;
  strncpy(this->phone_id_, phone_id, PHONE_ID_LEN);
  sec1_init(&this->security_, secret);
  uint8_t out[128];
  const size_t len = sec1_hello(&this->security_, out, sizeof(out));
  this->step_ = Step::HELLO;
  this->deadline_ = now + REPLY_TIMEOUT;
  if (len == 0 || !this->transport_->exchange(Endpoint::SESSION, out, len))
    this->finish_(Result::HANDSHAKE_FAILED);
}

void Session::handshake_(const uint8_t *data, size_t len, uint32_t now) {
  if (this->step_ == Step::HELLO) {
    uint8_t out[128];
    const size_t out_len = sec1_answer(&this->security_, data, len, out, sizeof(out));
    // Encrypted pushes would share the request cipher stream. Refuse that mode.
    if (out_len == 0 || !this->security_.pushes_clear) {
      this->finish_(Result::HANDSHAKE_FAILED);
      return;
    }
    this->step_ = Step::PROOF;
    this->deadline_ = now + REPLY_TIMEOUT;
    if (!this->transport_->exchange(Endpoint::SESSION, out, out_len))
      this->finish_(Result::HANDSHAKE_FAILED);
    return;
  }
  if (sec1_check(&this->security_, data, len) != 0) {
    this->finish_(Result::HANDSHAKE_FAILED);
    return;
  }
  this->register_(now);
}

bool Session::request_(uint32_t type, uint32_t field, const uint8_t *body, size_t len, Step step, uint32_t now) {
  uint8_t message[MESSAGE_MAX];
  pb_out out = {message, 0, sizeof(message), 0};
  pb_u(&out, 1, type);
  pb_b(&out, field, body, len);
  if (out.bad) {
    this->finish_(Result::PROTOCOL_ERROR);
    return false;
  }
  sec1_crypt(&this->security_, message, out.n);
  this->request_type_ = type;
  this->step_ = step;
  this->deadline_ = now + REPLY_TIMEOUT;
  if (!this->transport_->exchange(Endpoint::API, message, out.n)) {
    this->finish_(Result::PROTOCOL_ERROR);
    return false;
  }
  return true;
}

void Session::register_(uint32_t now) {
  uint8_t body[64];
  pb_out out = {body, 0, sizeof(body), 0};
  pb_b(&out, 1, reinterpret_cast<const uint8_t *>(this->phone_id_), strlen(this->phone_id_));
  this->request_(REQ_SEND_UUID, FIELD_SEND_UUID, body, out.n, Step::REGISTER, now);
}

void Session::subscribe_(uint32_t now) {
  uint8_t fields[8], body[16];
  pb_out list = {fields, 0, sizeof(fields), 0}, out = {body, 0, sizeof(body), 0};
  pb_varint(&list, DATA_REGEN);
  pb_varint(&list, DATA_BATTERY);
  pb_b(&out, 13, fields, list.n);
  this->request_(REQ_SUBSCRIBE, FIELD_SUBSCRIBE, body, out.n, Step::SUBSCRIBE, now);
}

void Session::act_(uint32_t now) {
  if (!this->transport_->claim_action(this->job_, now)) {
    this->finish_(Result::CANCELLED);
    return;
  }
  uint8_t state[2], config[16], body[24];
  pb_out s = {state, 0, sizeof(state), 0}, c = {config, 0, sizeof(config), 0}, out = {body, 0, sizeof(body), 0};
  pb_varint(&s, REGEN_SET_FIRST + this->job_.level);
  pb_u(&c, 1, ACTION_REGEN);
  pb_u(&c, 2, SWITCH_ON_OFF);
  pb_b(&c, 3, state, s.n);
  pb_b(&out, 1, config, c.n);
  // Mark it first. A lost reply is ambiguous, so the action is never repeated here.
  this->report_.action_sent = true;
  this->report_.regen_raw = -1;  // A pre-write sample cannot show the outcome.
  this->request_(REQ_TRY_ACTION, FIELD_TRY_ACTION, body, out.n, Step::ACTION, now);
}

// type and status of a reply. An absent status field means success.
static bool parse_reply(const uint8_t *data, size_t len, uint64_t *type, uint64_t *status) {
  if (!pb_ok(data, len) || !pb_get_u(data, len, 1, type))
    return false;
  *status = 0;
  pb_in in = {data, len, 0};
  pb_val field;
  while (pb_next(&in, &field) == 1) {
    if (field.wt != 2)
      continue;
    if (!pb_ok(field.p, field.len))
      return false;
    pb_get_u(field.p, field.len, 1, status);
    break;
  }
  return true;
}

void Session::on_reply(const uint8_t *data, size_t len, uint32_t now) {
  if (this->result_ != Result::RUNNING)
    return;
  if (this->step_ == Step::HELLO || this->step_ == Step::PROOF) {
    this->handshake_(data, len, now);
    return;
  }
  if (this->step_ != Step::REGISTER && this->step_ != Step::SUBSCRIBE && this->step_ != Step::REFRESH &&
      this->step_ != Step::ACTION)
    return;

  uint8_t plain[MESSAGE_MAX];
  uint64_t type = 0, status = 0;
  if (len > sizeof(plain)) {
    this->finish_(Result::PROTOCOL_ERROR);
    return;
  }
  memcpy(plain, data, len);
  sec1_crypt(&this->security_, plain, len);
  if (!parse_reply(plain, len, &type, &status) || type != this->request_type_ + 1) {
    this->finish_(Result::PROTOCOL_ERROR);
    return;
  }

  switch (this->step_) {
    case Step::REGISTER:
      if (status == 0) {
        this->report_.approved = true;
        this->asked_for_approval_ = false;
        this->subscribe_(now);
      } else if (!this->job_.pairing) {
        this->finish_(Result::NOT_APPROVED);
      } else {
        if (!this->asked_for_approval_) {
          this->asked_for_approval_ = true;
          this->approval_deadline_ = now + APPROVAL_TIMEOUT;
        }
        this->step_ = Step::APPROVAL;
        this->deadline_ = now + APPROVAL_RETRY;
      }
      break;
    case Step::SUBSCRIBE:
      if (status != 0) {
        this->finish_(Result::NO_DATA);
      } else {
        // Values are pushed when they change. Ask for the current ones too.
        this->request_(REQ_REFRESH, FIELD_REFRESH, nullptr, 0, Step::REFRESH, now);
      }
      break;
    case Step::REFRESH:
      this->step_ = Step::READ;
      this->deadline_ = now + READ_TIMEOUT;
      this->check_reading_(now);
      break;
    case Step::ACTION:
      if (status != 0) {
        this->finish_(Result::ACTION_REJECTED);
      } else {
        this->step_ = Step::VERIFY;
        this->deadline_ = now + VERIFY_TIMEOUT;
        this->check_reading_(now);
      }
      break;
    default:
      break;
  }
}

void Session::on_push(const uint8_t *data, size_t len, uint32_t now) {
  if (this->result_ != Result::RUNNING)
    return;
  uint64_t type, value;
  const uint8_t *body;
  size_t body_len;
  if (!pb_ok(data, len) || !pb_get_u(data, len, 1, &type) || type != PUSH_VEHICLE_DATA ||
      !pb_get_b(data, len, FIELD_VEHICLE_DATA, &body, &body_len) || !pb_ok(body, body_len))
    return;
  if (pb_get_u(body, body_len, DATA_BATTERY, &value))
    this->report_.battery = value <= 100 ? static_cast<int>(value) : -1;
  if (pb_get_u(body, body_len, DATA_REGEN, &value))
    this->report_.regen_raw = value <= 200 ? static_cast<int>(value) : -1;
  this->check_reading_(now);
}

void Session::check_reading_(uint32_t now) {
  const int current = level_from_raw(this->report_.regen_raw);
  if (this->step_ == Step::READ && current >= 0) {
    if (this->job_.level >= 0 && current != this->job_.level) {
      this->act_(now);
    } else if (this->report_.battery >= 0 || this->job_.usb_reset) {
      // Shutdown has a hard deadline. Do not lose a confirmed reset while
      // waiting for unrelated telemetry at the end of the countdown.
      this->finish_(Result::OK);
    }
  } else if (this->step_ == Step::VERIFY) {
    this->report_.action_confirmed = current == this->job_.level;
    if (this->report_.action_confirmed && (this->report_.battery >= 0 || this->job_.usb_reset))
      this->finish_(Result::OK);
  }
}

void Session::tick(uint32_t now) {
  if (this->result_ != Result::RUNNING || until(this->deadline_, now) > 0)
    return;
  switch (this->step_) {
    case Step::APPROVAL:
      if (until(this->approval_deadline_, now) <= 0) {
        this->finish_(Result::NOT_APPROVED);
      } else {
        this->register_(now);
      }
      break;
    case Step::READ:
      // Separate battery and regen pushes share the original read deadline.
      // Missing battery alone must never trigger a write.
      if (level_from_raw(this->report_.regen_raw) >= 0) {
        this->finish_(Result::OK);
      } else if (this->job_.level >= 0 && this->job_.even_if_unknown) {
        this->act_(now);
      } else {
        this->finish_(Result::NO_DATA);
      }
      break;
    case Step::VERIFY:
      this->finish_(Result::OK);  // Keep the actual confirmation, even with no battery.
      break;
    case Step::HELLO:
    case Step::PROOF:
      this->finish_(Result::HANDSHAKE_FAILED);
      break;
    default:
      this->finish_(Result::PROTOCOL_ERROR);
      break;
  }
}

bool HoldPolicy::may_send(int level, uint32_t now) {
  if (level != this->level_) {
    this->level_ = level;
    this->failures_ = 0;
  }
  return this->failures_ < MAX_FAILURES || until(this->paused_until_, now) <= 0;
}

void HoldPolicy::note(bool confirmed, uint32_t now) {
  if (confirmed) {
    this->failures_ = 0;
    return;
  }
  if (this->failures_ < MAX_FAILURES)
    this->failures_++;
  this->paused_until_ = now + PAUSE_MS;
}

}  // namespace esphome::commander_link
