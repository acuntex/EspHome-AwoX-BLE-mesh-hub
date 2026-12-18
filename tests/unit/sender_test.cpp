#include "check.h"
#include "mesh_commands.h"
#include "mesh_sender.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

using esphome::awox_mesh::BROADCAST_DESTINATION;
using esphome::awox_mesh::Command;
using esphome::awox_mesh::Look;
using esphome::awox_mesh::MeshSender;
using esphome::awox_mesh::Packet;
using esphome::awox_mesh::ReportValues;
using esphome::awox_mesh::Request;

static bool any(int) { return true; }

static ReportValues white(bool on) {
  ReportValues v;
  v.state = on;
  v.white_brightness = 80;
  v.color_brightness = 50;
  v.temperature = 30;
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

static Command look(Look kind) {
  Command c = power(true);
  c.has_look = true;
  c.look.kind = kind;
  c.look.temperature = 40;
  c.look.red = 1;
  c.look.green = 2;
  c.look.blue = 3;
  return c;
}

static std::string bytes(std::initializer_list<int> values) {
  std::string data;
  for (int value : values)
    data.push_back(static_cast<char>(value));
  return data;
}

// Connected, the broadcast sent, each destination reported "on, white" at time 100
static MeshSender connected(std::initializer_list<int> destinations) {
  MeshSender s;
  s.set_link_up(true);
  Packet p;
  s.take(0, any, p);
  s.tick(100);
  for (int dest : destinations)
    s.destination(dest).report(white(true), 100);
  return s;
}

static bool is(const Packet &p, int dest, int command, const std::string &data) {
  return p.dest == dest && p.command == command && p.data == data;
}

static void test_nothing_without_a_command() {
  MeshSender s = connected({1});
  Packet p;
  CHECK(!s.take(1000, any, p));
}

static void test_packets_of_the_fields() {
  MeshSender s = connected({1, 2, 3, 4, 5});
  Packet p;
  s.destination(1).command(power(false), 1000);
  CHECK(s.take(1000, any, p) && is(p, 1, C_POWER, bytes({0, 0, 0})));
  s.destination(2).command(look(Look::COLOR), 1000);
  CHECK(s.take(1000, any, p) && is(p, 2, C_COLOR, bytes({4, 1, 2, 3})));
  s.destination(3).command(look(Look::WHITE), 1000);
  CHECK(s.take(1000, any, p) && is(p, 3, C_WHITE_TEMPERATURE, bytes({40})));
  s.destination(4).command(look(Look::COLOR_LOOP), 1000);
  CHECK(s.take(1000, any, p) && is(p, 4, C_SEQUENCE, bytes({0})));
  s.destination(5).command(look(Look::CANDLE), 1000);
  CHECK(s.take(1000, any, p) && is(p, 5, C_CANDLE_MODE, bytes({0})));
  CHECK(!s.take(1000, any, p));
}

static void test_brightness_opcode_follows_the_look() {
  MeshSender s = connected({1, 2});
  Packet p;
  s.destination(1).command(brightness(60), 1000);
  CHECK(s.take(1000, any, p) && is(p, 1, C_WHITE_BRIGHTNESS, bytes({60})));

  ReportValues candle_on_color = white(true);
  candle_on_color.candle_mode = true;
  candle_on_color.color_mode = true;
  s.destination(2).report(candle_on_color, 1000);
  s.destination(2).command(brightness(61), 1000);
  CHECK(s.take(1000, any, p) && is(p, 2, C_COLOR_BRIGHTNESS, bytes({61})));
}

static void test_only_the_newest_value_leaves() {
  MeshSender s = connected({1});
  Packet p;
  s.destination(1).command(brightness(20), 1000);
  s.destination(1).command(brightness(30), 1010);
  CHECK(s.take(1020, any, p) && is(p, 1, C_WHITE_BRIGHTNESS, bytes({30})));
  CHECK(!s.take(1200, any, p));
  s.destination(1).command(brightness(40), 1300);
  for (uint32_t now = 1300; now < 12000; now += 180) {
    s.tick(now);
    if (s.take(now, any, p) && p.command == C_WHITE_BRIGHTNESS)
      CHECK(p.data == bytes({40}));
  }
}

static void test_scene_over_13_panels() {
  MeshSender s = connected({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13});
  for (int dest = 1; dest <= 13; dest++) {
    Command c = look(Look::COLOR);
    c.has_brightness = true;
    c.brightness = 70;
    s.destination(dest).command(c, 1000);
  }
  // No report ever comes: every first send must leave before the first resend
  std::set<std::pair<int, int>> seen;
  std::vector<int> order;
  bool resent_early = false;
  Packet p;
  // Slower than the debounce time, so the scene takes longer than the window
  for (uint32_t now = 1000; now < 20000; now += 250) {
    s.tick(now);
    if (!s.take(now, any, p) || p.command == C_REQUEST_STATUS)
      continue;
    if (!seen.insert({p.dest, p.command}).second && seen.size() < 26)
      resent_early = true;
    order.push_back(p.dest);
  }
  CHECK(seen.size() == 26);
  CHECK(!resent_early);
  // Destinations take turns
  CHECK(order.size() > 13 && order[0] != order[1] && order[12] == 13);
}

static void test_a_question_an_unsent_wish_waits_for_is_urgent() {
  MeshSender s = connected({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13});
  for (int dest = 1; dest <= 13; dest++) {
    Command c = look(Look::COLOR);
    c.has_brightness = true;
    c.brightness = 70;
    s.destination(dest).command(c, 1000);
  }
  Packet p;
  CHECK(s.take(1000, any, p) && p.dest == 1);
  // A report without a change: nothing more is sent to 1 before it was asked
  s.destination(1).report(white(true), 1100);
  int packets = 0;
  uint32_t asked_at = 0;
  for (uint32_t now = 1180; now < 8000 && asked_at == 0; now += 180) {
    s.tick(now);
    if (s.take(now, any, p) && p.dest == 1 && p.command == C_REQUEST_STATUS)
      asked_at = now;
    packets++;
  }
  // At its next turn, not after the whole scene
  CHECK(asked_at != 0 && packets <= 13);
}

static void test_first_sends_before_resends_before_requests() {
  MeshSender s = connected({1, 2});
  Packet p;
  s.destination(2).command(power(false), 1000);
  s.take(1000, any, p);
  s.destination(1).command(power(false), 1000);
  s.take(1000, any, p);
  // It is the turn of 2, which has a resend due, but the first send of 1 goes before it
  s.request(7, Request::DEVICE_INFO);
  s.destination(1).command(power(false), 4100);
  s.tick(4100);
  CHECK(s.take(4100, any, p) && p.dest == 1);
  CHECK(s.take(4100, any, p) && p.dest == 2 && p.command == C_POWER);
  CHECK(s.take(4100, any, p) && is(p, 7, COMMAND_DEVICE_INFO_QUERY, bytes({0x10, 0x00})));
  CHECK(!s.take(4100, any, p));
}

static void test_resends_before_questions() {
  MeshSender s = connected({1, 2});
  Packet p;
  // 2 is already on, so silence is answered with a question, not with another packet
  s.destination(2).command(power(true), 1000);
  s.take(1000, any, p);
  s.destination(1).command(power(false), 1000);
  s.take(1000, any, p);
  s.tick(4100);
  CHECK(s.take(4100, any, p) && p.dest == 1 && p.command == C_POWER);
}

static void test_a_lost_answer_after_connecting_does_not_cost_the_command() {
  MeshSender s;
  for (int dest = 1; dest <= 13; dest++)
    s.destination(dest);
  s.set_link_up(true);
  Packet p;
  s.take(0, any, p);
  // 13 never answers the question asked after connecting
  for (int dest = 1; dest <= 12; dest++)
    s.destination(dest).report(white(true), 500);
  for (int dest = 1; dest <= 13; dest++) {
    Command c = look(Look::COLOR);
    c.has_brightness = true;
    c.brightness = 70;
    s.destination(dest).command(c, 10000);
  }
  bool asked = false;
  std::set<int> sent_to_13;
  uint32_t answer_at = 0;
  for (uint32_t now = 10000; now < 20000; now += 180) {
    if (answer_at != 0 && now >= answer_at) {
      s.destination(13).report(white(true), now);
      answer_at = 0;
    }
    s.tick(now);
    if (!s.take(now, any, p) || p.dest != 13)
      continue;
    if (p.command == C_REQUEST_STATUS && !asked) {
      asked = true;
      answer_at = now + 2000;
    } else if (p.command != C_REQUEST_STATUS) {
      sent_to_13.insert(p.command);
    }
  }
  CHECK(asked);
  CHECK(sent_to_13.size() == 2);
}

static void test_one_request_per_destination_and_kind() {
  MeshSender s = connected({});
  s.request(7, Request::FADE_DURATION, 1);
  s.request(7, Request::GROUPS);
  s.request(7, Request::FADE_DURATION, 2);
  s.request(7, Request::GROUPS);
  Packet p;
  CHECK(s.take(1000, any, p) && is(p, 7, C_SEQUENCE_FADE_DURATION, bytes({2, 0, 0, 0})));
  CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_GROUP_ID_QUERY, bytes({0x0A, 0x01})));
  CHECK(!s.take(1000, any, p));
  s.request(7, Request::STATUS);
  CHECK(s.take(1000, any, p) && is(p, 7, C_REQUEST_STATUS, bytes({0x10})));
  s.request(7, Request::POWER_MEASUREMENT);
  CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_DEVICE_INFO_QUERY, bytes({0x10, 0x13})));
  s.request(7, Request::COLOR_DURATION, 3);
  CHECK(s.take(1000, any, p) && is(p, 7, C_SEQUENCE_COLOR_DURATION, bytes({3, 0, 0, 0})));
}

// As the app does: 4 bytes, lowest first
static void test_long_durations_are_not_cut_off() {
  MeshSender s = connected({});
  s.request(7, Request::FADE_DURATION, 0x01020304);
  Packet p;
  CHECK(s.take(1000, any, p) && is(p, 7, C_SEQUENCE_FADE_DURATION, bytes({4, 3, 2, 1})));
}

static void test_queries_for_diagnostics() {
  MeshSender s = connected({});
  Packet p;
  s.request(7, Request::COLOR_DURATION_QUERY);
  CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_DEVICE_INFO_QUERY, bytes({0x10, 0x01})));
  s.request(7, Request::FADE_DURATION_QUERY);
  CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_DEVICE_INFO_QUERY, bytes({0x10, 0x02})));
  // One per slot, as the app asks: timer, nightlight, dawn, program, presence
  for (uint32_t slot : {0, 1, 2, 3, 4, 1})
    s.request(7, Request::SCHEDULE_QUERY, slot);
  for (auto data : {bytes({0x10, 0x07, 0}), bytes({0x10, 0x07, 8}), bytes({0x10, 0x07, 1}), bytes({0x10, 0x07, 15}),
                    bytes({0x10, 0x08, 0})})
    CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_DEVICE_INFO_QUERY, data));
  CHECK(!s.take(1000, any, p));
  s.request(7, Request::CLOCK_QUERY);
  CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_GET_TIME, bytes({0x10})));
}

// Fault: a query already waiting swallowed the one after the setting, the old value then stayed shown
static void test_a_set_duration_is_asked_for_afterwards() {
  MeshSender s = connected({});
  Packet p;
  s.request(7, Request::COLOR_DURATION_QUERY);
  s.set_duration(7, false, 9000);
  CHECK(s.take(1000, any, p) && p.command == C_SEQUENCE_COLOR_DURATION);
  CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_DEVICE_INFO_QUERY, bytes({0x10, 0x01})));
  CHECK(!s.take(1000, any, p));
}

// Fault: a setting waited behind all diagnostic queries
static void test_a_setting_goes_before_the_queries() {
  MeshSender s = connected({});
  Packet p;
  s.request(1, Request::CLOCK_QUERY);
  s.request(2, Request::CLOCK_QUERY);
  CHECK(s.set_duration(7, true, 2000));
  CHECK(s.take(1000, any, p) && p.dest == 7 && p.command == C_SEQUENCE_FADE_DURATION);
}

static void test_a_setting_without_a_link_is_dropped() {
  MeshSender s = connected({});
  Packet p;
  s.set_link_up(false);
  // and says so: the value must not be shown as set
  CHECK(!s.set_duration(7, true, 2000));
  s.set_link_up(true);
  s.take(1000, any, p);  // the status of all
  CHECK(s.take(1200, any, p) && p.command == COMMAND_DEVICE_INFO_QUERY);
  CHECK(!s.take(1400, any, p));
}

// Found in review 2026-12-18: a second copy of a group report, or the answer to an earlier question, arrived while
// the repair of the first was on its way and used up the repairs of the hour
static void test_whether_a_group_change_of_a_device_is_on_its_way() {
  MeshSender s = connected({});
  Packet p;
  s.request(7, Request::CLOCK_QUERY);
  CHECK(!s.group_change_on_its_way(7));
  s.set_group(7, 200, true);
  s.set_group(7, 201, true);
  CHECK(s.group_change_on_its_way(7) && !s.group_change_on_its_way(8));
  CHECK(s.take(1000, any, p) && p.command == COMMAND_SET_GROUP);
  CHECK(s.take(1200, any, p) && p.command == COMMAND_SET_GROUP);
  // Both sent, the question that tells whether they arrived is not: a report now is from before
  CHECK(s.group_change_on_its_way(7));
  s.take(1400, any, p);  // the clock, asked before
  CHECK(s.group_change_on_its_way(7));
  CHECK(s.take(1600, any, p) && p.command == COMMAND_GROUP_ID_QUERY);
  CHECK(!s.group_change_on_its_way(7));
  // Without a link the change is dropped, its question stays and is asked once the link is back
  s.set_group(7, 200, true);
  s.set_link_up(false);
  CHECK(s.group_change_on_its_way(7));
}

static void test_whether_requests_of_a_destination_wait() {
  MeshSender s = connected({});
  Packet p;
  CHECK(!s.has_requests(7));
  s.request(7, Request::CLOCK_QUERY);
  CHECK(s.has_requests(7) && !s.has_requests(8));
  s.take(1000, any, p);
  CHECK(!s.has_requests(7));
  // Fault: a power measurement waiting every few seconds would have kept a plug from ever being asked
  s.request(7, Request::POWER_MEASUREMENT);
  s.request(7, Request::DEVICE_INFO);
  CHECK(!s.has_requests(7));
  for (Request kind : {Request::COLOR_DURATION_QUERY, Request::FADE_DURATION_QUERY, Request::SCHEDULE_QUERY,
                       Request::CLOCK_QUERY}) {
    s.request(8, kind);
    CHECK(s.has_requests(8));
    while (s.take(1000, any, p)) {
    }
  }
}

// Variants and scenes as the app writes them
static void test_variants_and_scenes() {
  MeshSender s = connected({1});
  Packet p;
  Command c = look(Look::COLOR_LOOP);
  c.look.preset = 4;
  s.destination(1).command(c, 1000);
  CHECK(s.take(1000, any, p) && is(p, 1, C_SEQUENCE, bytes({4})));
  s.set_scene(7, 2, true);
  CHECK(s.take(1200, any, p) && is(p, 7, COMMAND_STORE_SCENE, bytes({2})));
  s.set_scene(7, 2, false);
  CHECK(s.take(1400, any, p) && is(p, 7, COMMAND_LOAD_SCENE, bytes({2})));
  s.set_link_up(false);
  s.set_scene(7, 2, false);
  s.set_link_up(true);
  s.take(1600, any, p);
  CHECK(!s.take(1800, any, p) || p.command != COMMAND_LOAD_SCENE);
}

// Fault: a scene recalled between commands overtook or was overtaken
static void test_scenes_and_commands_keep_their_order() {
  MeshSender s = connected({1});
  Packet p;
  // An unsent command is given up by a recall
  s.destination(1).command(power(false), 1000);
  s.set_scene(1, 2, false);
  CHECK(s.take(1000, any, p) && p.command == COMMAND_LOAD_SCENE);
  CHECK(!s.take(1200, any, p));
  // A newer command cancels a recall that has not left
  s.set_scene(1, 2, false);
  s.command_given(1);
  s.destination(1).command(power(false), 2000);
  CHECK(s.take(2000, any, p) && p.command == C_POWER);
  CHECK(!s.take(2200, any, p));
  // What is to be stored is stored before a newer command changes it
  s.set_scene(1, 3, true);
  s.command_given(1);
  s.destination(1).command(power(true), 3000);
  CHECK(s.take(3000, any, p) && p.command == COMMAND_STORE_SCENE);
  CHECK(s.take(3200, any, p) && p.command == C_POWER);
  // Two scenes to store are two
  s.set_scene(5, 1, true);
  s.set_scene(5, 2, true);
  CHECK(s.take(4000, any, p) && is(p, 5, COMMAND_STORE_SCENE, bytes({1})));
  CHECK(s.take(4200, any, p) && is(p, 5, COMMAND_STORE_SCENE, bytes({2})));
}

static void test_a_scene_without_a_link_says_so_and_a_store_goes_before_any_wish() {
  MeshSender s = connected({1});
  Packet p;
  s.set_link_up(false);
  CHECK(!s.set_scene(0x8003, 1, false));
  s.set_link_up(true);
  s.take(900, any, p);
  s.destination(1).report(white(true), 950);
  // A store for a group goes before the command of a member that was given later
  CHECK(s.set_scene(0x8003, 1, true));
  s.command_given(0x8003);
  s.destination(1).command(power(false), 1000);
  CHECK(s.take(1000, any, p) && p.command == COMMAND_STORE_SCENE);
  CHECK(s.take(1200, any, p) && p.command == C_POWER);
  // Asked again, a scene takes its place at the end
  s.set_scene(5, 1, false);
  s.set_scene(5, 2, true);
  s.set_scene(5, 3, false);
  CHECK(s.take(2000, any, p) && p.command == COMMAND_STORE_SCENE);
  CHECK(s.take(2200, any, p) && is(p, 5, COMMAND_LOAD_SCENE, bytes({3})));
}

// Fault: a command to one lamp cancelled a recall for everyone
static void test_a_command_to_one_lamp_keeps_the_recall_for_all() {
  MeshSender s = connected({1});
  Packet p;
  s.set_scene(0x8000, 2, false);
  s.command_overlaps(0x8000);
  s.command_given(1);
  s.destination(1).command(power(false), 1000);
  CHECK(s.take(1000, any, p) && p.dest == 0x8000 && p.command == COMMAND_LOAD_SCENE);
  CHECK(s.take(1200, any, p) && p.dest == 1 && p.command == C_POWER);
}

// As the app adds or removes one group, the others stay
static void test_changing_one_group_of_a_device() {
  MeshSender s = connected({});
  Packet p;
  CHECK(s.set_group(7, 200, true));
  CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_SET_GROUP, bytes({1, 200, 0x80})));
  CHECK(s.take(1200, any, p) && is(p, 7, COMMAND_GROUP_ID_QUERY, bytes({0x0A, 0x01})));
  CHECK(s.set_group(7, 200, false));
  CHECK(s.take(1400, any, p) && is(p, 7, COMMAND_SET_GROUP, bytes({0, 200, 0x80})));
  s.set_link_up(false);
  CHECK(!s.set_group(7, 200, true));
}

// Fault: a second group change for the same device replaced the first
static void test_two_group_changes_are_two() {
  MeshSender s = connected({});
  Packet p;
  s.set_group(7, 200, true);
  s.set_group(7, 5, false);
  CHECK(s.take(1000, any, p) && is(p, 7, COMMAND_SET_GROUP, bytes({1, 200, 0x80})));
  CHECK(s.take(1200, any, p) && is(p, 7, COMMAND_SET_GROUP, bytes({0, 5, 0x80})));
  // The same group again: the newest counts
  s.set_group(8, 200, true);
  s.set_group(8, 200, false);
  // Changes go before questions, so the question comes after the last change
  CHECK(s.take(1400, any, p) && is(p, 8, COMMAND_SET_GROUP, bytes({0, 200, 0x80})));
  CHECK(s.take(1600, any, p) && p.command == COMMAND_GROUP_ID_QUERY);
}

static void test_durations_go_before_their_effect() {
  MeshSender s = connected({1});
  s.request(1, Request::FADE_DURATION, 1);
  s.request(1, Request::COLOR_DURATION, 2);
  s.destination(1).command(look(Look::COLOR_LOOP), 1000);
  Packet p;
  CHECK(s.take(1000, any, p) && p.command == C_SEQUENCE_FADE_DURATION);
  CHECK(s.take(1000, any, p) && p.command == C_SEQUENCE_COLOR_DURATION);
  CHECK(s.take(1000, any, p) && p.command == C_SEQUENCE);
}

static void test_durations_stay_with_their_effect_among_others() {
  MeshSender s = connected({1, 2});
  for (int dest = 1; dest <= 2; dest++) {
    s.request(dest, Request::FADE_DURATION, 1);
    s.destination(dest).command(look(Look::COLOR_LOOP), 1000);
  }
  Packet p;
  CHECK(s.take(1000, any, p) && p.dest == 1 && p.command == C_SEQUENCE_FADE_DURATION);
  CHECK(s.take(1000, any, p) && p.dest == 1 && p.command == C_SEQUENCE);
  CHECK(s.take(1000, any, p) && p.dest == 2 && p.command == C_SEQUENCE_FADE_DURATION);
  CHECK(s.take(1000, any, p) && p.dest == 2 && p.command == C_SEQUENCE);
}

static void test_asks_what_is_true_when_the_window_ends() {
  MeshSender s = connected({1});
  Packet p;
  s.destination(1).command(power(false), 1000);
  s.take(1000, any, p);
  s.tick(7000);
  CHECK(s.take(7000, any, p) && is(p, 1, C_REQUEST_STATUS, bytes({0x10})));
}

static void test_one_status_question_answers_a_queued_request() {
  MeshSender s = connected({1});
  Packet p;
  s.destination(1).command(power(false), 1000);
  s.take(1000, any, p);
  s.tick(7000);
  s.request(1, Request::STATUS);
  CHECK(s.take(7000, any, p) && p.command == C_REQUEST_STATUS);
  CHECK(!s.take(7000, any, p));
}

static void test_a_group_packet_leaves_once_and_is_not_asked_for() {
  MeshSender s;
  s.set_link_up(true);
  Packet p;
  s.take(0, any, p);
  s.destination(0x8003).command(power(false), 1000);
  s.tick(1000);
  CHECK(s.take(1000, any, p) && is(p, 0x8003, C_POWER, bytes({0, 0, 0})));
  for (uint32_t now = 1180; now < 20000; now += 180) {
    s.tick(now);
    CHECK(!s.take(now, any, p));
  }
}

static void test_dimming_a_color_group_alone_stays_color() {
  MeshSender s;
  s.set_link_up(true);
  Packet p;
  s.take(0, any, p);
  s.destination(0x8003).command(look(Look::COLOR), 1000);
  CHECK(s.take(1000, any, p) && p.command == C_COLOR);
  Command dim = brightness(60);
  dim.has_brightness_look = true;
  dim.brightness_look = Look::COLOR;
  s.destination(0x8003).command(dim, 2000);
  CHECK(s.take(2000, any, p) && is(p, 0x8003, C_COLOR_BRIGHTNESS, bytes({60})));
}

// Fault: a group under an effect got the white brightness although the color one was meant
static void test_dimming_a_group_under_an_effect_stays_color() {
  MeshSender s;
  s.set_link_up(true);
  Packet p;
  s.take(0, any, p);
  s.destination(0x8003).command(look(Look::CANDLE), 1000);
  CHECK(s.take(1000, any, p) && p.command == C_CANDLE_MODE);
  Command dim = brightness(60);
  dim.has_brightness_look = true;
  dim.brightness_look = Look::COLOR;
  s.destination(0x8003).command(dim, 2000);
  CHECK(s.take(2000, any, p) && is(p, 0x8003, C_COLOR_BRIGHTNESS, bytes({60})));
}

static void test_the_configured_window_and_retry_delay_count() {
  MeshSender s;
  s.set_window(2000);
  s.set_retry_delay(1000);
  s.set_link_up(true);
  Packet p;
  s.take(0, any, p);
  s.destination(1).report(white(true), 100);
  s.destination(1).command(power(false), 1000);
  CHECK(s.take(1000, any, p) && p.command == C_POWER);
  s.tick(2000);
  CHECK(s.take(2000, any, p) && p.command == C_POWER);
  s.tick(3000);
  CHECK(!s.destination(1).has_open_wishes());
}

static void test_status_of_all_first_after_connecting() {
  MeshSender s;
  Packet p;
  s.destination(1).command(power(true), 1000);
  s.destination(2).command(power(true), 1000);
  s.set_link_up(true);
  s.tick(1100);
  CHECK(s.take(1100, any, p) && is(p, BROADCAST_DESTINATION, C_REQUEST_STATUS, bytes({0x10})));
  // They are not asked one by one on top
  CHECK(!s.take(1300, any, p));
  s.destination(1).report(white(false), 1400);
  s.destination(2).report(white(true), 1400);
  CHECK(s.take(1500, any, p) && is(p, 1, C_POWER, bytes({1, 0, 0})));
  CHECK(!s.take(1700, any, p));
}

static void test_after_a_link_gap_ask_before_sending() {
  MeshSender s = connected({1});
  Packet p;
  s.set_link_up(false);
  s.destination(1).command(power(false), 1000);
  s.set_link_up(true);
  s.tick(1100);
  CHECK(s.take(1100, any, p) && p.dest == BROADCAST_DESTINATION);
  CHECK(!s.take(1300, any, p));
  s.destination(1).report(white(true), 1400);
  CHECK(s.take(1500, any, p) && p.command == C_POWER);
}

static void test_links_take_only_their_destinations() {
  MeshSender s = connected({1, 2});
  s.destination(1).command(power(false), 1000);
  s.destination(2).command(power(false), 1000);
  s.request(1, Request::GROUPS);
  Packet p;
  auto only_two = [](int dest) { return dest == 2; };
  CHECK(s.take(1000, only_two, p) && p.dest == 2);
  CHECK(!s.take(1000, only_two, p));
  CHECK(s.take(1000, any, p) && p.dest == 1);
}

static void test_a_question_long_unanswered_does_not_use_up_a_new_window() {
  MeshSender s;
  s.destination(1);
  s.set_link_up(true);
  Packet p;
  // Never answered
  s.take(0, any, p);
  s.destination(1).command(power(false), 60000);
  // The link is busy with others for longer than the window
  for (uint32_t now = 60000; now <= 66000; now += 100)
    s.tick(now);
  CHECK(s.destination(1).has_open_wishes());
  CHECK(s.take(66000, any, p) && p.command == C_REQUEST_STATUS && p.dest == 1);
}

static void test_waiting_for_a_link_runs_the_window() {
  MeshSender s = connected({1});
  s.destination(1).command(power(false), 1000);
  s.set_link_up(false);
  for (uint32_t now = 1000; now <= 6200; now += 100)
    s.tick(now);
  CHECK(!s.destination(1).has_open_wishes());
  CHECK(s.destination(1).shown().power);
}

void run_sender_tests() {
  test_nothing_without_a_command();
  test_packets_of_the_fields();
  test_brightness_opcode_follows_the_look();
  test_only_the_newest_value_leaves();
  test_scene_over_13_panels();
  test_a_question_an_unsent_wish_waits_for_is_urgent();
  test_first_sends_before_resends_before_requests();
  test_resends_before_questions();
  test_a_lost_answer_after_connecting_does_not_cost_the_command();
  test_one_request_per_destination_and_kind();
  test_long_durations_are_not_cut_off();
  test_queries_for_diagnostics();
  test_a_set_duration_is_asked_for_afterwards();
  test_a_setting_goes_before_the_queries();
  test_a_setting_without_a_link_is_dropped();
  test_whether_requests_of_a_destination_wait();
  test_whether_a_group_change_of_a_device_is_on_its_way();
  test_variants_and_scenes();
  test_scenes_and_commands_keep_their_order();
  test_a_scene_without_a_link_says_so_and_a_store_goes_before_any_wish();
  test_a_command_to_one_lamp_keeps_the_recall_for_all();
  test_changing_one_group_of_a_device();
  test_two_group_changes_are_two();
  test_durations_go_before_their_effect();
  test_durations_stay_with_their_effect_among_others();
  test_asks_what_is_true_when_the_window_ends();
  test_one_status_question_answers_a_queued_request();
  test_a_group_packet_leaves_once_and_is_not_asked_for();
  test_dimming_a_color_group_alone_stays_color();
  test_dimming_a_group_under_an_effect_stays_color();
  test_the_configured_window_and_retry_delay_count();
  test_status_of_all_first_after_connecting();
  test_after_a_link_gap_ask_before_sending();
  test_links_take_only_their_destinations();
  test_a_question_long_unanswered_does_not_use_up_a_new_window();
  test_waiting_for_a_link_runs_the_window();
}
