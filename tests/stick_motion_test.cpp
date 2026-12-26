#include "../components/commander_link/stick_motion.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using esphome::commander_link::StickMotion;

struct Bus {
  uint8_t imu[256]{}, axp[256]{};
  bool fail{false};
  int mismatch{-1};

  Bus() {
    imu[0x75] = 0x19;
    imu[0x3F] = 0x40;  // 1 g along Z
    axp[0] = 0x20;
    axp[0x44] = 0x08;  // stale VBUS insertion
  }

  int write_readv(uint8_t addr, const uint8_t *reg, unsigned, uint8_t *out, unsigned len) {
    if (fail)
      return 1;
    std::memcpy(out, (addr == 0x68 ? imu : axp) + *reg, len);
    if (*reg == mismatch)
      *out ^= 1;
    if (addr == 0x68 && *reg == 0x3A)
      imu[*reg] = 0;  // MPU interrupt clears on read
    return 0;
  }
  int write(uint8_t addr, const uint8_t *data, unsigned len) {
    if (fail)
      return 1;
    assert(len == 2 && (addr == 0x68 || addr == 0x34));
    if (addr == 0x34 && data[0] == 0x44)
      axp[0x44] &= ~data[1];  // PMIC interrupt clears on write of 1
    else
      (addr == 0x68 ? imu : axp)[data[0]] = data[1];
    return 0;
  }
};

struct Fixture {
  StickMotion m;
  Bus bus;
  uint32_t now{0};
  unsigned delay{1}, threshold{16};
  bool idle{true}, usb{true};

  Fixture() { assert(m.configure(&bus)); }
  bool tick() { return m.tick(&bus, now, delay, threshold, idle, usb); }
  void wait(unsigned ms) {
    for (unsigned t = 0; t < ms; t += 100, now += 100)
      assert(!tick());
  }
  int left() { return m.remaining(now); }
};

static void stationary() {
  for (unsigned delay : {1U, 10U, 120U}) {
    for (unsigned threshold : {1U, 8U, 16U, 32U, 64U}) {
      Fixture f;
      f.delay = delay;
      f.threshold = threshold;
      f.now = UINT32_MAX - 20000U;  // exercise millis() rollover
      f.usb = delay != 120;
      f.bus.axp[0] = f.usb ? 0x80 : 0;
      for (unsigned t = 0; t < delay * 60000; t += 100, f.now += 100) {
        f.bus.imu[0x3C] = t % 200 ? 0 : 40;  // ordinary noise
        assert(!f.tick());
      }
      assert(f.m.remaining(f.now - 1) == 1 && f.left() == 0);
      assert(f.bus.imu[0x38] == 0);
      f.wait(300);
      assert(f.bus.axp[0x40] == 0x6C && f.bus.axp[0x44] == 0);
      for (unsigned axis : {0x20, 0x21, 0x22})
        assert(f.bus.imu[axis] == threshold);
      assert(f.bus.imu[0x37] == 0xE0 && f.bus.imu[0x38] == 0xE0 && f.bus.imu[0x6B] == 0x21);
      f.bus.imu[0x3A] = 0x80;  // filter transition
      f.wait(200);
      assert(f.bus.imu[0x3A] == 0 && f.tick());
    }
  }
}

static void timing() {
  Fixture f;
  f.wait(60000);
  f.bus.imu[0x3B] = 2;  // bump at the last sample
  assert(!f.tick() && f.left() == 60);
  f.bus.imu[0x3B] = 0;
  f.bus.imu[0x3F] = 0;
  assert(!f.tick() && f.left() == -1);  // all zeros
  f.bus.imu[0x3B] = 0xC0;  // mounted sideways, -1 g along X
  f.wait(60000);
  f.now += 1100;
  assert(f.left() == -1 && !f.tick() && f.left() == 60);
  f.wait(20000);
  f.m.reset_timer(f.now);
  assert(f.left() == 60);
  f.wait(30000);
  f.delay = 2;
  assert(!f.tick() && f.left() == 120);
  f.delay = 0;
  f.wait(70000);
  assert(f.left() == -1);
  f.delay = 1;
  f.idle = false;
  f.wait(70000);  // busy BLE delays entry, without resetting
  assert(f.left() == 0 && f.bus.imu[0x38] == 0);
  f.idle = true;
  f.wait(500);
  assert(f.tick());
}

static void gate() {
  Fixture armed;
  armed.wait(60500);
  assert(armed.bus.imu[0x38] == 0xE0);
  auto cancel = [armed](auto change) mutable {
    auto f = armed;
    change(f);
    assert(!f.tick() && f.left() == -1);
    if (!f.bus.fail)
      assert(f.bus.imu[0x38] == 0 && f.bus.imu[0x6B] == 1);
  };
  cancel([](Fixture &f) { f.idle = false; });
  cancel([](Fixture &f) { f.usb = false; });
  cancel([](Fixture &f) { f.bus.axp[0] = 0; });  // live edge ahead of debounce
  cancel([](Fixture &f) { f.bus.axp[0x44] = 0x0C; });  // rapid replug
  cancel([](Fixture &f) { f.delay = 0; });
  cancel([](Fixture &f) { f.delay = 2; });
  cancel([](Fixture &f) { f.threshold = 32; });
  cancel([](Fixture &f) { f.m.reset_timer(f.now); });
  cancel([](Fixture &f) { f.now += 1001; });
  cancel([](Fixture &f) { f.bus.fail = true; });
  for (uint8_t axis : {0x20, 0x40, 0x80})
    cancel([axis](Fixture &f) { f.bus.imu[0x3A] = axis; });
}

static void faults() {
  Fixture base;
  base.wait(60000);
  for (int reg : {0x20, 0x21, 0x22, 0x38, 0x40}) {
    auto f = base;
    f.bus.mismatch = reg;
    assert(!f.tick() && f.left() == -1 && f.bus.imu[0x38] == 0);
  }
  for (unsigned invalid : {0U, 65U, 257U}) {
    auto f = base;
    f.threshold = invalid;
    assert(!f.tick() && f.left() == -1 && f.bus.imu[0x38] == 0);
  }
  base.bus.fail = true;
  assert(!base.tick() && base.left() == -1);
  base.bus.fail = false;
  base.bus.imu[0x75] = 0;
  assert(!base.m.configure(&base.bus));
  base.wait(70000);
  assert(base.left() == -1);
  base.bus.imu[0x75] = 0x19;
  base.wait(5300);
  assert(base.left() > 0);
}

int main() {
  stationary();
  timing();
  gate();
  faults();
  std::puts("stick_motion_test: passed");
}
