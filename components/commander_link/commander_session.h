// One Bluetooth conversation with the Commander, without any ESPHome or
// ESP-IDF code, so tests/ can run it against a simulated Commander.
//
// Handshake -> register -> subscribe -> read -> (set regen once -> verify) -> done.
#pragma once

#include <cstddef>
#include <cstdint>

#include "sec1.h"

namespace esphome::commander_link {

static constexpr int LEVEL_COUNT = 5;  // 0, 25, 50, 75, 100 %
static constexpr size_t PHONE_ID_LEN = 38;  // "{8-4-4-4-12}"
static constexpr size_t MESSAGE_MAX = 512;

/// Index 0..4 for a raw regen reading (field 67), or -1 if it is out of range.
int level_from_raw(int raw);
inline int level_percent(int level) { return level * 25; }
/// Milliseconds until `due`, negative once passed. Safe across millis() wrap.
inline int32_t until(uint32_t due, uint32_t now) { return static_cast<int32_t>(due - now); }
/// Formats 16 random bytes as the lowercase UUID in braces that identifies a phone.
void format_phone_id(const uint8_t random[16], char out[PHONE_ID_LEN + 1]);

enum class Endpoint : uint8_t { SESSION, API };

class Transport {
 public:
  virtual ~Transport() = default;
  /// Write a message and read the reply. The reply arrives in Session::on_reply().
  virtual bool exchange(Endpoint endpoint, const uint8_t *data, size_t len) = 0;
};

enum class Result : uint8_t {
  RUNNING,
  OK,                // regen was read (and set, if asked)
  NOT_APPROVED,      // this device is not on the Commander's list
  HANDSHAKE_FAILED,
  PROTOCOL_ERROR,    // unexpected or missing reply
  NO_DATA,           // connected, but no regen reading arrived
  ACTION_REJECTED,   // the Commander refused the regen action
};

struct Job {
  bool pairing{false};      // keep asking until the owner approves in the car
  int level{-1};            // wanted level, -1 to only read
  bool even_if_unknown{false};  // send although regen could not be read
};

struct Report {
  int regen_raw{-1};
  int battery{-1};
  bool approved{false};
  bool action_sent{false};
  bool action_confirmed{false};
};

class Session {
 public:
  explicit Session(Transport *transport) : transport_(transport) {}
  ~Session() { this->reset(); }

  void start(const Job &job, const char *phone_id, const uint8_t secret[32], uint32_t now);
  void on_reply(const uint8_t *data, size_t len, uint32_t now);
  void on_push(const uint8_t *data, size_t len, uint32_t now);
  void tick(uint32_t now);
  void reset();

  Result result() const { return this->result_; }
  const Report &report() const { return this->report_; }
  bool waiting_for_approval() const { return this->result_ == Result::RUNNING && this->asked_for_approval_; }

 protected:
  enum class Step : uint8_t { IDLE, HELLO, PROOF, REGISTER, APPROVAL, SUBSCRIBE, REFRESH, READ, ACTION, VERIFY };

  void finish_(Result result);
  void handshake_(const uint8_t *data, size_t len, uint32_t now);
  bool request_(uint32_t type, uint32_t field, const uint8_t *body, size_t len, Step step, uint32_t now);
  void register_(uint32_t now);
  void subscribe_(uint32_t now);
  void act_(uint32_t now);
  void check_reading_(uint32_t now);

  Transport *transport_;
  sec1_t security_{};
  Job job_{};
  Report report_{};
  char phone_id_[PHONE_ID_LEN + 1]{};
  Step step_{Step::IDLE};
  Result result_{Result::OK};
  uint32_t request_type_{0};
  uint32_t deadline_{0};
  uint32_t approval_deadline_{0};
  bool asked_for_approval_{false};
};

/// Limits how often "hold" repeats an action that does not take effect.
class HoldPolicy {
 public:
  bool may_send(int level, uint32_t now);
  void note(bool confirmed, uint32_t now);
  void reset() { this->failures_ = 0; }

 protected:
  static constexpr int MAX_FAILURES = 3;
  static constexpr uint32_t PAUSE_MS = 10 * 60 * 1000;
  int level_{-1};
  int failures_{0};
  uint32_t paused_until_{0};
};

}  // namespace esphome::commander_link
