#pragma once

// A complete snapshot for the ST7789. The driver renders one frame in slices,
// so the drawing function must not read sensors or advance any timers.
#if defined(USE_DISPLAY) && defined(USE_FONT) && defined(USE_ESP32)
#include <cmath>
#include <cstdio>

#include "commander_link.h"
#include "stick_controls.h"
#include "esphome/components/display/display.h"

namespace esphome::commander_link {

struct StickFrame {
  enum class Page { HOME, PICK, CONFIRM_HOLD, START, PAIR_HOLD, SEARCH, APPROVE, ACCEPTED, RETRY, OFF };
  Page page{Page::HOME};
  Feedback feedback{Feedback::NONE};
  Restore restore{Restore::INACTIVE};
  int level{-1}, sleep{-1}, target{-1};
  unsigned timer{0}, next{0};
  bool hold{false}, usb{false}, busy{false}, setting{false};

  bool operator==(const StickFrame &) const = default;

  static StickFrame capture(const CommanderLink &link, const StickControls &keys, uint32_t now,
                            float reading, int selected, bool holding, bool powered, int remaining) {
    StickFrame f;
    if (link.shutdown_active()) {
      f.page = Page::OFF;
      f.hold = holding;
      f.restore = link.restore();
      f.timer = link.shutdown_seconds();
    } else if (link.pairing()) {
      f.timer = link.approval_seconds();
      f.page = f.timer ? Page::APPROVE : link.approved_now() ? Page::ACCEPTED : Page::SEARCH;
      f.busy = link.registering();
    } else if (keys.pair_hold_ms(now) >= 450) {
      f.timer = keys.pair_hold_ms(now) / 100;
      f.page = Page::PAIR_HOLD;
    } else if (link.feedback() == Feedback::PAIR_FAILED && !keys.editing()) {
      f.page = Page::RETRY;
    } else if (!link.paired()) {
      f.page = Page::START;
    } else {
      f.feedback = link.feedback();
      f.page = keys.confirming_hold() ? Page::CONFIRM_HOLD : keys.editing() ? Page::PICK : Page::HOME;
      f.level = keys.editing() ? keys.choice() * 25 : std::isfinite(reading) ? int(reading) : -1;
      f.target = selected >= 0 && selected <= 4 ? selected * 25 : -1;
      f.busy = link.busy();
      f.setting = link.setting();
      f.hold = holding;
      f.usb = powered;
      if (!keys.editing()) {
        f.timer = keys.side_hold_ms(now) / 100;
        f.sleep = remaining <= 60 ? remaining : -1;
        if (!f.busy) f.next = link.check_seconds(now);
      }
    }
    return f;
  }

  void draw(display::Display &d, display::BaseFont *small, display::BaseFont *title,
            display::BaseFont *number) const {
    using A = display::TextAlign;
    constexpr Color bg(0x070F19), divider(0x203142), muted(0xA7BCD0), white(0xF5FAFF);
    constexpr Color mint(0x44F1BE), sky(0x56C9FF), amber(0xFFBD54), coral(0xFF7968);
    d.fill(bg);
    char str[36];
    auto label = [&](int x, int y, const char *s, Color c, A a = A::CENTER_LEFT) {
      d.print(x, y, small, c, a, s, bg);
    };
    auto heading = [&](int x, int y, const char *s, Color c) {
      d.print(x, y, title, c, A::CENTER_LEFT, s, bg);
    };
    auto header = [&](const char *name, Color c) {
      // The folded lightning mark also acts as a page colour key.
      d.filled_triangle(16, 5, 23, 5, 10, 17, c);
      d.filled_triangle(10, 17, 18, 12, 16, 17, c);
      d.filled_triangle(14, 24, 17, 13, 24, 13, c);
      label(31, 14, name, c);
    };
    auto track = [&](unsigned value, unsigned total, Color c) {
      const int width = 218 * (value < total ? value : total) / total;
      d.filled_rectangle(11, 97, 218, 4, divider);
      if (width > 0) d.filled_rectangle(11, 97, width, 4, c);
    };
    auto footer = [&](const char *s) { label(120, 119, s, muted, A::CENTER); };

    // Landscape orientation: A is beside the LCD, B is above it.
    auto point_to_a = [&](Color c) {
      d.filled_rectangle(217, 63, 12, 5, c);
      d.filled_triangle(227, 58, 236, 65, 227, 72, c);
    };

    if (page == Page::OFF) {
      const bool done = restore == Restore::VERIFIED;
      const bool pending = restore == Restore::WAITING || restore == Restore::SENT;
      const Color accent = done ? mint : pending ? amber : coral;
      header("USB REMOVED", accent);
      label(229, 14, hold ? "HOLD PAUSED" : "HOLD OFF", muted, A::CENTER_RIGHT);
      std::snprintf(str, sizeof(str), "%02u", timer);
      d.print(10, 55, number, white, A::CENTER_LEFT, str, bg);
      label(12, 83, "SEC TO OFF", muted);
      heading(101, 48, "100% regen", white);
      label(102, 74, done ? "Confirmed" : restore == Restore::WAITING ? "Connecting..." :
            restore == Restore::SENT ? "Verifying..." : restore == Restore::SKIPPED ? "Reset skipped" :
            restore == Restore::FAILED ? "Reset failed" : "Not confirmed", accent);
      track(timer, 30, accent);
      footer(pending ? "Close the S3XY app" : done ? "Reconnect USB to stay on" : "Check regen in the car");
      return;
    }

    if (page != Page::HOME && page != Page::PICK && page != Page::CONFIRM_HOLD) {
      const bool prompt = page == Page::APPROVE;
      const Color accent = prompt ? amber : page == Page::RETRY ? coral : mint;
      header("PAIRING", accent);
      if (prompt) {
        std::snprintf(str, sizeof(str), "%u s left", timer);
        label(229, 14, str, accent, A::CENTER_RIGHT);
      } else {
        label(229, 14, page == Page::ACCEPTED ? "APPROVED" : page == Page::SEARCH ? "PLEASE WAIT" :
              page == Page::RETRY ? "TRY AGAIN" : "SETUP", muted, A::CENTER_RIGHT);
      }

      // Steering wheel with the right roller highlighted only during approval.
      const Color rim(0x7890A7);
      d.filled_circle(42, 60, 29, rim);
      d.filled_circle(42, 60, 24, bg);
      d.filled_triangle(14, 53, 70, 53, 42, 69, rim);
      d.filled_triangle(31, 60, 53, 60, 42, 88, rim);
      d.filled_circle(42, 60, 9, divider);
      d.filled_circle(42, 60, 3, muted);
      d.filled_rectangle(23, 53, 5, 7, divider);
      if (prompt) {
        d.filled_circle(58, 56, 11, bg);
        d.filled_circle(58, 56, 9, amber);
      }
      d.filled_rectangle(56, 53, 5, 7, divider);
      if (prompt) {
        heading(83, 47, "Double-click", white);
        label(84, 74, "Right scroll wheel", amber);
        track(timer, 60, amber);
        footer("Press it twice now");
      } else if (page == Page::SEARCH) {
        heading(83, 47, busy ? "Connecting" : "Searching", white);
        label(84, 74, "Keep the car awake", muted);
        footer("Wait for the double-click prompt");
      } else if (page == Page::ACCEPTED) {
        heading(83, 47, "Approved", mint);
        label(84, 74, "Reading regen...", muted);
        footer("No more clicks needed");
      } else if (page == Page::PAIR_HOLD) {
        heading(83, 47, timer < 30 ? "Keep holding" : timer <= 200 ? "Release A" : "Cancelled", white);
        label(84, 69, "Pair Commander", muted);
        if (timer <= 200) point_to_a(accent);
        track(timer, 30, accent);
        footer("Park first and close the S3XY app");
      } else {
        heading(83, 47, page == Page::RETRY ? "Pairing failed" : "Pair device", white);
        label(84, 69, "Hold A for 3s", accent);
        point_to_a(accent);
        footer("Park first and close the S3XY app");
      }
      return;
    }

    const bool pick = page == Page::PICK;
    const bool confirm = page == Page::CONFIRM_HOLD;
    const bool editing = pick || confirm;
    const Color accent = confirm ? amber : pick ? sky : mint;
    header(confirm ? "HOLD" : pick ? "ADJUST" : "REGEN", accent);
    d.filled_triangle(105, 12, 112, 3, 119, 12, accent);
    d.filled_rectangle(110, 11, 5, 11, accent);
    label(125, 14, "B", accent);
    label(139, 14, confirm ? "Cancel" : pick ? "Next" : "Adjust", white);
    label(229, 14, usb ? "USB" : "BAT", muted, A::CENTER_RIGHT);
    if (level >= 0) std::snprintf(str, sizeof(str), "%d", level);
    d.print(97, 54, number, white, A::CENTER_RIGHT, level >= 0 ? str : "--", bg);
    heading(99, 64, "%", accent);

    // Four groups of five sloped bars, one group per 25% of regen.
    for (int i = 0; i < 20; ++i) {
      const int x = 11 + i * 5 + (i / 5) * 3;
      const int h = 5 + i * 2 / 3;
      const Color lit = confirm ? amber : pick ? Color(68, 140 + i * 5, 255) : Color(38, 163 + i * 4, 250 - i * 4);
      d.filled_rectangle(x, 99 - h, 4, h, i * 5 >= level ? divider : lit);
    }

    if (confirm) {
      label(182, 39, hold ? "Turn Hold off?" : "Turn Hold on?", amber, A::CENTER);
    } else if (pick) {
      label(182, 39, !hold ? "Set once" : usb ? "Set + Hold" : "Hold on USB", accent, A::CENTER);
    } else if (timer >= 3) {
      label(182, 39, timer < 10 ? "Keep holding" : timer <= 200 ? "Release B" : "Cancelled", amber, A::CENTER);
    } else if (sleep >= 0) {
      std::snprintf(str, sizeof(str), "Sleep %ds", sleep);
      label(182, 39, str, muted, A::CENTER);
    } else {
      label(182, 39, "B 1s for Hold", muted, A::CENTER);
    }
    label(editing ? 141 : 155, 65, "A", accent);
    label(210, 65, editing ? "Confirm" : "Check", white, A::CENTER_RIGHT);
    point_to_a(accent);
    if (editing) {
      label(182, 91, confirm ? "Saved level" : "B 1s to cancel", muted, A::CENTER);
    } else if (busy) {
      label(182, 91, setting ? "Updating..." : "Checking...", sky, A::CENTER);
    } else {
      std::snprintf(str, sizeof(str), "Next %u:%02u", next / 60, next % 60);
      label(182, 91, str, sky, A::CENTER);
    }

    Color status_color = accent;
    const char *status = "Last reading";
    if (confirm) {
      status = hold ? "Disable Hold" : "Enable on USB";
    } else if (pick) {
      status = "New level";
    } else if (setting) {
      std::snprintf(str, sizeof(str), "Setting %d%%...", target);
      status = str;
      status_color = sky;
    } else if (busy) {
      status = level < 0 ? "Waiting for data" : "Last reading";
      status_color = muted;
    } else if (feedback == Feedback::UNREACHABLE || feedback == Feedback::REJECTED ||
               feedback == Feedback::UNCONFIRMED || feedback == Feedback::NO_DATA) {
      status = feedback == Feedback::UNREACHABLE ? "Offline / last read" :
               feedback == Feedback::REJECTED ? "Request refused" :
               feedback == Feedback::NO_DATA ? "No reading" : "Not confirmed";
      status_color = coral;
    } else if (feedback == Feedback::PAIRED) {
      status = "Paired";
    } else if (feedback == Feedback::SET) {
      status = "Regen confirmed";
    } else if (level < 0) {
      status = "Waiting for data";
      status_color = muted;
    }
    d.filled_rectangle(10, 106, 220, 1, divider);
    d.filled_circle(14, 120, 3, status_color);
    label(24, 120, status, status_color);
    if (hold && target >= 0) {
      std::snprintf(str, sizeof(str), "HOLD %d%%", target);
      label(229, 120, usb ? str : "PAUSED", amber, A::CENTER_RIGHT);
    } else {
      label(229, 120, "HOLD OFF", muted, A::CENTER_RIGHT);
    }
  }
};

}  // namespace esphome::commander_link
#endif
