#include "../components/commander_link/stick_controls.h"

#include <cassert>
#include <cstdio>
#include <initializer_list>

using esphome::commander_link::StickControls;
using esphome::commander_link::StickPower;
using Edge = StickPower::Edge;

struct Bus {
  uint8_t axp[256]{};
  int fail_read{-1}, fail_write{-1};

  int write_readv(uint8_t addr, const uint8_t *reg, unsigned n, uint8_t *out, unsigned count) {
    assert(addr == 0x34 && n == 1 && count == 1);
    if (*reg == fail_read)
      return 1;
    *out = axp[*reg];
    return 0;
  }
  int write(uint8_t addr, const uint8_t *data, unsigned count) {
    assert(addr == 0x34 && count == 2);
    if (data[0] == fail_write)
      return 1;
    axp[data[0]] = data[1];
    return 0;
  }
};

static void lcd() {
  Bus bus;
  StickPower power;
  bus.axp[0x12] = 0xB2;
  power.begin(&bus, false);
  assert(bus.axp[0x28] == 0xCC && bus.axp[0x12] == 0xFF);
  assert(power.light(&bus, false) && bus.axp[0x12] == 0xFB);
  assert(power.light(&bus, true) && bus.axp[0x12] == 0xFF);
  bus.fail_read = 0x12;
  assert(!power.light(&bus, false) && bus.axp[0x12] == 0xFF);
  bus.fail_read = -1;
  bus.fail_write = 0x12;
  assert(!power.light(&bus, false) && bus.axp[0x12] == 0xFF);
}

static void cable() {
  for (uint8_t source : {0x20, 0x80, 0xA0}) {
    Bus bus;
    StickPower p;
    auto sample = [&](uint32_t t) { return p.sample(p.live(&bus), t); };
    assert(!p.stable());
    bus.axp[0] = source;
    assert(sample(0) == Edge::INSERTED && p.usb() && p.stable());
    assert(sample(100) == Edge::NONE && p.matches(&bus, false) && !p.matches(&bus, true));

    // Dropout, I2C error and a long sampling gap must each restart debounce.
    bus.axp[0] = 0;
    assert(!p.matches(&bus, false));  // live reading changed before the next timer tick
    assert(sample(200) == Edge::NONE && !p.stable());
    assert(sample(500) == Edge::NONE && !p.matches(&bus, true));
    bus.axp[0] = source;
    assert(sample(600) == Edge::NONE && p.stable() && p.usb());
    bus.axp[0] = 0;
    assert(sample(700) == Edge::NONE);
    bus.fail_read = 0;
    assert(sample(1000) == Edge::NONE && !p.stable());
    bus.fail_read = -1;
    assert(sample(1200) == Edge::NONE && sample(1500) == Edge::NONE);
    assert(sample(2000) == Edge::NONE && sample(2300) == Edge::NONE);
    assert(sample(2499) == Edge::NONE && !p.stable());
    assert(sample(2500) == Edge::REMOVED && !p.usb() && p.stable());
    assert(sample(2700) == Edge::NONE && p.matches(&bus, true));

    // Never cut power after a replug or on an unreadable PMIC.
    bus.axp[0x32] = 0x47;
    bus.axp[0] = source;
    assert(!p.matches(&bus, true) && !p.power_off(&bus));
    assert(sample(2800) == Edge::INSERTED && p.usb());
    bus.axp[0] = 0;
    const uint32_t start = UINT32_MAX - 100U;
    assert(sample(start) == Edge::NONE && sample(start + 300) == Edge::NONE);
    assert(sample(start + 500) == Edge::REMOVED);
    for (int reg : {0, 0x32}) {
      bus.fail_read = reg;
      assert(!p.power_off(&bus) && bus.axp[0x32] == 0x47);
    }
    bus.fail_read = -1;
    assert(p.power_off(&bus) && bus.axp[0x32] == 0xC7);
  }
}

static void wake() {
  // The saved input state covers loss of latched IRQ evidence during sleep.
  for (bool was_usb : {false, true}) {
    Bus bus;
    StickPower p;
    bus.fail_read = 0x44;
    p.begin(&bus, true);
    p.arm_after_sleep(was_usb);
    assert(p.sample(0, 0) == Edge::NONE && p.sample(0, 250) == Edge::NONE);
    assert(p.sample(0, 500) == (was_usb ? Edge::REMOVED : Edge::NONE));
  }
  for (bool woke : {false, true}) {
    for (uint8_t flags : {0, 0x04, 0x20, 0x48, 0x6C}) {
      Bus bus;
      StickPower p;
      bus.axp[0x44] = flags;
      p.begin(&bus, woke);
      if (woke)
        p.arm_after_sleep(false);  // leave latched PMIC evidence intact
      assert(p.sample(0, 0) == Edge::NONE && p.sample(0, 300) == Edge::NONE);
      const bool unplugged = woke && (flags & 0x24);
      assert(p.sample(0, 500) == (unplugged ? Edge::REMOVED : Edge::NONE));
      assert(p.sample(0, 600) == Edge::NONE);
      StickPower replugged;
      replugged.begin(&bus, woke);
      assert(replugged.sample(1, 0) == Edge::INSERTED && replugged.sample(1, 600) == Edge::NONE);
    }
  }
}

static void buttons() {
  using C = StickControls;
  C c;
  uint32_t now = 100;
  auto tap = [&](bool front, unsigned duration = 100, int current = 2, bool paired = true) {
    c.press(front, now, false);
    now += duration;
    return c.release(front, now, false, paired, current, 2, false);
  };
  assert(c.update(now, 5, false, false, 2, false));
  assert(tap(true, 49) == C::NONE && tap(true, 50) == C::CHECK);
  c.press(true, now, false);
  assert(c.pair_hold_ms(now + 2100) == 2100);
  now += 2999;
  assert(c.release(true, now, false, false, -1, 2, false) == C::NONE);
  assert(tap(true, 3000, -1, false) == C::PAIR && tap(true, 20001) == C::NONE);
  assert(tap(false, 100, -1, false) == C::NONE && !c.editing());
  now += 5000;
  assert(!c.update(now, 5, false, false, 2, false));
  c.press(false, now, false);  // first B only wakes
  assert(c.update(now, 5, false, false, 2, false));
  now += 100;
  assert(c.release(false, now, false, true, 2, 2, false) == C::NONE && !c.editing());
  for (int current = -1; current <= 4; ++current) {
    for (int i = 0; i <= 5; ++i) {
      assert(tap(false, 100, current) == C::NONE);
      assert(c.choice() == ((current < 0 ? 4 : current) + i) % 5);
    }
    assert(tap(true) == (current < 0 ? 4 : current) && !c.editing());
    assert(tap(true) == C::CHECK);  // confirmation does not stick
  }
  assert(tap(false) == C::NONE && tap(true, 3000) == C::NONE && !c.editing());
  assert(tap(false) == C::NONE && tap(false, 1000) == C::NONE && !c.editing());
  assert(tap(false) == C::NONE && tap(true, 100, 2, false) == C::NONE && !c.editing());

  // Timeout applies at release, even if a refresh did not run during the press.
  now = UINT32_MAX - 4000U;
  assert(tap(false) == C::NONE && c.editing());
  now += 9900;
  assert(tap(true) == C::NONE && !c.editing());
  assert(tap(false) == C::NONE);
  now += 9999;
  assert(c.update(now, 5, false, false, 2, false) && c.editing());
  assert(c.update(++now, 5, false, false, 2, false) && !c.editing());
  assert(tap(true) == C::CHECK);
  assert(tap(false) == C::NONE);
  c.press(true, now, false);
  assert(c.update(now, 5, true, false, 2, false) && !c.editing());
  assert(c.release(true, now + 100, false, true, 2, 2, false) == C::NONE);
  c.press(true, now + 200, true);
  assert(c.release(true, now + 3300, false, true, 2, 2, false) == C::NONE);
  assert(c.update(now + 10000, 5, false, true, 2, false));
  assert(c.update(now + 20000, 0, false, false, 2, false));
}

static void hold_preview() {
  using C = StickControls;
  C c;
  uint32_t now = 5000;
  int target = 1;  // 25% selected even though the last reading is 100%.
  bool holding = false;
  auto press = [&](bool front, unsigned duration, bool paired = true) {
    c.press(front, now, false);
    now += duration;
    return c.release(front, now, false, paired, 4, target, holding);
  };
  auto preview = [&]() {
    assert(press(false, 1000) == C::NONE && c.editing() && c.confirming_hold());
    assert(c.choice() == target);
  };

  assert(!c.update(now, 5, false, false, target, holding));
  assert(press(false, 1500) == C::NONE && !c.editing());  // Wake only.
  assert(c.update(now, 5, false, false, target, holding));
  assert(press(false, 999) == C::NONE && c.editing() && !c.confirming_hold());
  assert(press(false, 1000) == C::NONE && !c.editing());  // Cancel level picker.
  assert(press(false, 1000, false) == C::NONE && !c.editing());
  assert(press(false, 20001) == C::NONE && !c.editing());
  for (int invalid : {-1, 5, 99}) {
    target = invalid;
    assert(press(false, 1000) == C::NONE && !c.editing());
  }

  for (int level = 0; level <= 4; ++level) {
    target = level;
    for (bool enabled : {false, true}) {
      holding = enabled;
      preview();
      assert(press(true, 100) == (enabled ? C::HOLD_OFF : C::HOLD_ON));
      assert(!c.editing() && press(true, 100) == C::CHECK);
    }
  }

  for (unsigned duration : {100, 1000}) {
    preview();
    assert(press(false, duration) == C::NONE && !c.editing());
  }
  preview();
  c.press(true, now, false);
  assert(c.pair_hold_ms(now + 2000) == 0);
  now += 3000;
  assert(c.release(true, now, false, true, 4, target, holding) == C::NONE && !c.editing());
  preview();
  assert(press(true, 100, false) == C::NONE && !c.editing());
  preview();
  c.press(true, now, false);
  now += 100;
  assert(c.release(true, now, true, true, 4, target, holding) == C::NONE && !c.editing());
  preview();
  c.press(true, now, false);
  c.press(false, now + 50, false);
  now += 100;
  assert(c.release(true, now, false, true, 4, target, holding) == C::NONE && !c.editing());
  assert(c.release(false, now, false, true, 4, target, holding) == C::NONE && !c.editing());

  // A stale preview cannot undo a remote change, even between display ticks.
  for (bool change_target : {false, true}) {
    for (bool refresh : {false, true}) {
      preview();
      c.press(true, now, false);
      if (change_target)
        target = (target + 1) % 5;
      else
        holding = !holding;
      now += 100;
      if (refresh)
        assert(c.update(now, 5, false, false, target, holding) && !c.editing());
      assert(c.release(true, now, false, true, 4, target, holding) == C::NONE && !c.editing());
    }
  }

  now = UINT32_MAX - 4000U;
  preview();
  now += 9900;
  assert(c.update(now, 5, false, false, target, holding) && c.confirming_hold());
  assert(press(true, 100) == C::NONE && !c.editing());
}

int main() {
  lcd();
  cable();
  wake();
  buttons();
  hold_preview();
  std::puts("stick_controls_test: passed");
}
