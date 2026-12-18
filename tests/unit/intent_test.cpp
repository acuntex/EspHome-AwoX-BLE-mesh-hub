#include "check.h"
#include "mesh_intent.h"

#include <initializer_list>

using esphome::awox_mesh::Action;
using esphome::awox_mesh::Command;
using esphome::awox_mesh::DestinationIntent;
using esphome::awox_mesh::Look;
using esphome::awox_mesh::ReportValues;

static ReportValues white(bool on, uint8_t brightness = 80, uint8_t temperature = 30) {
  ReportValues v;
  v.state = on;
  v.white_brightness = brightness;
  v.color_brightness = 50;
  v.temperature = temperature;
  return v;
}

static ReportValues color(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness = 50) {
  ReportValues v = white(true);
  v.color_mode = true;
  v.red = r;
  v.green = g;
  v.blue = b;
  v.color_brightness = brightness;
  return v;
}

static Command power(bool on) {
  Command c;
  c.has_power = true;
  c.power = on;
  return c;
}

static Command brightness(uint8_t value) {
  Command c = power(true);
  c.has_brightness = true;
  c.brightness = value;
  return c;
}

static Command to_color(uint8_t r, uint8_t g, uint8_t b) {
  Command c = power(true);
  c.has_look = true;
  c.look.kind = Look::COLOR;
  c.look.red = r;
  c.look.green = g;
  c.look.blue = b;
  return c;
}

// A panel that reported "on" at time 100
static DestinationIntent lit() {
  DestinationIntent d;
  d.report(white(true), 100);
  return d;
}

static void test_shown_at_once_and_confirmed() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  CHECK(!d.shown().power);
  CHECK(d.next(1000) == Action::SEND_POWER);
  d.sent(Action::SEND_POWER, 1000);
  CHECK(d.next(1100) == Action::NONE);
  d.report(white(false), 1300);
  CHECK(!d.has_open_wishes());
  CHECK(d.next(9000) == Action::NONE);
}

static void test_silence_resends_then_falls_back() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.sent(Action::SEND_POWER, 1000);
  d.tick(3999, true);
  CHECK(d.next(3999) == Action::NONE);
  CHECK(d.next(4000) == Action::SEND_POWER);
  d.sent(Action::SEND_POWER, 4000);
  d.tick(6000, true);
  CHECK(!d.has_open_wishes());
  CHECK(d.shown().power);
  // asks once what is true now
  CHECK(d.next(6000) == Action::REQUEST_STATUS);
  d.sent(Action::REQUEST_STATUS, 6000);
  CHECK(d.next(20000) == Action::NONE);
}

static void test_newest_command_wins() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.sent(Action::SEND_POWER, 1000);
  d.command(power(true), 1100);
  CHECK(d.shown().power);
  CHECK(d.next(1100) == Action::SEND_POWER);
  d.sent(Action::SEND_POWER, 1100);
  // the late report of the first command is not someone else
  d.report(white(false), 1200);
  CHECK(d.has_open_wishes());
  d.report(white(true), 1300);
  CHECK(!d.has_open_wishes());
}

// A report from before the packet left says nothing about it
static void test_report_before_send_does_not_close() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.report(white(true), 1000);
  CHECK(d.has_open_wishes());
  CHECK(d.next(1000) == Action::SEND_POWER);
}

static void test_old_value_asks_then_gives_up() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.sent(Action::SEND_POWER, 1000);
  d.report(white(true), 1200);
  CHECK(d.next(1200) == Action::REQUEST_STATUS);
  // a second copy before the request left does not count
  d.report(white(true), 1250);
  CHECK(d.has_open_wishes());
  d.sent(Action::REQUEST_STATUS, 1300);
  d.report(white(true), 1500);
  CHECK(!d.has_open_wishes());
  CHECK(d.shown().power);
}

static void test_remote_choosing_something_else_ends_all_wishes() {
  DestinationIntent d = lit();
  d.command(brightness(20), 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  d.report(white(true, 55), 1200);
  CHECK(!d.has_open_wishes());
  CHECK(d.shown().brightness == 55);
  CHECK(d.next(9000) == Action::NONE);
}

static void test_remote_changing_a_field_without_wish_ends_all_wishes() {
  DestinationIntent d = lit();
  d.command(brightness(20), 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  d.report(white(false, 80), 1200);
  CHECK(!d.has_open_wishes());
  CHECK(!d.shown().power);
}

static void test_remote_before_send_ends_the_wish() {
  DestinationIntent d = lit();
  d.command(brightness(20), 1000);
  d.report(white(true, 55), 1000);
  CHECK(!d.has_open_wishes());
}

// A color command also switches the panel on and moves the other brightness
static void test_side_effects_are_not_someone_else() {
  DestinationIntent d;
  d.report(white(false), 100);
  d.command(to_color(255, 0, 0), 1000);
  CHECK(d.next(1000) == Action::SEND_LOOK);
  d.sent(Action::SEND_LOOK, 1000);
  // no separate power packet: the color packet switches on
  CHECK(d.next(1000) == Action::NONE);
  d.report(color(255, 0, 0, 63), 1300);
  CHECK(!d.has_open_wishes());
}

static void test_intermediate_report_of_own_commands() {
  DestinationIntent d = lit();
  d.command(brightness(20), 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  d.command(brightness(40), 1100);
  d.sent(Action::SEND_BRIGHTNESS, 1100);
  d.report(white(true, 20), 1300);
  CHECK(d.has_open_wishes());
  CHECK(d.shown().brightness == 40);
  d.report(white(true, 40), 1500);
  CHECK(!d.has_open_wishes());
}

static void test_off_drops_the_other_wishes() {
  DestinationIntent d = lit();
  d.command(to_color(1, 2, 3), 1000);
  d.command(power(false), 1010);
  CHECK(d.next(1010) == Action::SEND_POWER);
  d.sent(Action::SEND_POWER, 1010);
  d.report(white(false), 1200);
  CHECK(!d.has_open_wishes());
}

static void test_after_a_link_gap_ask_first() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.link_lost();
  CHECK(d.next(1500) == Action::REQUEST_STATUS);
  d.sent(Action::REQUEST_STATUS, 1500);
  CHECK(d.next(1600) == Action::NONE);
  d.report(white(true), 1700);  // still the old state: send
  CHECK(d.next(1700) == Action::SEND_POWER);
}

static void test_after_a_link_gap_without_answer_nothing_is_sent() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.link_lost();
  d.sent(Action::REQUEST_STATUS, 1500);
  for (uint32_t t = 1600; t < 6000; t += 100) {
    d.tick(t, true);
    CHECK(d.next(t) != Action::SEND_POWER);
  }
  d.tick(6100, true);
  CHECK(!d.has_open_wishes());
}

static void test_waiting_for_a_turn_does_not_use_up_the_window() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.tick(1000, true);
  d.tick(9000, true);  // other destinations were served meanwhile
  CHECK(d.has_open_wishes());
  CHECK(d.next(9000) == Action::SEND_POWER);
}

static void test_waiting_without_link_uses_up_the_window() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.tick(1000, false);
  d.tick(6001, false);
  CHECK(!d.has_open_wishes());
}

static void test_never_reported() {
  DestinationIntent d;
  d.command(power(true), 1000);
  CHECK(d.shown().power);
  CHECK(d.next(1000) == Action::SEND_POWER);
  d.sent(Action::SEND_POWER, 1000);
  d.tick(6100, true);
  CHECK(!d.shown().power);
}

// The brightness of an effect is sent once, no report can confirm it
static void test_effect_with_brightness() {
  DestinationIntent d = lit();
  Command c = brightness(20);
  c.has_look = true;
  c.look.kind = Look::CANDLE;
  d.command(c, 1000);
  CHECK(d.next(1000) == Action::SEND_LOOK);
  d.sent(Action::SEND_LOOK, 1000);
  CHECK(d.next(1000) == Action::SEND_BRIGHTNESS);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  ReportValues v = white(true, 20);
  v.candle_mode = true;
  d.report(v, 1300);
  CHECK(!d.has_open_wishes());
  CHECK(d.shown().look.kind == Look::CANDLE);
}

static void test_time_may_wrap() {
  DestinationIntent d;
  d.report(white(true), 0xFFFFF000u);
  d.command(power(false), 0xFFFFFF00u);
  d.sent(Action::SEND_POWER, 0xFFFFFF00u);
  CHECK(d.next(0x00000100u) == Action::NONE);
  d.tick(0x00000100u, true);
  CHECK(d.has_open_wishes());
  CHECK(d.next(0x00000C00u) == Action::SEND_POWER);
  d.tick(0x00001400u, true);
  CHECK(!d.has_open_wishes());
}

// What a real light sends: power, the unchanged look and the brightness
static Command light_command(uint8_t value, uint8_t temperature = 30) {
  Command c = brightness(value);
  c.has_look = true;
  c.look.kind = Look::WHITE;
  c.look.temperature = temperature;
  return c;
}

static void test_remote_wins_although_the_command_repeats_the_look() {
  DestinationIntent d = lit();
  d.command(light_command(20), 1000);
  CHECK(d.report(white(true, 55), 1100));
  CHECK(!d.has_open_wishes());
  CHECK(d.next(9000) == Action::NONE);

  DestinationIntent e = lit();
  e.command(light_command(20), 1000);
  e.sent(Action::SEND_LOOK, 1000);
  CHECK(e.report(white(true, 55), 1100));
  CHECK(!e.has_open_wishes());
}

static void test_gap_report_with_the_wanted_value_forgets_the_history() {
  DestinationIntent d = lit();
  d.command(light_command(20), 1000);
  d.link_lost();
  d.report(white(true, 20), 1500);
  CHECK(!d.has_open_wishes());
  d.command(brightness(40), 60000);
  d.report(white(true, 55), 60100);
  CHECK(!d.has_open_wishes());
}

static void test_gap_report_with_a_change_drops() {
  DestinationIntent d = lit();
  d.command(brightness(20), 1000);
  d.link_lost();
  CHECK(d.report(white(true, 55), 1500));
  CHECK(!d.has_open_wishes());
}

// The color applied and moved the linked brightness, the brightness was not sent yet
static void test_gap_after_a_partly_sent_command() {
  DestinationIntent d = lit();
  Command c = to_color(255, 0, 0);
  c.has_brightness = true;
  c.brightness = 20;
  d.command(c, 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.link_lost();
  CHECK(!d.report(color(255, 0, 0, 63), 1500));
  CHECK(d.next(1500) == Action::SEND_BRIGHTNESS);

  DestinationIntent e = lit();
  Command candle = brightness(20);
  candle.has_look = true;
  candle.look.kind = Look::CANDLE;
  e.command(candle, 1000);
  e.sent(Action::SEND_LOOK, 1000);
  e.link_lost();
  ReportValues v = white(true, 79);
  v.candle_mode = true;
  CHECK(!e.report(v, 1500));
  CHECK(e.next(1500) == Action::SEND_BRIGHTNESS);
}

static void test_late_report_in_a_long_slider_move() {
  DestinationIntent d;
  d.report(white(true, 80, 100), 100);
  uint32_t t = 1000;
  for (uint8_t step = 1; step <= 14; step++, t += 200) {
    d.command(light_command(80, step), t);
    d.sent(Action::SEND_LOOK, t);
  }
  CHECK(!d.report(white(true, 80, 1), t));
  CHECK(d.has_open_wishes());
  CHECK(d.shown().look.temperature == 14);
}

// Waiting for the turn to ask after a gap does not use up the window
static void test_window_while_waiting_to_ask_after_a_gap() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.link_lost();
  d.tick(1000, false);
  d.tick(3000, true);
  d.tick(7000, true);
  CHECK(d.has_open_wishes());
  CHECK(d.next(7000) == Action::REQUEST_STATUS);
}

static void test_lost_status_answer_never_resends_against_an_old_report() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.sent(Action::SEND_POWER, 1000);
  d.report(white(true), 1200);
  d.sent(Action::REQUEST_STATUS, 1300);
  CHECK(d.next(4000) == Action::NONE);
  CHECK(d.next(4300) == Action::REQUEST_STATUS);
  d.sent(Action::REQUEST_STATUS, 4300);
  CHECK(d.next(5000) == Action::NONE);
}

static void test_wished_look_shows_a_third_value() {
  DestinationIntent d = lit();
  d.command(to_color(255, 0, 0), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  CHECK(d.report(color(0, 255, 0), 1300));
  CHECK(!d.has_open_wishes());
}

static void test_a_new_kind_of_look_drops_the_brightness_wish() {
  DestinationIntent d = lit();
  d.command(brightness(20), 1000);
  d.command(to_color(1, 2, 3), 1010);
  CHECK(d.next(1010) == Action::SEND_LOOK);
  d.sent(Action::SEND_LOOK, 1010);
  CHECK(d.next(1010) == Action::NONE);
}

static void test_leaving_an_effect() {
  ReportValues v = white(true);
  v.candle_mode = true;
  DestinationIntent d;
  d.report(v, 100);
  d.command(light_command(60), 1000);
  CHECK(d.next(1000) == Action::SEND_LOOK);
  d.sent(Action::SEND_LOOK, 1000);
  CHECK(d.next(1000) == Action::SEND_BRIGHTNESS);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  CHECK(!d.report(white(true, 60), 1300));
  CHECK(!d.has_open_wishes());
}

static void test_first_send_or_again() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  CHECK(d.first_send(Action::SEND_POWER));
  d.sent(Action::SEND_POWER, 1000);
  CHECK(!d.first_send(Action::SEND_POWER));
  CHECK(!d.first_send(Action::REQUEST_STATUS));
}

static void test_drop() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.drop();
  CHECK(!d.has_open_wishes());
  CHECK(d.next(1000) == Action::NONE);
}

// Off was true before the command, "on" is confirmed since: a later "off" is a person
static void test_remote_off_after_a_confirmed_switch_on() {
  for (const bool gap : {false, true}) {
    DestinationIntent d;
    d.report(white(false), 100);
    d.command(light_command(20, 60), 1000);
    d.sent(Action::SEND_LOOK, 1000);
    CHECK(!d.report(white(true, 80, 60), 1200));
    if (gap)
      d.link_lost();
    CHECK(d.report(white(false, 80, 60), 1400));
    CHECK(d.next(1400) == Action::NONE);
    CHECK(d.next(9000) == Action::NONE);
  }
}

static void test_still_off_blocks_the_remaining_packets() {
  DestinationIntent d;
  d.report(white(false), 100);
  d.command(light_command(20, 60), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.report(white(false), 1200);
  CHECK(d.next(1200) == Action::REQUEST_STATUS);
  d.sent(Action::REQUEST_STATUS, 1300);
  CHECK(d.next(1400) == Action::NONE);
  d.report(white(false), 1500);
  CHECK(!d.has_open_wishes());
  CHECK(d.next(1500) == Action::NONE);
}

static void test_blocked_wishes_still_end() {
  DestinationIntent d;
  d.report(white(false), 100);
  d.command(light_command(20, 60), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.report(white(false), 1200);
  for (uint32_t t = 1300; t <= 7000; t += 100)
    d.tick(t, true);
  CHECK(!d.has_open_wishes());
}

static void test_remote_dim_between_look_and_brightness() {
  DestinationIntent d = lit();
  d.command(light_command(20, 60), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  CHECK(!d.report(white(true, 80, 60), 1200));
  CHECK(d.report(white(true, 110, 60), 1300));
  CHECK(d.next(1300) == Action::NONE);
}

static void test_remote_returns_to_the_old_look() {
  DestinationIntent d = lit();
  d.command(light_command(20, 60), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  CHECK(!d.report(white(true, 80, 60), 1200));
  CHECK(d.report(white(true, 80, 30), 1300));
  CHECK(d.next(1300) == Action::NONE);
}

// Whatever happened before: once someone else was detected, nothing is sent until the next command
static void test_nothing_is_sent_after_someone_else() {
  uint32_t seed = 1;
  auto random = [&seed](uint32_t n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % n;
  };
  for (int run = 0; run < 3000; run++) {
    DestinationIntent d = lit();
    uint32_t t = 1000;
    bool given_up = false;
    for (int step = 0; step < 40; step++, t += random(900)) {
      d.tick(t, true);
      const uint32_t what = random(6);
      if (what == 0) {
        d.command(light_command(1 + random(3), 30 + random(3)), t);
        given_up = false;
      } else if (what == 1) {
        if (d.report(white(random(2), 1 + random(3), 30 + random(3)), t))
          given_up = true;
      } else if (what == 2) {
        d.link_lost();
      }
      const Action action = d.next(t);
      if (given_up)
        CHECK(action == Action::NONE || action == Action::REQUEST_STATUS);
      if (action != Action::NONE)
        d.sent(action, t);
    }
    // every wish ends once nothing can be sent any more
    for (int i = 0; i < 100; i++, t += 100)
      d.tick(t, false);
    CHECK(!d.has_open_wishes());
  }
}

// A report caused by the hub's earlier packet changes something, that is not "no change"
static void test_slider_while_own_reports_are_still_arriving() {
  DestinationIntent d;
  d.report(white(false, 40, 30), 100);
  d.command(light_command(20, 30), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  d.command(light_command(40, 60), 1500);
  d.sent(Action::SEND_LOOK, 1500);
  CHECK(!d.report(white(true, 40, 30), 1600));
  CHECK(!d.report(white(true, 20, 30), 1900));
  CHECK(d.next(1900) == Action::SEND_BRIGHTNESS);
  CHECK(d.shown().brightness == 40);
}

// A field a report does not change says nothing about what is still on its way
static void test_quick_off_and_on() {
  DestinationIntent d;
  d.report(white(true, 80, 30), 100);
  d.command(light_command(80, 60), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  d.command(power(false), 1400);
  d.sent(Action::SEND_POWER, 1440);
  d.command(light_command(40, 60), 1600);
  d.sent(Action::SEND_LOOK, 1620);
  CHECK(!d.report(white(true, 80, 60), 1700));
  CHECK(!d.report(white(false, 80, 60), 2000));
  CHECK(d.has_open_wishes());
  CHECK(d.shown().brightness == 40);
}

// White and color brightness are separate values, a report of the one says nothing about the other
static void test_brightness_of_the_other_look_confirms_nothing() {
  DestinationIntent d = lit();
  d.command(light_command(60, 30), 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  Command red = to_color(255, 0, 0);
  red.has_brightness = true;
  red.brightness = 60;
  d.command(red, 1500);
  d.sent(Action::SEND_LOOK, 1500);
  d.sent(Action::SEND_BRIGHTNESS, 1500);
  CHECK(!d.report(white(true, 60, 30), 1600));
  CHECK(!d.report(color(255, 0, 0, 50), 1800));
  CHECK(d.has_open_wishes());
  CHECK(d.shown().brightness == 60);
  CHECK(!d.report(color(255, 0, 0, 60), 2000));
  CHECK(!d.has_open_wishes());
}

// A late report from an earlier effect closed the look: the effect arrives, its brightness must not be sent again
static void test_no_brightness_resend_over_an_effect_that_arrived_late() {
  DestinationIntent d = lit();
  Command candle = brightness(20);
  candle.has_look = true;
  candle.look.kind = Look::CANDLE;
  d.command(candle, 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  ReportValues v = white(true, 20);
  v.candle_mode = true;
  d.report(v, 1100);
  CHECK(!d.has_open_wishes());
  v.white_brightness = 70;  // a remote dim during the effect
  d.report(v, 2000);
  CHECK(d.next(9000) == Action::NONE);
}

// A new temperature does not bring its own brightness, so a changed one is a person
static void test_remote_dim_hidden_behind_an_own_temperature() {
  DestinationIntent d = lit();
  d.command(light_command(80, 60), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  d.link_lost();
  CHECK(d.report(white(true, 110, 60), 1500));
  CHECK(d.next(9000) == Action::NONE);
}

static Command red_dimmed(uint8_t value) {
  Command c = to_color(255, 0, 0);
  c.has_brightness = true;
  c.brightness = value;
  return c;
}

// The look is lost in a gap: it goes again before the brightness that belongs to it
static void test_look_before_its_brightness_after_a_gap() {
  DestinationIntent d = lit();
  d.command(red_dimmed(90), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.link_lost();
  d.sent(Action::REQUEST_STATUS, 4000);
  CHECK(!d.report(white(true), 4200));
  CHECK(d.next(4200) == Action::SEND_LOOK);
}

// The window of the look is over: its brightness must not go to the old look
static void test_brightness_ends_with_its_look() {
  for (const bool gap : {false, true}) {
    DestinationIntent d = lit();
    d.command(red_dimmed(90), 1000);
    d.sent(Action::SEND_LOOK, 1000);
    if (gap) {
      d.link_lost();
      d.sent(Action::REQUEST_STATUS, 4000);
      d.report(white(true), 4200);
      d.sent(Action::SEND_LOOK, 4300);  // sent again, and lost again
    }
    for (uint32_t t = 4300; t <= 12000; t += 100)
      d.tick(t, true);
    CHECK(!d.has_open_wishes());
    CHECK(d.shown().look.kind == Look::WHITE);
    CHECK(d.shown().brightness == 80);
  }
}

// Dimming: the command repeats the look. A lost brightness packet is sent again, the hub does not first ask about
// the look and then take the answer as "the brightness was ignored".
static void test_lost_brightness_of_a_light_command_is_sent_again() {
  for (const uint32_t gap : {180u, 360u, 2340u}) {
    DestinationIntent d = lit();
    d.command(light_command(20), 1000);
    d.sent(Action::SEND_LOOK, 1000);
    uint32_t t = 1000;
    for (; t < 1000 + gap; t += 90)
      d.tick(t, true);
    d.sent(Action::SEND_BRIGHTNESS, t);  // lost
    const uint32_t lost_at = t;
    int resent = 0;
    uint32_t reply_at = 0;
    for (; t < lost_at + 4000 && d.has_open_wishes(); t += 90) {
      d.tick(t, true);
      if (reply_at != 0 && t >= reply_at) {
        reply_at = 0;
        d.report(white(true, 80), t);  // nothing changed on the panel
      }
      const Action action = d.next(t);
      if (action == Action::NONE)
        continue;
      d.sent(action, t);
      if (action == Action::REQUEST_STATUS && resent == 0)
        reply_at = t + 150;
      if (action == Action::SEND_BRIGHTNESS) {
        resent++;
        d.report(white(true, 20), t + 100);
      }
    }
    CHECK(resent == 1);
    CHECK(!d.has_open_wishes());
    CHECK(d.shown().brightness == 20);
  }
}

// Measured: a brightness packet of the other kind switches the panel to that kind, with the color stored there
static void test_brightness_alone_switches_the_look() {
  DestinationIntent d = lit();
  Command c = red_dimmed(33);
  d.command(c, 1000);
  d.sent(Action::SEND_LOOK, 1000);  // lost
  d.sent(Action::SEND_BRIGHTNESS, 1180);
  CHECK(!d.report(color(255, 255, 2, 33), 1400));  // color mode, still the old color
  CHECK(d.has_open_wishes());
  CHECK(d.next(1400) == Action::NONE);
  CHECK(d.next(4100) == Action::SEND_LOOK);
}

static void test_a_new_command_is_not_held_back_by_an_ignored_one() {
  DestinationIntent d = lit();
  d.command(to_color(255, 0, 0), 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.report(white(true), 1500);  // no change: the color is doubted
  d.command(brightness(20), 1600);
  CHECK(d.next(1600) == Action::SEND_BRIGHTNESS);
  // The ignored color is given up, the brightness goes to what the panel shows
  CHECK(d.shown().look.kind == Look::WHITE);
  CHECK(!d.brightness_is_color());
}

static void test_overlay_keeps_the_brightness_values_apart() {
  DestinationIntent d = lit();
  CHECK(d.overlay(white(true)).white_brightness == 80);
  Command c = to_color(255, 0, 0);
  c.has_brightness = true;
  c.brightness = 20;
  d.command(c, 1000);
  const ReportValues v = d.overlay(white(true));
  CHECK(v.color_mode && v.red == 255 && v.color_brightness == 20);
  CHECK(v.white_brightness == 80 && v.temperature == 30);
}

static void test_overlay_of_off_and_effects() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  CHECK(!d.overlay(white(true)).state);

  DestinationIntent dark;
  dark.report(white(false), 100);
  Command c = power(true);
  c.has_look = true;
  c.look.kind = Look::CANDLE;
  dark.command(c, 1000);
  const ReportValues v = dark.overlay(white(false));
  CHECK(v.state && v.candle_mode && !v.sequence_mode && !v.color_mode);
}

static void test_a_group_wish_leaves_once() {
  esphome::awox_mesh::IntentSettings settings;
  settings.once = true;
  DestinationIntent d(settings);
  d.link_lost();
  Command c = to_color(1, 2, 3);
  c.has_brightness = true;
  c.brightness = 20;
  d.command(c, 1000);
  CHECK(d.next(1000) == Action::SEND_LOOK);
  d.sent(Action::SEND_LOOK, 1000);
  CHECK(d.next(1200) == Action::SEND_BRIGHTNESS);
  d.sent(Action::SEND_BRIGHTNESS, 1200);
  CHECK(!d.has_open_wishes());
  CHECK(d.next(60000) == Action::NONE);
  // One that never left expires without a question
  d.command(power(false), 70000);
  d.tick(70000, false);
  d.tick(80000, false);
  CHECK(!d.has_open_wishes());
  CHECK(d.next(80000) == Action::NONE);
}

// Fault: the slider jumped back to the old value as soon as the one brightness packet had left
static void test_a_brightness_under_an_effect_stays_shown() {
  ReportValues candle = white(true);
  candle.candle_mode = true;
  DestinationIntent d;
  d.report(candle, 100);
  d.command(brightness(30), 1000);
  CHECK(d.next(1000) == Action::SEND_BRIGHTNESS);
  d.sent(Action::SEND_BRIGHTNESS, 1000);
  CHECK(d.shown().brightness == 30);
  // Neither sent again nor asked about
  d.tick(4500, true);
  CHECK(d.next(4500) == Action::NONE);
  CHECK(d.shown().brightness == 30);
  ReportValues dimmed = candle;
  dimmed.white_brightness = 30;
  d.report(dimmed, 4600);
  CHECK(!d.has_open_wishes() && d.shown().brightness == 30);

  // Without a report it ends with the window
  d.command(brightness(60), 10000);
  d.sent(Action::SEND_BRIGHTNESS, 10000);
  d.tick(16000, true);
  CHECK(!d.has_open_wishes() && d.shown().brightness == 30);
}

// Seen on the device: switching on with the color and brightness it already has was only asked about after silence,
// so a lost packet would never have been sent again
static void test_a_lost_switch_on_is_sent_again() {
  DestinationIntent d;
  d.report(white(false), 100);
  Command c = brightness(80);
  c.has_look = true;
  c.look.kind = Look::WHITE;
  c.look.temperature = 30;
  d.command(c, 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1180);
  d.tick(4300, true);
  CHECK(d.next(4300) == Action::SEND_POWER);
}

// The priority of a remote: a report that still says off after the sends ends it, nothing is switched on again
static void test_an_off_report_after_switching_on_is_not_overruled() {
  DestinationIntent d;
  d.report(white(false), 100);
  Command c = brightness(80);
  c.has_look = true;
  c.look.kind = Look::WHITE;
  c.look.temperature = 30;
  d.command(c, 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1180);
  d.report(white(false), 2260);
  for (uint32_t now = 2300; now < 8000; now += 180) {
    d.tick(now, true);
    const Action action = d.next(now);
    CHECK(action == Action::NONE || action == Action::REQUEST_STATUS);
    d.sent(action, now);
  }
}

// Measured: a panel reports after every command, also one that changes nothing, about when the next packet leaves
static DestinationIntent dimming_with_the_same_look() {
  DestinationIntent d = lit();
  Command c = brightness(20);
  c.has_look = true;
  c.look.kind = Look::WHITE;
  c.look.temperature = 30;
  d.command(c, 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1200);
  // The report of the look, late
  d.report(white(true), 1250);
  return d;
}

static void test_a_late_report_of_the_packet_before_is_no_verdict() {
  DestinationIntent d = dimming_with_the_same_look();
  d.tick(4300, true);
  // Silence after that: the brightness was lost and goes again
  CHECK(d.next(4300) == Action::SEND_BRIGHTNESS);
}

static void test_the_report_of_the_last_packet_without_a_change_is_one() {
  DestinationIntent d = dimming_with_the_same_look();
  d.report(white(true), 1400);
  CHECK(d.next(1400) == Action::REQUEST_STATUS);
}

static void test_a_lost_report_does_not_hide_a_later_verdict() {
  DestinationIntent d = dimming_with_the_same_look();
  d.tick(4300, true);
  d.sent(Action::SEND_BRIGHTNESS, 4300);
  // The report of the first brightness packet never came, that is long enough ago
  d.report(white(true), 4500);
  CHECK(d.next(4500) == Action::REQUEST_STATUS);
}

// Reports only say that a color loop runs, not which one
static void test_a_color_loop_variant_is_confirmed_by_the_loop_flag() {
  DestinationIntent d = lit();
  Command c = power(true);
  c.has_look = true;
  c.look.kind = Look::COLOR_LOOP;
  c.look.preset = 3;
  d.command(c, 1000);
  CHECK(d.shown().look.preset == 3);
  d.sent(Action::SEND_LOOK, 1000);
  ReportValues loop = white(true);
  loop.sequence_mode = true;
  CHECK(!d.report(loop, 1200));
  CHECK(!d.has_open_wishes());
  // Another variant while the loop runs is sent, and not taken as done by what is already reported
  c.look.preset = 5;
  d.command(c, 2000);
  CHECK(d.next(2000) == Action::SEND_LOOK && d.shown().look.preset == 5);
}

// Fault: the new variant was assumed for reports before its packet had left, which looked like someone else
static void test_a_report_before_the_variant_leaves() {
  ReportValues loop = white(true);
  loop.sequence_mode = true;
  DestinationIntent d = lit();
  Command c = power(true);
  c.has_look = true;
  c.look.kind = Look::COLOR_LOOP;
  c.look.preset = 3;
  d.command(c, 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.report(loop, 1200);
  c.look.preset = 5;
  d.command(c, 2000);
  CHECK(!d.report(loop, 2100));
  CHECK(d.next(2100) == Action::SEND_LOOK);
  // Also not after a link gap, and the loop flag does not stand for the new variant there
  d.link_lost();
  d.tick(2200, true);
  CHECK(!d.report(loop, 2300));
  CHECK(d.next(2300) == Action::SEND_LOOK);
}

// Fault: after a disco the first report showed a rainbow color, which counted as someone else and dropped the restore
static void test_a_restore_is_not_given_up_for_left_over_colors() {
  DestinationIntent d = lit();
  d.link_lost();
  d.restore(brightness(80), 10000);
  CHECK(d.next(10000) == Action::REQUEST_STATUS);
  d.sent(Action::REQUEST_STATUS, 10000);
  CHECK(!d.report(color(255, 128, 0), 10200));
  CHECK(d.has_open_wishes() && d.next(10200) == Action::SEND_BRIGHTNESS);
  d.sent(Action::SEND_BRIGHTNESS, 10200);
  // A color still arriving right after the packet
  CHECK(!d.report(color(0, 255, 0), 10600));
  CHECK(d.has_open_wishes());
  // Later the usual rules count again
  CHECK(d.report(color(0, 0, 255), 16000));
}

// Fault (measured 2026-12-05): a copy of a show color arrived 3 s after the last restore packet, the restore was given up
static void test_a_late_color_does_not_stop_a_restore() {
  DestinationIntent d = lit();
  Command c = brightness(80);
  c.has_look = true;
  c.look.kind = Look::WHITE;
  c.look.temperature = 30;
  d.restore(c, 10000);
  d.sent(Action::SEND_LOOK, 10000);
  d.sent(Action::SEND_BRIGHTNESS, 10200);
  CHECK(!d.report(color(0, 255, 63), 13400));
  CHECK(d.has_open_wishes());
  // The truth is asked for before anything is sent again
  CHECK(d.next(16000) == Action::REQUEST_STATUS);
  d.sent(Action::REQUEST_STATUS, 16000);
  d.report(white(true), 16200);
  CHECK(d.next(16300) != Action::SEND_LOOK);
}

// A remote used shortly after a restore keeps priority
static DestinationIntent restoring_white() {
  DestinationIntent d = lit();
  Command c = brightness(80);
  c.has_look = true;
  c.look.kind = Look::WHITE;
  c.look.temperature = 30;
  d.restore(c, 10000);
  d.sent(Action::SEND_LOOK, 10000);
  d.sent(Action::SEND_BRIGHTNESS, 10200);
  return d;
}

static void test_a_remote_switching_off_stops_a_restore_at_once() {
  DestinationIntent d = restoring_white();
  ReportValues off = color(0, 255, 63);
  off.state = false;
  CHECK(d.report(off, 11700));
  CHECK(!d.has_open_wishes());
}

// A late copy may come twice before the question has left
static void test_a_second_late_color_before_the_question_is_tolerated() {
  DestinationIntent d = restoring_white();
  CHECK(!d.report(color(0, 255, 63), 13000));
  CHECK(!d.report(color(255, 0, 99), 13100));
  CHECK(d.has_open_wishes());
}

// A report of the wanted color with the old brightness is the restore's own, the one allowance stays
static void test_the_restores_own_color_does_not_use_up_the_allowance() {
  DestinationIntent d = lit();
  Command c = brightness(80);
  c.has_look = true;
  c.look = to_color(10, 20, 30).look;
  d.restore(c, 10000);
  d.sent(Action::SEND_LOOK, 10000);
  d.sent(Action::SEND_BRIGHTNESS, 10200);
  CHECK(!d.report(color(10, 20, 30, 50), 11700));
  CHECK(!d.report(color(0, 255, 63, 50), 13400));
  CHECK(d.has_open_wishes());
}

static void test_a_remote_color_wins_after_one_look() {
  DestinationIntent d = restoring_white();
  CHECK(!d.report(color(255, 0, 0), 11700));
  CHECK(d.next(13300) == Action::REQUEST_STATUS);  // nothing is sent over it
  d.sent(Action::REQUEST_STATUS, 13300);
  CHECK(d.report(color(255, 0, 0), 13500));
  CHECK(!d.has_open_wishes());
}

static void test_the_restore_is_confirmed_as_usual() {
  DestinationIntent d;
  d.report(color(255, 0, 0), 100);
  Command c = brightness(80);
  c.has_look = true;
  c.look.kind = Look::WHITE;
  c.look.temperature = 30;
  d.restore(c, 1000);
  d.sent(Action::SEND_LOOK, 1000);
  d.sent(Action::SEND_BRIGHTNESS, 1200);
  d.report(white(true), 1400);
  CHECK(!d.has_open_wishes());
}

// The priority of a remote: a brightness packet that switched the look would show its own brightness
static void test_a_remote_switching_to_color_is_not_the_own_brightness_packet() {
  DestinationIntent d = lit();
  Command c = brightness(31);
  c.has_brightness_look = true;
  c.brightness_look = Look::COLOR;
  d.command(c, 1000);
  CHECK(d.next(1000) == Action::SEND_BRIGHTNESS);
  d.sent(Action::SEND_BRIGHTNESS, 1000);  // lost
  CHECK(d.report(color(10, 20, 30, 68), 2040));
  CHECK(!d.has_open_wishes());
  for (uint32_t now = 2100; now < 9000; now += 180) {
    d.tick(now, true);
    CHECK(d.next(now) == Action::NONE);
  }
  // The own packet, with the color stored in the panel, is still no one else
  DestinationIntent own = lit();
  own.command(c, 1000);
  own.sent(Action::SEND_BRIGHTNESS, 1000);
  CHECK(!own.report(color(10, 20, 30, 31), 1200));
  CHECK(!own.has_open_wishes());
}

// A lost "off" must not explain a later one: once a packet sent after it has shown up, it is not coming any more
static void test_a_lost_off_does_not_hide_a_remote_switching_off() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.sent(Action::SEND_POWER, 1000);  // lost
  d.command(red_dimmed(33), 1600);
  d.sent(Action::SEND_LOOK, 1620);
  d.sent(Action::SEND_BRIGHTNESS, 1800);  // lost
  CHECK(!d.report(color(255, 0, 0, 50), 1820));
  CHECK(d.has_open_wishes());
  ReportValues off = color(255, 0, 0, 50);
  off.state = false;
  CHECK(d.report(off, 2500));
  CHECK(!d.has_open_wishes());
  for (uint32_t now = 2600; now < 9000; now += 180) {
    d.tick(now, true);
    CHECK(d.next(now) == Action::NONE);
  }
}

// Not too eager: the own "off" that is only late keeps its explanation, nothing sent after it has shown up yet
static void test_a_late_own_off_is_still_explained() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.sent(Action::SEND_POWER, 1000);
  d.command(red_dimmed(33), 1600);
  d.sent(Action::SEND_LOOK, 1620);
  ReportValues off = white(false);
  CHECK(!d.report(off, 1700));
  CHECK(d.has_open_wishes());
}

// The price of that: an own "off" that gets to the panel after a packet sent later is taken for someone else's.
// The panel is off then, and stays off, instead of being switched on by a resend.
static void test_an_own_off_that_arrives_out_of_order_ends_the_command() {
  DestinationIntent d = lit();
  d.command(power(false), 1000);
  d.sent(Action::SEND_POWER, 1000);
  d.command(red_dimmed(33), 1600);
  d.sent(Action::SEND_LOOK, 1620);
  CHECK(!d.report(color(255, 0, 0, 50), 1800));
  ReportValues off = color(255, 0, 0, 50);
  off.state = false;
  CHECK(d.report(off, 1900));
  CHECK(!d.has_open_wishes());
  CHECK(d.next(1900) == Action::NONE);
}

// The packet numbers wrap: the order is kept across that
static void test_the_order_of_packets_survives_a_wrap() {
  DestinationIntent d = lit();
  uint32_t now = 1000;
  // Packets up to shortly before the counter wraps, each confirmed
  for (int i = 0; i < 65530; i++) {
    const bool on = i % 2 == 1;
    d.command(power(on), now);
    d.sent(Action::SEND_POWER, now);
    d.report(white(on), now + 100);
    now += 200;
  }
  CHECK(d.shown().power && !d.has_open_wishes());
  d.report(color(255, 0, 0, 50), now);
  now += 200;
  d.command(power(false), now);
  d.sent(Action::SEND_POWER, now);  // lost, shortly before the wrap
  // A slider, the wrap happens in it
  for (int i = 0; i < 20; i++) {
    d.command(brightness(static_cast<uint8_t>(20 + i)), now + 10);
    d.sent(Action::SEND_BRIGHTNESS, now + 10);
  }
  // The one before the last shows up, sent after the wrap: the off before it is lost
  CHECK(!d.report(color(255, 0, 0, 38), now + 200));
  CHECK(d.has_open_wishes());
  ReportValues off = color(255, 0, 0, 38);
  off.state = false;
  CHECK(d.report(off, now + 900));
  CHECK(!d.has_open_wishes());
}

void run_intent_tests() {
  test_a_second_late_color_before_the_question_is_tolerated();
  test_the_restores_own_color_does_not_use_up_the_allowance();
  test_a_remote_switching_off_stops_a_restore_at_once();
  test_a_remote_color_wins_after_one_look();
  test_a_late_color_does_not_stop_a_restore();
  test_a_restore_is_not_given_up_for_left_over_colors();
  test_the_restore_is_confirmed_as_usual();
  test_a_report_before_the_variant_leaves();
  test_a_color_loop_variant_is_confirmed_by_the_loop_flag();
  test_a_late_report_of_the_packet_before_is_no_verdict();
  test_the_report_of_the_last_packet_without_a_change_is_one();
  test_a_lost_report_does_not_hide_a_later_verdict();
  test_a_lost_switch_on_is_sent_again();
  test_an_off_report_after_switching_on_is_not_overruled();
  test_a_brightness_under_an_effect_stays_shown();
  test_overlay_keeps_the_brightness_values_apart();
  test_overlay_of_off_and_effects();
  test_a_group_wish_leaves_once();
  test_a_new_command_is_not_held_back_by_an_ignored_one();
  test_shown_at_once_and_confirmed();
  test_silence_resends_then_falls_back();
  test_newest_command_wins();
  test_report_before_send_does_not_close();
  test_old_value_asks_then_gives_up();
  test_remote_choosing_something_else_ends_all_wishes();
  test_remote_changing_a_field_without_wish_ends_all_wishes();
  test_remote_before_send_ends_the_wish();
  test_side_effects_are_not_someone_else();
  test_intermediate_report_of_own_commands();
  test_off_drops_the_other_wishes();
  test_after_a_link_gap_ask_first();
  test_after_a_link_gap_without_answer_nothing_is_sent();
  test_waiting_for_a_turn_does_not_use_up_the_window();
  test_waiting_without_link_uses_up_the_window();
  test_never_reported();
  test_effect_with_brightness();
  test_time_may_wrap();
  test_remote_wins_although_the_command_repeats_the_look();
  test_gap_report_with_the_wanted_value_forgets_the_history();
  test_gap_report_with_a_change_drops();
  test_gap_after_a_partly_sent_command();
  test_late_report_in_a_long_slider_move();
  test_window_while_waiting_to_ask_after_a_gap();
  test_lost_status_answer_never_resends_against_an_old_report();
  test_wished_look_shows_a_third_value();
  test_a_new_kind_of_look_drops_the_brightness_wish();
  test_leaving_an_effect();
  test_first_send_or_again();
  test_drop();
  test_remote_off_after_a_confirmed_switch_on();
  test_still_off_blocks_the_remaining_packets();
  test_blocked_wishes_still_end();
  test_remote_dim_between_look_and_brightness();
  test_remote_returns_to_the_old_look();
  test_nothing_is_sent_after_someone_else();
  test_slider_while_own_reports_are_still_arriving();
  test_quick_off_and_on();
  test_brightness_of_the_other_look_confirms_nothing();
  test_no_brightness_resend_over_an_effect_that_arrived_late();
  test_remote_dim_hidden_behind_an_own_temperature();
  test_look_before_its_brightness_after_a_gap();
  test_brightness_ends_with_its_look();
  test_lost_brightness_of_a_light_command_is_sent_again();
  test_brightness_alone_switches_the_look();
  test_a_remote_switching_to_color_is_not_the_own_brightness_packet();
  test_a_lost_off_does_not_hide_a_remote_switching_off();
  test_a_late_own_off_is_still_explained();
  test_the_order_of_packets_survives_a_wrap();
  test_an_own_off_that_arrives_out_of_order_ends_the_command();
}
