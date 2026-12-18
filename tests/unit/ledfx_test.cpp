#include <vector>

#include "check.h"
#include "ledfx.h"

using esphome::awox_mesh::command_disarms;
using esphome::awox_mesh::has_snapshot;
using esphome::awox_mesh::joined_snapshot;
using esphome::awox_mesh::joins_show;
using esphome::awox_mesh::keep_snapshot;
using esphome::awox_mesh::ReportValues;
using esphome::awox_mesh::take_outside;
using esphome::awox_mesh::layout_members;
using esphome::awox_mesh::LedReceiver;
using esphome::awox_mesh::parse_layout;
using esphome::awox_mesh::Pending;
using esphome::awox_mesh::pending_restore;
using esphome::awox_mesh::PendingRestore;
using esphome::awox_mesh::RESTORE_TRIES;
using esphome::awox_mesh::seen_before_restoring;

// A DDP data packet as LedFx sends it: version 1 with push, RGB, default display
static std::vector<uint8_t> ddp(const std::vector<uint8_t> &data, uint32_t offset = 0, uint8_t flags = 0x41) {
  std::vector<uint8_t> p{flags, 1, 0x01, 1, 0, 0, static_cast<uint8_t>(offset >> 8), static_cast<uint8_t>(offset),
                         static_cast<uint8_t>(data.size() >> 8), static_cast<uint8_t>(data.size())};
  if (flags & 0x10)
    p.insert(p.end(), {9, 9, 9, 9});
  p.insert(p.end(), data.begin(), data.end());
  return p;
}

static bool feed(LedReceiver &r, const std::vector<uint8_t> &p, uint32_t now) { return r.frame(p.data(), p.size(), now); }

struct Sent {
  bool any;
  int dest;
  int r, g, b;
};

static Sent take(LedReceiver &r, uint32_t now) {
  int dest = 0;
  uint8_t red = 0, green = 0, blue = 0;
  const bool any = r.next(now, dest, red, green, blue);
  return {any, dest, red, green, blue};
}

static void test_layouts_are_read_from_text() {
  CHECK((parse_layout("g201, g202,20051") == std::vector<int>{32969, 32970, 20051}));
  CHECK(parse_layout("").empty());
  CHECK(parse_layout("g201,x").empty());
  CHECK(parse_layout("12 13").empty());
  CHECK(parse_layout("g0").empty());
  CHECK(parse_layout("g255").empty());
  CHECK(parse_layout("40000").empty());
  CHECK(parse_layout("g201,,5").empty());
}

static void test_changed_pixels_take_turns_at_the_rate() {
  LedReceiver r;
  r.set_layout({10, 20});
  r.set_rate(5);
  CHECK(!r.streaming(1000) && !take(r, 1000).any);
  CHECK(feed(r, ddp({1, 2, 3, 4, 5, 6}), 1000));
  CHECK(r.streaming(1000));
  Sent s = take(r, 1000);
  CHECK(s.any && s.dest == 10 && s.r == 1 && s.g == 2 && s.b == 3);
  CHECK(!take(r, 1199).any);
  s = take(r, 1200);
  CHECK(s.any && s.dest == 20 && s.r == 4 && s.b == 6);
  CHECK(!take(r, 1400).any);  // nothing changed
  // Only the latest frame counts, and only what changed is sent
  feed(r, ddp({1, 2, 3, 7, 7, 7}), 1500);
  feed(r, ddp({1, 2, 3, 8, 8, 8}), 1550);
  s = take(r, 1600);
  CHECK(s.any && s.dest == 20 && s.r == 8);
  CHECK(!take(r, 1800).any);
}

static void test_no_destination_is_starved() {
  LedReceiver r;
  r.set_layout({10, 20, 30});
  r.set_rate(10);
  std::vector<int> order;
  for (uint8_t i = 0; i < 6; i++) {
    const uint32_t now = 1000 + i * 100;
    feed(r, ddp({i, 0, 0, i, 1, 0, i, 2, 0}), now);
    order.push_back(take(r, now).dest);
  }
  CHECK((order == std::vector<int>{10, 20, 30, 10, 20, 30}));
}

static void test_a_part_frame_and_extra_pixels() {
  LedReceiver r;
  r.set_layout({10, 20});
  feed(r, ddp({9, 9, 9}, 3), 1000);  // second pixel only
  Sent s = take(r, 1000);
  CHECK(s.any && s.dest == 20);
  CHECK(!take(r, 2000).any);  // the first one never came
  feed(r, ddp({1, 1, 1, 9, 9, 9, 5, 5, 5}), 3000);
  CHECK(take(r, 3000).dest == 10);
  CHECK(!take(r, 4000).any);
  // A timecode makes the header longer
  feed(r, ddp({2, 2, 2}, 0, 0x51), 5000);
  s = take(r, 5000);
  CHECK(s.any && s.r == 2);
}

static void test_other_packets_are_ignored() {
  LedReceiver r;
  r.set_layout({10});
  std::vector<uint8_t> good = ddp({1, 2, 3});
  CHECK(!r.frame(good.data(), 9, 1000));                  // too short for a header
  CHECK(!r.frame(good.data(), good.size() - 1, 1000));    // shorter than it says
  CHECK(!feed(r, ddp({1, 2, 3}, 0, 0x01), 1000));         // no version
  CHECK(!feed(r, ddp({1, 2, 3}, 0, 0x43), 1000));         // query
  CHECK(!feed(r, ddp({1, 2, 3}, 0, 0x45), 1000));         // reply
  CHECK(!feed(r, ddp({1, 2, 3}, 1), 1000));               // starts within a pixel
  std::vector<uint8_t> config = good;
  config[3] = 250;                                        // not the display
  CHECK(!feed(r, config, 1000));
  CHECK(!r.streaming(1000));
}

static void test_silence_ends_the_stream() {
  LedReceiver r;
  r.set_layout({10});
  feed(r, ddp({1, 2, 3}), 0xFFFFF000u);
  CHECK(r.streaming(0xFFFFF000u + 9999));
  CHECK(!r.streaming(0xFFFFF000u + 10000));
  CHECK(!take(r, 0xFFFFF000u + 10000).any);
  // After a reset the same color is sent again
  r.reset();
  CHECK(!r.streaming(100));
  feed(r, ddp({1, 2, 3}), 20000);
  CHECK(take(r, 20000).any);
}

// Armed is enough: also without a stream (a pause, or the link was lost) a command must not be overridden later
static void test_a_command_to_the_layout_disarms() {
  const std::vector<int> layout{32969, 20051};
  const std::vector<int> members{10, 11, 20051};
  CHECK(command_disarms(true, 32969, {}, layout, members));          // the group of the layout, members unknown
  CHECK(command_disarms(true, 20051, {}, layout, members));          // a device of the layout
  CHECK(command_disarms(true, 11, {}, layout, members));             // a member of a group of the layout
  CHECK(command_disarms(true, 32970, {99, 10}, layout, members));    // another group sharing a device
  CHECK(command_disarms(true, 32768, {}, layout, members));          // everyone
  CHECK(!command_disarms(true, 99, {}, layout, members));
  CHECK(!command_disarms(true, 32970, {98, 99}, layout, members));
  CHECK(!command_disarms(false, 20051, {}, layout, members));
}

static void test_every_group_of_the_layout_must_be_known() {
  const auto lookup = [](int dest) { return dest == 32969 ? std::vector<int>{10, 11} : std::vector<int>{}; };
  std::vector<int> members;
  CHECK(layout_members({32969, 20051}, lookup, members));
  CHECK((members == std::vector<int>{10, 11, 20051}));
  CHECK(!layout_members({32969, 32970}, lookup, members));  // its panels could not be restored
  CHECK(!layout_members({}, lookup, members));
}

static void test_a_frame_without_a_pixel_of_the_layout_is_no_stream() {
  LedReceiver r;
  r.set_layout({10});
  CHECK(!feed(r, ddp({}), 1000));
  CHECK(!feed(r, ddp({1, 2, 3}, 3), 1000));
  CHECK(!r.streaming(1000));
}

// A link lost during a stream: what was captured must survive until the stream ends
static void test_the_snapshot_survives_while_the_stream_lives() {
  CHECK(keep_snapshot(true, true));
  CHECK(!keep_snapshot(true, false));
  CHECK(!keep_snapshot(false, true));
  const std::vector<std::pair<int, ReportValues>> before{{10, ReportValues{}}};
  CHECK(has_snapshot(before, 10));  // not captured again: it may show stream colors or be offline
  CHECK(!has_snapshot(before, 11));
}

// Colors that could not be sent are due again
static void test_colors_are_sent_again_after_an_outage() {
  LedReceiver r;
  r.set_layout({10});
  feed(r, ddp({1, 2, 3}), 1000);
  CHECK(take(r, 1000).any);
  CHECK(!take(r, 2000).any);
  r.resend();
  CHECK(r.streaming(2000));
  CHECK(take(r, 2000).any);
}

// A kept state of a device the new show does not cover: it is given back at once, or a later restore would override
// commands that no longer reach the show
static void test_states_outside_the_new_show_are_taken_out() {
  std::vector<std::pair<int, ReportValues>> before{{10, ReportValues{}}, {11, ReportValues{}}, {12, ReportValues{}}};
  const auto outside = take_outside(before, {11, 99});
  CHECK(outside.size() == 2 && outside[0].first == 10 && outside[1].first == 12);
  CHECK(before.size() == 1 && before[0].first == 11);
}

// Armed for weeks: the clock wrapping around must not bring an old frame back
static void test_a_silent_stream_stays_silent_when_the_clock_wraps() {
  LedReceiver r;
  r.set_layout({10});
  feed(r, ddp({1, 2, 3}), 1000);
  CHECK(!r.streaming(20000));
  CHECK(!r.streaming(1500));  // 49.7 days later
}

// Fault (seen 2026-12-17): a panel that became reachable only after the show had started was never captured, so it
// kept the show color, and the next show captured that color as its state
static void test_a_device_that_joins_a_running_show_gets_its_last_state_back() {
  ReportValues known;
  known.state = false;
  known.temperature = 60;
  known.white_brightness = 100;
  ReportValues show;
  show.state = true;
  show.color_mode = true;
  show.red = 200;
  show.color_brightness = 255;
  // Switched on at the wall during the show: the look from before, and it stays on
  ReportValues before = joined_snapshot(true, known, show);
  CHECK(before.state && !before.color_mode && before.temperature == 60 && before.white_brightness == 100);
  // Its own look, set by remote while out of reach: a show sends no white, so this is not from the show
  ReportValues cold;
  cold.state = true;
  cold.temperature = 5;
  cold.white_brightness = 30;
  before = joined_snapshot(true, known, cold);
  CHECK(before.state && before.temperature == 5 && before.white_brightness == 30);
  ReportValues candle = show;
  candle.candle_mode = true;
  CHECK(joined_snapshot(true, known, candle).candle_mode);
  // Back in reach but off, with a color the show may have left: the known look, off
  ReportValues lit = known;
  lit.state = true;
  ReportValues dark = show;
  dark.state = false;
  before = joined_snapshot(true, lit, dark);
  CHECK(!before.state && !before.color_mode && before.temperature == 60);
  // Only once, only members, only while the show runs
  CHECK(joins_show(true, true, false));
  CHECK(!joins_show(true, true, true));
  CHECK(!joins_show(true, false, false));
  CHECK(!joins_show(false, true, false));
  // Never heard of, for example after a restart of the hub: what it says first
  ReportValues white;
  white.state = true;
  white.temperature = 20;
  white.white_brightness = 50;
  before = joined_snapshot(false, ReportValues{}, white);
  CHECK(before.state && !before.color_mode && before.temperature == 20 && before.white_brightness == 50);
  // Also when that is a color, which may be one of the show
  before = joined_snapshot(false, ReportValues{}, show);
  CHECK(before.state && before.color_mode && before.red == 200);
  // A color loop is its own state as well
  ReportValues loop = show;
  loop.sequence_mode = true;
  CHECK(joined_snapshot(true, known, loop).sequence_mode);
}

// Out of reach when the show ended: the packets of the restore ran out, the first report after that decides
static void test_a_restore_that_did_not_get_through_is_repeated() {
  ReportValues before;
  before.state = true;
  before.temperature = 60;
  before.white_brightness = 90;
  ReportValues show = before;
  show.color_mode = true;
  show.red = 200;
  show.color_brightness = 100;
  // The last the hub heard of it during the show was this color
  PendingRestore pending{7, before};
  seen_before_restoring(pending, true, show);
  // Back with exactly that color and no packet of the restore open any more
  CHECK(pending_restore(pending, false, false, show) == Pending::AGAIN);
  // While packets are open the sender deals with it
  CHECK(pending_restore(pending, true, false, show) == Pending::KEEP);
  // Someone else changed it meanwhile
  CHECK(pending_restore(pending, true, true, show) == Pending::DONE);
  CHECK(pending_restore(pending, false, true, show) == Pending::DONE);
  // The priority of a remote or the app: any other color was chosen by someone since
  ReportValues green = show;
  green.red = 0;
  green.green = 255;
  CHECK(pending_restore(pending, false, false, green) == Pending::DONE);
  ReportValues dimmed = show;
  dimmed.color_brightness = 40;
  CHECK(pending_restore(pending, false, false, dimmed) == Pending::DONE);
  // Not for ever: a device that never takes it is left alone
  PendingRestore tried = pending;
  tried.tries = RESTORE_TRIES;
  CHECK(pending_restore(tried, false, false, show) == Pending::DONE);
  tried.tries = RESTORE_TRIES - 1;
  CHECK(pending_restore(tried, false, false, show) == Pending::AGAIN);
  // Nothing a show never sends, and never a lamp someone switched off: a restore would switch it on
  ReportValues loop = show;
  loop.sequence_mode = true;
  CHECK(pending_restore(pending, false, false, loop) == Pending::DONE);
  ReportValues candle = show;
  candle.candle_mode = true;
  CHECK(pending_restore(pending, false, false, candle) == Pending::DONE);
  CHECK(pending_restore(pending, false, false, before) == Pending::DONE);
  ReportValues dark = show;
  dark.state = false;
  CHECK(pending_restore(pending, false, false, dark) == Pending::DONE);
  // It was off before the show and is back lit in the color of the show: off again
  PendingRestore was_off = pending;
  was_off.before.state = false;
  CHECK(pending_restore(was_off, false, false, show) == Pending::AGAIN);
  // The color it had before is there: done, also when the show left the same one
  PendingRestore was_color{7, show};
  seen_before_restoring(was_color, true, show);
  CHECK(pending_restore(was_color, false, false, show) == Pending::DONE);
  // Nothing known of what the show left on it: no color can be told from a chosen one
  PendingRestore unknown{7, before};
  CHECK(pending_restore(unknown, false, false, show) == Pending::DONE);
  seen_before_restoring(unknown, false, show);
  CHECK(pending_restore(unknown, false, false, show) == Pending::DONE);
  seen_before_restoring(unknown, true, before);
  CHECK(pending_restore(unknown, false, false, show) == Pending::DONE);
  // A color of the show that arrives right after it is the one it left
  seen_before_restoring(pending, true, green);
  CHECK(pending_restore(pending, false, false, green) == Pending::AGAIN);
  CHECK(pending_restore(pending, false, false, show) == Pending::DONE);
  // What is not a lit plain color does not replace it
  seen_before_restoring(pending, true, dark);
  seen_before_restoring(pending, true, before);
  CHECK(pending_restore(pending, false, false, green) == Pending::AGAIN);
}

void run_ledfx_tests() {
  test_a_restore_that_did_not_get_through_is_repeated();
  test_a_device_that_joins_a_running_show_gets_its_last_state_back();
  test_a_silent_stream_stays_silent_when_the_clock_wraps();
  test_states_outside_the_new_show_are_taken_out();
  test_the_snapshot_survives_while_the_stream_lives();
  test_colors_are_sent_again_after_an_outage();
  test_a_command_to_the_layout_disarms();
  test_every_group_of_the_layout_must_be_known();
  test_a_frame_without_a_pixel_of_the_layout_is_no_stream();
  test_layouts_are_read_from_text();
  test_changed_pixels_take_turns_at_the_rate();
  test_no_destination_is_starved();
  test_a_part_frame_and_extra_pixels();
  test_other_packets_are_ignored();
  test_silence_ends_the_stream();
}
