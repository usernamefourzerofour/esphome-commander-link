// Runs the session against a simulated Commander that does its own handshake,
// encryption and message parsing. No hardware needed: tests/run.sh
#include "../components/commander_link/commander_session.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "../components/commander_link/monocypher.h"
#include "../components/commander_link/pb.h"

using namespace esphome::commander_link;
using Bytes = std::vector<uint8_t>;

static int checks = 0;
#define CHECK(x) \
  do { \
    if (!(x)) { \
      printf("FAILED line %d: %s\n", __LINE__, #x); \
      exit(1); \
    } \
    checks++; \
  } while (0)

static std::string golden_json;
static Bytes golden(const std::string &key) {
  const std::string mark = "\"" + key + "\": \"";
  size_t at = golden_json.find(mark);
  CHECK(at != std::string::npos);
  Bytes out;
  for (at += mark.size(); golden_json[at] != '"'; at += 2)
    out.push_back(static_cast<uint8_t>(std::stoi(golden_json.substr(at, 2), nullptr, 16)));
  return out;
}

struct Message {
  Bytes data = Bytes(512);
  pb_out out{data.data(), 0, 512, 0};
  Message &u(uint32_t f, uint64_t v) { return pb_u(&out, f, v), *this; }
  Message &b(uint32_t f, const Bytes &v) { return pb_b(&out, f, v.data(), v.size()), *this; }
  Bytes done() const { return Bytes(data.begin(), data.begin() + out.n); }
};

class FakeCommander : public Transport {
 public:
  int regen{200};
  bool approved{true}, obeys{true}, refuses_action{false}, silent{false}, no_regen{false}, bad_proof{false};
  bool encrypted_pushes{false}, drop_action_reply{false};
  int registrations{0};
  std::vector<int> actions;
  std::string phone_id;
  std::vector<Bytes> replies, pushes;
  bool unrelated_push{false}, reply_first{false};
  RequestQueue *requests{nullptr};
  int hold_level{-1};

  bool claim_action(const Job &job, uint32_t at) override {
    return requests == nullptr || requests->claim(job, hold_level, at);
  }

  void press_scroll_wheel() { approved = true; }

  bool exchange(Endpoint endpoint, const uint8_t *data, size_t len) override {
    if (silent)
      return true;
    Bytes in(data, data + len);
    if (endpoint == Endpoint::SESSION)
      this->handshake(in);
    else
      this->request(in);
    return true;
  }

 private:
  sec1_t cipher{};  // only its AES-CTR stream is used here
  Bytes phone_pub;

  void handshake(const Bytes &in) {
    const uint8_t *p, *b, *v;
    size_t pn, bn, vn;
    uint64_t msg;
    CHECK(sec1_out_ok(in.data(), in.size()));
    CHECK(pb_get_b(in.data(), in.size(), 11, &p, &pn) && pb_get_u(p, pn, 1, &msg));
    if (msg == 0) {
      CHECK(pb_get_b(p, pn, 20, &b, &bn) && pb_get_b(b, bn, 1, &v, &vn) && vn == 32);
      phone_pub.assign(v, v + 32);
      Message r;
      r.u(1, 0).b(2, golden("dev_pub")).b(3, golden("dev_random"));
      if (encrypted_pushes)
        r.u(4, 0);
      reply_session(1, 21, r.done());
      uint8_t shared[32], key[32];
      crypto_x25519(shared, golden("dev_secret").data(), phone_pub.data());
      const Bytes pop = golden("pop_sha256_s3xy_enh");
      for (int i = 0; i < 32; i++)
        key[i] = shared[i] ^ pop[i];
      memset(&cipher, 0, sizeof(cipher));
      AES_init_ctx(&cipher.aes, key);
      memcpy(cipher.ctr, golden("dev_random").data(), 16);
      cipher.off = 16;
    } else {
      CHECK(pb_get_b(p, pn, 22, &b, &bn) && pb_get_b(b, bn, 2, &v, &vn));
      Bytes proof(v, v + vn);
      sec1_crypt(&cipher, proof.data(), proof.size());
      CHECK(proof == golden("dev_pub"));
      Bytes mine = phone_pub;
      sec1_crypt(&cipher, mine.data(), mine.size());
      if (bad_proof)
        mine[0] ^= 1;
      reply_session(3, 23, Message().u(1, 0).b(3, mine).done());
    }
  }

  void reply_session(unsigned msg, uint32_t field, const Bytes &body) {
    replies.push_back(Message().u(2, 1).b(11, Message().u(1, msg).b(field, body).done()).done());
  }

  void request(Bytes in) {
    sec1_crypt(&cipher, in.data(), in.size());
    uint64_t type, value;
    const uint8_t *b, *v;
    size_t bn, vn;
    CHECK(pb_ok(in.data(), in.size()) && pb_get_u(in.data(), in.size(), 1, &type));
    uint64_t status = 0;
    if (type == 32) {
      CHECK(pb_get_b(in.data(), in.size(), 43, &b, &bn) && pb_get_b(b, bn, 1, &v, &vn));
      phone_id.assign(reinterpret_cast<const char *>(v), vn);
      registrations++;
      status = approved ? 0 : 4;
    } else if (type == 124) {
      CHECK(approved && pb_get_b(in.data(), in.size(), 135, &b, &bn) && pb_get_b(b, bn, 13, &v, &vn));
      CHECK(Bytes(v, v + vn) == Bytes{67});
    } else if (type == 48) {
      CHECK((in == Bytes{0x08, 0x30, 0xda, 0x03, 0x00}));  // the request the iPhone app sends
      push();
    } else if (type == 28) {
      CHECK(approved && pb_get_b(in.data(), in.size(), 39, &b, &bn) && pb_get_b(b, bn, 1, &v, &vn));
      const uint8_t *s;
      size_t sn;
      CHECK(pb_get_u(v, vn, 1, &value) && value == 5 && pb_get_u(v, vn, 2, &value) && value == 1);
      CHECK(pb_get_b(v, vn, 3, &s, &sn) && sn == 1 && s[0] >= 10 && s[0] <= 14);
      actions.push_back(s[0]);
      status = refuses_action ? 4 : 0;
      if (status == 0 && obeys)
        regen = (s[0] - 10) * 50;
      if (drop_action_reply)
        return;
    } else {
      CHECK(!"unexpected request type");
    }
    Message r;
    r.u(1, type + 1).b(200, status ? Message().u(1, status).done() : Bytes{});
    Bytes out = r.done();
    sec1_crypt(&cipher, out.data(), out.size());
    replies.push_back(out);
    if (type == 28 && status == 0)
      push(obeys);
  }

  void push(bool updated = true) {
    if (unrelated_push)
      pushes.push_back(Message().u(1, 16).b(25, Message().u(111, 73).done()).done());
    if (updated && !no_regen)
      pushes.push_back(Message().u(1, 16).b(25, Message().u(67, regen).done()).done());
  }
};

static const char *const PHONE = "{00112233-4455-4677-8899-aabbccddeeff}";
static uint32_t now;

// Delivers replies and pushes until the session ends. Returns how long it took.
static uint32_t run(Session &session, FakeCommander &car, const Job &job, uint32_t press_at = 0) {
  const Bytes secret = golden("phone_secret");
  const uint32_t begin = now;
  session.start(job, PHONE, secret.data(), now);
  while (session.result() == Result::RUNNING) {
    CHECK(now - begin < 120000);
    if (job.pairing) {
      const auto seconds = session.approval_seconds(now);
      CHECK(seconds <= 60);
      CHECK(!seconds || (session.waiting_for_approval() && !session.report().approved));
    }
    if (press_at && now - begin >= press_at)
      car.press_scroll_wheel();
    if (!car.pushes.empty() && (!car.reply_first || car.replies.empty())) {
      const Bytes p = car.pushes.front();
      car.pushes.erase(car.pushes.begin());
      session.on_push(p.data(), p.size(), now);
    } else if (!car.replies.empty()) {
      const Bytes r = car.replies.front();
      car.replies.erase(car.replies.begin());
      session.on_reply(r.data(), r.size(), now);
    }
    now += 50;
    session.tick(now);
  }
  return now - begin;
}

int main() {
  // LCD countdown follows the later deadline, even when millis() wraps.
  CHECK(seconds_to_check(100, 60100, 3100) == 60);
  CHECK(seconds_to_check(59099, 60100, 3100) == 2);
  CHECK(seconds_to_check(60099, 60100, 3100) == 1);
  CHECK(seconds_to_check(60100, 60100, 3100) == 0);
  CHECK(seconds_to_check(60101, 60100, 3100) == 0);
  CHECK(seconds_to_check(5000, 4000, 8000) == 3);
  CHECK(seconds_to_check(UINT32_MAX - 100, 900, UINT32_MAX) == 2);
  CHECK(seconds_to_check(200, 900, UINT32_MAX) == 1);
  CHECK(seconds_to_check(900, 900, UINT32_MAX) == 0);

  std::ifstream file("tests/golden_handshake.json");
  std::stringstream text;
  text << file.rdbuf();
  golden_json = text.str();

  CHECK(level_from_raw(0) == 0 && level_from_raw(1) == 1 && level_from_raw(50) == 1 && level_from_raw(51) == 2);
  CHECK(level_from_raw(100) == 2 && level_from_raw(150) == 3 && level_from_raw(151) == 4 && level_from_raw(200) == 4);
  CHECK(level_from_raw(-1) == -1 && level_from_raw(201) == -1);
  char id[PHONE_ID_LEN + 1];
  const uint8_t bytes[16] = {0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
  format_phone_id(bytes, id);
  CHECK(std::string(id) == PHONE);

  // Run everything twice: from zero, and across the 49-day millis() wrap.
  for (uint32_t origin : {0u, 0xFFFFE000u}) {
    now = origin;
    {  // A manual choice expires at exactly 60 s, even across millis() wrap.
      RequestQueue requests;
      requests.set(1, origin);
      CHECK(requests.claim(requests.plan(-1), -1, origin + 59999));
      CHECK(!requests.pending());
      requests.set(1, origin);
      CHECK(!requests.claim(requests.plan(-1), -1, origin + 60000));
      CHECK(!requests.pending());
    }
    for (int replacement : {1, 3}) {
      RequestQueue requests;
      requests.set(1, now);
      const Job first = requests.plan(-1);
      CHECK(requests.claim(first, -1, now));
      // A newer choice survives a lost reply and a late completion, even
      // when the two requests have the same level.
      requests.set(replacement, now + 1);
      requests.complete(first);
      CHECK(requests.pending() && requests.plan(-1).level == replacement);
      CHECK(!requests.claim(first, -1, now + 2));
      const Job next = requests.plan(-1);
      CHECK(requests.claim(next, -1, now + 2));
      CHECK(!requests.claim(next, -1, now + 3));
    }
    {  // Re-pairing invalidates an unsent job. A later choice cannot revive it.
      RequestQueue requests;
      requests.set(2, now);
      const Job old = requests.plan(-1);
      requests.cancel();
      CHECK(!requests.pending());
      requests.set(2, now);
      CHECK(!requests.claim(old, -1, now));
      requests.complete(old);
      CHECK(requests.pending());
      requests.complete(requests.plan(-1));
      CHECK(!requests.pending());
    }
    for (int live_hold : {-1, 3}) {
      RequestQueue requests;
      FakeCommander car;
      car.requests = &requests;
      const Job planned = requests.plan(2);
      car.hold_level = live_hold;  // turned off or changed before the write
      Session s(&car);
      run(s, car, planned);
      CHECK(s.result() == Result::CANCELLED && !s.report().action_sent && car.actions.empty());
    }
    {  // A fast off/on cycle must start a new check, not revive an older one.
      RequestQueue requests;
      const Job old = requests.plan(2);
      requests.cancel();
      CHECK(!requests.claim(old, 2, now));
      const Job current = requests.plan(2);
      CHECK(requests.claim(current, 2, now));
      requests.set(3, now);
      CHECK(!requests.claim(current, 2, now));
      CHECK(requests.claim(requests.plan(2), 2, now));
    }
    for (bool missing : {false, true}) {
      RequestQueue requests;
      FakeCommander car;
      car.requests = &requests;
      car.no_regen = missing;
      Session s(&car);
      // Expire while connecting, or while waiting for the missing regen field.
      requests.set(2, now - (missing ? 58000 : 59900));
      run(s, car, requests.plan(-1));
      CHECK(s.result() == Result::CANCELLED && !requests.pending() && car.actions.empty());
      requests.set(2, now);
      const Job old = requests.plan(-1);
      requests.set(3, now);
      run(s, car, old);
      CHECK(s.result() == Result::CANCELLED && requests.pending() && car.actions.empty());
    }
    for (int level : {-1, 2, 4}) {  // read only, set, already at target
      for (bool reply_first : {true, false}) {
        FakeCommander car;
        car.reply_first = reply_first;
        car.unrelated_push = reply_first;
        Session s(&car);
        const uint32_t took = run(s, car, Job{false, level, level >= 0});
        CHECK(s.result() == Result::OK && s.report().regen_raw == (level == 2 ? 100 : 200));
        CHECK(s.report().action_confirmed == (level == 2));
        CHECK(car.actions.size() == (level == 2 ? 1u : 0u));
        CHECK(took < 1000);  // Regen alone completes both reading and verification.
      }
    }
    {  // Invalid regen cannot yield an OK read.
      FakeCommander car;
      car.regen = 201;
      Session s(&car);
      run(s, car, Job{});
      CHECK(s.result() == Result::NO_DATA && s.report().regen_raw == -1);
    }
    {  // read only
      FakeCommander car;
      Session s(&car);
      run(s, car, Job{});
      CHECK(s.result() == Result::OK && s.report().regen_raw == 200);
      CHECK(car.phone_id == PHONE && car.actions.empty() && s.report().approved);
    }
    for (int level = 0; level < LEVEL_COUNT; level++) {  // set, one action each
      FakeCommander car;
      car.regen = level == 4 ? 0 : 200;
      Session s(&car);
      run(s, car, Job{false, level, false});
      CHECK(s.result() == Result::OK && s.report().action_sent && s.report().action_confirmed);
      CHECK(car.actions == std::vector<int>{10 + level} && level_from_raw(s.report().regen_raw) == level);
    }
    {  // already right: nothing is sent
      FakeCommander car;
      car.regen = 100;
      Session s(&car);
      run(s, car, Job{false, 2, true});
      CHECK(s.result() == Result::OK && !s.report().action_sent && car.actions.empty());
    }
    {  // accepted without effect: sent once, reported as unconfirmed
      FakeCommander car;
      car.obeys = false;
      car.unrelated_push = car.reply_first = true;
      Session s(&car);
      CHECK(run(s, car, Job{false, 2, false}) >= 4000);
      CHECK(s.result() == Result::OK && s.report().action_sent && !s.report().action_confirmed);
      CHECK(s.report().regen_raw == -1);
      CHECK(car.actions.size() == 1);
    }
    {  // refused action, and a lost reply: still only one action
      FakeCommander car;
      car.refuses_action = true;
      Session s(&car);
      run(s, car, Job{false, 2, false});
      CHECK(s.result() == Result::ACTION_REJECTED && car.actions.size() == 1);
      FakeCommander lost;
      lost.drop_action_reply = true;
      Session t(&lost);
      run(t, lost, Job{false, 2, false});
      CHECK(t.result() == Result::PROTOCOL_ERROR && t.report().action_sent && lost.actions.size() == 1);
    }
    {  // Unsolicited fields cannot trigger Hold or confirm a manual change.
      FakeCommander car;
      car.no_regen = true;
      car.unrelated_push = car.reply_first = true;
      Session s(&car);
      CHECK(run(s, car, Job{false, 2, false}) >= 4000);
      CHECK(s.result() == Result::NO_DATA && car.actions.empty() && s.report().regen_raw == -1);
      run(s, car, Job{false, 2, true});
      CHECK(s.result() == Result::OK && car.actions.size() == 1 && !s.report().action_confirmed);
    }
    {  // an unknown raw value is not acted on by hold
      FakeCommander car;
      car.regen = 255;
      Session s(&car);
      run(s, car, Job{false, 2, false});
      CHECK(s.result() == Result::NO_DATA && car.actions.empty());
    }
    {  // Finish promptly on verified USB reset, still time out if the setting did not change.
      FakeCommander car;
      car.regen = 50;
      Session s(&car);
      const Job restore{false, 4, true, 0, true};
      CHECK(run(s, car, restore) < 1000 && s.report().action_confirmed && car.actions.size() == 1);
      CHECK(car.actions[0] == 14);
      CHECK(run(s, car, restore) < 1000 && !s.report().action_sent && car.actions.size() == 1);
      CHECK(level_from_raw(s.report().regen_raw) == 4 && s.result() == Result::OK);
      car.regen = 100;
      car.obeys = false;
      CHECK(run(s, car, restore) >= 4000 && s.report().action_sent && !s.report().action_confirmed);
      CHECK(car.actions.size() == 2);
    }
    {  // not approved: stops at once unless pairing
      FakeCommander car;
      car.approved = false;
      Session s(&car);
      run(s, car, Job{false, 2, true});
      CHECK(s.result() == Result::NOT_APPROVED && car.registrations == 1 && car.actions.empty());
    }
    {  // pairing: approved after the double press, or gives up after a minute
      FakeCommander car;
      car.approved = false;
      Session s(&car);
      const uint32_t took = run(s, car, Job{true, -1, false}, 15000);
      CHECK(s.result() == Result::OK && s.report().approved && took >= 15000 && took < 20000);
      FakeCommander absent;
      absent.approved = false;
      const uint32_t waited = run(s = Session(&absent), absent, Job{true, -1, false});
      CHECK(s.result() == Result::NOT_APPROVED && waited >= 60000 && waited < 65000);
    }
    {  // broken handshakes and silence
      FakeCommander bad;
      bad.bad_proof = true;
      Session s(&bad);
      run(s, bad, Job{});
      CHECK(s.result() == Result::HANDSHAKE_FAILED && bad.registrations == 0);
      FakeCommander encrypted;
      encrypted.encrypted_pushes = true;
      Session t(&encrypted);
      run(t, encrypted, Job{});
      CHECK(t.result() == Result::HANDSHAKE_FAILED);
      FakeCommander quiet;
      quiet.silent = true;
      Session u(&quiet);
      CHECK(run(u, quiet, Job{}) < 7000 && u.result() == Result::HANDSHAKE_FAILED);
    }
    {  // garbage and truncated input never gets further
      FakeCommander car;
      Session s(&car);
      const Bytes secret = golden("phone_secret");
      const Bytes good = golden("session_resp0");
      for (size_t n = 0; n < good.size(); n++) {
        s.start(Job{}, PHONE, secret.data(), now);
        s.on_push(good.data(), n, now);
        s.on_reply(good.data(), n, now);
        CHECK(s.result() == Result::HANDSHAKE_FAILED);
      }
    }
    {  // hold pauses after three tries without effect, resumes later or for a new level
      HoldPolicy hold;
      uint32_t t = origin;
      for (int i = 0; i < 3; i++, t += 60000) {
        CHECK(hold.may_send(2, t));
        hold.note(false, t);
      }
      CHECK(!hold.may_send(2, t) && !hold.may_send(2, t + 400000));
      CHECK(hold.may_send(2, t + 600000));
      CHECK(hold.may_send(1, t));
      hold.note(true, t);
      CHECK(hold.may_send(1, t));
    }
  }
  printf("commander_session_test: %d checks passed\n", checks);
}
