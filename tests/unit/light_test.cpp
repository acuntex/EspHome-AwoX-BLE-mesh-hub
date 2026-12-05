// Regression tests for the faults found while the command path was wired in
#include "check.h"
#include "group_state.h"
#include "light_command.h"
#include "mesh_commands.h"
#include "mesh_sender.h"

#include <string>

using namespace esphome::awox_mesh;

static EntityValues white(float brightness = 1.0f, uint8_t temperature = 40) {
  EntityValues v;
  v.on = true;
  v.mode = EntityColorMode::WHITE;
  v.temperature = temperature;
  v.brightness = brightness;
  return v;
}

static EntityValues red(float brightness = 1.0f) {
  EntityValues v = white(brightness);
  v.mode = EntityColorMode::RGB;
  v.red = 255;
  return v;
}

static EntityValues with_effect(EntityValues v, uint32_t effect) {
  v.effect = effect;
  return v;
}

static LightTarget known(bool color = false) {
  LightTarget t;
  t.reported = true;
  t.color_mode = color;
  return t;
}

static LightTarget group(bool color = false) {
  LightTarget t;
  t.group = true;
  t.reported = true;
  t.color_mode = color;
  return t;
}

static EntityValues off(EntityValues v) {
  v.on = false;
  return v;
}

static void test_conversions_round_trip() {
  for (int i = 1; i <= 0x7f; i++)
    CHECK(float_to_white_brightness(white_brightness_to_float(i)) == i);
  for (int i = 0x0a; i <= 0x64; i++)
    CHECK(float_to_color_brightness(color_brightness_to_float(i)) == i);
  for (int i = 0; i <= 0x7f; i++)
    CHECK(mireds_to_temperature(temperature_to_mireds(i)) == i);
}

static void test_a_known_light_gets_all_that_is_on() {
  const Command c = light_command(white(), off(white()), known());
  CHECK(c.has_power && c.power);
  CHECK(c.has_look && c.look.kind == Look::WHITE && c.look.temperature == 40);
  CHECK(c.has_brightness && c.brightness == 0x7f);
}

static void test_off_is_only_power() {
  const Command c = light_command(off(red()), red(), known(true));
  CHECK(c.has_power && !c.power && !c.has_look && !c.has_brightness);
}

// Fault: the entity's defaults (coldest white, full) were sent to a device that had not reported
static void test_no_defaults_to_an_unreported_device() {
  LightTarget unreported;
  const Command c = light_command(white(), off(white()), unreported);
  CHECK(c.has_power && c.power && !c.has_look && !c.has_brightness);
  const Command warmer = light_command(white(1.0f, 90), off(white()), unreported);
  CHECK(warmer.has_look && warmer.look.temperature == 90 && !warmer.has_brightness);
}

// Fault: switching a group on overwrote the look of all members
static void test_a_group_gets_only_what_changed() {
  const Command on = light_command(white(), off(white()), group());
  CHECK(!on.has_look && !on.has_brightness);
  const Command dim = light_command(white(0.5f), white(), group());
  CHECK(!dim.has_look && dim.has_brightness);
}

// Fault: dimming a color group sent the white brightness
static void test_dimming_a_color_group_says_color() {
  const Command c = light_command(red(0.5f), red(), group(true));
  CHECK(c.has_brightness && c.has_brightness_look && c.brightness_look == Look::COLOR);
  CHECK(c.brightness == float_to_color_brightness(0.5f));
}

// Fault: starting an effect on a group also sent a brightness, which compared two different scales
static void test_an_effect_alone_brings_no_brightness() {
  const Command on_group = light_command(with_effect(red(), EFFECT_CANDLE), red(), group(false));
  CHECK(on_group.has_look && on_group.look.kind == Look::CANDLE && !on_group.has_brightness);
  const Command on_light = light_command(with_effect(red(), EFFECT_COLOR_LOOP), red(), known(false));
  CHECK(on_light.has_look && on_light.look.kind == Look::COLOR_LOOP && !on_light.has_brightness);
}

// Fault: dimming a running effect, or switching on again, sent the effect once more
static void test_a_running_effect_is_not_started_again() {
  const EntityValues candle = with_effect(red(), EFFECT_CANDLE);
  const Command dim = light_command(with_effect(red(0.5f), EFFECT_CANDLE), candle, known(true));
  CHECK(!dim.has_look && dim.has_brightness && dim.brightness == float_to_color_brightness(0.5f));
  const Command again = light_command(candle, candle, known(true));
  CHECK(!again.has_look && !again.has_brightness && again.power);
}

// Fault: dimming a group with a running effect sent the white brightness with a color value
static void test_dimming_a_group_effect_keeps_the_scale_and_says_which() {
  const Command c = light_command(with_effect(red(0.5f), EFFECT_CANDLE), with_effect(red(), EFFECT_CANDLE), group(true));
  CHECK(c.has_brightness && c.has_brightness_look && c.brightness_look == Look::COLOR);
  CHECK(c.brightness == float_to_color_brightness(0.5f));
}

// The brightness packet that follows what the entity asks for, through the sender
static uint8_t brightness_opcode(int dest, const Command &command, const ReportValues *report) {
  MeshSender sender;
  sender.set_link_up(true);
  Packet packet;
  auto any = [](int) { return true; };
  sender.take(0, any, packet);
  if (report != nullptr)
    sender.destination(dest).report(*report, 100);
  sender.destination(dest).command(command, 1000);
  for (uint32_t now = 1000; now < 2000; now += 180) {
    sender.tick(now);
    if (sender.take(now, any, packet) &&
        (packet.command == C_COLOR_BRIGHTNESS || packet.command == C_WHITE_BRIGHTNESS))
      return packet.command;
  }
  return 0;
}

// Fault: effect and brightness in one call gave a color group the white brightness
static void test_effect_with_brightness_keeps_the_color_brightness() {
  const Command on_group = light_command(with_effect(red(0.5f), EFFECT_CANDLE), red(), group(true));
  CHECK(brightness_opcode(0x8003, on_group, nullptr) == C_COLOR_BRIGHTNESS);
  CHECK(apply_command(ReportValues{}, on_group).color_brightness == float_to_color_brightness(0.5f));

  // A panel still reporting white while it is shown in color
  ReportValues white_report;
  white_report.state = true;
  const Command on_light = light_command(with_effect(red(0.5f), EFFECT_CANDLE), red(), known(true));
  CHECK(brightness_opcode(1, on_light, &white_report) == C_COLOR_BRIGHTNESS);
}

static void test_the_effects_for_color_loop_variants() {
  for (uint32_t variant = 1; variant <= 6; variant++) {
    const uint32_t effect = EFFECT_CANDLE + variant;
    const Command c = light_command(with_effect(red(), effect), red(), known(true));
    CHECK(c.has_look && c.look.kind == Look::COLOR_LOOP && c.look.preset == variant);
    CHECK(effect_of(true, false, variant) == effect);
  }
  CHECK(light_command(with_effect(red(), EFFECT_COLOR_LOOP), red(), known(true)).look.preset == 0);
  CHECK(effect_of(true, false, 0) == EFFECT_COLOR_LOOP && effect_of(false, true, 3) == EFFECT_CANDLE);
  CHECK(effect_of(false, false, 3) == EFFECT_NONE);
  // Changing from one variant to another starts the new one
  const Command change = light_command(with_effect(red(), 5), with_effect(red(), 4), known(true));
  CHECK(change.has_look && change.look.preset == 3);
}

static void test_what_restores_a_device_after_a_disco() {
  ReportValues v;
  v.state = false;
  CHECK(!restoring_command(v).power && !restoring_command(v).has_look && !restoring_command(v).has_brightness);
  v.state = true;
  v.temperature = 11;
  v.white_brightness = 101;
  const Command white_again = restoring_command(v);
  CHECK(white_again.look.kind == Look::WHITE && white_again.look.temperature == 11 && white_again.brightness == 101);
  CHECK(white_again.has_brightness_look && white_again.brightness_look == Look::WHITE);
  v.color_mode = true;
  v.red = 188;
  v.color_brightness = 79;
  const Command color_again = restoring_command(v);
  CHECK(color_again.look.kind == Look::COLOR && color_again.look.red == 188 && color_again.brightness == 79);
  v.candle_mode = true;
  CHECK(restoring_command(v).look.kind == Look::CANDLE && !restoring_command(v).has_brightness);
}

// Fault: the command that ended a disco got no restore underneath, the rainbow color stayed
static void test_a_command_that_ends_a_disco_goes_on_top_of_the_restore() {
  ReportValues before;
  before.state = true;
  before.temperature = 11;
  before.white_brightness = 101;
  Command on;
  on.has_power = true;
  on.power = true;
  const Command kept = on_top_of(restoring_command(before), on);
  CHECK(kept.power && kept.has_look && kept.look.temperature == 11 && kept.has_brightness && kept.brightness == 101);
  Command dim = on;
  dim.has_brightness = true;
  dim.brightness = 20;
  CHECK(on_top_of(restoring_command(before), dim).brightness == 20);
  CHECK(on_top_of(restoring_command(before), dim).has_look);
  Command red = on;
  red.has_look = true;
  red.look.kind = Look::COLOR;
  red.look.red = 255;
  // The brightness of another look does not apply to it
  const Command colored = on_top_of(restoring_command(before), red);
  CHECK(colored.look.kind == Look::COLOR && !colored.has_brightness);
  Command off_command;
  off_command.has_power = true;
  const Command off_now = on_top_of(restoring_command(before), off_command);
  CHECK(!off_now.power && !off_now.has_look && !off_now.has_brightness);
}

static void test_leaving_an_effect_sends_the_look_again() {
  const Command c = light_command(white(), with_effect(white(), EFFECT_CANDLE), known());
  CHECK(c.has_look && c.look.kind == Look::WHITE && c.has_brightness);
}

static void test_the_mesh_numbers_of_the_current_color_are_kept() {
  LightTarget t = known(true);
  t.red = 100;
  const Command c = light_command(red(), red(), t);
  CHECK(c.has_look && c.look.red == 100 && c.look.green == 0);
}

static void test_a_dim_only_light_has_no_look() {
  EntityValues v = white();
  v.mode = EntityColorMode::BRIGHTNESS;
  const Command c = light_command(v, off(v), known());
  CHECK(!c.has_look && c.has_brightness);
}

static void test_own_publishing_is_no_command() {
  ChangeGate gate;
  gate.begin_publish();
  CHECK(!gate.may_publish());
  gate.changed(true);
  CHECK(!gate.command_pending());
  gate.end_publish();
  CHECK(gate.may_publish());
}

// Fault: what an automation did while the hub published was lost
static void test_an_automation_during_publishing_is_a_command() {
  ChangeGate gate;
  gate.begin_publish();
  gate.changed(true);  // the publish itself
  gate.changed(true);  // the automation
  gate.end_publish();
  CHECK(gate.command_pending());
  // A report must not overwrite it before it is read
  CHECK(!gate.may_publish());
  gate.command_taken();
  CHECK(gate.may_publish());
}

static void test_nothing_at_boot_is_a_command() {
  ChangeGate gate;
  gate.changed(false);
  CHECK(!gate.command_pending());
}

// Fault: a publish that changed nothing in the entity swallowed the next command
static void test_a_publish_without_a_change_does_not_swallow_the_next_command() {
  ChangeGate gate;
  gate.begin_publish();
  gate.end_publish();
  gate.changed(true);
  CHECK(gate.command_pending());
}

static MemberState member(bool online, bool on, uint8_t temperature, bool reported = true) {
  MemberState m;
  m.online = online;
  m.reported = reported;
  m.values.state = on;
  m.values.temperature = temperature;
  m.values.white_brightness = 80;
  return m;
}

// Fault: a group never counted as reported, its entity showed only on and off
static void test_a_group_whose_members_agree_has_a_known_look() {
  const GroupState g = combine_members({member(true, true, 40), member(true, true, 40)});
  CHECK(g.online && g.state && g.same_look && g.reported && g.values.temperature == 40);
  CHECK(!combine_members({member(true, true, 40, false)}).reported);
}

static void test_members_that_differ_or_are_offline() {
  const GroupState differ = combine_members({member(true, true, 40), member(true, false, 50)});
  CHECK(differ.state && !differ.same_look && !differ.reported);
  const GroupState offline = combine_members({member(false, true, 50), member(true, false, 40)});
  CHECK(offline.online && !offline.state && offline.same_look && offline.values.temperature == 40);
  const GroupState none = combine_members({member(false, true, 50)});
  CHECK(!none.online && none.state);
  CHECK(!combine_members({}).online);
}

static void test_a_group_command_changes_what_it_names() {
  ReportValues v;
  v.white_brightness = 80;
  v.color_brightness = 50;
  Command dim;
  dim.has_brightness = true;
  dim.brightness = 30;
  dim.has_brightness_look = true;
  dim.brightness_look = Look::COLOR;
  const ReportValues color = apply_command(v, dim);
  CHECK(color.color_brightness == 30 && color.white_brightness == 80);
  Command look;
  look.has_power = true;
  look.power = true;
  look.has_look = true;
  look.look.kind = Look::CANDLE;
  const ReportValues candle = apply_command(v, look);
  CHECK(candle.state && candle.candle_mode && !candle.sequence_mode);
}

void run_light_tests() {
  test_conversions_round_trip();
  test_a_known_light_gets_all_that_is_on();
  test_off_is_only_power();
  test_no_defaults_to_an_unreported_device();
  test_a_group_gets_only_what_changed();
  test_dimming_a_color_group_says_color();
  test_an_effect_alone_brings_no_brightness();
  test_a_running_effect_is_not_started_again();
  test_dimming_a_group_effect_keeps_the_scale_and_says_which();
  test_effect_with_brightness_keeps_the_color_brightness();
  test_the_effects_for_color_loop_variants();
  test_what_restores_a_device_after_a_disco();
  test_a_command_that_ends_a_disco_goes_on_top_of_the_restore();
  test_leaving_an_effect_sends_the_look_again();
  test_the_mesh_numbers_of_the_current_color_are_kept();
  test_a_dim_only_light_has_no_look();
  test_own_publishing_is_no_command();
  test_an_automation_during_publishing_is_a_command();
  test_nothing_at_boot_is_a_command();
  test_a_publish_without_a_change_does_not_swallow_the_next_command();
  test_a_group_whose_members_agree_has_a_known_look();
  test_members_that_differ_or_are_offline();
  test_a_group_command_changes_what_it_names();
}
